#if !defined(_WIN32)
#define _POSIX_C_SOURCE 200809L
#include <signal.h>
#endif

#include "uartx/codec.h"
#include "uartx/hal.h"
#include "uartx/ipc.h"
#include "uartx/mcp.h"
#include "uartx/session.h"
#include "uartx/time_util.h"
#include "uartx/types.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#if !defined(_WIN32)
static volatile sig_atomic_t g_tail_stop = 0;
static void on_tail_sig(int sig) { (void)sig; g_tail_stop = 1; }
#endif

static void print_usage(void) {
    fputs(
        "uartx " UARTX_VERSION " - AI-native high-performance UART CLI, daemon & MCP toolkit\n"
        "\n"
        "Usage:\n"
        "  uartx [--socket PATH] <command> [options]\n"
        "\n"
        "Run 'uartx <command> --help' for detailed command options.\n"
        "\n"
        "Global Options:\n"
        "  --socket PATH      Override daemon IPC socket path\n"
        "  -h, --help         Show this help message\n"
        "  --version          Print version and exit\n"
        "\n"
        "Commands:\n"
        "  discover           List serial ports, USB chips & capabilities\n"
        "  open <port>        Open a persistent serial session\n"
        "  close <id>         Close a persistent session\n"
        "  sessions           List active persistent sessions\n"
        "  send <id> <data>   Write payload (with optional --at-tail / --read-ms)\n"
        "  read <id>          Incremental cursor read (--at-tail / --peek / --enc)\n"
        "  tail <id>          Show recent bytes or stream live (--follow)\n"
        "  expect <id> <pat>  Wait for pattern (--send / --skip-echo / --anchor-line)\n"
        "  search <id> <pat>  Search buffered history (--mode literal|regex|glob)\n"
        "  control <id>       Set DTR/RTS, send BREAK, flush RX/TX, or reset\n"
        "  reset <id> <prof>  Run a hardware reset/bootloader profile\n"
        "  batch <file|->     Execute multi-step JSON batch (up to 256 steps)\n"
        "  daemon [cmd]       Manage daemon (status | stop | restart [--force])\n"
        "  mcp [--daemon]     Run the MCP (2026-07-28 + 2025-11-25) stdio server\n"
        "  version            Print version and exit\n"
        "\n"
        "Reset Profiles:\n"
        "  esp32, esp32_boot, arduino, rp2040_boot, stm32_boot, dtr, rts, break\n",
        stdout);
}

static bool has_help_flag(int argc, char **argv) {
    for (int i = 0; i < argc; i++) {
        if (strcmp(argv[i], "--") == 0) break;
        if (strcmp(argv[i], "-h") == 0 || strcmp(argv[i], "--help") == 0) return true;
    }
    return false;
}

static void print_subcommand_help(const char *cmd) {
    static const struct { const char *name; const char *help; } k_help[] = {
        {"discover", "Usage: uartx discover\n  Discover all serial ports, USB VID/PID, chip capabilities & reset profiles.\n"},
        {"open",     "Usage: uartx open <port> [options]\n"
                     "  --baud N              Baud rate (default: 115200)\n"
                     "  --id ID               Custom session ID (default: s1, s2, ...)\n"
                     "  --parity none|odd|even\n"
                     "  --flow none|hw|sw\n"
                     "  --capture FILE        Log RX bytes to file\n"
                     "  --capture-timestamps  Prefix capture entries with UTC ms timestamps & direction\n"
                     "  --capture-tx          Opt-in bidirectional TX/RX capture (>>> / <<<, binary-safe)\n"
                     "  --no-reconnect        Disable automatic reconnection on disconnect\n"},
        {"close",    "Usage: uartx close <session_id>\n  Close persistent session and release serial port.\n"},
        {"sessions", "Usage: uartx sessions\n  List active sessions, states, byte counters, and cursors.\n"},
        {"send",     "Usage: uartx send <session_id> <data> [options]\n"
                     "  --enc utf8|hex|base64 Payload encoding (default: utf8)\n"
                     "  --eol crlf|lf|cr|none Append line ending (utf8 mode)\n"
                     "  --at-tail             Race-free jump to head cursor BEFORE TX (ignores stale backlog)\n"
                     "  --read-ms N           Read response for up to N ms immediately after writing\n"
                     "  --idle-ms N           Stop inline read after N ms of quiet (default: 100)\n"},
        {"read",     "Usage: uartx read <session_id> [options]\n"
                     "  --timeout-ms N        Max wait for bytes (default: 250)\n"
                     "  --idle-ms N           Stop after N ms of quiet once bytes arrive (default: 100)\n"
                     "  --cursor N            Read starting from explicit byte cursor\n"
                     "  --at-tail             Ignore backlog; wait only for new bytes arriving now\n"
                     "  --peek                Do not advance session's default cursor\n"
                     "  --enc utf8|hex|base64 Output encoding (default: utf8)\n"},
        {"tail",     "Usage: uartx tail <session_id> [options]\n"
                     "  --bytes N             Show last N bytes from ring buffer (default: 4096)\n"
                     "  --follow, -f          Stream live incoming bytes continuously\n"
                     "  --timeout-ms N        Stop --follow after N ms (0 = until Ctrl-C)\n"
                     "  --idle-ms N           Stop --follow after N ms of quiet (0 = disabled)\n"
                     "  --enc utf8|hex|base64 Output encoding (default: utf8)\n"
                     "  --raw                 Preserve ANSI escape sequences\n"
                     "  --json                Emit JSON chunks instead of raw text\n"},
        {"expect",   "Usage: uartx expect <session_id> <pattern> [options]\n"
                     "  --send DATA           Send command before waiting for pattern\n"
                     "  --eol crlf|lf|cr|none Line ending for --send\n"
                     "  --mode literal|regex|glob  Match mode (default: literal)\n"
                     "  --skip-echo           Skip echoed command line before matching\n"
                     "  --anchor-line         Only match pattern at start of a line (prevents mid-line false prompts)\n"
                     "  --at-tail             Ignore prior backlog (default for expect)\n"
                     "  --timeout-ms N        Max wait in ms (default: 2000)\n"},
        {"search",   "Usage: uartx search <session_id> <pattern> [options]\n"
                     "  --mode literal|regex|glob  Search mode (default: literal)\n"
                     "  --max-hits N          Maximum matching lines to return (default: 50)\n"},
        {"control",  "Usage: uartx control <session_id> [options]\n"
                     "  --dtr 0|1             Set/clear DTR line\n"
                     "  --rts 0|1             Set/clear RTS line\n"
                     "  --break               Send UART BREAK signal\n"
                     "  --flush-rx            Flush RX buffer & ring buffer\n"
                     "  --flush-tx            Flush TX buffer\n"
                     "  --reset PROFILE       Execute hardware reset profile\n"},
        {"reset",    "Usage: uartx reset <session_id> <profile>\n"
                     "  Profiles: esp32, esp32_boot, arduino, rp2040_boot, stm32_boot, dtr, rts, break\n"},
        {"batch",    "Usage: uartx batch <json_file_or_->\n"
                     "  Execute JSON {\"steps\":[...]} or [...] atomically with per-step ACKs.\n"
                     "  Supports multiline JSON and reports exact line/col on syntax errors.\n"},
        {"daemon",   "Usage: uartx daemon [status|stop|restart [--force]]\n  Run daemon, inspect status/version, stop (JSON), or restart safely (--force overrides active sessions).\n"},
        {"mcp",      "Usage: uartx mcp [--daemon]\n  Run MCP 2026-07-28 + 2025-11-25 stdio server (--daemon shares CLI sessions).\n"}
    };
    for (size_t i = 0u; i < sizeof(k_help) / sizeof(k_help[0]); i++) {
        if (strcmp(cmd, k_help[i].name) == 0) {
            fputs(k_help[i].help, stdout);
            return;
        }
    }
    print_usage();
}

