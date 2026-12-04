#include "occu/pack.h"

enum { WINDOW = 65536, BUFFER = 4096 };

static void drop(OapManager *m, OapSlot *s)
{
    if (!s->view) return;
    if (s->mapping) s->file.unmap(s->file.context, s->mapping, s->length);
    m->mapped -= s->charge;
    s->view = NULL;
    s->mapping = NULL;
    s->length = s->charge = 0;
}

static void close_slot(OapManager *m, OapSlot *s)
{
    drop(m, s);
    if (s->opened && s->file.close) s->file.close(s->file.context);
    s->opened = false;
    s->verified = false;
}

OccError oap_register(OapManager *m, const char *path)
{
    if (!m->files || !m->files->open) return OCC_PACK_IO;
    if (occr_length(path) >= OAP_PATH || !*path) return OCC_LIMIT;
    for (unsigned i = 0; i < m->count; ++i)
        if (!occr_strcmp(m->slots[i].path, path)) return OCC_OK;
    if (m->count == OAP_SLOTS) return OCC_LIMIT;
    OccFile f;
    if (!m->files->open(path, false, &f)) return OCC_PACK_IO;
    OapHeader h;
    OccError error = oap_header(&f, &h);
    if (f.close) f.close(f.context);
    if (error) return error;
    OapSlot *s = m->slots + m->count++;
    *s = (OapSlot){.header = h};
    occr_strcopy(s->path, sizeof s->path, path);
    return OCC_OK;
}

static const char *basename(const char *p)
{
    const char *base = p;
    for (; *p; ++p) if (*p == '/' || *p == '\\') base = p + 1;
    return base;
}

bool oap_unload(OapManager *m, const char *path)
{
    for (unsigned i = 0; i < m->count; ++i) {
        OapSlot *s = m->slots + i;
        if (!occr_strcmp(s->path, path) || !occr_strcmp(basename(s->path), path)) {
            m->last_path = NULL;
            close_slot(m, s);
            m->slots[i] = m->slots[--m->count];
            return true;
        }
    }
    return false;
}

void oap_reset_windows(OapManager *m)
{
    for (unsigned i = 0; i < m->count; ++i) drop(m, m->slots + i);
}

void oap_clear(OapManager *m)
{
    for (unsigned i = 0; i < m->count; ++i) close_slot(m, m->slots + i);
    m->count = 0;
    m->last_path = NULL;
}

typedef struct {
    OapManager *m;
    const char *directory;
    bool recurse;
} Scan;

static bool discover(void *context, const char *name)
{
    Scan *scan = context;
    size_t dir = occr_length(scan->directory), n = occr_length(name);
    if (!n || name[0] == '.' || dir + n + 2 > OAP_PATH) return true;
    char path[OAP_PATH];
    occr_copy(path, scan->directory, dir);
    path[dir++] = '/';
    occr_copy(path + dir, name, n + 1);
    if (n >= 4 && !occr_strcmp(name + n - 4, ".bin")) (void)oap_register(scan->m, path);
    else if (scan->recurse && n > 3 && !occr_strcmp(name + n - 3, "bit")) {
        Scan nested = {scan->m, path, false};
        (void)scan->m->files->scan(path, discover, &nested);
    }
    return scan->m->count < OAP_SLOTS;
}

void oap_discover(OapManager *m, const char *path)
{
    if (!m->files || !m->files->scan) return;
    Scan scan = {m, path, true};
    (void)m->files->scan(path, discover, &scan);
}

static bool read_bytes(const OccFile *file, uint64_t offset, unsigned char *data, size_t n)
{
    while (n) {
        size_t got = file->read_at(file->context, offset, data, n);
        if (!got || got > n) return false;
        data += got;
        offset += got;
        n -= got;
    }
    return true;
}

static uint64_t clock_ns(OapManager *m)
{
    return m->host && m->host->clock_ns ? m->host->clock_ns(m->host->context) : 0;
}

static OccError prepare(OapManager *m, OapSlot *s)
{
    if (s->invalid) return OCC_PACK_INVALID;
    if (s->verified) return OCC_OK;
    if (!m->files->open(s->path, false, &s->file)) { s->invalid = true; return OCC_PACK_IO; }
    s->opened = true;
    OapHeader h;
    OccError error = oap_header(&s->file, &h);
    if (!error && (h.checksum != s->header.checksum || h.size != s->header.size))
        error = OCC_PACK_INVALID;
    unsigned char buffer[1024];
    uint64_t start = clock_ns(m);
    if (!error) error = oap_verify(&s->file, &h, buffer, sizeof buffer);
    m->verify_ns += clock_ns(m) - start;
    if (error) {
        close_slot(m, s);
        s->invalid = true;
    } else s->verified = true;
    return error;
}

