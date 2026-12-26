#include "uartx/codec.h"
#include "uartx/matcher.h"
#include "uartx/ringbuf.h"
#include "uartx/time_util.h"
#include "uartx/usb_db.h"

#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static uint64_t g_rng = 0x9E3779B97F4A7C15ULL;

static uint64_t xorshift64(void) {
    uint64_t x = g_rng;
    x ^= x << 13u;
    x ^= x >> 7u;
    x ^= x << 17u;
    g_rng = x;
    return x;
}

static void test_timer_wraparound(void) {
    /* Simulate 64-bit unsigned rollover boundary: MAX - 5 -> +20 ticks */
    uint64_t start = UINT64_MAX - 5ULL;
    for (uint64_t step = 0u; step <= 20u; step++) {
        uint64_t now = start + step;
        assert(uartx_elapsed_ms(now, start) == step);
        assert(uartx_timed_out_ms(now, start, 10u) == (step >= 10u));
        uint32_t expected_rem = (step >= 10u) ? 0u : (uint32_t)(10u - step);
        assert(uartx_remaining_ms(now, start, 10u) == expected_rem);
    }
    /* Monotonic clock sanity */
    uint64_t t0 = uartx_now_us();
    uartx_sleep_ms(5u);
    uint64_t t1 = uartx_now_us();
    assert(t1 >= t0);
    assert((t1 - t0) >= 4000ULL);
    puts("[PASS] test_timer_wraparound");
}

static void test_ringbuf_property_and_wrap(void) {
    uartx_ringbuf_t rb;
    assert(uartx_rb_init(&rb, 4096u) == UARTX_OK);
    assert(rb.cap == 4096u);

    /* Property test: 50,000 random writes & cursor reads verifying exact byte integrity */
    uint64_t cursor = 0u;
    uint64_t total_model = 0u;
    uint8_t wbuf[512];
    uint8_t rbuf[512];

    for (uint32_t iter = 0u; iter < 50000u; iter++) {
        size_t wlen = (size_t)(xorshift64() % 300u) + 1u;
        for (size_t i = 0u; i < wlen; i++) {
            wbuf[i] = (uint8_t)((total_model + i) & 0xFFu);
        }
        assert(uartx_rb_write(&rb, wbuf, wlen) == wlen);
        total_model += (uint64_t)wlen;
        assert(uartx_rb_head_cursor(&rb) == total_model);

        if ((iter & 3u) == 0u) {
            size_t rlen = (size_t)(xorshift64() % 512u) + 1u;
            uint64_t skipped = 0u;
            uint64_t before = cursor;
            size_t got = uartx_rb_read_from(&rb, &cursor, rbuf, rlen, &skipped);
            uint64_t eff_start = before + skipped;
            assert(cursor == eff_start + (uint64_t)got);
            for (size_t i = 0u; i < got; i++) {
                assert(rbuf[i] == (uint8_t)((eff_start + i) & 0xFFu));
            }
        }
    }

    /* Boundary: write larger than entire ring capacity */
    uint8_t huge[8192];
    for (size_t i = 0u; i < sizeof(huge); i++) huge[i] = (uint8_t)(i & 0xFFu);
    uartx_rb_write(&rb, huge, sizeof(huge));
    assert(uartx_rb_used(&rb) == rb.cap);

    uint64_t c = 0u;
    uint64_t sk = 0u;
    uint8_t check[4096];
    size_t got = uartx_rb_read_from(&rb, &c, check, sizeof(check), &sk);
    assert(got == 4096u);
    assert(sk > 0u);
    assert(memcmp(check, huge + 4096u, 4096u) == 0);

    uartx_rb_free(&rb);
    puts("[PASS] test_ringbuf_property_and_wrap (50,000 iterations)");
}

