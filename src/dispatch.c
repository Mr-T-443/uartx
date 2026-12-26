#include "uartx/session.h"
#include "uartx/time_util.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static void append_err_json(uartx_strbuf_t *out, uartx_err_t err,
                            const char *detail, const char *hint) {
    uartx_sb_clear(out);
    uartx_sb_append_str(out, "{\"ok\":false,\"error\":");
    uartx_sb_append_json_cstr(out, uartx_err_str(err));
    if (detail != NULL && detail[0] != '\0') {
        uartx_sb_append_str(out, ",\"detail\":");
        uartx_sb_append_json_cstr(out, detail);
    }
    if (hint != NULL && hint[0] != '\0') {
        uartx_sb_append_str(out, ",\"hint\":");
        uartx_sb_append_json_cstr(out, hint);
    }
    uartx_sb_append_char(out, '}');
}

static void append_signals_json(uartx_strbuf_t *out, uint32_t m) {
    uartx_sb_append_str(out, "{\"dtr\":");
    uartx_sb_append_str(out, (m & UARTX_SIG_DTR) ? "true" : "false");
    uartx_sb_append_str(out, ",\"rts\":");
    uartx_sb_append_str(out, (m & UARTX_SIG_RTS) ? "true" : "false");
    uartx_sb_append_str(out, ",\"cts\":");
    uartx_sb_append_str(out, (m & UARTX_SIG_CTS) ? "true" : "false");
    uartx_sb_append_str(out, ",\"dsr\":");
    uartx_sb_append_str(out, (m & UARTX_SIG_DSR) ? "true" : "false");
    uartx_sb_append_str(out, ",\"dcd\":");
    uartx_sb_append_str(out, (m & UARTX_SIG_DCD) ? "true" : "false");
    uartx_sb_append_str(out, ",\"ri\":");
    uartx_sb_append_str(out, (m & UARTX_SIG_RI) ? "true" : "false");
    uartx_sb_append_char(out, '}');
}

static void append_session_summary(uartx_strbuf_t *out, const uartx_session_t *s) {
    uartx_sb_append_str(out, "{\"session_id\":");
    uartx_sb_append_json_cstr(out, s->id);
    uartx_sb_append_str(out, ",\"port\":");
    uartx_sb_append_json_cstr(out, s->path);
    uartx_sb_append_str(out, ",\"state\":");
    uartx_sb_append_json_cstr(out, uartx_state_str(s->state));
    uartx_sb_append_str(out, ",\"baud\":");
    uartx_sb_append_u64(out, s->cfg.baud);
    uartx_sb_append_str(out, ",\"rx_bytes\":");
    uartx_sb_append_u64(out, s->rx_bytes);
    uartx_sb_append_str(out, ",\"tx_bytes\":");
    uartx_sb_append_u64(out, s->tx_bytes);
    uartx_sb_append_str(out, ",\"cursor\":");
    uartx_sb_append_u64(out, s->default_cursor);
    uartx_sb_append_str(out, ",\"head_cursor\":");
    uartx_sb_append_u64(out, uartx_rb_head_cursor(&s->rx_buf));
    uartx_sb_append_str(out, ",\"capture_tx\":");
    uartx_sb_append_str(out, s->capture_tx ? "true" : "false");
    uartx_sb_append_str(out, ",\"reconnects\":");
    uartx_sb_append_u64(out, s->reconnect_count);
    uartx_sb_append_char(out, '}');
}

