#ifndef UARTX_TYPES_H
#define UARTX_TYPES_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define UARTX_VERSION "1.0.4"
#define UARTX_NAME "uartx"

/* Centralized compile-time limits */
#define UARTX_MAX_SESSIONS          64u
#define UARTX_MAX_PORTS             128u
#define UARTX_MAX_PATH_LEN          256u
#define UARTX_MAX_NAME_LEN          128u
#define UARTX_MAX_ID_LEN            64u
#define UARTX_DEFAULT_BAUD          115200u
#define UARTX_DEFAULT_RING_CAP      (256u * 1024u)
#define UARTX_MIN_RING_CAP          4096u
#define UARTX_MAX_RING_CAP          (64u * 1024u * 1024u)
#define UARTX_DEFAULT_TIMEOUT_MS    2000u
#define UARTX_DEFAULT_IDLE_MS       100u
#define UARTX_RECONNECT_MIN_MS      200u
#define UARTX_RECONNECT_MAX_MS      10000u
#define UARTX_MAX_EXPECT_PATTERNS   16u
#define UARTX_MAX_BATCH_STEPS       256u
#define UARTX_MAX_JSON_DEPTH        32u
#define UARTX_MAX_IPC_FRAME_BYTES   (4u * 1024u * 1024u)

typedef enum {
    UARTX_OK = 0,
    UARTX_ERR_INVALID_ARG = -1,
    UARTX_ERR_NOMEM = -2,
    UARTX_ERR_IO = -3,
    UARTX_ERR_NOT_FOUND = -4,
    UARTX_ERR_BUSY = -5,
    UARTX_ERR_TIMEOUT = -6,
    UARTX_ERR_OVERFLOW = -7,
    UARTX_ERR_DISCONNECTED = -8,
    UARTX_ERR_UNSUPPORTED = -9,
    UARTX_ERR_PARSE = -10,
    UARTX_ERR_LIMIT = -11,
    UARTX_ERR_PERMISSION = -12,
    UARTX_ERR_ALREADY_EXISTS = -13,
    UARTX_ERR_STATE = -14
} uartx_err_t;

typedef enum {
    UARTX_PARITY_NONE = 0,
    UARTX_PARITY_ODD  = 1,
    UARTX_PARITY_EVEN = 2
} uartx_parity_t;

typedef enum {
    UARTX_FLOW_NONE     = 0,
    UARTX_FLOW_HARDWARE = 1, /* RTS/CTS */
    UARTX_FLOW_SOFTWARE = 2  /* XON/XOFF */
} uartx_flow_t;

typedef enum {
    UARTX_ENC_UTF8   = 0,
    UARTX_ENC_HEX    = 1,
    UARTX_ENC_BASE64 = 2
} uartx_encoding_t;

typedef enum {
    UARTX_STATE_CLOSED       = 0,
    UARTX_STATE_CONNECTING   = 1,
    UARTX_STATE_CONNECTED    = 2,
    UARTX_STATE_RECONNECTING = 3,
    UARTX_STATE_CLOSING      = 4
} uartx_state_t;

typedef enum {
    UARTX_RESET_NONE       = 0,
    UARTX_RESET_DTR_PULSE  = 1,
    UARTX_RESET_RTS_PULSE  = 2,
    UARTX_RESET_ESP32      = 3,
    UARTX_RESET_ESP32_BOOT = 4,
    UARTX_RESET_ARDUINO    = 5,
    UARTX_RESET_RP2040_BOOT = 6,
    UARTX_RESET_STM32_BOOT = 7,
    UARTX_RESET_BREAK      = 8
} uartx_reset_profile_t;

typedef enum {
    UARTX_MATCH_LITERAL = 0,
    UARTX_MATCH_REGEX   = 1,
    UARTX_MATCH_GLOB    = 2
} uartx_match_mode_t;

/* Modem control/status signal bitmask */
#define UARTX_SIG_DTR (1u << 0)
#define UARTX_SIG_RTS (1u << 1)
#define UARTX_SIG_CTS (1u << 2)
#define UARTX_SIG_DSR (1u << 3)
#define UARTX_SIG_DCD (1u << 4)
#define UARTX_SIG_RI  (1u << 5)

typedef struct {
    uint32_t baud;
    uint8_t  data_bits;    /* 5, 6, 7, 8 */
    uint8_t  stop_bits;    /* 1, 2 */
    uint8_t  parity;       /* uartx_parity_t */
    uint8_t  flow_control; /* uartx_flow_t */
    bool     dtr_on_open;
    bool     rts_on_open;
    bool     exclusive;
} uartx_port_cfg_t;

typedef struct {
    char     path[UARTX_MAX_PATH_LEN];
    char     manufacturer[UARTX_MAX_NAME_LEN];
    char     product[UARTX_MAX_NAME_LEN];
    char     serial[UARTX_MAX_NAME_LEN];
    char     driver[UARTX_MAX_NAME_LEN];
    char     chip_name[UARTX_MAX_NAME_LEN];
    char     usb_interface[UARTX_MAX_NAME_LEN];
    uint16_t vid;
    uint16_t pid;
    uint32_t max_baud;
    uint8_t  reset_profile; /* uartx_reset_profile_t */
    bool     is_usb;
    bool     is_pty;
    bool     supports_custom_baud;
    bool     supports_hw_flow;
    bool     supports_dtr_rts;
} uartx_port_info_t;

static inline void uartx_port_cfg_default(uartx_port_cfg_t *cfg) {
    cfg->baud         = UARTX_DEFAULT_BAUD;
    cfg->data_bits    = 8u;
    cfg->stop_bits    = 1u;
    cfg->parity       = UARTX_PARITY_NONE;
    cfg->flow_control = UARTX_FLOW_NONE;
    cfg->dtr_on_open  = false;
    cfg->rts_on_open  = false;
    cfg->exclusive    = true;
}

const char *uartx_err_str(uartx_err_t err);
const char *uartx_state_str(uartx_state_t state);
const char *uartx_reset_profile_str(uartx_reset_profile_t profile);
uartx_reset_profile_t uartx_reset_profile_parse(const char *s, bool *ok);
uartx_parity_t uartx_parity_parse(const char *s, bool *ok);
uartx_flow_t uartx_flow_parse(const char *s, bool *ok);
uartx_encoding_t uartx_encoding_parse(const char *s, bool *ok);
uartx_match_mode_t uartx_match_mode_parse(const char *s, bool *ok);
bool uartx_eol_resolve(const char *s, const char **out_bytes, size_t *out_len);

#endif /* UARTX_TYPES_H */
