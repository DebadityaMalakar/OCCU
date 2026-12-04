#include "occu/occu.h"

static uint64_t row(uint64_t value)
{
    return value * (value + 1) / 2;
}

static unsigned field_bits(unsigned width, unsigned field)
{
    return field == 0 ? width + 1 : field == 1 ? width : width * 2;
}

static uint64_t field_offset(unsigned width, uint32_t hi, uint32_t lo, unsigned field)
{
    uint64_t start = (row(hi) + lo) * (4 * width + 1);
    if (field) start += width + 1;
    if (field == 2) start += width;
    return start;
}

static void store_field(unsigned char *data, uint64_t offset, unsigned bits, uint32_t value)
{
    while (bits) {
        unsigned shift = (unsigned)(offset % 8);
        unsigned take = 8 - shift;
        if (take > bits) take = bits;
        unsigned mask = (1u << take) - 1;
        data[offset / 8] |= (unsigned char)((value & mask) << shift);
        value >>= take;
        bits -= take;
        offset += take;
    }
}

static uint32_t load_field(const OccTable *table, uint32_t a, uint32_t b, unsigned field)
{
    uint32_t hi = a > b ? a : b, lo = a > b ? b : a;
    uint64_t offset = field_offset(table->bits, hi, lo, field);
    unsigned bits = field_bits(table->bits, field), written = 0;
    uint32_t result = 0;
    while (bits) {
        unsigned shift = (unsigned)(offset % 8), take = 8 - shift;
        if (take > bits) take = bits;
        unsigned mask = (1u << take) - 1;
        result |= ((uint32_t)(table->data[offset / 8] >> shift) & mask) << written;
        bits -= take;
        written += take;
        offset += take;
    }
    return result;
}

OccError occu_table_timed(OccArena *arena, OccTable *table, unsigned bits, size_t budget,
                          const OccHost *host, uint64_t deadline)
{
    if (bits != 4 && bits != 8 && bits != 12 && bits != 16) return OCC_DOMAIN;
    uint32_t radix = UINT32_C(1) << bits;
    /* The largest supported row count is below 2^32 and each record uses at most 65 bits. */
    uint64_t bytes = (row(radix) * (4 * bits + 1) + 7) / 8;
    if (bytes > SIZE_MAX || bytes > budget) return OCC_MEMORY;
    size_t mark = arena->used;
    unsigned char *data = occr_alloc(arena, (size_t)bytes, 1);
    if (!data) return OCC_MEMORY;
    uint64_t cleared = 0;
    for (uint32_t hi = 0; hi < radix; ++hi) {
        if (host && host->clock_ns && host->clock_ns(host->context) >= deadline) {
            arena->used = mark;
            return OCC_LIMIT;
        }
        uint64_t end = (row(hi + 1) * (4 * bits + 1) + 7) / 8;
        occr_fill(data + cleared, 0, (size_t)(end - cleared));
        cleared = end;
        for (uint32_t lo = 0; lo <= hi; ++lo) {
            const uint32_t values[] = {hi + lo, hi - lo, hi * lo};
            for (unsigned f = 0; f < 3; ++f)
                store_field(data, field_offset(bits, hi, lo, f), field_bits(bits, f), values[f]);
        }
    }
    *table = (OccTable){bits, (size_t)bytes, data};
    return OCC_OK;
}

static uint64_t add(const OccTable *t, uint64_t a, uint64_t b)
{
    uint64_t mask = (UINT64_C(1) << t->bits) - 1;
    uint64_t result = 0;
    uint32_t carry = 0;
    for (unsigned shift = 0; b || carry; shift += t->bits) {
        uint32_t chunk = load_field(t, (uint32_t)(a & mask), (uint32_t)(b & mask), 0) + carry;
        result |= ((uint64_t)chunk & mask) << shift;
        carry = chunk >> t->bits;
        a >>= t->bits;
        b >>= t->bits;
        if (shift + t->bits >= 64) return result;
        if (!b && !carry) return result | (a << (shift + t->bits));
    }
    return a;
}

static uint64_t subtract(const OccTable *t, uint64_t a, uint64_t b)
{
    uint64_t radix = UINT64_C(1) << t->bits, mask = radix - 1, result = 0;
    uint32_t borrow = 0;
    for (unsigned shift = 0; shift < 64; shift += t->bits) {
        uint32_t x = (uint32_t)(a & mask), y = (uint32_t)(b & mask);
        uint32_t magnitude = load_field(t, x, y, 1);
        uint32_t chunk = x >= y ? magnitude : (uint32_t)radix - magnitude;
        result |= ((chunk - borrow) & mask) << shift;
        borrow = x < y || (x == y && borrow);
        a >>= t->bits;
        b >>= t->bits;
    }
    return result;
}

