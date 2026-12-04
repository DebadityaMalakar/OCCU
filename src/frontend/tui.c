#define _POSIX_C_SOURCE 200809L
#include "occu/occu.h"
#include <curses.h>
#include <stdlib.h>
#include <time.h>

enum { ROWS = 64, WIDTH = 256, HISTORY = 8 };

typedef struct {
    char lines[ROWS][WIDTH];
    unsigned row, col;
} Screen;

static size_t screen_write(void *context, const void *source, size_t count)
{
    Screen *s = context;
    const char *text = source;
    for (size_t i = 0; i < count; ++i) {
        if (s->row == ROWS) break;
        if (text[i] == '\n') { ++s->row; s->col = 0; }
        else if (s->col + 1 < WIDTH) s->lines[s->row][s->col++] = text[i];
    }
    return count;
}

static uint64_t clock_ns(void *context)
{
    (void)context;
    struct timespec t;
    if (clock_gettime(CLOCK_MONOTONIC, &t)) return 0;
    return (uint64_t)t.tv_sec * UINT64_C(1000000000) + (uint64_t)t.tv_nsec;
}

typedef struct {
    OccWriter *writer;
    OccArena *arena;
    unsigned rows;
    uint16_t registers[10];
    OccInt values[10];
} TraceView;

static void record_register(void *context, uint16_t instruction, uint16_t reg, OccInt value)
{
    TraceView *view = context;
    if (instruction >= 10) return;
    view->registers[instruction] = reg;
    view->values[instruction] = value;
    ++view->rows;
}

static void show_registers(TraceView *view)
{
    occr_write(view->writer, "Register writes\n");
    for (unsigned i = 0; i < view->rows; ++i) {
        occr_write(view->writer, "  R");
        occr_u64(view->writer, view->registers[i]);
        occr_write(view->writer, " = ");
        (void)occu_format(view->arena, view->writer, view->values[i]);
        occr_put(view->writer, '\n');
    }
}

int main(void)
{
    size_t half = 8 * 1024 * 1024;
    unsigned char *memory = malloc(half * 2);
    if (!memory) return 1;
    OccArena work = {.data = memory, .capacity = half};
    OccArena permanent = {.data = memory + half, .capacity = half};
    Screen pane = {0};
    OccHost host = {.context = &pane, .write = screen_write, .clock_ns = clock_ns};
    OccEngine engine;
    char history[HISTORY][WIDTH] = {{0}}, input[WIDTH];
    unsigned count = 0;
    OccMode mode = OCC_HYBRID;
    initscr();
    cbreak();
    keypad(stdscr, TRUE);
    for (;;) {
        erase();
        mvaddstr(0, 0, "OCCU   :mode cycles backend   :quit exits");
        mvaddstr(1, 0, "Preparing arithmetic backend...");
        refresh();
        permanent.used = 0;
        OccError init = occu_engine_init(&engine, &work, &permanent, &host, mode, OCC_BALANCED, 0, 256 * 1024);
        if (init) break;
        for (;;) {
            erase();
            mvprintw(0, 0, "OCCU  %s  |  :mode cycle backend  :quit exit",
                     mode == OCC_NATIVE ? "native" : mode == OCC_LOOKUP ? "lookup" : "hybrid");
            mvprintw(1, 0, "Table %zu B  Cache %zu B  Hits %llu  Misses %llu  Work peak %zu B",
                     engine.table.bytes, engine.cache_bytes, (unsigned long long)engine.hits,
                     (unsigned long long)engine.misses, work.peak);
            mvaddstr(2, 0, "> ");
            for (unsigned i = 0; i < count && i < HISTORY && i + 4u < (unsigned)LINES; ++i)
                mvaddnstr((int)i + 4, 0, history[(count - i - 1) % HISTORY], COLS - 1);
            for (unsigned i = 0; i <= pane.row && i < ROWS && i + 13u < (unsigned)LINES; ++i)
                mvaddnstr((int)i + 13, 0, pane.lines[i], COLS - 1);
            move(2, 2);
            echo();
            int read = getnstr(input, WIDTH - 1);
            noecho();
            if (read == ERR || !occr_strcmp(input, ":quit")) { endwin(); free(memory); return 0; }
            if (!occr_strcmp(input, ":mode")) { mode = (OccMode)((mode + 1) % 3); break; }
            if (!*input) continue;
            occr_copy(history[count++ % HISTORY], input, occr_length(input) + 1);
            pane = (Screen){0};
            OccWriter writer = {.host = &host};
            OccProgram program;
            OccInt value;
            TraceView trace = {.writer = &writer, .arena = &work};
            uint64_t start = clock_ns(NULL);
            OccError error = occu_compile(&work, input, mode == OCC_HYBRID, &program);
            if (!error) error = occu_run_trace(&work, &program, occu_execute, &engine, record_register, &trace, &value);
            uint64_t elapsed = clock_ns(NULL) - start;
            if (!error) {
                occr_write(&writer, "Result: ");
                error = occu_format(&work, &writer, value);
            }
            if (error) occr_write(&writer, occu_error(error));
            occr_write(&writer, "\nEvaluation ns: ");
            occr_u64(&writer, elapsed);
            if (!error) {
                occr_write(&writer, "   Virtual registers: ");
                occr_u64(&writer, program.registers);
                occr_write(&writer, "\nBytecode\n");
                occu_dump(&writer, &program, true);
                show_registers(&trace);
            }
            occr_flush(&writer);
            work.used = 0;
        }
    }
    endwin();
    free(memory);
    return 1;
}
