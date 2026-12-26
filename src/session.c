#if !defined(_WIN32)
#define _POSIX_C_SOURCE 200809L
#include <poll.h>
#endif

#include "uartx/session.h"
#include "uartx/time_util.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static void write_capture_binary_safe(FILE *fp, const uint8_t *buf, size_t len) {
    static const char hex[] = "0123456789abcdef";
    for (size_t i = 0u; i < len; i++) {
        uint8_t c = buf[i];
        if (c == '\\') {
            fputs("\\\\", fp);
        } else if (c == '\r') {
            fputs("\\r", fp);
        } else if (c == '\n') {
            fputs("\\n", fp);
        } else if (c == '\t') {
            fputs("\\t", fp);
        } else if (c >= 0x20u && c <= 0x7Eu) {
            fputc((int)c, fp);
        } else {
            char esc[4] = {'\\', 'x', hex[c >> 4u], hex[c & 0x0Fu]};
            (void)fwrite(esc, 1u, 4u, fp);
        }
    }
    fputc('\n', fp);
}

static void write_capture(uartx_session_t *s, bool is_tx, const uint8_t *buf, size_t len) {
    if (s->capture_fp == NULL || len == 0u) return;
    if (is_tx && !s->capture_tx) return;
    if (s->capture_tx || s->capture_timestamps) {
        fprintf(s->capture_fp, "[%llu] %s (%zuB) ",
                (unsigned long long)uartx_wall_ms(),
                is_tx ? ">>>" : "<<<",
                len);
        write_capture_binary_safe(s->capture_fp, buf, len);
    } else {
        (void)fwrite(buf, 1u, len, s->capture_fp);
    }
    (void)fflush(s->capture_fp);
}

static void session_transition_disconnect(uartx_session_t *s, uint64_t now_ms) {
    if (s->port != NULL) {
        uartx_hal_close(s->port);
        s->port = NULL;
    }
    if (s->auto_reconnect) {
        s->state = UARTX_STATE_RECONNECTING;
        s->reconnect_backoff_ms = UARTX_RECONNECT_MIN_MS;
        s->next_reconnect_ms = now_ms + s->reconnect_backoff_ms;
    } else {
        s->state = UARTX_STATE_CLOSED;
    }
}

static void session_try_reconnect(uartx_session_t *s, uint64_t now_ms) {
    if (s->state != UARTX_STATE_RECONNECTING) return;
    if ((int64_t)(now_ms - s->next_reconnect_ms) < 0) return;
    uartx_port_t *p = NULL;
    if (uartx_hal_open(s->path, &s->cfg, &p) == UARTX_OK) {
        s->port = p;
        s->state = UARTX_STATE_CONNECTED;
        s->connected_ms = now_ms;
        s->reconnect_count++;
        s->reconnect_backoff_ms = UARTX_RECONNECT_MIN_MS;
        return;
    }
    uint32_t next_bo = s->reconnect_backoff_ms * 2u;
    if (next_bo > UARTX_RECONNECT_MAX_MS) next_bo = UARTX_RECONNECT_MAX_MS;
    s->reconnect_backoff_ms = next_bo;
    s->next_reconnect_ms = now_ms + next_bo;
}

void uartx_session_drain_rx(uartx_session_t *s) {
    if (s == NULL || s->state != UARTX_STATE_CONNECTED || s->port == NULL) return;
    uint8_t tmp[4096];
    for (int iter = 0; iter < 16; iter++) {
        size_t got = 0u;
        uartx_err_t err = uartx_hal_read(s->port, tmp, sizeof(tmp), &got);
        if (err == UARTX_ERR_DISCONNECTED) {
            session_transition_disconnect(s, uartx_now_ms());
            return;
        }
        if (err != UARTX_OK || got == 0u) break;
        uartx_rb_write(&s->rx_buf, tmp, got);
        s->rx_bytes += (uint64_t)got;
        s->last_rx_ms = uartx_now_ms();
        write_capture(s, false, tmp, got);
    }
}

void uartx_mgr_init(uartx_mgr_t *mgr) {
    if (mgr == NULL) return;
    memset(mgr, 0, sizeof(*mgr));
    mgr->next_seq = 1u;
}

