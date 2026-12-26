#if !defined(_WIN32)
#define _POSIX_C_SOURCE 200809L
#endif

#include "uartx/ipc.h"
#include "uartx/mcp.h"
#include "uartx/session.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static const char k_mcp_tools_json[] =
    "["
    "{\"name\":\"uart_discover\",\"description\":\"Discover serial ports, USB-to-UART chips, capabilities, and reset profiles.\","
    "\"inputSchema\":{\"type\":\"object\",\"properties\":{}}},"
    "{\"name\":\"uart_open\",\"description\":\"Open a persistent UART session and return an explicit session_id handle.\","
    "\"inputSchema\":{\"type\":\"object\",\"required\":[\"port\"],\"properties\":{"
    "\"port\":{\"type\":\"string\"},\"baud\":{\"type\":\"integer\",\"default\":115200},"
    "\"session_id\":{\"type\":\"string\"},\"parity\":{\"type\":\"string\",\"enum\":[\"none\",\"odd\",\"even\"]},"
    "\"flow\":{\"type\":\"string\",\"enum\":[\"none\",\"hw\",\"sw\"]},"
    "\"auto_reconnect\":{\"type\":\"boolean\",\"default\":true},"
    "\"capture_file\":{\"type\":\"string\"},\"capture_timestamps\":{\"type\":\"boolean\",\"default\":false},"
    "\"capture_tx\":{\"type\":\"boolean\",\"default\":false}}}},"
    "{\"name\":\"uart_close\",\"description\":\"Close a persistent UART session.\","
    "\"inputSchema\":{\"type\":\"object\",\"required\":[\"session_id\"],\"properties\":{\"session_id\":{\"type\":\"string\"}}}},"
    "{\"name\":\"uart_sessions\",\"description\":\"List active UART sessions, cursors, byte counts, and states.\","
    "\"inputSchema\":{\"type\":\"object\",\"properties\":{}}},"
    "{\"name\":\"uart_write\",\"description\":\"Write utf8/hex/base64 data (optional eol, at_tail for race-free post-write read, and read_ms to write+read in 1 call).\","
    "\"inputSchema\":{\"type\":\"object\",\"required\":[\"session_id\",\"data\"],\"properties\":{"
    "\"session_id\":{\"type\":\"string\"},\"data\":{\"type\":\"string\"},\"encoding\":{\"type\":\"string\",\"enum\":[\"utf8\",\"hex\",\"base64\"]},"
    "\"eol\":{\"type\":\"string\"},\"at_tail\":{\"type\":\"boolean\",\"default\":false},"
    "\"read_ms\":{\"type\":\"integer\"},\"idle_ms\":{\"type\":\"integer\"},\"strip_ansi\":{\"type\":\"boolean\"}}}},"
    "{\"name\":\"uart_read\",\"description\":\"Incremental cursor-based read (or non-destructive tail_bytes / at_tail read) from a session ring buffer.\","
    "\"inputSchema\":{\"type\":\"object\",\"required\":[\"session_id\"],\"properties\":{"
    "\"session_id\":{\"type\":\"string\"},\"cursor\":{\"type\":\"integer\"},\"at_tail\":{\"type\":\"boolean\"},"
    "\"tail_bytes\":{\"type\":\"integer\"},\"peek\":{\"type\":\"boolean\"},"
    "\"timeout_ms\":{\"type\":\"integer\",\"default\":250},\"idle_ms\":{\"type\":\"integer\",\"default\":100},"
    "\"max_bytes\":{\"type\":\"integer\",\"default\":32768},\"encoding\":{\"type\":\"string\",\"enum\":[\"utf8\",\"hex\",\"base64\"]},\"strip_ansi\":{\"type\":\"boolean\",\"default\":true}}}},"
    "{\"name\":\"uart_expect\",\"description\":\"Send optional command and wait until one of patterns matches (supports skip_echo and anchor_line for prompt sync).\","
    "\"inputSchema\":{\"type\":\"object\",\"required\":[\"session_id\"],\"properties\":{"
    "\"session_id\":{\"type\":\"string\"},\"data\":{\"type\":\"string\"},\"eol\":{\"type\":\"string\"},"
    "\"pattern\":{\"type\":\"string\"},\"patterns\":{\"type\":\"array\",\"items\":{\"type\":\"string\"}},"
    "\"mode\":{\"type\":\"string\",\"enum\":[\"literal\",\"regex\",\"glob\"]},"
    "\"skip_echo\":{\"type\":\"boolean\",\"default\":false},\"anchor_line\":{\"type\":\"boolean\",\"default\":false},"
    "\"at_tail\":{\"type\":\"boolean\",\"default\":true},\"timeout_ms\":{\"type\":\"integer\",\"default\":2000}}}},"
    "{\"name\":\"uart_search\",\"description\":\"Search buffered session history lines without dumping full logs.\","
    "\"inputSchema\":{\"type\":\"object\",\"required\":[\"session_id\",\"pattern\"],\"properties\":{"
    "\"session_id\":{\"type\":\"string\"},\"pattern\":{\"type\":\"string\"},\"mode\":{\"type\":\"string\",\"enum\":[\"literal\",\"regex\",\"glob\"]},"
    "\"max_hits\":{\"type\":\"integer\",\"default\":50}}}},"
    "{\"name\":\"uart_control\",\"description\":\"Set DTR/RTS, read modem lines, send BREAK, flush buffers, or execute hardware reset profile.\","
    "\"inputSchema\":{\"type\":\"object\",\"required\":[\"session_id\"],\"properties\":{"
    "\"session_id\":{\"type\":\"string\"},\"dtr\":{\"type\":\"boolean\"},\"rts\":{\"type\":\"boolean\"},"
    "\"break\":{\"type\":\"boolean\"},\"flush_rx\":{\"type\":\"boolean\"},\"flush_tx\":{\"type\":\"boolean\"},"
    "\"reset\":{\"type\":\"string\",\"enum\":[\"none\",\"dtr_pulse\",\"rts_pulse\",\"esp32\",\"esp32_boot\",\"arduino\",\"rp2040_boot\",\"stm32_boot\",\"break\"]}}}},"
    "{\"name\":\"uart_batch\",\"description\":\"Execute a multi-step UART workflow in one atomic call with per-step ACKs.\","
    "\"inputSchema\":{\"type\":\"object\",\"required\":[\"steps\"],\"properties\":{"
    "\"steps\":{\"type\":\"array\",\"items\":{\"type\":\"object\"}},\"stop_on_error\":{\"type\":\"boolean\",\"default\":true}}}}"
    "]";

