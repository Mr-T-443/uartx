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
            p_tail = run_cli_raw(bin_path, sock, ["tail", "d1", "--bytes", "0", "--follow", "--timeout-ms", "1200", "--idle-ms", "300"])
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

        # Verify MCP accepts symbolic eol="lf" and rejects bogus reset profile
        ex_lf = rpc({
            "jsonrpc": "2.0", "id": 51, "method": "tools/call",
            "params": {
                "name": "uart_expect",
                "arguments": {
                    "session_id": sid, "data": "bootm", "eol": "lf",
                    "pattern": "#", "at_tail": True, "skip_echo": True,
                    "anchor_line": True, "timeout_ms": 1500,
                },
            },
        })
        assert json.loads(ex_lf["result"]["content"][0]["text"])["matched"] is True
        bad_rst = rpc({
            "jsonrpc": "2.0", "id": 52, "method": "tools/call",
            "params": {"name": "uart_control", "arguments": {"session_id": sid, "reset": "bogus_profile"}},
        })
        bad_rst_body = json.loads(bad_rst["result"]["content"][0]["text"])
        assert bad_rst_body["ok"] is False and bad_rst_body["error"] == "invalid_argument"

        cl = rpc({"jsonrpc": "2.0", "id": 6, "method": "tools/call", "params": {"name": "uart_close", "arguments": {"session_id": sid}}})
        assert json.loads(cl["result"]["content"][0]["text"])["ok"] is True

        proc.stdin.close()
        proc.wait(timeout=5)
        assert proc.returncode == 0
    finally:
        dev.close()
    print("[PASS] test_mcp_server (MCP 2026-07-28 + 2025-11-25 + echo-safe expect verified)")