static int emit_cli_arg_err(const char *cmd, const char *detail) {
    uartx_strbuf_t sb;
    uartx_sb_init(&sb);
    uartx_sb_append_str(&sb, "{\"ok\":false,\"error\":\"invalid_argument\",\"detail\":");
    uartx_sb_append_json_cstr(&sb, detail);
    uartx_sb_append_str(&sb, ",\"hint\":\"run 'uartx ");
    uartx_sb_append_str(&sb, cmd);
    uartx_sb_append_str(&sb, " --help'\"}");
    fprintf(stdout, "%s\n", sb.data != NULL ? sb.data : "{}");
    uartx_sb_free(&sb);
    return 2;
}

static bool parse_bool_flag(const char *s, bool *out) {
    if (s == NULL) return false;
    if (strcmp(s, "1") == 0 || strcmp(s, "true") == 0) { *out = true; return true; }
    if (strcmp(s, "0") == 0 || strcmp(s, "false") == 0) { *out = false; return true; }
    return false;
}

static bool parse_u64_flag(const char *s, uint64_t *out) {
    if (s == NULL || s[0] == '\0' || s[0] == '-' || s[0] == '+') return false;
    char *end = NULL;
    unsigned long long v = strtoull(s, &end, 10);
    if (end == NULL || *end != '\0') return false;
    *out = (uint64_t)v;
    return true;
}

/*
 * Consistent CLI exit code contract:
 *   0 = success (ok:true, and for batch all_ok:true)
 *   2 = usage, argument, or parse error (invalid_argument / parse_error)
 *   1 = operational / runtime error (not_found, busy, io_error, limit_exceeded, batch all_ok:false, etc.)
 */
static int cli_exit_code_from_doc(const uartx_json_val_t *doc) {
    if (doc == NULL) return 1;
    if (!uartx_json_get_bool(doc, "ok", false)) {
        const char *e = uartx_json_get_str(doc, "error", "");
        if (strcmp(e, "invalid_argument") == 0 || strcmp(e, "parse_error") == 0) return 2;
        return 1;
    }
    const uartx_json_val_t *all_ok = uartx_json_obj_get(doc, "all_ok");
    if (all_ok != NULL && all_ok->type == UARTX_JSON_BOOL && !all_ok->as.b) return 1;
    return 0;
}

static int cli_exit_code_from_json(const char *json, size_t len) {
    uartx_json_val_t *doc = NULL;
    if (uartx_json_parse(json, len, &doc) != UARTX_OK) return 1;
    int rc = cli_exit_code_from_doc(doc);
    uartx_json_free(doc);
    return rc;
}

static int run_ipc_json(const char *sock, const uartx_strbuf_t *req) {
    uartx_strbuf_t resp;
    uartx_sb_init(&resp);
    uartx_err_t err = uartx_ipc_call(sock, req->data, req->len, &resp, true);
    if (err != UARTX_OK) {
        fprintf(stdout, "{\"ok\":false,\"error\":\"%s\"}\n", uartx_err_str(err));
        uartx_sb_free(&resp);
        return 1;
    }
    fprintf(stdout, "%.*s\n", (int)resp.len, resp.data != NULL ? resp.data : "{}");
    int rc = cli_exit_code_from_json(resp.data != NULL ? resp.data : "{}", resp.len);
    uartx_sb_free(&resp);
    return rc;
}

