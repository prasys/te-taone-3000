/* Guest Win32 SEH + VC6 C++ EH for the dense-rebased SC3U module graph (win32hle, HLE_BASED).
 * Every guest address goes through MEM32/ADDR; fs:[0] heads the guest's own registration chain,
 * fs:[0x18] is the TEB self pointer built by host_lite.c. Lifted code runs under the machine lock,
 * so per-thread state is _Thread_local and the module table is read-mostly. */
#define _DARWIN_C_SOURCE
#include <pthread.h>
#include <setjmp.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ucontext.h>
#include <unistd.h>

#include "recomp_types.h"
#include "sc3k_runtime.h"

#define EH_MAGIC_VC6 0x19930520u
#define EH_MAGIC_VC7 0x19930521u
#define EH_MAGIC_VC8 0x19930522u
#define CXX_EXCEPTION 0xE06D7363u

#define EXC_NONCONTINUABLE 1u
#define EXC_UNWINDING 2u
#define EXC_EXIT_UNWIND 4u
#define STATUS_UNWIND 0xC0000027u
#define DISP_CONTINUE_EXECUTION 0u

#define ER_FLAGS 0x04
#define ER_ADDRESS 0x0C
#define ER_NPARAMS 0x10
#define ER_INFO 0x14
#define ER_MAXPARAMS 15u
#define ER_SIZE 0x50
#define CTX_EDI 0x9C
#define CTX_EIP 0xB8
#define CTX_EFLAGS 0xC0
#define CTX_ESP 0xC4
#define CTX_SIZE 0x2CC
#define CONTEXT_I386_CONTROL_INTEGER 0x00010003u

#define MAX_EH_MODULES 128

typedef struct {
    uint32_t lo, hi;
    char name[32];
} eh_module_t;

static eh_module_t g_mods[MAX_EH_MODULES];
static int g_nmods;
static pthread_rwlock_t g_mods_lock = PTHREAD_RWLOCK_INITIALIZER;

static _Thread_local recomp_ehframe_t *t_frames;
static _Thread_local uint32_t t_cur_obj, t_cur_info, t_unwind_target, t_trap_va;
static _Thread_local sigjmp_buf *t_probe_jb;

static int g_trace = -1;
static int eh_trace(void) {
    if (g_trace < 0) {
        const char *v = getenv("SC3K_TRACE_EH");
        g_trace = v && strtol(v, NULL, 10) != 0;
    }
    return g_trace;
}

void (*sc3k_eh_unhandled_hook)(uint32_t code, uint32_t flags, uint32_t nargs, uint32_t args_va);

void sc3k_eh_register_module(uint32_t base, uint32_t size, const char *name) {
    uint64_t hi = (uint64_t)base + size;
    int added = 0;
    if (size && hi < 0x100000000ull) {
        pthread_rwlock_wrlock(&g_mods_lock);
        int at = 0;
        while (at < g_nmods && g_mods[at].lo < base)
            at++;
        int clash = (at > 0 && g_mods[at - 1].hi > base) || (at < g_nmods && g_mods[at].lo < hi);
        if (g_nmods < MAX_EH_MODULES && !clash) {
            memmove(&g_mods[at + 1], &g_mods[at], sizeof g_mods[0] * (size_t)(g_nmods - at));
            g_mods[at].lo = base, g_mods[at].hi = (uint32_t)hi;
            snprintf(g_mods[at].name, sizeof g_mods[at].name, "%s", name ? name : "?");
            g_nmods++;
            added = 1;
        }
        pthread_rwlock_unlock(&g_mods_lock);
    }
    if (!added)
        fprintf(stderr, "[eh] module %s 0x%08X+0x%X ignored (empty, overlapping or table full)\n", name ? name : "?",
                base, size);
    else if (eh_trace())
        fprintf(stderr, "[eh] module %s 0x%08X-0x%08X\n", name ? name : "?", base, (uint32_t)hi);
}

static const eh_module_t *find_module(uint32_t va) {
    int lo = 0, hi = g_nmods;
    while (lo < hi) {
        int mid = (lo + hi) / 2;
        if (va < g_mods[mid].lo)
            hi = mid;
        else if (va >= g_mods[mid].hi)
            lo = mid + 1;
        else
            return &g_mods[mid];
    }
    return NULL;
}

