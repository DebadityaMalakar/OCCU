#ifndef OCCU_PACK_H
#define OCCU_PACK_H
#include "occu.h"

#ifndef OCC_CALIBRATION_MARGIN
#define OCC_CALIBRATION_MARGIN 15
#endif

enum { OAP_HEADER = 160, OAP_SLOTS = 12, OAP_PATH = 384 };
typedef enum { OAP_DENSE, OAP_PACKED, OAP_TRIANGULAR, OAP_CHUNK, OAP_BLOCK } OapEncoding;
typedef struct {
    uint64_t entries, offset, length;
    unsigned bits;
} OapTable;
typedef struct {
    OapTable tables[4];
    uint64_t size, checksum;
    unsigned width, mask;
    OapEncoding encoding;
    bool signed_values, wrapping;
} OapHeader;
typedef struct {
    void *context;
    uint64_t size;
    size_t (*read_at)(void *, uint64_t, void *, size_t);
    size_t (*write_at)(void *, uint64_t, const void *, size_t);
    const unsigned char *(*map)(void *, uint64_t, size_t, void **);
    void (*unmap)(void *, void *, size_t);
    void (*close)(void *);
    size_t map_alignment;
    size_t (*resident)(void *, const void *, size_t);
    size_t page_size;
    void (*prefetch)(void *, const void *, size_t);
} OccFile;
typedef struct {
    bool (*open)(const char *, bool, OccFile *);
    bool (*directory)(const char *);
    bool (*replace)(const char *, const char *);
    void (*remove)(const char *);
    bool (*scan)(const char *, bool (*)(void *, const char *), void *);
    bool (*faults)(uint64_t *, uint64_t *);
} OapFiles;
typedef struct {
    char path[OAP_PATH];
    OapHeader header;
    OccFile file;
    const unsigned char *view;
    void *mapping;
    uint64_t offset, stamp;
    size_t length, charge;
    bool opened, verified, invalid;
    unsigned char strategy[4], probes[4];
} OapSlot;
struct OapManager {
    OapSlot *slots;
    const OapFiles *files;
    OccArena *scratch;
    unsigned count, precision, last_op;
    unsigned char *buffer;
    size_t budget, mapped;
    uint64_t calibration_checksum;
    uint64_t tick, lookups, hits, misses, maps, evictions, map_ns, verify_ns;
    const OccHost *host;
    const char *last_path;
    bool last_hit, fifo, prefetch;
};

OccError oap_layout(OapHeader *);
OccError oap_header(const OccFile *, OapHeader *);
OccError oap_verify(const OccFile *, const OapHeader *, void *, size_t);
OccError oap_generate(const OccFile *, OapHeader *, void *, size_t, OccWriter *);
OccError oap_entry(const OapHeader *, unsigned, uint64_t, uint64_t, uint64_t *, unsigned *, unsigned *);
OccInt oap_implicit(const OapHeader *, unsigned, uint64_t, uint64_t);
OccInt oap_decode(const OapHeader *, unsigned, uint64_t);
OccError oap_register(OapManager *, const char *);
bool oap_unload(OapManager *, const char *);
void oap_clear(OapManager *);
void oap_reset_windows(OapManager *);
OccError oap_execute(OapManager *, OccOp, OccInt, OccInt, OccInt *);
bool oap_hybrid(OapManager *, OccOp, OccInt, OccInt, OccInt *);
void oap_discover(OapManager *, const char *);
const OapFiles *occu_files(void);
typedef enum { OAP_NONE, OAP_GENERATE, OAP_ESTIMATE, OAP_LIST, OAP_INSPECT,
               OAP_VERIFY, OAP_BENCHMARK } OapAction;
typedef struct {
    OapAction action;
    OapHeader header;
    const char *directory, *input, *output;
    const char *loads[OAP_SLOTS];
    unsigned load_count;
    unsigned precision;
    size_t budget;
    bool yes, diagnostics, recover, fifo, prefetch;
} OapOptions;
bool oap_option(OapOptions *, const char *, const char *, bool *);
void oap_list(OccWriter *, const OapManager *);
void oap_stats(OccWriter *, const OapManager *);
OccError oap_benchmark_loaded(OccWriter *, const OapManager *);
OccError oap_command(OccWriter *, OapManager *, OapOptions *);
OccError oap_load_path(OapManager *, const char *, const char *);
#endif
