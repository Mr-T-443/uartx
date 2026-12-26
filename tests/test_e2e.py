#!/usr/bin/env python3
"""End-to-end integration test for uartx CLI, persistent daemon, and MCP 2026-07-28 server."""
import json
import os
import pty
import select
import subprocess
import sys
import tempfile
import threading
import time


class MockUARTDevice:
    """Simulates a real embedded UART device on a POSIX PTY pair."""

    def __init__(self, name="esp32-sim"):
        self.name = name
        self.master_fd, self.slave_fd = pty.openpty()
        self.slave_path = os.ttyname(self.slave_fd)
        self._stop = threading.Event()
        self._thread = threading.Thread(target=self._run, daemon=True)
        self._thread.start()

    def _run(self):
        buf = b""
        while not self._stop.is_set():
            r, _, _ = select.select([self.master_fd], [], [], 0.02)
            if not r:
                continue
            try:
                chunk = os.read(self.master_fd, 4096)
            except OSError:
                break
            if not chunk:
                break
            # Binary magic frame: 0xAA 0x55 ... -> echo reversed XOR 0x00 intact
            if chunk.startswith(b"\xaa\x55"):
                os.write(self.master_fd, b"\x55\xaa" + chunk[2:])
                continue
            buf += chunk
            while b"\n" in buf:
                line, buf = buf.split(b"\n", 1)
                cmd = line.strip().decode("utf-8", errors="ignore")
                if cmd == "AT":
                    os.write(self.master_fd, b"OK\r\n")
                elif cmd == "BOOT":
                    os.write(
                        self.master_fd,
                        b"\x1b[32m[0.001] Booting "
                        + self.name.encode()
                        + b"\x1b[0m\r\n[0.005] ERR: sensor_timeout\r\nready> ",
                    )
                elif cmd.startswith("ECHO "):
                    os.write(self.master_fd, (cmd[5:] + "\r\n").encode())
                else:
                    os.write(self.master_fd, f"CMD:{cmd}\r\n".encode())

    def close(self):
        self._stop.set()
        self._thread.join(timeout=1.0)
        for fd in (self.master_fd, self.slave_fd):
            try:
                os.close(fd)
            except OSError:
                pass


def run_cli(bin_path, sock_path, args, stdin_data=None):
    cmd = [bin_path, "--socket", sock_path] + args
    p = subprocess.run(
        cmd,
        input=stdin_data,
        capture_output=True,
        text=True,
        timeout=10,
    )
    assert p.returncode == 0, f"CLI failed ({p.returncode}): {cmd}\nstdout={p.stdout}\nstderr={p.stderr}"
    return json.loads(p.stdout)


def test_cli_and_daemon(bin_path):
    dev1 = MockUARTDevice("dev1")
    dev2 = MockUARTDevice("dev2")
    with tempfile.TemporaryDirectory() as tmp:
        sock = os.path.join(tmp, "uartx_test.sock")
        cap_file = os.path.join(tmp, "capture.log")
        try:
            # 1. Discover
            disc = run_cli(bin_path, sock, ["discover"])
            assert disc["ok"] is True

            # 2. Open two simultaneous persistent sessions
            r1 = run_cli(bin_path, sock, ["open", dev1.slave_path, "--id", "d1", "--baud", "115200", "--capture", cap_file])
            assert r1["ok"] is True and r1["session"]["session_id"] == "d1"
            r2 = run_cli(bin_path, sock, ["open", dev2.slave_path, "--id", "d2", "--baud", "115200"])
            assert r2["ok"] is True and r2["session"]["session_id"] == "d2"

            # 3. Verify sessions list
            ls = run_cli(bin_path, sock, ["sessions"])
            assert ls["ok"] is True and ls["count"] == 2

            # 4. Write + Read in 1 call
            w = run_cli(bin_path, sock, ["send", "d1", "AT", "--eol", "crlf", "--read-ms", "300", "--idle-ms", "40"])
            assert w["ok"] is True and "OK" in w["data"]

            # 5. Expect with ANSI stripping
            ex = run_cli(bin_path, sock, ["expect", "d1", "ready>", "--send", "BOOT", "--eol", "lf", "--timeout-ms", "1000"])
            assert ex["ok"] is True and ex["matched"] is True
            assert "\x1b[" not in ex["data"]
            assert "Booting dev1" in ex["data"]

            # 6. Search buffered history
            sr = run_cli(bin_path, sock, ["search", "d1", "sensor_timeout"])
            assert sr["ok"] is True and sr["count"] == 1
            assert "ERR: sensor_timeout" in sr["matches"][0]["text"]

            # 7. Binary hex roundtrip including embedded 0x00 byte
            hx = run_cli(bin_path, sock, ["send", "d2", "aa5500ff12", "--enc", "hex", "--read-ms", "300", "--idle-ms", "40"])
            assert hx["ok"] is True
            rd = run_cli(bin_path, sock, ["read", "d2", "--cursor", "0", "--peek", "--enc", "hex", "--timeout-ms", "50"])
            assert rd["data"] == "55aa00ff12"

            # 8. Batch operation with structured ACKs
            batch_req = json.dumps({
                "steps": [
                    {"op": "expect", "session_id": "d1", "data": "ECHO hello", "eol": "\n", "pattern": "hello", "timeout_ms": 1000},
                    {"op": "sleep", "ms": 10},
                    {"op": "expect", "session_id": "d2", "data": "AT", "eol": "\r\n", "pattern": "OK", "timeout_ms": 1000},
                ]
            })
            br = run_cli(bin_path, sock, ["batch", "-"], stdin_data=batch_req)
            assert br["ok"] is True and br["all_ok"] is True and br["executed"] == 3

            # 9. Verify capture file received bytes
            assert os.path.exists(cap_file) and os.path.getsize(cap_file) > 10

            # 10. Close sessions & stop daemon
            assert run_cli(bin_path, sock, ["close", "d1"])["ok"] is True
            assert run_cli(bin_path, sock, ["close", "d2"])["ok"] is True
            subprocess.run([bin_path, "--socket", sock, "daemon", "stop"], check=True, timeout=5)
        finally:
            dev1.close()
            dev2.close()
    print("[PASS] test_cli_and_daemon (10 end-to-end scenarios)")