def test_v103_qa_regressions(bin_path):
    """Comprehensive QA sweep for all 4 v1.0.2 field bugs + strict validation + wraparound tail."""
    mfd, sfd = pty.openpty()
    spath = os.ttyname(sfd)
    wire_rx = []
    stop = threading.Event()

    def raw_device():
        while not stop.is_set():
            r, _, _ = select.select([mfd], [], [], 0.01)
            if not r:
                continue
            try:
                chunk = os.read(mfd, 4096)
            except OSError:
                break
            if not chunk:
                break
            wire_rx.append(chunk)
            if chunk.endswith(b"\n") or chunk.endswith(b"\r"):
                os.write(mfd, b"ACK\r\n")

    th = threading.Thread(target=raw_device, daemon=True)
    th.start()

    with tempfile.TemporaryDirectory() as tmp:
        sock = os.path.join(tmp, "qa103.sock")
        try:
            assert run_cli(bin_path, sock, ["open", spath, "--id", "g1", "--baud", "115200"])["ok"] is True

            # Daemon status & version check
            st = run_cli(bin_path, sock, ["daemon", "status"])
            assert st["ok"] is True and st["running"] is True
            assert st["cli_version"] == st["daemon_version"] and st["version_mismatch"] is False

            # 1. Batch & expect EOL consistency: "lf" -> '\n' (24 bytes, NOT 25 bytes ending in 'lf')
            wire_rx.clear()
            b_eol = json.dumps({
                "steps": [
                    {"op": "write", "session_id": "g1", "data": "cat /etc/gr6011-edition", "eol": "lf"},
                    {"op": "expect", "session_id": "g1", "data": "ping", "eol": "crlf", "pattern": "ACK", "timeout_ms": 500},
                ]
            })
            br = run_cli(bin_path, sock, ["batch", "-"], stdin_data=b_eol)
            assert br["ok"] is True and br["all_ok"] is True
            assert br["acks"][0]["result"]["written"] == 24, br
            time.sleep(0.05)
            joined = b"".join(wire_rx)
            assert b"cat /etc/gr6011-edition\n" in joined, f"Expected LF on wire, got {joined!r}"
            assert b"gr6011-editionlf" not in joined
            assert b"ping\r\n" in joined, f"Expected CRLF on wire, got {joined!r}"

            # Invalid EOL must be rejected across CLI and batch
            p_bad_eol = run_cli_raw(bin_path, sock, ["send", "g1", "hi", "--eol", "bogus"])
            assert p_bad_eol.returncode != 0 and json.loads(p_bad_eol.stdout)["error"] == "invalid_argument"
            def expect_err(args, expected_rc, expected_err, inp=None):
                pr = run_cli_raw(bin_path, sock, args, stdin_data=inp)
                assert pr.returncode == expected_rc, f"Expected rc={expected_rc}, got {pr.returncode}: {args} out={pr.stdout}"
                body = json.loads(pr.stdout)
                if expected_err:
                    assert body.get("error") == expected_err or (body.get("all_ok") is False), body
                return body

            b_bad_eol = expect_err(["batch", "-"], 1, None, inp='[{"op":"write","session_id":"g1","data":"hi","eol":"bogus"}]')
            assert b_bad_eol["all_ok"] is False and b_bad_eol["acks"][0]["result"]["error"] == "invalid_argument"

            # 2. Bare JSON array [...] support (single-line and multiline)
            b_arr = run_cli(bin_path, sock, ["batch", "-"], stdin_data='[\n  {"op":"sleep","ms":1},\n  {"op":"write","session_id":"g1","data":"ok","eol":"cr"}\n]\n')
            assert b_arr["ok"] is True and b_arr["all_ok"] is True and b_arr["executed"] == 2

            # 3. Invalid reset profiles, hex, numeric flags, & invalid enums MUST fail with exit code 2
            r_bogus = expect_err(["control", "g1", "--reset", "bogus_profile"], 2, "invalid_argument")
            assert r_bogus["detail"] == "invalid_reset_profile"
            expect_err(["reset", "g1", "bogus_profile"], 2, "invalid_argument")
            expect_err(["read", "g1", "--enc", "bogus"], 2, "invalid_argument")
            expect_err(["search", "g1", "foo", "--mode", "bogus"], 2, "invalid_argument")
            expect_err(["expect", "g1", "foo", "--mode", "bogus"], 2, "invalid_argument")
            expect_err(["open", spath, "--id", "badp", "--parity", "bogus"], 2, "invalid_argument")
            expect_err(["open", spath, "--id", "badf", "--flow", "bogus"], 2, "invalid_argument")
            expect_err(["open", spath, "--id", "badb", "--baud", "abc"], 2, "invalid_argument")
            expect_err(["read", "g1", "--timeout-ms", "-5"], 2, "invalid_argument")
            expect_err(["send", "g1", "zzzz", "--enc", "hex"], 2, "parse_error")
            expect_err(["read", "nonexistent_session"], 1, "not_found")
            expect_err(["control", "g1", "--dtr", "bogus"], 2, "invalid_argument")

            # 4. Tail byte retrieval: exact last 80 bytes even when default_cursor is at head, plus wraparound!
            # Drain existing bytes to establish clean baseline
            run_cli(bin_path, sock, ["control", "g1", "--flush-rx"])
            payload = b"X" * 109 + b"Y" * 80
            os.write(mfd, payload)
            time.sleep(0.05)
            # Advance default_cursor all the way to head via read
            rd_all = run_cli(bin_path, sock, ["read", "g1", "--timeout-ms", "50"])
            assert rd_all["bytes"] == 189
            head_before = rd_all["next_cursor"]

            # Tail last 80 bytes: MUST return Y*80 without moving default_cursor
            t80 = run_cli(bin_path, sock, ["tail", "g1", "--bytes", "80", "--json"])
            assert t80["ok"] is True and t80["bytes"] == 80, t80
            assert t80["data"] == "Y" * 80
            assert t80["next_cursor"] == head_before and t80["start_cursor"] == head_before - 80
            assert t80["skipped"] == 0

            # Tail --bytes 0: MUST return 0 bytes immediately at head
            t0 = run_cli(bin_path, sock, ["tail", "g1", "--bytes", "0", "--json"])
            assert t0["ok"] is True and t0["bytes"] == 0 and t0["next_cursor"] == head_before

            # Ring buffer wraparound (> 256 KiB): write 270 KiB in chunks and verify tail --bytes 64
            chunk_4k = b"Z" * 4096
            for _ in range(67):
                os.write(mfd, chunk_4k)
                time.sleep(0.002)
            os.write(mfd, b"TAIL_WRAP_END_MARKER_0123456789!")
            time.sleep(0.08)
            tw = run_cli(bin_path, sock, ["tail", "g1", "--bytes", "32", "--json"])
            assert tw["ok"] is True and tw["bytes"] == 32 and tw["skipped"] == 0, tw
            assert tw["data"] == "TAIL_WRAP_END_MARKER_0123456789!"

            assert run_cli(bin_path, sock, ["close", "g1"])["ok"] is True
            subprocess.run([bin_path, "--socket", sock, "daemon", "stop"], check=True, timeout=5)
        finally:
            stop.set()
            th.join(timeout=1.0)
            os.close(mfd)
            os.close(sfd)
    print("[PASS] test_v103_qa_regressions (EOL, bare array, strict validation, tail + 256KiB wraparound)")




