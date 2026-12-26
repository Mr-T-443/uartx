#include "uartx/types.h"

#include <ctype.h>
#include <string.h>

static bool eq_nocase(const char *a, const char *b) {
    if (a == NULL || b == NULL) {
        return false;
    }
    while (*a != '\0' && *b != '\0') {
        if (tolower((unsigned char)*a) != tolower((unsigned char)*b)) {
            return false;
        }
        a++;
        b++;
    }
    return *a == '\0' && *b == '\0';
}

const char *uartx_err_str(uartx_err_t err) {
    static const struct {
        uartx_err_t code;
        const char *msg;
    } k_errs[] = {
        {UARTX_OK,                 "ok"},
        {UARTX_ERR_INVALID_ARG,    "invalid_argument"},
        {UARTX_ERR_NOMEM,          "out_of_memory"},
        {UARTX_ERR_IO,             "io_error"},
        {UARTX_ERR_NOT_FOUND,      "not_found"},
        {UARTX_ERR_BUSY,           "busy"},
        {UARTX_ERR_TIMEOUT,        "timeout"},
        {UARTX_ERR_OVERFLOW,       "overflow"},
        {UARTX_ERR_DISCONNECTED,   "disconnected"},
        {UARTX_ERR_UNSUPPORTED,    "unsupported"},
        {UARTX_ERR_PARSE,          "parse_error"},
        {UARTX_ERR_LIMIT,          "limit_reached"},
        {UARTX_ERR_PERMISSION,     "permission_denied"},
        {UARTX_ERR_ALREADY_EXISTS, "already_exists"},
        {UARTX_ERR_STATE,          "invalid_state"}
    };
    for (size_t i = 0; i < sizeof(k_errs) / sizeof(k_errs[0]); i++) {
        if (k_errs[i].code == err) {
            return k_errs[i].msg;
        }
    }
    return "unknown_error";
}

const char *uartx_state_str(uartx_state_t state) {
    static const char *const k_names[] = {
        "closed", "connecting", "connected", "reconnecting", "closing"
    };
    size_t idx = (size_t)state;
    if (idx >= sizeof(k_names) / sizeof(k_names[0])) {
        return "unknown";
    }
    return k_names[idx];
}

const char *uartx_reset_profile_str(uartx_reset_profile_t profile) {
    static const char *const k_names[] = {
        "none", "dtr_pulse", "rts_pulse", "esp32", "esp32_boot",
        "arduino", "rp2040_boot", "stm32_boot", "break"
    };
    size_t idx = (size_t)profile;
    if (idx >= sizeof(k_names) / sizeof(k_names[0])) {
        return "none";
    }
    return k_names[idx];
}

uartx_reset_profile_t uartx_reset_profile_parse(const char *s, bool *ok) {
    static const struct {
        const char           *name;
        uartx_reset_profile_t val;
    } k_map[] = {
        {"none",        UARTX_RESET_NONE},
        {"dtr_pulse",   UARTX_RESET_DTR_PULSE},
        {"dtr",         UARTX_RESET_DTR_PULSE},
        {"rts_pulse",   UARTX_RESET_RTS_PULSE},
        {"rts",         UARTX_RESET_RTS_PULSE},
        {"esp32",       UARTX_RESET_ESP32},
        {"esp32_boot",  UARTX_RESET_ESP32_BOOT},
        {"arduino",     UARTX_RESET_ARDUINO},
        {"rp2040_boot", UARTX_RESET_RP2040_BOOT},
        {"rp2040",      UARTX_RESET_RP2040_BOOT},
        {"stm32_boot",  UARTX_RESET_STM32_BOOT},
        {"stm32",       UARTX_RESET_STM32_BOOT},
        {"break",       UARTX_RESET_BREAK}
    };
    if (ok != NULL) *ok = false;
    if (s == NULL) return UARTX_RESET_NONE;
    for (size_t i = 0; i < sizeof(k_map) / sizeof(k_map[0]); i++) {
        if (eq_nocase(s, k_map[i].name)) {
            if (ok != NULL) *ok = true;
            return k_map[i].val;
        }
    }
    return UARTX_RESET_NONE;
}

uartx_parity_t uartx_parity_parse(const char *s, bool *ok) {
    if (ok != NULL) {
        *ok = true;
    }
    if (eq_nocase(s, "none") || eq_nocase(s, "n")) {
        return UARTX_PARITY_NONE;
    }
    if (eq_nocase(s, "odd") || eq_nocase(s, "o")) {
        return UARTX_PARITY_ODD;
    }
    if (eq_nocase(s, "even") || eq_nocase(s, "e")) {
        return UARTX_PARITY_EVEN;
    }
    if (ok != NULL) {
        *ok = false;
    }
    return UARTX_PARITY_NONE;
}

uartx_flow_t uartx_flow_parse(const char *s, bool *ok) {
    if (ok != NULL) {
        *ok = true;
    }
    if (eq_nocase(s, "none")) {
        return UARTX_FLOW_NONE;
    }
    if (eq_nocase(s, "hw") || eq_nocase(s, "hardware") || eq_nocase(s, "rtscts")) {
        return UARTX_FLOW_HARDWARE;
    }
    if (eq_nocase(s, "sw") || eq_nocase(s, "software") || eq_nocase(s, "xonxoff")) {
        return UARTX_FLOW_SOFTWARE;
    }
    if (ok != NULL) {
        *ok = false;
    }
    return UARTX_FLOW_NONE;
}

uartx_encoding_t uartx_encoding_parse(const char *s, bool *ok) {
    if (ok != NULL) {
        *ok = true;
    }
    if (eq_nocase(s, "utf8") || eq_nocase(s, "text") || eq_nocase(s, "ascii")) {
        return UARTX_ENC_UTF8;
    }
    if (eq_nocase(s, "hex")) {
        return UARTX_ENC_HEX;
    }
    if (eq_nocase(s, "base64") || eq_nocase(s, "b64")) {
        return UARTX_ENC_BASE64;
    }
    if (ok != NULL) {
        *ok = false;
    }
    return UARTX_ENC_UTF8;
}

uartx_match_mode_t uartx_match_mode_parse(const char *s, bool *ok) {
    if (ok != NULL) *ok = true;
    if (eq_nocase(s, "literal")) return UARTX_MATCH_LITERAL;
    if (eq_nocase(s, "regex"))   return UARTX_MATCH_REGEX;
    if (eq_nocase(s, "glob"))    return UARTX_MATCH_GLOB;
    if (ok != NULL) *ok = false;
    return UARTX_MATCH_LITERAL;
}

bool uartx_eol_resolve(const char *s, const char **out_bytes, size_t *out_len) {
    if (s == NULL || s[0] == '\0' || eq_nocase(s, "none")) {
        if (out_bytes != NULL) *out_bytes = "";
        if (out_len != NULL) *out_len = 0u;
        return true;
    }
    if (eq_nocase(s, "lf") || strcmp(s, "\n") == 0) {
        if (out_bytes != NULL) *out_bytes = "\n";
        if (out_len != NULL) *out_len = 1u;
        return true;
    }
    if (eq_nocase(s, "cr") || strcmp(s, "\r") == 0) {
        if (out_bytes != NULL) *out_bytes = "\r";
        if (out_len != NULL) *out_len = 1u;
        return true;
    }
    if (eq_nocase(s, "crlf") || strcmp(s, "\r\n") == 0) {
        if (out_bytes != NULL) *out_bytes = "\r\n";
        if (out_len != NULL) *out_len = 2u;
        return true;
    }
    return false;
}
