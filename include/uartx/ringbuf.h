#ifndef UARTX_RINGBUF_H
#define UARTX_RINGBUF_H

#include "uartx/types.h"

/*
 * High-performance power-of-2 ring buffer with 64-bit monotonic stream cursor.
 * Supports multiple independent cursor readers (e.g., AI agent incremental reads)
 * without copying or losing unread history until overwritten.
 */
typedef struct {
    uint8_t *data;
    size_t   cap;           /* Always a power of 2 */
    size_t   mask;          /* cap - 1 */
    uint64_t total_written; /* Monotonic total bytes ever written (cursor head) */
    uint64_t total_dropped; /* Total oldest bytes overwritten */
} uartx_ringbuf_t;

/* Initialize ring buffer with capacity rounded up to power-of-2 */
uartx_err_t uartx_rb_init(uartx_ringbuf_t *rb, size_t min_cap);
void        uartx_rb_free(uartx_ringbuf_t *rb);
void        uartx_rb_clear(uartx_ringbuf_t *rb);

/* Write bytes into ring buffer (overwrites oldest bytes if full) */
size_t uartx_rb_write(uartx_ringbuf_t *rb, const uint8_t *src, size_t len);

/* Oldest available cursor and newest (head) cursor */
uint64_t uartx_rb_oldest_cursor(const uartx_ringbuf_t *rb);
uint64_t uartx_rb_head_cursor(const uartx_ringbuf_t *rb);
size_t   uartx_rb_used(const uartx_ringbuf_t *rb);

/*
 * Read up to max_len bytes starting from *cursor (updating *cursor to new position).
 * If *cursor < oldest_cursor, sets *skipped_out to lost byte count and advances *cursor.
 * Returns number of bytes copied into dst.
 */
size_t uartx_rb_read_from(const uartx_ringbuf_t *rb,
                          uint64_t *cursor,
                          uint8_t *dst,
                          size_t max_len,
                          uint64_t *skipped_out);

/* Copy up to max_len bytes starting at cursor without advancing it */
size_t uartx_rb_peek_from(const uartx_ringbuf_t *rb,
                          uint64_t cursor,
                          uint8_t *dst,
                          size_t max_len);

/* Zero-copy contiguous slice view starting at cursor (returns slice length) */
size_t uartx_rb_slice(const uartx_ringbuf_t *rb,
                      uint64_t cursor,
                      const uint8_t **ptr_out);

#endif /* UARTX_RINGBUF_H */
