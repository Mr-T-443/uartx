#include "uartx/codec.h"

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static const char k_hex_digits[] = "0123456789abcdef";

/* 256 x 2 hex pair LUT for single-lookup encoding */
static const char k_hex_pairs[] =
    "000102030405060708090a0b0c0d0e0f101112131415161718191a1b1c1d1e1f"
    "202122232425262728292a2b2c2d2e2f303132333435363738393a3b3c3d3e3f"
    "404142434445464748494a4b4c4d4e4f505152535455565758595a5b5c5d5e5f"
    "606162636465666768696a6b6c6d6e6f707172737475767778797a7b7c7d7e7f"
    "808182838485868788898a8b8c8d8e8f909192939495969798999a9b9c9d9e9f"
    "a0a1a2a3a4a5a6a7a8a9aaabacadaeafb0b1b2b3b4b5b6b7b8b9babbbcbdbebf"
    "c0c1c2c3c4c5c6c7c8c9cacbcccdcecfd0d1d2d3d4d5d6d7d8d9dadbdcdddedf"
    "e0e1e2e3e4e5e6e7e8e9eaebecedeeeff0f1f2f3f4f5f6f7f8f9fafbfcfdfeff";

/* 256-entry hex decode LUT: 0..15 nibble, -2 separator, -1 invalid */
static const int8_t k_hex_dec[256] = {
    -1,-1,-1,-1,-1,-1,-1,-1,-1,-2,-2,-2,-2,-2,-1,-1,
    -1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,
    -2,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-2,-1,-1,
     0, 1, 2, 3, 4, 5, 6, 7, 8, 9,-2,-1,-1,-1,-1,-1,
    -1,10,11,12,13,14,15,-1,-1,-1,-1,-1,-1,-1,-1,-1,
    -1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,
    -1,10,11,12,13,14,15,-1,-1,-1,-1,-1,-1,-1,-1,-1,
    -1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,
    -1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,
    -1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,
    -1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,
    -1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,
    -1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,
    -1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,
    -1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,
    -1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1
};

static const char k_b64_enc[] =
    "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";

/* 256-entry Base64 decode LUT: 0..63 value, -2 whitespace/pad, -1 invalid */
static const int8_t k_b64_dec[256] = {
    -1,-1,-1,-1,-1,-1,-1,-1,-1,-2,-2,-2,-2,-2,-1,-1,
    -1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,
    -2,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,62,-1,-1,-1,63,
    52,53,54,55,56,57,58,59,60,61,-1,-1,-1,-2,-1,-1,
    -1, 0, 1, 2, 3, 4, 5, 6, 7, 8, 9,10,11,12,13,14,
    15,16,17,18,19,20,21,22,23,24,25,-1,-1,-1,-1,-1,
    -1,26,27,28,29,30,31,32,33,34,35,36,37,38,39,40,
    41,42,43,44,45,46,47,48,49,50,51,-1,-1,-1,-1,-1,
    -1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,
    -1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,
    -1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,
    -1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,
    -1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,
    -1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,
    -1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,
    -1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1
};

void uartx_sb_init(uartx_strbuf_t *sb) {
    if (sb == NULL) return;
    sb->data = NULL;
    sb->len = 0u;
    sb->cap = 0u;
    sb->oom = false;
}

uartx_err_t uartx_sb_reserve(uartx_strbuf_t *sb, size_t additional) {
    if (sb == NULL || sb->oom) return UARTX_ERR_NOMEM;
    if (additional > SIZE_MAX - sb->len - 1u) {
        sb->oom = true;
        return UARTX_ERR_OVERFLOW;
    }
    size_t need = sb->len + additional + 1u;
    if (need <= sb->cap) return UARTX_OK;
    size_t new_cap = (sb->cap == 0u) ? 256u : sb->cap;
    while (new_cap < need) {
        if (new_cap > SIZE_MAX / 2u) {
            new_cap = need;
            break;
        }
        new_cap *= 2u;
    }
    char *p = (char *)realloc(sb->data, new_cap);
    if (p == NULL) {
        sb->oom = true;
        return UARTX_ERR_NOMEM;
    }
    sb->data = p;
    sb->cap = new_cap;
    return UARTX_OK;
}

