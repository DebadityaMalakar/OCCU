#include "occu/pack.h"
#include <limits.h>

#if defined(__x86_64__) && !defined(__ILP32__)
enum { SYS_READ = 0, SYS_WRITE = 1, SYS_OPENAT = 257, SYS_CLOSE = 3, SYS_MAP = 9, SYS_UNMAP = 11, SYS_CLOCK = 228, SYS_EXIT = 231, SYS_PREAD = 17, SYS_PWRITE = 18,
       SYS_USAGE = 98, SYS_ADVISE = 28, SYS_STATX = 332, SYS_MINCORE = 27, SYS_DENTS = 217, SYS_MKDIRAT = 258, SYS_RENAMEAT = 264, SYS_UNLINKAT = 263, LINUX_O_DIRECTORY = 1 << 16 };
static long kernel(long n, long a, long b, long c, long d, long e, long f)
{
    register long arg4 __asm__("r10") = d;
    register long arg5 __asm__("r8") = e;
    register long arg6 __asm__("r9") = f;
    __asm__ volatile("syscall" : "+a"(n) : "D"(a), "S"(b), "d"(c),
                     "r"(arg4), "r"(arg5), "r"(arg6) : "rcx", "r11", "memory");
    return n;
}
__asm__(".text\n.globl _start\n_start:\n"
        "xor %ebp,%ebp\nmov (%rsp),%rdi\nlea 8(%rsp),%rsi\n"
        "and $-16,%rsp\ncall occu_linux_start\nud2\n");
#elif defined(__aarch64__) && !defined(__ILP32__)
enum { SYS_READ = 63, SYS_WRITE = 64, SYS_OPENAT = 56, SYS_CLOSE = 57, SYS_MAP = 222, SYS_UNMAP = 215, SYS_CLOCK = 113, SYS_EXIT = 94, SYS_PREAD = 67, SYS_PWRITE = 68,
       SYS_USAGE = 165, SYS_ADVISE = 233, SYS_STATX = 291, SYS_MINCORE = 232, SYS_DENTS = 61, SYS_MKDIRAT = 34, SYS_RENAMEAT = 38, SYS_UNLINKAT = 35, LINUX_O_DIRECTORY = 1 << 14 };
static long kernel(long n, long a, long b, long c, long d, long e, long f)
{
    register long x0 __asm__("x0") = a;
    register long x1 __asm__("x1") = b;
    register long x2 __asm__("x2") = c;
    register long x3 __asm__("x3") = d;
    register long x4 __asm__("x4") = e;
    register long x5 __asm__("x5") = f;
    register long x8 __asm__("x8") = n;
    __asm__ volatile("svc #0" : "+r"(x0) : "r"(x1), "r"(x2), "r"(x3), "r"(x4), "r"(x5), "r"(x8) : "memory", "cc");
    return x0;
}
__asm__(".text\n.globl _start\n_start:\nldr x0,[sp]\nadd x1,sp,#8\nbl occu_linux_start\nbrk #0\n");
#else
#error Unsupported Linux syscall ABI
#endif

static void *reserve(void *ctx, size_t n)
{
    (void)ctx;
    if (n > (size_t)INTPTR_MAX) return NULL;
    long p = kernel(SYS_MAP, 0, (long)n, 3, 0x22, -1, 0);
    return (unsigned long)p >= (unsigned long)-4095 ? NULL : (void *)(uintptr_t)p;
}

static void release(void *ctx, void *p, size_t n)
{
    (void)ctx;
    (void)kernel(SYS_UNMAP, (long)(uintptr_t)p, (long)n, 0, 0, 0, 0);
}

static size_t transfer(long op, long fd, uintptr_t buffer, size_t n)
{
    long result;
    do result = kernel(op, fd, (long)buffer, (long)n, 0, 0, 0); while (result == -4);
    return result > 0 ? (size_t)result : 0;
}

static size_t input(void *ctx, void *buf, size_t n)
{
    (void)ctx;
    return transfer(SYS_READ, 0, (uintptr_t)buf, n);
}

static size_t output(void *ctx, const void *buf, size_t n)
{
    (void)ctx;
    return transfer(SYS_WRITE, 1, (uintptr_t)buf, n);
}

static uint64_t clock_ns(void *ctx)
{
    (void)ctx;
    long ts[2];
    if (kernel(SYS_CLOCK, 1, (long)(uintptr_t)ts, 0, 0, 0, 0) < 0) return 0;
    return (uint64_t)ts[0] * UINT64_C(1000000000) + (uint64_t)ts[1];
}

