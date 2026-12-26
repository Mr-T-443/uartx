#ifndef UARTX_TIME_UTIL_H
#define UARTX_TIME_UTIL_H

#include <stdbool.h>
#include <stdint.h>

/* Monotonic 64-bit clocks (never go backward, immune to NTP/DST/Y2038) */
uint64_t uartx_now_ms(void);
uint64_t uartx_now_us(void);
uint64_t uartx_now_ns(void);

/* Wall-clock UTC epoch milliseconds (display/logging only, never for intervals) */
uint64_t uartx_wall_ms(void);

/* Sleep for at least ms milliseconds (handles EINTR cleanly) */
void uartx_sleep_ms(uint32_t ms);

/* Rollover-safe unsigned elapsed-time helpers */
static inline uint64_t uartx_elapsed_ms(uint64_t now, uint64_t start) {
    return now - start;
}

static inline bool uartx_timed_out_ms(uint64_t now, uint64_t start, uint64_t timeout_ms) {
    return (now - start) >= timeout_ms;
}

static inline uint32_t uartx_remaining_ms(uint64_t now, uint64_t start, uint64_t timeout_ms) {
    uint64_t elapsed = now - start;
    if (elapsed >= timeout_ms) {
        return 0u;
    }
    uint64_t rem = timeout_ms - elapsed;
    return (rem > (uint64_t)UINT32_MAX) ? UINT32_MAX : (uint32_t)rem;
}

#endif /* UARTX_TIME_UTIL_H */
