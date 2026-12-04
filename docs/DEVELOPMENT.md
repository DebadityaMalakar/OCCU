# Development checklist

- [x] **1. Runtime and native arithmetic** — checked native arithmetic, OCCR memory and formatting routines, arenas, pools, host interface, C17 build, and undefined-symbol audit.
- [x] **2. Compiler and VM** — literal parsing, precedence, postorder IR, constant optimization, liveness, register reuse, immediate fusion, forwarding, and error-order tests.
- [x] **3. Lookup tables** — triangular packed tables, checked allocation, chunk operations, and exhaustive signed 8-bit differential tests. The CLI differential suite also generates 8- and 12-bit tables. The 16-bit path is checked for budget rejection. Full 16-bit allocation and generation were beyond this environment's test budget.
- [x] **4. Adaptive and arbitrary precision** — native promotion, packed storage round trips, limb arithmetic, Karatsuba, factorial, and signed long division. Python checks results up to thousands of bits.
- [x] **5. Hybrid execution** — bounded memoization with admission and set eviction, calibration, and persistent table checksum tests. Linux CLI table save and reuse were smoke-tested.
- [x] **6. Benchmarks and build audit** — startup, calibration, arena statistics, parsing, VM and direct IR, arithmetic throughput and latency workloads, cold and warm memoization, and schoolbook/Karatsuba comparison. GCC, Clang, LTO, and sanitizer builds were exercised on Linux x86-64.
- [ ] **7. Platform verification** — Linux x86-64 and ncurses ran locally. Linux AArch64 and wasm32 cross-linked and were inspected. Execution on those targets and full Windows and macOS build/run verification remain open.

The portable implementation retains scalar arithmetic because no architecture-specific arithmetic was demonstrated to improve it. Global dependency-aware scheduling, physical register allocation, SIMD implementations, and persistent memoization are outside this version. The native register VM uses source-order scheduling with last-use register reclamation and immediate fusion.

## Reproduce the benchmark

Run `make` followed by `build/occu --startup aggressive --benchmark`. The [recorded run](benchmark-baseline.txt) used GCC 16.2.1 at `-O3` on Linux x86-64 with an Intel Core Ultra 7 155H. It used nine trials per series and the nearest-rank p95, which is the largest sample at nine trials. Arithmetic batches contain 32,768 operations, VM/direct/parse and power batches contain 256 iterations, and wide multiplication batches contain 32 products. Times are elapsed nanoseconds per batch. The cold memoization benchmark clears entries between calls and includes clock-read overhead for every individually timed operation. Its cold/warm comparison concerns memoization residency.

In the recorded run, the warm power batch took about 38 µs median against about 95 µs uncached. The benchmark's native arithmetic won each tested lookup comparison and aggressive calibration selected no lookup operators. At 512 limbs, threshold-128 Karatsuba cut the median multiplication batch from about 7.0 ms to 3.6 ms. The direct IR evaluator was faster than the VM on the small benchmark expression, which retains backend dispatch in the VM workload. These timings depend on the host and workload.

Run `make test differential audit audit-native lto` for arithmetic and Linux executable verification. In sandboxes that prevent LeakSanitizer from inspecting process threads, run `ASAN_OPTIONS=detect_leaks=0 python3 build.py sanitize` for address and undefined-behavior instrumentation.

## Modular arithmetic packs

- [x] OAP version 1 format and little-endian serialization.
- [x] Streaming generator, exact size planning, integrity verification, and atomic publication.
- [x] Buffered reads, native windowed mapping adapters, discovery, and bounded eviction.
- [x] Dense, packed, triangular, chunk, and unsigned row-block encodings.
- [x] Pack-backed arithmetic, strict lookup, warmed-window hybrid calibration, and diagnostics.
- [x] Exhaustive small packs, signed and wrapping cases, malformed headers, corrupted payloads, recovery, unloading, and large-file estimate tests.
- [ ] Runtime verification of Windows and macOS pack mapping adapters. The wasm32 CLI has no default filesystem adapter. Embedded integrations can provide read-at callbacks.

`make test-packs` runs the Linux end-to-end checks. `build/occu --benchmark-pack tables/8bit.bin` reports native and packed sequential and randomized batches, initial window access, warm window batches, alternating backends, mapping latency, Linux process page-fault deltas, and bytes currently resident in mapped pages. Empty OCCU windows may still reference files cached by the operating system. Mapping residency samples come from `mincore` and express page-cache residency for those address ranges. Process fault deltas cover the full benchmark. The benchmark records these measurements independently of parsing separately from elapsed timings.
