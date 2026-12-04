# OCCU — OverComplicatedCalculationUnit

OCCU compiles integer expressions into register bytecode and executes them using native arithmetic, packed arithmetic tables, or a calibrated hybrid engine. The C17 core uses caller-owned memory and has no libc dependency on the audited targets.

**Why calculate when you can architect computation itself?**

## Build and run

Use Python 3, CMake, and a C17 compiler. The scripts wrap configuration and execution. The engine itself is C.

```sh
python3 build.py --test
python3 run.py '12 + 8 * 15'
python3 run.py --mode lookup --table-bits 8 '123 * 456'
python3 run.py --dump-ir --dump-bytecode '2 + 3 * 4'
python3 run.py --startup aggressive --stats '2^128'
python3 run.py --benchmark
python3 run.py --repl
```

`run.py` builds the selected profile if its executable is missing. Use `--build` to rebuild and place wrapper flags before OCCU arguments.

```sh
python3 build.py debug --test
python3 run.py --profile debug '0xff + 0b101 + 0o7'
python3 build.py freestanding
python3 build.py native
python3 build.py sanitize
python3 build.py ncurses
python3 run.py --profile ncurses
```

The ncurses profile requires ncurses development headers and a terminal. Its `:mode` command cycles through backends and `:quit` exits. The CMake equivalent is `-DOCCU_NCURSES=ON`. On Linux, `make` builds the core and CLI, `make test differential audit audit-native` runs tests and audits, and `make wasm` cross-builds with Clang and LLD. `make lto` exercises LTO separately.

## Arithmetic

Operators, from highest to lowest precedence, are postfix factorial, right-associative exponentiation, unary signs, multiplication/division/modulo, and addition/subtraction. Parentheses override precedence. Literals are decimal by default and accept `0x`, `0b`, or `0o` prefixes.

Division truncates toward zero. The remainder has the dividend's sign if nonzero, so `a = (a / b) * b + a % b`. Zero divisors, negative exponents, and negative factorial operands are errors. `0^0` is 1. Results are exact and promote beyond the native magnitude when necessary. Allocation or execution limits produce an error.

The hybrid CLI defaults to the instant profile. `balanced` tries a 4-bit table and `aggressive` tries an 8-bit table unless the width is supplied. `--startup-ms N` caps table generation and the start of calibration trials. `--memory-budget SIZE` controls arena reservation, and `--cache-budget SIZE` controls the memoization share. Sizes accept `K`, `M`, and `G` suffixes. A cache budget of zero disables memoization.

Linux can reuse generated tables across launches. Set `--table-cache PATH` to a dedicated cache filename. If the file exists, OCCU validates it and uses it when compatible. A corrupt or incompatible file triggers in-memory regeneration. Choose a fresh path to save a replacement.

| Table operand bits | Packed payload bytes |
| ---: | ---: |
| 4 | 289 |
| 8 | 135,696 |
| 12 | 51,392,768 |
| 16 | 17,448,570,880 |

The total memory budget is split between work and permanent allocations. For a 12-bit table, use at least `--memory-budget 128M`. A complete 16-bit table requires over 16 GiB for the table alone. Generation can also exceed the startup time cap. Smaller tables can process larger integers through chunk arithmetic.

## Platforms

| Platform | Build and verification |
| --- | --- |
| Linux x86-64 | Static libc-free CLI. Built and executed with GCC and Clang. |
| Linux AArch64 | Static libc-free CLI. Cross-linked and inspected. Execution remains to be verified. |
| Windows x86-64 | Native Win32 adapter and CMake entry point. Full link and execution require a Windows SDK and remain to be verified. |
| macOS x86-64 and AArch64 | Hosted CLI using Darwin's libSystem interfaces. Build and execution remain to be verified. |
| WebAssembly | Freestanding wasm32 module with five host imports. Cross-linked and inspected. Execution remains to be verified. |
| Embedded | C API accepts caller-owned arenas and optional clock, storage, and I/O callbacks. A board supplies its own startup and hardware adapter. |

