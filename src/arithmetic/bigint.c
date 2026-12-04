#include "occu/occu.h"

size_t occu_limbs(OccInt v)
{
    return v.count ? v.count : v.small >> 32 ? 2 : v.small != 0;
}

uint32_t occu_limb(OccInt v, size_t i)
{
    if (v.count) return i < v.count ? v.limbs[i] : 0;
    if (i == 0) return (uint32_t)v.small;
    return i == 1 ? (uint32_t)(v.small >> 32) : 0;
}

static int compare(OccInt a, OccInt b)
{
    size_t n = occu_limbs(a), m = occu_limbs(b);
    if (n != m) return n > m ? 1 : -1;
    while (n) {
        --n;
        uint32_t x = occu_limb(a, n), y = occu_limb(b, n);
        if (x != y) return x > y ? 1 : -1;
    }
    return 0;
}

bool occu_equal(OccInt a, OccInt b)
{
    return a.negative == b.negative && compare(a, b) == 0;
}

static uint32_t *limbs(OccArena *arena, size_t n)
{
    if (n > SIZE_MAX / sizeof(uint32_t)) return NULL;
    return occr_alloc(arena, n * sizeof(uint32_t), _Alignof(uint32_t));
}

static OccInt normalize(const uint32_t *digits, size_t n, bool negative)
{
    while (n && !digits[n - 1]) --n;
    if (n > 2) return (OccInt){0, digits, n, negative};
    uint64_t low = n ? digits[0] : 0;
    if (n == 2) low |= (uint64_t)digits[1] << 32;
    OccInt value = occu_u64(low);
    value.negative = n && negative;
    return value;
}

OccError occu_literal(OccArena *arena, const char *s, size_t length, unsigned base, OccInt *out)
{
    if (!arena || !s || !out) return OCC_ARGUMENT;
    if (base < 2 || base > 16 || !length) return OCC_SYNTAX;
    uint64_t small = 0;
    bool wide = false;
    for (size_t i = 0; i < length; ++i) {
        int digit = occr_digit((unsigned char)s[i]);
        if (digit < 0 || (unsigned)digit >= base) return OCC_SYNTAX;
        if (small > (UINT64_MAX - (unsigned)digit) / base) wide = true;
        small = small * base + (unsigned)digit;
    }
    if (!wide) { *out = occu_u64(small); return OCC_OK; }
    uint32_t *data = limbs(arena, length / 8 + 1);
    if (!data) return OCC_MEMORY;
    size_t n = 0;
    for (size_t i = 0; i < length; ++i) {
        uint64_t carry = (unsigned)occr_digit((unsigned char)s[i]);
        for (size_t j = 0; j < n; ++j) {
            carry += (uint64_t)data[j] * base;
            data[j] = (uint32_t)carry;
            carry >>= 32;
        }
        if (carry) data[n++] = (uint32_t)carry;
    }
    *out = normalize(data, n, false);
    return OCC_OK;
}

static OccError sum(OccArena *arena, OccInt a, OccInt b, OccInt *out)
{
    if (compare(a, b) < 0) { OccInt temp = a; a = b; b = temp; }
    size_t n = occu_limbs(a);
    if (n == SIZE_MAX) return OCC_MEMORY;
    uint32_t *result = limbs(arena, n + 1);
    if (!result) return OCC_MEMORY;
    uint64_t carry = 0;
    bool add = a.negative == b.negative;
    for (size_t i = 0; i < n; ++i) {
        uint64_t x = occu_limb(a, i), y = occu_limb(b, i);
        uint64_t digit = add ? x + y + carry : x - y - carry;
        result[i] = (uint32_t)digit;
        carry = add ? digit >> 32 : digit >> 63;
    }
    result[n] = add ? (uint32_t)carry : 0;
    *out = normalize(result, n + 1, a.negative);
    return OCC_OK;
}

static void schoolbook(uint32_t *result, OccInt a, OccInt b, size_t n, size_t m)
{
    for (size_t i = 0; i < n; ++i) {
        uint64_t carry = 0;
        uint64_t x = occu_limb(a, i);
        for (size_t j = 0; j < m; ++j) {
            carry += x * occu_limb(b, j) + result[i + j];
            result[i + j] = (uint32_t)carry;
            carry >>= 32;
        }
        result[i + m] = (uint32_t)carry;
    }
}

static OccInt slice(OccInt value, size_t offset, size_t n)
{
    size_t count = occu_limbs(value);
    if (offset >= count) return occu_u64(0);
    if (n > count - offset) n = count - offset;
    if (value.count) return normalize(value.limbs + offset, n, false);
    uint32_t words[] = {occu_limb(value, offset), occu_limb(value, offset + 1)};
    return normalize(words, n, false);
}

static void merge(uint32_t *result, size_t capacity, OccInt part, size_t offset)
{
    size_t n = occu_limbs(part);
    uint64_t carry = 0;
    for (size_t i = 0; i < n || carry; ++i) {
        if (offset + i == capacity) break;
        carry += (uint64_t)result[offset + i] + occu_limb(part, i);
        result[offset + i] = (uint32_t)carry;
        carry >>= 32;
    }
}

