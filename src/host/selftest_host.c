#define _DARWIN_C_SOURCE
#include <fcntl.h>
#include <pthread.h>
#include <setjmp.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>

#include <SDL3/SDL.h>

#include "sc3k_config.h"
#include "sc3k_content.h"
#include "sc3k_metal.h"
#include "sc3k_photo.h"
#include "sc3k_runtime.h"
#include "win32hle.h"

/* Host services under test that sc3k_runtime.h does not declare (guest_eh_posix.c, main_macos.c). */
int sc3k_eh_probe(uint32_t va, uint32_t size, int write);
void sc3k_eh_thread_init(void);
const char *sc3k_eh_module_of(uint32_t va, uint32_t *rva);
extern void (*sc3k_eh_unhandled_hook)(uint32_t code, uint32_t flags, uint32_t nargs, uint32_t args_va);
recomp_ehframe_t *recomp_eh_owner(uint32_t esp);
void sc3k_host_set_dirs(const char *game_dir, const char *user_dir);
int sc3k_host_find_manifest(const char *cli, char *out, size_t n);
typedef struct {
    char name[64];
    char guest_path[260];
    char pe_path[1024];
    uint32_t base, span, entry, rsrc_rva, rsrc_size;
    int is_main;
} sc3k_manifest_entry_t;
int sc3k_host_load_manifest(const char *path, sc3k_manifest_entry_t *out, int max);
int sc3k_host_cli_to_config(int argc, char **argv, sc3k_config_t *cfg);
int sc3k_host_hotkey(uint32_t scancode, uint32_t mod);
int sc3k_host_open_log(const char *dir);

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

/* ---- link stubs: what the full host gets from kernel32_crt.c, Metal, the input module ---- */

volatile int hle_suspend_pending;
void hle_thread_checkpoint(void) {}
static int g_keys_to_guest, g_photos;
void sc3k_input_handle_sdl_event(const void *ev) {
    const SDL_Event *e = ev;
    g_keys_to_guest += e->type == SDL_EVENT_KEY_DOWN || e->type == SDL_EVENT_KEY_UP;
}
uint8_t *sc3k_metal_capture_rgba8(sc3k_metal_presenter_t *p, int *w, int *h) {
    (void)p, (void)w, (void)h;
    return NULL;
}
void sc3k_macos_photo_save(uint8_t *rgba, int w, int h) {
    (void)rgba, (void)w, (void)h;
    g_photos++;
}
void sc3k_metal_set_drawable_size(sc3k_metal_presenter_t *p, int w, int h) {
    (void)p, (void)w, (void)h;
}
static sc3k_content_result_t g_reported;
static int g_reports;
void sc3k_macos_ui_content_report(const sc3k_content_result_t *result) {
    g_reported = *result;
    g_reports++;
}
static int g_city_is_open, g_opens, g_open_replace, g_asks, g_open_refused;
static char g_open_name[256], g_ask_name[256];
int sc3k_game_city_open(void) {
    return g_city_is_open;
}
int sc3k_game_open_city(const char *file_name, int replace) {
    if (g_open_refused) return 0;
    snprintf(g_open_name, sizeof g_open_name, "%s", file_name);
    g_open_replace = replace;
    g_opens++;
    return 1;
}
void sc3k_macos_ui_ask_open_city(const char *file_name) {
    snprintf(g_ask_name, sizeof g_ask_name, "%s", file_name);
    g_asks++;
}
static int g_resizes, g_viewport_queries;
void sc3k_ddraw_bridge_notify_resize(void) {
    g_resizes++;
}
void sc3k_metal_set_scale_mode(sc3k_metal_presenter_t *p, sc3k_scale_mode_t m) {
    (void)p, (void)m;
}
void sc3k_metal_set_sharpness(sc3k_metal_presenter_t *p, float s) {
    (void)p, (void)s;
}
void sc3k_metal_set_vector_glyphs(sc3k_metal_presenter_t *p, int enabled) {
    (void)p, (void)enabled;
}
void sc3k_metal_get_viewport(sc3k_metal_presenter_t *p, int *vx, int *vy, int *vw, int *vh) {
    g_viewport_queries += p == NULL;
    *vx = *vy = *vw = *vh = 0;
}

/* ---- the guest image: VC6 EH tables in module 0, SEH handlers in module 7 ---- */

#define MOD_STEP 0x30000u
#define MOD_SIZE 0x20000u
#define MOD0 0x00400000u
#define MOD7 (MOD0 + 7u * MOD_STEP)
#define CXX_STUB (MOD0 + 0x1000u)
#define FUNCINFO (MOD0 + 0x1100u)
#define UNWINDMAP (MOD0 + 0x1200u)
#define TRYMAP (MOD0 + 0x1300u)
#define HANDLERS (MOD0 + 0x1400u)
#define TD_INT (MOD0 + 0x1500u)
#define TD_FOO (MOD0 + 0x1540u)
#define THROWINFO (MOD0 + 0x1600u)
#define CTA (MOD0 + 0x1700u)
#define CT_INT (MOD0 + 0x1800u)
#define THROWN (MOD0 + 0x1900u)
#define THROW_ARGS (MOD0 + 0x1A00u)
#define DTOR_VA (MOD0 + 0x2000u)
#define CATCH_VA (MOD0 + 0x2100u)
#define CATCH_FOO_VA (MOD0 + 0x2180u)
#define CONT_CATCH (MOD0 + 0x3000u)
#define EXCEPT_H (MOD7 + 0x0100u)
#define FINALLY_H (MOD7 + 0x0200u)
#define CONTINUE_H (MOD7 + 0x0300u)
#define EXCEPT_BLOCK (MOD7 + 0x1000u)

