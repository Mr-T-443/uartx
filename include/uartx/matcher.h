#ifndef UARTX_MATCHER_H
#define UARTX_MATCHER_H

#include "uartx/types.h"

typedef struct {
    uartx_match_mode_t mode;
    const char        *pattern;
    size_t             pattern_len;
    bool               case_insensitive;
} uartx_pattern_t;

typedef struct {
    bool   matched;
    size_t pattern_index;
    size_t match_start;
    size_t match_end;
} uartx_match_result_t;

/* Validate pattern syntax (especially POSIX regex) before execution */
uartx_err_t uartx_validate_pattern(const uartx_pattern_t *pat,
                                   char *err_buf,
                                   size_t err_cap);

/* Match a single pattern against data[0..data_len] */
uartx_err_t uartx_match_one(const uint8_t *data,
                            size_t data_len,
                            const uartx_pattern_t *pat,
                            uartx_match_result_t *res);

/* Match earliest/first matching pattern from patterns[0..num_patterns] */
uartx_err_t uartx_match_any(const uint8_t *data,
                            size_t data_len,
                            const uartx_pattern_t *patterns,
                            size_t num_patterns,
                            uartx_match_result_t *res);

/* Find all matching lines in data, invoking callback or collecting up to max_hits */
typedef struct {
    size_t line_num;
    size_t offset;
    size_t len;
} uartx_search_hit_t;

uartx_err_t uartx_search_lines(const uint8_t *data,
                               size_t data_len,
                               const uartx_pattern_t *pat,
                               uartx_search_hit_t *hits,
                               size_t max_hits,
                               size_t *hits_found);

#endif /* UARTX_MATCHER_H */