static bool multiply(const OccTable *t, uint64_t a, uint64_t b, uint64_t *out)
{
    uint64_t mask = (UINT64_C(1) << t->bits) - 1;
    uint64_t result = 0;
    for (unsigned i = 0; a; i += t->bits, a >>= t->bits) {
        for (unsigned j = 0; b >> j; j += t->bits) {
            uint64_t product = load_field(t, (uint32_t)(a & mask), (uint32_t)((b >> j) & mask), 2);
            if (product) {
                if (i + j >= 64 || product > (UINT64_MAX >> (i + j))) return false;
                product <<= i + j;
                if (product > UINT64_MAX - result) return false;
                result += product;
            }
            if (j + t->bits >= 64) break;
        }
    }
    *out = result;
    return true;
}

OccError occu_lookup(const OccTable *t, OccOp op, OccInt a, OccInt b, OccInt *out)
{
    if (!t || !t->data || a.count || b.count || !a.small || !b.small)
        return occu_native(op, a, b, out);
    uint64_t x = a.small, y = b.small, value;
    bool negative = a.negative;
    switch (op) {
    case OCC_SUB:
        b.negative = !b.negative;
        /* Fall through. */
    case OCC_ADD:
        if (negative == b.negative) {
            if (y > UINT64_MAX - x) return OCC_OVERFLOW;
            value = add(t, x, y);
        } else if (x >= y) value = subtract(t, x, y);
        else { value = subtract(t, y, x); negative = b.negative; }
        break;
    case OCC_MUL:
        if (!multiply(t, x, y, &value)) return OCC_OVERFLOW;
        negative = a.negative != b.negative;
        break;
    default: return occu_native(op, a, b, out);
    }
    *out = occu_u64(value);
    out->negative = value && negative;
    return OCC_OK;
}

OccError occu_table_init(OccArena *arena, OccTable *table, unsigned bits, size_t budget)
{
    return occu_table_timed(arena, table, bits, budget, NULL, 0);
}

static uint64_t table_checksum(const unsigned char *data, size_t size)
{
    uint64_t hash = UINT64_C(14695981039346656037);
    for (size_t i = 0; i < size; ++i) hash = (hash ^ data[i]) * UINT64_C(1099511628211);
    return hash;
}

static void encode_u64(unsigned char *bytes, uint64_t value)
{
    for (unsigned i = 0; i < 8; ++i) { bytes[i] = (unsigned char)value; value >>= 8; }
}

static uint64_t decode_u64(const unsigned char *bytes)
{
    uint64_t value = 0;
    for (unsigned i = 8; i-- > 0;) value = (value << 8) | bytes[i];
    return value;
}

static bool transfer(const OccHost *stream, unsigned char *data, size_t size, bool write)
{
    while (size) {
        size_t n = write ? stream->write(stream->context, data, size) :
                           stream->read(stream->context, data, size);
        if (!n || n > size) return false;
        size -= n;
        data += n;
    }
    return true;
}

bool occu_table_save(const OccTable *table, const OccHost *stream)
{
    if (!table->data || !stream || !stream->write) return false;
    unsigned char header[24] = {'O', 'C', 'C', 'U', 'L', 'U', 1, (unsigned char)table->bits};
    encode_u64(header + 8, table->bytes);
    encode_u64(header + 16, table_checksum(table->data, table->bytes));
    return transfer(stream, header, sizeof header, true) &&
           transfer(stream, table->data, table->bytes, true);
}

OccError occu_table_load(OccArena *arena, OccTable *table, unsigned bits,
                         size_t budget, const OccHost *stream)
{
    if (!stream || !stream->read || (bits != 4 && bits != 8 && bits != 12 && bits != 16))
        return OCC_DOMAIN;
    const unsigned char magic[] = {'O', 'C', 'C', 'U', 'L', 'U', 1};
    unsigned char header[24];
    if (!transfer(stream, header, sizeof header, false) ||
        occr_compare(magic, header, sizeof magic) || header[7] != bits) return OCC_SYNTAX;
    uint64_t bytes = (row(UINT32_C(1) << bits) * (4 * bits + 1) + 7) / 8;
    if (decode_u64(header + 8) != bytes) return OCC_SYNTAX;
    if (bytes > SIZE_MAX || bytes > budget) return OCC_MEMORY;
    size_t mark = arena->used;
    unsigned char *data = occr_alloc(arena, (size_t)bytes, 1);
    if (!data) return OCC_MEMORY;
    if (!transfer(stream, data, (size_t)bytes, false) ||
        table_checksum(data, (size_t)bytes) != decode_u64(header + 16)) {
        arena->used = mark;
        return OCC_SYNTAX;
    }
    *table = (OccTable){bits, (size_t)bytes, data};
    return OCC_OK;
}