int sc3k_eh_addr_in_code(uint32_t va, uint32_t size) {
    uint64_t end = (uint64_t)va + size;
    if (end > 0x100000000ull) return 0;
    pthread_rwlock_rdlock(&g_mods_lock);
    const eh_module_t *m = find_module(va);
    int ok = m && end <= m->hi;
    pthread_rwlock_unlock(&g_mods_lock);
    return ok;
}

/* For fault reports: lock-free on purpose, it runs inside a signal handler. */
const char *sc3k_eh_module_of(uint32_t va, uint32_t *rva) {
    const eh_module_t *m = find_module(va);
    if (m && rva) *rva = va - m->lo;
    return m ? m->name : NULL;
}

/* ---- faults: SIGBUS (macOS PROT_NONE) and SIGSEGV ---- */

static void probe_landing(int sig) {
    siglongjmp(*t_probe_jb, sig);
}

static void fault_handler(int sig, siginfo_t *si, void *ctx) {
    uintptr_t addr = (uintptr_t)si->si_addr, base = (uintptr_t)ADDR(0);
    int in_guest = addr >= base && addr - base < 0x100000000ull;
    if (t_probe_jb && in_guest) {
        /* Resume in probe_landing after sigreturn so the alternate stack is released properly. */
        ucontext_t *uc = (ucontext_t *)ctx;
#if defined(__aarch64__)
        uc->uc_mcontext->__ss.__pc = (uint64_t)(uintptr_t)probe_landing;
        uc->uc_mcontext->__ss.__x[0] = (uint64_t)sig;
        return;
#else
        (void)uc;
        siglongjmp(*t_probe_jb, sig);
#endif
    }
    char buf[384];
    uint32_t va = in_guest ? (uint32_t)(addr - base) : 0, rva = 0, fn_rva = 0;
    const char *mod = in_guest ? sc3k_eh_module_of(va, &rva) : NULL;
    const char *fmod = sc3k_eh_module_of(g_cur_func, &fn_rva);
    int n = snprintf(buf, sizeof buf,
                     "\n[host] FATAL %s at host %p (guest VA 0x%08X%s%s+0x%X)\n"
                     "[host]   in sub_%08X (%s+0x%X)\n",
                     sig == SIGBUS ? "SIGBUS" : "SIGSEGV", (void *)addr, va, in_guest ? ", " : ", not guest; ",
                     mod ? mod : "?", rva, g_cur_func, fmod ? fmod : "?", fn_rva);
    if (n > 0) (void)!write(2, buf, (size_t)(n < (int)sizeof buf ? n : (int)sizeof buf - 1));
    signal(sig, SIG_DFL);
}

void sc3k_eh_thread_init(void) {
    stack_t cur;
    if (sigaltstack(NULL, &cur) == 0 && !((unsigned)cur.ss_flags & (unsigned)SS_DISABLE)) return;
    stack_t ss = {.ss_sp = malloc(256 * 1024), .ss_size = 256 * 1024, .ss_flags = 0};
    if (ss.ss_sp) sigaltstack(&ss, NULL);
}

/* 0 if [va, va+size) is accessible guest memory, else the signal that proved it is not. */
int sc3k_eh_probe(uint32_t va, uint32_t size, int write) {
    if (!size) return 0;
    if ((uint64_t)va + size > 0x100000000ull) return SIGSEGV;
    sigjmp_buf jb, *prev = t_probe_jb;
    int sig = sigsetjmp(jb, 0);
    if (sig) {
        t_probe_jb = prev;
        return sig;
    }
    t_probe_jb = &jb;
    uint32_t page = (uint32_t)getpagesize(), last = va + size - 1;
    for (uint32_t a = va;; a = (a | (page - 1)) + 1) {
        volatile uint8_t *b = (volatile uint8_t *)ADDR(a);
        uint8_t v = *b;
        if (write) *b = v;
        if ((a | (page - 1)) >= last) break;
    }
    volatile uint8_t *e = (volatile uint8_t *)ADDR(last);
    uint8_t v = *e;
    if (write) *e = v;
    t_probe_jb = prev;
    return 0;
}

static void install_fault_handlers(void) {
    struct sigaction sa;
    memset(&sa, 0, sizeof sa);
    sa.sa_sigaction = fault_handler;
    sa.sa_flags = SA_SIGINFO | SA_ONSTACK | SA_NODEFER;
    sigemptyset(&sa.sa_mask);
    sigaction(SIGSEGV, &sa, NULL);
    sigaction(SIGBUS, &sa, NULL);
}