static bool karatsuba(OccArena *arena, uint32_t *result, OccInt a, OccInt b,
                      size_t n, size_t m, size_t threshold)
{
    size_t half = (n > m ? n : m) / 2;
    if (!threshold || n < threshold || m < threshold || n <= half || m <= half) return false;
    OccInt al = slice(a, 0, half), ah = slice(a, half, n - half);
    OccInt bl = slice(b, 0, half), bh = slice(b, half, m - half);
    size_t mark = arena->used;
    OccInt low, high, cross, x, y;
    bool success = !occu_product(arena, al, bl, threshold, &low) &&
                   !occu_product(arena, ah, bh, threshold, &high) &&
                   !sum(arena, al, ah, &x) && !sum(arena, bl, bh, &y) &&
                   !occu_product(arena, x, y, threshold, &cross);
    if (success) {
        low.negative = high.negative = true;
        success = !sum(arena, cross, low, &cross) && !sum(arena, cross, high, &cross);
        low.negative = high.negative = false;
    }
    if (success) {
        merge(result, n + m, low, 0);
        merge(result, n + m, cross, half);
        merge(result, n + m, high, 2 * half);
    }
    arena->used = mark;
    return success;
}

OccError occu_product(OccArena *arena, OccInt a, OccInt b, size_t threshold, OccInt *out)
{
    OccError error = occu_native(OCC_MUL, a, b, out);
    if (error != OCC_OVERFLOW) return error;
    size_t n = occu_limbs(a), m = occu_limbs(b);
    if (!n || !m) { *out = occu_u64(0); return OCC_OK; }
    if (n > SIZE_MAX - m) return OCC_MEMORY;
    size_t mark = arena->used;
    uint32_t *result = limbs(arena, n + m);
    if (!result) return OCC_MEMORY;
    occr_fill(result, 0, (n + m) * sizeof *result);
    if (threshold && threshold < 8) threshold = 8;
    if (!karatsuba(arena, result, a, b, n, m, threshold))
        schoolbook(result, a, b, n, m);
    *out = normalize(result, n + m, a.negative != b.negative);
    if (!out->count) arena->used = mark;
    return OCC_OK;
}

static OccError divide(OccArena *arena, OccInt a, OccInt b, bool remainder, OccInt *out)
{
    size_t n = occu_limbs(a), m = occu_limbs(b);
    if (!m) return OCC_DIVZERO;
    if (compare(a, b) < 0) {
        *out = remainder ? a : occu_u64(0);
        return OCC_OK;
    }
    uint32_t *result = limbs(arena, remainder ? m : n);
    if (!result) return OCC_MEMORY;
    size_t mark = arena->used;
    if (m == SIZE_MAX) return OCC_MEMORY;
    uint32_t *rem = limbs(arena, m + 1);
    if (!rem) return OCC_MEMORY;
    occr_fill(rem, 0, (m + 1) * sizeof *rem);
    for (size_t i = n; i-- > 0;) {
        uint32_t input = occu_limb(a, i), quotient = 0;
        if (m == 1) {
            uint64_t dividend = ((uint64_t)rem[0] << 32) | input;
            quotient = (uint32_t)(dividend / occu_limb(b, 0));
            rem[0] = (uint32_t)(dividend % occu_limb(b, 0));
        } else {
            for (unsigned bit = 32; bit-- > 0;) {
                uint32_t carry = (input >> bit) & 1;
                for (size_t j = 0; j <= m; ++j) {
                    uint32_t old = rem[j];
                    rem[j] = (old << 1) | carry;
                    carry = old >> 31;
                }
                if (compare(normalize(rem, m + 1, false), b) >= 0) {
                    uint64_t borrow = 0;
                    for (size_t j = 0; j <= m; ++j) {
                        uint64_t digit = (uint64_t)rem[j] - occu_limb(b, j) - borrow;
                        rem[j] = (uint32_t)digit;
                        borrow = digit >> 63;
                    }
                    quotient |= UINT32_C(1) << bit;
                }
            }
        }
        if (!remainder) result[i] = quotient;
    }
    if (remainder) occr_copy(result, rem, m * sizeof *result);
    arena->used = mark;
    *out = normalize(result, remainder ? m : n,
                     remainder ? a.negative : a.negative != b.negative);
    return OCC_OK;
}

static OccError power(OccArena *arena, OccInt a, OccInt b, OccInt *out)
{
    if (b.negative) return OCC_DOMAIN;
    if (!a.count && a.small <= 1) {
        *out = occu_u64(a.small || !occu_limbs(b));
        out->negative = a.negative && (occu_limb(b, 0) & 1);
        return OCC_OK;
    }
    if (b.count) return OCC_LIMIT;
    OccInt result = occu_u64(1);
    uint64_t exponent = b.small;
    while (exponent) {
        OccError error;
        if (exponent & 1) {
            error = occu_big(arena, OCC_MUL, result, a, &result);
            if (error) return error;
        }
        exponent >>= 1;
        if (exponent) {
            error = occu_big(arena, OCC_MUL, a, a, &a);
            if (error) return error;
        }
    }
    *out = result;
    return OCC_OK;
}