static uartx_err_t op_discover(uartx_strbuf_t *out) {
    uartx_port_info_t *ports = (uartx_port_info_t *)calloc(UARTX_MAX_PORTS, sizeof(*ports));
    if (ports == NULL) return UARTX_ERR_NOMEM;
    size_t count = 0u;
    uartx_err_t err = uartx_hal_discover(ports, UARTX_MAX_PORTS, &count);
    if (err != UARTX_OK) {
        free(ports);
        append_err_json(out, err, "discovery_failed", NULL);
        return err;
    }
    uartx_sb_append_str(out, "{\"ok\":true,\"count\":");
    uartx_sb_append_u64(out, (uint64_t)count);
    uartx_sb_append_str(out, ",\"ports\":[");
    for (size_t i = 0u; i < count; i++) {
        const uartx_port_info_t *p = &ports[i];
        char vp[16];
        if (i > 0u) uartx_sb_append_char(out, ',');
        uartx_sb_append_str(out, "{\"port\":");
        uartx_sb_append_json_cstr(out, p->path);
        uartx_sb_append_str(out, ",\"usb\":");
        uartx_sb_append_str(out, p->is_usb ? "true" : "false");
        if (p->is_usb) {
            snprintf(vp, sizeof(vp), "%04x:%04x", p->vid, p->pid);
            uartx_sb_append_str(out, ",\"vid_pid\":");
            uartx_sb_append_json_cstr(out, vp);
        }
        if (p->chip_name[0] != '\0') { uartx_sb_append_str(out, ",\"chip\":"); uartx_sb_append_json_cstr(out, p->chip_name); }
        if (p->manufacturer[0] != '\0') { uartx_sb_append_str(out, ",\"manufacturer\":"); uartx_sb_append_json_cstr(out, p->manufacturer); }
        if (p->product[0] != '\0') { uartx_sb_append_str(out, ",\"product\":"); uartx_sb_append_json_cstr(out, p->product); }
        if (p->serial[0] != '\0') { uartx_sb_append_str(out, ",\"serial\":"); uartx_sb_append_json_cstr(out, p->serial); }
        if (p->driver[0] != '\0') { uartx_sb_append_str(out, ",\"driver\":"); uartx_sb_append_json_cstr(out, p->driver); }
        uartx_sb_append_str(out, ",\"max_baud\":");
        uartx_sb_append_u64(out, p->max_baud);
        uartx_sb_append_str(out, ",\"reset_profile\":");
        uartx_sb_append_json_cstr(out, uartx_reset_profile_str((uartx_reset_profile_t)p->reset_profile));
        uartx_sb_append_char(out, '}');
    }
    uartx_sb_append_str(out, "]}");
    free(ports);
    return UARTX_OK;
}

static const char *open_error_hint(uartx_err_t err) {
    if (err == UARTX_ERR_BUSY) return "port is open by another process or session; check 'uartx sessions'";
    if (err == UARTX_ERR_PERMISSION) return "permission denied; check dialout/uucp group or sudo";
    if (err == UARTX_ERR_NOT_FOUND) return "device not found; run 'uartx discover' to list active ports";
    if (err == UARTX_ERR_ALREADY_EXISTS) return "session_id already exists; choose a new --id or close existing session";
    return NULL;
}

static uartx_err_t op_open(uartx_mgr_t *mgr, const uartx_json_val_t *args, uartx_strbuf_t *out) {
    uartx_open_opts_t opts;
    memset(&opts, 0, sizeof(opts));
    uartx_port_cfg_default(&opts.cfg);
    opts.id = uartx_json_get_str(args, "session_id", NULL);
    opts.path = uartx_json_get_str(args, "port", NULL);
    opts.cfg.baud = (uint32_t)uartx_json_get_u64(args, "baud", UARTX_DEFAULT_BAUD);
    opts.cfg.data_bits = (uint8_t)uartx_json_get_u64(args, "data_bits", 8u);
    opts.cfg.stop_bits = (uint8_t)uartx_json_get_u64(args, "stop_bits", 1u);
    bool par_ok = false, flow_ok = false;
    opts.cfg.parity = (uint8_t)uartx_parity_parse(uartx_json_get_str(args, "parity", "none"), &par_ok);
    opts.cfg.flow_control = (uint8_t)uartx_flow_parse(uartx_json_get_str(args, "flow", "none"), &flow_ok);
    if (!par_ok) {
        append_err_json(out, UARTX_ERR_INVALID_ARG, "invalid_parity", "valid parity: none, odd, even");
        return UARTX_ERR_INVALID_ARG;
    }
    if (!flow_ok) {
        append_err_json(out, UARTX_ERR_INVALID_ARG, "invalid_flow", "valid flow: none, hw, sw");
        return UARTX_ERR_INVALID_ARG;
    }
    if (opts.cfg.baud == 0u || opts.cfg.data_bits < 5u || opts.cfg.data_bits > 8u ||
        (opts.cfg.stop_bits != 1u && opts.cfg.stop_bits != 2u)) {
        append_err_json(out, UARTX_ERR_INVALID_ARG, "invalid_port_config", "check baud (>0), data_bits (5..8), stop_bits (1|2)");
        return UARTX_ERR_INVALID_ARG;
    }
    opts.cfg.dtr_on_open = uartx_json_get_bool(args, "dtr", false);
    opts.cfg.rts_on_open = uartx_json_get_bool(args, "rts", false);
    opts.cfg.exclusive = uartx_json_get_bool(args, "exclusive", true);
    opts.ring_cap = (size_t)uartx_json_get_u64(args, "buffer_bytes", UARTX_DEFAULT_RING_CAP);
    opts.auto_reconnect = uartx_json_get_bool(args, "auto_reconnect", true);
    opts.capture_path = uartx_json_get_str(args, "capture_file", NULL);
    opts.capture_timestamps = uartx_json_get_bool(args, "capture_timestamps", false);
    opts.capture_tx = uartx_json_get_bool(args, "capture_tx", false);

    uartx_session_t *s = NULL;
    uartx_err_t err = uartx_mgr_open(mgr, &opts, &s);
    if (err != UARTX_OK) {
        append_err_json(out, err, opts.path, open_error_hint(err));
        return err;
    }
    uartx_sb_append_str(out, "{\"ok\":true,\"session\":");
    append_session_summary(out, s);
    uartx_sb_append_char(out, '}');
    return UARTX_OK;
}