/* ---- landing pads (recomp_types.h RECOMP_EH_FRAME) ---- */

void recomp_eh_push(recomp_ehframe_t *f) {
    f->prev = t_frames;
    t_frames = f;
}

void recomp_eh_pop(recomp_ehframe_t *f) {
    for (recomp_ehframe_t *p = t_frames; p; p = p->prev)
        if (p == f) {
            t_frames = f->prev;
            return;
        }
}

recomp_ehframe_t *recomp_eh_owner(uint32_t esp) {
    for (recomp_ehframe_t *f = t_frames; f; f = f->prev)
        if (f->entry_esp > esp) return f;
    return NULL;
}

void recomp_eh_resume(recomp_ehframe_t *f, uint32_t resume) {
    t_frames = f;
    f->resume = resume;
    g_cur_func = f->func;
    longjmp(f->jb, 1);
}

static recomp_ehframe_t *frame_at_ebp(uint32_t ebp) {
    for (recomp_ehframe_t *f = t_frames; f; f = f->prev)
        if (f->entry_esp == ebp + f->off) return f;
    return NULL;
}

recomp_ehframe_t *recomp_eh_find(uint32_t va, uint32_t ebp) {
    for (recomp_ehframe_t *f = t_frames; f; f = f->prev) {
        if (!f->resume_at || f->entry_esp != ebp + f->off) continue;
        for (const uint32_t *r = f->resume_at; *r; r++)
            if (*r == va) return f;
    }
    return NULL;
}

/* An indirect jump with no dispatch entry: a handler entering __except or a catch continuation. */
static int eh_jump(uint32_t va) {
    recomp_ehframe_t *f = recomp_eh_find(va, g_ebp);
    if (eh_trace()) fprintf(stderr, "[eh] miss 0x%08X ebp 0x%08X: %s\n", va, g_ebp, f ? "live frame" : "no owner");
    if (f) recomp_eh_resume(f, va);
    return 0;
}

/* ---- guest calls ---- */

static uint32_t call_funclet(uint32_t va, uint32_t frame_ebp) {
    recomp_func_t fn = recomp_lookup(va);
    if (!fn) {
        fprintf(stderr, "[eh] funclet 0x%08X is not lifted\n", va);
        return 0;
    }
    uint32_t esp = g_esp, ebp = g_ebp, ebx = g_ebx, esi = g_esi, edi = g_edi, cur = g_cur_func;
    g_ebp = frame_ebp;
    PUSH32(g_esp, RECOMP_RETADDR);
    fn();
    uint32_t eax = g_eax;
    g_esp = esp, g_ebp = ebp, g_ebx = ebx, g_esi = esi, g_edi = edi, g_cur_func = cur;
    return eax;
}

/* cdecl handler(er, frame, ctx, dispatcher) under an ExecuteHandler2-shaped ebp frame. */
static uint32_t seh_call(uint32_t handler, uint32_t er, uint32_t reg, uint32_t ctx) {
    recomp_func_t fn = recomp_lookup(handler);
    if (!fn) {
        fprintf(stderr, "[eh] handler 0x%08X of frame 0x%08X is not lifted\n", handler, reg);
        return 1;
    }
    uint32_t esp = g_esp, ebp = g_ebp, ebx = g_ebx, esi = g_esi, edi = g_edi, cur = g_cur_func;
    for (int pass = 0; pass < 2; pass++) {
        PUSH32(g_esp, 0);
        PUSH32(g_esp, ctx);
        PUSH32(g_esp, reg);
        PUSH32(g_esp, er);
        if (pass == 0) {
            PUSH32(g_esp, 0);
            PUSH32(g_esp, g_ebp);
            g_ebp = g_esp;
        }
    }
    PUSH32(g_esp, RECOMP_RETADDR);
    fn();
    uint32_t eax = g_eax;
    if (eh_trace())
        fprintf(stderr, "[eh]   handler 0x%08X frame 0x%08X%s -> %u\n", handler, reg,
                MEM32(er + ER_FLAGS) & EXC_UNWINDING ? " (unwinding)" : "", eax);
    g_esp = esp, g_ebp = ebp, g_ebx = ebx, g_esi = esi, g_edi = edi, g_cur_func = cur;
    return eax;
}