static struct {
    int dtor_calls, finally_unwinds, finally_searches, foo_catches, unhandled;
    uint32_t caught, seen_code, seen_addr, last_unhandled;
    int order[8], norder;
} g_ev;

static uint32_t arg(int i) {
    return MEM32(g_esp + 4u + 4u * (uint32_t)i);
}
static void ret(void) {
    g_esp += 4;
}

static void f_dtor(void) {
    g_ev.dtor_calls++;
    g_ev.order[g_ev.norder++ % 8] = 2;
    ret();
}
static void f_catch(void) {
    g_ev.caught = MEM32(g_ebp - 0x14u);
    g_eax = CONT_CATCH;
    ret();
}
static void f_catch_foo(void) {
    g_ev.foo_catches++;
    g_eax = CONT_CATCH;
    ret();
}
static void f_except(void) {
    uint32_t er = arg(0), frame = arg(1);
    g_eax = 1;
    if (!(MEM32(er + 4) & 2u)) {
        g_ev.seen_code = MEM32(er);
        sc3k_eh_rtl_unwind(frame, 0, er, 0);
        g_ebp = frame + 0x10u;
        recomp_eh_jump_hook(EXCEPT_BLOCK);
    }
    ret();
}
static void f_finally(void) {
    uint32_t er = arg(0);
    if (MEM32(er + 4) & 2u)
        g_ev.finally_unwinds++, g_ev.order[g_ev.norder++ % 8] = 1;
    else
        g_ev.finally_searches++;
    g_eax = 1;
    ret();
}
static void f_continue(void) {
    uint32_t er = arg(0);
    g_ev.seen_code = MEM32(er), g_ev.seen_addr = MEM32(er + 0x0C);
    g_eax = 0;
    ret();
}

const recomp_dispatch_entry_t recomp_dispatch_table[] = {
    {DTOR_VA, f_dtor},    {CATCH_VA, f_catch},    {CATCH_FOO_VA, f_catch_foo},
    {EXCEPT_H, f_except}, {FINALLY_H, f_finally}, {CONTINUE_H, f_continue},
};
const uint32_t recomp_dispatch_count = sizeof recomp_dispatch_table / sizeof recomp_dispatch_table[0];

static void put32(uint32_t va, const uint32_t *v, int n) {
    for (int i = 0; i < n; i++)
        MEM32(va + 4u * (uint32_t)i) = v[i];
}

static void build_image(void) {
    CHECK(hle_vm_reserve(MOD0, MOD_SIZE) == MOD0 && hle_vm_reserve(MOD7, MOD_SIZE) == MOD7, "map modules 0 and 7");
    uint8_t stub[6] = {0xB8, 0, 0, 0, 0, 0xE9};
    uint32_t fi = FUNCINFO;
    memcpy(stub + 1, &fi, 4);
    memcpy((void *)ADDR(CXX_STUB), stub, sizeof stub);
    put32(FUNCINFO, (const uint32_t[]){0x19930520u, 2, UNWINDMAP, 1, TRYMAP}, 5);
    put32(UNWINDMAP, (const uint32_t[]){0xFFFFFFFFu, 0, 0, DTOR_VA}, 4);
    put32(TRYMAP, (const uint32_t[]){0, 1, 2, 2, HANDLERS}, 5);
    put32(HANDLERS, (const uint32_t[]){0, TD_FOO, 0, CATCH_FOO_VA, 0, TD_INT, (uint32_t)-0x14, CATCH_VA}, 8);
    put32(TD_INT, (const uint32_t[]){0, 0}, 2);
    memcpy((void *)ADDR(TD_INT + 8), ".H", 3);
    memcpy((void *)ADDR(TD_FOO + 8), ".?AVfoo@@", 10);
    put32(THROWINFO, (const uint32_t[]){0, 0, 0, CTA}, 4);
    put32(CTA, (const uint32_t[]){1, CT_INT}, 2);
    put32(CT_INT, (const uint32_t[]){1, TD_INT, 0, 0xFFFFFFFFu, 0, 4, 0}, 7);
    MEM32(THROWN) = 42;
    put32(THROW_ARGS, (const uint32_t[]){0x19930520u, THROWN, THROWINFO}, 3);
}