static int cmd_discover(void) {
    uartx_mgr_t mgr;
    uartx_mgr_init(&mgr);
    uartx_strbuf_t out;
    uartx_sb_init(&out);
    uartx_err_t err = uartx_dispatch_op(&mgr, "discover", NULL, &out);
    fprintf(stdout, "%.*s\n", (int)out.len, out.data != NULL ? out.data : "{}");
    uartx_sb_free(&out);
    uartx_mgr_destroy(&mgr);
    return err == UARTX_OK ? 0 : 1;
}

static int cmd_open(const char *sock, int argc, char **argv) {
    if (argc < 1) return emit_cli_arg_err("open", "missing required <port>");
    uartx_strbuf_t req;
    uartx_sb_init(&req);
    uartx_sb_append_str(&req, "{\"op\":\"open\",\"args\":{\"port\":");
    uartx_sb_append_json_cstr(&req, argv[0]);
    for (int i = 1; i < argc; i++) {
        if (strcmp(argv[i], "--baud") == 0 && i + 1 < argc) {
            uint64_t nv = 0u; if (!parse_u64_flag(argv[++i], &nv)) { uartx_sb_free(&req); return emit_cli_arg_err("open", argv[i]); } uartx_sb_append_str(&req, ",\"baud\":"); uartx_sb_append_u64(&req, nv);
        } else if (strcmp(argv[i], "--id") == 0 && i + 1 < argc) {
            uartx_sb_append_str(&req, ",\"session_id\":"); uartx_sb_append_json_cstr(&req, argv[++i]);
        } else if (strcmp(argv[i], "--parity") == 0 && i + 1 < argc) {
            uartx_sb_append_str(&req, ",\"parity\":"); uartx_sb_append_json_cstr(&req, argv[++i]);
        } else if (strcmp(argv[i], "--flow") == 0 && i + 1 < argc) {
            uartx_sb_append_str(&req, ",\"flow\":"); uartx_sb_append_json_cstr(&req, argv[++i]);
        } else if (strcmp(argv[i], "--capture") == 0 && i + 1 < argc) {
            uartx_sb_append_str(&req, ",\"capture_file\":"); uartx_sb_append_json_cstr(&req, argv[++i]);
        } else if (strcmp(argv[i], "--capture-timestamps") == 0) {
            uartx_sb_append_str(&req, ",\"capture_timestamps\":true");
        } else if (strcmp(argv[i], "--capture-tx") == 0) {
            uartx_sb_append_str(&req, ",\"capture_tx\":true");
        } else if (strcmp(argv[i], "--no-reconnect") == 0) {
            uartx_sb_append_str(&req, ",\"auto_reconnect\":false");
        } else {
            uartx_sb_free(&req);
            return emit_cli_arg_err("open", argv[i]);
        }
    }
    uartx_sb_append_str(&req, "}}");
    int rc = run_ipc_json(sock, &req);
    uartx_sb_free(&req);
    return rc;
}

static int cmd_send(const char *sock, int argc, char **argv) {
    if (argc < 2) return emit_cli_arg_err("send", "requires <session_id> <data>");
    uartx_strbuf_t req;
    uartx_sb_init(&req);
    uartx_sb_append_str(&req, "{\"op\":\"write\",\"args\":{\"session_id\":");
    uartx_sb_append_json_cstr(&req, argv[0]);
    uartx_sb_append_str(&req, ",\"data\":");
    uartx_sb_append_json_cstr(&req, argv[1]);
    for (int i = 2; i < argc; i++) {
        if (strcmp(argv[i], "--enc") == 0 && i + 1 < argc) {
            uartx_sb_append_str(&req, ",\"encoding\":"); uartx_sb_append_json_cstr(&req, argv[++i]);
        } else if (strcmp(argv[i], "--eol") == 0 && i + 1 < argc) {
            {
            const char *ev = argv[++i];
            if (!uartx_eol_resolve(ev, NULL, NULL)) { uartx_sb_free(&req); return emit_cli_arg_err("send", ev); }
            uartx_sb_append_str(&req, ",\"eol\":"); uartx_sb_append_json_cstr(&req, ev);
        }
        } else if (strcmp(argv[i], "--read-ms") == 0 && i + 1 < argc) {
            uint64_t nv = 0u; if (!parse_u64_flag(argv[++i], &nv)) { uartx_sb_free(&req); return emit_cli_arg_err("send", argv[i]); } uartx_sb_append_str(&req, ",\"read_ms\":"); uartx_sb_append_u64(&req, nv);
        } else if (strcmp(argv[i], "--idle-ms") == 0 && i + 1 < argc) {
            uint64_t nv = 0u; if (!parse_u64_flag(argv[++i], &nv)) { uartx_sb_free(&req); return emit_cli_arg_err("send", argv[i]); } uartx_sb_append_str(&req, ",\"idle_ms\":"); uartx_sb_append_u64(&req, nv);
        } else if (strcmp(argv[i], "--at-tail") == 0) {
            uartx_sb_append_str(&req, ",\"at_tail\":true");
        } else {
            uartx_sb_free(&req);
            return emit_cli_arg_err("send", argv[i]);
        }
    }
    uartx_sb_append_str(&req, "}}");
    int rc = run_ipc_json(sock, &req);
    uartx_sb_free(&req);
    return rc;
}

