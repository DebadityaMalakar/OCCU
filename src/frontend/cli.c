#include "occu/pack.h"

enum { TRIALS = 9, LINE_CAPACITY = 16384 };

typedef struct {
    OccMode mode;
    OapOptions pack;
    OccProfile profile;
    size_t memory, cache_budget;
    uint64_t startup_ns;
    unsigned bits;
    bool ir, bytecode, stats, benchmark, repl, cache_explicit;
    const char *expression, *table_path;
} Options;

static bool budget(const char *s, size_t *out)
{
    size_t n = 0;
    while (*s >= '0' && *s <= '9') {
        unsigned digit = (unsigned)(*s++ - '0');
        if (n > (SIZE_MAX - digit) / 10) return false;
        n = n * 10 + digit;
    }
    size_t factor = 1;
    if (*s) {
        switch (*s++) {
        case 'k': case 'K': factor = 1024; break;
        case 'm': case 'M': factor = 1024 * 1024; break;
        case 'g': case 'G': factor = (size_t)1024 * 1024 * 1024; break;
        default: return false;
        }
    }
    if (*s || !n || n > SIZE_MAX / factor) return false;
    *out = n * factor;
    return true;
}

static bool options(int argc, char **argv, Options *o)
{
    *o = (Options){.mode = OCC_HYBRID, .profile = OCC_INSTANT, .memory = 64 * 1024 * 1024};
    o->pack = (OapOptions){.directory = "tables", .budget = 64 * 1024 * 1024,
                           .header = {.mask = 15, .encoding = OAP_DENSE}};
#ifdef OCCU_PACK_GENERATOR
    o->pack.action = OAP_GENERATE;
#endif
    bool flags = true;
    for (int i = 1; i < argc; ++i) {
        const char *s = argv[i];
        if (flags && !occr_strcmp(s, "--")) { flags = false; continue; }
        if (!flags || s[0] != '-' || s[1] != '-') {
            if (o->expression) return false;
            o->expression = s;
        } else if (!occr_strcmp(s, "--mode") && i + 1 < argc) {
            s = argv[++i];
            if (!occr_strcmp(s, "native")) o->mode = OCC_NATIVE;
            else if (!occr_strcmp(s, "lookup")) o->mode = OCC_LOOKUP;
            else if (!occr_strcmp(s, "hybrid")) o->mode = OCC_HYBRID;
            else return false;
        } else if (!occr_strcmp(s, "--startup") && i + 1 < argc) {
            s = argv[++i];
            if (!occr_strcmp(s, "instant")) o->profile = OCC_INSTANT;
            else if (!occr_strcmp(s, "balanced")) o->profile = OCC_BALANCED;
            else if (!occr_strcmp(s, "aggressive")) o->profile = OCC_AGGRESSIVE;
            else return false;
        } else if (!occr_strcmp(s, "--table-bits") && i + 1 < argc) {
            uint64_t bits;
            if (!occr_unsigned(argv[++i], 10, &bits) ||
                (bits != 4 && bits != 8 && bits != 12 && bits != 16)) return false;
            o->bits = (unsigned)bits;
        } else if (!occr_strcmp(s, "--memory-budget") && i + 1 < argc) {
            if (!budget(argv[++i], &o->memory)) return false;
        } else if (!occr_strcmp(s, "--startup-ms") && i + 1 < argc) {
            uint64_t ms;
            if (!occr_unsigned(argv[++i], 10, &ms) || !ms || ms > 60000) return false;
            o->startup_ns = ms * UINT64_C(1000000);
        } else if (!occr_strcmp(s, "--cache-budget") && i + 1 < argc) {
            s = argv[++i];
            if (occr_strcmp(s, "0") && !budget(s, &o->cache_budget)) return false;
            o->cache_explicit = true;
        } else if (!occr_strcmp(s, "--table-cache") && i + 1 < argc) {
            o->table_path = argv[++i];
        } else if (!occr_strcmp(s, "--dump-ir")) o->ir = true;
        else if (!occr_strcmp(s, "--dump-bytecode")) o->bytecode = true;
        else if (!occr_strcmp(s, "--stats")) o->stats = true;
        else if (!occr_strcmp(s, "--benchmark")) o->benchmark = true;
        else if (!occr_strcmp(s, "--repl")) o->repl = true;
        else {
            bool consumed;
            if (!oap_option(&o->pack, s, i + 1 < argc ? argv[i + 1] : NULL, &consumed)) return false;
            if (consumed) ++i;
        }
    }
    return true;
}

