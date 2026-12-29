#include "sc3k_mods.h"
#include <stdatomic.h>

static atomic_int g_look;

void sc3k_water_set(int look) {
    atomic_store(&g_look, look >= 0 && look <= 3 ? look : 0);
}