static uartx_err_t op_sessions(uartx_mgr_t *mgr, uartx_strbuf_t *out) {
    uartx_sb_append_str(out, "{\"ok\":true,\"version\":\"" UARTX_VERSION "\",\"count\":");
    uartx_sb_append_u64(out, (uint64_t)mgr->count);
    uartx_sb_append_str(out, ",\"sessions\":[");
    for (size_t i = 0u; i < mgr->count; i++) {
        if (i > 0u) uartx_sb_append_char(out, ',');
        append_session_summary(out, mgr->sessions[i]);
    }
    uartx_sb_append_str(out, "]}");
    return UARTX_OK;
}

static uartx_err_t build_tx_payload(const uartx_json_val_t *args, uint8_t **out_buf, size_t *out_len) {
    const char *data = uartx_json_get_str(args, "data", "");
    const char *enc_s = uartx_json_get_str(args, "encoding", "utf8");
    const char *eol_in = uartx_json_get_str(args, "eol", "");
    bool ok = false;
    uartx_encoding_t enc = uartx_encoding_parse(enc_s, &ok);
    if (!ok) return UARTX_ERR_INVALID_ARG;
    const char *eol_bytes = "";
    size_t eol_len = 0u;
    if (!uartx_eol_resolve(eol_in, &eol_bytes, &eol_len)) return UARTX_ERR_INVALID_ARG;
    uint8_t *raw = NULL;
    size_t rlen = 0u;
    uartx_err_t err = uartx_decode_payload(data, strlen(data), enc, &raw, &rlen);
    if (err != UARTX_OK) return err;
    if (eol_len > 0u && enc == UARTX_ENC_UTF8) {
        uint8_t *nb = (uint8_t *)realloc(raw, rlen + eol_len + 1u);
        if (nb == NULL) { free(raw); return UARTX_ERR_NOMEM; }
        memcpy(nb + rlen, eol_bytes, eol_len);
        raw = nb;
        rlen += eol_len;
    }
    *out_buf = raw;
    *out_len = rlen;
    return UARTX_OK;
}

static uartx_err_t op_write(uartx_mgr_t *mgr, const uartx_json_val_t *args, uartx_strbuf_t *out) {
    const char *sid = uartx_json_get_str(args, "session_id", NULL);
    uartx_session_t *s = uartx_mgr_find(mgr, sid);
    if (s == NULL) {
        append_err_json(out, UARTX_ERR_NOT_FOUND, "session_not_found", "run 'uartx sessions' to list active IDs");
        return UARTX_ERR_NOT_FOUND;
    }
    uint8_t *tx = NULL;
    size_t tx_len = 0u;
    uartx_err_t err = build_tx_payload(args, &tx, &tx_len);
    if (err != UARTX_OK) {
        append_err_json(out, err, "invalid_payload", "check encoding (utf8|hex|base64), eol (none|lf|cr|crlf), and data format");
        return err;
    }
    bool renc_ok = false;
    uartx_encoding_t read_enc = uartx_encoding_parse(
        uartx_json_get_str(args, "read_encoding", uartx_json_get_str(args, "encoding", "utf8")), &renc_ok);
    if (!renc_ok) {
        free(tx);
        append_err_json(out, UARTX_ERR_INVALID_ARG, "invalid_encoding", "valid encoding: utf8, hex, base64");
        return UARTX_ERR_INVALID_ARG;
    }
    uint32_t read_ms = (uint32_t)uartx_json_get_u64(args, "read_ms", 0u);
    bool at_tail = uartx_json_get_bool(args, "at_tail", false);
    /* Race-free pre-TX drain & head snapshot when --at-tail is requested */
    uint64_t pre_tx_head = 0u;
    if (at_tail) {
        uartx_session_drain_rx(s);
        pre_tx_head = uartx_rb_head_cursor(&s->rx_buf);
    }
    uint32_t timeout_ms = (uint32_t)uartx_json_get_u64(args, "timeout_ms", UARTX_DEFAULT_TIMEOUT_MS);
    size_t written = 0u;
    err = uartx_session_write(s, tx, tx_len, timeout_ms, &written);
    free(tx);
    if (err != UARTX_OK) {
        append_err_json(out, err, "write_failed", NULL);
        return err;
    }
    uartx_sb_append_str(out, "{\"ok\":true,\"written\":");
    uartx_sb_append_u64(out, (uint64_t)written);
    if (read_ms > 0u) {
        uartx_read_opts_t ro;
        memset(&ro, 0, sizeof(ro));
        ro.use_default_cursor = !at_tail;
        ro.cursor = at_tail ? pre_tx_head : 0u;
        ro.advance_cursor = true;
        ro.timeout_ms = read_ms;
        ro.idle_ms = (uint32_t)uartx_json_get_u64(args, "idle_ms", UARTX_DEFAULT_IDLE_MS);
        ro.max_bytes = (size_t)uartx_json_get_u64(args, "max_bytes", 16384u);
        ro.encoding = read_enc;
        ro.strip_ansi = uartx_json_get_bool(args, "strip_ansi", true);
        uartx_strbuf_t rdata;
        uartx_sb_init(&rdata);
        uartx_read_meta_t rmeta;
        if (uartx_session_read(s, &ro, &rdata, &rmeta) == UARTX_OK) {
            uartx_sb_append_str(out, ",\"data\":");
            uartx_sb_append_json_str(out, rdata.data, rdata.len);
            uartx_sb_append_str(out, ",\"read_bytes\":");
            uartx_sb_append_u64(out, (uint64_t)rmeta.raw_bytes);
            uartx_sb_append_str(out, ",\"start_cursor\":");
            uartx_sb_append_u64(out, rmeta.start_cursor);
            uartx_sb_append_str(out, ",\"next_cursor\":");
            uartx_sb_append_u64(out, rmeta.next_cursor);
        }
        uartx_sb_free(&rdata);
    } else if (at_tail) {
        s->default_cursor = pre_tx_head;
        uartx_sb_append_str(out, ",\"cursor\":");
        uartx_sb_append_u64(out, pre_tx_head);
    }
    uartx_sb_append_char(out, '}');
    return UARTX_OK;
}