void uartx_sb_free(uartx_strbuf_t *sb) {
    if (sb == NULL) return;
    free(sb->data);
    sb->data = NULL;
    sb->len = 0u;
    sb->cap = 0u;
    sb->oom = false;
}

void uartx_sb_clear(uartx_strbuf_t *sb) {
    if (sb == NULL) return;
    sb->len = 0u;
    sb->oom = false;
    if (sb->data != NULL) sb->data[0] = '\0';
}

void uartx_sb_append_mem(uartx_strbuf_t *sb, const char *s, size_t len) {
    if (sb == NULL || sb->oom || s == NULL || len == 0u) return;
    if (uartx_sb_reserve(sb, len) != UARTX_OK) return;
    memcpy(sb->data + sb->len, s, len);
    sb->len += len;
    sb->data[sb->len] = '\0';
}

void uartx_sb_append_str(uartx_strbuf_t *sb, const char *s) {
    if (s == NULL) return;
    uartx_sb_append_mem(sb, s, strlen(s));
}

void uartx_sb_append_char(uartx_strbuf_t *sb, char c) {
    if (sb == NULL || sb->oom) return;
    if (sb->len + 2u > sb->cap && uartx_sb_reserve(sb, 1u) != UARTX_OK) return;
    sb->data[sb->len++] = c;
    sb->data[sb->len] = '\0';
}

void uartx_sb_append_u64(uartx_strbuf_t *sb, uint64_t v) {
    char tmp[32];
    int n = snprintf(tmp, sizeof(tmp), "%llu", (unsigned long long)v);
    if (n > 0) uartx_sb_append_mem(sb, tmp, (size_t)n);
}

void uartx_sb_append_i64(uartx_strbuf_t *sb, int64_t v) {
    char tmp[32];
    int n = snprintf(tmp, sizeof(tmp), "%lld", (long long)v);
    if (n > 0) uartx_sb_append_mem(sb, tmp, (size_t)n);
}

static void append_json_escaped_byte(uartx_strbuf_t *sb, unsigned char c) {
    if (c == '"')       uartx_sb_append_mem(sb, "\\\"", 2u);
    else if (c == '\\') uartx_sb_append_mem(sb, "\\\\", 2u);
    else if (c == '\b') uartx_sb_append_mem(sb, "\\b", 2u);
    else if (c == '\f') uartx_sb_append_mem(sb, "\\f", 2u);
    else if (c == '\n') uartx_sb_append_mem(sb, "\\n", 2u);
    else if (c == '\r') uartx_sb_append_mem(sb, "\\r", 2u);
    else if (c == '\t') uartx_sb_append_mem(sb, "\\t", 2u);
    else {
        char esc[6] = {'\\', 'u', '0', '0', k_hex_digits[c >> 4u], k_hex_digits[c & 0x0Fu]};
        uartx_sb_append_mem(sb, esc, 6u);
    }
}

static bool is_utf8_cont(unsigned char b) {
    return (b & 0xC0u) == 0x80u;
}

static size_t valid_utf8_seq_len(const unsigned char *p, size_t rem) {
    if (rem == 0u || p[0] < 0x80u) return rem > 0u ? 1u : 0u;
    if ((p[0] & 0xE0u) == 0xC0u && rem >= 2u && p[0] >= 0xC2u && is_utf8_cont(p[1])) return 2u;
    if ((p[0] & 0xF0u) == 0xE0u && rem >= 3u && is_utf8_cont(p[1]) && is_utf8_cont(p[2])) return 3u;
    if ((p[0] & 0xF8u) == 0xF0u && rem >= 4u && is_utf8_cont(p[1]) && is_utf8_cont(p[2]) && is_utf8_cont(p[3])) return 4u;
    return 0u;
}

static size_t json_emit_special(uartx_strbuf_t *sb, const char *s, size_t len, size_t i, size_t *chunk_start) {
    unsigned char c = (unsigned char)s[i];
    if (c >= 0x80u) {
        size_t ulen = valid_utf8_seq_len((const unsigned char *)(s + i), len - i);
        if (ulen > 0u) return i + ulen;
    }
    if (i > *chunk_start) uartx_sb_append_mem(sb, s + *chunk_start, i - *chunk_start);
    append_json_escaped_byte(sb, c);
    *chunk_start = i + 1u;
    return i + 1u;
}

