#include "occu/occu.h"

OccInt occu_u64(uint64_t magnitude)
{
    return (OccInt){.small = magnitude};
}

static bool multiply(uint64_t a, uint64_t b, uint64_t *result)
{
#if defined(__wasm32__)
    /* Split wide products on targets where this overflow check lowers to __multi3. */
    uint64_t hi_a = a >> 32, hi_b = b >> 32;
    uint32_t lo_a = (uint32_t)a, lo_b = (uint32_t)b;
    if (hi_a && hi_b) return false;
    uint64_t cross = hi_a * lo_b + hi_b * lo_a;
    uint64_t low = (uint64_t)lo_a * lo_b;
    if (cross > UINT32_MAX - (low >> 32)) return false;
#else
    if (b && a > UINT64_MAX / b) return false;
#endif
    *result = a * b;
    return true;
}

OccError occu_native(OccOp op, OccInt a, OccInt b, OccInt *out)
{
    if (a.count || b.count) return OCC_OVERFLOW;
    uint64_t x = a.small, y = b.small, value;
    bool negative = a.negative;
    switch (op) {
    case OCC_NEG:
        value = x;
        negative = !negative;
        break;
    case OCC_SUB:
        b.negative = !b.negative;
        /* Fall through. */
    case OCC_ADD:
        if (a.negative == b.negative) {
            if (y > UINT64_MAX - x) return OCC_OVERFLOW;
            value = x + y;
        } else if (x >= y) value = x - y;
        else { value = y - x; negative = b.negative; }
        break;
    case OCC_MUL:
        if (!multiply(x, y, &value)) return OCC_OVERFLOW;
        negative = a.negative != b.negative;
        break;
    case OCC_DIV:
        if (!y) return OCC_DIVZERO;
        value = x / y;
        negative = a.negative != b.negative;
        break;
    case OCC_MOD:
        if (!y) return OCC_DIVZERO;
        value = x % y;
        break;
    case OCC_POW:
        if (b.negative) return OCC_DOMAIN;
        negative = a.negative && (y & 1);
        value = 1;
        while (y) {
            if ((y & 1) && !multiply(value, x, &value)) return OCC_OVERFLOW;
            y >>= 1;
            if (y && !multiply(x, x, &x)) return OCC_OVERFLOW;
        }
        break;
    case OCC_FACT:
        if (a.negative) return OCC_NEGATIVE_FACTORIAL;
        if (x > 20) return OCC_OVERFLOW;
        value = 1;
        for (; x > 1; --x) value *= x;
        break;
    default: return OCC_SYNTAX;
    }
    *out = occu_u64(value);
    out->negative = value && negative;
    return OCC_OK;
}