static void report(OccWriter *w, const char *label, uint64_t n)
{
    occr_write(w, label);
    occr_u64(w, n);
    occr_put(w, '\n');
}

static void stats(OccWriter *w, const OccEngine *e, const OccArena *permanent)
{
    report(w, "startup_ns ", e->startup_ns);
    report(w, e->table_loaded ? "table_load_ns " : "table_generation_ns ", e->table_ns);
    report(w, "table_bytes ", e->table.bytes);
    report(w, "cache_bytes ", e->cache_bytes);
    report(w, "cache_hits ", e->hits);
    report(w, "cache_misses ", e->misses);
    report(w, "cache_evictions ", e->evictions);
    report(w, "hybrid_lookup_mask ", e->lookup_mask);
    report(w, "combined_arena_peak_upper_bound_bytes ", permanent->peak + e->work->peak);
    report(w, "temporary_volume_bytes ", e->work->volume);
    report(w, "allocation_count ", permanent->allocations + e->work->allocations);
}

static uint64_t measure(OccWriter *w, const char *label, uint64_t samples[TRIALS])
{
    for (unsigned i = 1; i < TRIALS; ++i) {
        uint64_t value = samples[i];
        unsigned j = i;
        while (j && samples[j - 1] > value) { samples[j] = samples[j - 1]; --j; }
        samples[j] = value;
    }
    occr_write(w, label);
    occr_write(w, " median_ns=");
    occr_u64(w, samples[TRIALS / 2]);
    occr_write(w, " p95_ns=");
    occr_u64(w, samples[TRIALS - 1]);
    occr_put(w, '\n');
    return samples[TRIALS / 2];
}

static void multiply_benchmark(OccWriter *w, OccArena *arena, uint64_t *checksum)
{
    size_t before = arena->used;
    uint32_t *a = occr_alloc(arena, 1024 * sizeof *a, _Alignof(uint32_t));
    if (!a) return;
    uint32_t *b = a + 512;
    uint64_t state = *checksum;
    for (unsigned i = 0; i < 512; ++i) {
        state = state * UINT64_C(6364136223846793005) + 1;
        a[i] = (uint32_t)(state >> 32) | 1;
        state = state * UINT64_C(6364136223846793005) + 1;
        b[i] = (uint32_t)(state >> 32) | 1;
    }
    size_t mark = arena->used;
    const OccHost *host = w->host;
    for (size_t n = 16; n <= 512; n *= 2) {
        for (unsigned strategy = 0; strategy < 2; ++strategy) {
            uint64_t samples[TRIALS];
            bool valid = true;
            for (unsigned i = 0; i < TRIALS; ++i) {
                uint64_t start = host->clock_ns(host->context);
                for (unsigned j = 0; j < 32; ++j) {
                    OccInt out;
                    a[0] ^= (uint32_t)(*checksum) | 1;
                    valid = occu_product(arena, (OccInt){0, a, n, false},
                                         (OccInt){0, b, n, false}, strategy ? 128 : 0,
                                         &out) == OCC_OK;
                    if (!valid) break;
                    *checksum ^= out.limbs[(j + i) % out.count];
                    arena->used = mark;
                }
                samples[i] = host->clock_ns(host->context) - start;
                if (!valid) break;
            }
            if (valid) {
                occr_write(w, "multiply limbs=");
                occr_u64(w, n);
                (void)measure(w, strategy ? " threshold-128 batch" : " schoolbook batch", samples);
            }
        }
    }
    arena->used = before;
}

