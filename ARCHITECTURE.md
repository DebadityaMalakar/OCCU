# Architecture

## Runtime and platform boundary

OCCR provides byte and string operations, numeric conversion, buffered output, aligned arenas, and a fixed-size pool. One work arena holds a compilation, VM scratch, and results. The permanent arena holds lookup tables and memoization slots. A CLI expression resets its work arena as a unit, including on error. Arena statistics count requested bytes and track the peak including alignment. The CLI reports a combined peak upper bound because the two arenas can peak at different times.

The portable core depends on C17 freestanding headers and requires 8-bit bytes plus exact-width 8-, 16-, 32-, and 64-bit unsigned types. Native Linux process startup and syscall instructions live in the Linux adapter. Windows uses Win32 virtual memory, console handles, the performance counter, and a PE entry point. macOS uses hosted Darwin system interfaces. The optional ncurses frontend links hosted code independently. Compiler-emitted memory routines in freestanding builds resolve to the OCCR ABI shim. The Linux ELF audits check undefined symbols, the program interpreter, and dynamic dependencies.

An embedding application initializes an `OccArena` with its memory, calls `occu_compile`, then calls `occu_run` with a default backend or an `OccEngine`. `OccHost` callbacks can provide short reads and writes. `occu_cli` requires allocation and output callbacks, and requires input when running interactively. The result and program retain arena-backed references until the owner rewinds the arena. An engine and its arenas are single-threaded. Each concurrent evaluation needs independent state or host synchronization.

The wasm32 adapter exports `occu_main(argc, argv)`, `memory`, and `__heap_base`. The host writes UTF-8 argument strings with terminators and a little-endian vector of 32-bit pointers into linear memory. It supplies `occu.reserve(i32) -> i32`, `occu.release(i32, i32)`, `occu.read(i32, i32) -> i32`, `occu.write(i32, i32) -> i32`, and `occu.clock_ns() -> i64`. The allocator starts at or above `__heap_base`, grows memory as needed, and avoids the input argument region. The return value is the CLI status. Reacquire views after memory growth.

## Compiler and VM

The precedence parser emits a postorder dependency graph. The optimized path folds successful native constant operations, propagates those constants, deduplicates literals and common subexpressions, and simplifies identities such as a division by one. It keeps potentially failing dependencies live and preserves their evaluation order. Compilation bounds nesting to 128 parser frames and the IR to 2,048 nodes. There is no separate token buffer.

Backward marking computes reachability and use counts. Encoding walks source order, returns registers to a free list at last use, and folds right-hand constants into add, subtract, and multiply bytecodes. Instructions use an 8-bit opcode and three 16-bit fields with ordinary C alignment. Immediate fields index the constant IR node shown as `#index` in bytecode dumps. The VM holds the last result in a forwarding variable and writes it to the virtual register file when a subsequent instruction needs to keep the old register value. Most expressions fit in the 16 inline register slots. Larger live sets use an arena-backed register file without a separate spill opcode. Physical CPU register assignment and forwarding are compiler and hardware responsibilities.

The toolkit supports inspecting optimized IR and bytecode and recording register writes. The direct evaluator traverses the original postorder IR as a benchmark comparison. The CLI's explicit native and lookup modes skip constant folding so their arithmetic paths actually run.

## Integer and lookup representation

Active small values use an unsigned 64-bit magnitude and a sign. Wide values use normalized, least-significant-first 32-bit limbs. The magnitude of zero has no negative sign. Packed storage has a separate API and stores little-endian magnitude in 8, 16, 24, 32, 64, or 128 bits, then in the minimum number of whole bytes for wider values. Active VM values avoid packing overhead. Large values require arena allocations, including 65–128-bit values.

The scalar backend handles carry and borrow, schoolbook multiplication, Karatsuba multiplication, single-limb division, binary long division, exponentiation by squaring, and factorial. Karatsuba begins at 128 limbs on both operands when the split is suitable and scratch is available. The recorded threshold sweep showed clearer gains at 256 and 512 limbs than at smaller widths. The threshold is a portable default derived from one host. Factorial arguments are capped at 20,000. Other wide computations are limited by available arena space, and nontrivial exponents wider than 64 bits return an execution-limit error.

A lookup table stores one triangular record per unordered operand pair. Its fields are sum with carry, absolute difference with subtraction order determined by the original operands, and the full-width product. Chunk arithmetic handles native-sized operands with carry, borrow, and checked partial products. Division and modulo use native division or limb long division. Table size is checked against the address space and configured budget before allocation. The persistent representation encodes its format version, operand width, payload size, and checksum. The checksum detects corruption and does not authenticate data. Use files produced by OCCU.

## Hybrid policy

Hybrid benchmarks native and lookup on matching, dependent operand domains and requires a 10% timing margin before enabling lookup for a given opcode. Benchmark results on the reference machine kept all arithmetic opcodes on the native path for eligible small values. Wide arithmetic stays on the scalar limb path. Linux detects CPU and OS support for selected features, but no SIMD or architecture-specific arithmetic backend is enabled. Optional `native` builds target the build machine and can require its instruction set.

The cache is a bounded four-way set-associative table. It records the first qualifying operation as a frequency sample and admits the result on recurrence. Hits compare the operation and full operands, with canonical ordering for multiplication. The least recently used entry in the set is evicted. Eligibility uses operation type and operand size as cost proxies. Results and operands must fit a 48-limb slot. Cheap arithmetic bypasses memoization. Register CSE handles repeated subexpressions in one program. Memoization is in-memory, while lookup tables have optional persistence.

Generation checks the startup deadline between rows and avoids sleeping. Calibration checks before each opcode group. Host storage I/O and an in-progress row or trial group can extend wall-clock startup past the requested cap. The embedded host may omit timing and storage. Thread creation and parallel evaluation are outside the current adapter interface.
