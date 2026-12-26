#include "uartx/ringbuf.h"

#include <stdlib.h>
#include <string.h>

static size_t next_pow2(size_t v) {
    if (v < UARTX_MIN_RING_CAP) {
        return UARTX_MIN_RING_CAP;
    }
    if (v > UARTX_MAX_RING_CAP) {
        return UARTX_MAX_RING_CAP;
    }
    size_t p = UARTX_MIN_RING_CAP;
    while (p < v && p < UARTX_MAX_RING_CAP) {
        p <<= 1u;
    }
    return p;
}

uartx_err_t uartx_rb_init(uartx_ringbuf_t *rb, size_t min_cap) {
    if (rb == NULL) {
        return UARTX_ERR_INVALID_ARG;
    }
    memset(rb, 0, sizeof(*rb));
    size_t cap = next_pow2(min_cap == 0u ? UARTX_DEFAULT_RING_CAP : min_cap);
    uint8_t *buf = (uint8_t *)malloc(cap);
    if (buf == NULL) {
        return UARTX_ERR_NOMEM;
    }
    rb->data = buf;
    rb->cap = cap;
    rb->mask = cap - 1u;
    return UARTX_OK;
}

void uartx_rb_free(uartx_ringbuf_t *rb) {
    if (rb == NULL) {
        return;
    }
    free(rb->data);
    memset(rb, 0, sizeof(*rb));
}

void uartx_rb_clear(uartx_ringbuf_t *rb) {
    if (rb == NULL) {
        return;
    }
    rb->total_dropped = rb->total_written;
}

uint64_t uartx_rb_oldest_cursor(const uartx_ringbuf_t *rb) {
    if (rb == NULL || rb->cap == 0u) {
        return 0u;
    }
    uint64_t cap_floor = (rb->total_written > (uint64_t)rb->cap)
                             ? (rb->total_written - (uint64_t)rb->cap)
                             : 0u;
    return (cap_floor > rb->total_dropped) ? cap_floor : rb->total_dropped;
}

uint64_t uartx_rb_head_cursor(const uartx_ringbuf_t *rb) {
    return (rb == NULL) ? 0u : rb->total_written;
}

size_t uartx_rb_used(const uartx_ringbuf_t *rb) {
    if (rb == NULL) {
        return 0u;
    }
    uint64_t oldest = uartx_rb_oldest_cursor(rb);
    return (size_t)(rb->total_written - oldest);
}

size_t uartx_rb_write(uartx_ringbuf_t *rb, const uint8_t *src, size_t len) {
    if (rb == NULL || rb->data == NULL || src == NULL || len == 0u) {
        return 0u;
    }
    size_t to_copy = len;
    const uint8_t *p = src;
    if (to_copy > rb->cap) {
        size_t skip = to_copy - rb->cap;
        p += skip;
        to_copy = rb->cap;
    }
    size_t pos = (size_t)((rb->total_written + (len - to_copy)) & (uint64_t)rb->mask);
    size_t first = rb->cap - pos;
    if (first > to_copy) {
        first = to_copy;
    }
    memcpy(rb->data + pos, p, first);
    size_t second = to_copy - first;
    if (second > 0u) {
        memcpy(rb->data, p + first, second);
    }
    uint64_t prev_oldest = uartx_rb_oldest_cursor(rb);
    rb->total_written += (uint64_t)len;
    uint64_t new_oldest = uartx_rb_oldest_cursor(rb);
    if (new_oldest > prev_oldest) {
        rb->total_dropped = new_oldest;
    }
    return len;
}

size_t uartx_rb_peek_from(const uartx_ringbuf_t *rb,
                          uint64_t cursor,
                          uint8_t *dst,
                          size_t max_len) {
    if (rb == NULL || rb->data == NULL || dst == NULL || max_len == 0u) {
        return 0u;
    }
    uint64_t oldest = uartx_rb_oldest_cursor(rb);
    if (cursor < oldest) {
        cursor = oldest;
    }
    if (cursor >= rb->total_written) {
        return 0u;
    }
    uint64_t avail = rb->total_written - cursor;
    size_t n = (avail > (uint64_t)max_len) ? max_len : (size_t)avail;
    size_t pos = (size_t)(cursor & (uint64_t)rb->mask);
    size_t first = rb->cap - pos;
    if (first > n) {
        first = n;
    }
    memcpy(dst, rb->data + pos, first);
    size_t second = n - first;
    if (second > 0u) {
        memcpy(dst + first, rb->data, second);
    }
    return n;
}

size_t uartx_rb_read_from(const uartx_ringbuf_t *rb,
                          uint64_t *cursor,
                          uint8_t *dst,
                          size_t max_len,
                          uint64_t *skipped_out) {
    if (skipped_out != NULL) {
        *skipped_out = 0u;
    }
    if (rb == NULL || cursor == NULL) {
        return 0u;
    }
    uint64_t oldest = uartx_rb_oldest_cursor(rb);
    if (*cursor < oldest) {
        if (skipped_out != NULL) {
            *skipped_out = oldest - *cursor;
        }
        *cursor = oldest;
    }
    size_t n = uartx_rb_peek_from(rb, *cursor, dst, max_len);
    *cursor += (uint64_t)n;
    return n;
}

size_t uartx_rb_slice(const uartx_ringbuf_t *rb,
                      uint64_t cursor,
                      const uint8_t **ptr_out) {
    if (ptr_out != NULL) {
        *ptr_out = NULL;
    }
    if (rb == NULL || rb->data == NULL || ptr_out == NULL) {
        return 0u;
    }
    uint64_t oldest = uartx_rb_oldest_cursor(rb);
    if (cursor < oldest) {
        cursor = oldest;
    }
    if (cursor >= rb->total_written) {
        return 0u;
    }
    size_t pos = (size_t)(cursor & (uint64_t)rb->mask);
    uint64_t avail = rb->total_written - cursor;
    size_t contig = rb->cap - pos;
    size_t n = (avail < (uint64_t)contig) ? (size_t)avail : contig;
    *ptr_out = rb->data + pos;
    return n;
}