static void session_free(uartx_session_t *s) {
    if (s == NULL) return;
    s->state = UARTX_STATE_CLOSING;
    if (s->port != NULL) {
        uartx_hal_close(s->port);
        s->port = NULL;
    }
    if (s->capture_fp != NULL) {
        fclose(s->capture_fp);
        s->capture_fp = NULL;
    }
    uartx_rb_free(&s->rx_buf);
    s->state = UARTX_STATE_CLOSED;
    free(s);
}

void uartx_mgr_destroy(uartx_mgr_t *mgr) {
    if (mgr == NULL) return;
    for (size_t i = 0u; i < mgr->count; i++) {
        session_free(mgr->sessions[i]);
        mgr->sessions[i] = NULL;
    }
    mgr->count = 0u;
}

uartx_session_t *uartx_mgr_find(uartx_mgr_t *mgr, const char *id) {
    if (mgr == NULL || id == NULL || id[0] == '\0') return NULL;
    for (size_t i = 0u; i < mgr->count; i++) {
        if (strcmp(mgr->sessions[i]->id, id) == 0) return mgr->sessions[i];
    }
    return NULL;
}

uartx_err_t uartx_mgr_open(uartx_mgr_t *mgr, const uartx_open_opts_t *opts, uartx_session_t **out) {
    if (mgr == NULL || opts == NULL || opts->path == NULL || opts->path[0] == '\0') {
        return UARTX_ERR_INVALID_ARG;
    }
    if (mgr->count >= UARTX_MAX_SESSIONS) return UARTX_ERR_LIMIT;
    if (opts->id != NULL && opts->id[0] != '\0' && uartx_mgr_find(mgr, opts->id) != NULL) {
        return UARTX_ERR_ALREADY_EXISTS;
    }
    uartx_session_t *s = (uartx_session_t *)calloc(1u, sizeof(*s));
    if (s == NULL) return UARTX_ERR_NOMEM;
    uartx_err_t err = uartx_rb_init(&s->rx_buf, opts->ring_cap);
    if (err != UARTX_OK) { free(s); return err; }
    s->state = UARTX_STATE_CONNECTING;
    s->cfg = opts->cfg;
    s->auto_reconnect = opts->auto_reconnect;
    s->capture_timestamps = opts->capture_timestamps;
    s->capture_tx = opts->capture_tx;
    snprintf(s->path, sizeof(s->path), "%s", opts->path);
    if (opts->id != NULL && opts->id[0] != '\0') {
        snprintf(s->id, sizeof(s->id), "%s", opts->id);
    } else {
        snprintf(s->id, sizeof(s->id), "s%llu", (unsigned long long)(mgr->next_seq++));
    }
    if (opts->capture_path != NULL && opts->capture_path[0] != '\0') {
        snprintf(s->capture_path, sizeof(s->capture_path), "%s", opts->capture_path);
        s->capture_fp = fopen(opts->capture_path, "ab");
        if (s->capture_fp == NULL) { session_free(s); return UARTX_ERR_IO; }
    }
    err = uartx_hal_open(s->path, &s->cfg, &s->port);
    if (err != UARTX_OK) { session_free(s); return err; }
    uint64_t now = uartx_now_ms();
    s->created_ms = now;
    s->connected_ms = now;
    s->state = UARTX_STATE_CONNECTED;
    mgr->sessions[mgr->count++] = s;
    if (out != NULL) *out = s;
    return UARTX_OK;
}

uartx_err_t uartx_mgr_close(uartx_mgr_t *mgr, const char *id) {
    if (mgr == NULL || id == NULL) return UARTX_ERR_INVALID_ARG;
    for (size_t i = 0u; i < mgr->count; i++) {
        if (strcmp(mgr->sessions[i]->id, id) == 0) {
            session_free(mgr->sessions[i]);
            for (size_t j = i + 1u; j < mgr->count; j++) {
                mgr->sessions[j - 1u] = mgr->sessions[j];
            }
            mgr->sessions[--mgr->count] = NULL;
            return UARTX_OK;
        }
    }
    return UARTX_ERR_NOT_FOUND;
}