static int cmd_read(const char *sock, int argc, char **argv) {
    if (argc < 1) return emit_cli_arg_err("read", "requires <session_id>");
    uartx_strbuf_t req;
    uartx_sb_init(&req);
    uartx_sb_append_str(&req, "{\"op\":\"read\",\"args\":{\"session_id\":");
    uartx_sb_append_json_cstr(&req, argv[0]);
    for (int i = 1; i < argc; i++) {
        if (strcmp(argv[i], "--timeout-ms") == 0 && i + 1 < argc) {
            uint64_t nv = 0u; if (!parse_u64_flag(argv[++i], &nv)) { uartx_sb_free(&req); return emit_cli_arg_err("read", argv[i]); } uartx_sb_append_str(&req, ",\"timeout_ms\":"); uartx_sb_append_u64(&req, nv);
        } else if (strcmp(argv[i], "--idle-ms") == 0 && i + 1 < argc) {
            uint64_t nv = 0u; if (!parse_u64_flag(argv[++i], &nv)) { uartx_sb_free(&req); return emit_cli_arg_err("send", argv[i]); } uartx_sb_append_str(&req, ",\"idle_ms\":"); uartx_sb_append_u64(&req, nv);
        } else if (strcmp(argv[i], "--cursor") == 0 && i + 1 < argc) {
            uint64_t nv = 0u; if (!parse_u64_flag(argv[++i], &nv)) { uartx_sb_free(&req); return emit_cli_arg_err("read", argv[i]); } uartx_sb_append_str(&req, ",\"cursor\":"); uartx_sb_append_u64(&req, nv);
        } else if (strcmp(argv[i], "--enc") == 0 && i + 1 < argc) {
            uartx_sb_append_str(&req, ",\"encoding\":"); uartx_sb_append_json_cstr(&req, argv[++i]);
        } else if (strcmp(argv[i], "--peek") == 0) {
            uartx_sb_append_str(&req, ",\"peek\":true");
        } else if (strcmp(argv[i], "--at-tail") == 0) {
            uartx_sb_append_str(&req, ",\"at_tail\":true");
        } else {
            uartx_sb_free(&req);
            return emit_cli_arg_err("read", argv[i]);
        }
    }
    uartx_sb_append_str(&req, "}}");
    int rc = run_ipc_json(sock, &req);
    uartx_sb_free(&req);
    return rc;
}

static int tail_emit_chunk(const uartx_json_val_t *doc, bool json_mode) {
    if (json_mode) {
        uartx_strbuf_t s;
        uartx_sb_init(&s);
        uartx_json_serialize(doc, &s);
        fprintf(stdout, "%.*s\n", (int)s.len, s.data != NULL ? s.data : "{}");
        fflush(stdout);
        uartx_sb_free(&s);
        return 0;
    }
    const uartx_json_val_t *dv = uartx_json_obj_get(doc, "data");
    if (dv != NULL && dv->type == UARTX_JSON_STRING && dv->as.str.len > 0u) {
        (void)fwrite(dv->as.str.s, 1u, dv->as.str.len, stdout);
        fflush(stdout);
    }
    return 0;
}

typedef struct {
    const char *sid;
    uint64_t    bytes;
    bool        follow;
    bool        json_mode;
    bool        strip_ansi;
    uint32_t    timeout_ms;
    uint32_t    idle_ms;
    const char *enc;
} tail_opts_t;

static int tail_parse_args(int argc, char **argv, tail_opts_t *o) {
    if (argc < 1) return emit_cli_arg_err("tail", "requires <session_id>");
    o->sid = argv[0];
    o->bytes = 4096u;
    o->follow = false;
    o->json_mode = false;
    o->strip_ansi = true;
    o->timeout_ms = 0u;
    o->idle_ms = 0u;
    o->enc = "utf8";
    for (int i = 1; i < argc; i++) {
        if (strcmp(argv[i], "--bytes") == 0 && i + 1 < argc) { if (!parse_u64_flag(argv[++i], &o->bytes)) return emit_cli_arg_err("tail", argv[i]); }
        else if (strcmp(argv[i], "--follow") == 0 || strcmp(argv[i], "-f") == 0) o->follow = true;
        else if (strcmp(argv[i], "--timeout-ms") == 0 && i + 1 < argc) { uint64_t nv = 0u; if (!parse_u64_flag(argv[++i], &nv)) return emit_cli_arg_err("tail", argv[i]); o->timeout_ms = (uint32_t)nv; }
        else if (strcmp(argv[i], "--idle-ms") == 0 && i + 1 < argc) { uint64_t nv = 0u; if (!parse_u64_flag(argv[++i], &nv)) return emit_cli_arg_err("tail", argv[i]); o->idle_ms = (uint32_t)nv; }
        else if (strcmp(argv[i], "--enc") == 0 && i + 1 < argc) o->enc = argv[++i];
        else if (strcmp(argv[i], "--raw") == 0) o->strip_ansi = false;
        else if (strcmp(argv[i], "--json") == 0) o->json_mode = true;
        else return emit_cli_arg_err("tail", argv[i]);
    }
    return 0;
}

