#include "occu/pack.h"

OccError oap_layout(OapHeader *h)
{
    if (!h) return OCC_ARGUMENT;
    if (!h->width || h->width >= 32 || !h->mask || h->mask > 15 ||
        (unsigned)h->encoding > OAP_BLOCK || (h->encoding >= OAP_CHUNK && h->signed_values))
        return OCC_DOMAIN;
    uint64_t radix = UINT64_C(1) << h->width;
    h->size = OAP_HEADER;
    for (unsigned op = 0; op < 4; ++op) {
        OapTable *t = h->tables + op;
        *t = (OapTable){0};
        if (!(h->mask & (1u << op))) continue;
        unsigned w = h->width;
        t->bits = h->wrapping ? w : op < 2 ? w + 1 : op == 2 ? w * 2 : w + h->signed_values;
        t->entries = h->encoding == OAP_TRIANGULAR && (op == 0 || op == 2) ?
                     radix * (radix + 1) / 2 : radix * radix;
        if (h->encoding == OAP_BLOCK) {
            uint64_t m = radix - 1;
            t->entries = op == 0 || op == 1 ? m * m :
                         op == 2 ? m * (m - 1) / 2 : m * (m + 1) / 2;
        }
        t->offset = h->size;
        unsigned stride = h->encoding == OAP_DENSE ? (t->bits + 7) & ~7u : t->bits;
        uint64_t groups = t->entries / 8, tail = ((t->entries % 8) * stride + 7) / 8;
        if (tail > INT64_MAX - h->size || groups > (INT64_MAX - h->size - tail) / stride)
            return OCC_OVERFLOW;
        t->length = groups * stride + tail;
        h->size += t->length;
    }
    return OCC_OK;
}

static void put(unsigned char *p, uint64_t value, unsigned length)
{
    for (unsigned i = 0; i < length; ++i) { p[i] = (unsigned char)value; value >>= 8; }
}

static uint64_t get(const unsigned char *p, unsigned length)
{
    uint64_t v = 0;
    while (length) { --length; v = (v << 8) | p[length]; }
    return v;
}

static void serialize(const OapHeader *h, unsigned char *raw)
{
    occr_fill(raw, 0, OAP_HEADER);
    occr_copy(raw, "OCAP", 4);
    raw[4] = 1;
    raw[5] = (unsigned char)h->width;
    raw[6] = h->signed_values;
    raw[7] = h->wrapping;
    raw[8] = (unsigned char)h->mask;
    raw[9] = (unsigned char)h->encoding;
    raw[10] = h->encoding == OAP_BLOCK;
    raw[11] = 1;
    put(raw + 12, OAP_HEADER, 4);
    put(raw + 16, h->size, 8);
    put(raw + 24, h->checksum, 8);
    for (unsigned i = 0; i < 4; ++i) {
        unsigned char *d = raw + 32 + 32 * i;
        OapTable t = h->tables[i];
        d[0] = (unsigned char)t.bits;
        put(d + 8, t.entries, 8);
        put(d + 16, t.offset, 8);
        put(d + 24, t.length, 8);
    }
}

static bool transfer(const OccFile *file, bool write, uint64_t off, void *buf, size_t size)
{
    unsigned char *p = buf;
    while (size) {
        size_t n = write ? file->write_at(file->context, off, p, size) :
                           file->read_at(file->context, off, p, size);
        if (!n || n > size) return false;
        p += n;
        off += n;
        size -= n;
    }
    return true;
}

OccError oap_header(const OccFile *f, OapHeader *out)
{
    if (!f || !out) return OCC_ARGUMENT;
    unsigned char raw[OAP_HEADER], expected[OAP_HEADER];
    if (f->size < OAP_HEADER || !f->read_at ||
        !transfer(f, false, 0, raw, sizeof raw) || occr_compare(raw, "OCAP", 4))
        return OCC_PACK_INVALID;
    OapHeader h = {.width = raw[5], .mask = raw[8], .encoding = (OapEncoding)raw[9],
                   .signed_values = raw[6] != 0, .wrapping = raw[7] != 0,
                   .checksum = get(raw + 24, 8)};
    if (oap_layout(&h) || h.size != f->size) return OCC_PACK_INVALID;
    serialize(&h, expected);
    if (occr_compare(raw, expected, sizeof raw)) return OCC_PACK_INVALID;
    *out = h;
    return OCC_OK;
}

