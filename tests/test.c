#include "occu/pack.h"
#include <assert.h>

typedef struct {
    unsigned char data[1024];
    size_t pos;
} Stream;

static size_t read_stream(void *context, void *data, size_t n)
{
    Stream *s = context;
    if (n > 7) n = 7;
    if (n > sizeof s->data - s->pos) return 0;
    occr_copy(data, s->data + s->pos, n);
    s->pos += n;
    return n;
}

static size_t write_stream(void *context, const void *data, size_t n)
{
    Stream *s = context;
    if (n > 7) n = 7;
    if (n > sizeof s->data - s->pos) return 0;
    occr_copy(s->data + s->pos, data, n);
    s->pos += n;
    return n;
}

static size_t positioned_read(void *context, uint64_t offset, void *data, size_t n)
{
    Stream *stream = context;
    if (offset > sizeof stream->data) return 0;
    stream->pos = (size_t)offset;
    return read_stream(context, data, n);
}

static size_t positioned_write(void *context, uint64_t offset, const void *data, size_t n)
{
    Stream *stream = context;
    if (offset > sizeof stream->data) return 0;
    stream->pos = (size_t)offset;
    return write_stream(context, data, n);
}

static void pack_tests(void)
{
    for (OapEncoding encoding = OAP_DENSE; encoding <= OAP_BLOCK; ++encoding) {
        Stream stream = {0};
        OccFile file = {.context = &stream, .read_at = positioned_read, .write_at = positioned_write};
        OapHeader config = {.width = 3, .mask = 15, .encoding = encoding}, parsed;
        unsigned char scratch[11];
        assert(oap_generate(&file, &config, scratch, sizeof scratch, NULL) == OCC_OK);
        if (encoding == OAP_TRIANGULAR) {
            OapHeader golden = {.width = 4, .mask = 15, .encoding = OAP_TRIANGULAR};
            Stream known = {0};
            OccFile memory = {.context = &known, .write_at = positioned_write};
            assert(oap_generate(&memory, &golden, scratch, sizeof scratch, NULL) == OCC_OK);
            assert(golden.size == 669 && golden.checksum == UINT64_C(0xabefc5b974f2bfda));
        }
        file.size = config.size;
        assert(oap_header(&file, &parsed) == OCC_OK);
        assert(oap_verify(&file, &parsed, scratch, sizeof scratch) == OCC_OK);
        for (unsigned op = 0; op < 4; ++op) {
            for (unsigned a = 0; a < 8; ++a) for (unsigned b = 0; b < 8; ++b) {
                OccInt expected;
                uint64_t offset;
                unsigned skip, n;
                OccError error = occu_native((OccOp)(OCC_ADD + op), occu_u64(a), occu_u64(b), &expected);
                assert(oap_entry(&parsed, op, a, b, &offset, &skip, &n) == error);
                if (error) continue;
                uint64_t bits = 0;
                for (unsigned i = 0; i < n; ++i)
                    bits |= (uint64_t)stream.data[offset + i] << (8 * i);
                OccInt actual = n ? oap_decode(&parsed, op, bits >> skip) :
                                    oap_implicit(&parsed, op, a, b);
                assert(occu_equal(expected, actual));
            }
        }
        stream.data[file.size - 1] ^= 1;
        assert(oap_verify(&file, &parsed, scratch, sizeof scratch) == OCC_PACK_INVALID);
        stream.data[15] ^= 1;
        assert(oap_header(&file, &parsed) == OCC_PACK_INVALID);
    }
}