static void test_modules(void) {
    char name[32];
    for (uint32_t i = 0; i < 41; i++) {
        snprintf(name, sizeof name, "MOD%02u.DLL", i);
        sc3k_eh_register_module(MOD0 + i * MOD_STEP, MOD_SIZE, name);
    }
    int ok = 1;
    for (uint32_t i = 0; i < 41; i++) {
        uint32_t b = MOD0 + i * MOD_STEP;
        ok = ok && sc3k_eh_addr_in_code(b, 1) && sc3k_eh_addr_in_code(b + MOD_SIZE - 1, 1) &&
             sc3k_eh_addr_in_code(b, MOD_SIZE) && !sc3k_eh_addr_in_code(b + MOD_SIZE, 1) &&
             !sc3k_eh_addr_in_code(b + MOD_SIZE - 4, 8) && !sc3k_eh_addr_in_code(b - 1, 1);
    }
    CHECK(ok, "41 modules: inside, last byte, whole span, gaps and straddles");
    uint32_t last_end = MOD0 + 40u * MOD_STEP + MOD_SIZE;
    CHECK(last_end <= 0x00DB0000u, "test layout stays inside the dense span (0x%08X)", last_end);
    CHECK(!sc3k_eh_addr_in_code(0, 4) && !sc3k_eh_addr_in_code(0xFFFFFFF0u, 0x20) &&
              !sc3k_eh_addr_in_code(0x003FFFFFu, 2),
          "null, wrap-around and below-the-first-module");
    sc3k_eh_register_module(MOD0 + MOD_SIZE - 0x1000u, 0x12000u, "OVERLAP.DLL");
    CHECK(!sc3k_eh_addr_in_code(MOD0 + MOD_SIZE + 0x100u, 1), "an overlapping registration is ignored");
    sc3k_eh_register_module(0x00D00000u, 0, "EMPTY.DLL");
    CHECK(!sc3k_eh_addr_in_code(0x00D00000u, 1), "an empty registration is ignored");
    uint32_t rva = 0;
    const char *m = sc3k_eh_module_of(MOD0 + 17u * MOD_STEP + 0x1234u, &rva);
    CHECK(m && !strcmp(m, "MOD17.DLL") && rva == 0x1234u, "module_of: %s+0x%X", m ? m : "?", rva);
    for (uint32_t i = 0; i < 87; i++)
        sc3k_eh_register_module(0x01000000u + i * 0x10000u, 0x8000u, "FILL.DLL");
    CHECK(sc3k_eh_addr_in_code(0x01000000u + 86u * 0x10000u, 4), "128th module registered");
    sc3k_eh_register_module(0x02000000u, 0x8000u, "SPILL.DLL");
    CHECK(!sc3k_eh_addr_in_code(0x02000000u, 4), "the 129th module is refused");
}

static int g_thread_sig;
static void *probe_thread(void *arg) {
    sc3k_eh_thread_init();
    g_thread_sig = sc3k_eh_probe(*(uint32_t *)arg, 1, 0);
    return NULL;
}

static void test_faults(void) {
    long page = getpagesize();
    CHECK(page == 16384, "host page size %ld", page);
    uint32_t va = hle_vm_reserve(0x30000000u, 0x10000u);
    CHECK(va == 0x30000000u, "reserve 64 KB of guest memory");
    CHECK(mprotect((void *)ADDR(va + 0x4000u), 0x4000, PROT_NONE) == 0, "guard page");
    CHECK(mprotect((void *)ADDR(va + 0x8000u), 0x4000, PROT_READ) == 0, "read-only page");
    CHECK(sc3k_eh_probe(va, 0x4000u, 1) == 0, "a writable page probes clean");
    int sig = sc3k_eh_probe(va + 0x3FFFu, 2, 0);
    CHECK(sig == SIGBUS, "a read across the 16 KB boundary into PROT_NONE is SIGBUS (got %d)", sig);
    CHECK(sc3k_eh_probe(va + 0x8000u, 0x4000u, 0) == 0, "a read-only page reads");
    sig = sc3k_eh_probe(va + 0xBFFFu, 1, 1);
    CHECK(sig == SIGBUS || sig == SIGSEGV, "a write to a read-only page faults (got %d)", sig);
    sig = sc3k_eh_probe(va + 0x10000u, 4, 0);
    CHECK(sig == SIGBUS || sig == SIGSEGV, "past the reservation faults (got %d)", sig);
    CHECK(sc3k_eh_probe(0xFFFFFFF0u, 0x20, 0) != 0, "a wrapping range is refused");
    int recovered = 0;
    for (int i = 0; i < 2000; i++)
        recovered += sc3k_eh_probe(va + 0x4000u + (uint32_t)(i % 16) * 1024u, 1, i % 2) != 0;
    CHECK(recovered == 2000, "2000 consecutive fault recoveries (%d)", recovered);
    CHECK(sc3k_eh_probe(va + 0xC000u, 0x4000u, 1) == 0, "the alternate stack is still sound after recoveries");
    uint32_t bad = va + 0x4000u;
    pthread_t t;
    pthread_create(&t, NULL, probe_thread, &bad);
    pthread_join(t, NULL);
    CHECK(g_thread_sig == SIGBUS, "recovery on a second thread (got %d)", g_thread_sig);
}

/* A VC6 ebp frame: push ebp; mov ebp, esp; sub esp, 0x40; [ebp-0x10] = esp. */
typedef struct {
    uint32_t entry_esp, ebp, esp;
} frame_t;
static frame_t prologue(void) {
    frame_t f;
    f.entry_esp = g_esp;
    PUSH32(g_esp, g_ebp);
    f.ebp = g_ebp = g_esp;
    f.esp = g_esp = g_ebp - 0x40u;
    MEM32(g_ebp - 0x10u) = g_esp;
    return f;
}
static void epilogue(const frame_t *f) {
    g_esp = f->ebp;
    g_ebp = MEM32(g_esp);
    g_esp = f->entry_esp;
}
static void push_rec(uint32_t rec, uint32_t handler) {
    MEM32(rec) = MEM32(g_fs_base);
    MEM32(rec + 4) = handler;
    MEM32(g_fs_base) = rec;
}

