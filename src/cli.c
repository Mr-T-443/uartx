#include "uartx/codec.h"
#include "uartx/hal.h"
#include "uartx/ipc.h"
#include "uartx/mcp.h"
#include "uartx/session.h"
#include "uartx/types.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static void print_usage(void) {
    fputs(
        "uartx " UARTX_VERSION " - AI-native high-performance UART CLI, daemon & MCP toolkit\n"
        "\n"
        "Usage:\n"
        "  uartx [--socket PATH] <command> [options]\n"
        "\n"
        "Global Options:\n"
        "  --socket PATH      Override daemon IPC socket path\n"
        "  -h, --help         Show this help message\n"
        "  --version          Print version and exit\n"
        "\n"
        "Commands:\n"
        "  discover           List serial ports, USB chips & capabilities\n"
        "  open <port>        Open a persistent serial session\n"
        "                       --baud N  --id ID  --parity none|odd|even\n"
        "                       --flow none|hw|sw  --capture FILE  --no-reconnect\n"
        "  close <id>         Close a persistent session\n"
        "  sessions           List active persistent sessions\n"
        "  send <id> <data>   Write data (with optional read-back)\n"
        "                       --enc utf8|hex|base64  --eol crlf|lf|cr|none\n"
        "                       --read-ms N  --idle-ms N\n"
        "  read <id>          Read buffered or incoming bytes\n"
        "                       --timeout-ms N  --idle-ms N  --cursor N\n"
        "                       --peek  --enc utf8|hex|base64\n"
        "  expect <id> <pat>  Wait for a pattern match (optionally send first)\n"
        "                       --send DATA  --eol crlf|lf|cr|none\n"
        "                       --mode literal|regex|glob  --timeout-ms N\n"
        "  search <id> <pat>  Search retained ring-buffer history\n"
        "                       --mode literal|regex|glob  --max-hits N\n"
        "  control <id>       Toggle modem lines, flush buffers, or reset\n"
        "                       --dtr 0|1  --rts 0|1  --break\n"
        "                       --flush-rx  --flush-tx  --reset PROFILE\n"
        "  reset <id> <prof>  Run a hardware reset/bootloader profile\n"
        "  batch <file|->     Execute a JSON batch workflow with per-step ACKs\n"
        "  daemon [stop]      Run or stop the persistent session daemon\n"
        "  mcp [--daemon]     Run the MCP (2026-07-28 + 2025-11-25) stdio server\n"
        "  version            Print version and exit\n"
        "\n"
        "Reset Profiles:\n"
        "  esp32, esp32_boot, arduino, rp2040_boot, stm32_boot, dtr, rts, break\n",
        stdout);
}

static const char *eol_from_flag(const char *s) {
    if (s == NULL || strcmp(s, "none") == 0) return "";
    if (strcmp(s, "crlf") == 0) return "\r\n";
    if (strcmp(s, "lf") == 0) return "\n";
    if (strcmp(s, "cr") == 0) return "\r";
    return s;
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
    uartx_sb_free(&resp);
    return 0;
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
    if (argc < 1) {
        fprintf(stderr, "error: open requires <port>\n");
        return 2;
    }
    uartx_strbuf_t req;
    uartx_sb_init(&req);
    uartx_sb_append_str(&req, "{\"op\":\"open\",\"args\":{\"port\":");
    uartx_sb_append_json_cstr(&req, argv[0]);
    for (int i = 1; i < argc; i++) {
        if (strcmp(argv[i], "--baud") == 0 && i + 1 < argc) {
            uartx_sb_append_str(&req, ",\"baud\":");
            uartx_sb_append_str(&req, argv[++i]);
        } else if (strcmp(argv[i], "--id") == 0 && i + 1 < argc) {
            uartx_sb_append_str(&req, ",\"session_id\":");
            uartx_sb_append_json_cstr(&req, argv[++i]);
        } else if (strcmp(argv[i], "--parity") == 0 && i + 1 < argc) {
            uartx_sb_append_str(&req, ",\"parity\":");
            uartx_sb_append_json_cstr(&req, argv[++i]);
        } else if (strcmp(argv[i], "--flow") == 0 && i + 1 < argc) {
            uartx_sb_append_str(&req, ",\"flow\":");
            uartx_sb_append_json_cstr(&req, argv[++i]);
        } else if (strcmp(argv[i], "--capture") == 0 && i + 1 < argc) {
            uartx_sb_append_str(&req, ",\"capture_file\":");
            uartx_sb_append_json_cstr(&req, argv[++i]);
        } else if (strcmp(argv[i], "--no-reconnect") == 0) {
            uartx_sb_append_str(&req, ",\"auto_reconnect\":false");
        }
    }
    uartx_sb_append_str(&req, "}}");
    int rc = run_ipc_json(sock, &req);
    uartx_sb_free(&req);
    return rc;
}