static void tail_follow_loop(const char *sock, const tail_opts_t *o, uint64_t cur,
                             uartx_strbuf_t *req, uartx_strbuf_t *resp) {
#if !defined(_WIN32)
    g_tail_stop = 0;
    signal(SIGINT, on_tail_sig);
    signal(SIGTERM, on_tail_sig);
#endif
    uint64_t start = uartx_now_ms();
    uint64_t last_rx = start;
    for (;;) {
#if !defined(_WIN32)
        if (g_tail_stop) break;
#endif
        uint64_t now = uartx_now_ms();
        if (o->timeout_ms > 0u && uartx_timed_out_ms(now, start, o->timeout_ms)) break;
        if (o->idle_ms > 0u && uartx_timed_out_ms(now, last_rx, o->idle_ms)) break;
        uint32_t wait_ms = 100u;
        if (o->timeout_ms > 0u) {
            uint32_t rem = uartx_remaining_ms(now, start, o->timeout_ms);
            if (rem < wait_ms) wait_ms = rem;
        }
        uartx_sb_clear(req);
        uartx_sb_clear(resp);
        uartx_sb_append_str(req, "{\"op\":\"read\",\"args\":{\"session_id\":");
        uartx_sb_append_json_cstr(req, o->sid);
        uartx_sb_append_str(req, ",\"cursor\":");
        uartx_sb_append_u64(req, cur);
        uartx_sb_append_str(req, ",\"peek\":true,\"timeout_ms\":");
        uartx_sb_append_u64(req, wait_ms);
        uartx_sb_append_str(req, ",\"idle_ms\":20,\"encoding\":");
        uartx_sb_append_json_cstr(req, o->enc);
        uartx_sb_append_str(req, ",\"strip_ansi\":");
        uartx_sb_append_str(req, o->strip_ansi ? "true}}" : "false}}");
        if (uartx_ipc_call(sock, req->data, req->len, resp, false) != UARTX_OK) break;
        uartx_json_val_t *doc = NULL;
        if (uartx_json_parse(resp->data, resp->len, &doc) != UARTX_OK) break;
        if (!uartx_json_get_bool(doc, "ok", false)) { uartx_json_free(doc); break; }
        uint64_t got = uartx_json_get_u64(doc, "bytes", 0u);
        cur = uartx_json_get_u64(doc, "next_cursor", cur);
        if (got > 0u) {
            last_rx = uartx_now_ms();
            tail_emit_chunk(doc, o->json_mode);
        }
        uartx_json_free(doc);
    }
}

static int cmd_tail(const char *sock, int argc, char **argv) {
    tail_opts_t o;
    memset(&o, 0, sizeof(o));
    int prc = tail_parse_args(argc, argv, &o);
    if (prc != 0) return prc;

    uartx_strbuf_t req, resp;
    uartx_sb_init(&req);
    uartx_sb_init(&resp);
    uartx_sb_append_str(&req, "{\"op\":\"read\",\"args\":{\"session_id\":");
    uartx_sb_append_json_cstr(&req, o.sid);
    uartx_sb_append_str(&req, ",\"tail_bytes\":");
    uartx_sb_append_u64(&req, o.bytes);
    uartx_sb_append_str(&req, ",\"encoding\":");
    uartx_sb_append_json_cstr(&req, o.enc);
    uartx_sb_append_str(&req, ",\"strip_ansi\":");
    uartx_sb_append_str(&req, o.strip_ansi ? "true}}" : "false}}");

    uartx_err_t err = uartx_ipc_call(sock, req.data, req.len, &resp, true);
    uartx_json_val_t *doc = NULL;
    if (err != UARTX_OK || uartx_json_parse(resp.data, resp.len, &doc) != UARTX_OK) {
        fprintf(stdout, "{\"ok\":false,\"error\":\"%s\"}\n", uartx_err_str(err));
        uartx_sb_free(&req); uartx_sb_free(&resp);
        return 1;
    }
    if (!uartx_json_get_bool(doc, "ok", false)) {
        fprintf(stdout, "%.*s\n", (int)resp.len, resp.data);
        int erc = cli_exit_code_from_doc(doc);
        uartx_json_free(doc); uartx_sb_free(&req); uartx_sb_free(&resp);
        return erc;
    }
    uint64_t cur = uartx_json_get_u64(doc, "next_cursor", 0u);
    tail_emit_chunk(doc, o.json_mode);
    uartx_json_free(doc);

    if (o.follow) tail_follow_loop(sock, &o, cur, &req, &resp);
    uartx_sb_free(&req);
    uartx_sb_free(&resp);
    return 0;
}

static int cmd_expect(const char *sock, int argc, char **argv) {
    if (argc < 2) return emit_cli_arg_err("expect", "requires <session_id> <pattern>");
    uartx_strbuf_t req;
    uartx_sb_init(&req);
    uartx_sb_append_str(&req, "{\"op\":\"expect\",\"args\":{\"session_id\":");
    uartx_sb_append_json_cstr(&req, argv[0]);
    uartx_sb_append_str(&req, ",\"pattern\":");
    uartx_sb_append_json_cstr(&req, argv[1]);
    for (int i = 2; i < argc; i++) {
        if (strcmp(argv[i], "--send") == 0 && i + 1 < argc) {
            uartx_sb_append_str(&req, ",\"data\":"); uartx_sb_append_json_cstr(&req, argv[++i]);
        } else if (strcmp(argv[i], "--eol") == 0 && i + 1 < argc) {
            {
            const char *ev = argv[++i];
            if (!uartx_eol_resolve(ev, NULL, NULL)) { uartx_sb_free(&req); return emit_cli_arg_err("expect", ev); }
            uartx_sb_append_str(&req, ",\"eol\":"); uartx_sb_append_json_cstr(&req, ev);
        }
        } else if (strcmp(argv[i], "--mode") == 0 && i + 1 < argc) {
            uartx_sb_append_str(&req, ",\"mode\":"); uartx_sb_append_json_cstr(&req, argv[++i]);
        } else if (strcmp(argv[i], "--timeout-ms") == 0 && i + 1 < argc) {
            uint64_t nv = 0u; if (!parse_u64_flag(argv[++i], &nv)) { uartx_sb_free(&req); return emit_cli_arg_err("read", argv[i]); } uartx_sb_append_str(&req, ",\"timeout_ms\":"); uartx_sb_append_u64(&req, nv);
        } else if (strcmp(argv[i], "--skip-echo") == 0) {
            uartx_sb_append_str(&req, ",\"skip_echo\":true");
        } else if (strcmp(argv[i], "--anchor-line") == 0) {
            uartx_sb_append_str(&req, ",\"anchor_line\":true");
        } else if (strcmp(argv[i], "--at-tail") == 0) {
            uartx_sb_append_str(&req, ",\"at_tail\":true");
        } else {
            uartx_sb_free(&req);
            return emit_cli_arg_err("expect", argv[i]);
        }
    }
    uartx_sb_append_str(&req, "}}");
    int rc = run_ipc_json(sock, &req);
    uartx_sb_free(&req);
    return rc;
}

