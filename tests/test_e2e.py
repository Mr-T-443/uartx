#!/usr/bin/env python3
"""End-to-end integration + regression test suite for uartx CLI, daemon, and MCP server."""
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

    def __init__(self, name="esp32-sim", uboot_echo=False):
        self.name = name
        self.uboot_echo = uboot_echo
        self.master_fd, self.slave_fd = pty.openpty()
        self.slave_path = os.ttyname(self.slave_fd)
        self._stop = threading.Event()
        self._thread = threading.Thread(target=self._run, daemon=True)
        self._thread.start()

    def inject_raw(self, data: bytes):
        os.write(self.master_fd, data)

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
            # Binary magic frame: 0xAA 0x55 ... -> reply 0x55 0xAA + payload
            if chunk.startswith(b"\xaa\x55"):
                os.write(self.master_fd, b"\x55\xaa" + chunk[2:])
                continue
            buf += chunk
            while b"\n" in buf:
                line, buf = buf.split(b"\n", 1)
                raw_line = line.rstrip(b"\r")
                cmd = raw_line.decode("utf-8", errors="ignore").strip()
                if self.uboot_echo:
                    # Simulate U-Boot prompt echo: echoes back the command immediately,
                    # then executes after a brief delay and prints a new prompt line.
                    os.write(self.master_fd, raw_line + b"\r\n")
                    time.sleep(0.03)
                    if cmd == "bootm":
                        os.write(self.master_fd, b"Booting kernel #1...\r\nKernel started OK\r\n9603CVD# ")
                    elif cmd.startswith("echo "):
                        os.write(self.master_fd, (cmd[5:] + "\r\n9603CVD# ").encode())
                    else:
                        os.write(self.master_fd, f"UBOOT_OK:{cmd}\r\n9603CVD# ".encode())
                    continue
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
                elif cmd == "STREAM":
                    for i in range(4):
                        os.write(self.master_fd, f"tick-{i}\r\n".encode())
                        time.sleep(0.04)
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


def run_cli_raw(bin_path, sock_path, args, stdin_data=None):
    cmd = [bin_path] + (["--socket", sock_path] if sock_path else []) + args
    return subprocess.run(
        cmd,
        input=stdin_data,
        capture_output=True,
        text=True,
        timeout=10,
    )


def run_cli(bin_path, sock_path, args, stdin_data=None):
    p = run_cli_raw(bin_path, sock_path, args, stdin_data=stdin_data)
    assert p.returncode == 0, f"CLI failed ({p.returncode}): {args}\nstdout={p.stdout}\nstderr={p.stderr}"
    return json.loads(p.stdout)


def test_subcommand_help_and_unknown_flags(bin_path):
    """Regression #2: Every subcommand supports --help/-h without daemon or session."""
    subcommands = [
        "discover", "open", "close", "sessions", "send", "read", "tail",
        "expect", "search", "control", "reset", "batch", "daemon", "mcp",
    ]
    for sub in subcommands:
        for flag in ("--help", "-h"):
            p = run_cli_raw(bin_path, None, [sub, flag])
            assert p.returncode == 0, f"{sub} {flag} failed: rc={p.returncode} out={p.stdout} err={p.stderr}"
            assert "Usage:" in p.stdout, f"{sub} {flag} missing Usage:\n{p.stdout}"
            assert "session_not_found" not in p.stdout

    # Also verify --help AFTER positional args (e.g. uartx read d1 --help)
    p = run_cli_raw(bin_path, None, ["read", "nonexistent", "--help"])
    assert p.returncode == 0 and "Usage: uartx read" in p.stdout

    # Unknown flag must return actionable JSON invalid_argument with hint
    p_bad = run_cli_raw(bin_path, None, ["read", "d1", "--bogus-flag"])
    assert p_bad.returncode != 0
    err = json.loads(p_bad.stdout)
    assert err["ok"] is False and err["error"] == "invalid_argument"
    assert "--bogus-flag" in err["detail"]
    assert "uartx read --help" in err["hint"]
    print("[PASS] test_subcommand_help_and_unknown_flags (14 subcommands + strict flags)")