static const char *map_tool_to_op(const char *tool_name) {
    if (tool_name == NULL) return NULL;
    if (strncmp(tool_name, "uart_", 5) == 0) return tool_name + 5;
    return tool_name;
}

static void emit_jsonrpc_prefix(uartx_strbuf_t *out, const uartx_json_val_t *id_val) {
    uartx_sb_append_str(out, "{\"jsonrpc\":\"2.0\",\"id\":");
    if (id_val != NULL) uartx_json_serialize(id_val, out);
    else uartx_sb_append_str(out, "null");
}

static void handle_server_discover(uartx_strbuf_t *out, const uartx_json_val_t *id_val) {
    emit_jsonrpc_prefix(out, id_val);
    uartx_sb_append_str(
        out,
        ",\"result\":{\"resultType\":\"complete\","
        "\"protocolVersions\":[\"2026-07-28\",\"2025-11-25\",\"2025-03-26\",\"2024-11-05\"],"
        "\"capabilities\":{\"tools\":{\"listChanged\":false}},"
        "\"serverInfo\":{\"name\":\"" UARTX_NAME "\",\"version\":\"" UARTX_VERSION "\"}}}");
}

static void handle_initialize(uartx_strbuf_t *out, const uartx_json_val_t *id_val, const uartx_json_val_t *params) {
    const char *req_ver = uartx_json_get_str(params, "protocolVersion", "2025-11-25");
    emit_jsonrpc_prefix(out, id_val);
    uartx_sb_append_str(out, ",\"result\":{\"resultType\":\"complete\",\"protocolVersion\":");
    uartx_sb_append_json_cstr(out, req_ver);
    uartx_sb_append_str(
        out,
        ",\"capabilities\":{\"tools\":{\"listChanged\":false}},"
        "\"serverInfo\":{\"name\":\"" UARTX_NAME "\",\"version\":\"" UARTX_VERSION "\"}}}");
}

static void handle_tools_list(uartx_strbuf_t *out, const uartx_json_val_t *id_val) {
    emit_jsonrpc_prefix(out, id_val);
    uartx_sb_append_str(out, ",\"result\":{\"resultType\":\"complete\",\"tools\":");
    uartx_sb_append_str(out, k_mcp_tools_json);
    uartx_sb_append_str(
        out,
        ",\"_meta\":{\"io.modelcontextprotocol/serverInfo\":{\"name\":\"" UARTX_NAME
        "\",\"version\":\"" UARTX_VERSION "\"}}}}");
}

