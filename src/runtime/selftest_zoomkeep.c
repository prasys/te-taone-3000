/* selftest_zoomkeep: the mouse move sc3k_zoomkeep.c sends after a zoom, seen through win32hle's input state. */
#include "sc3k_mods.h"
#include "win32hle.h"

#include <stdint.h>
#include <stdio.h>
#include <string.h>

static int g_pass, g_fail;
#define CHECK(cond, ...)                                                                                               \
    do {                                                                                                               \
        if (cond) {                                                                                                    \
            g_pass++;                                                                                                  \
        } else {                                                                                                       \
            g_fail++;                                                                                                  \
            fprintf(stderr, "FAIL %s:%d: ", __FILE__, __LINE__);                                                       \
            fprintf(stderr, __VA_ARGS__);                                                                              \
            fputc('\n', stderr);                                                                                       \
        }                                                                                                              \
    } while (0)

#define VIEW_VTABLE 0x00BF7894u

const recomp_dispatch_entry_t recomp_dispatch_table[] = {{0, 0}};
const uint32_t recomp_dispatch_count = 0;

/* stand-ins for user32's input state */
static int g_sent, g_x = 321, g_y = 234;
static uint32_t g_message;
void hle_input_position(int *x, int *y) {
    *x = g_x, *y = g_y;
}
void hle_input_mouse(uint32_t message, int x, int y) {
    g_sent++;
    g_message = message;
    g_x = x, g_y = y;
}

static int sent(uint32_t view) {
    const int before = g_sent;
    sc3k_zoomkeep_after_zoom(view);
    return g_sent - before;
}

int main(void) {
    hle_mem_init();
    void *p = hle_alloc(0x300);
    if (!p) hle_fatal("selftest_zoomkeep: hle_alloc");
    memset(p, 0, 0x300);
    const uint32_t view = hle_va(p);
    MEM32(view) = VIEW_VTABLE;
    MEM32(view + 0x228u) = view + 0x2F0u; /* any non-null tool */

    CHECK(!sent(view), "off until set");
    sc3k_zoomkeep_set(1);
    CHECK(sent(view) == 1, "one move with a tool armed");
    CHECK(g_message == 0x0200u && g_x == 321 && g_y == 234, "WM_MOUSEMOVE at the pointer (%X %d,%d)", g_message, g_x,
          g_y);
    g_x = 50, g_y = 60;
    CHECK(sent(view) == 1 && g_x == 50 && g_y == 60, "follows the pointer");

    MEM32(view + 0x228u) = 0;
    CHECK(!sent(view), "no tool: the arrow is right");
    MEM32(view + 0x228u) = view + 0x2F0u;
    MEM32(view) = VIEW_VTABLE + 4u;
    CHECK(!sent(view), "not the city view");
    CHECK(!sent(0), "null view");
    CHECK(!sent(0xF0000000u), "unreadable view");
    MEM32(view) = VIEW_VTABLE;
    sc3k_zoomkeep_set(0);
    CHECK(!sent(view), "off again");

    printf("selftest_zoomkeep: %d passed, %d failed\n", g_pass, g_fail);
    return g_fail ? 1 : 0;
}