void uartx_mgr_poll_once(uartx_mgr_t *mgr, uint32_t wait_ms) {
    if (mgr == NULL) return;
    uint64_t now = uartx_now_ms();
    for (size_t i = 0u; i < mgr->count; i++) {
        if (mgr->sessions[i]->state == UARTX_STATE_RECONNECTING) {
            session_try_reconnect(mgr->sessions[i], now);
        }
    }
#if !defined(_WIN32)
    struct pollfd pfds[UARTX_MAX_SESSIONS];
    size_t idx_map[UARTX_MAX_SESSIONS];
    nfds_t nfds = 0;
    for (size_t i = 0u; i < mgr->count; i++) {
        int fd = uartx_hal_native_fd(mgr->sessions[i]->port);
        if (mgr->sessions[i]->state == UARTX_STATE_CONNECTED && fd >= 0) {
            pfds[nfds].fd = fd;
            pfds[nfds].events = POLLIN;
            pfds[nfds].revents = 0;
            idx_map[nfds] = i;
            nfds++;
        }
    }
    if (nfds == 0) {
        if (wait_ms > 0u) uartx_sleep_ms(wait_ms);
        return;
    }
    if (poll(pfds, nfds, (int)wait_ms) > 0) {
        for (nfds_t k = 0; k < nfds; k++) {
            if (pfds[k].revents & (POLLIN | POLLHUP | POLLERR)) {
                uartx_session_drain_rx(mgr->sessions[idx_map[k]]);
            }
        }
    }
#else
    if (wait_ms > 0u) uartx_sleep_ms(wait_ms);
    for (size_t i = 0u; i < mgr->count; i++) {
        uartx_session_drain_rx(mgr->sessions[i]);
    }
#endif
}

uartx_err_t uartx_session_write(uartx_session_t *s, const uint8_t *data, size_t len,
                                uint32_t timeout_ms, size_t *out_written) {
    if (s == NULL || out_written == NULL) return UARTX_ERR_INVALID_ARG;
    *out_written = 0u;
    if (s->state != UARTX_STATE_CONNECTED || s->port == NULL) return UARTX_ERR_DISCONNECTED;
    uartx_err_t err = uartx_hal_write(s->port, data, len,
                                      timeout_ms == 0u ? UARTX_DEFAULT_TIMEOUT_MS : timeout_ms,
                                      out_written);
    if (err == UARTX_ERR_DISCONNECTED) {
        session_transition_disconnect(s, uartx_now_ms());
        return err;
    }
    if (*out_written > 0u) {
        s->tx_bytes += (uint64_t)*out_written;
        s->last_tx_ms = uartx_now_ms();
        write_capture(s, true, data, *out_written);
    }
    return err;
}

uartx_err_t uartx_session_read(uartx_session_t *s, const uartx_read_opts_t *opts,
                               uartx_strbuf_t *out_data, uartx_read_meta_t *out_meta) {
    if (s == NULL || opts == NULL || out_data == NULL || out_meta == NULL) {
        return UARTX_ERR_INVALID_ARG;
    }
    memset(out_meta, 0, sizeof(*out_meta));
    uint64_t start = uartx_now_ms();
    uartx_session_drain_rx(s);
    uint64_t cursor = opts->at_tail
                          ? uartx_rb_head_cursor(&s->rx_buf)
                          : (opts->use_default_cursor ? s->default_cursor : opts->cursor);
    size_t max_bytes = (opts->max_bytes == 0u) ? 65536u : opts->max_bytes;
    uint64_t last_rx = start;
    bool got_any = (uartx_rb_head_cursor(&s->rx_buf) > cursor);
    if (got_any) last_rx = uartx_now_ms();

    while (s->state == UARTX_STATE_CONNECTED && s->port != NULL) {
        uint64_t avail = (uartx_rb_head_cursor(&s->rx_buf) > cursor)
                             ? (uartx_rb_head_cursor(&s->rx_buf) - cursor)
                             : 0u;
        if (avail >= (uint64_t)max_bytes) break;
        uint64_t now = uartx_now_ms();
        uint32_t rem = uartx_remaining_ms(now, start, opts->timeout_ms);
        if (rem == 0u) { out_meta->timed_out = !got_any; break; }
        if (got_any && opts->idle_ms > 0u) {
            uint32_t idle_rem = uartx_remaining_ms(now, last_rx, opts->idle_ms);
            if (idle_rem == 0u) { out_meta->idle_reached = true; break; }
            if (idle_rem < rem) rem = idle_rem;
        }
        bool ready = false;
        uartx_err_t werr = uartx_hal_wait_rx(s->port, rem, &ready);
        if (werr == UARTX_ERR_DISCONNECTED) {
            session_transition_disconnect(s, uartx_now_ms());
            break;
        }
        if (ready) {
            uint64_t before = uartx_rb_head_cursor(&s->rx_buf);
            uartx_session_drain_rx(s);
            if (uartx_rb_head_cursor(&s->rx_buf) > before) {
                got_any = true;
                last_rx = uartx_now_ms();
            }
        }
    }

    uint8_t *raw = (uint8_t *)malloc(max_bytes);
    if (raw == NULL) return UARTX_ERR_NOMEM;
    out_meta->start_cursor = cursor;
    size_t n = uartx_rb_read_from(&s->rx_buf, &cursor, raw, max_bytes, &out_meta->skipped_bytes);
    if (opts->advance_cursor) s->default_cursor = cursor;
    out_meta->next_cursor = cursor;
    out_meta->raw_bytes = n;
    out_meta->elapsed_ms = uartx_elapsed_ms(uartx_now_ms(), start);
    uartx_err_t err = uartx_encode_payload(raw, n, opts->encoding, opts->strip_ansi, out_data);
    free(raw);
    return err;
}

