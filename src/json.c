#include "uartx/codec.h"

#include <ctype.h>
#include <errno.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct {
    const char      *src;
    size_t           len;
    size_t           pos;
    uint32_t         depth;
    uartx_json_err_t err;
    bool             has_err;
} json_parser_t;

static uartx_err_t fail_json(json_parser_t *p, uartx_err_t code,
                             const char *reason, const char *expected) {
    if (!p->has_err) {
        p->has_err = true;
        p->err.offset = p->pos;
        p->err.reason = reason;
        p->err.expected = expected;
    }
    return code;
}

static void compute_line_col(const char *src, size_t offset, size_t *line_out, size_t *col_out) {
    size_t line = 1u;
    size_t col = 1u;
    for (size_t i = 0u; i < offset; i++) {
        if (src[i] == '\n') {
            line++;
            col = 1u;
        } else {
            col++;
        }
    }
    *line_out = line;
    *col_out = col;
}

static void skip_ws(json_parser_t *p) {
    while (p->pos < p->len) {
        unsigned char c = (unsigned char)p->src[p->pos];
        if (c == ' ' || c == '\t' || c == '\n' || c == '\r') p->pos++;
        else break;
    }
}

static uartx_json_val_t *alloc_val(uartx_json_type_t type) {
    uartx_json_val_t *v = (uartx_json_val_t *)calloc(1u, sizeof(*v));
    if (v != NULL) v->type = type;
    return v;
}

static int parse_hex4(const char *s) {
    int v = 0;
    for (int i = 0; i < 4; i++) {
        char c = s[i];
        int d = (c >= '0' && c <= '9') ? (c - '0') :
                (c >= 'a' && c <= 'f') ? (10 + c - 'a') :
                (c >= 'A' && c <= 'F') ? (10 + c - 'A') : -1;
        if (d < 0) return -1;
        v = (v << 4) | d;
    }
    return v;
}

static void append_utf8_cp(uartx_strbuf_t *sb, uint32_t cp) {
    if (cp <= 0x7Fu) {
        uartx_sb_append_char(sb, (char)cp);
    } else if (cp <= 0x7FFu) {
        char b[2] = {(char)(0xC0u | (cp >> 6u)), (char)(0x80u | (cp & 0x3Fu))};
        uartx_sb_append_mem(sb, b, 2u);
    } else {
        char b[3] = {
            (char)(0xE0u | (cp >> 12u)),
            (char)(0x80u | ((cp >> 6u) & 0x3Fu)),
            (char)(0x80u | (cp & 0x3Fu))
        };
        uartx_sb_append_mem(sb, b, 3u);
    }
}

static uartx_err_t parse_escape_char(json_parser_t *p, uartx_strbuf_t *sb) {
    if (p->pos >= p->len) return fail_json(p, UARTX_ERR_PARSE, "unterminated_escape", "escape character");
    char e = p->src[p->pos++];
    if (e == '"' || e == '\\' || e == '/') { uartx_sb_append_char(sb, e); return UARTX_OK; }
    if (e == 'b') { uartx_sb_append_char(sb, '\b'); return UARTX_OK; }
    if (e == 'f') { uartx_sb_append_char(sb, '\f'); return UARTX_OK; }
    if (e == 'n') { uartx_sb_append_char(sb, '\n'); return UARTX_OK; }
    if (e == 'r') { uartx_sb_append_char(sb, '\r'); return UARTX_OK; }
    if (e == 't') { uartx_sb_append_char(sb, '\t'); return UARTX_OK; }
    if (e == 'u' && p->pos + 4u <= p->len) {
        int cp = parse_hex4(p->src + p->pos);
        if (cp < 0) return fail_json(p, UARTX_ERR_PARSE, "invalid_unicode_escape", "4 hex digits after \\u");
        p->pos += 4u;
        append_utf8_cp(sb, (uint32_t)cp);
        return UARTX_OK;
    }
    return fail_json(p, UARTX_ERR_PARSE, "invalid_escape_sequence", "valid JSON escape");
}

