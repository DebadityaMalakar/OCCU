# OCCU Arithmetic Pack (OAP), version 1

All integers are unsigned little-endian fields unless otherwise specified. Offsets are absolute. Files contain a fixed 160-byte header followed by the operation payloads in add, subtract, multiply, divide order.

| Offset | Size | Field |
| ---: | ---: | --- |
| 0 | 4 | ASCII `OCAP` |
| 4 | 1 | Version, 1 |
| 5 | 1 | Operand width in bits |
| 6 | 1 | Signed operands flag, 0 or 1 |
| 7 | 1 | Wrapping results flag, 0 or 1 |
| 8 | 1 | Operation mask, bits 0–3 for add, subtract, multiply, divide |
| 9 | 1 | Encoding, 0 dense, 1 packed, 2 triangular, 3 chunk, 4 block |
| 10 | 1 | Compression, 0 for encodings 0–3 or 1 for block |
| 11 | 1 | Division convention, 1 for truncation toward zero with zero-divisor error and dividend-signed remainder |
| 12 | 4 | Header length, 160 |
| 16 | 8 | Total file length |
| 24 | 8 | Integrity checksum |
| 32 | 128 | Four 32-byte operation descriptors, in operation order |

Each descriptor contains result bits at byte 0, seven zero bytes, then 64-bit entry count, byte offset, and byte length at bytes 8, 16, and 24. Descriptors for omitted operations are zero. Present descriptors are contiguous, with no holes or trailing data.

Operands are indexed by their raw bit patterns. Dense, packed, and chunk payloads use row-major `left * 2^width + right`. Triangular add and multiply use `max * (max + 1) / 2 + min`. Triangular subtract and divide use ordinary row-major indexing. Dense entries occupy a whole number of bytes. Packed, triangular, and chunk entries occupy exactly their result bit width and start at the next bit, least-significant bit first. Unused padding bits are zero. Chunk is the packed representation with unsigned chunk use intended. Consumers can also use suitable unsigned exact tables of other encodings as chunk primitives.

Signed operands and signed results use two's-complement bit patterns. Exact unsigned subtraction uses a signed result. Wrapping masks to the declared operand width. Exact add and subtract use width + 1 bits, multiply uses twice the width, and divide uses the operand width plus the signed flag. Divide-by-zero slots contain zero padding and consumers signal an error without reading them.

The checksum is FNV-1a 64-bit over the entire file with checksum bytes 24–31 treated as zero. It detects corruption and provides no authenticity guarantee.


## Block compression

Codec 1 supports unsigned inputs. Every row is a separately indexable block. Known identity values and zero quotients are implicit. No index load or scan is needed because row lengths follow directly from the operation and operand width. Let `R = 2^width`.

| Operation | Stored coordinates | Ordinal |
| --- | --- | --- |
| Add, subtract | `1 <= a,b < R` | `(a-1)*(R-1) + b-1` |
| Multiply | `2 <= b <= a < R`, after ordering operands | `(a-2)*(a-1)/2 + b-2` |
| Divide | `1 <= b <= a < R` | `(a-1)*a/2 + b-1` |

Each stored result occupies its exact descriptor bit width. Entries remain contiguous across row boundaries. Add and subtraction with a zero operand, multiplication by zero or one, and division where a nonzero divisor exceeds the dividend are calculated directly. Division by zero produces an error in every encoding.

Legal operand widths are determined by the 64-bit index and signed 64-bit file-size limits. Version 1 accepts widths 1 through 31 and validates all descriptor sizes and offsets against the actual file length. Pack consumers can verify checksums with a fixed-size streaming buffer. A verified mapped file should be replaced atomically whenever it is updated so existing readers retain their original file object.