static void test_cxx(void) {
    memset(&g_ev, 0, sizeof g_ev);
    uint32_t outer_esp = g_esp, outer_ebp = g_ebp, chain = MEM32(g_fs_base);
    frame_t fr = prologue();
    uint32_t rec = fr.ebp - 12u, inner = fr.ebp - 0x30u;
    push_rec(rec, CXX_STUB);
    MEM32(rec + 8) = 1;
    push_rec(inner, FINALLY_H);
    static const uint32_t conts[] = {CONT_CATCH, 0};
    recomp_ehframe_t f;
    memset(&f, 0, sizeof f);
    f.entry_esp = fr.entry_esp, f.func = MOD0 + 0x2800u, f.off = 4, f.resume_at = conts;
    recomp_eh_push(&f);
    if (setjmp(f.jb)) {
        CHECK(f.resume == CONT_CATCH && g_eax == CONT_CATCH, "catch continues at 0x%08X", f.resume);
        CHECK(g_ebp == fr.ebp && g_esp == fr.esp, "frame registers restored (ebp 0x%08X esp 0x%08X)", g_ebp, g_esp);
        CHECK(g_ev.caught == 42 && g_ev.foo_catches == 0, "catch(int) bound 42; catch(foo&) skipped");
        CHECK(g_ev.finally_searches == 1 && g_ev.finally_unwinds == 1 && g_ev.dtor_calls == 1,
              "search pass, then unwind: finally %d/%d, dtor %d", g_ev.finally_searches, g_ev.finally_unwinds,
              g_ev.dtor_calls);
        CHECK(g_ev.norder == 2 && g_ev.order[0] == 1 && g_ev.order[1] == 2, "inner frames unwind before locals");
        CHECK(MEM32(g_fs_base) == rec && MEM32(rec + 8) == 2, "fs:[0] at the catching frame, state past the try");
        MEM32(g_fs_base) = MEM32(rec);
        recomp_eh_pop(&f);
        epilogue(&fr);
        CHECK(g_esp == outer_esp && g_ebp == outer_ebp && MEM32(g_fs_base) == chain, "caller state intact");
        return;
    }
    sc3k_eh_raise_exception(0xE06D7363u, 1, 3, THROW_ARGS);
    CHECK(0, "a caught C++ throw returned");
}

static void test_seh(void) {
    memset(&g_ev, 0, sizeof g_ev);
    uint32_t chain = MEM32(g_fs_base);
    frame_t fr = prologue();
    uint32_t rec = fr.ebp - 0x10u, inner = fr.ebp - 0x30u;
    push_rec(rec, EXCEPT_H);
    push_rec(inner, FINALLY_H);
    static const uint32_t conts[] = {EXCEPT_BLOCK, 0};
    recomp_ehframe_t f;
    memset(&f, 0, sizeof f);
    f.entry_esp = fr.entry_esp, f.func = MOD7 + 0x800u, f.off = 4, f.resume_at = conts;
    recomp_eh_push(&f);
    CHECK(recomp_eh_owner(fr.esp) == &f, "guest longjmp finds the owning body");
    if (setjmp(f.jb)) {
        CHECK(f.resume == EXCEPT_BLOCK && g_ev.seen_code == 0xC0000005u, "__except entered for 0x%08X", g_ev.seen_code);
        CHECK(g_ev.finally_searches == 1 && g_ev.finally_unwinds == 1, "RtlUnwind ran the inner __finally");
        CHECK(MEM32(g_fs_base) == rec, "RtlUnwind popped down to the target frame");
        MEM32(g_fs_base) = MEM32(rec);
        recomp_eh_pop(&f);
        epilogue(&fr);
        CHECK(MEM32(g_fs_base) == chain, "chain restored");
        return;
    }
    sc3k_eh_raise_exception(0xC0000005u, 0, 0, 0);
    CHECK(0, "a handled access violation returned");
}

static void record_unhandled(uint32_t code, uint32_t flags, uint32_t nargs, uint32_t args_va) {
    (void)flags, (void)nargs, (void)args_va;
    g_ev.unhandled++, g_ev.last_unhandled = code;
}

static void test_continue_and_unhandled(void) {
    memset(&g_ev, 0, sizeof g_ev);
    sc3k_eh_unhandled_hook = record_unhandled;
    uint32_t chain = MEM32(g_fs_base);
    frame_t fr = prologue();
    push_rec(fr.ebp - 0x10u, CONTINUE_H);
    g_eax = 0x1234u;
    uint32_t esp = g_esp;
    sc3k_eh_raise_exception(0x80000001u, 0, 0, 0);
    CHECK(g_ev.seen_code == 0x80000001u && !g_ev.unhandled && g_eax == 0x1234u && g_esp == esp,
          "ContinueExecution returns to the raiser with registers intact");
    sc3k_eh_raise_exception(0x80000002u, 1, 0, 0);
    CHECK(g_ev.unhandled == 1 && g_ev.last_unhandled == 0x80000002u, "a continued noncontinuable is unhandled");
    recomp_trap_hook(0x80000003u, MOD7 + 0x4444u);
    CHECK(g_ev.seen_code == 0x80000003u && g_ev.seen_addr == MOD7 + 0x4444u, "trap dispatched with its address");
    MEM32(g_fs_base) = chain;
    epilogue(&fr);
    g_ev.unhandled = 0;
    sc3k_eh_raise_exception(0x406D1388u, 0, 0, 0);
    CHECK(!g_ev.unhandled, "SetThreadName notification ignored");
    sc3k_eh_raise_exception(0xE06D7363u, 1, 3, THROW_ARGS);
    CHECK(g_ev.unhandled == 1, "a throw with no frames reaches the unhandled hook");
    sc3k_eh_unhandled_hook = NULL;
}

