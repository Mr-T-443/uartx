---
name: uartx
description: Discover, connect, monitor, control, reset, and automate serial/UART hardware devices using the uartx CLI, persistent daemon, or MCP server. Use whenever interacting with embedded boards (ESP32, STM32, RP2040, Arduino), U-Boot/Linux serial consoles, USB-to-UART adapters, AT modems, or binary UART protocols.
---

# uartx — AI Agent UART Playbook

Use `uartx` for all serial/UART hardware interaction. Never use interactive TUIs (`minicom`, `screen`, `picocom`, `tio`) or ad-hoc blocking Python scripts when `uartx` is available. Run `uartx <command> --help` anytime to inspect exact flags (works without a running daemon or open session).

## 1. Core Workflow (Minimal Tool Calls, Maximum Token Efficiency)

1. **Discover first**: Call `uart_discover` (MCP) or `uartx discover` (CLI) to list ports, USB VID/PID, identified chip, `max_baud`, and recommended `reset_profile`. Never guess `/dev/ttyUSB0` or `COM3`.
2. **Open once, reuse `session_id`**: Call `uart_open` / `uartx open <port> --baud <N> --id <name>`. Sessions persist in the background daemon with a 256 KiB ring buffer and automatic reconnection — never re-open between commands.
3. **Avoid stale boot backlogs (`--at-tail`)**: After a noisy boot or long idle period, pass `--at-tail` (`at_tail: true`) on `send`/`expect`/`read`. `uartx` drains pending RX and snapshots the head cursor *before* transmitting — returning only post-command output while keeping the full boot log intact and searchable in the ring buffer.
4. **Avoid echo & prompt false matches (`--skip-echo --anchor-line`)**: On echoing consoles (U-Boot `9603CVD#`, Linux `root@dev:~#`, Zephyr `uart:~$`), always combine `--at-tail --skip-echo --anchor-line` with `expect`. `--skip-echo` strips the echoed command (safely passing through when echo is off) and `--anchor-line` requires the pattern to terminate a prompt line (ignoring trailing spaces/tabs) so `#` inside echoed commands or log lines never false-matches.
5. **Prefer 1-call operations**:
   - **Prompt/command interaction**: Use `uart_expect` / `uartx expect` with `--send` + `--eol` + `--at-tail --skip-echo --anchor-line` so send + wait + match happens in ONE call.
   - **Fire-and-read**: Use `uart_write` with `at_tail: true, read_ms: 300, idle_ms: 50` (or `uartx send ... --at-tail --read-ms 300 --idle-ms 50`).
   - **Live monitoring**: Use `uartx tail <id> --follow --timeout-ms 10000 --idle-ms 2000` for real-time output without requiring file capture.
   - **Multi-step sequences** (reset → wait for boot → run commands): Use `uart_batch` / `uartx batch -` (supports pretty-printed multiline JSON `{"steps":[...]}` or bare array `[...]`) for up to 256 atomic steps (batches > 256 steps are rejected up front with `limit_exceeded`, never truncated) with structured per-step ACKs.
6. **Never dump giant logs**: Use `uart_search` / `uartx search <id> <regex> --mode regex` to find errors, panics, IP addresses, or boot markers in the ring buffer before pulling raw bytes.
7. **Clean up when done**: Call `uart_close` / `uartx close <id>` when finished so the physical port is released for flashers (`esptool`, `openocd`, `probe-rs`).

## 2. Tool & CLI Quick Reference

