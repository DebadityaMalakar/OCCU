#include "occu/pack.h"

_Static_assert(OCC_CALIBRATION_MARGIN >= 0 && OCC_CALIBRATION_MARGIN <= 100, "invalid calibration margin");

enum { WAYS = 4, CACHE_LIMBS = 48 };

typedef struct {
    uint32_t limbs[CACHE_LIMBS];
    uint8_t count;
    bool negative;
} SavedInt;

struct OccCacheEntry {
    uint64_t hash, stamp;
    SavedInt a, b, result;
    OccOp op;
    unsigned seen;
    bool ready;
};

static OccInt borrow(const SavedInt *v)
{
    if (v->count > 2) return (OccInt){0, v->limbs, v->count, v->negative};
    OccInt out = occu_u64(v->count ? v->limbs[0] : 0);
    if (v->count == 2) out.small |= (uint64_t)v->limbs[1] << 32;
    out.negative = v->negative;
    return out;
}

static void save(SavedInt *dest, OccInt value)
{
    dest->count = (uint8_t)occu_limbs(value);
    dest->negative = value.negative;
    for (size_t i = 0; i < dest->count; ++i) dest->limbs[i] = occu_limb(value, i);
}

static uint64_t hash_value(uint64_t hash, OccInt v)
{
    size_t n = occu_limbs(v);
    hash = (hash ^ (n * 2 + v.negative)) * UINT64_C(1099511628211);
    for (size_t i = 0; i < n; ++i)
        hash = (hash ^ occu_limb(v, i)) * UINT64_C(1099511628211);
    return hash;
}

static int order(OccInt a, OccInt b)
{
    if (a.negative != b.negative) return a.negative ? -1 : 1;
    size_t n = occu_limbs(a), m = occu_limbs(b);
    if (n != m) return n < m ? -1 : 1;
    while (n) {
        --n;
        uint32_t x = occu_limb(a, n), y = occu_limb(b, n);
        if (x != y) return x < y ? -1 : 1;
    }
    return 0;
}

static bool candidate(OccOp op, OccInt a, OccInt b)
{
    size_t n = occu_limbs(a), m = occu_limbs(b);
    if (n > CACHE_LIMBS || m > CACHE_LIMBS) return false;
    if (op == OCC_FACT) return !a.count && !a.negative && a.small >= 40 && a.small <= 205;
    if (op == OCC_POW) return n && (a.count || a.small > 1) && !b.negative &&
                             !b.count && b.small >= 32;
    if (op == OCC_MUL) return n >= 8 && m >= 8;
    return (op == OCC_DIV || op == OCC_MOD) && n >= 6 && m >= 2;
}

static OccError calculate(OccEngine *e, OccOp op, OccInt a, OccInt b, OccInt *out)
{
    if (e->strict_packs && e->mode == OCC_LOOKUP && e->packs && op != OCC_NEG)
        return oap_execute(e->packs, op, a, b, out);
    if (e->mode == OCC_HYBRID && oap_hybrid(e->packs, op, a, b, out)) return OCC_OK;
    if (e->table.data && (e->mode == OCC_LOOKUP ||
        (e->mode == OCC_HYBRID && op >= OCC_ADD && op <= OCC_MUL &&
         (!a.count && !b.count) &&
         (((a.small | b.small) <= 15 ? e->lookup_small_mask : e->lookup_mask) & (1u << op)) &&
         (a.small >> e->table.bits) == 0 && (b.small >> e->table.bits) == 0))) {
        OccError error = occu_lookup(&e->table, op, a, b, out);
        if (error != OCC_OVERFLOW) return error;
    }
    return occu_big(e->work, op, a, b, out);
}