/*
 * Smart echo skipper: skips echoed command prefix + trailing CR/LF without hanging
 * when echo is disabled. Returns:
 *   0 = waiting for more bytes (prefix matches so far, newline not yet seen)
 *   1 = echo resolved (skip_out set to bytes to skip before matching)
 */
static int compute_echo_skip(const uint8_t *rx, size_t rx_len,
                             const uint8_t *tx, size_t tx_len,
                             size_t *skip_out) {
    *skip_out = 0u;
    size_t cmd_len = tx_len;
    while (cmd_len > 0u && (tx[cmd_len - 1u] == '\r' || tx[cmd_len - 1u] == '\n')) {
        cmd_len--;
    }
    if (cmd_len == 0u) return 1;
    size_t cmp = (rx_len < cmd_len) ? rx_len : cmd_len;
    if (memcmp(rx, tx, cmp) != 0) {
        /* Diverged from sent command: device is not echoing -> match from byte 0 */
        return 1;
    }
    if (rx_len < cmd_len) return 0;
    /* Command matched; advance past trailing CR/LF of echoed line */
    size_t pos = cmd_len;
    while (pos < rx_len && rx[pos] == '\r') pos++;
    if (pos < rx_len && rx[pos] == '\n') {
        *skip_out = pos + 1u;
        return 1;
    }
    /* Wait for newline if nothing else has arrived after the echoed command yet */
    if (pos == rx_len) return 0;
    *skip_out = pos;
    return 1;
}

static uartx_err_t match_line_anchored(const uint8_t *line, size_t trimmed_len,
                                       const uartx_expect_opts_t *opts, uartx_match_result_t *mr) {
    for (size_t i = 0u; i < opts->num_patterns; i++) {
        const uartx_pattern_t *pat = &opts->patterns[i];
        if (pat->mode == UARTX_MATCH_LITERAL && !pat->case_insensitive) {
            if (pat->pattern_len > 0u && trimmed_len >= pat->pattern_len &&
                memcmp(line + trimmed_len - pat->pattern_len, pat->pattern, pat->pattern_len) == 0) {
                mr->matched = true;
                mr->pattern_index = i;
                mr->match_start = trimmed_len - pat->pattern_len;
                mr->match_end = trimmed_len;
                return UARTX_OK;
            }
            continue;
        }
        size_t off = 0u;
        while (off < trimmed_len) {
            uartx_match_result_t cur;
            uartx_err_t merr = uartx_match_any(line + off, trimmed_len - off, pat, 1u, &cur);
            if (merr != UARTX_OK) return merr;
            if (!cur.matched) break;
            if (off + cur.match_end == trimmed_len) {
                mr->matched = true;
                mr->pattern_index = i;
                mr->match_start = off + cur.match_start;
                mr->match_end = trimmed_len;
                return UARTX_OK;
            }
            off += (cur.match_end > 0u) ? cur.match_end : 1u;
        }
    }
    return UARTX_OK;
}

