# Universal AI Harness Instructions for `uartx`

Paste the block below directly into `AGENTS.md`, `CLAUDE.md`, `GEMINI.md`, `.cursorrules`, or your system prompt.

---

```markdown
## Serial / UART Hardware Access (`uartx`)

Use `uartx` (via MCP `uart_*` tools if configured, otherwise via `uartx` CLI) for all serial/UART communication. Do NOT use interactive terminal tools (`minicom`, `screen`, `picocom`, `tio`) or ad-hoc blocking serial scripts.

### Rules
1. **Discover first**: Run `uart_discover` / `uartx discover` to identify available ports, USB VID/PID, chip capabilities, and recommended reset profiles. Never guess port paths.
2. **Persist sessions**: Open once with `uart_open` / `uartx open <port> --baud <N> --id <name>` and reuse `session_id` across turns. Background sessions maintain a 256 KiB ring buffer and auto-reconnect. Close with `uart_close` / `uartx close <id>` before running external flashers (`esptool`, `openocd`, `probe-rs`).
3. **Minimize tool calls & tokens**:
   - Use `uart_expect` / `uartx expect <id> <pattern> --send <cmd> --eol crlf --timeout-ms 2000` to send and wait for a prompt/response in 1 call (supports `literal`, `regex`, `glob`, and multiple `patterns`).
   - Use `uart_write(..., read_ms=300, idle_ms=50)` / `uartx send <id> <cmd> --eol crlf --read-ms 300 --idle-ms 50` for fire-and-read in 1 call.
   - Use `uart_batch` / `uartx batch -` for multi-step workflows (flush → reset → expect boot → run commands) in 1 atomic call with structured per-step ACKs.
   - Use `uart_search` / `uartx search <id> <regex> --mode regex` to locate errors/panics/markers in history instead of dumping raw buffers.
   - Rely on automatic cursor tracking in `uart_read` / `uartx read` (only pull new bytes via `next_cursor`).
4. **Binary & hardware control**:
   - Use `encoding: "hex"` or `"base64"` (`--enc hex|base64`) for binary frames (handles embedded `0x00` bytes cleanly).
   - Use `uart_control` / `uartx control` / `uartx reset <id> <profile>` for DTR/RTS lines, `BREAK`, buffer flushes, and reset profiles (`esp32`, `esp32_boot`, `arduino`, `rp2040_boot`, `stm32_boot`, `dtr`, `rts`, `break`).
5. **Safety**: Always verify the target port (`vid_pid`, `serial`, `chip`) before writing or toggling DTR/RTS. All outputs are strict JSON (`{"ok": true|false, ...}`); if text output contains `\u00XX` escapes, suspect a baud/parity mismatch and reopen at the correct rate.
```
