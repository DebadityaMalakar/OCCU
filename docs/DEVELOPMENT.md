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

## Release-confidence follow-up

`python3 benchmarks/run.py` rebuilds the Linux benchmark and prints compiler, flags, system, CPU, target, timings, and each raw sample. The [current run](benchmark-current.txt) records nine trials per series. Native and lookup microbenchmarks use the same seeds and one untimed warm-up batch before either series. Setup, verification, execution, and end-to-end expression results are reported separately. Long-expression batches run 128 evaluations of a 512-term sum. Smaller expression batches run 256 evaluations. The multiplication sweep reports 32 products per batch, with balanced and 8:1 operand shapes and scratch use. The baseline Karatsuba threshold remains 128 limbs.

Hybrid calibration tests the 4-bit and full supported operand domains separately. It alternates timing order and requires matching checksum results and a win in every accepted trial. `-DOCC_CALIBRATION_MARGIN=N` sets the required percentage margin at build time, with a default of 15. Deadline or timing failures leave the relevant mask clear. Disk pack residency remains a separate prerequisite for considering pack execution in hybrid mode.

Configure fuzzing with `cmake -S . -B build/fuzz -DCMAKE_C_COMPILER=clang -DOCCU_CLI=OFF -DOCCU_SANITIZERS=ON -DOCCU_FUZZ=ON` and build that directory. The five targets are `fuzz_expression`, `fuzz_bytecode`, `fuzz_pack`, `fuzz_integer`, and `fuzz_arguments`. Copy a seed corpus from `tests/fuzz/corpus` into a writable build directory before mutation runs. For example, `build/fuzz/fuzz_bytecode -seed=3264 -runs=5000 -max_len=4096 build/fuzz/corpus/bytecode`. Keep minimized regression inputs in the corresponding seed directory.

The [API contracts](API.md) cover ownership, resource limits, and errors. `python3 build.py --test` includes an external consumer linked against `occu_core`. The CI workflow adds GCC, Clang, Windows hosted-core, macOS, wasm build, sanitizer, fuzz, and static-analysis jobs. Runtime verification on Windows and macOS remains open until CI runs. Performance counter profiling, MemorySanitizer, SIMD, parallel evaluation, and new multiplication algorithms remain follow-up work.

## Source-review refresh

Reproduce the expanded sweep with `python3 benchmarks/run.py` or `python3 benchmarks/run.py --cc clang`. Pass `--table-bits 4` or `--table-bits 12` to change the in-memory lookup domain and report its table footprint. Raw 8-bit sweep samples are available for [GCC](benchmark-refresh-gcc.txt) and [Clang](benchmark-refresh-clang.txt). Both runs used the same x86-64 host. The ARM CI job publishes a separate benchmark artifact when it runs.

### VM investigation

Both benchmark evaluators use the program compiled with optimization disabled. The direct evaluator validates and traverses the postorder IR. The VM verifies and executes register bytecode. Verification also has a standalone timing series with the same iteration count. The long sample uses 512 terms, 128 evaluations per batch, and one VM register. The short sample uses 256 evaluations. The built-in backend comparisons exclude parsing and the configurable engine callback.

A separate experimental build replaced the forwarding register with direct register-file loads and stores. It kept verification and arena handling intact. Both variants ran three times with GCC and Clang. Median of the three batch medians follows, in nanoseconds.

| Compiler | Workload | Forwarding | Direct register stores |
| --- | --- | ---: | ---: |
| GCC | Short | 46,235 | 38,076 |
| GCC | Long | 1,967,151 | 2,009,483 |
| Clang | Short | 24,502 | 23,739 |
| Clang | Long | 969,681 | 1,003,009 |

The GCC long run with forwarding measured 1,494,189 ns for direct IR and 163,640 ns for standalone VM verification. On Clang those figures were 708,613 ns and 204,467 ns. Standalone timings isolate phases but cannot assign the entire gap to a particular branch or instruction. Hardware branch and cache counters were unavailable. The direct-store experiment left the long workload slightly slower on both compilers, so production keeps forwarding and verification.

### Multiplication and cache measurements

The sweep compares schoolbook and thresholds 128, 136 and 144. It samples balanced and 8:1 shapes and records arena allocations and peak bytes per variant. At 128 balanced limbs, threshold 128 won against schoolbook in the fresh runs on this host. It used 4,116 arena bytes at peak including the result, compared with 1,024 for schoolbook. At 512 balanced limbs the threshold candidates traded time against allocation count, and neither higher threshold won consistently across GCC and Clang. The portable default stays at 128 pending measurements on a second architecture.

The wide-power series compares direct scalar calls with repeated engine calls using the same two input values. The engine series includes memoization lookup and returning the result. It excludes priming and reports timed hits and misses separately. Both recorded engine series had 2,304 hits and zero misses. The empty-cache series remains separate and includes one clock interval per operation, with each cache reset outside that interval. Native remained selected for the measured 4-, 8- and 12-bit in-memory domains.

The WASM smoke test exercises native wide arithmetic, a lookup calculation, division by zero, and buffered input through the host imports. The new CI coverage runs the smoke test, adds native ARM hosted tests, and includes CLI and pack tests on macOS. Full Windows CLI execution remains unverified. Scheduled fuzz jobs have a 120-second campaign limit per target, a five-second per-input timeout, and a 1 GiB RSS limit.
