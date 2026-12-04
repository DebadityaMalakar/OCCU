#include "occu/pack.h"
#include <assert.h>

#if FUZZ_KIND == 3
typedef struct { const uint8_t *data; size_t size; } File;

static size_t read_at(void *context, uint64_t offset, void *out, size_t n)
{
    const File *file = context;
    if (offset > file->size) return 0;
    size_t available = file->size - (size_t)offset;
    if (n > available) n = available;
    occr_copy(out, file->data + (size_t)offset, n);
    return n;
}
#endif

#if FUZZ_KIND == 2
static OccError bounded_arithmetic(void *context, OccOp op, OccInt a, OccInt b, OccInt *out)
{
    (void)context;
    return occu_native(op, a, b, out);
}
#endif

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size)
{
#if FUZZ_KIND == 1
    if (size > 4096) return 0;
    char input[4097];
    occr_copy(input, data, size);
    input[size] = 0;
    unsigned char memory[32768];
    OccArena arena = {.data = memory, .capacity = sizeof memory};
    OccProgram program;
    if (!occu_compile(&arena, input, size % 2 != 0, &program))
        assert(occu_verify(&program) == OCC_OK);
#elif FUZZ_KIND == 2
    if (size < 3) return 0;
    OccNode nodes[8] = {{0}};
    for (unsigned i = 0; i < 8; ++i) nodes[i].literal = occu_u64(i);
    OccInstruction code[64] = {{0}};
    size_t n = (size - 3) / 4;
    if (n > 64) n = 64;
    for (size_t i = 0; i < n; ++i) {
        const uint8_t *byte = data + 3 + i * 4;
        code[i] = (OccInstruction){byte[1], byte[2], byte[3], byte[0]};
    }
    OccProgram program = {nodes, code, 8, (uint16_t)n, data[0], data[1]};
    unsigned char memory[8192];
    OccArena arena = {.data = memory, .capacity = sizeof memory};
    OccInt out;
    OccError verified = occu_verify(&program);
    OccError result = occu_run(&arena, &program, bounded_arithmetic, NULL, &out);
    assert((result == OCC_INVALID_PROGRAM) == (verified == OCC_INVALID_PROGRAM));
#elif FUZZ_KIND == 3
    File source = {data, size};
    OccFile file = {.context = &source, .size = size, .read_at = read_at};
    OapHeader header;
    if (!oap_header(&file, &header)) {
        unsigned char buffer[64];
        (void)oap_verify(&file, &header, buffer, sizeof buffer);
    }
#elif FUZZ_KIND == 4
    if (!size || size > 2048) return 0;
    unsigned char memory[8192];
    OccArena arena = {.data = memory, .capacity = sizeof memory};
    OccInt out;
    if (!occu_literal(&arena, (const char *)data + 1, size - 1, data[0], &out)) {
        OccPacked packed;
        OccInt roundtrip;
        assert(occu_pack(&arena, out, &packed) == OCC_OK);
        assert(occu_unpack(&arena, packed, &roundtrip) == OCC_OK);
        assert(occu_equal(out, roundtrip));
        assert(!out.negative);
        if (out.count) assert(out.count >= 3 && out.limbs[out.count - 1]);
    }
#else
    if (size < 3) return 0;
    unsigned char memory[256];
    OccArena arena = {.data = memory, .capacity = data[0], .used = data[1]};
    size_t align = (size_t)1 << (data[2] % 12);
    size_t mark = arena.used;
    void *p = occr_alloc(&arena, size - 3, align);
    if (p) {
        assert((uintptr_t)p % align == 0 && arena.used <= arena.capacity);
    } else assert(arena.used == mark);
    OccProgram program;
    assert(occu_compile(&arena, NULL, false, &program) == OCC_ARGUMENT);
    assert(occu_verify(NULL) == OCC_INVALID_PROGRAM);
#endif
    return 0;
}
