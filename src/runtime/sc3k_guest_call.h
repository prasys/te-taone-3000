#ifndef SC3K_GUEST_CALL_H
#define SC3K_GUEST_CALL_H

#include "win32hle.h"
#include <stdint.h>

/* Thiscall (or zero-argument cdecl) into lifted code from a hook whose caller flushed its registers
 * (RECOMP_REGS_OUT): pushes the arguments below the live guest esp and puts every register back afterwards. */
static inline uint32_t sc3k_guest_call(uint32_t va, uint32_t self, int nargs, const uint32_t *args) {
    recomp_func_t f = recomp_lookup(va);
    if (!f) return 0;
    const uint32_t sv[8] = {g_eax, g_ecx, g_edx, g_ebx, g_esp, g_ebp, g_esi, g_edi};
    const uint32_t cur = g_cur_func;
    for (int i = nargs - 1; i >= 0; i--)
        PUSH32(g_esp, args[i]);
    PUSH32(g_esp, RECOMP_RETADDR);
    g_ecx = self;
    f();
    const uint32_t ret = g_eax;
    g_eax = sv[0], g_ecx = sv[1], g_edx = sv[2], g_ebx = sv[3], g_esp = sv[4], g_ebp = sv[5], g_esi = sv[6],
    g_edi = sv[7];
    g_cur_func = cur;
    return ret;
}

#endif /* SC3K_GUEST_CALL_H */