static void program_tests(void)
{
    _Alignas(uint32_t) unsigned char memory[1024];
    OccArena arena = {.data = memory, .capacity = sizeof memory};
    assert(occr_alloc(&arena, sizeof memory, 1) == memory);
    assert(!occr_alloc(&arena, 1, 1));
    arena.used = 0;
    assert(occr_alloc(&arena, sizeof memory - 1, 1) == memory);
    assert(!occr_alloc(&arena, 2, 1));
    arena.used = 0;
    OccProgram p;
    assert(!occu_compile(&arena, "3+7", false, &p));
    assert(!occu_verify(&p));
    OccInt out = occu_u64(42);
    size_t mark = arena.used;
    OccInstruction first = p.code[0];
    p.code[0].op = 255;
    assert(occu_run(&arena, &p, NULL, NULL, &out) == OCC_INVALID_PROGRAM);
    assert(out.small == 42 && arena.used == mark);
    p.code[0] = first;
    p.code[0].left = p.count;
    assert(occu_verify(&p) == OCC_INVALID_PROGRAM);
    p.code[0] = (OccInstruction){0, 0, 0, OCC_ADD};
    assert(occu_verify(&p) == OCC_INVALID_PROGRAM);
    p.code[0] = first;
    p.code[p.length - 1].left = p.registers;
    assert(occu_verify(&p) == OCC_INVALID_PROGRAM);
    p.nodes[0].op = OCC_ADD;
    assert(occu_direct(&arena, &p, &out) == OCC_INVALID_PROGRAM);

    static char source[OCC_MAX_SOURCE + 2];
    occr_fill(source, ' ', sizeof source - 1);
    assert(occu_compile(&arena, source, true, &p) == OCC_LIMIT);
    assert(arena.used == mark);
}

static void product_scratch_test(void)
{
    enum { LIMBS = 144 };
    uint32_t a[LIMBS], b[LIMBS];
    for (unsigned i = 0; i < LIMBS; ++i) {
        a[i] = UINT32_MAX - i;
        b[i] = (i % 5 == 0) ? UINT32_MAX : 0;
    }
    b[LIMBS - 1] = 1;
    OccInt left = {0, a, LIMBS, true}, right = {0, b, LIMBS, false};
    uint32_t reference_memory[2 * LIMBS], constrained_memory[2 * LIMBS];
    OccArena reference = {.data = (unsigned char *)reference_memory, .capacity = sizeof reference_memory};
    OccArena constrained = {.data = (unsigned char *)constrained_memory, .capacity = sizeof constrained_memory};
    OccInt expected, actual;
    assert(occu_product(&reference, left, right, 0, &expected) == OCC_OK);
    assert(occu_product(&constrained, left, right, 128, &actual) == OCC_OK);
    assert(occu_equal(expected, actual) && constrained.used == sizeof constrained_memory);
    assert(occu_product(&constrained, left, right, 128, &actual) == OCC_MEMORY);
    assert(occu_equal(expected, actual));
}