static uartx_err_t parse_string_escaped(json_parser_t *p, size_t start, char **out_s, size_t *out_len) {
    uartx_strbuf_t sb;
    uartx_sb_init(&sb);
    if (p->pos > start) uartx_sb_append_mem(&sb, p->src + start, p->pos - start);
    while (p->pos < p->len) {
        char c = p->src[p->pos++];
        if (c == '"') {
            if (sb.oom) { uartx_sb_free(&sb); return UARTX_ERR_NOMEM; }
            *out_s = sb.data;
            *out_len = sb.len;
            return UARTX_OK;
        }
        if ((unsigned char)c < 0x20u) {
            uartx_sb_free(&sb);
            return fail_json(p, UARTX_ERR_PARSE, "unescaped_control_char", "escaped character in string");
        }
        if (c == '\\') {
            uartx_err_t err = parse_escape_char(p, &sb);
            if (err != UARTX_OK) { uartx_sb_free(&sb); return err; }
        } else {
            uartx_sb_append_char(&sb, c);
        }
    }
    uartx_sb_free(&sb);
    return fail_json(p, UARTX_ERR_PARSE, "unterminated_string", "closing '\"'");
}

static uartx_err_t parse_string_raw(json_parser_t *p, char **out_s, size_t *out_len) {
    if (p->pos >= p->len || p->src[p->pos] != '"') {
        return fail_json(p, UARTX_ERR_PARSE, "expected_string", "'\"'");
    }
    p->pos++;
    size_t start = p->pos;
    while (p->pos < p->len) {
        unsigned char c = (unsigned char)p->src[p->pos];
        if (c == '"') {
            size_t slen = p->pos - start;
            char *buf = (char *)malloc(slen + 1u);
            if (buf == NULL) return UARTX_ERR_NOMEM;
            if (slen > 0u) memcpy(buf, p->src + start, slen);
            buf[slen] = '\0';
            p->pos++;
            *out_s = buf;
            *out_len = slen;
            return UARTX_OK;
        }
        if (c == '\\') return parse_string_escaped(p, start, out_s, out_len);
        if (c < 0x20u) return fail_json(p, UARTX_ERR_PARSE, "unescaped_control_char", "escaped character in string");
        p->pos++;
    }
    return fail_json(p, UARTX_ERR_PARSE, "unterminated_string", "closing '\"'");
}

static uartx_err_t parse_value(json_parser_t *p, uartx_json_val_t **out);

static uartx_err_t arr_push(uartx_json_val_t *arr, uartx_json_val_t *item) {
    if (arr->as.arr.len == arr->as.arr.cap) {
        size_t nc = (arr->as.arr.cap == 0u) ? 8u : arr->as.arr.cap * 2u;
        uartx_json_val_t **ni = (uartx_json_val_t **)realloc(arr->as.arr.items, nc * sizeof(*ni));
        if (ni == NULL) return UARTX_ERR_NOMEM;
        arr->as.arr.items = ni;
        arr->as.arr.cap = nc;
    }
    arr->as.arr.items[arr->as.arr.len++] = item;
    return UARTX_OK;
}

static uartx_err_t parse_array(json_parser_t *p, uartx_json_val_t **out) {
    uartx_json_val_t *arr = alloc_val(UARTX_JSON_ARRAY);
    if (arr == NULL) return UARTX_ERR_NOMEM;
    p->pos++;
    skip_ws(p);
    if (p->pos < p->len && p->src[p->pos] == ']') {
        p->pos++;
        *out = arr;
        return UARTX_OK;
    }
    for (;;) {
        uartx_json_val_t *item = NULL;
        uartx_err_t err = parse_value(p, &item);
        if (err != UARTX_OK || arr_push(arr, item) != UARTX_OK) {
            uartx_json_free(item);
            uartx_json_free(arr);
            return err != UARTX_OK ? err : UARTX_ERR_NOMEM;
        }
        skip_ws(p);
        if (p->pos < p->len && p->src[p->pos] == ',') { p->pos++; continue; }
        if (p->pos < p->len && p->src[p->pos] == ']') { p->pos++; *out = arr; return UARTX_OK; }
        uartx_json_free(arr);
        return fail_json(p, UARTX_ERR_PARSE, "expected_array_delimiter", "',' or ']'");
    }
}

