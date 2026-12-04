#define _DARWIN_C_SOURCE
#include "occu/pack.h"
#include <errno.h>
#include <dirent.h>
#include <fcntl.h>
#include <stdio.h>
#include <sys/stat.h>
#include <sys/mman.h>
#include <time.h>
#include <unistd.h>

static void *reserve(void *ctx, size_t n)
{
    (void)ctx;
    void *p = mmap(NULL, n, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANON, -1, 0);
    return p == MAP_FAILED ? NULL : p;
}

static void release(void *ctx, void *p, size_t n)
{
    (void)ctx;
    (void)munmap(p, n);
}

static size_t input(void *ctx, void *buf, size_t n)
{
    (void)ctx;
    ssize_t got;
    do got = read(STDIN_FILENO, buf, n); while (got < 0 && errno == EINTR);
    return got > 0 ? (size_t)got : 0;
}

static size_t output(void *ctx, const void *buf, size_t n)
{
    (void)ctx;
    ssize_t sent;
    do sent = write(STDOUT_FILENO, buf, n); while (sent < 0 && errno == EINTR);
    return sent > 0 ? (size_t)sent : 0;
}

static uint64_t clock_ns(void *ctx)
{
    (void)ctx;
    return clock_gettime_nsec_np(CLOCK_MONOTONIC);
}

static void terminate(void *ctx, int code)
{
    (void)ctx;
    _exit(code);
}

static size_t file_read(void *ctx, uint64_t offset, void *data, size_t n)
{
    if (offset > INT64_MAX) return 0;
    ssize_t count;
    do count = pread((int)(uintptr_t)ctx, data, n, (off_t)offset); while (count < 0 && errno == EINTR);
    return count > 0 ? (size_t)count : 0;
}
static size_t file_write(void *ctx, uint64_t offset, const void *data, size_t n)
{
    if (offset > INT64_MAX) return 0;
    ssize_t count;
    do count = pwrite((int)(uintptr_t)ctx, data, n, (off_t)offset); while (count < 0 && errno == EINTR);
    return count > 0 ? (size_t)count : 0;
}
static const unsigned char *file_map(void *ctx, uint64_t offset, size_t n, void **token)
{
    if (offset > INT64_MAX) return NULL;
    void *p = mmap(NULL, n, PROT_READ, MAP_PRIVATE, (int)(uintptr_t)ctx, (off_t)offset);
    if (p == MAP_FAILED) return NULL;
    *token = p;
    return p;
}
static void file_close(void *ctx) { (void)close((int)(uintptr_t)ctx); }
static bool file_open(const char *path, bool writing, OccFile *file)
{
    int fd = open(path, writing ? O_RDWR | O_CREAT | O_EXCL : O_RDONLY | O_NONBLOCK, 0644);
    if (fd < 0) return false;
    struct stat st;
    if (fstat(fd, &st) || !S_ISREG(st.st_mode) || st.st_size < 0) { close(fd); return false; }
    long page = sysconf(_SC_PAGESIZE);
    *file = (OccFile){(void *)(uintptr_t)fd, (uint64_t)st.st_size, file_read,
                      writing ? file_write : NULL, file_map, release, file_close,
                      page > 0 ? (size_t)page : 65536, NULL, page > 0 ? (size_t)page : 4096, NULL};
    return true;
}
static bool make_directory(const char *path) { return !mkdir(path, 0755) || errno == EEXIST; }
static bool replace_file(const char *a, const char *b) { return !rename(a, b); }
static void remove_file(const char *path) { (void)unlink(path); }
static bool scan_directory(const char *path, bool (*visit)(void *, const char *), void *context)
{
    DIR *folder = opendir(path);
    if (!folder) return false;
    struct dirent *entry;
    while ((entry = readdir(folder)) != NULL)
        if (!visit(context, entry->d_name)) break;
    closedir(folder);
    return true;
}
const OapFiles *occu_files(void)
{
    static const OapFiles files = {file_open, make_directory, replace_file, remove_file, scan_directory, NULL};
    return &files;
}

int main(int argc, char **argv)
{
    const OccHost host = {NULL, reserve, release, input, output, clock_ns, terminate, NULL, NULL, NULL};
    return occu_cli(&host, argc, argv);
}