static void write_file(const char *path, const char *text) {
    FILE *f = fopen(path, "w");
    if (f) fputs(text, f), fclose(f);
}

static void test_manifest(const char *dir) {
    char path[1024], found[1024];
    sc3k_manifest_entry_t m[8];
    snprintf(path, sizeof path, "%s/modules_manifest.tsv", dir);
    write_file(path,
               "name\tguest_path\tpe_relpath\tbase_hex\tspan_hex\tentry_hex\trsrc_rva_hex\trsrc_size_hex\tis_main\n"
               "SC3U.exe\tC:\\Apps\\SC3U.exe\tpe/SC3U.exe\t0x00400000\t0x11B000\t0x004A2B30\t0x110000\t0xA000\t1\n"
               "# comment\n\n"
               "MSVCRT.DLL\tC:\\Apps\\MSVCRT.DLL\tpe/MSVCRT.DLL\t0x00520000\t0x2D000\t0\t0x2A000\t0x400\t0\n"
               "UV.DLL\tC:\\Apps\\UV.DLL\t/abs/UV.DLL\t00550000\t1C000\t00551000\t0\t0\t0\n");
    int n = sc3k_host_load_manifest(path, m, 8);
    char want[1100];
    snprintf(want, sizeof want, "%s/pe/SC3U.exe", dir);
    CHECK(n == 3, "manifest rows: %d", n);
    CHECK(n == 3 && m[0].is_main && m[0].base == 0x00400000u && m[0].entry == 0x004A2B30u &&
              m[0].rsrc_size == 0xA000u && !strcmp(m[0].pe_path, want) &&
              !strcmp(m[0].guest_path, "C:\\Apps\\SC3U.exe"),
          "main row parsed, pe path relative to the manifest");
    CHECK(n == 3 && !strcmp(m[2].pe_path, "/abs/UV.DLL") && m[2].base == 0x00550000u && !m[2].is_main,
          "absolute pe path and bare hex");
    CHECK(sc3k_host_load_manifest(path, m, 2) == -1, "capacity overflow rejected");
    static const char *const bad[] = {
        "A\tg\tp\t0x00400000\t0x1000\t0\t0\t0\t1\nB\tg\tp\t0x00400000\t0x1000\t0\t0\t0\t0\n",
        "A\tg\tp\t0x00400000\t0x1000\t0\t0\t0\t1\nB\tg\tp\t0x00410000\t0x1000\t0\t0\t0\t1\n",
        "A\tg\tp\t0x00400000\t0x1000\t0\t0\t0\t0\n",
        "A\tg\tp\t0x00401000\t0x1000\t0\t0\t0\t1\n",
        "A\tg\tp\t0x0040000Z\t0x1000\t0\t0\t0\t1\n",
        "A\tg\tp\t0x00400000\t0x1000\t0\t0\t1\n",
        "A\tg\tp\t0x00400000\t0x1000\t0x00500000\t0\t0\t1\n",
        "A\tg\tp\t0x00400000\t0\t0\t0\t0\t1\n",
        "A\tg\tp\t0x00400000\t0x1000\t0\t0\t0\t2\n",
    };
    static const char *const why[] = {"overlap",        "two mains",          "no main",    "unaligned base", "bad hex",
                                      "missing column", "entry outside span", "empty span", "is_main 2"};
    char bpath[1100];
    snprintf(bpath, sizeof bpath, "%s/bad.tsv", dir);
    for (size_t i = 0; i < sizeof bad / sizeof *bad; i++) {
        write_file(bpath, bad[i]);
        CHECK(sc3k_host_load_manifest(bpath, m, 8) == -1, "rejects: %s", why[i]);
    }
    CHECK(sc3k_host_load_manifest("/nonexistent/modules_manifest.tsv", m, 8) == -1, "missing file");
    setenv("SC3K_MANIFEST", "/env/manifest.tsv", 1);
    CHECK(sc3k_host_find_manifest("/cli/manifest.tsv", found, sizeof found) && !strcmp(found, "/cli/manifest.tsv"),
          "--manifest wins");
    CHECK(sc3k_host_find_manifest(NULL, found, sizeof found) && !strcmp(found, "/env/manifest.tsv"),
          "SC3K_MANIFEST next");
    unsetenv("SC3K_MANIFEST");
}

static int g_ran;
static void mark_ran(void *ud) {
    g_ran = *(int *)ud;
}

static void test_host_services(const char *dir) {
    char game[1024], user[1024];
    snprintf(game, sizeof game, "%s", dir);
    snprintf(user, sizeof user, "%s/user/nested/", dir);
    sc3k_host_set_dirs(game, user);
    struct stat st;
    CHECK(stat(sc3k_user_dir(), &st) == 0 && S_ISDIR(st.st_mode), "user dir created: %s", sc3k_user_dir());
    size_t n = strlen(sc3k_user_dir());
    CHECK(n && sc3k_user_dir()[n - 1] != '/' && strstr(sc3k_user_dir(), "user/nested"), "user dir normalised");
    CHECK(sc3k_game_dir()[0] == '/', "game dir absolute: %s", sc3k_game_dir());
    int v = 7;
    sc3k_host_run_on_main(mark_ran, &v);
    CHECK(g_ran == 7, "run_on_main without SDL runs inline");
    CHECK(sc3k_host_sdl_window(0) == NULL && sc3k_host_guest_hwnd(NULL) == 0, "no window mapping without a window");
    CHECK(!sc3k_host_is_headless(), "headless off by default");
    sc3k_host_set_cursor_argb(NULL, 32, 32, 0, 0);
    sc3k_host_set_default_cursor();
}

