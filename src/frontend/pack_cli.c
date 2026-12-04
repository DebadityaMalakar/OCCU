#include "occu/pack.h"

static bool equal(const char *a, const char *b) { return !occr_strcmp(a, b); }

static int operation(const char *s)
{
    if (equal(s, "add")) return 0;
    if (equal(s, "sub")) return 1;
    if (equal(s, "mul")) return 2;
    if (equal(s, "div")) return 3;
    if (equal(s, "all")) return 4;
    return -1;
}

static bool number(const char *s, size_t *out)
{
    size_t n = 0;
    bool digits = false;
    while (*s >= '0' && *s <= '9') {
        unsigned d = (unsigned)(*s++ - '0');
        if (n > (SIZE_MAX - d) / 10) return false;
        n = n * 10 + d;
        digits = true;
    }
    size_t mult = 1;
    if (*s == 'k' || *s == 'K') { mult = 1024; ++s; }
    else if (*s == 'm' || *s == 'M') { mult = 1024 * 1024; ++s; }
    else if (*s == 'g' || *s == 'G') { mult = (size_t)1024 * 1024 * 1024; ++s; }
    if (!digits || *s || n > SIZE_MAX / mult) return false;
    *out = n * mult;
    return true;
}

bool oap_option(OapOptions *o, const char *arg, const char *value, bool *consumed)
{
    *consumed = false;
    if (equal(arg, "--generate-pack")) o->action = OAP_GENERATE;
    else if (equal(arg, "--estimate-pack")) o->action = OAP_ESTIMATE;
    else if (equal(arg, "--list-packs")) o->action = OAP_LIST;
    else if (equal(arg, "--yes")) o->yes = true;
    else if (equal(arg, "--recover")) o->recover = true;
    else if (equal(arg, "--pack-prefetch")) o->prefetch = true;
    else if (equal(arg, "--signed")) o->header.signed_values = true;
    else if (equal(arg, "--unsigned")) o->header.signed_values = false;
    else if (equal(arg, "--diagnostics")) o->diagnostics = true;
    else {
        if (!value) return false;
        *consumed = true;
        if (equal(arg, "--inspect-pack")) { o->action = OAP_INSPECT; o->input = value; }
        else if (equal(arg, "--verify-pack")) { o->action = OAP_VERIFY; o->input = value; }
        else if (equal(arg, "--benchmark-pack")) { o->action = OAP_BENCHMARK; o->input = value; }
        else if (equal(arg, "--load-pack")) {
            if (o->load_count == OAP_SLOTS) return false;
            o->loads[o->load_count++] = value;
        }
        else if (equal(arg, "--pack-directory")) o->directory = value;
        else if (equal(arg, "--output")) o->output = value;
        else if (equal(arg, "--pack-eviction")) {
            if (equal(value, "fifo")) o->fifo = true;
            else if (equal(value, "lru")) o->fifo = false;
            else return false;
        } else if (equal(arg, "--pack-memory-budget")) return number(value, &o->budget);
        else if (equal(arg, "--bits") || equal(arg, "--precision")) {
            uint64_t n;
            if (!occr_unsigned(value, 10, &n) || !n || n >= 32) return false;
            if (equal(arg, "--bits")) o->header.width = (unsigned)n;
            else o->precision = (unsigned)n;
        } else if (equal(arg, "--operator")) {
            int op = operation(value);
            if (op < 0) return false;
            o->header.mask = op == 4 ? 15u : 1u << (unsigned)op;
        } else if (equal(arg, "--encoding")) {
            if (equal(value, "dense")) o->header.encoding = OAP_DENSE;
            else if (equal(value, "packed")) o->header.encoding = OAP_PACKED;
            else if (equal(value, "triangular")) o->header.encoding = OAP_TRIANGULAR;
            else if (equal(value, "chunk")) o->header.encoding = OAP_CHUNK;
            else if (equal(value, "block")) o->header.encoding = OAP_BLOCK;
            else return false;
        } else if (equal(arg, "--result")) {
            if (equal(value, "exact")) o->header.wrapping = false;
            else if (equal(value, "wrap")) o->header.wrapping = true;
            else return false;
        } else return false;
    }
    return true;
}

static void line(OccWriter *w, const char *label, uint64_t number_value)
{
    occr_write(w, label);
    occr_u64(w, number_value);
    occr_put(w, '\n');
}

