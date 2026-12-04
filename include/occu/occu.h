#ifndef OCCU_H
#define OCCU_H
#include <stddef.h>
#include <stdint.h>
#include <stdbool.h>

typedef enum {
    OCC_OK, OCC_SYNTAX, OCC_DIVZERO, OCC_DOMAIN, OCC_MEMORY, OCC_LIMIT, OCC_OVERFLOW, OCC_NEGATIVE_FACTORIAL, OCC_PACK_INVALID, OCC_PACK_IO, OCC_PACK_UNSUPPORTED,
    OCC_INVALID_PROGRAM, OCC_ARGUMENT
} OccError;
enum { OCC_CPU_SSE2 = 1u, OCC_CPU_AVX2 = 2u, OCC_CPU_AVX512F = 4u,
       OCC_CPU_BMI2 = 8u, OCC_CPU_ADX = 16u, OCC_CPU_NEON = 32u, OCC_CPU_SVE = 64u };
typedef enum { OCC_NATIVE, OCC_LOOKUP, OCC_HYBRID } OccMode;
typedef struct OccHost OccHost;
struct OccHost {
    void *context;
    void *(*reserve)(void *, size_t);
    void (*release)(void *, void *, size_t);
    size_t (*read)(void *, void *, size_t);
    size_t (*write)(void *, const void *, size_t);
    uint64_t (*clock_ns)(void *);
    void (*terminate)(void *, int);
    uint64_t (*cpu_features)(void *);
    bool (*open_storage)(void *, const char *, bool, OccHost *);
    void (*close_storage)(void *);
};
typedef struct {
    unsigned char *data;
    size_t capacity, used, peak, allocations, volume;
} OccArena;
typedef struct {
    unsigned char *data;
    size_t stride, slots, free;
} OccPool;
typedef struct {
    size_t precision;
    const unsigned char *data;
    bool negative;
} OccPacked;
typedef struct {
    const OccHost *host;
    size_t used;
    bool failed;
    char data[1024];
} OccWriter;
void *occr_copy(void *, const void *, size_t);
void *occr_move(void *, const void *, size_t);
void *occr_fill(void *, int, size_t);
int occr_compare(const void *, const void *, size_t);
size_t occr_length(const char *);
size_t occr_strcopy(char *, size_t, const char *);
int occr_strcmp(const char *, const char *);
bool occr_space(unsigned char);
int occr_digit(unsigned char);
bool occr_unsigned(const char *, unsigned, uint64_t *);
void *occr_alloc(OccArena *, size_t, size_t);
bool occr_pool_init(OccArena *, OccPool *, size_t, size_t, size_t);
void *occr_pool_take(OccPool *);
bool occr_pool_return(OccPool *, void *);
void occr_write(OccWriter *, const char *);
void occr_put(OccWriter *, char);
void occr_u64(OccWriter *, uint64_t);
void occr_flush(OccWriter *);
const char *occu_error(OccError);

typedef enum {
    OCC_CONST, OCC_ADD, OCC_SUB, OCC_MUL, OCC_DIV, OCC_MOD, OCC_POW, OCC_NEG,
    OCC_RETURN, OCC_ADDI, OCC_SUBI, OCC_MULI, OCC_FACT
} OccOp;
typedef struct {
    uint64_t small;
    const uint32_t *limbs;
    size_t count;
    bool negative;
} OccInt;
OccInt occu_u64(uint64_t);
OccError occu_native(OccOp, OccInt, OccInt, OccInt *);
typedef struct {
    OccInt literal;
    uint16_t left, right;
    uint8_t op;
} OccNode;
typedef struct {
    uint16_t dst, left, right;
    uint8_t op;
} OccInstruction;
typedef struct {
    OccNode *nodes;
    OccInstruction *code;
    uint16_t count, length, registers, root;
} OccProgram;
typedef OccError (*OccArithmetic)(void *, OccOp, OccInt, OccInt, OccInt *);
enum { OCC_MAX_SOURCE = 65535, OCC_MAX_NODES = 2048, OCC_MAX_DEPTH = 128 };
OccError occu_verify(const OccProgram *);
OccError occu_compile(OccArena *, const char *, bool, OccProgram *);
typedef void (*OccTrace)(void *, uint16_t, uint16_t, OccInt);
OccError occu_run_trace(OccArena *, const OccProgram *, OccArithmetic, void *, OccTrace, void *, OccInt *);
OccError occu_run(OccArena *, const OccProgram *, OccArithmetic, void *, OccInt *);
OccError occu_direct(OccArena *, const OccProgram *, OccInt *);
void occu_dump(OccWriter *, const OccProgram *, bool);
typedef struct {
    unsigned bits;
    size_t bytes;
    unsigned char *data;
} OccTable;
OccError occu_table_init(OccArena *, OccTable *, unsigned, size_t);
OccError occu_table_load(OccArena *, OccTable *, unsigned, size_t, const OccHost *);
bool occu_table_save(const OccTable *, const OccHost *);
OccError occu_lookup(const OccTable *, OccOp, OccInt, OccInt, OccInt *);
OccError occu_product(OccArena *, OccInt, OccInt, size_t, OccInt *);
OccError occu_big(OccArena *, OccOp, OccInt, OccInt, OccInt *);
OccError occu_literal(OccArena *, const char *, size_t, unsigned, OccInt *);
OccError occu_format(OccArena *, OccWriter *, OccInt);
size_t occu_limbs(OccInt);
uint32_t occu_limb(OccInt, size_t);
bool occu_equal(OccInt, OccInt);
OccError occu_pack(OccArena *, OccInt, OccPacked *);
OccError occu_unpack(OccArena *, OccPacked, OccInt *);
typedef enum { OCC_INSTANT, OCC_BALANCED, OCC_AGGRESSIVE } OccProfile;
typedef struct OccCacheEntry OccCacheEntry;
typedef struct OapManager OapManager;
typedef struct {
    OccArena *work;
    OapManager *packs;
    bool strict_packs;
    OccTable table;
    OccCacheEntry *entries;
    size_t sets, cache_bytes;
    uint64_t hits, misses, evictions, tick;
    OccMode mode;
    unsigned lookup_mask, lookup_small_mask, calibration_trials;
    bool table_loaded;
    uint64_t table_ns, startup_ns;
} OccEngine;
OccError occu_engine_configure(OccEngine *, OccArena *, OccArena *, const OccHost *,
                               OccMode, OccProfile, unsigned, size_t, const char *, uint64_t);
OccError occu_engine_init(OccEngine *, OccArena *, OccArena *, const OccHost *,
                          OccMode, OccProfile, unsigned, size_t);
OccError occu_execute(void *, OccOp, OccInt, OccInt, OccInt *);
uint64_t occu_trial(const OccHost *, const OccTable *, OccOp, bool, bool, uint64_t *);
OccError occu_table_timed(OccArena *, OccTable *, unsigned, size_t, const OccHost *, uint64_t);
int occu_cli(const OccHost *, int, char **);
#endif