static int rec_ok(uint32_t rec) {
    if (!rec || rec == 0xFFFFFFFFu || (rec & 3u) || sc3k_eh_probe(rec, 8, 0)) return 0;
    uint32_t top = MEM32(g_fs_base + 4), bottom = MEM32(g_fs_base + 8);
    return !(top && bottom && top > bottom) || (rec >= bottom && rec + 8 <= top);
}

static uint32_t seh_records(uint32_t code, uint32_t flags, uint32_t n, uint32_t args, uint32_t *ctx) {
    g_esp = (g_esp - (ER_SIZE + CTX_SIZE + 64)) & ~15u;
    uint32_t er = g_esp, c = er + ER_SIZE;
    memset((void *)ADDR(er), 0, ER_SIZE + CTX_SIZE);
    if (n > ER_MAXPARAMS) n = ER_MAXPARAMS;
    MEM32(er) = code;
    MEM32(er + ER_FLAGS) = flags;
    MEM32(er + ER_ADDRESS) = t_trap_va ? t_trap_va : g_cur_func;
    MEM32(er + ER_NPARAMS) = args ? n : 0;
    for (uint32_t i = 0; args && i < n; i++)
        MEM32(er + ER_INFO + 4 * i) = MEM32(args + 4 * i);
    const uint32_t regs[8] = {g_edi, g_esi, g_ebx, g_edx, g_ecx, g_eax, g_ebp, MEM32(er + ER_ADDRESS)};
    MEM32(c) = CONTEXT_I386_CONTROL_INTEGER;
    for (uint32_t i = 0; i < 8; i++)
        MEM32(c + CTX_EDI + 4 * i) = regs[i];
    MEM32(c + CTX_EFLAGS) = 0x202u;
    MEM32(c + CTX_ESP) = g_esp;
    *ctx = c;
    return er;
}

/* ---- VC6 C++ frames: handler stub is `mov eax, FuncInfo; jmp __CxxFrameHandler` ---- */

#define FI_CACHE 1024u
static _Thread_local uint32_t fi_key[FI_CACHE], fi_val[FI_CACHE];

static uint32_t funcinfo(uint32_t handler) {
    if (!sc3k_eh_addr_in_code(handler, 47)) return 0;
    uint32_t slot = (handler >> 2) & (FI_CACHE - 1);
    if (fi_key[slot] == handler) return fi_val[slot];
    const uint8_t *h = (const uint8_t *)ADDR(handler);
    uint32_t out = 0;
    for (int k = 0; k < 40 && !out; k++) {
        if (h[k] != 0xB8 || (h[k + 5] != 0xE9 && !(h[k + 5] == 0xFF && h[k + 6] == 0x25))) continue;
        uint32_t fi;
        memcpy(&fi, h + k + 1, 4);
        if (!sc3k_eh_addr_in_code(fi, 20)) continue;
        uint32_t magic = MEM32(fi);
        if (magic == EH_MAGIC_VC6 || magic == EH_MAGIC_VC7 || magic == EH_MAGIC_VC8) out = fi;
    }
    fi_key[slot] = handler, fi_val[slot] = out;
    return out;
}

static void unwind_to(uint32_t rec, uint32_t fi, int to) {
    int s = (int)MEM32(rec + 8), max = (int)MEM32(fi + 4);
    uint32_t map = MEM32(fi + 8);
    while (s != to && s >= 0 && s < max) {
        int next = (int)MEM32(map + 8 * (uint32_t)s);
        uint32_t action = MEM32(map + 8 * (uint32_t)s + 4);
        MEM32(rec + 8) = (uint32_t)next;
        if (action) call_funclet(action, rec + 12);
        s = next;
    }
}

static const char *gstr(uint32_t va) {
    return (const char *)ADDR(va);
}

static uint32_t catchable(uint32_t info, uint32_t type) {
    uint32_t arr = MEM32(info + 12);
    int n = (int)MEM32(arr);
    for (int i = 0; i < n && i < 64; i++) {
        uint32_t ct = MEM32(arr + 4 + 4 * (uint32_t)i), td = MEM32(ct + 4);
        if (td == type || !strcmp(gstr(td + 8), gstr(type + 8))) return ct;
    }
    return 0;
}