static void describe(OccWriter *w, const OapHeader *h)
{
    static const char *const names[] = {"dense", "packed", "triangular", "chunk", "block"};
    static const char *const ops[] = {"add", "sub", "mul", "div"};
    line(w, "operand_bits ", h->width);
    line(w, "file_bytes ", h->size);
    occr_write(w, "encoding "); occr_write(w, names[h->encoding]); occr_put(w, '\n');
    occr_write(w, h->signed_values ? "signed\n" : "unsigned\n");
    occr_write(w, h->wrapping ? "wrapping\n" : "exact\n");
    for (unsigned i = 0; i < 4; ++i) if (h->mask & (1u << i)) {
        occr_write(w, ops[i]);
        occr_write(w, " entries="); occr_u64(w, h->tables[i].entries);
        occr_write(w, " result_bits="); occr_u64(w, h->tables[i].bits);
        occr_write(w, " offset="); occr_u64(w, h->tables[i].offset);
        line(w, " bytes=", h->tables[i].length);
    }
}

void oap_list(OccWriter *w, const OapManager *m)
{
    for (unsigned i = 0; i < m->count; ++i) {
        const OapSlot *s = m->slots + i;
        occr_write(w, s->path);
        occr_write(w, " bits="); occr_u64(w, s->header.width);
        occr_write(w, " mask="); occr_u64(w, s->header.mask);
        occr_write(w, s->invalid ? " invalid\n" : s->verified ? " verified\n" : " metadata\n");
    }
}

void oap_stats(OccWriter *w, const OapManager *m)
{
    line(w, "pack_count ", m->count);
    size_t virtual_bytes = 0, buffered = 0, resident = 0;
    bool measured = false;
    for (unsigned i = 0; i < m->count; ++i) {
        if (m->slots[i].mapping) {
            const OapSlot *s = m->slots + i;
            virtual_bytes += s->charge;
            if (s->file.resident) {
                measured = true;
                resident += s->file.resident(s->file.context, s->view, s->length);
            }
        }
        else buffered += m->slots[i].length;
    }
    line(w, "pack_virtual_bytes ", virtual_bytes);
    if (measured) line(w, "pack_resident_mapping_bytes ", resident);
    line(w, "pack_cached_buffer_bytes ", buffered);
    line(w, "pack_budget_bytes ", m->budget);
    line(w, "pack_lookups ", m->lookups);
    line(w, "pack_window_hits ", m->hits);
    line(w, "pack_window_misses ", m->misses);
    line(w, "pack_mappings ", m->maps);
    line(w, "pack_evictions ", m->evictions);
    line(w, "pack_mapping_ns ", m->map_ns);
    line(w, "pack_verification_ns ", m->verify_ns);
}

static bool join(char *out, const char *dir, const char *name)
{
    size_t length = occr_length(dir), tail = occr_length(name);
    if (!*dir || length >= OAP_PATH - 1 || tail >= OAP_PATH - length - 1) return false;
    occr_copy(out, dir, length);
    out[length++] = '/';
    occr_copy(out + length, name, tail + 1);
    return true;
}

OccError oap_load_path(OapManager *m, const char *dir, const char *path)
{
    OccError error = oap_register(m, path);
    char full[OAP_PATH];
    if (error == OCC_PACK_IO && join(full, dir, path)) error = oap_register(m, full);
    return error;
}

static uint64_t now(OccWriter *w)
{
    return w->host->clock_ns ? w->host->clock_ns(w->host->context) : 0;
}