static uartx_err_t op_read(uartx_mgr_t *mgr, const uartx_json_val_t *args, uartx_strbuf_t *out) {
    const char *sid = uartx_json_get_str(args, "session_id", NULL);
    uartx_session_t *s = uartx_mgr_find(mgr, sid);
    if (s == NULL) {
        append_err_json(out, UARTX_ERR_NOT_FOUND, "session_not_found", "run 'uartx sessions' to list active IDs");
        return UARTX_ERR_NOT_FOUND;
    }
    uartx_read_opts_t ro;
    memset(&ro, 0, sizeof(ro));
    bool enc_ok = false;
    ro.encoding = uartx_encoding_parse(uartx_json_get_str(args, "encoding", "utf8"), &enc_ok);
    if (!enc_ok) {
        append_err_json(out, UARTX_ERR_INVALID_ARG, "invalid_encoding", "valid encoding: utf8, hex, base64");
        return UARTX_ERR_INVALID_ARG;
    }
    const uartx_json_val_t *tb_v = uartx_json_obj_get(args, "tail_bytes");
    uint64_t tail_bytes = (tb_v != NULL) ? uartx_json_get_u64(args, "tail_bytes", 0u) : 0u;
    const uartx_json_val_t *cur_v = uartx_json_obj_get(args, "cursor");
    ro.at_tail = uartx_json_get_bool(args, "at_tail", false);
    if (tb_v != NULL) {
        uartx_session_drain_rx(s);
        uint64_t head = uartx_rb_head_cursor(&s->rx_buf);
        uint64_t oldest = uartx_rb_oldest_cursor(&s->rx_buf);
        uint64_t want = (head > tail_bytes) ? (head - tail_bytes) : oldest;
        if (want < oldest) want = oldest;
        ro.use_default_cursor = false;
        ro.at_tail = false;
        ro.cursor = want;
        ro.advance_cursor = false;
        ro.timeout_ms = (uint32_t)uartx_json_get_u64(args, "timeout_ms", 0u);
        ro.max_bytes = (size_t)uartx_json_get_u64(args, "max_bytes", tail_bytes > 0u ? tail_bytes : 1u);
    } else {
        ro.use_default_cursor = (cur_v == NULL && !ro.at_tail);
        ro.cursor = (cur_v != NULL) ? uartx_json_get_u64(args, "cursor", 0u) : 0u;
        ro.advance_cursor = !uartx_json_get_bool(args, "peek", false);
        ro.timeout_ms = (uint32_t)uartx_json_get_u64(args, "timeout_ms", 250u);
        ro.max_bytes = (size_t)uartx_json_get_u64(args, "max_bytes", 32768u);
    }
    ro.idle_ms = (uint32_t)uartx_json_get_u64(args, "idle_ms", UARTX_DEFAULT_IDLE_MS);
    ro.strip_ansi = uartx_json_get_bool(args, "strip_ansi", true);

    uartx_strbuf_t data;
    uartx_sb_init(&data);
    uartx_read_meta_t meta;
    uartx_err_t err = uartx_session_read(s, &ro, &data, &meta);
    if (err != UARTX_OK) {
        uartx_sb_free(&data);
        append_err_json(out, err, "read_failed", NULL);
        return err;
    }
    uartx_sb_append_str(out, "{\"ok\":true,\"data\":");
    uartx_sb_append_json_str(out, data.data, data.len);
    uartx_sb_append_str(out, ",\"bytes\":");
    uartx_sb_append_u64(out, (uint64_t)meta.raw_bytes);
    uartx_sb_append_str(out, ",\"start_cursor\":");
    uartx_sb_append_u64(out, meta.start_cursor);
    uartx_sb_append_str(out, ",\"next_cursor\":");
    uartx_sb_append_u64(out, meta.next_cursor);
    uartx_sb_append_str(out, ",\"skipped\":");
    uartx_sb_append_u64(out, meta.skipped_bytes);
    uartx_sb_append_str(out, ",\"elapsed_ms\":");
    uartx_sb_append_u64(out, meta.elapsed_ms);
    uartx_sb_append_char(out, '}');
    uartx_sb_free(&data);
    return UARTX_OK;
}