static int file_has(const char *path, const char *want) {
    char buf[256] = {0};
    FILE *f = fopen(path, "r");
    if (!f) return 0;
    const size_t r = fread(buf, 1, sizeof buf - 1, f);
    fclose(f);
    buf[r] = 0;
    return strstr(buf, want) != NULL;
}

/* stderr on /dev/null (a Finder launch) goes to <dir>/latest.log; the run before it becomes previous.log. */
static void test_log_file(const char *dir) {
    char logs[1024], latest[1100], previous[1100], plain[1100];
    snprintf(logs, sizeof logs, "%s/Logs/Te Taone 3000", dir);
    snprintf(latest, sizeof latest, "%s/latest.log", logs);
    snprintf(previous, sizeof previous, "%s/previous.log", logs);
    snprintf(plain, sizeof plain, "%s/redirected.log", dir);
    fflush(stderr);
    const int saved = dup(STDERR_FILENO);
    const int file = open(plain, O_WRONLY | O_CREAT | O_TRUNC, 0644);
    if (saved < 0 || file < 0 || dup2(file, STDERR_FILENO) < 0) {
        CHECK(0, "cannot redirect stderr for the log test");
        return;
    }
    close(file);
    const int kept = sc3k_host_open_log(logs);
    const int kept_away = access(latest, F_OK) != 0;
    int runs = 0;
    for (int i = 0; i < 2; i++) {
        const int nul = open("/dev/null", O_WRONLY);
        if (nul < 0 || dup2(nul, STDERR_FILENO) < 0) break;
        close(nul);
        if (!i && sc3k_host_open_log(NULL)) runs = -100;
        runs += sc3k_host_open_log(logs);
        fprintf(stderr, "%s run\n", i ? "second" : "first");
        fflush(stderr);
    }
    dup2(saved, STDERR_FILENO);
    close(saved);
    CHECK(!kept && kept_away, "a redirected stderr stays where the user sent it");
    CHECK(runs == 2, "stderr on /dev/null opens the log file, and no directory opens nothing (%d)", runs);
    CHECK(file_has(latest, "second run") && !file_has(latest, "first run"), "latest.log holds this run");
    CHECK(file_has(previous, "first run"), "previous.log holds the run before");
    unlink(latest), unlink(previous), unlink(plain);
    rmdir(logs);
    snprintf(logs, sizeof logs, "%s/Logs", dir);
    rmdir(logs);
}

static int cli(sc3k_config_t *cfg, const char *a0, const char *a1, const char *a2) {
    char *argv[4] = {(char *)"TeTaone3000", (char *)a0, (char *)a1, (char *)a2};
    int argc = 1 + (a0 != NULL) + (a1 != NULL) + (a2 != NULL);
    return sc3k_host_cli_to_config(argc, argv, cfg);
}

static void test_cli(void) {
    sc3k_config_t cfg;
    sc3k_config_defaults(&cfg);
    CHECK(cli(&cfg, "--fullscreen", "--sharpness", "0.8") == 1 && cfg.fullscreen == 1 && cfg.sharpness > 0.79f &&
              cfg.sharpness < 0.81f,
          "--fullscreen --sharpness 0.8");
    CHECK(cli(&cfg, "--fullscreen", "--windowed", NULL) == 1 && cfg.fullscreen == 0, "last of --fullscreen/--windowed");
    CHECK(cli(&cfg, "--map-size", "1000", NULL) == 1 && cfg.big_city_size == 1024 && cfg.big_city_enabled,
          "--map-size snaps to 1024 (%d)", cfg.big_city_size);
    CHECK(cli(&cfg, "--map-size", "256", NULL) == 1 && cfg.big_city_size == 256 && !cfg.big_city_enabled,
          "--map-size 256 is the stock map");
    CHECK(cli(&cfg, "--no-modern-camera", "--no-gpu-glyphs", "--no-gpu-thread") == 1 && !cfg.modern_camera &&
              !cfg.gpu_glyphs && !cfg.gpu_thread,
          "--no-modern-camera --no-gpu-glyphs --no-gpu-thread");
    CHECK(cli(&cfg, "--modern-camera", NULL, NULL) == 1 && cfg.modern_camera, "--modern-camera");
    CHECK(cli(&cfg, "--scale-mode", "integer", NULL) == 1 && cfg.scale_mode == SC3K_SCALE_INTEGER, "--scale-mode");
    sc3k_config_t before = cfg;
    CHECK(cli(&cfg, "--sharpness", "1.5", NULL) == -1 && cfg.sharpness == before.sharpness, "--sharpness > 1");
    CHECK(cli(&cfg, "--sharpness", "nan", NULL) == -1, "--sharpness nan");
    CHECK(cli(&cfg, "--map-size", "9000", NULL) == -1 && cli(&cfg, "--map-size", "5x", NULL) == -1, "bad --map-size");
    CHECK(cli(&cfg, "--fps-cap", "-1", NULL) == -1, "bad --fps-cap");
    CHECK(cli(&cfg, "--fps-cap", "auto", NULL) == 1 && cfg.fps_cap == SC3K_FPS_AUTO, "--fps-cap auto");
    CHECK(cli(&cfg, "--fps-cap", "display", NULL) == 1 && cfg.fps_cap == SC3K_FPS_DISPLAY, "--fps-cap display");
    CHECK(cli(&cfg, "--fps-cap", "50", NULL) == 1 && cfg.fps_cap == 50, "numeric --fps-cap remains supported");
    CHECK(cli(&cfg, "--bogus", NULL, NULL) == -1 && cli(&cfg, "--help", NULL, NULL) == 0, "unknown option / --help");
}

