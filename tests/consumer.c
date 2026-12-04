#include <occu/occu.h>
#include <occu/pack.h>

int main(void)
{
    unsigned char storage[4096];
    OccArena arena = {.data = storage, .capacity = sizeof storage};
    const char *examples[] = {"(12 + 8) * 15 - 6", "294 / 0", "0x126"};
    for (unsigned i = 0; i < sizeof examples / sizeof *examples; ++i) {
        OccProgram program;
        OccInt result;
        if (occu_compile(&arena, examples[i], true, &program)) return 1;
        OccError error = occu_run(&arena, &program, NULL, NULL, &result);
        if (i == 1 ? error != OCC_DIVZERO : error || !occu_equal(result, occu_u64(294)))
            return 2;
        arena.used = 0;
    }
    OapHeader header = {.width = 4, .mask = 15, .encoding = OAP_TRIANGULAR};
    return oap_layout(&header) || header.size != 669;
}
