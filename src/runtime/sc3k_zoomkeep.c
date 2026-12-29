#include "sc3k_mods.h"
#include <stdatomic.h>

static atomic_int g_on;

void sc3k_zoomkeep_set(int enabled) {
    atomic_store(&g_on, enabled != 0);
}
