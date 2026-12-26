#if !defined(_WIN32)
#define _POSIX_C_SOURCE 200809L
#endif

#include "uartx/time_util.h"

#if defined(_WIN32)
#define WIN32_LEAN_AND_MEAN
#include <windows.h>

uint64_t uartx_now_ns(void) {
    static LARGE_INTEGER freq = {0};
    LARGE_INTEGER cnt;
    if (freq.QuadPart == 0) {
        QueryPerformanceFrequency(&freq);
    }
    QueryPerformanceCounter(&cnt);
    uint64_t sec = (uint64_t)cnt.QuadPart / (uint64_t)freq.QuadPart;
    uint64_t rem = (uint64_t)cnt.QuadPart % (uint64_t)freq.QuadPart;
    return sec * 1000000000ULL + (rem * 1000000000ULL) / (uint64_t)freq.QuadPart;
}

uint64_t uartx_wall_ms(void) {
    FILETIME ft;
    GetSystemTimeAsFileTime(&ft);
    ULARGE_INTEGER u;
    u.LowPart = ft.dwLowDateTime;
    u.HighPart = ft.dwHighDateTime;
    const uint64_t epoch_diff = 116444736000000000ULL;
    if (u.QuadPart < epoch_diff) {
        return 0u;
    }
    return (u.QuadPart - epoch_diff) / 10000ULL;
}

void uartx_sleep_ms(uint32_t ms) {
    Sleep(ms);
}

#else
#include <errno.h>
#include <time.h>

uint64_t uartx_now_ns(void) {
    struct timespec ts;
    if (clock_gettime(CLOCK_MONOTONIC, &ts) != 0) {
        return 0u;
    }
    return (uint64_t)ts.tv_sec * 1000000000ULL + (uint64_t)ts.tv_nsec;
}

uint64_t uartx_wall_ms(void) {
    struct timespec ts;
    if (clock_gettime(CLOCK_REALTIME, &ts) != 0) {
        return 0u;
    }
    return (uint64_t)ts.tv_sec * 1000ULL + (uint64_t)(ts.tv_nsec / 1000000L);
}

void uartx_sleep_ms(uint32_t ms) {
    struct timespec req;
    struct timespec rem;
    req.tv_sec = (time_t)(ms / 1000u);
    req.tv_nsec = (long)((ms % 1000u) * 1000000u);
    while (nanosleep(&req, &rem) == -1 && errno == EINTR) {
        req = rem;
    }
}
#endif

uint64_t uartx_now_us(void) {
    return uartx_now_ns() / 1000ULL;
}

uint64_t uartx_now_ms(void) {
    return uartx_now_ns() / 1000000ULL;
}