static void test_codecs_roundtrip_fuzz(void) {
    uint8_t src[256];
    char enc[1024];
    uint8_t dec[256];

    /* 20,000 randomized round-trip tests for Hex and Base64 */
    for (uint32_t iter = 0u; iter < 20000u; iter++) {
        size_t len = (size_t)(xorshift64() % 200u);
        for (size_t i = 0u; i < len; i++) {
            src[i] = (uint8_t)(xorshift64() & 0xFFu);
        }
        size_t hlen = uartx_hex_encode(src, len, enc, sizeof(enc));
        assert(hlen == len * 2u);
        size_t dlen = 0u;
        assert(uartx_hex_decode(enc, hlen, dec, sizeof(dec), &dlen) == UARTX_OK);
        assert(dlen == len);
        if (len > 0u) assert(memcmp(src, dec, len) == 0);

        size_t blen = uartx_b64_encode(src, len, enc, sizeof(enc));
        assert(uartx_b64_decode(enc, blen, dec, sizeof(dec), &dlen) == UARTX_OK);
        assert(dlen == len);
        if (len > 0u) assert(memcmp(src, dec, len) == 0);
    }

    /* Corrupt input rejection */
    size_t out_len = 0u;
    assert(uartx_hex_decode("abc", 3u, dec, sizeof(dec), &out_len) == UARTX_ERR_PARSE);
    assert(uartx_hex_decode("zz", 2u, dec, sizeof(dec), &out_len) == UARTX_ERR_PARSE);
    assert(uartx_b64_decode("@@@@", 4u, dec, sizeof(dec), &out_len) == UARTX_ERR_PARSE);

    /* ANSI stripping */
    const char *ansi = "\x1b[32mBOOT OK\x1b[0m\r\n";
    uint8_t clean[64];
    size_t clen = uartx_strip_ansi((const uint8_t *)ansi, strlen(ansi), clean, sizeof(clean));
    assert(clen == 9u);
    assert(memcmp(clean, "BOOT OK\r\n", 9u) == 0);

    puts("[PASS] test_codecs_roundtrip_fuzz (20,000 iterations)");
}

static void test_json_parser_adversarial(void) {
    /* Valid complex JSON round-trip */
    const char *valid = "{\"op\":\"batch\",\"n\":-42.5,\"ok\":true,\"nil\":null,\"arr\":[1,\"a\\nb\\u0041\",{}]}";
    uartx_json_val_t *doc = NULL;
    assert(uartx_json_parse(valid, strlen(valid), &doc) == UARTX_OK);
    assert(strcmp(uartx_json_get_str(doc, "op", ""), "batch") == 0);
    assert(uartx_json_get_bool(doc, "ok", false) == true);
    uartx_json_free(doc);

    /* Exact line/col/offset/reason/expected diagnostics via uartx_json_parse_ex */
    const char *multiline_bad = "{\n  \"steps\": [\n    {\"op\": \"sleep\", \"ms\": 10},\n  ]\n}";
    uartx_json_val_t *v_err = NULL;
    uartx_json_err_t jerr;
    assert(uartx_json_parse_ex(multiline_bad, strlen(multiline_bad), &v_err, &jerr) == UARTX_ERR_PARSE);
    assert(v_err == NULL);
    assert(jerr.line == 4u);
    assert(jerr.col == 3u);
    assert(jerr.reason != NULL && jerr.reason[0] != '\0');
    assert(jerr.expected != NULL && jerr.expected[0] != '\0');

    /* Missing colon on line 2 */
    const char *missing_colon = "{\n  \"op\" \"sleep\"\n}";
    assert(uartx_json_parse_ex(missing_colon, strlen(missing_colon), &v_err, &jerr) == UARTX_ERR_PARSE);
    assert(jerr.line == 2u);
    assert(jerr.col == 8u);
    assert(strstr(jerr.expected, ":") != NULL);

    /* Empty input */
    assert(uartx_json_parse_ex("   ", 3u, &v_err, &jerr) == UARTX_ERR_PARSE);
    assert(jerr.line == 1u);
    assert(jerr.reason != NULL);

    /* Adversarial / malformed / depth-bomb inputs must never crash */
    const char *bad[] = {
        "", "{", "}", "[", "]", "{\"a\":}", "{\"a\":1,}", "[1,2,]",
        "\"unterminated", "\"\\u123\"", "1.2.3", "tru", "fals", "nul",
        "{\"a\":1} trailing", "[[[[[[[[[[[[[[[[[[[[[[[[[[[[[[[[[[[[[[[[[[[[]]]]]]]]]]]]]]]]]]]]]]]]]]]]]]]]]]]]]]]]]]]]"
    };
    for (size_t i = 0u; i < sizeof(bad) / sizeof(bad[0]); i++) {
        uartx_json_val_t *v = NULL;
        uartx_json_err_t e;
        assert(uartx_json_parse_ex(bad[i], strlen(bad[i]), &v, &e) != UARTX_OK);
        assert(v == NULL);
        assert(e.line >= 1u && e.col >= 1u);
        assert(e.reason != NULL && e.reason[0] != '\0');
    }

    /* 50,000 random byte fuzz inputs against JSON parser */
    char fuzz[128];
    for (uint32_t iter = 0u; iter < 50000u; iter++) {
        size_t len = (size_t)(xorshift64() % 120u);
        for (size_t i = 0u; i < len; i++) {
            fuzz[i] = (char)(xorshift64() & 0x7Fu);
        }
        uartx_json_val_t *v = NULL;
        if (uartx_json_parse(fuzz, len, &v) == UARTX_OK) {
            uartx_strbuf_t sb;
            uartx_sb_init(&sb);
            uartx_json_serialize(v, &sb);
            uartx_sb_free(&sb);
            uartx_json_free(v);
        }
    }
    puts("[PASS] test_json_parser_adversarial (50,000 fuzz iterations + exact error diagnostics)");
}

