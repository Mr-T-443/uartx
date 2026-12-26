# `uartx` — AI-Native High-Performance UART CLI, Daemon & MCP Toolkit

`uartx` is a zero-dependency ISO C11 serial/UART communication toolkit built from scratch for AI/LLM agents and embedded engineers. One ~97 KiB native binary provides a scriptable JSON CLI, an auto-spawning persistent multi-session daemon, and a native **Model Context Protocol (MCP `2026-07-28` + `2025-11-25`)** stdio server.

## Why `uartx`

- **Sub-millisecond overhead**: ~0.56 ms CLI cold start, ~43 µs live MCP+PTY `expect` RTT, ~38 GiB/s ring buffer, ~118 GiB/s literal pattern scan, ~1M JSON-RPC ops/s.
- **Zero runtime dependencies**: Pure C11 with thin OS HALs for Linux, macOS, BSD, and Windows across x86_64, ARM64, and RISC-V.
- **Persistent sessions across stateless tool calls**: Background `poll()` daemon keeps up to 64 ports open with 256 KiB cursor-tracked ring buffers, auto-reconnect with exponential backoff, and optional capture logs.
- **Token-efficient by design**: Cursor-based incremental reads (never re-read old logs), combined write+read (`--read-ms`), multi-pattern `expect`, in-buffer `search` without dumping full logs, ANSI stripping, UTF-8-safe JSON escaping (even on binary baud-mismatch noise), and atomic multi-step `batch` workflows with per-step ACKs.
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

Every CLI command outputs compact single-line JSON (all commands accept optional `--socket PATH` before the subcommand).

| Command | Usage |
| --- | --- |
| Discover ports | `uartx discover` |
| Open session | `uartx open <port> [--baud N] [--id ID] [--parity none\|odd\|even] [--flow none\|hw\|sw] [--capture FILE] [--no-reconnect]` |
| List sessions | `uartx sessions` |
| Close session | `uartx close <session_id>` |
| Send (+ optional read) | `uartx send <session_id> <data> [--enc utf8\|hex\|base64] [--eol crlf\|lf\|cr\|none] [--read-ms N] [--idle-ms N]` |
| Incremental read | `uartx read <session_id> [--timeout-ms N] [--idle-ms N] [--cursor N] [--peek] [--enc utf8\|hex\|base64]` |
| Expect pattern | `uartx expect <session_id> <pattern> [--send DATA] [--eol crlf\|lf\|cr\|none] [--mode literal\|regex\|glob] [--timeout-ms N]` |
| Search history | `uartx search <session_id> <pattern> [--mode literal\|regex\|glob] [--max-hits N]` |
| Modem control | `uartx control <session_id> [--dtr 0\|1] [--rts 0\|1] [--break] [--flush-rx] [--flush-tx] [--reset PROFILE]` |
| Hardware reset | `uartx reset <session_id> <esp32\|esp32_boot\|arduino\|rp2040_boot\|stm32_boot\|dtr\|rts\|break>` |
| Batch workflow | `uartx batch <json_file_or_->` |
| Daemon control | `uartx daemon` / `uartx daemon stop` |
| MCP server | `uartx mcp [--daemon]` |

### Batch Example

```bash
uartx batch - << 'EOF'
{
  "stop_on_error": true,
  "steps": [
    {"op": "control", "session_id": "esp0", "flush_rx": true, "reset": "esp32"},
    {"op": "expect",  "session_id": "esp0", "patterns": ["ready>", "panic", "Guru Meditation"], "timeout_ms": 5000},
    {"op": "expect",  "session_id": "esp0", "data": "status", "eol": "\r\n", "pattern": "OK", "timeout_ms": 1000}
  ]
}
EOF
```

## Architecture & Performance

- `include/uartx/` & `src/`: Modular C11 (`types`, `time_util`, `ringbuf`, `usb_db`, `codec`, `json`, `matcher`, `hal_posix`, `hal_win32`, `session`, `dispatch`, `ipc`, `mcp`, `cli`).
- `tests/`: ASan/UBSan unit, property-based (50k ring-buffer ops), and adversarial fuzz tests (70k codec/JSON inputs) plus live PTY E2E tests for CLI, daemon, and MCP.
- `perf-results/REPORT.md`: Full profiling methodology, baseline vs. PGO+LTO benchmark tables, and accepted/rejected experiments.
