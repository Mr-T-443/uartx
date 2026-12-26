# `uartx` — AI-Native High-Performance UART CLI, Daemon & MCP Toolkit

`uartx` is a zero-dependency ISO C11 serial/UART communication toolkit built from scratch for AI/LLM agents and embedded engineers. One ~105 KiB PGO+LTO native binary provides a scriptable JSON CLI, an auto-spawning persistent multi-session daemon, and a native **Model Context Protocol (MCP `2026-07-28` + `2025-11-25`)** stdio server.

## Why `uartx`

- **Sub-millisecond overhead**: ~0.37 ms CLI cold start (`uartx read --help`), ~59 µs live MCP+PTY echo-safe `expect` RTT, ~27–38 GiB/s ring buffer, ~75–118 GiB/s literal pattern scan, ~0.7–1.0M JSON-RPC ops/s.
- **Zero runtime dependencies**: Pure C11 with thin OS HALs for Linux, macOS, BSD, and Windows across x86_64, ARM64, and RISC-V.
- **Persistent sessions across stateless tool calls**: Background `poll()` daemon keeps up to 64 ports open with 256 KiB cursor-tracked ring buffers, auto-reconnect with exponential backoff, live `tail --follow` monitoring, and optional RX or bidirectional (`--capture-tx`) capture logs.
- **Built for real-world hardware consoles**: Non-destructive `--at-tail` cursor jump (drains RX and snapshots head *before* TX so noisy boot backlogs never pollute command responses), `--skip-echo` + `--anchor-line` prompt matching (so echoed commands never false-match `#`/`>` prompts), multiline `batch` workflows with exact line/column JSON diagnostics, and per-subcommand `--help` independent of daemon/session state.
- **Token-efficient by design**: Cursor-based incremental reads, combined write+read (`--read-ms`), multi-pattern `expect`, in-buffer `search` without dumping full logs, ANSI stripping, UTF-8-safe `\u00XX` JSON escaping (even on binary baud-mismatch noise), and atomic multi-step `batch` workflows with per-step ACKs.
- **Hardware-aware discovery & resets**: Enriches discovered ports with an $O(\log N)$ USB VID/PID database (FTDI, CP210x, CH340/CH343/CH9102, PL2303, ESP32-S2/S3/C3/C6, STM32/ST-Link, RP2040/RP2350, Arduino, SEGGER J-Link, Nordic, Black Magic Probe) and one-shot reset/bootloader sequences.

## Build & Install

```bash
make release        # Build portable optimized binary -> build/uartx
make pgo            # Build PGO + LTO optimized binary -> build/uartx-pgo
make test           # Run ASan/UBSan unit/property/fuzz tests + E2E PTY/daemon/MCP tests
make bench          # Run microbenchmark suite
make install        # Install to /usr/local/bin/uartx
make uninstall      # Stop daemon and remove binary
```


> **Upgrading `uartx` safely?** Run `uartx daemon status` to check `pid`, `active_sessions`, and `version_mismatch`. Run `uartx daemon restart` to upgrade safely once active sessions are closed (it refuses to interrupt live sessions unless `--force` is passed).

## AI Agent Integration

- **Drop-in prompt instructions**: Copy [`AI_INSTRUCTIONS.md`](AI_INSTRUCTIONS.md) directly into your `AGENTS.md`, `CLAUDE.md`, `GEMINI.md`, `.cursorrules`, or system prompt.
- **Agent Skill**: Install [`skills/uartx/SKILL.md`](skills/uartx/SKILL.md) into your harness's skills directory (e.g., `.claude/skills/uartx/`, `.gemini/skills/uartx/`, or `.codex/skills/uartx/`).
- **MCP Server**: Register `uartx mcp` (in-process) or `uartx mcp --daemon` (shared sessions with CLI):

```json
{
  "mcpServers": {
    "uartx": {
      "command": "/usr/local/bin/uartx",
      "args": ["mcp", "--daemon"]
    }
  }
}
```

Supports **MCP `2026-07-28`** (`server/discover`, `resultType: "complete"`, explicit `session_id` handles) and backward-compatible **`2025-11-25` / `2025-03-26` / `2024-11-05`** (`initialize`, `notifications/initialized`, `ping`).

## CLI Reference

Every CLI command outputs compact single-line JSON (except `tail` in default plain text mode; pass `--json` for NDJSON) and supports `<command> --help` / `-h` independently of daemon or session state. All commands accept optional `--socket PATH` before the subcommand.