static uartx_err_t match_prompt_anchored(const uint8_t *buf, size_t len, size_t search_off,
                                         const uartx_expect_opts_t *opts, uartx_match_result_t *mr) {
    size_t pos = search_off;
    while (pos <= len) {
        const uint8_t *nl = (const uint8_t *)memchr(buf + pos, '\n', len - pos);
        size_t line_end = (nl != NULL) ? (size_t)(nl - buf) : len;
        size_t line_len = line_end - pos;
        if (line_len > 0u && buf[pos + line_len - 1u] == '\r') line_len--;
        size_t trimmed_len = line_len;
        while (trimmed_len > 0u && (buf[pos + trimmed_len - 1u] == ' ' || buf[pos + trimmed_len - 1u] == '\t')) {
            trimmed_len--;
        }
        uartx_match_result_t cur;
        memset(&cur, 0, sizeof(cur));
        if (trimmed_len > 0u) {
            uartx_err_t merr = match_line_anchored(buf + pos, trimmed_len, opts, &cur);
            if (merr != UARTX_OK) return merr;
            if (cur.matched) {
                *mr = cur;
                mr->match_start = pos + cur.match_start;
                mr->match_end = (nl != NULL) ? (line_end + 1u) : len;
                return UARTX_OK;
            }
        }
        if (nl == NULL) break;
        pos = line_end + 1u;
    }
    return UARTX_OK;
}

uartx_err_t uartx_session_expect(uartx_session_t *s, const uartx_expect_opts_t *opts,
                                 uartx_strbuf_t *out_data, uartx_expect_meta_t *out_meta) {
    if (s == NULL || opts == NULL || out_data == NULL || out_meta == NULL || opts->num_patterns == 0u) {
        return UARTX_ERR_INVALID_ARG;
    }
    memset(out_meta, 0, sizeof(*out_meta));
    uint64_t start = uartx_now_ms();
    uartx_session_drain_rx(s);
    uint64_t base_cursor = opts->at_tail ? uartx_rb_head_cursor(&s->rx_buf) : (opts->from_cursor ? opts->cursor : s->default_cursor);

    if (opts->send_data != NULL && opts->send_len > 0u) {
        size_t sent = 0u;
        uartx_err_t werr = uartx_session_write(s, opts->send_data, opts->send_len, opts->timeout_ms, &sent);
        if (werr != UARTX_OK) return werr;
    }

    size_t max_bytes = (opts->max_bytes == 0u) ? 65536u : opts->max_bytes;
    uint8_t *buf = (uint8_t *)malloc(max_bytes);
    if (buf == NULL) return UARTX_ERR_NOMEM;

    size_t got = 0u;
    size_t echo_skip = 0u;
    uartx_match_result_t mr;
    memset(&mr, 0, sizeof(mr));

    for (;;) {
        uartx_session_drain_rx(s);
        got = uartx_rb_peek_from(&s->rx_buf, base_cursor, buf, max_bytes);
        bool ready_to_match = true;
        if (opts->skip_echo && opts->send_data != NULL && opts->send_len > 0u) {
            ready_to_match = (compute_echo_skip(buf, got, opts->send_data, opts->send_len, &echo_skip) != 0);
        }
        if (ready_to_match && got > echo_skip) {
            if (opts->anchor_line) {
                uartx_err_t merr = match_prompt_anchored(buf, got, echo_skip, opts, &mr);
                if (merr != UARTX_OK) { free(buf); return merr; }
                if (mr.matched) {
                    got = mr.match_end;
                    break;
                }
            } else {
                uartx_err_t merr = uartx_match_any(buf + echo_skip, got - echo_skip,
                                                   opts->patterns, opts->num_patterns, &mr);
                if (merr != UARTX_OK) { free(buf); return merr; }
                if (mr.matched) {
                    mr.match_start += echo_skip;
                    mr.match_end += echo_skip;
                    got = mr.match_end;
                    break;
                }
            }
        }
        if (got >= max_bytes || s->state != UARTX_STATE_CONNECTED || s->port == NULL) break;
        uint32_t rem = uartx_remaining_ms(uartx_now_ms(), start, opts->timeout_ms);
        if (rem == 0u) break;
        bool ready = false;
        uartx_err_t werr = uartx_hal_wait_rx(s->port, rem, &ready);
        if (werr == UARTX_ERR_DISCONNECTED) {
            session_transition_disconnect(s, uartx_now_ms());
            break;
        }
    }

    uint64_t oldest = uartx_rb_oldest_cursor(&s->rx_buf);
    uint64_t eff_base = (base_cursor < oldest) ? oldest : base_cursor;
    uint64_t next_cur = eff_base + (uint64_t)got;
    s->default_cursor = next_cur;

    out_meta->matched = mr.matched;
    out_meta->pattern_index = mr.pattern_index;
    out_meta->next_cursor = next_cur;
    out_meta->echo_skipped_bytes = echo_skip;
    out_meta->raw_bytes = (got > echo_skip) ? (got - echo_skip) : 0u;
    out_meta->elapsed_ms = uartx_elapsed_ms(uartx_now_ms(), start);

    const uint8_t *out_ptr = (got > echo_skip) ? (buf + echo_skip) : buf;
    uartx_err_t err = uartx_encode_payload(out_ptr, out_meta->raw_bytes,
                                           opts->encoding, opts->strip_ansi, out_data);
    free(buf);
    return err;
}

