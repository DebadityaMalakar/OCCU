#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <shellapi.h>
#include "occu/pack.h"

#if !defined(_M_X64) && !defined(__x86_64__)
#error The native Windows adapter requires x86-64
#endif

static void *reserve(void *ctx, size_t n)
{
    (void)ctx;
    return VirtualAlloc(NULL, n, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE);
}

static void release(void *ctx, void *p, size_t n)
{
    (void)ctx; (void)n;
    VirtualFree(p, 0, MEM_RELEASE);
}

static size_t input(void *ctx, void *buf, size_t n)
{
    (void)ctx;
    DWORD read = 0;
    return ReadFile(GetStdHandle(STD_INPUT_HANDLE), buf, (DWORD)n, &read, NULL) ? read : 0;
}

static size_t output(void *ctx, const void *buf, size_t n)
{
    (void)ctx;
    DWORD written = 0;
    return WriteFile(GetStdHandle(STD_OUTPUT_HANDLE), buf, (DWORD)n, &written, NULL) ? written : 0;
}

static uint64_t clock_ns(void *ctx)
{
    uint64_t frequency = *(const uint64_t *)ctx;
    LARGE_INTEGER now;
    if (!QueryPerformanceCounter(&now)) return 0;
    uint64_t ticks = (uint64_t)now.QuadPart;
    return ticks / frequency * UINT64_C(1000000000) +
           ticks % frequency * UINT64_C(1000000000) / frequency;
}

static void terminate(void *ctx, int code)
{
    (void)ctx;
    ExitProcess((UINT)code);
}

static bool wide_path(const char *path, wchar_t *dest)
{
    return MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, path, -1, dest, OAP_PATH + 4) > 0;
}

static bool seek_file(HANDLE file, uint64_t offset)
{
    if (offset > INT64_MAX) return false;
    LARGE_INTEGER position;
    position.QuadPart = (int64_t)offset;
    return SetFilePointerEx(file, position, NULL, FILE_BEGIN) != 0;
}

static size_t file_read(void *ctx, uint64_t offset, void *p, size_t n)
{
    DWORD count = 0;
    return n <= UINT32_MAX && seek_file(ctx, offset) &&
           ReadFile(ctx, p, (DWORD)n, &count, NULL) ? count : 0;
}

static size_t file_write(void *ctx, uint64_t offset, const void *p, size_t n)
{
    DWORD count = 0;
    return n <= UINT32_MAX && seek_file(ctx, offset) &&
           WriteFile(ctx, p, (DWORD)n, &count, NULL) ? count : 0;
}

static const unsigned char *file_map(void *ctx, uint64_t offset, size_t n, void **token)
{
    HANDLE mapping = CreateFileMappingW(ctx, NULL, PAGE_READONLY, 0, 0, NULL);
    if (!mapping) return NULL;
    *token = MapViewOfFile(mapping, FILE_MAP_READ, (DWORD)(offset >> 32), (DWORD)offset, n);
    CloseHandle(mapping);
    return *token;
}

static void file_unmap(void *ctx, void *p, size_t n) { (void)ctx; (void)n; UnmapViewOfFile(p); }
static void file_close(void *ctx) { CloseHandle(ctx); }

static bool file_open(const char *path, bool write, OccFile *out)
{
    wchar_t wide[OAP_PATH + 4];
    if (!wide_path(path, wide)) return false;
    HANDLE file = CreateFileW(wide, write ? GENERIC_READ | GENERIC_WRITE : GENERIC_READ,
                               FILE_SHARE_READ | FILE_SHARE_DELETE, NULL,
                               write ? CREATE_NEW : OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
    if (file == INVALID_HANDLE_VALUE) return false;
    LARGE_INTEGER size;
    if (!GetFileSizeEx(file, &size) || size.QuadPart < 0) { CloseHandle(file); return false; }
    SYSTEM_INFO info;
    GetSystemInfo(&info);
    *out = (OccFile){file, (uint64_t)size.QuadPart, file_read, write ? file_write : NULL,
                      file_map, file_unmap, file_close, info.dwAllocationGranularity, NULL, info.dwPageSize, NULL};
    return true;
}
static bool make_directory(const char *path)
{
    wchar_t wide[OAP_PATH + 4];
    return wide_path(path, wide) && (CreateDirectoryW(wide, NULL) || GetLastError() == ERROR_ALREADY_EXISTS);
}
static bool replace_file(const char *source, const char *dest)
{
    wchar_t a[OAP_PATH + 4], b[OAP_PATH + 4];
    return wide_path(source, a) && wide_path(dest, b) &&
           MoveFileExW(a, b, MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH);
}
static void remove_file(const char *path)
{
    wchar_t wide[OAP_PATH + 4];
    if (wide_path(path, wide)) DeleteFileW(wide);
}
static bool scan_directory(const char *path, bool (*visit)(void *, const char *), void *context)
{
    char glob[OAP_PATH + 4], name[OAP_PATH];
    wchar_t wide[OAP_PATH + 4];
    size_t length = occr_strcopy(glob, sizeof glob, path);
    if (length >= OAP_PATH) return false;
    occr_copy(glob + length, "/*", 3);
    if (!wide_path(glob, wide)) return false;
    WIN32_FIND_DATAW data;
    HANDLE search = FindFirstFileW(wide, &data);
    if (search == INVALID_HANDLE_VALUE) return false;
    do {
        if (WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, data.cFileName, -1,
                                name, sizeof name, NULL, NULL) > 0 && !visit(context, name)) break;
    } while (FindNextFileW(search, &data));
    FindClose(search);
    return true;
}
const OapFiles *occu_files(void)
{
    static const OapFiles files = {file_open, make_directory, replace_file, remove_file, scan_directory, NULL};
    return &files;
}

void occu_windows_start(void)
{
    LARGE_INTEGER counter;
    uint64_t frequency = QueryPerformanceFrequency(&counter) ? (uint64_t)counter.QuadPart : 0;
    OccHost host = {&frequency, reserve, release, input, output,
                    frequency && frequency <= UINT64_MAX / UINT64_C(1000000000) ? clock_ns : NULL,
                    terminate, NULL, NULL, NULL};
    int argc = 0;
    wchar_t **wide = CommandLineToArgvW(GetCommandLineW(), &argc);
    if (!wide) ExitProcess(1);
    size_t bytes = (size_t)argc * sizeof(char *);
    for (int i = 0; i < argc; ++i) {
        int n = WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, wide[i], -1, NULL, 0, NULL, NULL);
        if (n <= 0 || (size_t)n > SIZE_MAX - bytes) ExitProcess(1);
        bytes += (size_t)n;
    }
    char **argv = reserve(NULL, bytes);
    if (!argv) ExitProcess(1);
    char *text = (char *)(argv + argc);
    size_t available = bytes - (size_t)argc * sizeof *argv;
    for (int i = 0; i < argc; ++i) {
        int n = WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, wide[i], -1, text,
                                    available > INT32_MAX ? INT32_MAX : (int)available, NULL, NULL);
        if (n <= 0) ExitProcess(1);
        argv[i] = text;
        text += n;
        available -= (size_t)n;
    }
    LocalFree(wide);
    int status = occu_cli(&host, argc, argv);
    release(NULL, argv, bytes);
    ExitProcess((UINT)status);
}