See [Architecture](ARCHITECTURE.md), [Development checklist](docs/DEVELOPMENT.md), and [measured benchmark output](docs/benchmark-baseline.txt).

## Modular arithmetic packs

The repository bundles [4-bit](tables/4bit.bin) and [8-bit](tables/8bit.bin) unsigned exact packs. Both use triangular encoding. A portable OAP file contains the same byte representation on each architecture. A 12-bit pack can be distributed separately. Wider packs are generated only when requested.

| Operand width | Dense wrapping payload, all four operations | Bundled OAP size |
| ---: | ---: | ---: |
| 4 | 512 B | 669 B |
| 8 | 256 KiB | 242,224 B |
| 12 | 128 MiB | — |
| 16 | 32 GiB | — |
| 20 | 12 TiB | — |
| 24 | 3 PiB | — |

The baseline uses `4 × 2^(2 × width) × ceil(width / 8)` bytes before the 160-byte OAP header. Dense 12-bit and 20-bit results occupy two and three bytes per entry. The bundled column reflects exact result widths and triangular compression.

```sh
python3 run.py --list-packs
python3 run.py --inspect-pack tables/8bit.bin
python3 run.py --verify-pack tables/8bit.bin
python3 run.py --estimate-pack --bits 16 --result wrap
python3 run.py --generate-pack --bits 6 --operator mul --encoding triangular --pack-directory ./custom-tables
python3 run.py --mode lookup --precision 16 --diagnostics '125 * 245'
python3 run.py --benchmark-pack tables/8bit.bin
```

The generator accepts `--signed`, `--result exact|wrap`, `--encoding dense|packed|triangular|chunk|block`, and `--output PATH`. Linux also builds a standalone libc-free generator with `make pack-generator`. Generation checks the exact length in advance. Files larger than 256 MiB require `--yes`. Generation and verification use a bounded buffer. A verified staging file is published by atomic replacement. After an interrupted run, `--recover` publishes a compatible complete staging file or restarts generation from an incomplete staging file.

The CLI searches `tables/` in its current directory, or the directory passed to `--pack-directory`. Combined files live in the directory root and operation files live under a width directory such as `8bit/mul.bin`. Repeat `--load-pack PATH` to register specific files. In the REPL, use `:packs`, `:load PATH`, `:unload PATH`, `:mode lookup`, `:precision N`, `:packstats`, `:memory`, and `:benchmark`. Use `:precision 0` to restore automatic selection.

In strict lookup mode, automatic selection uses the smallest compatible exact pack for a direct operation. `--precision N` requests that width for direct operations and allows exact unsigned packs up to that width as chunk primitives. Exact outputs may grow beyond the requested width. Wrapping is applied only by a directly selected wrapping pack at an explicitly requested precision. Strict lookup supports pack-backed add, subtract, multiply, divide, remainder derived from exact division, and VM sign changes. Unsigned chunk arithmetic currently accepts inputs through 64-bit magnitude and produces up to 128-bit products. Larger operands, powers, factorials, and missing operation tables produce an unsupported error in strict mode. The existing `--table-bits` flag selects the earlier in-memory lookup backend. Default hybrid execution remains available even with an empty pack directory.

The pack cache supports `--pack-memory-budget SIZE`, `--pack-eviction lru|fifo`, and optional `--pack-prefetch` on Linux. Mapping and buffered reads use bounded windows. Discovery reads headers. First use streams the payload checksum before any table value is consumed, so the first use of a large pack can be I/O-bound. Use read-only files and publish updates by atomic replacement to keep active mappings valid.

See the [OAP format specification](docs/OAP_FORMAT.md) and [recorded 8-bit benchmark](docs/oap-benchmark-8bit.txt).

For embedding and ownership rules, see the [C API contracts](docs/API.md). Use `python3 benchmarks/run.py` for a release benchmark with host metadata and raw samples.
