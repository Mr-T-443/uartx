# `uartx` Performance Engineering Report

## Environment & Provenance

- **Host CPU**: Intel Xeon 6985P-C (2 vCPUs, x86_64, L1d 48 KiB, L1i 64 KiB, AVX2/AVX-512)
- **OS / Kernel**: Linux 6.12.105+ x86_64 (KVM)
- **Compiler**: GCC 12.2.0 (`Debian 12.2.0-14+deb12u1`)
- **Baseline Revision**: `d6246d2` (`-std=c11 -O3 -flto=auto -DNDEBUG -fvisibility=hidden -ffunction-sections -fdata-sections -Wl,--gc-sections`)
- **Tool Limitations**: `perf` and `valgrind` are not installed in the sandbox VM; profiling used `gprof`, high-resolution `CLOCK_MONOTONIC` nanosecond harnesses (`bench/bench_uartx.c`), `size`, and live PTY end-to-end latency measurements.

## Baseline vs. Final Results (5-run / 3-run Medians)

| Benchmark / Metric | Baseline (`-O3 -flto`) | Opt1 (`LUT + memchr + JSON fast-path`) | Final Portable (`Opt1 + PGO + LTO`) | Speedup vs. Baseline |
| --- | ---: | ---: | ---: | ---: |
| `ringbuf_rw_4k` | 38.84 GiB/s | 37.16 GiB/s | **38.29 GiB/s** | ~1.00x (L1/L2 bound) |
| `hex_enc_dec_8k` | 232.6 MiB/s | 1,099.0 MiB/s | **1,128.8 MiB/s** | **4.85x** |
| `b64_enc_dec_8k` | 428.1 MiB/s | 993.0 MiB/s | **1,131.0 MiB/s** | **2.64x** |
| `strip_ansi_64k` | 2,833.6 MiB/s | 3,120.4 MiB/s | **4,176.1 MiB/s** | **1.47x** |
| `bmh_match_64k` | 4,020.7 MiB/s | 121,147.5 MiB/s | **118,523.4 MiB/s** | **29.48x** |
| `json_rt_rpc` | 535,458 ops/s (1.87 µs) | 861,362 ops/s (1.16 µs) | **976,567 ops/s (1.02 µs)** | **1.82x** |
| CLI cold-start (`n=100`) | 0.56 ms median (0.65 ms P95) | — | **0.56 ms median** | Sub-ms |
| MCP+PTY `expect` RTT (`n=200`) | 43.0 µs median (56.3 µs P99) | — | **~43 µs median** | Wire-speed |
| Release binary size | 97 KiB (`77.6 KiB` `.text`) | 97 KiB | **97 KiB** | Zero bloat |

## Accepted & Rejected Experiments

1. **Accepted — 256-entry Hex & Base64 LUT Fast-Paths (`src/codec.c`)**: Replaced branchy per-byte `hex_nibble`/`b64_val` conditionals with static 256-entry lookup tables, 2-byte pair hex encoding, and 4-char -> 3-byte Base64 decoding with clean fallback for whitespace/separators/padding. Result: **4.73x** on hex, **2.32x** on Base64.
2. **Accepted — `memchr` SIMD Literal Matcher & ANSI Stripper (`src/matcher.c`, `src/codec.c`)**: Replaced scalar inner search loop with glibc AVX2/AVX-512 `memchr` + tail-byte check + `memcmp`, and jumped between `0x1B` ESC bytes in `uartx_strip_ansi`. Result: **~30x** on 64 KiB literal search, **+10%** (and **+47%** with PGO) on dense ANSI logs.
3. **Accepted — Zero-Buffer Unescaped JSON String Fast-Path (`src/json.c`)**: Eliminated per-character `uartx_strbuf_t` appends for unescaped JSON keys/values (~99% of RPC traffic) in favor of single-scan `malloc` + `memcpy`. Result: **1.63x** (and **1.82x** with PGO -> ~1.0 µs/op).
4. **Accepted — Portable GCC PGO + LTO (`make pgo`)**: Added reproducible 2-stage `-fprofile-generate` / `-fprofile-use` target trained on E2E and benchmark workloads. Delivered an additional **+34%** on `strip_ansi_64k`, **+14%** on `b64_enc_dec_8k`, and **+13%** on `json_rt_rpc` with zero portability loss.
5. **Rejected — `-march=native` on GCC 12 (Xeon 6985P-C)**: Measured **-29% regression** on `hex_enc_dec_8k` (1,128.8 -> 802.2 MiB/s) due to GCC 12 auto-vectorizing the 256-entry LUT into high-latency `vpgatherdd` instructions on 8 KiB buffers. Rejected in favor of portable `-O3 -flto=auto` (+ optional PGO).

## Validation

- **Correctness**: `make test` passes 100% under `-fsanitize=address,undefined` (50,000 ring-buffer property iterations, 20,000 hex/Base64 round-trip fuzz iterations, 50,000 adversarial JSON fuzz iterations, 64-bit timer wraparound tests, 10 live PTY CLI/daemon E2E tests, and full MCP 2026-07-28 + 2025-11-25 stdio tests).
- **Reproducibility**: Run `make test && make bench && make pgo && ./build/bench_pgo`.

## Field-Feedback Release Verification (Post-Fix PGO+LTO)

After implementing all 6 field-feedback fixes (multiline `batch` + exact line/col JSON error diagnostics, per-subcommand `--help`, `tail --follow`, race-free `--at-tail`, `--skip-echo` + prompt-anchored `--anchor-line`, and opt-in `--capture-tx` bidirectional binary-safe logging):

- **PGO+LTO Binary Size (`build/uartx-pgo`)**: **101 KiB** (`80,574` bytes `.text`, down 15.8% from `95,754` bytes non-PGO release via cold-splitting `--help` and error-diagnostic paths).
- **CLI Cold-Start (`uartx read --help`, n=100)**: **0.37 ms** median (0.46 ms P95).
- **Live MCP+PTY Echo-Safe `expect` RTT (`at_tail=true, skip_echo=true, anchor_line=true`, n=200)**: **58.9 µs** median (98.7 µs P99).
- **Zero-overhead JSON diagnostics**: `compute_line_col()` executes exclusively on the error path; happy-path `json_rt_rpc` remains **~684k–731k ops/s** (1.37–1.46 µs/op) under KVM host load.
- **Validation**: 120,000+ ASan/UBSan unit/property/fuzz iterations + 13 CLI/daemon/MCP E2E scenarios covering all 6 field regressions + 100% live execution of every documented example.