static void terminate(void *ctx, int code)
{
    (void)ctx;
    (void)kernel(SYS_EXIT, code, 0, 0, 0, 0, 0);
}

static size_t storage_read(void *ctx, void *buf, size_t n)
{
    return transfer(SYS_READ, (long)(uintptr_t)ctx, (uintptr_t)buf, n);
}

static size_t storage_write(void *ctx, const void *buf, size_t n)
{
    return transfer(SYS_WRITE, (long)(uintptr_t)ctx, (uintptr_t)buf, n);
}

static void storage_close(void *ctx)
{
    (void)kernel(SYS_CLOSE, (long)(uintptr_t)ctx, 0, 0, 0, 0, 0);
}

static bool storage_open(void *ctx, const char *path, bool write, OccHost *stream)
{
    (void)ctx;
    /* An existing file is read-only. A generated table only creates a new file. */
    long flags = write ? 1 | 0100 | 0200 : 0;
    long fd = kernel(SYS_OPENAT, -100, (long)(uintptr_t)path, flags, 0600, 0, 0);
    if (fd < 0) return false;
    *stream = (OccHost){.context = (void *)(uintptr_t)fd, .read = storage_read,
                        .write = storage_write, .close_storage = storage_close};
    return true;
}

static size_t positioned(void *ctx, uint64_t offset, uintptr_t p, size_t n, long op)
{
    if (offset > (uint64_t)LONG_MAX || n > (size_t)LONG_MAX) return 0;
    long result;
    do result = kernel(op, (long)(uintptr_t)ctx, (long)p, (long)n, (long)offset, 0, 0);
    while (result == -4);
    return result > 0 ? (size_t)result : 0;
}

static size_t pread_file(void *ctx, uint64_t offset, void *p, size_t n)
{
    return positioned(ctx, offset, (uintptr_t)p, n, SYS_PREAD);
}

static size_t pwrite_file(void *ctx, uint64_t offset, const void *p, size_t n)
{
    return positioned(ctx, offset, (uintptr_t)p, n, SYS_PWRITE);
}

static const unsigned char *map_file(void *ctx, uint64_t offset, size_t n, void **token)
{
    if (offset > (uint64_t)LONG_MAX || n > (size_t)LONG_MAX) return NULL;
    long p = kernel(SYS_MAP, 0, (long)n, 1, 2, (long)(uintptr_t)ctx, (long)offset);
    if ((unsigned long)p >= (unsigned long)-4095) return NULL;
    *token = (void *)(uintptr_t)p;
    return *token;
}

static size_t page_bytes = 4096;

static size_t resident(void *ctx, const void *start, size_t length)
{
    (void)ctx;
    unsigned char pages[16];
    if (!length) return 0;
    size_t count = 1 + (length - 1) / page_bytes;
    if (count > sizeof pages ||
        kernel(SYS_MINCORE, (long)(uintptr_t)start, (long)length,
               (long)(uintptr_t)pages, 0, 0, 0) < 0) return 0;
    size_t bytes = 0;
    for (size_t i = 0; i < count; ++i)
        if (pages[i] & 1) bytes += page_bytes;
    return bytes;
}

static void prefetch(void *ctx, const void *start, size_t length)
{
    (void)ctx;
    (void)kernel(SYS_ADVISE, (long)(uintptr_t)start, (long)length, 3, 0, 0, 0);
}

static bool faults(uint64_t *minor, uint64_t *major)
{
    long usage[18];
    if (kernel(SYS_USAGE, 0, (long)(uintptr_t)usage, 0, 0, 0, 0) < 0) return false;
    *minor = (uint64_t)usage[8];
    *major = (uint64_t)usage[9];
    return true;
}

static bool file_open(const char *path, bool write, OccFile *out)
{
    long flags = write ? 2 | 0100 | 0200 : 04000;
    long fd = kernel(SYS_OPENAT, -100, (long)(uintptr_t)path, flags, 0644, 0, 0);
    if (fd < 0) return false;
    unsigned char info[256];
    void *context = (void *)(uintptr_t)fd;
    if (kernel(SYS_STATX, fd, (long)(uintptr_t)"", 0x1000, 0x201, (long)(uintptr_t)info, 0) < 0) {
        storage_close(context);
        return false;
    }
    uint32_t fields;
    uint16_t mode;
    uint64_t length;
    occr_copy(&fields, info, sizeof fields);
    occr_copy(&mode, info + 28, sizeof mode);
    occr_copy(&length, info + 40, sizeof length);
    if ((fields & 0x201) != 0x201 || (mode & 0170000) != 0100000 || length > INT64_MAX) {
        storage_close(context);
        return false;
    }
    *out = (OccFile){context, length, pread_file, write ? pwrite_file : NULL,
                      map_file, release, storage_close, 65536, resident, page_bytes, prefetch};
    return true;
}