def test_mcp_server(bin_path):
    dev = MockUARTDevice("mcp-sim")
    try:
        proc = subprocess.Popen(
            [bin_path, "mcp"],
            stdin=subprocess.PIPE,
            stdout=subprocess.PIPE,
            stderr=subprocess.PIPE,
            text=True,
        )

        def rpc(obj):
            proc.stdin.write(json.dumps(obj) + "\n")
            proc.stdin.flush()
            line = proc.stdout.readline()
            assert line, "MCP server closed stdout unexpectedly"
            return json.loads(line)

        # 1. MCP 2026-07-28 server/discover
        disc = rpc({"jsonrpc": "2.0", "id": 1, "method": "server/discover", "params": {}})
        assert "2026-07-28" in disc["result"]["protocolVersions"]
        assert disc["result"]["resultType"] == "complete"

        # 2. Backward-compatible 2025-11-25 initialize
        init = rpc({"jsonrpc": "2.0", "id": 2, "method": "initialize", "params": {"protocolVersion": "2025-11-25"}})
        assert init["result"]["protocolVersion"] == "2025-11-25"

        # 3. tools/list
        tl = rpc({"jsonrpc": "2.0", "id": 3, "method": "tools/list", "params": {}})
        names = [t["name"] for t in tl["result"]["tools"]]
        assert "uart_discover" in names and "uart_expect" in names and "uart_batch" in names

        # 4. Open, expect, search, close via MCP tools/call
        op = rpc({"jsonrpc": "2.0", "id": 4, "method": "tools/call", "params": {"name": "uart_open", "arguments": {"port": dev.slave_path, "baud": 115200}}})
        op_body = json.loads(op["result"]["content"][0]["text"])
        sid = op_body["session"]["session_id"]

        ex = rpc({"jsonrpc": "2.0", "id": 5, "method": "tools/call", "params": {"name": "uart_expect", "arguments": {"session_id": sid, "data": "BOOT", "eol": "\n", "pattern": "ready>", "timeout_ms": 1000}}})
        ex_body = json.loads(ex["result"]["content"][0]["text"])
        assert ex_body["matched"] is True and "mcp-sim" in ex_body["data"]

        cl = rpc({"jsonrpc": "2.0", "id": 6, "method": "tools/call", "params": {"name": "uart_close", "arguments": {"session_id": sid}}})
        assert json.loads(cl["result"]["content"][0]["text"])["ok"] is True

        proc.stdin.close()
        proc.wait(timeout=5)
        assert proc.returncode == 0
    finally:
        dev.close()
    print("[PASS] test_mcp_server (MCP 2026-07-28 + 2025-11-25 verified)")


if __name__ == "__main__":
    binary = sys.argv[1] if len(sys.argv) > 1 else "./build/uartx"
    test_cli_and_daemon(binary)
    test_mcp_server(binary)
    print("ALL END-TO-END TESTS PASSED!")
