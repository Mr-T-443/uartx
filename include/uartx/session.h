#ifndef UARTX_SESSION_H
#define UARTX_SESSION_H

#include "uartx/codec.h"
#include "uartx/hal.h"
#include "uartx/matcher.h"
#include "uartx/ringbuf.h"
#include "uartx/types.h"

#include <stdio.h>

typedef struct {
    char             id[UARTX_MAX_ID_LEN];
    char             path[UARTX_MAX_PATH_LEN];
    char             capture_path[UARTX_MAX_PATH_LEN];
    uartx_port_cfg_t cfg;
    uartx_state_t    state;
    uartx_port_t    *port;
    uartx_ringbuf_t  rx_buf;
    FILE            *capture_fp;
    uint64_t         default_cursor;
    uint64_t         created_ms;
    uint64_t         connected_ms;
    uint64_t         last_rx_ms;
    uint64_t         last_tx_ms;
    uint64_t         next_reconnect_ms;
    uint32_t         reconnect_backoff_ms;
    uint32_t         reconnect_count;
    uint64_t         tx_bytes;
    uint64_t         rx_bytes;
    bool             auto_reconnect;
    bool             capture_timestamps;
    bool             capture_tx;
} uartx_session_t;

typedef struct {
    uartx_session_t *sessions[UARTX_MAX_SESSIONS];
    size_t           count;
    uint64_t         next_seq;
} uartx_mgr_t;

typedef struct {
    const char      *id;           /* Optional custom session ID */
    const char      *path;         /* Device path (e.g. /dev/ttyUSB0 or COM3) */
    uartx_port_cfg_t cfg;
    size_t           ring_cap;     /* 0 = UARTX_DEFAULT_RING_CAP */
    bool             auto_reconnect;
    const char      *capture_path; /* Optional capture file path */
    bool             capture_timestamps;
    bool             capture_tx;   /* Explicitly opt-in TX logging (default false) */
} uartx_open_opts_t;

typedef struct {
    uint64_t         cursor;       /* 0 + use_default_cursor=true -> session's default cursor */
    bool             use_default_cursor;
    bool             at_tail;      /* Non-destructively start from current head cursor */
    bool             advance_cursor;
    uint32_t         timeout_ms;
    uint32_t         idle_ms;
    size_t           max_bytes;
    uartx_encoding_t encoding;
    bool             strip_ansi;
} uartx_read_opts_t;

typedef struct {
    uint64_t start_cursor;
    uint64_t next_cursor;
    uint64_t skipped_bytes;
    size_t   raw_bytes;
    uint64_t elapsed_ms;
    bool     timed_out;
    bool     idle_reached;
} uartx_read_meta_t;

typedef struct {
    const uint8_t         *send_data;
    size_t                 send_len;
    const uartx_pattern_t *patterns;
    size_t                 num_patterns;
    uint32_t               timeout_ms;
    size_t                 max_bytes;
    uartx_encoding_t       encoding;
    bool                   strip_ansi;
    bool                   from_cursor;
    bool                  at_tail;
    uint64_t               cursor;
    bool                   skip_echo;   /* Skip echoed command line before matching */
    bool                   anchor_line; /* Only match patterns at start of line */
} uartx_expect_opts_t;

typedef struct {
    bool     matched;
    size_t   pattern_index;
    uint64_t next_cursor;
    size_t   raw_bytes;
    size_t   echo_skipped_bytes;
    uint64_t elapsed_ms;
} uartx_expect_meta_t;

void uartx_mgr_init(uartx_mgr_t *mgr);
void uartx_mgr_destroy(uartx_mgr_t *mgr);

uartx_err_t      uartx_mgr_open(uartx_mgr_t *mgr, const uartx_open_opts_t *opts, uartx_session_t **out);
uartx_err_t      uartx_mgr_close(uartx_mgr_t *mgr, const char *id);
uartx_session_t *uartx_mgr_find(uartx_mgr_t *mgr, const char *id);

/* Pump RX and auto-reconnect state machine for all sessions (non-blocking) */
void uartx_mgr_poll_once(uartx_mgr_t *mgr, uint32_t wait_ms);

/* Drain any immediately available RX bytes into ring buffer (for race-free head snapshot) */
void uartx_session_drain_rx(uartx_session_t *s);

/* Session operations */
uartx_err_t uartx_session_write(uartx_session_t *s,
                                const uint8_t *data,
                                size_t len,
                                uint32_t timeout_ms,
                                size_t *out_written);

uartx_err_t uartx_session_read(uartx_session_t *s,
                               const uartx_read_opts_t *opts,
                               uartx_strbuf_t *out_data,
                               uartx_read_meta_t *out_meta);

uartx_err_t uartx_session_expect(uartx_session_t *s,
                                 const uartx_expect_opts_t *opts,
                                 uartx_strbuf_t *out_data,
                                 uartx_expect_meta_t *out_meta);

uartx_err_t uartx_session_search(uartx_session_t *s,
                                 const uartx_pattern_t *pat,
                                 size_t max_hits,
                                 bool strip_ansi,
                                 uartx_strbuf_t *out_json_array,
                                 size_t *out_hits);

uartx_err_t uartx_session_control(uartx_session_t *s,
                                  bool set_dtr, bool dtr_val,
                                  bool set_rts, bool rts_val,
                                  bool send_break, uint32_t break_ms,
                                  bool flush_rx, bool flush_tx,
                                  uartx_reset_profile_t reset_profile,
                                  uint32_t *out_signals);

/* Unified JSON RPC dispatcher shared by CLI-daemon and MCP server */
uartx_err_t uartx_dispatch_op(uartx_mgr_t *mgr,
                              const char *op,
                              const uartx_json_val_t *args,
                              uartx_strbuf_t *out_json);

#endif /* UARTX_SESSION_H */