def test_cli_and_daemon(bin_path):
    dev1 = MockUARTDevice("dev1")
    dev2 = MockUARTDevice("dev2")
    uboot = MockUARTDevice("uboot-sim", uboot_echo=True)
    with tempfile.TemporaryDirectory() as tmp:
        sock = os.path.join(tmp, "uartx_test.sock")
        cap_rx_only = os.path.join(tmp, "capture_rx.log")
        cap_bidir = os.path.join(tmp, "capture_bidir.log")
        try:
            # 1. Discover
            disc = run_cli(bin_path, sock, ["discover"])
            assert disc["ok"] is True

            # 2. Open persistent sessions (one RX-only capture, one bidirectional --capture-tx)
            r1 = run_cli(bin_path, sock, ["open", dev1.slave_path, "--id", "d1", "--baud", "115200", "--capture", cap_rx_only])
            assert r1["ok"] is True and r1["session"]["session_id"] == "d1"
            r2 = run_cli(bin_path, sock, ["open", dev2.slave_path, "--id", "d2", "--baud", "115200", "--capture", cap_bidir, "--capture-tx"])
            assert r2["ok"] is True and r2["session"]["session_id"] == "d2"
            r3 = run_cli(bin_path, sock, ["open", uboot.slave_path, "--id", "ub", "--baud", "115200"])
            assert r3["ok"] is True and r3["session"]["session_id"] == "ub"

            # 3. Verify sessions list includes version & count
            ls = run_cli(bin_path, sock, ["sessions"])
            assert ls["ok"] is True and ls["count"] == 3 and "version" in ls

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

            # 7. Binary hex roundtrip including embedded 0x00 byte (also exercises capture_tx binary-safe escaping)
            hx = run_cli(bin_path, sock, ["send", "d2", "aa5500ff12", "--enc", "hex", "--read-ms", "300", "--idle-ms", "40"])
            assert hx["ok"] is True
            rd = run_cli(bin_path, sock, ["read", "d2", "--cursor", "0", "--peek", "--enc", "hex", "--timeout-ms", "50"])
            assert rd["data"] == "55aa00ff12"

            # 8. Regression #1: Multiline pretty-printed JSON batch (exact SKILL.md format!)
            multiline_batch = """{
  "steps": [
    {"op": "expect", "session_id": "d1", "data": "ECHO hello", "eol": "\\n", "pattern": "hello", "timeout_ms": 1000},
    {"op": "sleep", "ms": 10},
    {"op": "expect", "session_id": "d2", "data": "AT", "eol": "\\r\\n", "pattern": "OK", "timeout_ms": 1000}
  ]
}
"""
            br = run_cli(bin_path, sock, ["batch", "-"], stdin_data=multiline_batch)
            assert br["ok"] is True and br["all_ok"] is True and br["executed"] == 3

            # Bare JSON array batch shorthand
            bare_batch = '[\n  {"op": "sleep", "ms": 5},\n  {"op": "expect", "session_id": "d1", "data": "AT", "eol": "\\r\\n", "pattern": "OK", "timeout_ms": 500}\n]\n'
            br2 = run_cli(bin_path, sock, ["batch", "-"], stdin_data=bare_batch)
            assert br2["ok"] is True and br2["all_ok"] is True and br2["executed"] == 2

            # Malformed multiline JSON batch must report exact line, col, offset, reason, expected
            bad_batch = '{\n  "steps": [\n    {"op": "sleep", "ms": 10},\n  ]\n}\n'
            p_bad_batch = run_cli_raw(bin_path, sock, ["batch", "-"], stdin_data=bad_batch)
            assert p_bad_batch.returncode != 0
            be = json.loads(p_bad_batch.stdout)
            assert be["ok"] is False and be["error"] == "parse_error"
            assert be["line"] == 4 and be["col"] == 3
            assert "reason" in be and "expected" in be

            # 9. Regression #4: Stale cursor after 16 KiB noisy boot + --at-tail non-destructive jump
            noise = b"".join(f"[boot {i:04d}] noisy kernel boot log line payload 0123456789abcdef\r\n".encode() for i in range(300))
            assert len(noise) > 16384
            dev1.inject_raw(noise)
            time.sleep(0.08)
            # Without reading the 16 KiB backlog, send AT with --at-tail: must return ONLY "OK\r\n"
            w_tail = run_cli(bin_path, sock, ["send", "d1", "AT", "--eol", "crlf", "--at-tail", "--read-ms", "300", "--idle-ms", "50"])
            assert w_tail["ok"] is True
            assert w_tail["data"] == "OK\r\n", f"Expected clean post-TX 'OK\\r\\n', got: {w_tail['data']!r}"
            # Verify the 16 KiB boot log was NOT destroyed and is still searchable
            sr_boot = run_cli(bin_path, sock, ["search", "d1", "boot 0150"])
            assert sr_boot["ok"] is True and sr_boot["count"] == 1

            # 10. Regression #5: Echo + prompt matching (--skip-echo + --anchor-line)
            # First inject an existing U-Boot prompt into the buffer
            uboot.inject_raw(b"9603CVD# ")
            time.sleep(0.05)
            # Send a command containing "#" (`echo "#fake"`) with --at-tail --skip-echo --anchor-line.
            # Without --skip-echo / --anchor-line, `expect "#"` would immediately match the old prompt
            # or the echoed `echo "#fake"`. With them, it must wait for the real post-command `9603CVD# `.
            ex_ub = run_cli(
                bin_path, sock,
                ["expect", "ub", "#", "--send", 'echo "#fake"', "--eol", "lf",
                 "--at-tail", "--skip-echo", "--anchor-line", "--timeout-ms", "1500"]
            )
            assert ex_ub["ok"] is True and ex_ub["matched"] is True, f"uboot expect failed: {ex_ub}"
            assert ex_ub["echo_skipped"] > 0
            assert "#fake" in ex_ub["data"] and "9603CVD#" in ex_ub["data"]
            
            # Also verify --skip-echo works cleanly when echo is OFF (on dev1, which does NOT echo)
            ex_noecho = run_cli(
                bin_path, sock,
                ["expect", "d1", "OK", "--send", "AT", "--eol", "crlf",
                 "--at-tail", "--skip-echo", "--timeout-ms", "1000"]
            )
            assert ex_noecho["ok"] is True and ex_noecho["matched"] is True
            assert ex_noecho["echo_skipped"] == 0

            # 11. Regression #3: uartx tail snapshot + --follow live streaming
            t_snap = run_cli(bin_path, sock, ["tail", "d1", "--bytes", "64", "--json"])
            assert t_snap["ok"] is True and "OK" in t_snap["data"]

            # Live --follow test: trigger STREAM in background and capture via `uartx tail --follow`
            def trigger_stream():
                time.sleep(0.08)
                run_cli(bin_path, sock, ["send", "d1", "STREAM", "--eol", "lf"])

            th = threading.Thread(target=trigger_stream)
            th.start()
            p_tail = run_cli_raw(bin_path, sock, ["tail", "d1", "--bytes", "0", "--follow", "--timeout-ms", "800", "--idle-ms", "180"])
            th.join()
            assert p_tail.returncode == 0, f"tail --follow failed: {p_tail.stderr}"
            for i in range(4):
                assert f"tick-{i}" in p_tail.stdout, f"Missing tick-{i} in tail output: {p_tail.stdout!r}"

            # 12. Regression #6: Bidirectional capture (--capture-tx opt-in vs RX-only default)
            assert os.path.exists(cap_rx_only) and os.path.getsize(cap_rx_only) > 10
            rx_content = open(cap_rx_only, "rb").read()
            assert b">>>" not in rx_content, "TX marker must NOT appear when --capture-tx is omitted!"

            assert os.path.exists(cap_bidir) and os.path.getsize(cap_bidir) > 10
            bidir_content = open(cap_bidir, "r", encoding="utf-8").read()
            assert ">>> " in bidir_content and "<<< " in bidir_content
            assert "\\xaaU\\x00\\xff\\x12" in bidir_content, f"Expected binary-safe TX escape in:\n{bidir_content}"
            assert "U\\xaa\\x00\\xff\\x12" in bidir_content, f"Expected binary-safe RX escape in:\n{bidir_content}"

            # 13. Close sessions & stop daemon
            for sid in ("d1", "d2", "ub"):
                assert run_cli(bin_path, sock, ["close", sid])["ok"] is True
            subprocess.run([bin_path, "--socket", sock, "daemon", "stop"], check=True, timeout=5)
        finally:
            dev1.close()
            dev2.close()
            uboot.close()
    print("[PASS] test_cli_and_daemon (13 scenarios + all 6 field regressions verified)")