static void evict(OapManager *m, size_t required)
{
    while (required > m->budget - m->mapped) {
        OapSlot *victim = NULL;
        for (unsigned i = 0; i < m->count; ++i)
            if (m->slots[i].view && (!victim || m->slots[i].stamp < victim->stamp))
                victim = m->slots + i;
        if (!victim) break;
        drop(m, victim);
        ++m->evictions;
    }
}

static const unsigned char *lookup_bytes(OapManager *m, OapSlot *s, uint64_t offset,
                                         unsigned size, unsigned char *fallback)
{
    if (s->view && offset >= s->offset && offset - s->offset < s->length &&
        size <= s->length - (size_t)(offset - s->offset)) {
        if (!m->fifo) s->stamp = ++m->tick;
        ++m->hits;
        m->last_hit = true;
        return s->view + (size_t)(offset - s->offset);
    }
    s->stamp = ++m->tick;
    ++m->misses;
    m->last_hit = false;
    drop(m, s);
    size_t align = s->file.map_alignment ? s->file.map_alignment : BUFFER;
    uint64_t start = offset - offset % align;
    size_t available = s->file.size - start > WINDOW ? WINDOW : (size_t)(s->file.size - start);
    size_t within = (size_t)(offset - start);
    size_t page = s->file.page_size ? s->file.page_size : BUFFER;
    size_t limit = m->budget - m->budget % page;
    size_t length = available < limit ? available : limit;
    if (within < length && size <= length - within && s->file.map && s->file.unmap) {
        size_t charge = 1 + (length - 1) / page;
        charge *= page;
        evict(m, charge);
        {
            uint64_t t = clock_ns(m);
            s->view = s->file.map(s->file.context, start, length, &s->mapping);
            m->map_ns += clock_ns(m) - t;
            if (s->view) ++m->maps;
        }
        if (s->view) {
            s->offset = start;
            s->length = length;
            s->charge = charge;
            m->mapped += charge;
            if (m->prefetch && s->file.prefetch)
                s->file.prefetch(s->file.context, s->view, s->length);
            return s->view + within;
        }
    }
    if (m->buffer && m->budget >= BUFFER) {
        for (unsigned i = 0; i < m->count; ++i)
            if (m->slots[i].view == m->buffer) drop(m, m->slots + i);
        start = offset - offset % BUFFER;
        length = s->file.size - start > BUFFER ? BUFFER : (size_t)(s->file.size - start);
        within = (size_t)(offset - start);
        if (size <= length - within && read_bytes(&s->file, start, m->buffer, length)) {
            evict(m, length);
            s->view = m->buffer;
            s->offset = start;
            s->length = length;
            s->charge = length;
            m->mapped += length;
            return s->view + within;
        }
    }
    return read_bytes(&s->file, offset, fallback, size) ? fallback : NULL;
}

static OccError lookup(OapManager *m, OapSlot *s, unsigned op, uint64_t a, uint64_t b, OccInt *out)
{
    uint64_t offset;
    unsigned skip, n;
    OccError error = oap_entry(&s->header, op, a, b, &offset, &skip, &n);
    if (error) return error;
    error = prepare(m, s);
    if (error) return error;
    m->last_op = op;
    if (!n) {
        *out = oap_implicit(&s->header, op, a, b);
        m->last_hit = false;
        m->last_path = s->path;
        return OCC_OK;
    }
    unsigned char bytes[9];
    const unsigned char *data = lookup_bytes(m, s, offset, n, bytes);
    if (!data) {
        close_slot(m, s);
        s->invalid = true;
        return OCC_PACK_IO;
    }
    uint64_t value = data[0] >> skip;
    unsigned shift = 8 - skip;
    for (unsigned i = 1; i < n; ++i, shift += 8) value |= (uint64_t)data[i] << shift;
    *out = oap_decode(&s->header, op, value);
    ++m->lookups;
    m->last_path = s->path;
    return OCC_OK;
}

static bool pattern(OccInt v, const OapHeader *h, uint64_t *raw)
{
    if (v.count) return false;
    uint64_t radix = UINT64_C(1) << h->width;
    uint64_t limit = h->signed_values ? radix >> 1 : radix;
    if (v.negative) {
        if (!h->signed_values || v.small > limit) return false;
        *raw = radix - v.small;
    } else {
        if (v.small >= limit) return false;
        *raw = v.small;
    }
    return true;
}

