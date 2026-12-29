#include "sc3k_mods.h"
#include <stdatomic.h>
#include <stdio.h>

static atomic_int g_mode;

void sc3k_forcespan_set(int mode) {
    atomic_store(&g_mode, mode == SC3K_SPAN_TUNNEL || mode == SC3K_SPAN_BRIDGE ? mode : SC3K_SPAN_OFF);
}

int sc3k_forcespan_get(void) {
    return atomic_load(&g_mode);
}

void sc3k_forcespan_refuse(uint32_t manager_va, const char *reason) {
    (void)manager_va;
    fprintf(stderr, "[span] refused: %s\n", reason);
}