static void benchmark(OccWriter *w, OccEngine *engine, OccArena *permanent)
{
    const OccHost *h = w->host;
    if (!h->clock_ns) { occr_write(w, "benchmark requires a monotonic clock\n"); return; }
    size_t persistent_mark = permanent->used;
    OccTable local = engine->table, domain = {.bits = 4};
    if (!local.data) (void)occu_table_init(permanent, &local, 4, permanent->capacity);
    if (local.data) domain.bits = local.bits;
    uint64_t checksum = h->clock_ns(h->context), samples[TRIALS];
    for (OccOp op = OCC_ADD; op <= OCC_MUL; ++op) {
        for (unsigned pattern = 0; pattern < 2; ++pattern) {
            for (unsigned backend = 0; backend <= (unsigned)(local.data != NULL); ++backend) {
                for (unsigned i = 0; i < TRIALS; ++i)
                    samples[i] = occu_trial(h, backend ? &local : &domain, op, !pattern, pattern != 0, &checksum);
                occr_write(w, op == OCC_ADD ? "add " : op == OCC_SUB ? "subtract " : "multiply ");
                occr_write(w, backend ? "lookup " : "native ");
                uint64_t median = measure(w, pattern ? "random throughput batch" : "repeated dependent batch", samples);
                if (median) report(w, "batch_ops_per_second ", UINT64_C(32768000000000) / median);
            }
        }
    }
    OccArena *arena = engine->work;
    size_t mark = arena->used;
    OccProgram program;
    const char *source = "((19*31+7)^5)/(19+2)";
    if (!occu_compile(arena, source, false, &program)) {
        size_t compiled = arena->used;
        for (unsigned workload = 0; workload < 5; ++workload) {
            bool valid = true;
            for (unsigned i = 0; i < TRIALS; ++i) {
                uint64_t start = h->clock_ns(h->context);
                for (unsigned n = 0; n < 256; ++n) {
                    OccInt out = {0};
                    uint64_t operand = 19 + (checksum & 1);
                    if (workload == 0) {
                        OccProgram transient;
                        valid = occu_compile(arena, source, false, &transient) == OCC_OK;
                        if (valid) checksum ^= transient.length;
                    } else if (workload == 1) {
                        valid = occu_run(arena, &program, occu_execute, engine, &out) == OCC_OK;
                    } else if (workload == 2) {
                        valid = occu_big(arena, OCC_POW, occu_u64(operand), occu_u64(100), &out) == OCC_OK;
                    } else if (workload == 3) {
                        valid = occu_execute(engine, OCC_POW, occu_u64(operand), occu_u64(100), &out) == OCC_OK;
                    } else {
                        valid = occu_direct(arena, &program, &out) == OCC_OK;
                    }
                    if (!valid) break;
                    checksum ^= occu_limb(out, 0);
                    arena->used = compiled;
                }
                samples[i] = h->clock_ns(h->context) - start;
                if (!valid) break;
            }
            static const char *const names[] = {"parse+encode batch", "VM batch", "wide power uncached batch", "configured engine wide power batch", "direct IR evaluation batch"};
            if (valid) (void)measure(w, names[workload], samples);
        }
    }
    if (engine->mode == OCC_HYBRID && engine->sets) {
        OccEngine isolated;
        size_t table_mark = permanent->used;
        if (!occu_engine_init(&isolated, arena, permanent, NULL, OCC_HYBRID,
                              OCC_INSTANT, 0, 4096) && isolated.sets) {
            size_t scratch = arena->used;
            for (unsigned trial = 0; trial < TRIALS; ++trial) {
                uint64_t total = 0;
                for (unsigned operation = 0; operation < 256; ++operation) {
                    occr_fill(isolated.entries, 0, isolated.cache_bytes);
                    OccInt value;
                    uint64_t start = h->clock_ns(h->context);
                    OccError error = occu_execute(&isolated, OCC_POW, occu_u64(19),
                                                  occu_u64(100), &value);
                    total += h->clock_ns(h->context) - start;
                    if (!error) checksum ^= occu_limb(value, 0);
                    arena->used = scratch;
                }
                samples[trial] = total;
            }
            (void)measure(w, "empty memoization cache batch", samples);
        }
        permanent->used = table_mark;
    }
    arena->used = mark;
    permanent->used = persistent_mark;
    multiply_benchmark(w, arena, &checksum);
    report(w, "benchmark_checksum ", checksum);
}

static bool evaluate(OccWriter *w, OccEngine *e, const Options *o, const char *source)
{
    OccArena *arena = e->work;
    if (e->packs) e->packs->last_path = NULL;
    size_t mark = arena->used;
    OccProgram program;
    OccInt value;
    /* Explicit backends execute operators even when all operands are literals. */
    OccError error = occu_compile(arena, source, e->mode == OCC_HYBRID && !o->benchmark, &program);
    if (!error) {
        if (o->ir) { occr_write(w, "IR\n"); occu_dump(w, &program, false); }
        if (o->bytecode) { occr_write(w, "Bytecode\n"); occu_dump(w, &program, true); }
        error = occu_run(arena, &program, occu_execute, e, &value);
    }
    if (!error) error = occu_format(arena, w, value);
    if (error) { occr_write(w, "error: "); occr_write(w, occu_error(error)); }
    occr_put(w, '\n');
    if (!error && o->pack.diagnostics) {
        bool lookup = e->mode != OCC_NATIVE && e->packs && e->packs->last_path;
        occr_write(w, lookup ? "[Backend] Lookup\n[Pack] " : "[Backend] Scalar or constant-folded\n");
        if (lookup) {
            static const char *const operations[] = {"ADD", "SUB", "MUL", "DIV"};
            occr_write(w, e->packs->last_path);
            occr_write(w, "\n[Operation] ");
            occr_write(w, operations[e->packs->last_op]);
            occr_write(w, e->packs->last_hit ? "\n[Window] Hit\n" : "\n[Window] Miss\n");
        }
    }
    arena->used = mark;
    return !error;
}