static void test_matcher_and_usb_db(void) {
    const char *log = "booting...\nESP32-S3 rev 0.2\nlogin: root\n# ready>\n";
    uartx_pattern_t pats[2] = {
        {UARTX_MATCH_LITERAL, "ERROR", 5u, false},
        {UARTX_MATCH_REGEX,   "ready>$", 7u, false}
    };
    uartx_match_result_t mr;
    assert(uartx_match_any((const uint8_t *)log, strlen(log), pats, 2u, &mr) == UARTX_OK);
    assert(mr.matched == true);
    assert(mr.pattern_index == 1u);

    uartx_pattern_t gpat = {UARTX_MATCH_GLOB, "*ESP32-S3*", 10u, false};
    uartx_search_hit_t hits[8];
    size_t found = 0u;
    assert(uartx_search_lines((const uint8_t *)log, strlen(log), &gpat, hits, 8u, &found) == UARTX_OK);
    assert(found == 1u);
    assert(hits[0].line_num == 2u);

    /* USB DB verification */
    const uartx_usb_entry_t *cp = uartx_usb_lookup(0x10C4u, 0xEA60u);
    assert(cp != NULL && cp->reset_profile == UARTX_RESET_ESP32);
    const uartx_usb_entry_t *ft = uartx_usb_lookup(0x0403u, 0x6010u);
    assert(ft != NULL && ft->max_baud == 12000000u);
    assert(uartx_usb_lookup(0xFFFFu, 0xFFFFu) == NULL);

    puts("[PASS] test_matcher_and_usb_db");
}

static void test_shared_validators(void) {
    const char *eb = NULL;
    size_t el = 99u;
    assert(uartx_eol_resolve("", &eb, &el) && el == 0u);
    assert(uartx_eol_resolve("none", &eb, &el) && el == 0u);
    assert(uartx_eol_resolve("lf", &eb, &el) && el == 1u && eb[0] == '\n');
    assert(uartx_eol_resolve("LF", &eb, &el) && el == 1u && eb[0] == '\n');
    assert(uartx_eol_resolve("\n", &eb, &el) && el == 1u && eb[0] == '\n');
    assert(uartx_eol_resolve("cr", &eb, &el) && el == 1u && eb[0] == '\r');
    assert(uartx_eol_resolve("\r", &eb, &el) && el == 1u && eb[0] == '\r');
    assert(uartx_eol_resolve("crlf", &eb, &el) && el == 2u && memcmp(eb, "\r\n", 2u) == 0);
    assert(uartx_eol_resolve("\r\n", &eb, &el) && el == 2u && memcmp(eb, "\r\n", 2u) == 0);
    assert(!uartx_eol_resolve("bogus", &eb, &el));
    assert(!uartx_eol_resolve("lf ", &eb, &el));

    bool ok = false;
    assert(uartx_reset_profile_parse("esp32", &ok) == UARTX_RESET_ESP32 && ok);
    assert(uartx_reset_profile_parse("none", &ok) == UARTX_RESET_NONE && ok);
    assert(uartx_reset_profile_parse("bogus_profile", &ok) == UARTX_RESET_NONE && !ok);
    assert(uartx_reset_profile_parse("", &ok) == UARTX_RESET_NONE && !ok);

    assert(uartx_match_mode_parse("literal", &ok) == UARTX_MATCH_LITERAL && ok);
    assert(uartx_match_mode_parse("regex", &ok) == UARTX_MATCH_REGEX && ok);
    assert(uartx_match_mode_parse("glob", &ok) == UARTX_MATCH_GLOB && ok);
    assert(uartx_match_mode_parse("bogus", &ok) == UARTX_MATCH_LITERAL && !ok);
    puts("[PASS] test_shared_validators (EOL, reset profiles, match modes)");
}

int main(void) {
    test_timer_wraparound();
    test_ringbuf_property_and_wrap();
    test_codecs_roundtrip_fuzz();
    test_json_parser_adversarial();
    test_matcher_and_usb_db();
    test_shared_validators();
    puts("ALL CORE UNIT + PROPERTY + FUZZ TESTS PASSED!");
    return 0;
}
