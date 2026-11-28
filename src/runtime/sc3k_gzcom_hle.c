#include "sc3k_runtime.h"
#include "win32hle.h"

#include <string.h>

/* The whole SC3K graph imports six MSVCP60/MSVCIRT symbols: the std::bad_alloc
 * and ::exception constructors and destructors. VC6 layout is
 * { vfptr, const char *_m_what, int _m_doFree }; vtables live in guest memory
 * with a zero complete-object-locator slot at [-1] (/GR- images never read it;
 * catch matching uses the thrower's own __CT/__TI records). */

#define EXC_VFPTR 0u
#define EXC_WHAT 4u
#define EXC_DOFREE 8u

static uint32_t g_vt_exception, g_vt_bad_alloc, g_unknown_str;

static uint32_t guest_strdup(uint32_t src) {
    const char *s = (const char *)hle_ptr(src);
    return s ? hle_guest_strdup(s) : 0;
}

/* Objects come from the guest's operator new (lifted MSVCRT) when one is mapped; otherwise from the HLE heap. */
static void guest_delete(uint32_t p) {
    uint32_t del = hle_resolve_import2("msvcrt.dll", "??3@YAXPAX@Z", 0, 0);
    if (del && !hle_name(del)) {
        hle_call_guest(del, 1, &p);
        return;
    }
    if (hle_heap_ok(hle_ptr(p))) hle_heap_free(hle_ptr(p));
}

static void exc_init(uint32_t self, uint32_t vt, uint32_t what, int dofree) {
    MEM32(self + EXC_VFPTR) = vt;
    MEM32(self + EXC_WHAT) = what;
    MEM32(self + EXC_DOFREE) = (uint32_t)dofree;
}

static void exc_copy(uint32_t self, uint32_t vt, uint32_t other) {
    int dofree = other && MEM32(other + EXC_DOFREE);
    uint32_t what = other ? MEM32(other + EXC_WHAT) : 0;
    exc_init(self, vt, dofree ? guest_strdup(what) : what, dofree && what);
}

static void exc_destroy(uint32_t self) {
    if (MEM32(self + EXC_DOFREE) && MEM32(self + EXC_WHAT)) hle_heap_free(hle_ptr(MEM32(self + EXC_WHAT)));
    MEM32(self + EXC_WHAT) = 0;
    MEM32(self + EXC_DOFREE) = 0;
}

/* __thiscall: this in ecx, the callee pops its stack arguments. */
static void exception_ctor(void) {
    exc_init(g_ecx, g_vt_exception, 0, 0);
    RET(g_ecx, 0);
}
static void exception_copy(void) {
    uint32_t self = g_ecx;
    exc_copy(self, g_vt_exception, A32(0));
    RET(self, 1);
}
static void exception_dtor(void) {
    MEM32(g_ecx) = g_vt_exception;
    exc_destroy(g_ecx);
    RETV(0);
}
static void bad_alloc_ctor(void) {
    uint32_t self = g_ecx, what = A32(0);
    exc_init(self, g_vt_bad_alloc, guest_strdup(what), what != 0);
    RET(self, 1);
}
static void bad_alloc_copy(void) {
    uint32_t self = g_ecx;
    exc_copy(self, g_vt_bad_alloc, A32(0));
    RET(self, 1);
}
static void bad_alloc_dtor(void) {
    MEM32(g_ecx) = g_vt_bad_alloc;
    exc_destroy(g_ecx);
    RETV(0);
}

/* Slot 0, the scalar deleting destructor (thiscall, flags): bit 0 frees the object. */
static void exc_vdtor(void) {
    uint32_t self = g_ecx, flags = A32(0);
    exc_destroy(self);
    if (flags & 1u) guest_delete(self);
    RET(self, 1);
}
static void exc_what(void) {
    uint32_t w = MEM32(g_ecx + EXC_WHAT);
    RET(w ? w : g_unknown_str, 0);
}

static const win32hle_shim g_shims[] = {
    {"msvcirt.dll!??0exception@@QAE@XZ", exception_ctor},
    {"msvcirt.dll!??0exception@@QAE@ABV0@@Z", exception_copy},
    {"msvcirt.dll!??1exception@@UAE@XZ", exception_dtor},
    {"msvcp60.dll!??0bad_alloc@std@@QAE@PBD@Z", bad_alloc_ctor},
    {"msvcp60.dll!??0bad_alloc@std@@QAE@ABV01@@Z", bad_alloc_copy},
    {"msvcp60.dll!??1bad_alloc@std@@UAE@XZ", bad_alloc_dtor},
    {"msvcirt.dll!??_Gexception@@UAEPAXI@Z", exc_vdtor},
    {"msvcirt.dll!?what@exception@@UBEPBDXZ", exc_what},
    {0, 0},
};

static uint32_t make_vtable(void) {
    uint32_t *vt = (uint32_t *)hle_alloc(12);
    vt[0] = 0;
    vt[1] = hle_resolve("msvcirt.dll!??_Gexception@@UAEPAXI@Z");
    vt[2] = hle_resolve("msvcirt.dll!?what@exception@@UBEPBDXZ");
    return hle_va(vt) + 4u;
}

void sc3k_gzcom_hle_register(void) {
    if (g_vt_exception) return;
    win32hle_register_override(g_shims);
    g_vt_exception = make_vtable();
    g_vt_bad_alloc = make_vtable();
    g_unknown_str = hle_guest_strdup("Unknown exception");
}
