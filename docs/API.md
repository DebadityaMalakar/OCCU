# OCCU C API

Include `<occu/occu.h>` for the core or `<occu/pack.h>` for OAP. Compile and link the library and the application for the same C target. The public headers expose C structure layouts. Rebuild consumers when updating headers or library versions. The OAP file format has a separate version and byte-level compatibility policy.

## Ownership and calling conventions

Unless stated otherwise, pointer arguments must be non-null, aligned for their declared type, and refer to live objects or arrays large enough for the supplied sizes. Strings are NUL-terminated except length-delimited literal input. Input spans must remain readable through the call. Output objects may replace a numeric input passed by value if its backing limbs remain live. Keep output objects separate from source bytes, program arrays, and internal arena state. An `OccInt` uses inline storage when `count == 0`; a wide value owns no memory itself and borrows a normalized limb array. Zero has magnitude zero and a clear sign.

A caller initializes an `OccArena` with writable storage and zero counters. Allocation observes `capacity` and never expands it. Save and restore `used` to release a suffix of allocations, or reset it to zero to reuse the whole arena. Rewinding invalidates every pointer into the released extent. The peak and cumulative counters survive a rewind. Caller-owned headers, host callbacks, and arena state must outlive operations that reference them. Independent arenas and engines can be used concurrently. Reusing or mutating the same arena, writer, engine, or pack manager requires serialization by the caller.

| APIs | Contract |
| --- | --- |
| `occr_copy`, `occr_move`, `occr_fill`, `occr_compare` | Byte spans of the supplied length. Copy requires disjoint spans, while move accepts overlap. The mutating functions return the destination. Compare returns a sign. |
| `occr_length`, `occr_strcopy`, `occr_strcmp`, `occr_space`, `occr_digit`, `occr_unsigned` | String and character operations. String copy reports source length and terminates when capacity permits. Digit returns -1 outside its digit alphabet. Unsigned conversion accepts bases 2–16 and leaves output alone on failure. |
| `occr_alloc`, `occr_pool_init`, `occr_pool_take`, `occr_pool_return` | A power-of-two alignment is required. Allocation failure returns NULL or false. Return takes a live slot from that pool. |
| `occr_write`, `occr_put`, `occr_u64`, `occr_flush` | Writer borrows a host with a valid write callback. A short write is retried. Invalid progress sets `writer.failed`. |
| `occu_compile`, `occu_verify`, `occu_run`, `occu_run_trace` | Compile allocates an IR and bytecode in the arena and rolls back on error. Both VM entry points verify bytecode. A null arithmetic callback selects the builtin scalar backend. A null trace disables notifications. Trace values borrow arena storage. |
| `occu_direct`, `occu_dump` | Direct requires an unoptimized postorder IR. Dump requires a compiled, unmodified program and prints through a caller-owned writer. |
| `occu_u64`, `occu_limbs`, `occu_limb`, `occu_equal` | Create or inspect normalized integers. A limb outside the magnitude reads as zero. |
| `occu_native`, `occu_lookup`, `occu_big`, `occu_product` | Execute one supported operation. Native reports magnitude overflow. Lookup takes an initialized table or NULL for the native fallback. Big and product may allocate persistent result limbs in the work arena. Product threshold zero forces schoolbook. |
| `occu_literal`, `occu_format`, `occu_pack`, `occu_unpack` | Literal uses a readable length-delimited input. Format writes decimal to the writer. Packing and unpacking borrow their result storage from the supplied arena. Packed metadata must describe accessible input bytes. |
| `occu_table_init`, `occu_table_timed`, `occu_table_load`, `occu_table_save` | Initialize, load, or save the legacy in-memory table. Loading and saving require valid read and write callbacks respectively. Timed construction accepts NULL host for an untimed operation. |
| `occu_engine_init`, `occu_engine_configure`, `occu_execute`, `occu_trial`, `occu_cli` | Initialize an engine using separate work and permanent arenas. Optional host supplies a monotonic clock and optional table storage. Execute borrows the initialized engine. Trials require a monotonic clock to produce elapsed timings. The CLI requires reserve, release and write, plus read in REPL mode. |
| `oap_layout`, `oap_header`, `oap_verify`, `oap_generate`, `oap_entry`, `oap_decode`, `oap_implicit` | Plan a layout, validate metadata, verify or generate through positioned I/O, and compute entry locations. Decode and implicit evaluation take validated header, operation and operand values. The caller owns the bounded I/O buffer. |
| `oap_register`, `oap_unload`, `oap_clear`, `oap_reset_windows`, `oap_execute`, `oap_hybrid`, `oap_discover` | Initialize the manager with zero state, `OAP_SLOTS` writable slots, a work arena, and platform callbacks. Manager owns active handles and windows until released. Registered paths are copied. Discovery is best-effort. Hybrid returns whether it produced a result. |
| `occu_files`, `oap_option`, `oap_list`, `oap_stats`, `oap_benchmark_loaded`, `oap_command`, `oap_load_path` | CLI and platform adapter interfaces. Link the corresponding frontend or platform object if embedding them. Core pack generation and validation use `OccFile` callbacks directly. |

## Errors and limits

`OCC_OK` signals success and is separate from a numeric zero. Use `occu_error` for a stable diagnostic string suitable for the current build.

- `OCC_ARGUMENT` reports invalid checked API arguments. `OCC_SYNTAX` reports invalid source syntax or a malformed numeric literal.
- `OCC_INVALID_PROGRAM` reports an unknown opcode, missing return, invalid register or constant reference, uninitialized register read, invalid IR dependency, or malformed program metadata. Verification assumes the declared backing arrays and any literal limb storage are accessible C objects.
- `OCC_DIVZERO`, `OCC_DOMAIN`, and `OCC_NEGATIVE_FACTORIAL` report a zero divisor, negative exponent, and negative factorial operand respectively.
- `OCC_MEMORY` reports arena exhaustion or an allocation size that cannot be represented. `OCC_OVERFLOW` is the native magnitude limit. The scalar wide backend promotes when possible.
- `OCC_LIMIT` reports a source, nesting, node count, timing, factorial, or exponent work limit. Runtime limits include 65,535 source bytes, 128 parser nesting levels, 2,048 IR nodes and up to 2,049 instructions. The CLI REPL accepts at most 16,383 bytes per line. Factorial accepts up to 20,000. Nontrivial exponents above 64 bits are rejected. Limb count and temporary memory are bounded by representable allocation sizes and the caller's arena. The configured pack budget limits active windows and the OAP format bounds offsets and lengths.
- `OCC_PACK_INVALID`, `OCC_PACK_IO`, and `OCC_PACK_UNSUPPORTED` report invalid metadata or a checksum mismatch, failed I/O, and absent table or unsupported operation respectively. Unknown OAP versions and unsupported encodings are rejected before indexing.
- Hybrid calibration is optional. Missing timing data, an expired calibration deadline, a mismatched result, or a failed margin check leaves native arithmetic selected for that range.

The [external consumer example](../tests/consumer.c) evaluates expressions repeatedly using one caller-owned arena, handles division by zero, and checks an OAP layout. Build it using installed headers and the installed static archive.