static size_t parse_patterns(const uartx_json_val_t *args, uartx_pattern_t *pats, size_t cap, bool *mode_ok) {
    const char *ms = uartx_json_get_str(args, "mode", "literal");
    uartx_match_mode_t mode = uartx_match_mode_parse(ms, mode_ok);
    if (mode_ok != NULL && !(*mode_ok)) return 0u;
    bool nocase = uartx_json_get_bool(args, "ignore_case", false);

    size_t n = 0u;
    const uartx_json_val_t *arr = uartx_json_obj_get(args, "patterns");
    if (arr != NULL && arr->type == UARTX_JSON_ARRAY) {
        for (size_t i = 0u; i < arr->as.arr.len && n < cap; i++) {
            const uartx_json_val_t *it = arr->as.arr.items[i];
            if (it->type == UARTX_JSON_STRING) {
                pats[n].mode = mode;
                pats[n].pattern = it->as.str.s;
                pats[n].pattern_len = it->as.str.len;
                pats[n].case_insensitive = nocase;
                n++;
            }
        }
    } else {
        const char *single = uartx_json_get_str(args, "pattern", NULL);
        if (single != NULL && n < cap) {
            pats[n].mode = mode;
            pats[n].pattern = single;
            pats[n].pattern_len = strlen(single);
            pats[n].case_insensitive = nocase;
            n++;
        }
    }
    return n;
}

static uartx_err_t validate_patterns_or_err(const uartx_pattern_t *pats, size_t npats,
                                            uartx_strbuf_t *out) {
    char rerr[128];
    for (size_t i = 0u; i < npats; i++) {
        uartx_err_t verr = uartx_validate_pattern(&pats[i], rerr, sizeof(rerr));
        if (verr != UARTX_OK) {
            uartx_sb_clear(out);
            uartx_sb_append_str(out, "{\"ok\":false,\"error\":");
            uartx_sb_append_json_cstr(out, uartx_err_str(verr));
            uartx_sb_append_str(out, ",\"detail\":\"invalid_regex\",\"reason\":");
            uartx_sb_append_json_cstr(out, rerr[0] != '\0' ? rerr : "regex compilation failed");
            uartx_sb_append_str(out, ",\"pattern\":");
            uartx_sb_append_json_str(out, pats[i].pattern, pats[i].pattern_len);
            uartx_sb_append_char(out, '}');
            return verr;
        }
    }
    return UARTX_OK;
}

