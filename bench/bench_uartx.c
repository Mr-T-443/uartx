#include "uartx/codec.h"
#include "uartx/matcher.h"
#include "uartx/ringbuf.h"
#include "uartx/time_util.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static volatile uint64_t g_sink = 0u;

static void bench_ringbuf(void) {
    uartx_ringbuf_t rb;
    uartx_rb_init(&rb, 256u * 1024u);
    static uint8_t src[4096];
    static uint8_t dst[4096];
    memset(src, 0x5A, sizeof(src));

    uint64_t cursor = 0u;
    uint64_t skipped = 0u;
    const uint32_t iters = 200000u;
    uint64_t t0 = uartx_now_ns();
    for (uint32_t i = 0u; i < iters; i++) {
        uartx_rb_write(&rb, src, sizeof(src));
        g_sink += uartx_rb_read_from(&rb, &cursor, dst, sizeof(dst), &skipped);
    }
    uint64_t dt = uartx_now_ns() - t0;
    double bytes = (double)iters * (double)sizeof(src);
    double gbps = (bytes / ((double)dt / 1e9)) / (1024.0 * 1024.0 * 1024.0);
    printf("ringbuf_rw_4k:   %.2f GiB/s (%.2f ms for %u iters)\n", gbps, (double)dt / 1e6, iters);
    uartx_rb_free(&rb);
}

static void bench_hex_and_b64(void) {
    static uint8_t raw[8192];
    static char enc[16384];
    static uint8_t dec[8192];
    for (size_t i = 0u; i < sizeof(raw); i++) raw[i] = (uint8_t)(i * 31u + 7u);

    const uint32_t iters = 20000u;
    size_t out_len = 0u;

    uint64_t t0 = uartx_now_ns();
    for (uint32_t i = 0u; i < iters; i++) {
        size_t n = uartx_hex_encode(raw, sizeof(raw), enc, sizeof(enc));
        uartx_hex_decode(enc, n, dec, sizeof(dec), &out_len);
        g_sink += out_len;
    }
    uint64_t dt = uartx_now_ns() - t0;
    double mb = ((double)iters * (double)sizeof(raw)) / (1024.0 * 1024.0);
    printf("hex_enc_dec_8k:  %.1f MiB/s (%.2f ms)\n", mb / ((double)dt / 1e9), (double)dt / 1e6);

    t0 = uartx_now_ns();
    for (uint32_t i = 0u; i < iters; i++) {
        size_t n = uartx_b64_encode(raw, sizeof(raw), enc, sizeof(enc));
        uartx_b64_decode(enc, n, dec, sizeof(dec), &out_len);
        g_sink += out_len;
    }
    dt = uartx_now_ns() - t0;
    printf("b64_enc_dec_8k:  %.1f MiB/s (%.2f ms)\n", mb / ((double)dt / 1e9), (double)dt / 1e6);
}

static void bench_ansi_and_match(void) {
    const size_t sz = 65536u;
    uint8_t *buf = (uint8_t *)malloc(sz);
    uint8_t *out = (uint8_t *)malloc(sz);
    const char *sample = "\x1b[32m[1234.567] INFO sensor=ok temp=36.5C\x1b[0m\r\n";
    size_t slen = strlen(sample);
    for (size_t pos = 0u; pos + slen < sz; pos += slen) {
        memcpy(buf + pos, sample, slen);
    }
    memcpy(buf + sz - 16u, "PROMPT_READY>\r\n", 15u);

    const uint32_t iters = 5000u;
    uint64_t t0 = uartx_now_ns();
    for (uint32_t i = 0u; i < iters; i++) {
        g_sink += uartx_strip_ansi(buf, sz, out, sz);
    }
    uint64_t dt = uartx_now_ns() - t0;
    double mb = ((double)iters * (double)sz) / (1024.0 * 1024.0);
    printf("strip_ansi_64k:  %.1f MiB/s (%.2f ms)\n", mb / ((double)dt / 1e9), (double)dt / 1e6);

    uartx_pattern_t pat = {UARTX_MATCH_LITERAL, "PROMPT_READY>", 13u, false};
    uartx_match_result_t mr;
    t0 = uartx_now_ns();
    for (uint32_t i = 0u; i < iters; i++) {
        uartx_match_one(buf, sz, &pat, &mr);
        g_sink += mr.match_start;
    }
    dt = uartx_now_ns() - t0;
    printf("bmh_match_64k:   %.1f MiB/s (%.2f ms)\n", mb / ((double)dt / 1e9), (double)dt / 1e6);

    free(buf);
    free(out);
}

static void bench_json(void) {
    const char *msg =
        "{\"jsonrpc\":\"2.0\",\"id\":42,\"method\":\"tools/call\","
        "\"params\":{\"name\":\"uart_expect\",\"arguments\":{"
        "\"session_id\":\"s1\",\"data\":\"AT+CWLAP\",\"eol\":\"\\r\\n\","
        "\"patterns\":[\"OK\",\"ERROR\",\"ready>\"],\"timeout_ms\":2000,\"strip_ansi\":true}}}";
    size_t mlen = strlen(msg);
    const uint32_t iters = 100000u;
    uartx_strbuf_t sb;
    uartx_sb_init(&sb);

    uint64_t t0 = uartx_now_ns();
    for (uint32_t i = 0u; i < iters; i++) {
        uartx_json_val_t *v = NULL;
        uartx_json_parse(msg, mlen, &v);
        uartx_sb_clear(&sb);
        uartx_json_serialize(v, &sb);
        g_sink += sb.len;
        uartx_json_free(v);
    }
    uint64_t dt = uartx_now_ns() - t0;
    double ops = (double)iters / ((double)dt / 1e9);
    printf("json_rt_rpc:     %.0f ops/s (%.2f us/op, %.2f ms)\n",
           ops, ((double)dt / 1e3) / (double)iters, (double)dt / 1e6);
    uartx_sb_free(&sb);
}

int main(void) {
    bench_ringbuf();
    bench_hex_and_b64();
    bench_ansi_and_match();
    bench_json();
    return g_sink == 0u ? 1 : 0;
}
