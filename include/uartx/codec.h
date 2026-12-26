#ifndef UARTX_CODEC_H
#define UARTX_CODEC_H

#include "uartx/types.h"

/* Growable byte/string buffer for zero-overhead JSON/text building */
typedef struct {
    char  *data;
    size_t len;
    size_t cap;
    bool   oom;
} uartx_strbuf_t;

void        uartx_sb_init(uartx_strbuf_t *sb);
uartx_err_t uartx_sb_reserve(uartx_strbuf_t *sb, size_t additional);
void        uartx_sb_free(uartx_strbuf_t *sb);
void        uartx_sb_clear(uartx_strbuf_t *sb);
void        uartx_sb_append_mem(uartx_strbuf_t *sb, const char *s, size_t len);
void        uartx_sb_append_str(uartx_strbuf_t *sb, const char *s);
void        uartx_sb_append_char(uartx_strbuf_t *sb, char c);
void        uartx_sb_append_u64(uartx_strbuf_t *sb, uint64_t v);
void        uartx_sb_append_i64(uartx_strbuf_t *sb, int64_t v);
void        uartx_sb_append_json_str(uartx_strbuf_t *sb, const char *s, size_t len);
void        uartx_sb_append_json_cstr(uartx_strbuf_t *sb, const char *s);

/* Hex encoding/decoding (fast lookup-table / SWAR) */
size_t      uartx_hex_encode(const uint8_t *src, size_t len, char *dst, size_t dst_cap);
uartx_err_t uartx_hex_decode(const char *src, size_t len, uint8_t *dst, size_t dst_cap, size_t *out_len);

/* Base64 encoding/decoding (RFC 4648) */
size_t      uartx_b64_encode(const uint8_t *src, size_t len, char *dst, size_t dst_cap);
uartx_err_t uartx_b64_decode(const char *src, size_t len, uint8_t *dst, size_t dst_cap, size_t *out_len);

/* C-style escape decoding (\r, \n, \t, \xHH, \\) for CLI text payloads */
uartx_err_t uartx_unescape_text(const char *src, size_t len, uint8_t *dst, size_t dst_cap, size_t *out_len);

/* Strip ANSI CSI/OSC escape sequences in-place or into dst; returns output length */
size_t uartx_strip_ansi(const uint8_t *src, size_t len, uint8_t *dst, size_t dst_cap);

/* Encode binary payload into strbuf according to encoding (utf8/hex/base64) */
uartx_err_t uartx_encode_payload(const uint8_t *src, size_t len, uartx_encoding_t enc,
                                 bool strip_ansi, uartx_strbuf_t *out);

/* Decode text payload from encoding into newly allocated buffer */
uartx_err_t uartx_decode_payload(const char *src, size_t len, uartx_encoding_t enc,
                                 uint8_t **out_buf, size_t *out_len);

/* Minimal, strict, zero-dependency JSON DOM for IPC & MCP */
typedef enum {
    UARTX_JSON_NULL = 0,
    UARTX_JSON_BOOL,
    UARTX_JSON_NUMBER,
    UARTX_JSON_STRING,
    UARTX_JSON_ARRAY,
    UARTX_JSON_OBJECT
} uartx_json_type_t;

typedef struct {
    size_t      offset;
    size_t      line;
    size_t      col;
    const char *reason;
    const char *expected;
} uartx_json_err_t;

typedef struct uartx_json_val uartx_json_val_t;

typedef struct {
    char             *key;
    uartx_json_val_t *val;
} uartx_json_kv_t;

struct uartx_json_val {
    uartx_json_type_t type;
    union {
        bool     b;
        double   num;
        struct {
            char  *s;
            size_t len;
        } str;
        struct {
            uartx_json_val_t **items;
            size_t             len;
            size_t             cap;
        } arr;
        struct {
            uartx_json_kv_t *entries;
            size_t           len;
            size_t           cap;
        } obj;
    } as;
};

uartx_err_t       uartx_json_parse_ex(const char *src, size_t len,
                                      uartx_json_val_t **out, uartx_json_err_t *err_out);
uartx_err_t       uartx_json_parse(const char *src, size_t len, uartx_json_val_t **out);
void              uartx_json_free(uartx_json_val_t *val);
const uartx_json_val_t *uartx_json_obj_get(const uartx_json_val_t *obj, const char *key);
const char       *uartx_json_get_str(const uartx_json_val_t *obj, const char *key, const char *def);
int64_t           uartx_json_get_i64(const uartx_json_val_t *obj, const char *key, int64_t def);
uint64_t          uartx_json_get_u64(const uartx_json_val_t *obj, const char *key, uint64_t def);
bool              uartx_json_get_bool(const uartx_json_val_t *obj, const char *key, bool def);
void              uartx_json_serialize(const uartx_json_val_t *val, uartx_strbuf_t *out);

#endif /* UARTX_CODEC_H */
