/* Adapted from nanofives/sc3kre re/harness/src/sc3resize_zoomkeep.c (MIT). */
/* ZoomIn and ZoomOut leave the plain arrow up, with the armed tool's cursor, footprint and cost label hidden until
 * the mouse moves. Neither the game's zoom nor our wheel path (which sends numpad +/-) produces a move, so one is
 * sent at the current pointer position. */
#include "sc3k_mods.h"

#include "win32hle.h"

#include <stdatomic.h>

#define VIEW_VTABLE 0x00BF7894u /* cISC3WinCityView: SIMSPR+0x67894 */
#define VIEW_TOOL 0x228u
#define MOUSE_MOVE 0x0200u

static atomic_int g_on;

void sc3k_zoomkeep_set(int enabled) {
    atomic_store(&g_on, enabled != 0);
}

/* Game thread, inside the zoom call. hle_input_mouse only queues, and adds the held buttons to the message. */
void sc3k_zoomkeep_after_zoom(uint32_t view_va) {
    if (!atomic_load(&g_on) || !view_va || hle_vm_readable_bytes(view_va) < VIEW_TOOL + 4u) return;
    if (MEM32(view_va) != VIEW_VTABLE || !MEM32(view_va + VIEW_TOOL)) return;
    int x = 0, y = 0;
    hle_input_position(&x, &y);
    hle_input_mouse(MOUSE_MOVE, x, y);
}
