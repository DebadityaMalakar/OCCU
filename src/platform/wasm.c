#include "occu/pack.h"

/* The embedding host supplies these imports and addresses in linear memory. */
#define IMPORT(name) __attribute__((import_module("occu"), import_name(#name)))
IMPORT(reserve) extern uintptr_t wasm_reserve(size_t);
IMPORT(release) extern void wasm_release(uintptr_t, size_t);
IMPORT(read) extern size_t wasm_read(uintptr_t, size_t);
IMPORT(write) extern size_t wasm_write(uintptr_t, size_t);
IMPORT(clock_ns) extern uint64_t wasm_clock(void);
static void *reserve(void *context, size_t n) { (void)context; return (void *)wasm_reserve(n); }
static void release(void *context, void *p, size_t n) { (void)context; wasm_release((uintptr_t)p, n); }
static size_t input(void *context, void *p, size_t n) { (void)context; return wasm_read((uintptr_t)p, n); }
static size_t output(void *context, const void *p, size_t n) { (void)context; return wasm_write((uintptr_t)p, n); }
static uint64_t clock_ns(void *context) { (void)context; return wasm_clock(); }

__attribute__((export_name("occu_main")))
int occu_wasm_main(int argc, char **argv)
{
    const OccHost host = {NULL, reserve, release, input, output, clock_ns, NULL, NULL, NULL, NULL};
    return occu_cli(&host, argc, argv);
}

const OapFiles *occu_files(void) { return NULL; }