static int cmd_search(const char *sock, int argc, char **argv) {
    if (argc < 2) return emit_cli_arg_err("search", "requires <session_id> <pattern>");
    uartx_strbuf_t req;
    uartx_sb_init(&req);
    uartx_sb_append_str(&req, "{\"op\":\"search\",\"args\":{\"session_id\":");
    uartx_sb_append_json_cstr(&req, argv[0]);
    uartx_sb_append_str(&req, ",\"pattern\":");
    uartx_sb_append_json_cstr(&req, argv[1]);
    for (int i = 2; i < argc; i++) {
        if (strcmp(argv[i], "--mode") == 0 && i + 1 < argc) {
            uartx_sb_append_str(&req, ",\"mode\":"); uartx_sb_append_json_cstr(&req, argv[++i]);
        } else if (strcmp(argv[i], "--max-hits") == 0 && i + 1 < argc) {
            uint64_t nv = 0u; if (!parse_u64_flag(argv[++i], &nv)) { uartx_sb_free(&req); return emit_cli_arg_err("search", argv[i]); } uartx_sb_append_str(&req, ",\"max_hits\":"); uartx_sb_append_u64(&req, nv);
        } else {
            uartx_sb_free(&req);
            return emit_cli_arg_err("search", argv[i]);
        }
    }
    uartx_sb_append_str(&req, "}}");
    int rc = run_ipc_json(sock, &req);
    uartx_sb_free(&req);
    return rc;
}

static int cmd_control(const char *sock, int argc, char **argv, bool is_reset_shortcut) {
    const char *cname = is_reset_shortcut ? "reset" : "control";
    if (argc < 1 || (is_reset_shortcut && argc < 2)) {
        return emit_cli_arg_err(cname, is_reset_shortcut ? "requires <session_id> <profile>" : "requires <session_id>");
    }
    uartx_strbuf_t req;
    uartx_sb_init(&req);
    uartx_sb_append_str(&req, "{\"op\":\"control\",\"args\":{\"session_id\":");
    uartx_sb_append_json_cstr(&req, argv[0]);
    if (is_reset_shortcut) {
        uartx_sb_append_str(&req, ",\"reset\":");
        uartx_sb_append_json_cstr(&req, argv[1]);
    } else {
        for (int i = 1; i < argc; i++) {
            if (strcmp(argv[i], "--dtr") == 0 && i + 1 < argc) {
                bool bv = false;
                if (!parse_bool_flag(argv[++i], &bv)) { uartx_sb_free(&req); return emit_cli_arg_err("control", argv[i]); }
                uartx_sb_append_str(&req, bv ? ",\"dtr\":true" : ",\"dtr\":false");
            } else if (strcmp(argv[i], "--rts") == 0 && i + 1 < argc) {
                bool bv = false;
                if (!parse_bool_flag(argv[++i], &bv)) { uartx_sb_free(&req); return emit_cli_arg_err("control", argv[i]); }
                uartx_sb_append_str(&req, bv ? ",\"rts\":true" : ",\"rts\":false");
            } else if (strcmp(argv[i], "--break") == 0) {
                uartx_sb_append_str(&req, ",\"break\":true");
            } else if (strcmp(argv[i], "--flush-rx") == 0) {
                uartx_sb_append_str(&req, ",\"flush_rx\":true");
            } else if (strcmp(argv[i], "--flush-tx") == 0) {
                uartx_sb_append_str(&req, ",\"flush_tx\":true");
            } else if (strcmp(argv[i], "--reset") == 0 && i + 1 < argc) {
                uartx_sb_append_str(&req, ",\"reset\":"); uartx_sb_append_json_cstr(&req, argv[++i]);
            } else {
                uartx_sb_free(&req);
                return emit_cli_arg_err("control", argv[i]);
            }
        }
    }
    uartx_sb_append_str(&req, "}}");
    int rc = run_ipc_json(sock, &req);
    uartx_sb_free(&req);
    return rc;
}