void uartx_sb_append_json_str(uartx_strbuf_t *sb, const char *s, size_t len) {
    uartx_sb_append_char(sb, '"');
    if (s != NULL && len > 0u) {
        size_t chunk_start = 0u;
        size_t i = 0u;
        while (i < len) {
            unsigned char c = (unsigned char)s[i];
            if (c < 0x20u || c == '"' || c == '\\' || c >= 0x80u) {
                i = json_emit_special(sb, s, len, i, &chunk_start);
            } else {
                i++;
            }
        }
        if (len > chunk_start) uartx_sb_append_mem(sb, s + chunk_start, len - chunk_start);
    }
    uartx_sb_append_char(sb, '"');
}

void uartx_sb_append_json_cstr(uartx_strbuf_t *sb, const char *s) {
    uartx_sb_append_json_str(sb, s != NULL ? s : "", s != NULL ? strlen(s) : 0u);
}

size_t uartx_hex_encode(const uint8_t *src, size_t len, char *dst, size_t dst_cap) {
    if (src == NULL || dst == NULL || dst_cap < len * 2u) return 0u;
    char *p = dst;
    for (size_t i = 0u; i < len; i++) {
        memcpy(p, &k_hex_pairs[(size_t)src[i] * 2u], 2u);
        p += 2;
    }
    return len * 2u;
}

static uartx_err_t hex_decode_slow(const char *src, size_t len, size_t start,
                                   uint8_t *dst, size_t dst_cap, size_t out, size_t *out_len) {
    int hi = -1;
    for (size_t i = start; i < len; i++) {
        unsigned char c = (unsigned char)src[i];
        if (c == '0' && i + 1u < len && (src[i + 1u] == 'x' || src[i + 1u] == 'X') && hi < 0) {
            i++;
            continue;
        }
        int8_t nib = k_hex_dec[c];
        if (nib == -2) continue;
        if (nib < 0) return UARTX_ERR_PARSE;
        if (hi < 0) {
            hi = nib;
        } else {
            if (out >= dst_cap) return UARTX_ERR_OVERFLOW;
            dst[out++] = (uint8_t)((hi << 4) | nib);
            hi = -1;
        }
    }
    if (hi >= 0) return UARTX_ERR_PARSE;
    *out_len = out;
    return UARTX_OK;
}

uartx_err_t uartx_hex_decode(const char *src, size_t len, uint8_t *dst, size_t dst_cap, size_t *out_len) {
    if (src == NULL || dst == NULL || out_len == NULL) return UARTX_ERR_INVALID_ARG;
    size_t out = 0u;
    size_t i = 0u;
    while (i + 1u < len && out < dst_cap) {
        int8_t h = k_hex_dec[(unsigned char)src[i]];
        int8_t l = k_hex_dec[(unsigned char)src[i + 1u]];
        if ((h | l) < 0) {
            return hex_decode_slow(src, len, i, dst, dst_cap, out, out_len);
        }
        dst[out++] = (uint8_t)((h << 4) | l);
        i += 2u;
    }
    if (i < len) {
        return hex_decode_slow(src, len, i, dst, dst_cap, out, out_len);
    }
    *out_len = out;
    return UARTX_OK;
}