static void test_fullscreen_and_hotkeys(void) {
    sc3k_config_t *cfg = sc3k_config_global();
    sc3k_config_defaults(cfg);
    int r0 = g_resizes;
    sc3k_host_set_fullscreen(5);
    CHECK(sc3k_host_is_fullscreen() == 1 && cfg->fullscreen == 1, "set_fullscreen normalises to 1");
    sc3k_host_toggle_fullscreen();
    CHECK(sc3k_host_is_fullscreen() == 0 && cfg->fullscreen == 0, "toggle leaves fullscreen");
    CHECK(g_resizes == r0 + 2, "each fullscreen change notifies the presenter (%d)", g_resizes - r0);
    cfg->fullscreen = 1;
    sc3k_host_apply_live_settings();
    CHECK(sc3k_host_is_fullscreen() == 1, "apply_live_settings follows cfg->fullscreen");
    cfg->fullscreen = 0;
    sc3k_host_apply_live_settings();
    CHECK(sc3k_host_is_fullscreen() == 0 && g_resizes == r0 + 4, "apply_live_settings resizes once per apply");
    int vx = 1, vy = 1, vw = 1, vh = 1, dw = 1, dh = 1;
    CHECK(sc3k_host_get_viewport(&vx, &vy, &vw, &vh, &dw, &dh) == 0 && !vw && !vh && !dw && !dh,
          "viewport without a presenter is empty");
    sc3k_host_open_settings();

    CHECK(sc3k_host_hotkey(SDL_SCANCODE_RETURN, SDL_KMOD_LGUI) == 1, "Cmd+Return");
    CHECK(sc3k_host_hotkey(SDL_SCANCODE_RETURN, SDL_KMOD_RALT) == 1, "Alt+Return");
    CHECK(sc3k_host_hotkey(SDL_SCANCODE_F11, 0) == 1, "F11");
    CHECK(sc3k_host_hotkey(SDL_SCANCODE_COMMA, SDL_KMOD_RGUI) == 2, "Cmd+,");
    CHECK(sc3k_host_hotkey(SDL_SCANCODE_RETURN, 0) == 0 && sc3k_host_hotkey(SDL_SCANCODE_COMMA, SDL_KMOD_ALT) == 0 &&
              sc3k_host_hotkey(SDL_SCANCODE_RETURN, SDL_KMOD_CTRL) == 0,
          "plain Return / Alt+, / Ctrl+Return reach the guest");
}

static void push_key(Uint32 type, SDL_Scancode sc, SDL_Keymod mod) {
    SDL_Event ev;
    memset(&ev, 0, sizeof ev);
    ev.type = type;
    ev.key.scancode = sc;
    ev.key.mod = mod;
    SDL_PushEvent(&ev);
}

/* Cmd+T belongs to the host only while photo mode is on; switched off, the game gets the key as it always did. */
static void test_photo_hotkey(void) {
    sc3k_config_t *cfg = sc3k_config_global();
    cfg->photo_enabled = 1;
    CHECK(sc3k_host_hotkey(SDL_SCANCODE_T, SDL_KMOD_LGUI) == 3 && sc3k_host_hotkey(SDL_SCANCODE_T, SDL_KMOD_RGUI) == 3,
          "Cmd+T is the photo key");
    CHECK(sc3k_host_hotkey(SDL_SCANCODE_T, 0) == 0 && sc3k_host_hotkey(SDL_SCANCODE_T, SDL_KMOD_SHIFT) == 0 &&
              sc3k_host_hotkey(SDL_SCANCODE_T, SDL_KMOD_CTRL) == 0 &&
              sc3k_host_hotkey(SDL_SCANCODE_Y, SDL_KMOD_GUI) == 0,
          "typing t, T, Ctrl+T and Cmd+Y reach the guest");
    CHECK(SDL_InitSubSystem(SDL_INIT_EVENTS), "SDL events for the photo key test");
    sc3k_host_pump_events();
    int keys = g_keys_to_guest, photos = g_photos;
    push_key(SDL_EVENT_KEY_DOWN, SDL_SCANCODE_T, SDL_KMOD_LGUI);
    push_key(SDL_EVENT_KEY_UP, SDL_SCANCODE_T, SDL_KMOD_LGUI);
    sc3k_host_pump_events();
    CHECK(g_photos == photos + 1 && g_keys_to_guest == keys, "Cmd+T takes one photo; press and release are swallowed");
    sc3k_host_photo_key();
    CHECK(g_photos == photos + 1, "the menu's report of the same press takes no second photo");
    SDL_Delay(350);
    sc3k_host_photo_key();
    CHECK(g_photos == photos + 2, "a later press from the menu takes the next one");
    SDL_Delay(350);
    photos = g_photos - 1;
    push_key(SDL_EVENT_KEY_DOWN, SDL_SCANCODE_T, SDL_KMOD_NONE);
    push_key(SDL_EVENT_KEY_UP, SDL_SCANCODE_T, SDL_KMOD_NONE);
    sc3k_host_pump_events();
    CHECK(g_photos == photos + 1 && g_keys_to_guest == keys + 2, "a plain t is the game's");

    cfg->photo_enabled = 0;
    CHECK(sc3k_host_hotkey(SDL_SCANCODE_T, SDL_KMOD_LGUI) == 0, "photo mode off: Cmd+T is no host key");
    push_key(SDL_EVENT_KEY_DOWN, SDL_SCANCODE_T, SDL_KMOD_LGUI);
    push_key(SDL_EVENT_KEY_UP, SDL_SCANCODE_T, SDL_KMOD_LGUI);
    sc3k_host_pump_events();
    CHECK(g_photos == photos + 1 && g_keys_to_guest == keys + 4, "and both events go to the game, no photo taken");
    sc3k_host_take_photo();
    CHECK(g_photos == photos + 1, "nor does the menu's entry point take one");
    cfg->photo_enabled = 1;
    SDL_QuitSubSystem(SDL_INIT_EVENTS);
}