static bool pack_repl(OccWriter *w, OccEngine *e, const Options *o, const char *s)
{
    if (*s != ':' || !e->packs) return false;
    OapManager *m = e->packs;
    OccError error = OCC_OK;
    if (!occr_strcmp(s, ":packs")) oap_list(w, m);
    else if (!occr_strcmp(s, ":packstats")) oap_stats(w, m);
    else if (!occr_strcmp(s, ":memory")) report(w, "work_peak_bytes ", e->work->peak);
    else if (!occr_strcmp(s, ":benchmark")) {
        if (m->count) error = oap_benchmark_loaded(w, m);
        else if (w->host->clock_ns)
            report(w, "native_multiply_batch_ns ",
                   occu_trial(w->host, NULL, OCC_MUL, true, true, &(uint64_t){1}));
        else error = OCC_PACK_UNSUPPORTED;
    } else if (occr_length(s) >= 6 && !occr_compare(s, ":load ", 6)) {
        error = oap_load_path(m, o->pack.directory, s + 6);
        if (!error) e->strict_packs = true;
    } else if (occr_length(s) >= 8 && !occr_compare(s, ":unload ", 8)) {
        if (!oap_unload(m, s + 8)) error = OCC_PACK_IO;
    } else if (occr_length(s) >= 11 && !occr_compare(s, ":precision ", 11)) {
        uint64_t bits;
        if (!occr_unsigned(s + 11, 10, &bits) || bits >= 32) error = OCC_SYNTAX;
        else { m->precision = (unsigned)bits; e->strict_packs = true; }
    } else if (occr_length(s) >= 6 && !occr_compare(s, ":mode ", 6)) {
        s += 6;
        if (!occr_strcmp(s, "lookup")) { e->mode = OCC_LOOKUP; e->strict_packs = true; }
        else if (!occr_strcmp(s, "native")) e->mode = OCC_NATIVE;
        else if (!occr_strcmp(s, "hybrid")) e->mode = OCC_HYBRID;
        else error = OCC_SYNTAX;
    } else error = OCC_SYNTAX;
    if (error) {
        occr_write(w, "error: "); occr_write(w, occu_error(error)); occr_put(w, '\n');
    }
    return true;
}

static bool repl(const OccHost *h, OccWriter *w, OccEngine *e, const Options *o)
{
    char input[1024];
    char *line = occr_alloc(e->work, LINE_CAPACITY, 1);
    if (!line) { occr_write(w, "error: memory budget too small for REPL\n"); return false; }
    size_t length = 0;
    bool overflow = false;
    for (;;) {
        size_t count = h->read(h->context, input, sizeof input);
        if (count > sizeof input) return false;
        for (size_t i = 0; i <= count; ++i) {
            if (i == count && count) break;
            if (!count || input[i] == '\n') {
                if (overflow) occr_write(w, "error: input line too long\n");
                else if (length) {
                    line[length] = 0;
                    if (!occr_strcmp(line, "quit") || !occr_strcmp(line, "exit")) return true;
                    if (!pack_repl(w, e, o, line)) (void)evaluate(w, e, o, line);
                }
                occr_flush(w);
                length = 0;
                overflow = false;
            } else if (!input[i] || length + 1 == LINE_CAPACITY) overflow = true;
            else if (!overflow) line[length++] = input[i];
        }
        if (!count || w->failed) return !w->failed;
    }
}