static bool directory(const char *path)
{
    long result = kernel(SYS_MKDIRAT, -100, (long)(uintptr_t)path, 0755, 0, 0, 0);
    return result == 0 || result == -17;
}

static bool replace(const char *from, const char *to)
{
    return kernel(SYS_RENAMEAT, -100, (long)(uintptr_t)from, -100, (long)(uintptr_t)to, 0, 0) == 0;
}

static void remove_file(const char *path)
{
    (void)kernel(SYS_UNLINKAT, -100, (long)(uintptr_t)path, 0, 0, 0, 0);
}

static bool scan(const char *dir, bool (*visit)(void *, const char *), void *context)
{
    long fd = kernel(SYS_OPENAT, -100, (long)(uintptr_t)dir, LINUX_O_DIRECTORY, 0, 0, 0);
    if (fd < 0) return false;
    unsigned char data[2048];
    bool good = true, more = true;
    while (more) {
        long n = kernel(SYS_DENTS, fd, (long)(uintptr_t)data, sizeof data, 0, 0, 0);
        if (n <= 0) { good = n == 0; break; }
        for (size_t i = 0; i < (size_t)n;) {
            if ((size_t)n - i < 20) { good = more = false; break; }
            uint16_t len;
            occr_copy(&len, data + i + 16, sizeof len);
            if (len < 20 || len > (size_t)n - i) { good = more = false; break; }
            bool terminated = false;
            for (size_t j = 19; j < len; ++j) if (!data[i + j]) { terminated = true; break; }
            if (!terminated) { good = more = false; break; }
            if (!visit(context, (const char *)data + i + 19)) { more = false; break; }
            i += len;
        }
    }
    storage_close((void *)(uintptr_t)fd);
    return good;
}

const OapFiles *occu_files(void)
{
    static const OapFiles files = {file_open, directory, replace, remove_file, scan, faults};
    return &files;
}

static uint64_t features(void *ctx)
{
#if defined(__x86_64__)
    (void)ctx;
    unsigned max_leaf, b, c, d;
    __asm__ volatile("cpuid" : "=a"(max_leaf), "=b"(b), "=c"(c), "=d"(d) : "0"(0), "2"(0));
    if (max_leaf < 1) return 0;
    unsigned a;
    __asm__ volatile("cpuid" : "=a"(a), "=b"(b), "=c"(c), "=d"(d) : "0"(1), "2"(0));
    uint64_t mask = (d & (1u << 26)) ? OCC_CPU_SSE2 : 0;
    unsigned xcr = 0;
    if ((c & (7u << 26)) == (7u << 26)) {
        unsigned upper;
        __asm__ volatile("xgetbv" : "=a"(xcr), "=d"(upper) : "c"(0));
    }
    if (max_leaf >= 7) {
        __asm__ volatile("cpuid" : "=a"(a), "=b"(b), "=c"(c), "=d"(d) : "0"(7), "2"(0));
        if ((b & (1u << 5)) && (xcr & 6) == 6) mask |= OCC_CPU_AVX2;
        if ((b & (1u << 16)) && (xcr & 0xe6) == 0xe6) mask |= OCC_CPU_AVX512F;
        if (b & (1u << 8)) mask |= OCC_CPU_BMI2;
        if (b & (1u << 19)) mask |= OCC_CPU_ADX;
    }
    return mask;
#else
    const unsigned long *aux = ctx;
    while (aux[0]) {
        if (aux[0] == 16) return ((aux[1] & (1ul << 1)) ? OCC_CPU_NEON : 0) |
                                 ((aux[1] & (1ul << 22)) ? OCC_CPU_SVE : 0);
        aux += 2;
    }
    return 0;
#endif
}

__attribute__((used)) void occu_linux_start(int argc, char **argv)
{
    char **environment = argv + argc + 1;
    while (*environment) ++environment;
    unsigned long *aux = (unsigned long *)(environment + 1);
    void *context = aux;
    for (; aux[0]; aux += 2)
        if (aux[0] == 6 && aux[1] >= 4096 && aux[1] <= 65536) page_bytes = aux[1];
    const OccHost host = {context, reserve, release, input, output, clock_ns, terminate, features, storage_open, NULL};
    int result = occu_cli(&host, argc, argv);
    terminate(context, result);
}