static int cmd_batch(const char *sock, int argc, char **argv) {
    if (argc < 1) return emit_cli_arg_err("batch", "requires <json_file_or_->");
    FILE *fp = (strcmp(argv[0], "-") == 0) ? stdin : fopen(argv[0], "rb");
    if (fp == NULL) {
        fprintf(stdout, "{\"ok\":false,\"error\":\"not_found\",\"detail\":\"cannot open batch file\"}\n");
        return 1;
    }
    uartx_strbuf_t body;
    uartx_sb_init(&body);
    char buf[4096];
    size_t n = 0u;
    while ((n = fread(buf, 1u, sizeof(buf), fp)) > 0u) uartx_sb_append_mem(&body, buf, n);
    if (fp != stdin) fclose(fp);

    /* Validate locally with exact line/col diagnostics & re-serialize compactly (no embedded newlines!) */
    uartx_json_val_t *parsed = NULL;
    uartx_json_err_t jerr;
    if (uartx_json_parse_ex(body.data != NULL ? body.data : "", body.len, &parsed, &jerr) != UARTX_OK) {
        uartx_strbuf_t err_sb;
        uartx_sb_init(&err_sb);
        uartx_sb_append_str(&err_sb, "{\"ok\":false,\"error\":\"parse_error\",\"reason\":");
        uartx_sb_append_json_cstr(&err_sb, jerr.reason != NULL ? jerr.reason : "invalid_json");
        uartx_sb_append_str(&err_sb, ",\"expected\":");
        uartx_sb_append_json_cstr(&err_sb, jerr.expected != NULL ? jerr.expected : "valid JSON");
        uartx_sb_append_str(&err_sb, ",\"line\":");
        uartx_sb_append_u64(&err_sb, (uint64_t)jerr.line);
        uartx_sb_append_str(&err_sb, ",\"col\":");
        uartx_sb_append_u64(&err_sb, (uint64_t)jerr.col);
        uartx_sb_append_str(&err_sb, ",\"offset\":");
        uartx_sb_append_u64(&err_sb, (uint64_t)jerr.offset);
        uartx_sb_append_char(&err_sb, '}');
        fprintf(stdout, "%s\n", err_sb.data != NULL ? err_sb.data : "{}");
        uartx_sb_free(&err_sb);
        uartx_sb_free(&body);
        return 2;
    }

    uartx_strbuf_t req;
    uartx_sb_init(&req);
    if (parsed->type == UARTX_JSON_ARRAY) {
        uartx_sb_append_str(&req, "{\"op\":\"batch\",\"args\":{\"steps\":");
        uartx_json_serialize(parsed, &req);
        uartx_sb_append_str(&req, "}}");
    } else {
        uartx_sb_append_str(&req, "{\"op\":\"batch\",\"args\":");
        uartx_json_serialize(parsed, &req);
        uartx_sb_append_char(&req, '}');
    }
    uartx_json_free(parsed);
    uartx_sb_free(&body);

    int rc = run_ipc_json(sock, &req);
    uartx_sb_free(&req);
    return rc;
}

static int cmd_simple_op(const char *sock, const char *op, const char *sid) {
    uartx_strbuf_t req;
    uartx_sb_init(&req);
    uartx_sb_append_str(&req, "{\"op\":");
    uartx_sb_append_json_cstr(&req, op);
    uartx_sb_append_str(&req, ",\"args\":{");
    if (sid != NULL) {
        uartx_sb_append_str(&req, "\"session_id\":");
        uartx_sb_append_json_cstr(&req, sid);
    }
    uartx_sb_append_str(&req, "}}");
    int rc = run_ipc_json(sock, &req);
    uartx_sb_free(&req);
    return rc;
}

static int dispatch_cli_session_cmd(const char *sock, const char *cmd, int rem, char **sub) {
    if (strcmp(cmd, "open") == 0)     return cmd_open(sock, rem, sub);
    if (strcmp(cmd, "send") == 0)     return cmd_send(sock, rem, sub);
    if (strcmp(cmd, "read") == 0)     return cmd_read(sock, rem, sub);
    if (strcmp(cmd, "tail") == 0)     return cmd_tail(sock, rem, sub);
    if (strcmp(cmd, "expect") == 0)   return cmd_expect(sock, rem, sub);
    if (strcmp(cmd, "search") == 0)   return cmd_search(sock, rem, sub);
    if (strcmp(cmd, "control") == 0)  return cmd_control(sock, rem, sub, false);
    if (strcmp(cmd, "reset") == 0)    return cmd_control(sock, rem, sub, true);
    if (strcmp(cmd, "batch") == 0)    return cmd_batch(sock, rem, sub);
    return -1;
}