static void handle_tools_call(uartx_mgr_t *mgr, const char *ipc_path, bool use_daemon,
                              const uartx_json_val_t *id_val, const uartx_json_val_t *params,
                              uartx_strbuf_t *out) {
    const char *tname = uartx_json_get_str(params, "name", NULL);
    const uartx_json_val_t *args = uartx_json_obj_get(params, "arguments");
    const char *op = map_tool_to_op(tname);
    if (op == NULL) {
        emit_jsonrpc_prefix(out, id_val);
        uartx_sb_append_str(out, ",\"error\":{\"code\":-32602,\"message\":\"missing tool name\"}}");
        return;
    }
    uartx_strbuf_t res_json;
    uartx_sb_init(&res_json);
    uartx_err_t err = UARTX_OK;
    if (use_daemon) {
        uartx_strbuf_t req;
        uartx_sb_init(&req);
        uartx_sb_append_str(&req, "{\"op\":");
        uartx_sb_append_json_cstr(&req, op);
        uartx_sb_append_str(&req, ",\"args\":");
        if (args != NULL) uartx_json_serialize(args, &req);
        else uartx_sb_append_str(&req, "{}");
        uartx_sb_append_char(&req, '}');
        err = uartx_ipc_call(ipc_path, req.data, req.len, &res_json, true);
        uartx_sb_free(&req);
    } else {
        err = uartx_dispatch_op(mgr, op, args, &res_json);
    }
    emit_jsonrpc_prefix(out, id_val);
    uartx_sb_append_str(out, ",\"result\":{\"resultType\":\"complete\",\"isError\":");
    uartx_sb_append_str(out, (err != UARTX_OK) ? "true" : "false");
    uartx_sb_append_str(out, ",\"content\":[{\"type\":\"text\",\"text\":");
    uartx_sb_append_json_str(out, res_json.data != NULL ? res_json.data : "{}", res_json.len);
    uartx_sb_append_str(
        out,
        "}],\"_meta\":{\"io.modelcontextprotocol/serverInfo\":{\"name\":\"" UARTX_NAME
        "\",\"version\":\"" UARTX_VERSION "\"}}}}");
    uartx_sb_free(&res_json);
}

static bool process_mcp_line(uartx_mgr_t *mgr, const char *ipc_path, bool use_daemon,
                             const char *line, size_t len, uartx_strbuf_t *out) {
    uartx_json_val_t *doc = NULL;
    uartx_json_err_t jerr;
    if (uartx_json_parse_ex(line, len, &doc, &jerr) != UARTX_OK) {
        uartx_sb_append_str(out, "{\"jsonrpc\":\"2.0\",\"id\":null,\"error\":{\"code\":-32700,\"message\":\"parse_error\",\"data\":{\"reason\":");
        uartx_sb_append_json_cstr(out, jerr.reason != NULL ? jerr.reason : "invalid_json");
        uartx_sb_append_str(out, ",\"line\":");
        uartx_sb_append_u64(out, (uint64_t)jerr.line);
        uartx_sb_append_str(out, ",\"col\":");
        uartx_sb_append_u64(out, (uint64_t)jerr.col);
        uartx_sb_append_str(out, "}}}");
        return true;
    }
    const char *method = uartx_json_get_str(doc, "method", "");
    const uartx_json_val_t *id_val = uartx_json_obj_get(doc, "id");
    const uartx_json_val_t *params = uartx_json_obj_get(doc, "params");

    if (id_val == NULL && strncmp(method, "notifications/", 14) == 0) {
        uartx_json_free(doc);
        return false;
    }
    if (strcmp(method, "server/discover") == 0) handle_server_discover(out, id_val);
    else if (strcmp(method, "initialize") == 0) handle_initialize(out, id_val, params);
    else if (strcmp(method, "ping") == 0) {
        emit_jsonrpc_prefix(out, id_val);
        uartx_sb_append_str(out, ",\"result\":{\"resultType\":\"complete\"}}");
    }
    else if (strcmp(method, "tools/list") == 0) handle_tools_list(out, id_val);
    else if (strcmp(method, "tools/call") == 0) handle_tools_call(mgr, ipc_path, use_daemon, id_val, params, out);
    else {
        emit_jsonrpc_prefix(out, id_val);
        uartx_sb_append_str(out, ",\"error\":{\"code\":-32601,\"message\":\"method_not_found\"}}");
    }
    uartx_json_free(doc);
    return true;
}

uartx_err_t uartx_mcp_serve(const char *ipc_path, bool use_daemon) {
    uartx_mgr_t mgr;
    uartx_mgr_init(&mgr);

    size_t cap = 65536u;
    char *line = (char *)malloc(cap);
    if (line == NULL) {
        uartx_mgr_destroy(&mgr);
        return UARTX_ERR_NOMEM;
    }
    uartx_strbuf_t out;
    uartx_sb_init(&out);

    while (fgets(line, (int)cap, stdin) != NULL) {
        size_t len = strlen(line);
        while (len > 0u && (line[len - 1u] == '\n' || line[len - 1u] == '\r')) line[--len] = '\0';
        if (len == 0u) continue;
        uartx_sb_clear(&out);
        if (process_mcp_line(&mgr, ipc_path, use_daemon, line, len, &out)) {
            uartx_sb_append_char(&out, '\n');
            (void)fwrite(out.data, 1u, out.len, stdout);
            (void)fflush(stdout);
        }
        if (!use_daemon) uartx_mgr_poll_once(&mgr, 0u);
    }

    uartx_sb_free(&out);
    free(line);
    uartx_mgr_destroy(&mgr);
    return UARTX_OK;
}