static void bind_catch_object(uint32_t handler, uint32_t ct, uint32_t obj) {
    uint32_t adj = MEM32(handler), disp = MEM32(handler + 8), ebp_frame = g_ebp;
    if (!MEM32(handler + 4) || !disp || !ct) return;
    uint32_t dst = ebp_frame + disp, src = obj + MEM32(ct + 8);
    uint32_t size = MEM32(ct + 20), copy = MEM32(ct + 24);
    if (adj & 8) {
        MEM32(dst) = src;
    } else if ((MEM32(ct) & 1) || !copy) {
        memmove((void *)ADDR(dst), (const void *)ADDR(src), size);
    } else {
        uint32_t ecx = g_ecx;
        g_ecx = dst;
        PUSH32(g_esp, src);
        call_funclet(copy, ebp_frame);
        g_ecx = ecx;
    }
}

static const char *throw_type(uint32_t info) {
    uint32_t arr = info ? MEM32(info + 12) : 0;
    return arr && MEM32(arr) ? gstr(MEM32(MEM32(arr + 4) + 4) + 8) : "?";
}

static void unwind_chain(uint32_t stop, uint32_t er, uint32_t ctx) {
    for (uint32_t r = MEM32(g_fs_base); rec_ok(r) && r != stop;) {
        uint32_t handler = MEM32(r + 4), fi = funcinfo(handler);
        if (fi)
            unwind_to(r, fi, -1);
        else if (er)
            seh_call(handler, er, r, ctx);
        r = MEM32(r);
        MEM32(g_fs_base) = r;
    }
}

static void cxx_frame(uint32_t rec, uint32_t fi, uint32_t obj, uint32_t info, uint32_t er, uint32_t ctx) {
    int state = (int)MEM32(rec + 8), ntry = (int)MEM32(fi + 12);
    uint32_t tries = MEM32(fi + 16);
    for (int t = 0; t < ntry; t++) {
        uint32_t tb = tries + 20 * (uint32_t)t;
        int lo = (int)MEM32(tb), hi = (int)MEM32(tb + 4), ncatch = (int)MEM32(tb + 12);
        if (state < lo || state > hi) continue;
        for (int c = 0; c < ncatch; c++) {
            uint32_t h = MEM32(tb + 16) + 16 * (uint32_t)c, type = MEM32(h + 4);
            uint32_t ct = type ? catchable(info, type) : 0;
            if (type && !ct) continue;
            if (eh_trace())
                fprintf(stderr, "[eh] %s caught by frame 0x%08X (catch 0x%08X)\n", throw_type(info), rec + 12,
                        MEM32(h + 12));
            if (er) MEM32(er + ER_FLAGS) |= EXC_UNWINDING;
            unwind_chain(rec, er, ctx);
            unwind_to(rec, fi, lo);
            MEM32(g_fs_base) = rec;
            MEM32(rec + 8) = (uint32_t)(hi + 1);
            uint32_t ebp = rec + 12, saved_ebp = g_ebp;
            g_ebp = ebp;
            bind_catch_object(h, ct, obj);
            g_ebp = saved_ebp;
            uint32_t prev_obj = t_cur_obj, prev_info = t_cur_info;
            t_cur_obj = obj, t_cur_info = info;
            uint32_t resume = call_funclet(MEM32(h + 12), ebp);
            t_cur_obj = prev_obj, t_cur_info = prev_info;
            recomp_ehframe_t *f = frame_at_ebp(ebp);
            if (f) {
                g_ebp = ebp;
                g_esp = MEM32(ebp - 0x10);
                g_eax = resume;
                recomp_eh_resume(f, resume);
            }
            fprintf(stderr, "[eh] frame 0x%08X caught, but no lifted body owns it (resume 0x%08X)\n", ebp, resume);
            abort();
        }
    }
}