static int cmd_daemon(const char *sock, int rem, char **sub) {
    if (rem >= 1 && strcmp(sub[0], "stop") == 0) {
        uartx_err_t serr = uartx_ipc_stop(sock);
        if (serr == UARTX_OK) {
            fprintf(stdout, "{\"ok\":true,\"stopped\":true,\"was_running\":true}\n");
            return 0;
        }
        if (serr == UARTX_ERR_DISCONNECTED) {
            fprintf(stdout, "{\"ok\":true,\"stopped\":true,\"was_running\":false}\n");
            return 0;
        }
        fprintf(stdout, "{\"ok\":false,\"error\":\"%s\"}\n", uartx_err_str(serr));
        return 1;
    }
    if (rem >= 1 && strcmp(sub[0], "status") == 0) {
        uartx_strbuf_t resp;
        uartx_sb_init(&resp);
        uartx_err_t perr = uartx_ipc_call(sock, "{\"op\":\"ping\"}", 13u, &resp, false);
        if (perr != UARTX_OK) {
            fprintf(stdout, "{\"ok\":true,\"running\":false,\"cli_version\":\"" UARTX_VERSION "\"}\n");
            uartx_sb_free(&resp);
            return 0;
        }
        uartx_json_val_t *pdoc = NULL;
        const char *dver = "unknown";
        uint64_t pid = 0u, active = 0u;
        if (uartx_json_parse(resp.data, resp.len, &pdoc) == UARTX_OK) {
            dver = uartx_json_get_str(pdoc, "version", "unknown");
            pid = uartx_json_get_u64(pdoc, "pid", 0u);
            active = uartx_json_get_u64(pdoc, "active_sessions", 0u);
        }
        bool mismatch = (strcmp(dver, UARTX_VERSION) != 0);
        fprintf(stdout, "{\"ok\":true,\"running\":true,\"pid\":%llu,\"active_sessions\":%llu,"
                "\"cli_version\":\"" UARTX_VERSION "\",\"daemon_version\":\"%s\",\"version_mismatch\":%s",
                (unsigned long long)pid, (unsigned long long)active, dver, mismatch ? "true" : "false");
        if (mismatch) {
            fprintf(stdout, ",\"hint\":\"daemon version differs from CLI; run 'uartx daemon restart' when active sessions are closed (or --force)\"");
        }
        fprintf(stdout, "}\n");
        if (pdoc != NULL) uartx_json_free(pdoc);
        uartx_sb_free(&resp);
        return 0;
    }
    if (rem >= 1 && strcmp(sub[0], "restart") == 0) {
        bool force = false;
        for (int i = 1; i < rem; i++) {
            if (strcmp(sub[i], "--force") == 0) force = true;
            else return emit_cli_arg_err("daemon", sub[i]);
        }
        uartx_strbuf_t resp;
        uartx_sb_init(&resp);
        const char *prev_ver = "none";
        char prev_buf[64];
        prev_buf[0] = '\0';
        if (uartx_ipc_call(sock, "{\"op\":\"ping\"}", 13u, &resp, false) == UARTX_OK) {
            uartx_json_val_t *pdoc = NULL;
            uint64_t active = 0u;
            if (uartx_json_parse(resp.data, resp.len, &pdoc) == UARTX_OK) {
                snprintf(prev_buf, sizeof(prev_buf), "%s", uartx_json_get_str(pdoc, "version", "unknown"));
                prev_ver = prev_buf;
                active = uartx_json_get_u64(pdoc, "active_sessions", 0u);
                uartx_json_free(pdoc);
            }
            if (active > 0u && !force) {
                fprintf(stdout, "{\"ok\":false,\"error\":\"busy\",\"detail\":\"active_sessions_present\","
                        "\"active_sessions\":%llu,\"hint\":\"close active sessions first or pass --force\"}\n",
                        (unsigned long long)active);
                uartx_sb_free(&resp);
                return 1;
            }
            (void)uartx_ipc_stop(sock);
            uartx_sleep_ms(50u);
        }
        uartx_sb_clear(&resp);
        uartx_err_t serr = uartx_ipc_call(sock, "{\"op\":\"ping\"}", 13u, &resp, true);
        uartx_sb_free(&resp);
        if (serr != UARTX_OK) {
            fprintf(stdout, "{\"ok\":false,\"error\":\"%s\"}\n", uartx_err_str(serr));
            return 1;
        }
        fprintf(stdout, "{\"ok\":true,\"restarted\":true,\"previous_version\":\"%s\",\"cli_version\":\"" UARTX_VERSION "\"}\n", prev_ver);
        return 0;
    }
    if (rem >= 1) return emit_cli_arg_err("daemon", sub[0]);
    return uartx_daemon_run(sock) == UARTX_OK ? 0 : 1;
}

static int dispatch_cli_sys_cmd(const char *sock, const char *cmd, int rem, char **sub) {
    if (strcmp(cmd, "discover") == 0) return cmd_discover();
    if (strcmp(cmd, "sessions") == 0) return cmd_simple_op(sock, "sessions", NULL);
    if (strcmp(cmd, "close") == 0) {
        if (rem < 1) return emit_cli_arg_err("close", "requires <session_id>");
        return cmd_simple_op(sock, "close", sub[0]);
    }
    if (strcmp(cmd, "daemon") == 0) return cmd_daemon(sock, rem, sub);
    if (strcmp(cmd, "mcp") == 0) {
        return uartx_mcp_serve(sock, rem >= 1 && strcmp(sub[0], "--daemon") == 0) == UARTX_OK ? 0 : 1;
    }
    return -1;
}

int uartx_cli_main(int argc, char **argv) {
    const char *sock = NULL;
    int idx = 1;
    if (idx + 1 < argc && strcmp(argv[idx], "--socket") == 0) {
        sock = argv[idx + 1];
        idx += 2;
    }
    if (idx >= argc || strcmp(argv[idx], "-h") == 0 || strcmp(argv[idx], "--help") == 0) {
        print_usage();
        return 0;
    }
    const char *cmd = argv[idx++];
    int rem = argc - idx;
    char **sub = argv + idx;

    if (strcmp(cmd, "version") == 0 || strcmp(cmd, "--version") == 0) {
        printf("%s %s\n", UARTX_NAME, UARTX_VERSION);
        return 0;
    }
    if (has_help_flag(rem, sub)) {
        print_subcommand_help(cmd);
        return 0;
    }
    int rc = dispatch_cli_session_cmd(sock, cmd, rem, sub);
    if (rc >= 0) return rc;
    rc = dispatch_cli_sys_cmd(sock, cmd, rem, sub);
    if (rc >= 0) return rc;
    return emit_cli_arg_err(cmd, "unknown command");
}