static uartx_err_t obj_push(uartx_json_val_t *obj, char *key, uartx_json_val_t *val) {
    if (obj->as.obj.len == obj->as.obj.cap) {
        size_t nc = (obj->as.obj.cap == 0u) ? 8u : obj->as.obj.cap * 2u;
        uartx_json_kv_t *ne = (uartx_json_kv_t *)realloc(obj->as.obj.entries, nc * sizeof(*ne));
        if (ne == NULL) return UARTX_ERR_NOMEM;
        obj->as.obj.entries = ne;
        obj->as.obj.cap = nc;
    }
    obj->as.obj.entries[obj->as.obj.len].key = key;
    obj->as.obj.entries[obj->as.obj.len].val = val;
    obj->as.obj.len++;
    return UARTX_OK;
}

static uartx_err_t parse_object_pair(json_parser_t *p, uartx_json_val_t *obj) {
    skip_ws(p);
    char *key = NULL;
    size_t klen = 0u;
    uartx_err_t err = parse_string_raw(p, &key, &klen);
    if (err != UARTX_OK) return err;
    skip_ws(p);
    if (p->pos >= p->len || p->src[p->pos] != ':') {
        free(key);
        return fail_json(p, UARTX_ERR_PARSE, "expected_colon", "':' after object key");
    }
    p->pos++;
    uartx_json_val_t *val = NULL;
    err = parse_value(p, &val);
    if (err != UARTX_OK) { free(key); return err; }
    if (obj_push(obj, key, val) != UARTX_OK) {
        free(key);
        uartx_json_free(val);
        return UARTX_ERR_NOMEM;
    }
    return UARTX_OK;
}

static uartx_err_t parse_object(json_parser_t *p, uartx_json_val_t **out) {
    uartx_json_val_t *obj = alloc_val(UARTX_JSON_OBJECT);
    if (obj == NULL) return UARTX_ERR_NOMEM;
    p->pos++;
    skip_ws(p);
    if (p->pos < p->len && p->src[p->pos] == '}') {
        p->pos++;
        *out = obj;
        return UARTX_OK;
    }
    for (;;) {
        uartx_err_t err = parse_object_pair(p, obj);
        if (err != UARTX_OK) { uartx_json_free(obj); return err; }
        skip_ws(p);
        if (p->pos < p->len && p->src[p->pos] == ',') { p->pos++; continue; }
        if (p->pos < p->len && p->src[p->pos] == '}') { p->pos++; *out = obj; return UARTX_OK; }
        uartx_json_free(obj);
        return fail_json(p, UARTX_ERR_PARSE, "expected_object_delimiter", "',' or '}'");
    }
}

static bool scan_digits(json_parser_t *p) {
    size_t s = p->pos;
    while (p->pos < p->len && isdigit((unsigned char)p->src[p->pos])) p->pos++;
    return p->pos > s;
}

static bool scan_number_syntax(json_parser_t *p) {
    if (p->pos < p->len && p->src[p->pos] == '-') p->pos++;
    if (!scan_digits(p)) return false;
    if (p->pos < p->len && p->src[p->pos] == '.') {
        p->pos++;
        if (!scan_digits(p)) return false;
    }
    if (p->pos < p->len && (p->src[p->pos] == 'e' || p->src[p->pos] == 'E')) {
        p->pos++;
        if (p->pos < p->len && (p->src[p->pos] == '+' || p->src[p->pos] == '-')) p->pos++;
        if (!scan_digits(p)) return false;
    }
    return true;
}