static int dispatch(uint32_t code, uint32_t flags, uint32_t n, uint32_t args) {
    uint32_t obj = 0, info = 0;
    int cxx = 0;
    if (code == CXX_EXCEPTION && n >= 3 && args) {
        uint32_t magic = MEM32(args);
        if (magic == EH_MAGIC_VC6 || magic == EH_MAGIC_VC7 || magic == EH_MAGIC_VC8) {
            obj = MEM32(args + 4), info = MEM32(args + 8);
            if (!info) obj = t_cur_obj, info = t_cur_info;
            cxx = info != 0;
        }
    }
    uint32_t reg = MEM32(g_fs_base);
    if (eh_trace()) {
        fprintf(stderr, "[eh] raise 0x%08X%s%s from sub_%08X, chain 0x%08X, esp 0x%08X\n", code, cxx ? " C++ " : "",
                cxx ? throw_type(info) : "", g_cur_func, reg, g_esp);
        for (uint32_t r = reg; rec_ok(r); r = MEM32(r))
            fprintf(stderr, "[eh]   frame 0x%08X handler 0x%08X%s\n", r, MEM32(r + 4),
                    funcinfo(MEM32(r + 4)) ? " (C++)" : "");
    }
    if (!rec_ok(reg)) return 0;
    uint32_t esp = g_esp, ctx;
    uint32_t er = seh_records(code, flags, n, args, &ctx);
    if (cxx) MEM32(er + ER_INFO + 4) = obj, MEM32(er + ER_INFO + 8) = info;
    for (; rec_ok(reg); reg = MEM32(reg)) {
        uint32_t handler = MEM32(reg + 4), fi = funcinfo(handler);
        if (fi) {
            if (cxx) cxx_frame(reg, fi, obj, info, er, ctx);
            continue;
        }
        if (seh_call(handler, er, reg, ctx) != DISP_CONTINUE_EXECUTION) continue;
        if (flags & EXC_NONCONTINUABLE) {
            fprintf(stderr, "[eh] handler 0x%08X continued a noncontinuable 0x%08X\n", handler, code);
            break;
        }
        g_esp = esp;
        return 1;
    }
    g_esp = esp;
    if (eh_trace()) fprintf(stderr, "[eh] 0x%08X: no guest frame took it\n", code);
    return 0;
}

void sc3k_eh_raise_exception(uint32_t code, uint32_t flags, uint32_t nargs, uint32_t args_va) {
    /* SetThreadName / OutputDebugString notifications: no debugger is attached. */
    if (code == 0x406D1388u || code == 0x40010006u || code == 0x4001000Au) return;
    uint32_t esp = g_esp, eax = g_eax;
    int handled = dispatch(code, flags & EXC_NONCONTINUABLE, nargs, args_va);
    g_esp = esp;
    if (handled) {
        g_eax = eax;
        return;
    }
    if (sc3k_eh_unhandled_hook) {
        sc3k_eh_unhandled_hook(code, flags, nargs, args_va);
        return;
    }
    uint32_t info = code == CXX_EXCEPTION && nargs >= 3 && args_va ? MEM32(args_va + 8) : 0, rva = 0;
    const char *mod = sc3k_eh_module_of(g_cur_func, &rva);
    fprintf(stderr, "[eh] unhandled guest exception 0x%08X%s%s from sub_%08X (%s+0x%X)\n", code, info ? ": C++ " : "",
            info ? throw_type(info) : "", g_cur_func, mod ? mod : "?", rva);
    abort();
}

void sc3k_eh_rtl_unwind(uint32_t target_frame, uint32_t target_ip, uint32_t exc_rec, uint32_t ret_val) {
    (void)target_ip;
    uint32_t esp = g_esp, ctx;
    uint32_t mine = seh_records(STATUS_UNWIND, 0, 0, 0, &ctx);
    uint32_t er = exc_rec ? exc_rec : mine;
    MEM32(er + ER_FLAGS) |= EXC_UNWINDING | (target_frame ? 0 : EXC_EXIT_UNWIND);
    if (eh_trace()) fprintf(stderr, "[eh] RtlUnwind to frame 0x%08X\n", target_frame);
    unwind_chain(target_frame, er, ctx);
    t_unwind_target = target_frame;
    g_esp = esp;
    g_eax = ret_val;
}

static void seh_trap(uint32_t code, uint32_t va) {
    if (eh_trace()) fprintf(stderr, "[eh] trap 0x%08X at 0x%08X\n", code, va);
    uint32_t esp = g_esp;
    t_trap_va = va;
    dispatch(code, 0, 0, 0);
    t_trap_va = 0;
    g_esp = esp;
}

void sc3k_eh_init(void) {
    recomp_eh_jump_hook = eh_jump;
    recomp_trap_hook = seh_trap;
    install_fault_handlers();
    sc3k_eh_thread_init();
}