int occu_cli(const OccHost *host, int argc, char **argv)
{
    OccWriter w = {.host = host};
    Options o;
    if ((argc == 2 && !occr_strcmp(argv[1], "--help")) || !options(argc, argv, &o)) {
        occr_write(&w, "usage: occu [--mode native|lookup|hybrid] [--startup instant|balanced|aggressive]\n"
                       "            [--table-bits 4|8|12|16] [--table-cache PATH] [--memory-budget SIZE] [--dump-ir]\n"
                       "            [--startup-ms N] [--cache-budget SIZE] [--dump-bytecode] [--stats] [--benchmark] [--repl] [EXPRESSION]\n"
                       "       occu --generate-pack|--estimate-pack --bits N [--operator OP] [--encoding dense|packed|triangular|chunk|block]\n"
                       "       occu --list-packs | --inspect-pack PATH | --verify-pack PATH | --benchmark-pack PATH\n"
                       "       occu [--load-pack PATH] [--precision N] [--pack-directory PATH] [--pack-memory-budget SIZE]\n");
        occr_flush(&w);
        return argc == 2 && !occr_strcmp(argv[1], "--help") ? 0 : 2;
    }
    if (o.table_path && (!host->open_storage || o.mode == OCC_NATIVE)) {
        occr_write(&w, "error: table persistence requires a storage adapter and lookup or hybrid mode\n");
        occr_flush(&w);
        return 2;
    }
    if (o.table_path && o.profile == OCC_INSTANT && o.mode == OCC_HYBRID && !o.bits)
        o.bits = 4;
    size_t work_bytes = o.memory / 4;
    size_t permanent_bytes = o.memory - work_bytes;
    unsigned char *memory = host->reserve(host->context, o.memory);
    if (!memory) { occr_write(&w, "error: cannot reserve memory\n"); occr_flush(&w); return 1; }
    OccArena work = {.data = memory, .capacity = work_bytes};
    OccArena permanent = {.data = memory + work_bytes, .capacity = permanent_bytes};
    size_t cache = permanent_bytes / 8;
    if (cache > 1024 * 1024) cache = 1024 * 1024;
    if (o.cache_explicit) cache = o.cache_budget < permanent_bytes ? o.cache_budget : permanent_bytes;
    OapManager manager = {.files = occu_files(), .scratch = &work, .host = host,
                          .precision = o.pack.precision, .budget = o.pack.budget, .fifo = o.pack.fifo, .prefetch = o.pack.prefetch};
    manager.slots = occr_alloc(&permanent, sizeof(OapSlot) * OAP_SLOTS, _Alignof(OapSlot));
    if (manager.slots) {
        if (o.pack.budget >= 4096) manager.buffer = occr_alloc(&permanent, 4096, 1);
        if (!o.pack.input && !o.pack.load_count && (o.pack.action == OAP_LIST || o.mode != OCC_NATIVE))
            oap_discover(&manager, o.pack.directory);
    }
    OccError pack_error = OCC_OK;
    if (o.pack.action != OAP_NONE) {
        pack_error = manager.slots ? oap_command(&w, &manager, &o.pack) : OCC_MEMORY;
    } else if (o.pack.load_count) {
        if (!manager.slots) pack_error = OCC_MEMORY;
        for (unsigned i = 0; i < o.pack.load_count && !pack_error; ++i)
            pack_error = oap_load_path(&manager, o.pack.directory, o.pack.loads[i]);
    }
    if (pack_error || o.pack.action != OAP_NONE) {
        if (pack_error) { occr_write(&w, "error: "); occr_write(&w, occu_error(pack_error)); occr_put(&w, '\n'); }
        occr_flush(&w);
        oap_clear(&manager);
        host->release(host->context, memory, o.memory);
        return pack_error || w.failed ? 1 : 0;
    }
    bool strict = o.pack.precision || o.pack.load_count ||
                  (o.mode == OCC_LOOKUP && !o.bits && !o.table_path);
    OccEngine engine;
    OccMode init_mode = strict && o.mode == OCC_LOOKUP ? OCC_NATIVE : o.mode;
    OccError error = occu_engine_configure(&engine, &work, &permanent, host, init_mode, o.profile, o.bits, cache, o.table_path, o.startup_ns);
    engine.mode = o.mode;
    engine.packs = manager.slots ? &manager : NULL;
    engine.strict_packs = strict;
    if (!error && strict && o.mode == OCC_LOOKUP && !manager.slots) error = OCC_MEMORY;
    bool success = !error;
    if (error) { occr_write(&w, "error: "); occr_write(&w, occu_error(error)); occr_put(&w, '\n'); }
    else {
        if (o.expression) success = evaluate(&w, &engine, &o, o.expression);
        if (o.benchmark) benchmark(&w, &engine, &permanent);
        if (o.repl || argc == 1) success = repl(host, &w, &engine, &o) && success;
        if (o.stats || o.benchmark) {
            stats(&w, &engine, &permanent);
            if (manager.count) oap_stats(&w, &manager);
            if (host->cpu_features) report(&w, "cpu_feature_mask ", host->cpu_features(host->context));
        }
    }
    occr_flush(&w);
    oap_clear(&manager);
    host->release(host->context, memory, o.memory);
    return success && !w.failed ? 0 : 1;
}