static uartx_err_t parse_number(json_parser_t *p, uartx_json_val_t **out) {
    size_t start = p->pos;
    if (!scan_number_syntax(p)) return fail_json(p, UARTX_ERR_PARSE, "invalid_number", "JSON number");
    size_t nlen = p->pos - start;
    if (nlen >= 64u) return fail_json(p, UARTX_ERR_PARSE, "number_too_long", "number < 64 chars");
    char tmp[64];
    memcpy(tmp, p->src + start, nlen);
    tmp[nlen] = '\0';
    errno = 0;
    char *endp = NULL;
    double d = strtod(tmp, &endp);
    if (errno == ERANGE || endp != tmp + nlen || isnan(d) || isinf(d)) {
        return fail_json(p, UARTX_ERR_PARSE, "number_out_of_range", "finite IEEE-754 number");
    }
    uartx_json_val_t *v = alloc_val(UARTX_JSON_NUMBER);
    if (v == NULL) return UARTX_ERR_NOMEM;
    v->as.num = d;
    *out = v;
    return UARTX_OK;
}

static uartx_err_t parse_literal(json_parser_t *p, const char *lit, size_t n,
                                 uartx_json_type_t type, bool bval, uartx_json_val_t **out) {
    if (p->pos + n > p->len || memcmp(p->src + p->pos, lit, n) != 0) {
        return fail_json(p, UARTX_ERR_PARSE, "invalid_literal", lit);
    }
    p->pos += n;
    uartx_json_val_t *v = alloc_val(type);
    if (v == NULL) return UARTX_ERR_NOMEM;
    v->as.b = bval;
    *out = v;
    return UARTX_OK;
}

static uartx_err_t parse_string_val(json_parser_t *p, uartx_json_val_t **out) {
    uartx_json_val_t *v = alloc_val(UARTX_JSON_STRING);
    if (v == NULL) return UARTX_ERR_NOMEM;
    uartx_err_t err = parse_string_raw(p, &v->as.str.s, &v->as.str.len);
    if (err != UARTX_OK) { free(v); return err; }
    *out = v;
    return UARTX_OK;
}

static uartx_err_t parse_value(json_parser_t *p, uartx_json_val_t **out) {
    skip_ws(p);
    if (p->pos >= p->len) return fail_json(p, UARTX_ERR_PARSE, "unexpected_eof", "JSON value");
    if (p->depth >= UARTX_MAX_JSON_DEPTH) return fail_json(p, UARTX_ERR_LIMIT, "max_depth_exceeded", "nesting <= 32");
    char c = p->src[p->pos];
    if (c == '"') return parse_string_val(p, out);
    if (c == 'n') return parse_literal(p, "null", 4u, UARTX_JSON_NULL, false, out);
    if (c == 't') return parse_literal(p, "true", 4u, UARTX_JSON_BOOL, true, out);
    if (c == 'f') return parse_literal(p, "false", 5u, UARTX_JSON_BOOL, false, out);
    if (c == '[' || c == '{') {
        p->depth++;
        uartx_err_t err = (c == '[') ? parse_array(p, out) : parse_object(p, out);
        p->depth--;
        return err;
    }
    return parse_number(p, out);
}

uartx_err_t uartx_json_parse_ex(const char *src, size_t len,
                                uartx_json_val_t **out, uartx_json_err_t *err_out) {
    if (err_out != NULL) memset(err_out, 0, sizeof(*err_out));
    if (src == NULL || out == NULL) return UARTX_ERR_INVALID_ARG;
    *out = NULL;
    json_parser_t p;
    memset(&p, 0, sizeof(p));
    p.src = src;
    p.len = len;
    uartx_err_t err = parse_value(&p, out);
    if (err == UARTX_OK) {
        skip_ws(&p);
        if (p.pos != p.len) {
            uartx_json_free(*out);
            *out = NULL;
            err = fail_json(&p, UARTX_ERR_PARSE, "trailing_characters", "end of JSON document");
        }
    }
    if (err != UARTX_OK && err_out != NULL) {
        *err_out = p.err;
        compute_line_col(src, p.err.offset <= len ? p.err.offset : len,
                         &err_out->line, &err_out->col);
    }
    return err;
}

uartx_err_t uartx_json_parse(const char *src, size_t len, uartx_json_val_t **out) {
    return uartx_json_parse_ex(src, len, out, NULL);
}