static uint64_t hash(uint64_t h, const unsigned char *data, size_t n)
{
    for (size_t i = 0; i < n; ++i) h = (h ^ data[i]) * UINT64_C(1099511628211);
    return h;
}

static uint64_t base_hash(const OapHeader *h)
{
    unsigned char raw[OAP_HEADER];
    serialize(h, raw);
    occr_fill(raw + 24, 0, 8);
    return hash(UINT64_C(14695981039346656037), raw, sizeof raw);
}

OccError oap_verify(const OccFile *f, const OapHeader *h, void *buffer, size_t capacity)
{
    if (!f || !h || !buffer) return OCC_ARGUMENT;
    if (!capacity || !f->read_at) return OCC_MEMORY;
    uint64_t checksum = base_hash(h);
    for (uint64_t off = OAP_HEADER; off < h->size;) {
        size_t n = h->size - off > capacity ? capacity : (size_t)(h->size - off);
        if (!transfer(f, false, off, buffer, n)) return OCC_PACK_INVALID;
        checksum = hash(checksum, buffer, n);
        off += n;
    }
    return checksum == h->checksum ? OCC_OK : OCC_PACK_INVALID;
}

static int64_t signed_pattern(uint64_t x, unsigned width)
{
    uint64_t msb = UINT64_C(1) << (width - 1);
    return x & msb ? -(int64_t)((msb << 1) - x) : (int64_t)x;
}

static uint64_t result(const OapHeader *h, unsigned op, uint64_t a, uint64_t b)
{
    int64_t x = h->signed_values ? signed_pattern(a, h->width) : (int64_t)a;
    int64_t y = h->signed_values ? signed_pattern(b, h->width) : (int64_t)b;
    int64_t v = op == 0 ? x + y : op == 1 ? x - y : op == 2 ? x * y : y ? x / y : 0;
    return (uint64_t)v & ((UINT64_C(1) << h->tables[op].bits) - 1);
}

typedef struct {
    const OccFile *file;
    unsigned char *buffer;
    uint64_t offset, checksum;
    size_t capacity, used;
    OccWriter *progress;
    uint64_t next_report;
} PackWriter;

static bool flush(PackWriter *out)
{
    if (!transfer(out->file, true, out->offset, out->buffer, out->used)) return false;
    out->checksum = hash(out->checksum, out->buffer, out->used);
    out->offset += out->used;
    out->used = 0;
    if (out->progress && out->offset >= out->next_report) {
        occr_write(out->progress, "generated_bytes ");
        occr_u64(out->progress, out->offset);
        occr_put(out->progress, '\n');
        occr_flush(out->progress);
        out->next_report = out->offset + UINT64_C(32) * 1024 * 1024;
    }
    return true;
}

static bool byte(PackWriter *out, unsigned char value)
{
    out->buffer[out->used++] = value;
    return out->used < out->capacity || flush(out);
}

OccError oap_generate(const OccFile *f, OapHeader *h, void *buffer, size_t capacity, OccWriter *progress)
{
    if (!f || !h || !buffer) return OCC_ARGUMENT;
    OccError error = oap_layout(h);
    if (error) return error;
    if (!capacity || !f->write_at) return OCC_MEMORY;
    unsigned char raw[OAP_HEADER];
    h->checksum = 0;
    serialize(h, raw);
    /* Write an invalid magic until every payload byte has been committed. */
    raw[0] = 0;
    if (!transfer(f, true, 0, raw, sizeof raw)) return OCC_PACK_IO;
    PackWriter out = {f, buffer, OAP_HEADER, base_hash(h), capacity, 0, progress, UINT64_C(32) * 1024 * 1024};
    uint64_t radix = UINT64_C(1) << h->width;
    for (unsigned op = 0; op < 4; ++op) {
        if (!(h->mask & (1u << op))) continue;
        bool triangle = h->encoding == OAP_TRIANGULAR && (op == 0 || op == 2);
        unsigned bits = h->tables[op].bits;
        if (h->encoding == OAP_DENSE) bits = (bits + 7) & ~7u;
        unsigned carry = 0, filled = 0;
        bool block = h->encoding == OAP_BLOCK;
        uint64_t first = !block ? 0 : op == 2 ? 2 : 1;
        for (uint64_t a = first; a < radix; ++a) {
            uint64_t cols = triangle || (block && op >= 2) ? a + 1 : radix;
            for (uint64_t b = first; b < cols; ++b) {
                uint64_t v = result(h, op, a, b);
                for (unsigned remain = bits; remain;) {
                    unsigned n = 8 - filled;
                    if (n > remain) n = remain;
                    carry |= ((unsigned)v & ((1u << n) - 1)) << filled;
                    v >>= n;
                    remain -= n;
                    filled += n;
                    if (filled == 8) {
                        if (!byte(&out, (unsigned char)carry)) return OCC_PACK_IO;
                        filled = carry = 0;
                    }
                }
            }
        }
        if (filled && !byte(&out, (unsigned char)carry)) return OCC_PACK_IO;
        if (!flush(&out)) return OCC_PACK_IO;
        if (progress) {
            occr_write(progress, "generated_bytes ");
            occr_u64(progress, out.offset);
            occr_put(progress, '\n');
            occr_flush(progress);
        }
    }
    if (out.offset != h->size) return OCC_PACK_IO;
    h->checksum = out.checksum;
    serialize(h, raw);
    return transfer(f, true, 0, raw, sizeof raw) ? OCC_OK : OCC_PACK_IO;
}