size_t uartx_b64_encode(const uint8_t *src, size_t len, char *dst, size_t dst_cap) {
    size_t req = ((len + 2u) / 3u) * 4u;
    if (dst == NULL || dst_cap < req || (src == NULL && len > 0u)) return 0u;
    size_t i = 0u;
    size_t o = 0u;
    while (i + 3u <= len) {
        uint32_t v = ((uint32_t)src[i] << 16u) | ((uint32_t)src[i + 1u] << 8u) | (uint32_t)src[i + 2u];
        dst[o]     = k_b64_enc[(v >> 18u) & 0x3Fu];
        dst[o + 1] = k_b64_enc[(v >> 12u) & 0x3Fu];
        dst[o + 2] = k_b64_enc[(v >> 6u) & 0x3Fu];
        dst[o + 3] = k_b64_enc[v & 0x3Fu];
        i += 3u;
        o += 4u;
    }
    if (i < len) {
        size_t rem = len - i;
        uint32_t v = ((uint32_t)src[i] << 16u) | (rem > 1u ? ((uint32_t)src[i + 1u] << 8u) : 0u);
        dst[o++] = k_b64_enc[(v >> 18u) & 0x3Fu];
        dst[o++] = k_b64_enc[(v >> 12u) & 0x3Fu];
        dst[o++] = (rem > 1u) ? k_b64_enc[(v >> 6u) & 0x3Fu] : '=';
        dst[o++] = '=';
    }
    return o;
}

static uartx_err_t b64_decode_slow(const char *src, size_t len, size_t start,
                                   uint8_t *dst, size_t dst_cap, size_t out, size_t *out_len) {
    uint32_t acc = 0u;
    int bits = 0;
    for (size_t i = start; i < len; i++) {
        int8_t v = k_b64_dec[(unsigned char)src[i]];
        if (v == -2) continue;
        if (v < 0) return UARTX_ERR_PARSE;
        acc = (acc << 6u) | (uint32_t)v;
        bits += 6;
        if (bits >= 8) {
            bits -= 8;
            if (out >= dst_cap) return UARTX_ERR_OVERFLOW;
            dst[out++] = (uint8_t)((acc >> (unsigned)bits) & 0xFFu);
        }
    }
    *out_len = out;
    return UARTX_OK;
}

uartx_err_t uartx_b64_decode(const char *src, size_t len, uint8_t *dst, size_t dst_cap, size_t *out_len) {
    if (src == NULL || dst == NULL || out_len == NULL) return UARTX_ERR_INVALID_ARG;
    size_t i = 0u;
    size_t out = 0u;
    while (i + 4u <= len && out + 3u <= dst_cap) {
        int8_t a = k_b64_dec[(unsigned char)src[i]];
        int8_t b = k_b64_dec[(unsigned char)src[i + 1u]];
        int8_t c = k_b64_dec[(unsigned char)src[i + 2u]];
        int8_t d = k_b64_dec[(unsigned char)src[i + 3u]];
        if ((a | b | c | d) < 0) {
            return b64_decode_slow(src, len, i, dst, dst_cap, out, out_len);
        }
        uint32_t v = ((uint32_t)a << 18u) | ((uint32_t)b << 12u) | ((uint32_t)c << 6u) | (uint32_t)d;
        dst[out]     = (uint8_t)((v >> 16u) & 0xFFu);
        dst[out + 1] = (uint8_t)((v >> 8u) & 0xFFu);
        dst[out + 2] = (uint8_t)(v & 0xFFu);
        i += 4u;
        out += 3u;
    }
    if (i < len) {
        return b64_decode_slow(src, len, i, dst, dst_cap, out, out_len);
    }
    *out_len = out;
    return UARTX_OK;
}

static bool unescape_seq(const char *src, size_t len, size_t *i, uint8_t *out_byte) {
    if (*i + 1u >= len) return false;
    char c = src[++(*i)];
    if (c == 'r')  { *out_byte = '\r'; return true; }
    if (c == 'n')  { *out_byte = '\n'; return true; }
    if (c == 't')  { *out_byte = '\t'; return true; }
    if (c == '0')  { *out_byte = '\0'; return true; }
    if (c == '\\') { *out_byte = '\\'; return true; }
    if (c == 'x' && *i + 2u < len) {
        int8_t hi = k_hex_dec[(unsigned char)src[*i + 1u]];
        int8_t lo = k_hex_dec[(unsigned char)src[*i + 2u]];
        if (hi >= 0 && lo >= 0) {
            *i += 2u;
            *out_byte = (uint8_t)((hi << 4) | lo);
            return true;
        }
    }
    return false;
}