/* A drop on the window and a Finder "open with" both reach the host as SDL drop events. */
static void drop(const char *const *paths, int n) {
    SDL_Event ev;
    memset(&ev, 0, sizeof ev);
    ev.type = SDL_EVENT_DROP_FILE;
    for (int i = 0; i < n; i++) {
        ev.drop.data = paths[i];
        SDL_PushEvent(&ev);
    }
    ev.type = SDL_EVENT_DROP_COMPLETE;
    ev.drop.data = NULL;
    SDL_PushEvent(&ev);
    sc3k_host_pump_events();
}

static const char *make_file(const char *dir, const char *name, const char *text) {
    static char paths[4][1024];
    static int next;
    char *p = paths[next++ % 4];
    snprintf(p, sizeof paths[0], "%s/%s", dir, name);
    FILE *f = fopen(p, "wb");
    if (f) fputs(text, f), fclose(f);
    return p;
}

static void test_drop_installs_content(const char *dir) {
    static char user[1024], dest[1100];
    snprintf(user, sizeof user, "%s/drop_user", dir);
    sc3k_host_set_dirs(dir, user);
    CHECK(SDL_InitSubSystem(SDL_INIT_EVENTS), "SDL events for the drop test");
    const char *city = make_file(dir, "Dropped Town.sc3", "city"), *other = make_file(dir, "Other Town.sc3", "other");
    const char *terrain = make_file(dir, "Hills.sct", "hills");

    drop(&city, 1);
    snprintf(dest, sizeof dest, "%s/overlay/SC3K/Cities/Dropped Town.sc3", sc3k_user_dir());
    CHECK(access(dest, R_OK) == 0, "a lone dropped city is in the user overlay");
    CHECK(g_opens == 1 && !strcmp(g_open_name, "Dropped Town.sc3") && !g_open_replace && !g_asks && !g_reports,
          "with no city open it is opened at once, without a report");
    drop(&city, 1);
    CHECK(g_opens == 2 && !strcmp(g_open_name, "Dropped Town.sc3"), "a city that is already installed opens too");

    g_city_is_open = 1;
    drop(&other, 1);
    snprintf(dest, sizeof dest, "%s/overlay/SC3K/Cities/Other Town.sc3", sc3k_user_dir());
    CHECK(access(dest, R_OK) == 0 && g_opens == 2 && g_asks == 1 && !strcmp(g_ask_name, "Other Town.sc3") && !g_reports,
          "while a city is open the player is asked; nothing loads by itself");
    g_city_is_open = 0;

    g_open_refused = 1;
    drop(&other, 1);
    CHECK(g_opens == 2 && g_reports == 1 && g_reported.already == 1, "a city the game cannot be handed is reported");
    g_open_refused = 0;

    const char *two[2] = {city, other};
    drop(two, 2);
    CHECK(g_opens == 2 && g_asks == 1 && g_reports == 2 && g_reported.already == 2,
          "two cities are installed and reported, never opened");
    drop(&terrain, 1);
    CHECK(g_opens == 2 && g_reports == 3 && g_reported.installed[SC3K_CONTENT_TERRAIN] == 1,
          "a lone terrain is installed and reported");
    drop(NULL, 0);
    CHECK(g_reports == 4 && g_reported.installed[SC3K_CONTENT_TERRAIN] == 0 && g_opens == 2,
          "each drop batch starts from zero");
    SDL_QuitSubSystem(SDL_INIT_EVENTS);
}

int main(int argc, char **argv) {
    const char *dir = argc > 1 ? argv[1] : ".";
    hle_mem_init();
    CHECK((uintptr_t)g_mem_base == (uintptr_t)RECOMP_MEM_BASE, "guest block at RECOMP_MEM_BASE (%p)",
          (void *)g_mem_base);
    sc3k_eh_init();
    test_modules();
    test_faults();
    build_image();
    mach_enter();
    CHECK(MEM32(g_fs_base + 0x18) == g_fs_base && MEM32(g_fs_base) == 0xFFFFFFFFu, "TEB self at fs:[0x18]");
    test_cxx();
    test_seh();
    test_continue_and_unhandled();
    mach_leave();
    test_manifest(dir);
    test_host_services(dir);
    test_log_file(dir);
    test_cli();
    test_fullscreen_and_hotkeys();
    test_photo_hotkey();
    test_drop_installs_content(dir);
    printf("selftest_host: %d passed, %d failed\n", g_pass, g_fail);
    return g_fail ? 1 : 0;
}