static int cmd_send(const char *sock, int argc, char **argv) {
    if (argc < 2) {
        fprintf(stderr, "error: send requires <session_id> <data>\n");
        return 2;
    }
    uartx_strbuf_t req;
    uartx_sb_init(&req);
    uartx_sb_append_str(&req, "{\"op\":\"write\",\"args\":{\"session_id\":");
    uartx_sb_append_json_cstr(&req, argv[0]);
    uartx_sb_append_str(&req, ",\"data\":");
    uartx_sb_append_json_cstr(&req, argv[1]);
    for (int i = 2; i < argc; i++) {
        if (strcmp(argv[i], "--enc") == 0 && i + 1 < argc) {
            uartx_sb_append_str(&req, ",\"encoding\":");
            uartx_sb_append_json_cstr(&req, argv[++i]);
        } else if (strcmp(argv[i], "--eol") == 0 && i + 1 < argc) {
            uartx_sb_append_str(&req, ",\"eol\":");
            uartx_sb_append_json_cstr(&req, eol_from_flag(argv[++i]));
        } else if (strcmp(argv[i], "--read-ms") == 0 && i + 1 < argc) {
            uartx_sb_append_str(&req, ",\"read_ms\":");
            uartx_sb_append_str(&req, argv[++i]);
        } else if (strcmp(argv[i], "--idle-ms") == 0 && i + 1 < argc) {
            uartx_sb_append_str(&req, ",\"idle_ms\":");
            uartx_sb_append_str(&req, argv[++i]);
        }
    }
    uartx_sb_append_str(&req, "}}");
    int rc = run_ipc_json(sock, &req);
    uartx_sb_free(&req);
    return rc;
}

static int cmd_read(const char *sock, int argc, char **argv) {
    if (argc < 1) {
        fprintf(stderr, "error: read requires <session_id>\n");
        return 2;
    }
    uartx_strbuf_t req;
    uartx_sb_init(&req);
    uartx_sb_append_str(&req, "{\"op\":\"read\",\"args\":{\"session_id\":");
    uartx_sb_append_json_cstr(&req, argv[0]);
    for (int i = 1; i < argc; i++) {
        if (strcmp(argv[i], "--timeout-ms") == 0 && i + 1 < argc) {
            uartx_sb_append_str(&req, ",\"timeout_ms\":");
            uartx_sb_append_str(&req, argv[++i]);
        } else if (strcmp(argv[i], "--idle-ms") == 0 && i + 1 < argc) {
            uartx_sb_append_str(&req, ",\"idle_ms\":");
            uartx_sb_append_str(&req, argv[++i]);
        } else if (strcmp(argv[i], "--cursor") == 0 && i + 1 < argc) {
            uartx_sb_append_str(&req, ",\"cursor\":");
            uartx_sb_append_str(&req, argv[++i]);
        } else if (strcmp(argv[i], "--enc") == 0 && i + 1 < argc) {
            uartx_sb_append_str(&req, ",\"encoding\":");
            uartx_sb_append_json_cstr(&req, argv[++i]);
        } else if (strcmp(argv[i], "--peek") == 0) {
            uartx_sb_append_str(&req, ",\"peek\":true");
        }
    }
    uartx_sb_append_str(&req, "}}");
    int rc = run_ipc_json(sock, &req);
    uartx_sb_free(&req);
    return rc;
}