int main(void)
{
    pack_tests();
    program_tests();
    product_scratch_test();
    OccInt result;
    assert(occu_native(OCC_ADD, occu_u64(UINT64_MAX), occu_u64(1), &result) == OCC_OVERFLOW);
    assert(occu_native(OCC_DIV, occu_u64(1), occu_u64(0), &result) == OCC_DIVZERO);
    assert(occu_native(OCC_SUB, occu_u64(0), occu_u64(UINT64_MAX), &result) == OCC_OK);
    assert(result.negative && result.small == UINT64_MAX);
    char str[] = "12345";
    occr_move(str + 1, str, 4);
    assert(occr_strcmp(str, "11234") == 0);
    unsigned char bytes[32];
    OccArena arena = {.data = bytes, .capacity = sizeof bytes};
    assert((uintptr_t)occr_alloc(&arena, 4, 8) % 8 == 0);
    assert(!occr_alloc(&arena, SIZE_MAX, 1));
    static unsigned char workspace[128 * 1024];
    OccArena program_arena = {.data = workspace, .capacity = sizeof workspace};
    OccProgram program;
    assert(occu_compile(&program_arena, "-2^3^2 + (0x10 + 0b11)*0o2", false, &program) == OCC_OK);
    assert(occu_run(&program_arena, &program, NULL, NULL, &result) == OCC_OK);
    assert(result.negative && result.small == 474);
    program_arena.used = 0;
    assert(occu_compile(&program_arena, "0*(1/0)", true, &program) == OCC_OK);
    assert(occu_run(&program_arena, &program, NULL, NULL, &result) == OCC_DIVZERO);
    assert(occu_compile(&program_arena, "(1+)", true, &program) == OCC_SYNTAX);
    program_arena.used = 0;
    OccTable table;
    assert(occu_table_init(&program_arena, &table, 16, sizeof workspace) == OCC_MEMORY);
    assert(occu_table_init(&program_arena, &table, 4, sizeof workspace) == OCC_OK);
    for (int x = -128; x <= 127; ++x) for (int y = -128; y <= 127; ++y) {
        OccInt a = occu_u64((uint64_t)(x < 0 ? -x : x));
        OccInt b = occu_u64((uint64_t)(y < 0 ? -y : y));
        a.negative = x < 0;
        b.negative = y < 0;
        for (OccOp op = OCC_ADD; op <= OCC_MOD; ++op) {
            OccInt expected;
            OccError error = occu_native(op, a, b, &expected);
            assert(occu_lookup(&table, op, a, b, &result) == error);
            if (!error) assert(result.small == expected.small && result.negative == expected.negative);
        }
    }
    program_arena.used = 0;
    assert(occu_compile(&program_arena, "(18446744073709551616^2-1)/(18446744073709551616+1)",
                        true, &program) == OCC_OK);
    assert(occu_run(&program_arena, &program, NULL, NULL, &result) == OCC_OK);
    assert(!result.count && result.small == UINT64_MAX && !result.negative);
    assert(occu_big(&program_arena, OCC_ADD, result, occu_u64(1), &result) == OCC_OK);
    assert(result.count == 3 && result.limbs[2] == 1);
    static unsigned char cache_memory[4096];
    OccArena permanent = {.data = cache_memory, .capacity = sizeof cache_memory};
    OccEngine engine;
    assert(occu_engine_init(&engine, &program_arena, &permanent, NULL, OCC_HYBRID,
                            OCC_INSTANT, 0, sizeof cache_memory) == OCC_OK);
    assert(engine.sets == 1);
    for (unsigned i = 0; i < 3; ++i) {
        assert(occu_execute(&engine, OCC_POW, occu_u64(3), occu_u64(100), &result) == OCC_OK);
        assert(result.count == 5);
    }
    assert(engine.hits == 1 && engine.misses == 2);
    for (unsigned i = 4; i < 9; ++i) {
        assert(occu_execute(&engine, OCC_POW, occu_u64(i), occu_u64(100), &result) == OCC_OK);
    }
    assert(engine.evictions >= 2);
    assert(occu_execute(&engine, OCC_POW, occu_u64(3), occu_u64(100), &result) == OCC_OK);
    assert(engine.misses == 8 && result.count == 5);
    assert(occu_big(&program_arena, OCC_ADD, occu_u64(UINT64_MAX), occu_u64(1), &result) == OCC_OK);
    OccPacked packed;
    OccInt unpacked;
    assert(occu_pack(&program_arena, result, &packed) == OCC_OK && packed.precision == 16);
    assert(occu_unpack(&program_arena, packed, &unpacked) == OCC_OK && occu_equal(result, unpacked));
    assert(occu_pack(&program_arena, occu_u64(65536), &packed) == OCC_OK && packed.precision == 3);
    assert(occu_unpack(&program_arena, packed, &unpacked) == OCC_OK && unpacked.small == 65536);
    OccPool pool;
    assert(occr_pool_init(&program_arena, &pool, 17, 2, 16));
    void *first = occr_pool_take(&pool), *second = occr_pool_take(&pool);
    assert(first && second && first != second && (uintptr_t)first % 16 == 0);
    assert(!occr_pool_take(&pool));
    assert(occr_pool_return(&pool, first) && !occr_pool_return(&pool, first));
    assert(occr_pool_take(&pool) == first);
    OccArena tiny = {0};
    assert(occu_big(&tiny, OCC_ADD, occu_u64(UINT64_MAX), occu_u64(1), &result) == OCC_MEMORY);
    assert(occu_compile(&tiny, "1+2", true, &program) == OCC_MEMORY);
    assert(occu_table_init(&program_arena, &table, 4, sizeof workspace) == OCC_OK);
    Stream storage = {0};
    OccHost io = {.context = &storage, .read = read_stream, .write = write_stream};
    assert(occu_table_save(&table, &io));
    storage.pos = 0;
    OccTable loaded;
    assert(occu_table_load(&program_arena, &loaded, 4, sizeof workspace, &io) == OCC_OK);
    assert(loaded.bytes == table.bytes && !occr_compare(loaded.data, table.data, table.bytes));
    storage.pos = 0;
    storage.data[25] ^= 1;
    size_t checkpoint = program_arena.used;
    assert(occu_table_load(&program_arena, &loaded, 4, sizeof workspace, &io) == OCC_SYNTAX);
    assert(checkpoint == program_arena.used);
    return 0;
}