| Action | MCP Tool | CLI Equivalent |
| --- | --- | --- |
| Subcommand help | — | `uartx <cmd> --help` |
| Discover ports & chips | `uart_discover` | `uartx discover` |
| Open persistent session | `uart_open(port, baud, session_id?, parity?, flow?, auto_reconnect?, capture_file?, capture_tx?, capture_timestamps?)` | `uartx open <port> --baud 115200 --id dev0 [--capture log.txt --capture-tx]` |
| List active sessions | `uart_sessions` | `uartx sessions` |
| Write (+ optional read) | `uart_write(session_id, data, encoding?, eol?, at_tail?, read_ms?, idle_ms?, strip_ansi?)` | `uartx send dev0 "AT" --eol crlf --at-tail --read-ms 300 --idle-ms 40` |
| Incremental read | `uart_read(session_id, cursor?, at_tail?, tail_bytes?, peek?, timeout_ms?, idle_ms?, max_bytes?, encoding?, strip_ansi?)` | `uartx read dev0 --timeout-ms 250 --idle-ms 50` |
| Live tail / monitor | `uart_read(..., tail_bytes=4096)` | `uartx tail dev0 --bytes 4096 --follow --timeout-ms 10000 --idle-ms 2000` |
| Send & expect pattern(s) | `uart_expect(session_id, pattern\|patterns, data?, eol?, mode?, at_tail?, skip_echo?, anchor_line?, timeout_ms?)` | `uartx expect dev0 "#" --send "bootm" --eol lf --at-tail --skip-echo --anchor-line --timeout-ms 5000` |
| Search buffered history | `uart_search(session_id, pattern, mode?, max_hits?)` | `uartx search dev0 "ERR|panic" --mode regex` |
| Signals, break, flush, reset | `uart_control(session_id, dtr?, rts?, break?, flush_rx?, flush_tx?, reset?)` | `uartx control dev0 --flush-rx --reset esp32` |
| Hardware reset shortcut | `uart_control(session_id, reset="<profile>")` | `uartx reset dev0 esp32` |
| Atomic multi-step batch | `uart_batch(steps, stop_on_error?)` | `uartx batch workflow.json` (or `-` for multiline stdin) |
| Close session | `uart_close(session_id)` | `uartx close dev0` |

## 3. Common Hardware Patterns

- **Capture clean boot log after reset (1 call via multiline `batch`)**:
  ```bash
  uartx batch - << 'EOF'
  {
    "stop_on_error": true,
    "steps": [
      {"op": "control", "session_id": "esp0", "flush_rx": true, "reset": "esp32"},
      {"op": "expect", "session_id": "esp0", "patterns": ["ready>", "Guru Meditation", "panic"], "timeout_ms": 5000}
    ]
  }
  EOF
  ```
- **U-Boot / shell command synchronization (echo + prompt safe)**:
  ```bash
  uartx expect ub "#" --send "printenv" --eol lf --at-tail --skip-echo --anchor-line --timeout-ms 3000
  ```
- **Bidirectional session capture (explicitly opt-in for security)**:
  Pass `--capture session.log --capture-tx` (`capture_tx: true`) to log timestamped TX (`>>>`) and RX (`<<<`) lines with binary-safe `\xNN` escaping. TX capture is **off by default** so passwords or credentials sent over serial are never written to disk unless you explicitly enable it.
- **Binary protocol framing (safe with embedded `0x00` bytes)**:
  Use `encoding: "hex"` (or `"base64"`). When `read_ms` is set on `uart_write` / `uartx send`, the response automatically uses the same encoding as the write unless `read_encoding` is overridden.
- **Line endings (unified across CLI, batch, and MCP)**: Pass symbolic names (`none`, `lf`, `cr`, `crlf`) or raw escapes (`\n`, `\r`, `\r\n`) consistently everywhere. Most AT modems & Zephyr/ESP-IDF shells expect `crlf`; U-Boot & Linux serial consoles expect `lf`.
- **Bootloader entry**: Use `reset: "esp32_boot"`, `"stm32_boot"`, or `"rp2040_boot"`, then close the `uartx` session immediately before invoking an external flasher so the flasher can claim the port.

## 4. Safety & Error Handling

- **Confirm port before writing**: Writing arbitrary bytes or toggling `DTR`/`RTS` on the wrong serial port can reset devices, enter bootloaders, or actuate hardware. Always match by discovered `vid_pid`, `serial`, or `chip` when multiple ports exist.
- **Safe daemon upgrades**: Run `uartx daemon status` to inspect `pid`, `active_sessions`, and `version_mismatch`. Run `uartx daemon restart` when ready—it refuses to interrupt active sessions unless `--force` is passed. `daemon stop` always returns JSON (`was_running: true|false`).
- **Actionable JSON errors & exit codes**: Every response is valid UTF-8 JSON with consistent exit codes (`0` = success, `1` = runtime error / `batch` `all_ok: false`, `2` = `invalid_argument` / `parse_error` including invalid regex or JSON). Inspect `"error"`, `"detail"`, `"reason"`, `"line"`/`"col"`, and `"hint"`.
- **Garbled output**: `uartx` escapes invalid UTF-8 bytes as `\u00XX` so JSON never breaks. If you see `\u00XX` noise on a text console, the baud rate or parity is mismatched — close and re-open at the correct baud (common: `115200`, `921600`, `74880` for ESP8266 ROM, `9600`).