def test_mcp_server(bin_path):
    dev = MockUARTDevice("mcp-sim", uboot_echo=True)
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

        # 3. tools/list includes new parameters
        tl = rpc({"jsonrpc": "2.0", "id": 3, "method": "tools/list", "params": {}})
        tools = {t["name"]: t for t in tl["result"]["tools"]}
        assert "skip_echo" in tools["uart_expect"]["inputSchema"]["properties"]
        assert "anchor_line" in tools["uart_expect"]["inputSchema"]["properties"]
        assert "at_tail" in tools["uart_write"]["inputSchema"]["properties"]
        assert "capture_tx" in tools["uart_open"]["inputSchema"]["properties"]

        # 4. Open, echo-safe expect with at_tail + skip_echo + anchor_line, close
        op = rpc({"jsonrpc": "2.0", "id": 4, "method": "tools/call", "params": {"name": "uart_open", "arguments": {"port": dev.slave_path, "baud": 115200}}})
        op_body = json.loads(op["result"]["content"][0]["text"])
        sid = op_body["session"]["session_id"]

        dev.inject_raw(b"9603CVD# ")
        time.sleep(0.05)

        ex = rpc({
            "jsonrpc": "2.0", "id": 5, "method": "tools/call",
            "params": {
                "name": "uart_expect",
                "arguments": {
                    "session_id": sid,
                    "data": "bootm",
                    "eol": "\n",
                    "pattern": "#",
                    "at_tail": True,
                    "skip_echo": True,
                    "anchor_line": True,
                    "timeout_ms": 1500,
                },
            },
        })
        ex_body = json.loads(ex["result"]["content"][0]["text"])
        assert ex_body["matched"] is True and "Kernel started OK" in ex_body["data"]

        cl = rpc({"jsonrpc": "2.0", "id": 6, "method": "tools/call", "params": {"name": "uart_close", "arguments": {"session_id": sid}}})
        assert json.loads(cl["result"]["content"][0]["text"])["ok"] is True

        proc.stdin.close()
        proc.wait(timeout=5)
        assert proc.returncode == 0
    finally:
        dev.close()
    print("[PASS] test_mcp_server (MCP 2026-07-28 + 2025-11-25 + echo-safe expect verified)")


if __name__ == "__main__":
    binary = sys.argv[1] if len(sys.argv) > 1 else "./build/uartx"
    test_subcommand_help_and_unknown_flags(binary)
    test_cli_and_daemon(binary)
    test_mcp_server(binary)
    print("ALL END-TO-END TESTS PASSED!")