static int cmd_expect(const char *sock, int argc, char **argv) {
    if (argc < 2) {
        fprintf(stderr, "error: expect requires <session_id> <pattern>\n");
        return 2;
    }
    uartx_strbuf_t req;
    uartx_sb_init(&req);
    uartx_sb_append_str(&req, "{\"op\":\"expect\",\"args\":{\"session_id\":");
    uartx_sb_append_json_cstr(&req, argv[0]);
    uartx_sb_append_str(&req, ",\"pattern\":");
    uartx_sb_append_json_cstr(&req, argv[1]);
    for (int i = 2; i < argc; i++) {
        if (strcmp(argv[i], "--send") == 0 && i + 1 < argc) {
            uartx_sb_append_str(&req, ",\"data\":");
            uartx_sb_append_json_cstr(&req, argv[++i]);
        } else if (strcmp(argv[i], "--eol") == 0 && i + 1 < argc) {
            uartx_sb_append_str(&req, ",\"eol\":");
            uartx_sb_append_json_cstr(&req, eol_from_flag(argv[++i]));
        } else if (strcmp(argv[i], "--mode") == 0 && i + 1 < argc) {
            uartx_sb_append_str(&req, ",\"mode\":");
            uartx_sb_append_json_cstr(&req, argv[++i]);
        } else if (strcmp(argv[i], "--timeout-ms") == 0 && i + 1 < argc) {
            uartx_sb_append_str(&req, ",\"timeout_ms\":");
            uartx_sb_append_str(&req, argv[++i]);
        }
    }
    uartx_sb_append_str(&req, "}}");
    int rc = run_ipc_json(sock, &req);
    uartx_sb_free(&req);
    return rc;
}

static int cmd_search(const char *sock, int argc, char **argv) {
    if (argc < 2) {
        fprintf(stderr, "error: search requires <session_id> <pattern>\n");
        return 2;
    }
    uartx_strbuf_t req;
    uartx_sb_init(&req);
    uartx_sb_append_str(&req, "{\"op\":\"search\",\"args\":{\"session_id\":");
    uartx_sb_append_json_cstr(&req, argv[0]);
    uartx_sb_append_str(&req, ",\"pattern\":");
    uartx_sb_append_json_cstr(&req, argv[1]);
    for (int i = 2; i < argc; i++) {
        if (strcmp(argv[i], "--mode") == 0 && i + 1 < argc) {
            uartx_sb_append_str(&req, ",\"mode\":");
            uartx_sb_append_json_cstr(&req, argv[++i]);
        } else if (strcmp(argv[i], "--max-hits") == 0 && i + 1 < argc) {
            uartx_sb_append_str(&req, ",\"max_hits\":");
            uartx_sb_append_str(&req, argv[++i]);
        }
    }
    uartx_sb_append_str(&req, "}}");
    int rc = run_ipc_json(sock, &req);
    uartx_sb_free(&req);
    return rc;
}