def test_v104_qa_sweep(bin_path):
    """Exhaustive QA sweep for all 6 v1.0.3 issues: anchor-line, batch limit, regex errors, daemon JSON, exit codes, safe restart."""
    mfd, sfd = pty.openpty()
    spath = os.ttyname(sfd)
    with tempfile.TemporaryDirectory() as tmp:
        sock = os.path.join(tmp, "qa104.sock")
        try:
            # Daemon stop when NOT running must return valid JSON + exit 0
            p_stop0 = run_cli_raw(bin_path, sock, ["daemon", "stop"])
            assert p_stop0.returncode == 0, p_stop0.stderr
            j_stop0 = json.loads(p_stop0.stdout)
            assert j_stop0["ok"] is True and j_stop0["stopped"] is True and j_stop0["was_running"] is False

            # Open session
            assert run_cli(bin_path, sock, ["open", spath, "--id", "qa", "--baud", "115200"])["ok"] is True

            # #3 Invalid regex on EMPTY buffer -> parse_error, exit 2
            p_re_empty = run_cli_raw(bin_path, sock, ["search", "qa", "[unclosed", "--mode", "regex"])
            assert p_re_empty.returncode == 2, f"rc={p_re_empty.returncode} out={p_re_empty.stdout}"
            jre = json.loads(p_re_empty.stdout)
            assert jre["ok"] is False and jre["error"] == "parse_error" and jre["detail"] == "invalid_regex" and len(jre["reason"]) > 0

            # #3 Invalid regex on expect (both normal and --anchor-line) -> immediate parse_error, exit 2
            for extra in ([], ["--anchor-line"]):
                t0 = time.monotonic()
                p_ex_re = run_cli_raw(bin_path, sock, ["expect", "qa", "[unclosed", "--mode", "regex", "--timeout-ms", "2000"] + extra)
                elapsed = time.monotonic() - t0
                assert p_ex_re.returncode == 2 and elapsed < 0.5, f"rc={p_ex_re.returncode} elapsed={elapsed} out={p_ex_re.stdout}"
                assert json.loads(p_ex_re.stdout)["error"] == "parse_error"

            # #1 Pre-buffered expect --anchor-line against ALL 4 exact prompt variants!
            prompt_cases = [
                b"root@dev:~#",
                b"root@dev:~# ",
                b"root@dev:~#   \t",
                b"root@dev:~#   \t\r\n",
            ]
            for idx, pbytes in enumerate(prompt_cases):
                run_cli(bin_path, sock, ["control", "qa", "--flush-rx"])
                os.write(mfd, pbytes)
                time.sleep(0.03)
                res = run_cli(bin_path, sock, ["expect", "qa", "#", "--anchor-line", "--timeout-ms", "300"])
                assert res["ok"] is True and res["matched"] is True, f"Case {idx} ({pbytes!r}) failed: {res}"

            # Non-prompt lines containing '#' must NOT match --anchor-line
            run_cli(bin_path, sock, ["control", "qa", "--flush-rx"])
            os.write(mfd, b'echo "#fake"\r\n# comment line\r\nBooting kernel #1...\r\n')
            time.sleep(0.03)
            res_no = run_cli(bin_path, sock, ["expect", "qa", "#", "--anchor-line", "--timeout-ms", "120"])
            assert res_no["ok"] is True and res_no["matched"] is False, f"False match on non-prompt: {res_no}"

            # #2 Batch: 65 steps succeeds; 257 steps is REJECTED before execution with limit_exceeded (exit 1)
            steps_65 = json.dumps([{"op": "sleep", "ms": 0}] * 65)
            r65 = run_cli(bin_path, sock, ["batch", "-"], stdin_data=steps_65)
            assert r65["ok"] is True and r65["all_ok"] is True and r65["executed"] == 65

            steps_257 = json.dumps([{"op": "sleep", "ms": 0}] * 257)
            p257 = run_cli_raw(bin_path, sock, ["batch", "-"], stdin_data=steps_257)
            assert p257.returncode == 1, f"Expected rc=1 for oversized batch, got {p257.returncode}: {p257.stdout}"
            j257 = json.loads(p257.stdout)
            assert j257["ok"] is False and j257["error"] == "limit_exceeded" and j257["max_steps"] == 256 and j257["received"] == 257

            # #6 Safe daemon lifecycle: status shows pid & active_sessions; restart without --force refuses
            st = run_cli(bin_path, sock, ["daemon", "status"])
            assert st["ok"] is True and st["running"] is True and st["pid"] > 0 and st["active_sessions"] == 1
            p_rst_refuse = run_cli_raw(bin_path, sock, ["daemon", "restart"])
            assert p_rst_refuse.returncode == 1
            j_ref = json.loads(p_rst_refuse.stdout)
            assert j_ref["ok"] is False and j_ref["error"] == "busy" and j_ref["active_sessions"] == 1
            # Verify session survived untouched!
            assert run_cli(bin_path, sock, ["sessions"])["count"] == 1

            # Close session, then safe restart succeeds!
            assert run_cli(bin_path, sock, ["close", "qa"])["ok"] is True
            r_rst = run_cli(bin_path, sock, ["daemon", "restart"])
            assert r_rst["ok"] is True and r_rst["restarted"] is True

            # #4 daemon stop when running -> JSON + exit 0
            p_stop1 = run_cli_raw(bin_path, sock, ["daemon", "stop"])
            assert p_stop1.returncode == 0
            j_stop1 = json.loads(p_stop1.stdout)
            assert j_stop1["ok"] is True and j_stop1["stopped"] is True and j_stop1["was_running"] is True
        finally:
            os.close(mfd)
            os.close(sfd)
    print("[PASS] test_v104_qa_sweep (anchor-line x4, batch limit, regex parse_error, daemon JSON/restart, exit codes)")


if __name__ == "__main__":
    binary = sys.argv[1] if len(sys.argv) > 1 else "./build/uartx"
    test_subcommand_help_and_unknown_flags(binary)
    test_cli_and_daemon(binary)
    test_mcp_server(binary)
    test_v103_qa_regressions(binary)
    test_v104_qa_sweep(binary)
    print("ALL END-TO-END TESTS PASSED!")