static uartx_err_t op_expect(uartx_mgr_t *mgr, const uartx_json_val_t *args, uartx_strbuf_t *out) {
    const char *sid = uartx_json_get_str(args, "session_id", NULL);
    uartx_session_t *s = uartx_mgr_find(mgr, sid);
    if (s == NULL) {
        append_err_json(out, UARTX_ERR_NOT_FOUND, "session_not_found", "run 'uartx sessions' to list active IDs");
        return UARTX_ERR_NOT_FOUND;
    }
    uartx_pattern_t pats[UARTX_MAX_EXPECT_PATTERNS];
    bool mode_ok = false;
    size_t npats = parse_patterns(args, pats, UARTX_MAX_EXPECT_PATTERNS, &mode_ok);
    if (!mode_ok) {
        append_err_json(out, UARTX_ERR_INVALID_ARG, "invalid_mode", "valid mode: literal, regex, glob");
        return UARTX_ERR_INVALID_ARG;
    }
    if (npats == 0u) {
        append_err_json(out, UARTX_ERR_INVALID_ARG, "missing_pattern", "provide 'pattern' string or 'patterns' array");
        return UARTX_ERR_INVALID_ARG;
    }
    uartx_err_t pverr = validate_patterns_or_err(pats, npats, out);
    if (pverr != UARTX_OK) return pverr;
    bool renc_ok = false;
    uartx_encoding_t read_enc = uartx_encoding_parse(uartx_json_get_str(args, "read_encoding", "utf8"), &renc_ok);
    if (!renc_ok) {
        append_err_json(out, UARTX_ERR_INVALID_ARG, "invalid_encoding", "valid read_encoding: utf8, hex, base64");
        return UARTX_ERR_INVALID_ARG;
    }
    uint8_t *tx = NULL;
    size_t tx_len = 0u;
    if (uartx_json_obj_get(args, "data") != NULL) {
        uartx_err_t berr = build_tx_payload(args, &tx, &tx_len);
        if (berr != UARTX_OK) {
            append_err_json(out, berr, "invalid_payload", "check encoding (utf8|hex|base64), eol (none|lf|cr|crlf), and data format");
            return berr;
        }
    }
    uartx_expect_opts_t eo;
    memset(&eo, 0, sizeof(eo));
    eo.send_data = tx;
    eo.send_len = tx_len;
    eo.patterns = pats;
    eo.num_patterns = npats;
    eo.timeout_ms = (uint32_t)uartx_json_get_u64(args, "timeout_ms", UARTX_DEFAULT_TIMEOUT_MS);
    eo.max_bytes = (size_t)uartx_json_get_u64(args, "max_bytes", 32768u);
    eo.encoding = read_enc;
    eo.strip_ansi = uartx_json_get_bool(args, "strip_ansi", true);
    eo.skip_echo = uartx_json_get_bool(args, "skip_echo", false);
    eo.anchor_line = uartx_json_get_bool(args, "anchor_line", false);
    bool at_tail = uartx_json_get_bool(args, "at_tail", false);
    eo.at_tail = at_tail;
    if (!at_tail && uartx_json_obj_get(args, "cursor") != NULL) {
        eo.from_cursor = true;
        eo.cursor = uartx_json_get_u64(args, "cursor", 0u);
    }

    uartx_strbuf_t data;
    uartx_sb_init(&data);
    uartx_expect_meta_t meta;
    uartx_err_t err = uartx_session_expect(s, &eo, &data, &meta);
    free(tx);
    if (err != UARTX_OK) {
        uartx_sb_free(&data);
        append_err_json(out, err, "expect_failed", NULL);
        return err;
    }
    uartx_sb_append_str(out, "{\"ok\":true,\"matched\":");
    uartx_sb_append_str(out, meta.matched ? "true" : "false");
    uartx_sb_append_str(out, ",\"pattern_index\":");
    uartx_sb_append_u64(out, (uint64_t)meta.pattern_index);
    uartx_sb_append_str(out, ",\"data\":");
    uartx_sb_append_json_str(out, data.data, data.len);
    uartx_sb_append_str(out, ",\"bytes\":");
    uartx_sb_append_u64(out, (uint64_t)meta.raw_bytes);
    if (eo.skip_echo) {
        uartx_sb_append_str(out, ",\"echo_skipped\":");
        uartx_sb_append_u64(out, (uint64_t)meta.echo_skipped_bytes);
    }
    uartx_sb_append_str(out, ",\"next_cursor\":");
    uartx_sb_append_u64(out, meta.next_cursor);
    uartx_sb_append_str(out, ",\"elapsed_ms\":");
    uartx_sb_append_u64(out, meta.elapsed_ms);
    uartx_sb_append_char(out, '}');
    uartx_sb_free(&data);
    return UARTX_OK;
}