uartx_err_t uartx_unescape_text(const char *src, size_t len, uint8_t *dst, size_t dst_cap, size_t *out_len) {
    if (src == NULL || dst == NULL || out_len == NULL) return UARTX_ERR_INVALID_ARG;
    size_t out = 0u;
    for (size_t i = 0u; i < len; i++) {
        uint8_t b = (uint8_t)src[i];
        if (b == '\\' && !unescape_seq(src, len, &i, &b)) return UARTX_ERR_PARSE;
        if (out >= dst_cap) return UARTX_ERR_OVERFLOW;
        dst[out++] = b;
    }
    *out_len = out;
    return UARTX_OK;
}

size_t uartx_strip_ansi(const uint8_t *src, size_t len, uint8_t *dst, size_t dst_cap) {
    if (src == NULL || dst == NULL) return 0u;
    size_t out = 0u;
    size_t i = 0u;
    while (i < len && out < dst_cap) {
        const uint8_t *esc = (const uint8_t *)memchr(src + i, 0x1B, len - i);
        size_t span = (esc != NULL) ? (size_t)(esc - (src + i)) : (len - i);
        if (span > dst_cap - out) span = dst_cap - out;
        if (span > 0u) {
            memmove(dst + out, src + i, span);
            out += span;
            i += span;
        }
        if (esc == NULL || i >= len) break;
        if (i + 1u < len && src[i + 1u] == '[') {
            i += 2u;
            while (i < len && !(src[i] >= 0x40u && src[i] <= 0x7Eu)) i++;
            if (i < len) i++;
        } else if (out < dst_cap) {
            dst[out++] = src[i++];
        }
    }
    return out;
}

uartx_err_t uartx_encode_payload(const uint8_t *src, size_t len, uartx_encoding_t enc,
                                 bool strip_ansi, uartx_strbuf_t *out) {
    if (out == NULL || (src == NULL && len > 0u)) return UARTX_ERR_INVALID_ARG;
    const uint8_t *work = src;
    size_t work_len = len;
    uint8_t *tmp = NULL;
    if (strip_ansi && enc == UARTX_ENC_UTF8 && len > 0u) {
        tmp = (uint8_t *)malloc(len);
        if (tmp == NULL) return UARTX_ERR_NOMEM;
        work_len = uartx_strip_ansi(src, len, tmp, len);
        work = tmp;
    }
    uartx_err_t err = UARTX_OK;
    if (enc == UARTX_ENC_UTF8) {
        uartx_sb_append_mem(out, (const char *)work, work_len);
    } else if (enc == UARTX_ENC_HEX) {
        size_t need = work_len * 2u;
        err = uartx_sb_reserve(out, need);
        if (err == UARTX_OK) {
            out->len += uartx_hex_encode(work, work_len, out->data + out->len, need);
            out->data[out->len] = '\0';
        }
    } else {
        size_t need = ((work_len + 2u) / 3u) * 4u;
        err = uartx_sb_reserve(out, need);
        if (err == UARTX_OK) {
            out->len += uartx_b64_encode(work, work_len, out->data + out->len, need);
            out->data[out->len] = '\0';
        }
    }
    free(tmp);
    return out->oom ? UARTX_ERR_NOMEM : err;
}

uartx_err_t uartx_decode_payload(const char *src, size_t len, uartx_encoding_t enc,
                                 uint8_t **out_buf, size_t *out_len) {
    if (out_buf == NULL || out_len == NULL || (src == NULL && len > 0u)) return UARTX_ERR_INVALID_ARG;
    *out_buf = NULL;
    *out_len = 0u;
    size_t cap = len + 1u;
    uint8_t *buf = (uint8_t *)malloc(cap);
    if (buf == NULL) return UARTX_ERR_NOMEM;
    uartx_err_t err = UARTX_OK;
    if (enc == UARTX_ENC_UTF8) {
        if (len > 0u) memcpy(buf, src, len);
        *out_len = len;
    } else if (enc == UARTX_ENC_HEX) {
        err = uartx_hex_decode(src, len, buf, cap, out_len);
    } else {
        err = uartx_b64_decode(src, len, buf, cap, out_len);
    }
    if (err != UARTX_OK) {
        free(buf);
        return err;
    }
    *out_buf = buf;
    return UARTX_OK;
}