static OapSlot *select(OapManager *m, unsigned op, OccInt a, OccInt b,
                       uint64_t *x, uint64_t *y, bool chunk)
{
    OapSlot *best = NULL;
    for (unsigned i = 0; i < m->count; ++i) {
        OapSlot *s = m->slots + i;
        OapHeader *h = &s->header;
        if (s->invalid || !(h->mask & (1u << op)) ||
            (m->precision && (chunk ? h->width > m->precision : h->width != m->precision))) continue;
        if (chunk) {
            if (h->signed_values || h->wrapping || (best && h->width <= best->header.width)) continue;
        } else {
            uint64_t left, right;
            if ((h->wrapping && !m->precision) ||
                (best && h->width >= best->header.width) ||
                !pattern(a, h, &left) || !pattern(b, h, &right)) continue;
            *x = left;
            *y = right;
        }
        best = s;
    }
    return best;
}

static OccError chunks(OapManager *m, OapSlot *s, unsigned op, OccInt a, OccInt b, OccInt *out)
{
    unsigned width = s->header.width;
    uint64_t radix = UINT64_C(1) << width, mask = radix - 1;
    uint64_t x = a.small, y = b.small;
    if (op == 2) {
        uint32_t words[4] = {0};
        for (unsigned i = 0; i < 64 && (x >> i); i += width) {
            for (unsigned j = 0; j < 64 && (y >> j); j += width) {
                OccInt value;
                OccError error = lookup(m, s, 2, (x >> i) & mask, (y >> j) & mask, &value);
                if (error) return error;
                unsigned shift = i + j, bit = shift % 32;
                unsigned word = shift / 32;
                uint64_t low = value.small << bit;
                uint64_t high = bit ? value.small >> (64 - bit) : 0;
                uint64_t carry = (uint64_t)words[word] + (uint32_t)low;
                words[word++] = (uint32_t)carry;
                if (word < 4) {
                    carry = (carry >> 32) + words[word] + (low >> 32);
                    words[word++] = (uint32_t)carry;
                }
                if (word < 4) {
                    carry = (carry >> 32) + words[word] + high;
                    words[word++] = (uint32_t)carry;
                }
                if (word < 4) words[word] += (uint32_t)(carry >> 32);
            }
        }
        size_t n = words[3] ? 4 : words[2] ? 3 : 0;
        *out = occu_u64((uint64_t)words[0] | (uint64_t)words[1] << 32);
        out->negative = (n || out->small) && a.negative != b.negative;
        if (n) {
            uint32_t *p = occr_alloc(m->scratch, n * sizeof *p, _Alignof(uint32_t));
            if (!p) return OCC_MEMORY;
            occr_copy(p, words, n * sizeof *p);
            *out = (OccInt){0, p, n, out->negative};
        }
        return OCC_OK;
    }

    bool subtract = a.negative != b.negative;
    if (op == 1) subtract = !subtract;
    if (subtract && !(s->header.mask & 2u)) return OCC_PACK_UNSUPPORTED;
    if (!subtract && !(s->header.mask & 1u)) return OCC_PACK_UNSUPPORTED;
    bool negative = a.negative;
    if (subtract && x < y) { uint64_t t = x; x = y; y = t; negative = !negative; }
    uint64_t carry = 0, value = 0, high = 0;
    for (unsigned shift = 0; shift < 64; shift += width) {
        OccInt digit;
        OccError error = lookup(m, s, subtract ? 1 : 0, (x >> shift) & mask, (y >> shift) & mask, &digit);
        if (error) return error;
        uint64_t v = subtract ? (digit.negative ? 0 - digit.small : digit.small) - carry : digit.small + carry;
        carry = subtract ? v >> 63 : v >> width;
        value |= (v & mask) << shift;
        if (!subtract && width >= 64 - shift) high = v >> (64 - shift);
    }
    if (!subtract && 64 % width == 0) high = carry;
    *out = occu_u64(value);
    out->negative = (value || high) && negative;
    if (high) {
        uint32_t *p = occr_alloc(m->scratch, 3 * sizeof *p, _Alignof(uint32_t));
        if (!p) return OCC_MEMORY;
        p[0] = (uint32_t)value;
        p[1] = (uint32_t)(value >> 32);
        p[2] = (uint32_t)high;
        *out = (OccInt){0, p, 3, out->negative};
    }
    return OCC_OK;
}

static OccError long_division(OapManager *m, OapSlot *subtract, OccInt a, OccInt b,
                              bool remainder, OccInt *out)
{
    uint64_t rem = 0, quotient = 0;
    for (unsigned bit = 64; bit-- > 0;) {
        rem = (rem << 1) | ((a.small >> bit) & 1);
        if (rem < b.small) continue;
        OccInt difference;
        OccError error = chunks(m, subtract, 1, occu_u64(rem), occu_u64(b.small), &difference);
        if (error) return error;
        rem = difference.small;
        quotient |= UINT64_C(1) << bit;
    }
    *out = occu_u64(remainder ? rem : quotient);
    out->negative = out->small && (remainder ? a.negative : a.negative != b.negative);
    return OCC_OK;
}