OccError occu_execute(void *context, OccOp op, OccInt a, OccInt b, OccInt *out)
{
    OccEngine *e = context;
    if (e->mode != OCC_HYBRID || !e->sets || !candidate(op, a, b))
        return calculate(e, op, a, b, out);
    if (op == OCC_MUL && order(a, b) > 0) { OccInt tmp = a; a = b; b = tmp; }
    uint64_t hash = hash_value(hash_value((uint64_t)op, a), b);
    OccCacheEntry *set = e->entries + (hash % e->sets) * WAYS;
    OccCacheEntry *entry = NULL, *victim = set;
    ++e->tick;
    for (unsigned i = 0; i < WAYS; ++i) {
        OccCacheEntry *current = set + i;
        if (current->seen && current->hash == hash && current->op == op &&
            occu_equal(borrow(&current->a), a) && occu_equal(borrow(&current->b), b)) {
            entry = current;
            break;
        }
        if (current->stamp < victim->stamp) victim = current;
    }
    if (entry && entry->ready) {
        OccInt result = borrow(&entry->result);
        if (result.count) {
            uint32_t *dest = occr_alloc(e->work, result.count * sizeof *dest, _Alignof(uint32_t));
            if (!dest) return OCC_MEMORY;
            occr_copy(dest, result.limbs, result.count * sizeof *dest);
            result.limbs = dest;
        }
        entry->stamp = e->tick;
        ++e->hits;
        *out = result;
        return OCC_OK;
    }
    ++e->misses;
    OccError error = calculate(e, op, a, b, out);
    if (error || occu_limbs(*out) > CACHE_LIMBS) return error;
    if (!entry) {
        entry = victim;
        if (entry->seen) ++e->evictions;
        entry->hash = hash;
        entry->op = op;
        save(&entry->a, a);
        save(&entry->b, b);
        entry->seen = 1;
        entry->ready = false;
    } else {
        ++entry->seen;
        save(&entry->result, *out);
        entry->ready = true;
    }
    entry->stamp = e->tick;
    return OCC_OK;
}

static uint64_t trial(const OccHost *host, const OccTable *table, OccOp op,
                      bool dependent, bool random, uint64_t *checksum, unsigned bits)
{
    uint64_t mask = (UINT64_C(1) << bits) - 1;
    uint64_t state = *checksum | 1, accum[4] = {1, 2, 3, 4};
    uint64_t start = host->clock_ns(host->context);
    for (unsigned i = 0; i < 32768; ++i) {
        unsigned lane = dependent ? 0 : i & 3;
        state = state * UINT64_C(6364136223846793005) + 1;
        OccInt a = occu_u64(accum[lane] & mask);
        OccInt b = occu_u64(random ? (state >> 32) & mask : 13);
        OccInt out;
        OccError error = table && table->data ? occu_lookup(table, op, a, b, &out)
                               : occu_native(op, a, b, &out);
        accum[lane] = error ? state : out.small + 1;
    }
    uint64_t end = host->clock_ns(host->context);
    uint64_t elapsed = end >= start ? end - start : 0;
    *checksum = accum[0] ^ accum[1] ^ accum[2] ^ accum[3] ^ state;
    return elapsed;
}

uint64_t occu_trial(const OccHost *host, const OccTable *table, OccOp op,
                    bool dependent, bool random, uint64_t *checksum)
{
    if (!host || !host->clock_ns || !checksum || (table && table->bits >= 64)) return 0;
    return trial(host, table, op, dependent, random, checksum, table ? table->bits : 8);
}

static bool calibrate(OccEngine *e, const OccHost *host, OccOp op, unsigned bits, uint64_t deadline)
{
    for (unsigned i = 0; i < 5; ++i) {
        if (host->clock_ns(host->context) >= deadline) return false;
        uint64_t a = i + 1, b = a, native, lookup;
        if (i % 2) {
            lookup = trial(host, &e->table, op, false, true, &b, bits);
            native = trial(host, NULL, op, false, true, &a, bits);
        } else {
            native = trial(host, NULL, op, true, i != 0, &a, bits);
            lookup = trial(host, &e->table, op, true, i != 0, &b, bits);
        }
        ++e->calibration_trials;
        uint64_t margin = (native / 100) * OCC_CALIBRATION_MARGIN +
                          ((native % 100) * OCC_CALIBRATION_MARGIN) / 100;
        if (!native || !lookup || a != b || lookup >= native - margin) return false;
    }
    return true;
}