static OccError generate(OccWriter *w, OapManager *m, OapOptions *o, void *buffer, size_t capacity)
{
    char path[OAP_PATH], directory[OAP_PATH], temp[OAP_PATH];
    if (!o->yes && o->header.size > UINT64_C(256) * 1024 * 1024) {
        line(w, "estimated_file_bytes ", o->header.size);
        occr_write(w, "Generation exceeds 256 MiB. Rerun with --yes to confirm.\n");
        return OCC_LIMIT;
    }
    if (!m->files || !m->files->open || !m->files->replace || !m->files->remove)
        return OCC_PACK_IO;
    if (o->output) {
        if (occr_strcopy(path, sizeof path, o->output) >= sizeof path) return OCC_LIMIT;
    } else {
        char name[12];
        unsigned width = o->header.width, pos = 0;
        if (width >= 10) name[pos++] = (char)('0' + width / 10);
        name[pos++] = (char)('0' + width % 10);
        occr_copy(name + pos, "bit.bin", 8);
        if (!m->files->directory || !m->files->directory(o->directory)) return OCC_PACK_IO;
        if (o->header.mask == 15) {
            if (!join(path, o->directory, name)) return OCC_LIMIT;
        } else {
            name[pos + 3] = 0;
            if (!join(directory, o->directory, name) || !m->files->directory(directory)) return OCC_PACK_IO;
            const char *op = o->header.mask == 1 ? "add.bin" : o->header.mask == 2 ? "sub.bin" :
                             o->header.mask == 4 ? "mul.bin" : "div.bin";
            if (!join(path, directory, op)) return OCC_LIMIT;
        }
    }
    size_t n = occr_length(path);
    if (n + 6 > sizeof temp) return OCC_LIMIT;
    occr_copy(temp, path, n);
    occr_copy(temp + n, ".part", 6);
    OccFile f;
    if (o->recover && m->files->open(temp, false, &f)) {
        OapHeader staged;
        OccError valid = oap_header(&f, &staged);
        if (!valid && (staged.width != o->header.width || staged.mask != o->header.mask ||
            staged.encoding != o->header.encoding || staged.wrapping != o->header.wrapping ||
            staged.signed_values != o->header.signed_values)) {
            if (f.close) f.close(f.context);
            return OCC_PACK_INVALID;
        }
        if (!valid) valid = oap_verify(&f, &staged, buffer, capacity);
        if (f.close) f.close(f.context);
        if (!valid) {
            if (!m->files->replace(temp, path)) return OCC_PACK_IO;
            occr_write(w, "Recovered verified staged pack ");
            occr_write(w, path); occr_put(w, '\n');
            return OCC_OK;
        }
        m->files->remove(temp);
    }
    if (!m->files->open(temp, true, &f)) {
        occr_write(w, "Cannot create staging file. Use --recover for a leftover .part after the previous generator has stopped.\n");
        return OCC_PACK_IO;
    }
    uint64_t start = now(w);
    OccError error = oap_generate(&f, &o->header, buffer, capacity, w);
    if (f.close) f.close(f.context);
    if (!error && m->files->open(temp, false, &f)) {
        OapHeader check;
        error = oap_header(&f, &check);
        if (!error) error = oap_verify(&f, &check, buffer, capacity);
        if (f.close) f.close(f.context);
    } else if (!error) error = OCC_PACK_IO;
    if (!error && !m->files->replace(temp, path)) error = OCC_PACK_IO;
    if (error) m->files->remove(temp);
    else {
        line(w, "pack_generation_and_verification_ns ", now(w) - start);
        occr_write(w, path); occr_put(w, '\n');
    }
    return error;
}