static int cmd_control(const char *sock, int argc, char **argv, bool is_reset_shortcut) {
    if (argc < 1) {
        fprintf(stderr, "error: control requires <session_id>\n");
        return 2;
    }
    uartx_strbuf_t req;
    uartx_sb_init(&req);
    uartx_sb_append_str(&req, "{\"op\":\"control\",\"args\":{\"session_id\":");
    uartx_sb_append_json_cstr(&req, argv[0]);
    if (is_reset_shortcut && argc >= 2) {
        uartx_sb_append_str(&req, ",\"reset\":");
        uartx_sb_append_json_cstr(&req, argv[1]);
    } else {
        for (int i = 1; i < argc; i++) {
            if (strcmp(argv[i], "--dtr") == 0 && i + 1 < argc) {
                uartx_sb_append_str(&req, strcmp(argv[++i], "1") == 0 ? ",\"dtr\":true" : ",\"dtr\":false");
            } else if (strcmp(argv[i], "--rts") == 0 && i + 1 < argc) {
                uartx_sb_append_str(&req, strcmp(argv[++i], "1") == 0 ? ",\"rts\":true" : ",\"rts\":false");
            } else if (strcmp(argv[i], "--break") == 0) {
                uartx_sb_append_str(&req, ",\"break\":true");
            } else if (strcmp(argv[i], "--flush-rx") == 0) {
                uartx_sb_append_str(&req, ",\"flush_rx\":true");
            } else if (strcmp(argv[i], "--flush-tx") == 0) {
                uartx_sb_append_str(&req, ",\"flush_tx\":true");
            } else if (strcmp(argv[i], "--reset") == 0 && i + 1 < argc) {
                uartx_sb_append_str(&req, ",\"reset\":");
                uartx_sb_append_json_cstr(&req, argv[++i]);
            }
        }
    }
    uartx_sb_append_str(&req, "}}");
    int rc = run_ipc_json(sock, &req);
    uartx_sb_free(&req);
    return rc;
}

static int cmd_batch(const char *sock, int argc, char **argv) {
    if (argc < 1) {
        fprintf(stderr, "error: batch requires <json_file_or_->\n");
        return 2;
    }
    FILE *fp = (strcmp(argv[0], "-") == 0) ? stdin : fopen(argv[0], "rb");
    if (fp == NULL) {
        fprintf(stdout, "{\"ok\":false,\"error\":\"not_found\"}\n");
        return 1;
    }
    uartx_strbuf_t body;
    uartx_sb_init(&body);
    char buf[4096];
    size_t n = 0u;
    while ((n = fread(buf, 1u, sizeof(buf), fp)) > 0u) {
        uartx_sb_append_mem(&body, buf, n);
    }
    if (fp != stdin) fclose(fp);

    uartx_strbuf_t req;
    uartx_sb_init(&req);
    uartx_sb_append_str(&req, "{\"op\":\"batch\",\"args\":");
    uartx_sb_append_mem(&req, body.data != NULL ? body.data : "{}", body.len);
    uartx_sb_append_char(&req, '}');
    int rc = run_ipc_json(sock, &req);
    uartx_sb_free(&body);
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
    if (strcmp(cmd, "expect") == 0)   return cmd_expect(sock, rem, sub);
    if (strcmp(cmd, "search") == 0)   return cmd_search(sock, rem, sub);
    if (strcmp(cmd, "control") == 0)  return cmd_control(sock, rem, sub, false);
    if (strcmp(cmd, "reset") == 0)    return cmd_control(sock, rem, sub, true);
    if (strcmp(cmd, "batch") == 0)    return cmd_batch(sock, rem, sub);
    return -1;
}

static int dispatch_cli_sys_cmd(const char *sock, const char *cmd, int rem, char **sub) {
    if (strcmp(cmd, "discover") == 0) return cmd_discover();
    if (strcmp(cmd, "sessions") == 0) return cmd_simple_op(sock, "sessions", NULL);
    if (strcmp(cmd, "close") == 0 && rem >= 1) return cmd_simple_op(sock, "close", sub[0]);
    if (strcmp(cmd, "daemon") == 0) {
        if (rem >= 1 && strcmp(sub[0], "stop") == 0) return uartx_ipc_stop(sock) == UARTX_OK ? 0 : 1;
        return uartx_daemon_run(sock) == UARTX_OK ? 0 : 1;
    }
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
    if (strcmp(cmd, "version") == 0 || strcmp(cmd, "--version") == 0) {
        printf("%s %s\n", UARTX_NAME, UARTX_VERSION);
        return 0;
    }
    int rc = dispatch_cli_session_cmd(sock, cmd, argc - idx, argv + idx);
    if (rc >= 0) return rc;
    rc = dispatch_cli_sys_cmd(sock, cmd, argc - idx, argv + idx);
    if (rc >= 0) return rc;
    fprintf(stderr, "error: unknown command '%s'\n", cmd);
    return 2;
}