uartx_err_t uartx_session_search(uartx_session_t *s, const uartx_pattern_t *pat,
                                 size_t max_hits, bool strip_ansi,
                                 uartx_strbuf_t *out_json_array, size_t *out_hits) {
    if (s == NULL || pat == NULL || out_json_array == NULL || out_hits == NULL) {
        return UARTX_ERR_INVALID_ARG;
    }
    uartx_session_drain_rx(s);
    size_t used = uartx_rb_used(&s->rx_buf);
    uint64_t oldest = uartx_rb_oldest_cursor(&s->rx_buf);
    uint8_t *raw = (uint8_t *)malloc(used + 1u);
    if (raw == NULL) return UARTX_ERR_NOMEM;
    size_t n = uartx_rb_peek_from(&s->rx_buf, oldest, raw, used);

    if (strip_ansi && n > 0u) n = uartx_strip_ansi(raw, n, raw, n);
    size_t limit = (max_hits == 0u || max_hits > 256u) ? 64u : max_hits;
    uartx_search_hit_t *hits = (uartx_search_hit_t *)calloc(limit, sizeof(*hits));
    if (hits == NULL) { free(raw); return UARTX_ERR_NOMEM; }
    uartx_err_t err = uartx_search_lines(raw, n, pat, hits, limit, out_hits);
    if (err == UARTX_OK) {
        uartx_sb_append_char(out_json_array, '[');
        for (size_t i = 0u; i < *out_hits; i++) {
            if (i > 0u) uartx_sb_append_char(out_json_array, ',');
            uartx_sb_append_str(out_json_array, "{\"line\":");
            uartx_sb_append_u64(out_json_array, (uint64_t)hits[i].line_num);
            uartx_sb_append_str(out_json_array, ",\"cursor\":");
            uartx_sb_append_u64(out_json_array, oldest + (uint64_t)hits[i].offset);
            uartx_sb_append_str(out_json_array, ",\"text\":");
            uartx_sb_append_json_str(out_json_array, (const char *)(raw + hits[i].offset), hits[i].len);
            uartx_sb_append_char(out_json_array, '}');
        }
        uartx_sb_append_char(out_json_array, ']');
    }
    free(hits);
    free(raw);
    return err;
}

uartx_err_t uartx_session_control(uartx_session_t *s,
                                  bool set_dtr, bool dtr_val,
                                  bool set_rts, bool rts_val,
                                  bool send_break, uint32_t break_ms,
                                  bool flush_rx, bool flush_tx,
                                  uartx_reset_profile_t reset_profile,
                                  uint32_t *out_signals) {
    if (s == NULL) return UARTX_ERR_INVALID_ARG;
    if (s->state != UARTX_STATE_CONNECTED || s->port == NULL) return UARTX_ERR_DISCONNECTED;
    if (flush_rx || flush_tx) {
        (void)uartx_hal_flush(s->port, flush_rx, flush_tx);
        if (flush_rx) uartx_rb_clear(&s->rx_buf);
    }
    uint32_t set_m = (set_dtr && dtr_val ? UARTX_SIG_DTR : 0u) |
                     (set_rts && rts_val ? UARTX_SIG_RTS : 0u);
    uint32_t clr_m = (set_dtr && !dtr_val ? UARTX_SIG_DTR : 0u) |
                     (set_rts && !rts_val ? UARTX_SIG_RTS : 0u);
    if (set_m != 0u || clr_m != 0u) {
        uartx_err_t err = uartx_hal_set_signals(s->port, set_m, clr_m);
        if (err != UARTX_OK) return err;
    }
    if (send_break) {
        uartx_err_t err = uartx_hal_send_break(s->port, break_ms);
        if (err != UARTX_OK) return err;
    }
    if (reset_profile != UARTX_RESET_NONE) {
        uartx_err_t err = uartx_hal_reset(s->port, s->path, &s->cfg, reset_profile);
        if (err != UARTX_OK) return err;
    }
    if (out_signals != NULL) (void)uartx_hal_get_signals(s->port, out_signals);
    return UARTX_OK;
}