static OccError execute(OapManager *m, OccOp op, OccInt a, OccInt b, OccInt *out)
{
    m->last_path = NULL;
    if (op < OCC_ADD || op > OCC_MOD) return OCC_PACK_UNSUPPORTED;
    unsigned index = op == OCC_MOD ? 3 : (unsigned)(op - OCC_ADD);
    if (index == 3 && !b.count && !b.small) return OCC_DIVZERO;
    uint64_t x = 0, y = 0;
    OapSlot *s = select(m, index, a, b, &x, &y, false);
    OccError error;
    if (s) {
        error = lookup(m, s, index, x, y, out);
        if (error || op != OCC_MOD) return error;
        if (s->header.wrapping) return OCC_PACK_UNSUPPORTED;
        uint64_t magnitude = a.small - out->small * b.small;
        *out = occu_u64(magnitude);
        out->negative = magnitude && a.negative;
        return OCC_OK;
    }
    if (a.count || b.count) return OCC_PACK_UNSUPPORTED;
    if (index == 3) {
        s = select(m, 3, a, b, &x, &y, true);
        if (!s) return OCC_PACK_UNSUPPORTED;
        uint64_t radix = UINT64_C(1) << s->header.width;
        if (a.small < radix && b.small < radix) {
            error = lookup(m, s, 3, a.small, b.small, out);
            if (error) return error;
            if (op == OCC_MOD) {
                out->small = a.small - out->small * b.small;
                out->negative = out->small && a.negative;
            } else out->negative = out->small && a.negative != b.negative;
            return OCC_OK;
        }
        s = select(m, 1, a, b, &x, &y, true);
        return s ? long_division(m, s, a, b, op == OCC_MOD, out) : OCC_PACK_UNSUPPORTED;
    }
    unsigned primitive = index;
    if (op == OCC_ADD || op == OCC_SUB)
        primitive = (a.negative != b.negative) != (op == OCC_SUB) ? 1 : 0;
    s = select(m, primitive, a, b, &x, &y, true);
    return s ? chunks(m, s, index, a, b, out) : OCC_PACK_UNSUPPORTED;
}

OccError oap_execute(OapManager *m, OccOp op, OccInt a, OccInt b, OccInt *out)
{
    OccError first = OCC_OK;
    for (unsigned attempt = 0; attempt <= m->count; ++attempt) {
        OccError error = execute(m, op, a, b, out);
        if (error == OCC_PACK_UNSUPPORTED && first) return first;
        if (error != OCC_PACK_INVALID && error != OCC_PACK_IO) return error;
        if (!first) first = error;
    }
    return first;
}

bool oap_hybrid(OapManager *m, OccOp op, OccInt a, OccInt b, OccInt *out)
{
    if (!m || !m->host || !m->host->clock_ns || op < OCC_ADD || op > OCC_MUL) return false;
    uint64_t x = 0, y = 0, offset = 0;
    unsigned skip, n, index = (unsigned)(op - OCC_ADD);
    OapSlot *s = select(m, index, a, b, &x, &y, false);
    if (!s || !s->verified || !s->view || s->header.wrapping ||
        oap_entry(&s->header, index, x, y, &offset, &skip, &n) ||
        !n || offset < s->offset || offset - s->offset >= s->length ||
        n > s->length - (size_t)(offset - s->offset)) return false;
    if (!s->strategy[index] && ++s->probes[index] == 32) {
        OccInt expected;
        bool accepted = occu_native(op, a, b, &expected) == OCC_OK;
        for (unsigned trial = 0; trial < 5 && accepted; ++trial) {
            uint64_t durations[2] = {0};
            for (unsigned pass = 0; pass < 2; ++pass) {
                unsigned backend = (trial + pass) % 2;
                uint64_t begin = clock_ns(m), checksum = 0;
                OccInt value;
                for (unsigned i = 0; i < 128; ++i) {
                    OccError error = backend ? lookup(m, s, index, x, y, &value) :
                                               occu_native(op, a, b, &value);
                    if (error) { accepted = false; break; }
                    checksum = checksum * 33 + value.small;
                }
                uint64_t end = clock_ns(m);
                m->calibration_checksum ^= checksum;
                if (!accepted || end <= begin || !occu_equal(value, expected)) {
                    accepted = false;
                    break;
                }
                durations[backend] = end - begin;
            }
            uint64_t native = durations[0];
            uint64_t margin = (native / 100) * OCC_CALIBRATION_MARGIN +
                              ((native % 100) * OCC_CALIBRATION_MARGIN) / 100;
            if (durations[1] >= native - margin) accepted = false;
        }
        s->strategy[index] = accepted ? 2 : 1;
        m->last_path = NULL;
    }
    return s->strategy[index] == 2 && lookup(m, s, index, x, y, out) == OCC_OK;
}