OccError occu_engine_configure(OccEngine *e, OccArena *work, OccArena *permanent,
                               const OccHost *host, OccMode mode, OccProfile profile,
                               unsigned bits, size_t cache_budget, const char *path, uint64_t time_ns)
{
    if (!e || !work || !permanent || mode < OCC_NATIVE || mode > OCC_HYBRID ||
        profile < OCC_INSTANT || profile > OCC_AGGRESSIVE || permanent->used > permanent->capacity)
        return OCC_ARGUMENT;
    *e = (OccEngine){.work = work, .mode = mode};
    bool timed = host && host->clock_ns;
    uint64_t start = timed ? host->clock_ns(host->context) : 0;
    uint64_t deadline = UINT64_MAX;
    if (mode == OCC_LOOKUP || (mode == OCC_HYBRID && (bits || profile != OCC_INSTANT))) {
        uint64_t allowance = profile == OCC_AGGRESSIVE ? UINT64_C(60000000000) :
                             profile == OCC_BALANCED ? UINT64_C(1000000000) : UINT64_C(200000000);
        if (time_ns && time_ns < allowance) allowance = time_ns;
        unsigned chosen = bits ? bits : profile == OCC_AGGRESSIVE ? 8 : 4;
        size_t budget = permanent->capacity - permanent->used;
        if (mode == OCC_HYBRID && budget > cache_budget) budget -= cache_budget;
        deadline = start > UINT64_MAX - allowance ? UINT64_MAX : start + allowance;
        OccError error = OCC_SYNTAX;
        OccHost stream;
        if (path && host && host->open_storage &&
            host->open_storage(host->context, path, false, &stream)) {
            error = occu_table_load(permanent, &e->table, chosen, budget, &stream);
            if (stream.close_storage) stream.close_storage(stream.context);
        }
        e->table_loaded = !error;
        if (error) {
            error = occu_table_timed(permanent, &e->table, chosen, budget, host, deadline);
            if (!error && path && host && host->open_storage &&
                host->open_storage(host->context, path, true, &stream)) {
                (void)occu_table_save(&e->table, &stream);
                if (stream.close_storage) stream.close_storage(stream.context);
            }
        }
        if (error && (mode == OCC_LOOKUP || bits)) return error;
        if (timed) e->table_ns = host->clock_ns(host->context) - start;
    }
    if (mode == OCC_HYBRID) {
        e->sets = cache_budget / (WAYS * sizeof *e->entries);
        if (e->sets) {
            e->cache_bytes = e->sets * WAYS * sizeof *e->entries;
            e->entries = occr_alloc(permanent, e->cache_bytes, _Alignof(OccCacheEntry));
            if (e->entries) occr_fill(e->entries, 0, e->cache_bytes);
            else e->sets = e->cache_bytes = 0;
        }
        if (timed && e->table.data) {
            for (OccOp op = OCC_ADD; op <= OCC_MUL && host->clock_ns(host->context) < deadline; ++op) {
                if (calibrate(e, host, op, 4, deadline)) e->lookup_small_mask |= 1u << op;
                if (e->table.bits > 4 && calibrate(e, host, op, e->table.bits, deadline))
                    e->lookup_mask |= 1u << op;
            }
        }
    }
    if (timed) e->startup_ns = host->clock_ns(host->context) - start;
    return OCC_OK;
}

OccError occu_engine_init(OccEngine *e, OccArena *work, OccArena *permanent,
                          const OccHost *host, OccMode mode, OccProfile profile,
                          unsigned bits, size_t cache_budget)
{
    return occu_engine_configure(e, work, permanent, host, mode, profile, bits, cache_budget, NULL, 0);
}