OccError oap_entry(const OapHeader *h, unsigned op, uint64_t a, uint64_t b,
                   uint64_t *offset, unsigned *skip, unsigned *bytes)
{
    if (!h || !offset || !skip || !bytes) return OCC_ARGUMENT;
    if (!h->width || h->width >= 32 || (unsigned)h->encoding > OAP_BLOCK)
        return OCC_PACK_INVALID;
    uint64_t radix = UINT64_C(1) << h->width;
    if (op >= 4 || !(h->mask & (1u << op)) || a >= radix || b >= radix)
        return OCC_PACK_UNSUPPORTED;
    if (op == 3 && !b) return OCC_DIVZERO;
    OapTable t = h->tables[op];
    uint64_t index;
    if (h->encoding == OAP_BLOCK) {
        if (!a || !b || (op == 2 && (a == 1 || b == 1)) || (op == 3 && a < b)) {
            *offset = 0; *skip = 0; *bytes = 0;
            return OCC_OK;
        }
        if (op == 2 && b > a) { uint64_t temp = a; a = b; b = temp; }
        if (op < 2) index = (a - 1) * (radix - 1) + b - 1;
        else if (op == 2) index = (a - 2) * (a - 1) / 2 + b - 2;
        else index = (a - 1) * a / 2 + b - 1;
    } else if (h->encoding == OAP_TRIANGULAR && (op == 0 || op == 2)) {
        if (b > a) { uint64_t temp = a; a = b; b = temp; }
        index = a * (a + 1) / 2 + b;
    } else index = a * radix + b;
    if (!t.bits || t.bits > 62 || index >= t.entries || t.offset > h->size ||
        t.length > h->size - t.offset) return OCC_PACK_INVALID;
    unsigned stride = h->encoding == OAP_DENSE ? (t.bits + 7) & ~7u : t.bits;
    uint64_t tail = (index % 8) * stride;
    uint64_t groups = index / 8;
    if (tail / 8 > t.length || groups > (t.length - tail / 8) / stride) return OCC_PACK_INVALID;
    uint64_t byte = groups * stride + tail / 8;
    unsigned bit_skip = (unsigned)(tail % 8);
    unsigned length = (t.bits + bit_skip + 7) / 8;
    if (length > t.length - byte) return OCC_PACK_INVALID;
    *offset = t.offset + byte;
    *skip = bit_skip;
    *bytes = length;
    return OCC_OK;
}

OccInt oap_decode(const OapHeader *h, unsigned op, uint64_t value)
{
    unsigned bits = h->tables[op].bits;
    uint64_t radix = UINT64_C(1) << bits;
    value &= radix - 1;
    bool negative = (h->signed_values || (!h->wrapping && op == 1)) && (value & (radix >> 1));
    OccInt out = occu_u64(negative ? radix - value : value);
    out.negative = negative;
    return out;
}

OccInt oap_implicit(const OapHeader *h, unsigned op, uint64_t a, uint64_t b)
{
    return oap_decode(h, op, result(h, op, a, b));
}