void uartx_json_free(uartx_json_val_t *val) {
    if (val == NULL) return;
    if (val->type == UARTX_JSON_STRING) {
        free(val->as.str.s);
    } else if (val->type == UARTX_JSON_ARRAY) {
        for (size_t i = 0u; i < val->as.arr.len; i++) uartx_json_free(val->as.arr.items[i]);
        free(val->as.arr.items);
    } else if (val->type == UARTX_JSON_OBJECT) {
        for (size_t i = 0u; i < val->as.obj.len; i++) {
            free(val->as.obj.entries[i].key);
            uartx_json_free(val->as.obj.entries[i].val);
        }
        free(val->as.obj.entries);
    }
    free(val);
}

const uartx_json_val_t *uartx_json_obj_get(const uartx_json_val_t *obj, const char *key) {
    if (obj == NULL || obj->type != UARTX_JSON_OBJECT || key == NULL) return NULL;
    for (size_t i = 0u; i < obj->as.obj.len; i++) {
        if (strcmp(obj->as.obj.entries[i].key, key) == 0) return obj->as.obj.entries[i].val;
    }
    return NULL;
}

const char *uartx_json_get_str(const uartx_json_val_t *obj, const char *key, const char *def) {
    const uartx_json_val_t *v = uartx_json_obj_get(obj, key);
    return (v != NULL && v->type == UARTX_JSON_STRING && v->as.str.s != NULL) ? v->as.str.s : def;
}

int64_t uartx_json_get_i64(const uartx_json_val_t *obj, const char *key, int64_t def) {
    const uartx_json_val_t *v = uartx_json_obj_get(obj, key);
    return (v != NULL && v->type == UARTX_JSON_NUMBER) ? (int64_t)v->as.num : def;
}

uint64_t uartx_json_get_u64(const uartx_json_val_t *obj, const char *key, uint64_t def) {
    const uartx_json_val_t *v = uartx_json_obj_get(obj, key);
    return (v != NULL && v->type == UARTX_JSON_NUMBER && v->as.num >= 0.0) ? (uint64_t)v->as.num : def;
}

bool uartx_json_get_bool(const uartx_json_val_t *obj, const char *key, bool def) {
    const uartx_json_val_t *v = uartx_json_obj_get(obj, key);
    return (v != NULL && v->type == UARTX_JSON_BOOL) ? v->as.b : def;
}

static void serialize_number(double num, uartx_strbuf_t *out) {
    char buf[64];
    if (num == (double)(int64_t)num && fabs(num) < 1e15) {
        snprintf(buf, sizeof(buf), "%lld", (long long)(int64_t)num);
    } else {
        snprintf(buf, sizeof(buf), "%.17g", num);
    }
    uartx_sb_append_str(out, buf);
}

static void serialize_container(const uartx_json_val_t *val, uartx_strbuf_t *out) {
    if (val->type == UARTX_JSON_ARRAY) {
        uartx_sb_append_char(out, '[');
        for (size_t i = 0u; i < val->as.arr.len; i++) {
            if (i > 0u) uartx_sb_append_char(out, ',');
            uartx_json_serialize(val->as.arr.items[i], out);
        }
        uartx_sb_append_char(out, ']');
        return;
    }
    uartx_sb_append_char(out, '{');
    for (size_t i = 0u; i < val->as.obj.len; i++) {
        if (i > 0u) uartx_sb_append_char(out, ',');
        uartx_sb_append_json_cstr(out, val->as.obj.entries[i].key);
        uartx_sb_append_char(out, ':');
        uartx_json_serialize(val->as.obj.entries[i].val, out);
    }
    uartx_sb_append_char(out, '}');
}

void uartx_json_serialize(const uartx_json_val_t *val, uartx_strbuf_t *out) {
    if (val == NULL || out == NULL) return;
    if (val->type == UARTX_JSON_NULL)        uartx_sb_append_str(out, "null");
    else if (val->type == UARTX_JSON_BOOL)   uartx_sb_append_str(out, val->as.b ? "true" : "false");
    else if (val->type == UARTX_JSON_NUMBER) serialize_number(val->as.num, out);
    else if (val->type == UARTX_JSON_STRING) uartx_sb_append_json_str(out, val->as.str.s, val->as.str.len);
    else                                     serialize_container(val, out);
}
