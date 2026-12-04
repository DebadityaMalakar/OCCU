#include "occu/occu.h"

void *occr_copy(void *dst, const void *src, size_t n)
{
    unsigned char *d = dst;
    const unsigned char *s = src;
    for (size_t i = 0; i < n; ++i) d[i] = s[i];
    return dst;
}

void *occr_move(void *dst, const void *src, size_t n)
{
    unsigned char *d = dst;
    const unsigned char *s = src;
    if (d == s) return dst;
    for (size_t i = 1; i < n; ++i) {
        if (d == s + i) {
            while (n) { --n; d[n] = s[n]; }
            return dst;
        }
    }
    return occr_copy(dst, src, n);
}

void *occr_fill(void *dst, int value, size_t n)
{
    unsigned char *d = dst;
    for (size_t i = 0; i < n; ++i) d[i] = (unsigned char)value;
    return dst;
}

int occr_compare(const void *left, const void *right, size_t n)
{
    const unsigned char *a = left, *b = right;
    for (size_t i = 0; i < n; ++i)
        if (a[i] != b[i]) return a[i] < b[i] ? -1 : 1;
    return 0;
}

size_t occr_length(const char *str)
{
    size_t n = 0;
    while (str[n]) ++n;
    return n;
}

size_t occr_strcopy(char *dest, size_t capacity, const char *source)
{
    size_t n = occr_length(source);
    if (capacity) {
        size_t take = n < capacity ? n : capacity - 1;
        occr_move(dest, source, take);
        dest[take] = 0;
    }
    return n;
}

int occr_strcmp(const char *a, const char *b)
{
    while (*a && *a == *b) { ++a; ++b; }
    return (int)(unsigned char)*a - (int)(unsigned char)*b;
}

bool occr_space(unsigned char c)
{
    return c == ' ' || c == '\t' || c == '\n' || c == '\r' || c == '\v' || c == '\f';
}

int occr_digit(unsigned char c)
{
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

bool occr_unsigned(const char *s, unsigned base, uint64_t *out)
{
    if (!*s || base < 2 || base > 16) return false;
    uint64_t value = 0;
    for (; *s; ++s) {
        int digit = occr_digit((unsigned char)*s);
        if (digit < 0 || (unsigned)digit >= base ||
            value > (UINT64_MAX - (unsigned)digit) / base) return false;
        value = value * base + (unsigned)digit;
    }
    *out = value;
    return true;
}

void *occr_alloc(OccArena *arena, size_t n, size_t align)
{
    if (!arena || !align || (align & (align - 1)) || !arena->data ||
        arena->used > arena->capacity) return NULL;
    size_t pad = (size_t)(-(uintptr_t)(arena->data + arena->used)) & (align - 1);
    size_t available = arena->capacity - arena->used;
    if (pad > available || n > available - pad) return NULL;
    void *result = arena->data + arena->used + pad;
    arena->used += pad + n;
    if (arena->peak < arena->used) arena->peak = arena->used;
    if (arena->allocations != SIZE_MAX) ++arena->allocations;
    arena->volume += n > SIZE_MAX - arena->volume ? SIZE_MAX - arena->volume : n;
    return result;
}

void occr_flush(OccWriter *w)
{
    size_t sent = 0;
    while (!w->failed && sent < w->used) {
        size_t n = w->host->write(w->host->context, w->data + sent, w->used - sent);
        if (!n || n > w->used - sent) w->failed = true;
        else sent += n;
    }
    w->used = 0;
}

void occr_put(OccWriter *w, char c)
{
    w->data[w->used++] = c;
    if (w->used == sizeof w->data) occr_flush(w);
}

void occr_write(OccWriter *w, const char *s)
{
    while (*s) occr_put(w, *s++);
}

void occr_u64(OccWriter *w, uint64_t v)
{
    char digits[20];
    size_t n = 0;
    do { digits[n++] = (char)('0' + v % 10); v /= 10; } while (v);
    while (n) occr_put(w, digits[--n]);
}

const char *occu_error(OccError error)
{
    switch (error) {
    case OCC_OK: return "success";
    case OCC_SYNTAX: return "malformed expression";
    case OCC_DIVZERO: return "division by zero";
    case OCC_DOMAIN: return "negative exponent";
    case OCC_MEMORY: return "memory budget exhausted";
    case OCC_LIMIT: return "execution limit exceeded";
    case OCC_NEGATIVE_FACTORIAL: return "negative factorial operand";
    case OCC_INVALID_PROGRAM: return "invalid arithmetic program";
    case OCC_ARGUMENT: return "invalid API argument";
    case OCC_PACK_INVALID: return "invalid or corrupted arithmetic pack";
    case OCC_PACK_IO: return "arithmetic pack I/O failed";
    case OCC_PACK_UNSUPPORTED: return "arithmetic pack does not support this operation or precision";
    case OCC_OVERFLOW: return "native magnitude overflow";
    }
    return "unknown error";
}

bool occr_pool_init(OccArena *arena, OccPool *pool, size_t size, size_t count, size_t align)
{
    if (!align || (align & (align - 1)) || !count) return false;
    if (size < sizeof(size_t)) size = sizeof(size_t);
    if (size > SIZE_MAX - (align - 1)) return false;
    size_t stride = (size + align - 1) & ~(align - 1);
    if (count > (SIZE_MAX - count) / stride) return false;
    unsigned char *data = occr_alloc(arena, stride * count + count, align);
    if (!data) return false;
    *pool = (OccPool){data, stride, count, 0};
    for (size_t i = 0; i < count; ++i) {
        size_t next = i + 1;
        occr_copy(data + i * stride, &next, sizeof next);
    }
    occr_fill(data + stride * count, 0, count);
    return true;
}

void *occr_pool_take(OccPool *pool)
{
    if (pool->free == pool->slots) return NULL;
    size_t index = pool->free;
    unsigned char *data = pool->data + index * pool->stride;
    occr_copy(&pool->free, data, sizeof pool->free);
    pool->data[pool->stride * pool->slots + index] = 1;
    return data;
}

bool occr_pool_return(OccPool *pool, void *data)
{
    /* Only a pointer returned by this pool belongs to its backing array. */
    uintptr_t offset = (uintptr_t)data - (uintptr_t)pool->data;
    if (offset >= pool->slots * pool->stride || offset % pool->stride) return false;
    size_t index = (size_t)offset / pool->stride;
    unsigned char *state = pool->data + pool->slots * pool->stride + index;
    if (!*state) return false;
    *state = 0;
    occr_copy(data, &pool->free, sizeof pool->free);
    pool->free = index;
    return true;
}