static OccError factorial(OccArena *arena, OccInt a, OccInt *out)
{
    if (a.negative) return OCC_NEGATIVE_FACTORIAL;
    if (a.count || a.small > 20000) return OCC_LIMIT;
    uint32_t n = (uint32_t)a.small;
    uint32_t width = 0;
    for (uint32_t v = n; v; v >>= 1) ++width;
    uint32_t bound = n * width / 32 + 1;
    uint32_t *result = limbs(arena, (size_t)bound);
    if (!result) return OCC_MEMORY;
    size_t used = 1;
    result[0] = 1;
    for (uint32_t factor = 2; factor <= n; ++factor) {
        uint64_t carry = 0;
        for (size_t i = 0; i < used; ++i) {
            carry += (uint64_t)result[i] * factor;
            result[i] = (uint32_t)carry;
            carry >>= 32;
        }
        if (carry) result[used++] = (uint32_t)carry;
    }
    *out = normalize(result, used, false);
    return OCC_OK;
}

OccError occu_big(OccArena *arena, OccOp op, OccInt a, OccInt b, OccInt *out)
{
    OccError error = occu_native(op, a, b, out);
    if (error != OCC_OVERFLOW) return error;
    size_t mark = arena->used;
    switch (op) {
    case OCC_NEG: *out = a; out->negative = !a.negative; error = OCC_OK; break;
    case OCC_SUB: b.negative = !b.negative; /* Fall through. */
    case OCC_ADD: error = sum(arena, a, b, out); break;
    case OCC_MUL: error = occu_product(arena, a, b, 128, out); break;
    case OCC_DIV: case OCC_MOD: error = divide(arena, a, b, op == OCC_MOD, out); break;
    case OCC_FACT: error = factorial(arena, a, out); break;
    case OCC_POW: error = power(arena, a, b, out); break;
    default: error = OCC_SYNTAX; break;
    }
    if (error || !out->count) arena->used = mark;
    return error;
}

OccError occu_format(OccArena *arena, OccWriter *w, OccInt value)
{
    if (!value.count) {
        if (value.negative) occr_put(w, '-');
        occr_u64(w, value.small);
        return OCC_OK;
    }
    size_t n = value.count, mark = arena->used;
    if (n > SIZE_MAX / 10) return OCC_MEMORY;
    uint32_t *copy = limbs(arena, n);
    char *digits = occr_alloc(arena, n * 10, 1);
    if (!copy || !digits) { arena->used = mark; return OCC_MEMORY; }
    occr_copy(copy, value.limbs, n * sizeof *copy);
    size_t written = 0;
    while (n) {
        uint64_t carry = 0;
        for (size_t i = n; i-- > 0;) {
            uint64_t digit = (carry << 32) | copy[i];
            copy[i] = (uint32_t)(digit / 10);
            carry = digit % 10;
        }
        digits[written++] = (char)('0' + carry);
        while (n && !copy[n - 1]) --n;
    }
    if (value.negative) occr_put(w, '-');
    while (written) occr_put(w, digits[--written]);
    arena->used = mark;
    return OCC_OK;
}

OccError occu_pack(OccArena *arena, OccInt value, OccPacked *out)
{
    size_t bytes;
    if (!value.count) {
        bytes = value.small <= UINT8_MAX ? 1 : value.small <= UINT16_MAX ? 2 :
                value.small <= UINT32_C(0xffffff) ? 3 :
                value.small <= UINT32_MAX ? 4 : 8;
    } else {
        if (value.count > SIZE_MAX / 4) return OCC_MEMORY;
        bytes = value.count <= 4 ? 16 : value.count * 4;
        if (bytes > 16) {
            uint32_t top = value.limbs[value.count - 1];
            while (top <= UINT32_C(0xffffff)) { --bytes; top <<= 8; }
        }
    }
    unsigned char *storage = occr_alloc(arena, bytes, 1);
    if (!storage) return OCC_MEMORY;
    for (size_t i = 0; i < bytes; ++i)
        storage[i] = (unsigned char)(occu_limb(value, i / 4) >> (i % 4 * 8));
    *out = (OccPacked){bytes, storage, value.negative};
    return OCC_OK;
}

OccError occu_unpack(OccArena *arena, OccPacked value, OccInt *out)
{
    size_t size = value.precision;
    if (!value.data || (size != 1 && size != 2 && size != 3 && size != 4 &&
                        size != 8 && size < 16)) return OCC_SYNTAX;
    uint32_t local[4] = {0};
    size_t n = size / 4 + (size % 4 != 0);
    size_t mark = arena->used;
    uint32_t *dest = local;
    if (n > 2) {
        dest = limbs(arena, n);
        if (!dest) return OCC_MEMORY;
        occr_fill(dest, 0, n * sizeof *dest);
    }
    for (size_t i = 0; i < size; ++i)
        dest[i / 4] |= (uint32_t)value.data[i] << (i % 4 * 8);
    *out = normalize(dest, n, value.negative);
    if (!out->count) arena->used = mark;
    return OCC_OK;
}