static OccError benchmark(OccWriter *w, OapManager *m, const OapHeader *h)
{
    if (!w->host->clock_ns) return OCC_PACK_UNSUPPORTED;
    uint64_t mask = (UINT64_C(1) << h->width) - 1, check = 1;
    uint64_t minor, major;
    bool fault_counts = m->files->faults && m->files->faults(&minor, &major);
    static const char *const operations[] = {"ADD", "SUB", "MUL", "DIV"};
    for (unsigned op = 0; op < 4; ++op) if (h->mask & (1u << op)) {
        occr_write(w, operations[op]); occr_put(w, '\n');
        oap_reset_windows(m);
        uint64_t start = now(w);
        OccInt out;
        OccInt unit = occu_u64(1);
        unit.negative = h->signed_values && h->width == 1;
        OccError error = oap_execute(m, (OccOp)(OCC_ADD + op), occu_u64(0), unit, &out);
        if (error) return error;
        line(w, "cold_window_first_lookup_ns ", now(w) - start);
        start = now(w);
        for (unsigned i = 0; i < 4096; ++i) {
            OccInt a = occu_u64(i & 1u);
            if (unit.negative) a.negative = a.small != 0;
            error = oap_execute(m, (OccOp)(OCC_ADD + op), a, unit, &out);
            if (error) return error;
            check ^= out.small;
        }
        line(w, "warm_window_batch_ns ", now(w) - start);
        for (unsigned random = 0; random < 2; ++random) for (unsigned pack = 0; pack < 2; ++pack) {
            uint64_t state = UINT64_C(0x4f415000) + op;
            uint64_t elapsed = now(w);
            for (unsigned i = 0; i < 8192; ++i) {
                state = state * UINT64_C(6364136223846793005) + 1;
                uint64_t x = (random ? state >> 32 : i) & mask;
                uint64_t y = (random ? state >> 9 : 1) & mask;
                if (op == 3 && !y) y = 1;
                if (h->signed_values) { x &= mask >> 1; y &= mask >> 1; if (!y && op == 3) y = 1; }
                OccInt a = occu_u64(x), b = occu_u64(y);
                if (unit.negative && b.small) b.negative = true;
                error = pack ? oap_execute(m, (OccOp)(OCC_ADD + op), a, b, &out) :
                               occu_native((OccOp)(OCC_ADD + op), a, b, &out);
                if (error) return error;
                check ^= out.small;
            }
            elapsed = now(w) - elapsed;
            occr_write(w, pack ? "pack " : "native ");
            occr_write(w, random ? "random " : "sequential ");
            line(w, "batch_ns ", elapsed);
        }
    }
    for (unsigned op = 0; op < 4; ++op) if (h->mask & (1u << op)) {
        OccInt a = occu_u64(0), b = occu_u64(1), out;
        b.negative = h->signed_values && h->width == 1;
        uint64_t start = now(w);
        for (unsigned i = 0; i < 8192; ++i) {
            OccError error = (i & 1) ? oap_execute(m, (OccOp)(OCC_ADD + op), a, b, &out)
                                    : occu_native((OccOp)(OCC_ADD + op), a, b, &out);
            if (error) return error;
            check ^= out.small;
        }
        occr_write(w, operations[op]);
        line(w, " alternating_backend_batch_ns ", now(w) - start);
    }
    line(w, "checksum ", check);
    uint64_t after_minor, after_major;
    if (fault_counts && m->files->faults(&after_minor, &after_major)) {
        line(w, "process_minor_fault_delta ", after_minor - minor);
        line(w, "process_major_fault_delta ", after_major - major);
    }
    oap_stats(w, m);
    return OCC_OK;
}

OccError oap_benchmark_loaded(OccWriter *w, const OapManager *m)
{
    const char *path = m->last_path;
    if (!path && m->count) path = m->slots[0].path;
    if (!path) return OCC_PACK_UNSUPPORTED;
    OapSlot slot;
    OapManager isolated = {.slots = &slot, .files = m->files, .scratch = m->scratch,
                           .host = m->host, .budget = m->budget, .prefetch = m->prefetch};
    OccError error = oap_register(&isolated, path);
    if (!error) {
        isolated.precision = slot.header.width;
        error = benchmark(w, &isolated, &slot.header);
    }
    oap_clear(&isolated);
    return error;
}

OccError oap_command(OccWriter *w, OapManager *m, OapOptions *o)
{
    if (o->action == OAP_LIST) { oap_list(w, m); return OCC_OK; }
    if (o->action == OAP_ESTIMATE || o->action == OAP_GENERATE) {
        OccError error = oap_layout(&o->header);
        if (error) return error;
        describe(w, &o->header);
        if (o->action == OAP_ESTIMATE) return OCC_OK;
    }
    size_t mark = m->scratch->used;
    size_t capacity = o->budget > 65536 ? 65536 : o->budget;
    if (o->action == OAP_INSPECT || o->action == OAP_BENCHMARK) capacity = 0;
    if (!capacity && (o->action == OAP_GENERATE || o->action == OAP_VERIFY)) return OCC_MEMORY;
    void *buffer = capacity ? occr_alloc(m->scratch, capacity, 1) : NULL;
    if (capacity && !buffer) return OCC_MEMORY;
    OccError error;
    if (o->action == OAP_GENERATE) error = generate(w, m, o, buffer, capacity);
    else if (o->action == OAP_BENCHMARK) {
        oap_clear(m);
        error = oap_load_path(m, o->directory, o->input);
        if (!error) {
            m->precision = m->slots[0].header.width;
            error = benchmark(w, m, &m->slots[0].header);
        }
    } else {
        OccFile f;
        error = OCC_PACK_IO;
        if (m->files && m->files->open && m->files->open(o->input, false, &f)) {
            OapHeader h;
            error = oap_header(&f, &h);
            if (!error) {
                describe(w, &h);
                if (o->action == OAP_VERIFY) {
                    error = oap_verify(&f, &h, buffer, capacity);
                    if (!error) occr_write(w, "checksum verified\n");
                }
            }
            if (f.close) f.close(f.context);
        }
    }
    m->scratch->used = mark;
    return error;
}