| Command | Usage |
| --- | --- |
| Subcommand help | `uartx <command> --help` (works without daemon or open sessions) |
| Discover ports | `uartx discover` |
| Open session | `uartx open <port> [--baud N] [--id ID] [--parity none\|odd\|even] [--flow none\|hw\|sw] [--capture FILE] [--capture-tx] [--capture-timestamps] [--no-reconnect]` |
| List sessions | `uartx sessions` |
| Close session | `uartx close <session_id>` |
| Send (+ optional read) | `uartx send <session_id> <data> [--enc utf8\|hex\|base64] [--eol crlf\|lf\|cr\|none] [--at-tail] [--read-ms N] [--idle-ms N]` |
| Incremental read | `uartx read <session_id> [--timeout-ms N] [--idle-ms N] [--cursor N] [--at-tail] [--peek] [--enc utf8\|hex\|base64]` |
| Live tail / monitor | `uartx tail <session_id> [--bytes N] [--follow\|-f] [--timeout-ms N] [--idle-ms N] [--enc utf8\|hex\|base64] [--raw] [--json]` |
| Expect pattern | `uartx expect <session_id> <pattern> [--send DATA] [--eol crlf\|lf\|cr\|none] [--mode literal\|regex\|glob] [--at-tail] [--skip-echo] [--anchor-line] [--timeout-ms N]` |
| Search history | `uartx search <session_id> <pattern> [--mode literal\|regex\|glob] [--max-hits N]` |
| Modem control | `uartx control <session_id> [--dtr 0\|1] [--rts 0\|1] [--break] [--flush-rx] [--flush-tx] [--reset PROFILE]` |
| Hardware reset | `uartx reset <session_id> <esp32\|esp32_boot\|arduino\|rp2040_boot\|stm32_boot\|dtr\|rts\|break>` |
| Batch workflow | `uartx batch <json_file_or_->` (accepts multiline JSON `{"steps":[...]}` or bare `[...]`) |
| Daemon control | `uartx daemon` / `uartx daemon status` / `uartx daemon stop` / `uartx daemon restart [--force]` |
| MCP server | `uartx mcp [--daemon]` |


### Exit Codes & JSON Contract

Every CLI command (including `daemon stop`, `daemon status`, and `daemon restart`) outputs valid UTF-8 JSON (except `tail` in plain-text mode; pass `--json` for NDJSON) with consistent exit codes:

- **`0`**: Success (`"ok": true`; for `batch`, `"ok": true` and `"all_ok": true`).
- **`1`**: Operational/runtime failure (`not_found`, `busy`, `io_error`, `disconnected`, `limit_exceeded`, or `batch` with `"all_ok": false`).
- **`2`**: Usage, argument, or parse error (`invalid_argument` or `parse_error`, including invalid JSON, invalid regex, invalid hex, invalid reset profile, or non-numeric flags).

### Verified Examples

**1. Interactive U-Boot / shell prompt (stale-backlog & echo safe):**
```bash
uartx expect ub "#" --send "bootm" --eol lf --at-tail --skip-echo --anchor-line --timeout-ms 5000
```

**2. Send a command after a noisy boot without losing boot history:**
```bash
uartx send d1 "AT" --eol crlf --at-tail --read-ms 300 --idle-ms 50
uartx search d1 "ERR|panic" --mode regex   # full boot log still intact in ring buffer
```

**3. Live serial monitoring without file capture:**
```bash
uartx tail d1 --bytes 4096 --follow --timeout-ms 10000 --idle-ms 2000
```

**4. Opt-in bidirectional capture (timestamps, `>>>`/`<<<` markers, binary-safe `\xNN` escaping):**
```bash
uartx open /dev/ttyUSB0 --baud 115200 --id d1 --capture session.log --capture-tx
```
*(TX capture is strictly opt-in and off by default so passwords/secrets are never logged unintentionally.)*

**5. Multiline atomic batch workflow (or bare JSON array `[...]`):**
```bash
uartx batch - << 'EOF'
{
  "stop_on_error": true,
  "steps": [
    {"op": "control", "session_id": "esp0", "flush_rx": true, "reset": "esp32"},
    {"op": "expect",  "session_id": "esp0", "patterns": ["ready>", "panic", "Guru Meditation"], "timeout_ms": 5000},
    {"op": "expect",  "session_id": "esp0", "data": "AT", "eol": "crlf", "pattern": "OK", "at_tail": true, "timeout_ms": 1000}
  ]
}
EOF
```

## Architecture & Performance

- `include/uartx/` & `src/`: Modular C11 (`types`, `time_util`, `ringbuf`, `usb_db`, `codec`, `json`, `matcher`, `hal_posix`, `hal_win32`, `session`, `dispatch`, `ipc`, `mcp`, `cli`).
- `tests/`: ASan/UBSan unit, property-based (50k ring-buffer ops), and adversarial fuzz tests (70k codec/JSON inputs + exact line/col parser diagnostics) plus live PTY E2E tests for CLI, daemon, all 6 field regressions, and MCP.
- `perf-results/REPORT.md`: Full profiling methodology, baseline vs. PGO+LTO benchmark tables, and accepted/rejected experiments.
