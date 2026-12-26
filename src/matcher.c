#include <stdio.h>
#if !defined(_WIN32)
#define _POSIX_C_SOURCE 200809L
#endif

#include "uartx/matcher.h"

#include <ctype.h>
#include <stdlib.h>
#include <string.h>

#if !defined(_WIN32)
#include <regex.h>
#endif

/* SIMD/AVX2-accelerated literal search via glibc memchr + memcmp */
static bool fast_find_exact(const uint8_t *hay, size_t hay_len,
                            const uint8_t *ndl, size_t ndl_len,
                            size_t *out_pos) {
    if (ndl_len == 0u) {
        *out_pos = 0u;
        return true;
    }
    if (ndl_len > hay_len) return false;
    uint8_t first = ndl[0];
    uint8_t last = ndl[ndl_len - 1u];
    size_t limit = hay_len - ndl_len + 1u;
    size_t pos = 0u;
    while (pos < limit) {
        const uint8_t *hit = (const uint8_t *)memchr(hay + pos, first, limit - pos);
        if (hit == NULL) return false;
        size_t off = (size_t)(hit - hay);
        if (hay[off + ndl_len - 1u] == last &&
            (ndl_len <= 2u || memcmp(hit + 1u, ndl + 1u, ndl_len - 2u) == 0)) {
            *out_pos = off;
            return true;
        }
        pos = off + 1u;
    }
    return false;
}

/* Boyer-Moore-Horspool for case-insensitive literal search */
static bool bmh_find_nocase(const uint8_t *hay, size_t hay_len,
                            const uint8_t *ndl, size_t ndl_len,
                            size_t *out_pos) {
    if (ndl_len == 0u) {
        *out_pos = 0u;
        return true;
    }
    if (ndl_len > hay_len) return false;
    size_t skip[256];
    for (size_t i = 0u; i < 256u; i++) skip[i] = ndl_len;
    for (size_t i = 0u; i + 1u < ndl_len; i++) {
        skip[(uint8_t)tolower(ndl[i])] = ndl_len - 1u - i;
    }
    size_t idx = 0u;
    size_t last = ndl_len - 1u;
    while (idx + ndl_len <= hay_len) {
        size_t j = last;
        for (;;) {
            if (tolower(hay[idx + j]) != tolower(ndl[j])) break;
            if (j == 0u) {
                *out_pos = idx;
                return true;
            }
            j--;
        }
        idx += skip[(uint8_t)tolower(hay[idx + last])];
    }
    return false;
}

static bool char_eq(uint8_t a, uint8_t b, bool nocase) {
    return nocase ? (tolower(a) == tolower(b)) : (a == b);
}

static bool glob_match_here(const uint8_t *s, size_t slen,
                            const uint8_t *p, size_t plen,
                            bool nocase) {
    size_t si = 0u;
    size_t pi = 0u;
    size_t star_p = (size_t)-1;
    size_t star_s = 0u;
    while (si < slen) {
        if (pi < plen && p[pi] == '*') {
            star_p = pi++;
            star_s = si;
        } else if (pi < plen && (p[pi] == '?' || char_eq(p[pi], s[si], nocase))) {
            pi++;
            si++;
        } else if (star_p != (size_t)-1) {
            pi = star_p + 1u;
            si = ++star_s;
        } else {
            return false;
        }
    }
    while (pi < plen && p[pi] == '*') pi++;
    return pi == plen;
}

static uartx_err_t match_regex(const uint8_t *data, size_t data_len,
                               const uartx_pattern_t *pat,
                               uartx_match_result_t *res) {
#if !defined(_WIN32)
    char *zdata = (char *)malloc(data_len + 1u);
    char *zpat = (char *)malloc(pat->pattern_len + 1u);
    if (zdata == NULL || zpat == NULL) {
        free(zdata);
        free(zpat);
        return UARTX_ERR_NOMEM;
    }
    for (size_t i = 0u; i < data_len; i++) {
        zdata[i] = (data[i] == 0u) ? ' ' : (char)data[i];
    }
    zdata[data_len] = '\0';
    memcpy(zpat, pat->pattern, pat->pattern_len);
    zpat[pat->pattern_len] = '\0';

    regex_t re;
    int flags = REG_EXTENDED | REG_NEWLINE | (pat->case_insensitive ? REG_ICASE : 0);
    if (regcomp(&re, zpat, flags) != 0) {
        free(zdata);
        free(zpat);
        return UARTX_ERR_PARSE;
    }
    regmatch_t m;
    if (regexec(&re, zdata, 1u, &m, 0) == 0 && m.rm_so >= 0) {
        res->matched = true;
        res->match_start = (size_t)m.rm_so;
        res->match_end = (size_t)m.rm_eo;
    }
    regfree(&re);
    free(zdata);
    free(zpat);
    return UARTX_OK;
#else
    (void)data; (void)data_len; (void)pat; (void)res;
    return UARTX_ERR_UNSUPPORTED;
#endif
}