static uartx_err_t op_search(uartx_mgr_t *mgr, const uartx_json_val_t *args, uartx_strbuf_t *out) {
    const char *sid = uartx_json_get_str(args, "session_id", NULL);
    uartx_session_t *s = uartx_mgr_find(mgr, sid);
    if (s == NULL) {
        append_err_json(out, UARTX_ERR_NOT_FOUND, "session_not_found", "run 'uartx sessions' to list active IDs");
        return UARTX_ERR_NOT_FOUND;
    }
    uartx_pattern_t pat;
    bool mode_ok = false;
    if (parse_patterns(args, &pat, 1u, &mode_ok) == 0u) {
        if (!mode_ok) {
            append_err_json(out, UARTX_ERR_INVALID_ARG, "invalid_mode", "valid mode: literal, regex, glob");
        } else {
            append_err_json(out, UARTX_ERR_INVALID_ARG, "missing_pattern", "provide 'pattern' string");
        }
        return UARTX_ERR_INVALID_ARG;
    }
    uartx_err_t pverr = validate_patterns_or_err(&pat, 1u, out);
    if (pverr != UARTX_OK) return pverr;
    size_t max_hits = (size_t)uartx_json_get_u64(args, "max_hits", 50u);
    bool strip_ansi = uartx_json_get_bool(args, "strip_ansi", true);
    uartx_strbuf_t arr;
    uartx_sb_init(&arr);
    size_t found = 0u;
    uartx_err_t err = uartx_session_search(s, &pat, max_hits, strip_ansi, &arr, &found);
    if (err != UARTX_OK) {
        uartx_sb_free(&arr);
        append_err_json(out, err, "search_failed", NULL);
        return err;
    }
    uartx_sb_append_str(out, "{\"ok\":true,\"count\":");
    uartx_sb_append_u64(out, (uint64_t)found);
    uartx_sb_append_str(out, ",\"matches\":");
    uartx_sb_append_mem(out, arr.data, arr.len);
    uartx_sb_append_char(out, '}');
    uartx_sb_free(&arr);
    return UARTX_OK;
}

static uartx_err_t op_control(uartx_mgr_t *mgr, const uartx_json_val_t *args, uartx_strbuf_t *out) {
    const char *sid = uartx_json_get_str(args, "session_id", NULL);
    uartx_session_t *s = uartx_mgr_find(mgr, sid);
    if (s == NULL) {
        append_err_json(out, UARTX_ERR_NOT_FOUND, "session_not_found", "run 'uartx sessions' to list active IDs");
        return UARTX_ERR_NOT_FOUND;
    }
    const uartx_json_val_t *dtr_v = uartx_json_obj_get(args, "dtr");
    const uartx_json_val_t *rts_v = uartx_json_obj_get(args, "rts");
    bool send_break = uartx_json_get_bool(args, "break", false);
    uint32_t break_ms = (uint32_t)uartx_json_get_u64(args, "break_ms", 250u);
    bool flush_rx = uartx_json_get_bool(args, "flush_rx", false);
    bool flush_tx = uartx_json_get_bool(args, "flush_tx", false);
    const char *reset_s = uartx_json_get_str(args, "reset", "none");
    bool reset_ok = false;
    uartx_reset_profile_t reset = uartx_reset_profile_parse(reset_s, &reset_ok);
    if (!reset_ok) {
        append_err_json(out, UARTX_ERR_INVALID_ARG, "invalid_reset_profile",
                        "valid reset profiles: none, esp32, esp32_boot, arduino, rp2040_boot, stm32_boot, dtr, rts, break");
        return UARTX_ERR_INVALID_ARG;
    }
    uint32_t sigs = 0u;
    uartx_err_t err = uartx_session_control(
        s, dtr_v != NULL, uartx_json_get_bool(args, "dtr", false),
        rts_v != NULL, uartx_json_get_bool(args, "rts", false),
        send_break, break_ms, flush_rx, flush_tx, reset, &sigs);
    if (err != UARTX_OK) {
        append_err_json(out, err, "control_failed", NULL);
        return err;
    }
    uartx_sb_append_str(out, "{\"ok\":true,\"signals\":");
    append_signals_json(out, sigs);
    uartx_sb_append_char(out, '}');
    return UARTX_OK;
}

static uartx_err_t op_batch(uartx_mgr_t *mgr, const uartx_json_val_t *args, uartx_strbuf_t *out) {
    const uartx_json_val_t *steps = NULL;
    bool stop_on_error = true;
    if (args != NULL && args->type == UARTX_JSON_ARRAY) {
        steps = args;
    } else if (args != NULL && args->type == UARTX_JSON_OBJECT) {
        steps = uartx_json_obj_get(args, "steps");
        stop_on_error = uartx_json_get_bool(args, "stop_on_error", true);
    }
    if (steps == NULL || steps->type != UARTX_JSON_ARRAY) {
        append_err_json(out, UARTX_ERR_INVALID_ARG, "missing_steps_array",
                        "expected {\"steps\":[{\"op\":\"...\",...}]} or a JSON array of step objects");
        return UARTX_ERR_INVALID_ARG;
    }
    if (steps->as.arr.len > UARTX_MAX_BATCH_STEPS) {
        uartx_sb_clear(out);
        uartx_sb_append_str(out, "{\"ok\":false,\"error\":\"limit_exceeded\",\"detail\":\"batch_too_large\",\"max_steps\":");
        uartx_sb_append_u64(out, (uint64_t)UARTX_MAX_BATCH_STEPS);
        uartx_sb_append_str(out, ",\"received\":");
        uartx_sb_append_u64(out, (uint64_t)steps->as.arr.len);
        uartx_sb_append_str(out, ",\"hint\":\"split into batches of <= 256 steps\"}");
        return UARTX_ERR_LIMIT;
    }
    uartx_sb_append_str(out, "{\"ok\":true,\"acks\":[");
    size_t executed = 0u;
    bool all_ok = true;
    for (size_t i = 0u; i < steps->as.arr.len; i++) {
        const uartx_json_val_t *st = steps->as.arr.items[i];
        const char *op = uartx_json_get_str(st, "op", "");
        if (i > 0u) uartx_sb_append_char(out, ',');
        uartx_strbuf_t step_out;
        uartx_sb_init(&step_out);
        uartx_err_t serr = UARTX_OK;
        if (st->type != UARTX_JSON_OBJECT || op[0] == '\0') {
            serr = UARTX_ERR_INVALID_ARG;
            append_err_json(&step_out, serr, "missing_step_op",
                            "each step must be an object with string field 'op'");
        } else if (strcmp(op, "sleep") == 0) {
            uint32_t ms = (uint32_t)uartx_json_get_u64(st, "ms", 50u);
            uartx_sleep_ms(ms);
            uartx_sb_append_str(&step_out, "{\"ok\":true,\"slept_ms\":");
            uartx_sb_append_u64(&step_out, ms);
            uartx_sb_append_char(&step_out, '}');
        } else if (strcmp(op, "batch") == 0) {
            serr = UARTX_ERR_INVALID_ARG;
            append_err_json(&step_out, serr, "nested_batch_disallowed", "flatten steps into top-level array");
        } else {
            serr = uartx_dispatch_op(mgr, op, st, &step_out);
        }
        uartx_sb_append_str(out, "{\"step\":");
        uartx_sb_append_u64(out, (uint64_t)i);
        uartx_sb_append_str(out, ",\"op\":");
        uartx_sb_append_json_cstr(out, op);
        uartx_sb_append_str(out, ",\"result\":");
        uartx_sb_append_mem(out, step_out.data, step_out.len);
        uartx_sb_append_char(out, '}');
        uartx_sb_free(&step_out);
        executed++;
        if (serr != UARTX_OK) {
            all_ok = false;
            if (stop_on_error) break;
        }
    }
    uartx_sb_append_str(out, "],\"executed\":");
    uartx_sb_append_u64(out, (uint64_t)executed);
    uartx_sb_append_str(out, ",\"all_ok\":");
    uartx_sb_append_str(out, all_ok ? "true" : "false");
    uartx_sb_append_char(out, '}');
    return UARTX_OK;
}

uartx_err_t uartx_dispatch_op(uartx_mgr_t *mgr, const char *op,
                              const uartx_json_val_t *args, uartx_strbuf_t *out_json) {
    if (mgr == NULL || op == NULL || out_json == NULL) return UARTX_ERR_INVALID_ARG;
    if (strcmp(op, "discover") == 0) return op_discover(out_json);
    if (strcmp(op, "open") == 0)     return op_open(mgr, args, out_json);
    if (strcmp(op, "sessions") == 0) return op_sessions(mgr, out_json);
    if (strcmp(op, "write") == 0)    return op_write(mgr, args, out_json);
    if (strcmp(op, "read") == 0)     return op_read(mgr, args, out_json);
    if (strcmp(op, "expect") == 0)   return op_expect(mgr, args, out_json);
    if (strcmp(op, "search") == 0)   return op_search(mgr, args, out_json);
    if (strcmp(op, "control") == 0)  return op_control(mgr, args, out_json);
    if (strcmp(op, "batch") == 0)    return op_batch(mgr, args, out_json);
    if (strcmp(op, "close") == 0) {
        const char *sid = uartx_json_get_str(args, "session_id", NULL);
        uartx_err_t err = uartx_mgr_close(mgr, sid);
        if (err != UARTX_OK) {
            append_err_json(out_json, err, "session_not_found", "run 'uartx sessions' to list active IDs");
            return err;
        }
        uartx_sb_append_str(out_json, "{\"ok\":true,\"closed\":");
        uartx_sb_append_json_cstr(out_json, sid);
        uartx_sb_append_char(out_json, '}');
        return UARTX_OK;
    }
    append_err_json(out_json, UARTX_ERR_UNSUPPORTED, op,
                    "valid ops: discover, open, close, sessions, write, read, expect, search, control, batch");
    return UARTX_ERR_UNSUPPORTED;
}