uartx_err_t uartx_validate_pattern(const uartx_pattern_t *pat,
                                   char *err_buf,
                                   size_t err_cap) {
    if (err_buf != NULL && err_cap > 0u) err_buf[0] = '\0';
    if (pat == NULL || pat->pattern == NULL) return UARTX_ERR_INVALID_ARG;
    if (pat->mode != UARTX_MATCH_REGEX) return UARTX_OK;
#if !defined(_WIN32)
    char *zpat = (char *)malloc(pat->pattern_len + 1u);
    if (zpat == NULL) return UARTX_ERR_NOMEM;
    memcpy(zpat, pat->pattern, pat->pattern_len);
    zpat[pat->pattern_len] = '\0';
    regex_t re;
    int flags = REG_EXTENDED | REG_NEWLINE | (pat->case_insensitive ? REG_ICASE : 0);
    int rc = regcomp(&re, zpat, flags);
    free(zpat);
    if (rc != 0) {
        if (err_buf != NULL && err_cap > 0u) {
            regerror(rc, &re, err_buf, err_cap);
        }
        return UARTX_ERR_PARSE;
    }
    regfree(&re);
    return UARTX_OK;
#else
    if (err_buf != NULL && err_cap > 0u) snprintf(err_buf, err_cap, "regex unsupported on win32");
    return UARTX_ERR_UNSUPPORTED;
#endif
}

uartx_err_t uartx_match_one(const uint8_t *data,
                            size_t data_len,
                            const uartx_pattern_t *pat,
                            uartx_match_result_t *res) {
    if (pat == NULL || res == NULL || (data == NULL && data_len > 0u)) {
        return UARTX_ERR_INVALID_ARG;
    }
    memset(res, 0, sizeof(*res));
    if (pat->mode == UARTX_MATCH_LITERAL) {
        size_t pos = 0u;
        bool found = pat->case_insensitive
                         ? bmh_find_nocase(data, data_len, (const uint8_t *)pat->pattern, pat->pattern_len, &pos)
                         : fast_find_exact(data, data_len, (const uint8_t *)pat->pattern, pat->pattern_len, &pos);
        if (found) {
            res->matched = true;
            res->match_start = pos;
            res->match_end = pos + pat->pattern_len;
        }
        return UARTX_OK;
    }
    if (pat->mode == UARTX_MATCH_GLOB) {
        if (glob_match_here(data, data_len, (const uint8_t *)pat->pattern,
                            pat->pattern_len, pat->case_insensitive)) {
            res->matched = true;
            res->match_start = 0u;
            res->match_end = data_len;
        }
        return UARTX_OK;
    }
    return match_regex(data, data_len, pat, res);
}

uartx_err_t uartx_match_any(const uint8_t *data,
                            size_t data_len,
                            const uartx_pattern_t *patterns,
                            size_t num_patterns,
                            uartx_match_result_t *res) {
    if (patterns == NULL || res == NULL || num_patterns == 0u) {
        return UARTX_ERR_INVALID_ARG;
    }
    memset(res, 0, sizeof(*res));
    for (size_t i = 0u; i < num_patterns; i++) {
        uartx_match_result_t cur;
        uartx_err_t err = uartx_match_one(data, data_len, &patterns[i], &cur);
        if (err != UARTX_OK) return err;
        if (cur.matched) {
            *res = cur;
            res->pattern_index = i;
            return UARTX_OK;
        }
    }
    return UARTX_OK;
}

uartx_err_t uartx_search_lines(const uint8_t *data,
                               size_t data_len,
                               const uartx_pattern_t *pat,
                               uartx_search_hit_t *hits,
                               size_t max_hits,
                               size_t *hits_found) {
    if (pat == NULL || hits_found == NULL) return UARTX_ERR_INVALID_ARG;
    *hits_found = 0u;
    uartx_err_t verr = uartx_validate_pattern(pat, NULL, 0u);
    if (verr != UARTX_OK) return verr;
#if !defined(_WIN32)
    regex_t re;
    bool use_re = false;
    if (pat->mode == UARTX_MATCH_REGEX) {
        char *zpat = (char *)malloc(pat->pattern_len + 1u);
        if (zpat == NULL) return UARTX_ERR_NOMEM;
        memcpy(zpat, pat->pattern, pat->pattern_len);
        zpat[pat->pattern_len] = '\0';
        int flags = REG_EXTENDED | REG_NEWLINE | (pat->case_insensitive ? REG_ICASE : 0);
        int rc = regcomp(&re, zpat, flags);
        free(zpat);
        if (rc != 0) return UARTX_ERR_PARSE;
        use_re = true;
    }
#endif
    size_t line_no = 1u;
    size_t pos = 0u;
    uartx_err_t ret = UARTX_OK;
    while (pos < data_len && *hits_found < max_hits) {
        const uint8_t *nl = (const uint8_t *)memchr(data + pos, '\n', data_len - pos);
        size_t end = (nl != NULL) ? (size_t)(nl - data) : data_len;
        size_t line_len = end - pos;
        if (line_len > 0u && data[pos + line_len - 1u] == '\r') line_len--;
        bool matched = false;
#if !defined(_WIN32)
        if (use_re) {
            char *zline = (char *)malloc(line_len + 1u);
            if (zline == NULL) { ret = UARTX_ERR_NOMEM; break; }
            for (size_t k = 0u; k < line_len; k++) {
                zline[k] = (data[pos + k] == 0u) ? ' ' : (char)data[pos + k];
            }
            zline[line_len] = '\0';
            regmatch_t m;
            matched = (regexec(&re, zline, 1u, &m, 0) == 0 && m.rm_so >= 0);
            free(zline);
        } else
#endif
        {
            uartx_match_result_t mr;
            ret = uartx_match_one(data + pos, line_len, pat, &mr);
            if (ret != UARTX_OK) break;
            matched = mr.matched;
        }
        if (matched && hits != NULL) {
            hits[*hits_found].line_num = line_no;
            hits[*hits_found].offset = pos;
            hits[*hits_found].len = line_len;
            (*hits_found)++;
        }
        pos = (end < data_len) ? (end + 1u) : data_len;
        line_no++;
    }
#if !defined(_WIN32)
    if (use_re) regfree(&re);
#endif
    return ret;
}
