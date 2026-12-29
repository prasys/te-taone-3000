#include "pe_loader.h"
#include "sc3k_config.h"
#include "sc3k_runtime.h"
#include "win32hle.h"

#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

/* Standalone proof of the multi-DLL win32hle runtime and the SC3K bridges:
 * synthetic PE images are mapped at fixed bases, bound, loaded, and called
 * through the same shim dispatch lifted code uses, with every stdcall purge
 * checked. Host services are local stubs, so no sibling target is needed. */

static int g_fail, g_pass;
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

static void section(const char *name) {
    printf("-- %s\n", name);
}

/* ---- host stubs ---- */
static sc3k_config_t g_cfg;
static char g_game[1024], g_user[1024], g_root[1024];
static int g_cursor_w, g_cursor_h, g_cursor_hx, g_cursor_hy, g_default_cursor;
static uint32_t g_cursor_px0, g_cursor_px_last;

sc3k_config_t *sc3k_config_global(void) {
    return &g_cfg;
}
void sc3k_config_start_size(const sc3k_config_t *cfg, int *out_w, int *out_h) {
    (void)cfg;
    *out_w = 1024, *out_h = 768;
}
sc3k_language_t sc3k_config_effective_language(sc3k_language_t lang, const char *game_dir) {
    (void)lang, (void)game_dir;
    return SC3K_LANGUAGE_AUTO;
}
const char *sc3k_config_language_name(sc3k_language_t lang) {
    (void)lang;
    return "auto";
}
const char *sc3k_config_language_folder(sc3k_language_t lang) {
    (void)lang;
    return "";
}
int sc3k_config_language_number(sc3k_language_t lang) {
    (void)lang;
    return 0;
}
const char *sc3k_game_dir(void) {
    return g_game;
}
const char *sc3k_user_dir(void) {
    return g_user;
}
int sc3k_host_is_headless(void) {
    return g_cfg.headless;
}
void sc3k_host_run_on_main(void (*fn)(void *), void *ud) {
    fn(ud);
}
static char g_opened_url[256];
int sc3k_host_open_url(const char *url) {
    snprintf(g_opened_url, sizeof g_opened_url, "%s", url);
    return 1;
}
void sc3k_host_set_default_cursor(void) {
    g_default_cursor++;
}
void sc3k_host_set_cursor_argb(const uint32_t *argb, int w, int h, int hot_x, int hot_y) {
    g_cursor_w = w, g_cursor_h = h, g_cursor_hx = hot_x, g_cursor_hy = hot_y;
    g_cursor_px0 = argb[0], g_cursor_px_last = argb[w * h - 1];
}

/* ---- "lifted" guest functions ---- */
#define TESTLIB 0x00500000u
#define FAILLIB 0x00510000u
#define CLIENT 0x00700000u
#define VA_DIRECTOR (TESTLIB + 0x100u)
#define VA_DLLMAIN (TESTLIB + 0x200u)
#define VA_FAILMAIN (FAILLIB + 0x200u)
#define VA_APC 0x00800200u
#define VA_APC_THREAD 0x00800300u
#define VA_SPIN_THREAD 0x00800400u
#define VA_ENUM_CB 0x00800500u
#define VA_TIMER_CB 0x00800600u
#define VA_QUICK_THREAD 0x00800700u
#define VA_WNDPROC 0x00800800u

static int g_dllmain_calls, g_dllmain_reason;
static uint32_t g_apc_log[16];
static int g_apc_n;
static volatile int g_spin, g_stop, g_timer_ticks;
static uint32_t g_enum_desc;
static int g_wnd_msg_n, g_wnd_saw_size, g_wnd_saw_move;
static int g_wnd_create_idx = -1, g_wnd_size_idx = -1, g_wnd_move_idx = -1;
static uint32_t g_wnd_size_lparam, g_wnd_move_lparam;

static uint32_t call_va(uint32_t va, uint32_t ecx, int nargs, const uint32_t *args, int callee_pops);
static uint32_t api(const char *dll, const char *name, int nargs, ...);

static void f_director(void) {
    RET(0x00500ABCu, 0);
}
static void f_dllmain(void) {
    g_dllmain_calls++;
    g_dllmain_reason = (int)A32(1);
    RET(A32(0) == TESTLIB ? 1u : 0u, 3);
}
static void f_failmain(void) {
    RET(0, 3);
}
static void f_apc(void) {
    if (g_apc_n < 16) g_apc_log[g_apc_n++] = A32(0);
    RETV(1);
}
static void f_apc_thread(void) {
    uint32_t r = 0;
    for (int i = 0; i < 400 && r != 0xC0u; i++)
        r = api("kernel32.dll", "SleepEx", 2, 10u, 1u);
    RET(r == 0xC0u ? (uint32_t)g_apc_n : 0xBADu, 1);
}
static void f_spin_thread(void) {
    while (!g_stop) {
        g_spin++;
        api("kernel32.dll", "GetTickCount", 0);
    }
    RET(0, 1);
}
static void f_quick_thread(void) {
    RET(7, 1);
}
static void f_enum_cb(void) {
    g_enum_desc = A32(1);
    RET(1, 4);
}
static void f_timer_cb(void) {
    g_timer_ticks++;
    RETV(5);
}
static void f_wndproc(void) {
    uint32_t m = A32(1), l = A32(3);
    if (m == 0x0001u && g_wnd_create_idx < 0) g_wnd_create_idx = g_wnd_msg_n;
    if (m == 0x0005u) {
        g_wnd_saw_size++;
        g_wnd_size_lparam = l;
        if (g_wnd_size_idx < 0) g_wnd_size_idx = g_wnd_msg_n;
    }
    if (m == 0x0003u) {
        g_wnd_saw_move++;
        g_wnd_move_lparam = l;
        if (g_wnd_move_idx < 0) g_wnd_move_idx = g_wnd_msg_n;
    }
    g_wnd_msg_n++;
    RET(m == 0x0081u ? 1u : 0u, 4);
}

const recomp_dispatch_entry_t recomp_dispatch_table[] = {
    {VA_DIRECTOR, f_director}, {VA_DLLMAIN, f_dllmain},       {VA_FAILMAIN, f_failmain},
    {VA_APC, f_apc},           {VA_APC_THREAD, f_apc_thread}, {VA_SPIN_THREAD, f_spin_thread},
    {VA_ENUM_CB, f_enum_cb},   {VA_TIMER_CB, f_timer_cb},     {VA_QUICK_THREAD, f_quick_thread},
    {VA_WNDPROC, f_wndproc},
};
const uint32_t recomp_dispatch_count = sizeof recomp_dispatch_table / sizeof *recomp_dispatch_table;

/* Calls a shim (or lifted function) exactly as lifted code does and checks
 * that it purged its stdcall arguments (callee_pops) or none (cdecl). */
static uint32_t call_va(uint32_t va, uint32_t ecx, int nargs, const uint32_t *args, int callee_pops) {
    mach_enter();
    uint32_t sp = g_esp;
    for (int i = nargs - 1; i >= 0; i--)
        PUSH32(g_esp, args[i]);
    PUSH32(g_esp, RECOMP_RETADDR);
    g_ecx = ecx;
    recomp_func_t f = recomp_lookup_import(va);
    if (!f) f = recomp_lookup(va);
    if (!f) hle_fatal("selftest: nothing at 0x%08X", va);
    f();
    uint32_t want = sp - 4u * (uint32_t)(callee_pops ? 0 : nargs), eax = g_eax;
    if (g_esp != want) {
        g_fail++;
        fprintf(stderr, "FAIL VA 0x%08X (%s) purged %d bytes, want %d\n", va, hle_name(va) ? hle_name(va) : "?",
                (int)(g_esp - (sp - 4u * (uint32_t)nargs - 4u)), callee_pops ? 4 + 4 * nargs : 4);
    }
    g_esp = sp;
    mach_leave();
    return eax;
}

static uint32_t resolve(const char *dll, const char *name) {
    uint32_t va = hle_resolve_import2(dll, name, 0, 0);
    if (!va) hle_fatal("selftest: %s!%s unresolved", dll, name);
    return va;
}

static uint32_t api(const char *dll, const char *name, int nargs, ...) {
    uint32_t args[16];
    va_list ap;
    va_start(ap, nargs);
    for (int i = 0; i < nargs; i++)
        args[i] = va_arg(ap, uint32_t);
    va_end(ap);
    return call_va(resolve(dll, name), 0, nargs, args, 1);
}

static uint32_t method(uint32_t obj, int slot, int nargs, ...) {
    uint32_t args[16];
    va_list ap;
    args[0] = obj;
    va_start(ap, nargs);
    for (int i = 1; i <= nargs; i++)
        args[i] = va_arg(ap, uint32_t);
    va_end(ap);
    return call_va(MEM32(MEM32(obj) + 4u * (uint32_t)slot), 0, nargs + 1, args, 1);
}

static uint32_t thiscall(uint32_t va, uint32_t self, int nargs, ...) {
    uint32_t args[8];
    va_list ap;
    va_start(ap, nargs);
    for (int i = 0; i < nargs; i++)
        args[i] = va_arg(ap, uint32_t);
    va_end(ap);
    return call_va(va, self, nargs, args, 1);
}

/* Threads get the machine when the host schedules them, which on a loaded
 * machine can take hundreds of ms: wait for an effect, never a fixed time. */
static int wait_until(volatile int *v, int above, uint32_t cap_ms) {
    uint32_t t0 = hle_ticks_ms();
    while (*v <= above && hle_ticks_ms() - t0 < cap_ms)
        api("kernel32.dll", "Sleep", 1, 5u);
    return *v > above;
}
static int wait_parked(volatile int *v, uint32_t cap_ms) {
    uint32_t t0 = hle_ticks_ms();
    for (int last = *v; hle_ticks_ms() - t0 < cap_ms; last = *v) {
        api("kernel32.dll", "Sleep", 1, 25u);
        if (*v == last) return 1;
    }
    return 0;
}

static uint32_t gstr(const char *s) {
    return hle_guest_strdup(s);
}
static uint32_t galloc(uint32_t n) {
    return hle_va(hle_alloc(n));
}

/* ---- synthetic PE images ----
 * One .data section at RVA 0x1000 holds everything; file and section
 * alignment are both 0x1000 so the file is its own image. */
#define IMG_SIZE 0x4000u
static void put32(uint8_t *p, uint32_t off, uint32_t v) {
    memcpy(p + off, &v, 4);
}
static void put16(uint8_t *p, uint32_t off, uint16_t v) {
    memcpy(p + off, &v, 2);
}

static void pe_headers(uint8_t *img, uint32_t image_base, uint32_t entry_rva, int dll) {
    memset(img, 0, IMG_SIZE);
    put16(img, 0, 0x5A4D);
    put32(img, 0x3C, 0x40);
    put32(img, 0x40, 0x00004550u);
    uint32_t fh = 0x44, oh = fh + 20, sh = oh + 0xE0;
    put16(img, fh, 0x14C);
    put16(img, fh + 2, 1);
    put16(img, fh + 16, 0xE0);
    put16(img, fh + 18, (uint16_t)(dll ? 0x2102 : 0x0102));
    put16(img, oh, 0x10B);
    put32(img, oh + 16, entry_rva);
    put32(img, oh + 28, image_base);
    put32(img, oh + 32, 0x1000);
    put32(img, oh + 36, 0x1000);
    put32(img, oh + 56, IMG_SIZE);
    put32(img, oh + 60, 0x1000);
    put32(img, oh + 92, 16);
    memcpy(img + sh, ".data", 5);
    put32(img, sh + 8, IMG_SIZE - 0x1000);
    put32(img, sh + 12, 0x1000);
    put32(img, sh + 16, IMG_SIZE - 0x1000);
    put32(img, sh + 20, 0x1000);
    put32(img, sh + 36, 0xC0000040u);
}
static void pe_dir(uint8_t *img, int idx, uint32_t rva, uint32_t size) {
    put32(img, 0x44 + 20 + 96 + 8u * (uint32_t)idx, rva);
    put32(img, 0x44 + 20 + 96 + 8u * (uint32_t)idx + 4, size);
}

/* Exports (sorted names): Fwd -> "KERNEL32.Sleep", GZDllGetGZCOMDirector (code), _iob (data). */
static void build_testlib(uint8_t *img, uint32_t entry_rva) {
    pe_headers(img, 0x10000000u, entry_rva, 1);
    uint32_t ed = 0x1000, funcs = 0x1040, names = 0x1060, ords = 0x1080, str = 0x10A0;
    put32(img, ed + 0x10, 1);
    put32(img, ed + 0x14, 3);
    put32(img, ed + 0x18, 3);
    put32(img, ed + 0x1C, funcs);
    put32(img, ed + 0x20, names);
    put32(img, ed + 0x24, ords);
    const char *n[3] = {"Fwd", "GZDllGetGZCOMDirector", "_iob"};
    uint16_t o[3] = {2, 0, 1};
    for (int i = 0; i < 3; i++) {
        put32(img, names + 4u * (uint32_t)i, str);
        put16(img, ords + 2u * (uint32_t)i, o[i]);
        strcpy((char *)img + str, n[i]);
        str += (uint32_t)strlen(n[i]) + 1;
    }
    put32(img, ed + 0x0C, str);
    strcpy((char *)img + str, "TESTLIB.DLL");
    str += 12;
    put32(img, funcs, 0x100);
    put32(img, funcs + 4, 0x2000);
    put32(img, funcs + 8, str);
    strcpy((char *)img + str, "KERNEL32.Sleep");
    pe_dir(img, 0, ed, 0x200);
    put32(img, 0x2000, 0x12345678u);
}

typedef struct {
    const char *dll;
    const char *names[4];
} imp_t;

/* Import descriptors at 0x1000, then per DLL an ILT, an IAT and hint/name
 * entries; a name "#N" imports by ordinal. Returns each IAT's RVA in iat_rva. */
static void build_client(uint8_t *img, const imp_t *imps, int n, uint32_t *iat_rva) {
    pe_headers(img, CLIENT, 0, 0);
    uint32_t at = 0x1000 + 20u * (uint32_t)(n + 1);
    for (int d = 0; d < n; d++) {
        int k = 0;
        while (k < 4 && imps[d].names[k])
            k++;
        uint32_t ilt = at, iat = ilt + 4u * (uint32_t)(k + 1), s = iat + 4u * (uint32_t)(k + 1);
        for (int i = 0; i < k; i++) {
            const char *nm = imps[d].names[i];
            uint32_t v = s;
            if (nm[0] == '#') {
                v = 0x80000000u | (uint32_t)atoi(nm + 1);
            } else {
                strcpy((char *)img + s + 2, nm);
                s += 2 + (uint32_t)strlen(nm) + 1;
                s = (s + 1) & ~1u;
            }
            put32(img, ilt + 4u * (uint32_t)i, v);
            put32(img, iat + 4u * (uint32_t)i, v);
        }
        strcpy((char *)img + s, imps[d].dll);
        uint32_t desc = 0x1000 + 20u * (uint32_t)d;
        put32(img, desc, ilt);
        put32(img, desc + 12, s);
        put32(img, desc + 16, iat);
        iat_rva[d] = iat;
        at = (s + (uint32_t)strlen(imps[d].dll) + 4) & ~3u;
    }
    pe_dir(img, 1, 0x1000, 20u * (uint32_t)(n + 1));
}

static void write_file(const char *path, const void *data, size_t n) {
    FILE *f = fopen(path, "wb");
    if (!f) hle_fatal("selftest: cannot write %s", path);
    fwrite(data, 1, n, f);
    fclose(f);
}

static void make_dirs(void) {
    char p[1200];
    snprintf(p, sizeof p, "%s/game", g_root);
    mkdir(g_root, 0755);
    mkdir(p, 0755);
    snprintf(g_game, sizeof g_game, "%s", p);
    snprintf(p, sizeof p, "%s/game/Apps", g_root);
    mkdir(p, 0755);
    snprintf(p, sizeof p, "%s/pe", g_root);
    mkdir(p, 0755);
    snprintf(g_user, sizeof g_user, "%s/user", g_root);
}

static uint8_t g_img[IMG_SIZE];

static void test_modules(void) {
    section("module table: 40+ lifted modules (> 32)");
    for (int i = 0; i < 44; i++) {
        char name[64];
        snprintf(name, sizeof name, "C:\\SC3K\\Apps\\GZFAKE%02d.DLL", i);
        hle_module_register_lifted(name, 0x00A00000u + 0x10000u * (uint32_t)i, 0x10000u, 0, 0, 0, 0);
    }
    CHECK(hle_module_count() >= 44, "count %d", hle_module_count());
    const hle_module_t *m = hle_module_of(0x00A00000u + 0x10000u * 37 + 0x1234);
    CHECK(m && !strcmp(m->base_name, "gzfake37.dll"), "module_of -> %s", m ? m->base_name : "NULL");
    CHECK(hle_module_by_name("gzFAKE05.dll") && hle_module_by_name("gzFAKE05.dll")->base == 0x00A50000u,
          "by_name without case");
    CHECK(!hle_module_of(0x00FF0000u), "unmapped VA has no module");
    CHECK(api("kernel32.dll", "LoadLibraryA", 1, gstr("C:\\SC3K\\Apps\\gzfake43.dll")) == 0x00A00000u + 0x10000u * 43,
          "LoadLibraryA of the 44th module");
}

static void test_pe_and_loader(void) {
    char lib[1200], fail[1200], client[1200];
    snprintf(lib, sizeof lib, "%s/pe/TESTLIB.DLL", g_root);
    snprintf(fail, sizeof fail, "%s/pe/FAILLIB.DLL", g_root);
    snprintf(client, sizeof client, "%s/pe/CLIENT.EXE", g_root);

    section("recomp_pe_map_fixed at the dense base");
    build_testlib(g_img, 0x200);
    write_file(lib, g_img, IMG_SIZE);
    build_testlib(g_img, 0x200);
    write_file(fail, g_img, IMG_SIZE);
    pe_image li, fi;
    CHECK(recomp_pe_map_fixed(lib, TESTLIB, &li) == 0 && li.base == TESTLIB, "map TESTLIB");
    CHECK(li.entry == VA_DLLMAIN && li.export_rva == 0x1000u, "entry 0x%08X export 0x%X", li.entry, li.export_rva);
    CHECK(recomp_pe_map_fixed(lib, TESTLIB, &fi) != 0, "a taken range fails");
    CHECK(recomp_pe_map_fixed(fail, FAILLIB, &fi) == 0, "map FAILLIB");
    CHECK(MEM32(TESTLIB + 0x2000) == 0x12345678u, "data mapped");
    hle_module_register_lifted("C:\\SC3K\\Apps\\TESTLIB.DLL", li.base, li.span, li.entry, 0, 0, 0);
    hle_module_register_lifted("C:\\SC3K\\Apps\\FAILLIB.DLL", fi.base, fi.span, fi.entry, 0, 0, 0);

    section("GetProcAddress: guest export table, names, ordinals, data, forwarders");
    uint32_t h = TESTLIB;
    CHECK(api("kernel32.dll", "GetProcAddress", 2, h, gstr("GZDllGetGZCOMDirector")) == VA_DIRECTOR, "code export");
    CHECK(api("kernel32.dll", "GetProcAddress", 2, h, gstr("_iob")) == TESTLIB + 0x2000u, "data export");
    CHECK(api("kernel32.dll", "GetProcAddress", 2, h, 2u) == TESTLIB + 0x2000u, "ordinal #2");
    CHECK(api("kernel32.dll", "GetProcAddress", 2, h, gstr("Fwd")) == hle_resolve("Sleep"), "forwarder");
    CHECK(api("kernel32.dll", "GetProcAddress", 2, h, gstr("Missing")) == 0, "missing name");
    CHECK(api("kernel32.dll", "GetLastError", 0) == 127u, "ERROR_PROC_NOT_FOUND");
    CHECK(api("kernel32.dll", "GetProcAddress", 2, h, 9u) == 0, "missing ordinal");
    uint32_t ds = api("kernel32.dll", "LoadLibraryA", 1, gstr("DSOUND.DLL"));
    CHECK(ds && api("kernel32.dll", "GetProcAddress", 2, ds, 1u) == hle_resolve("dsound.dll#1"),
          "pseudo-module ordinal");
    CHECK(call_va(VA_DIRECTOR, 0, 0, NULL, 0) == 0x00500ABCu, "director callable (cdecl)");

    section("recomp_pe_bind2: DLL-scoped, code and data, ordinals, HLE DLLs");
    const imp_t imps[] = {
        {"TESTLIB.DLL", {"GZDllGetGZCOMDirector", "_iob", "#2", "Fwd"}},
        {"KERNEL32.dll", {"Sleep", "CreateFileW", "QueueUserAPC", 0}},
        {"DSOUND.dll", {"#1", "#2", 0}},
        {"MSVCP60.dll", {"??0bad_alloc@std@@QAE@PBD@Z", 0}},
        {"MSVCIRT.dll", {"??1exception@@UAE@XZ", 0}},
        {"UV.dll", {"uV_Open", "uV_is_Playing", 0}},
        {"WSOCK32.dll", {"socket", "#115", 0}},
    };
    uint32_t iat[8];
    build_client(g_img, imps, 7, iat);
    write_file(client, g_img, IMG_SIZE);
    pe_image ci;
    CHECK(recomp_pe_map_fixed(client, CLIENT, &ci) == 0, "map client");
    unsetenv("SC3K_PERMISSIVE");
    CHECK(recomp_pe_bind2(&ci, hle_resolve_import2) == 0, "client binds with 0 unresolved");
    CHECK(MEM32(CLIENT + iat[0]) == VA_DIRECTOR, "IAT code");
    CHECK(MEM32(CLIENT + iat[0] + 4) == TESTLIB + 0x2000u, "IAT data = the variable's address");
    CHECK(MEM32(CLIENT + iat[0] + 8) == TESTLIB + 0x2000u, "IAT by ordinal");
    CHECK(MEM32(CLIENT + iat[1]) == hle_resolve("Sleep"), "IAT kernel32 shim");
    CHECK(MEM32(CLIENT + iat[2]) == hle_resolve("dsound.dll#1") &&
              MEM32(CLIENT + iat[2] + 4) == hle_resolve("dsound.dll#2"),
          "IAT DSOUND #1/#2");
    CHECK(MEM32(CLIENT + iat[3]) == hle_resolve("msvcp60.dll!??0bad_alloc@std@@QAE@PBD@Z"), "IAT MSVCP60");
    CHECK(MEM32(CLIENT + iat[4]) == hle_resolve("msvcirt.dll!??1exception@@UAE@XZ"), "IAT MSVCIRT");
    CHECK(MEM32(CLIENT + iat[5]) == hle_resolve("uv.dll!uV_Open"), "IAT UV");
    CHECK(MEM32(CLIENT + iat[6] + 4) == hle_resolve("wsock32.dll#115"), "IAT WSOCK32 #115");

    const imp_t bad[] = {{"KERNEL32.dll", {"NoSuchImport", 0}}};
    build_client(g_img, bad, 1, iat);
    memcpy(hle_ptr(CLIENT), g_img, IMG_SIZE);
    CHECK(recomp_pe_bind2(&ci, hle_resolve_import2) == 1, "strict: 1 unresolved");
    setenv("SC3K_PERMISSIVE", "1", 1);
    CHECK(recomp_pe_bind2(&ci, hle_resolve_import2) == 0, "permissive: stubbed");
    const char *stub = hle_name(MEM32(CLIENT + iat[0]));
    CHECK(stub && !strcmp(stub, "kernel32.dll!NoSuchImport"), "stub named %s", stub ? stub : "NULL");
    unsetenv("SC3K_PERMISSIVE");

    section("LoadLibraryExA(AS_DATAFILE) vs LoadLibraryA: DllMain once, refcounts, never unmapped");
    CHECK(api("kernel32.dll", "GetModuleHandleA", 1, gstr("testlib.dll")) == 0, "not loaded yet");
    CHECK(api("kernel32.dll", "LoadLibraryExA", 3, gstr("TESTLIB.DLL"), 0u, 2u) == TESTLIB, "datafile load");
    CHECK(api("kernel32.dll", "LoadLibraryExA", 3, gstr("TESTLIB.DLL"), 0u, 3u) == TESTLIB, "dont-resolve load");
    CHECK(g_dllmain_calls == 0, "datafile ran no DllMain (%d)", g_dllmain_calls);
    CHECK(api("kernel32.dll", "LoadLibraryA", 1, gstr("C:\\SC3K\\Apps\\TestLib.dll")) == TESTLIB, "normal load");
    CHECK(g_dllmain_calls == 1 && g_dllmain_reason == 1, "DllMain(PROCESS_ATTACH) once");
    CHECK(api("kernel32.dll", "LoadLibraryA", 1, gstr("testlib")) == TESTLIB, "again");
    CHECK(g_dllmain_calls == 1, "DllMain not re-run");
    const hle_module_t *m = hle_module_by_name("testlib.dll");
    CHECK(m && m->refs == 4 && m->attached, "refs %d", m ? m->refs : -1);
    for (int i = 0; i < 4; i++)
        CHECK(api("kernel32.dll", "FreeLibrary", 1, TESTLIB) == 1, "FreeLibrary");
    CHECK(m->refs == 0, "refs at 0");
    CHECK(MEM32(TESTLIB + 0x2000) == 0x12345678u, "image still mapped after the last FreeLibrary");
    CHECK(api("kernel32.dll", "GetModuleHandleA", 1, gstr("testlib.dll")) == 0, "unloaded by count");
    CHECK(api("kernel32.dll", "DisableThreadLibraryCalls", 1, TESTLIB) == 1, "DisableThreadLibraryCalls");
    CHECK(hle_module_call_dllmain(TESTLIB) == 1 && g_dllmain_calls == 1, "call_dllmain idempotent");
    CHECK(api("kernel32.dll", "LoadLibraryA", 1, gstr("FAILLIB.DLL")) == 0, "DllMain FALSE fails the load");
    CHECK(api("kernel32.dll", "GetLastError", 0) == 1114u, "ERROR_DLL_INIT_FAILED");
    CHECK(api("kernel32.dll", "LoadLibraryA", 1, gstr("psapi.dll")) == 0, "unknown optional DLL");
    CHECK(api("kernel32.dll", "LoadLibraryA", 1, gstr("C:\\SC3K\\Apps\\MSVCP60.DLL")) != 0, "MSVCP60 pseudo");
    CHECK(hle_eh_in_code(VA_DLLMAIN, 4) && !hle_eh_in_code(0x00FF0000u, 4), "hle_eh_in_code by module table");
}

static void make_file(const char *rel, const void *data, size_t n) {
    char p[1300];
    snprintf(p, sizeof p, "%s/%s", g_game, rel);
    write_file(p, data, n);
    hle_path_changed();
}

static void test_paths(void) {
    section("C:\\SC3K\\Apps mapping, sorted FindFirstFileA, writes to the user overlay");
    const char *files[] = {"Apps/b.dll", "Apps/Zeta.dll",  "Apps/A.dll",
                           "Apps/c.DLL", "Apps/alpha.dll", "Apps/readme.txt"};
    for (size_t i = 0; i < sizeof files / sizeof *files; i++)
        make_file(files[i], "x", 1);
    uint32_t fd = galloc(320);
    uint32_t h = api("kernel32.dll", "FindFirstFileA", 2, gstr("C:\\SC3K\\Apps\\*.dll"), fd);
    const char *want[] = {"A.dll", "alpha.dll", "b.dll", "c.DLL", "Zeta.dll"};
    int n = 0, ok = h != 0xFFFFFFFFu;
    while (ok && n < 8) {
        const char *got = (const char *)hle_ptr(fd + 44);
        CHECK(n < 5 && !strcmp(got, want[n]), "entry %d is %s", n, got);
        n++;
        ok = api("kernel32.dll", "FindNextFileA", 2, h, fd) != 0;
    }
    CHECK(n == 5, "found %d dlls", n);
    api("kernel32.dll", "FindClose", 1, h);

    uint32_t fh = api("kernel32.dll", "CreateFileA", 7, gstr("C:\\SC3K\\Apps\\Cities\\save.sc3"), 0x40000000u, 0u, 0u,
                      2u, 0x80u, 0u);
    if (fh == 0xFFFFFFFFu) {
        char d[1300];
        snprintf(d, sizeof d, "%s/overlay/SC3K/Apps/Cities", g_user);
        CHECK(0, "CreateFileA into a new directory under C:\\ (%s)", d);
    } else {
        uint32_t wrote = galloc(4);
        api("kernel32.dll", "WriteFile", 5, fh, gstr("city"), 4u, wrote, 0u);
        api("kernel32.dll", "CloseHandle", 1, fh);
        char inov[1300], ingame[1300];
        snprintf(inov, sizeof inov, "%s/overlay/SC3K/Apps/Cities/save.sc3", g_user);
        snprintf(ingame, sizeof ingame, "%s/Apps/Cities/save.sc3", g_game);
        struct stat st;
        CHECK(stat(inov, &st) == 0 && st.st_size == 4, "save landed in the user overlay");
        CHECK(stat(ingame, &st) != 0, "game dir untouched");
    }
}

static void test_apc_threads(void) {
    section("QueueUserAPC + alertable SleepEx / WaitForSingleObjectEx");
    const uint32_t self = 0xFFFFFFFEu;
    for (uint32_t i = 1; i <= 3; i++)
        CHECK(api("kernel32.dll", "QueueUserAPC", 3, VA_APC, self, i) == 1, "queue %u", i);
    CHECK(api("kernel32.dll", "SleepEx", 2, 0u, 0u) == 0 && g_apc_n == 0, "non-alertable SleepEx runs none");
    CHECK(api("kernel32.dll", "SleepEx", 2, 0u, 1u) == 0xC0u, "SleepEx(0, TRUE) = WAIT_IO_COMPLETION");
    CHECK(g_apc_n == 3 && g_apc_log[0] == 1 && g_apc_log[1] == 2 && g_apc_log[2] == 3, "FIFO order (%d)", g_apc_n);
    CHECK(api("kernel32.dll", "SleepEx", 2, 0u, 1u) == 0, "empty queue: 0");
    uint32_t ev = api("kernel32.dll", "CreateEventA", 4, 0u, 1u, 0u, 0u);
    api("kernel32.dll", "QueueUserAPC", 3, VA_APC, self, 9u);
    CHECK(api("kernel32.dll", "WaitForSingleObjectEx", 3, ev, 50u, 1u) == 0xC0u, "alertable wait runs the APC");
    CHECK(api("kernel32.dll", "WaitForSingleObjectEx", 3, ev, 0u, 1u) == 0x102u, "then times out");
    api("kernel32.dll", "SetEvent", 1, ev);
    CHECK(api("kernel32.dll", "WaitForSingleObjectEx", 3, ev, 0u, 1u) == 0, "signalled");

    g_apc_n = 0;
    uint32_t tid = galloc(4);
    uint32_t th = api("kernel32.dll", "CreateThread", 6, 0u, 0u, VA_APC_THREAD, 0u, 0u, tid);
    CHECK(th != 0, "CreateThread");
    api("kernel32.dll", "Sleep", 1, 30u);
    CHECK(api("kernel32.dll", "QueueUserAPC", 3, VA_APC, th, 42u) == 1, "queue to the worker");
    CHECK(api("kernel32.dll", "WaitForSingleObject", 2, th, 5000u) == 0, "worker woke and ended");
    uint32_t code = galloc(4);
    api("kernel32.dll", "GetExitCodeThread", 2, th, code);
    CHECK(MEM32(code) == 1 && g_apc_log[0] == 42u, "worker ran the APC (exit %u)", MEM32(code));

    section("SuspendThread / ResumeThread (cooperative) and CREATE_SUSPENDED");
    uint32_t sh = api("kernel32.dll", "CreateThread", 6, 0u, 0u, VA_SPIN_THREAD, 0u, 0u, tid);
    CHECK(wait_until(&g_spin, 0, 3000), "spinning");
    CHECK(api("kernel32.dll", "SuspendThread", 1, sh) == 0, "suspend: previous 0");
    CHECK(api("kernel32.dll", "SuspendThread", 1, sh) == 1, "nested suspend: previous 1");
    CHECK(wait_parked(&g_spin, 3000), "parked at a suspend point");
    int c1 = g_spin;
    api("kernel32.dll", "Sleep", 1, 60u);
    int c2 = g_spin;
    CHECK(c1 == c2, "suspended thread did not run (%d -> %d)", c1, c2);
    CHECK(api("kernel32.dll", "ResumeThread", 1, sh) == 2, "resume: previous 2");
    api("kernel32.dll", "Sleep", 1, 30u);
    CHECK(g_spin == c2, "still suspended at count 1");
    CHECK(api("kernel32.dll", "ResumeThread", 1, sh) == 1, "resume: previous 1");
    CHECK(wait_until(&g_spin, c2, 3000), "running again (%d -> %d)", c2, g_spin);
    CHECK(hle_suspend_pending == 0, "no pending suspends");
    g_stop = 1;
    CHECK(api("kernel32.dll", "WaitForSingleObject", 2, sh, 5000u) == 0, "spinner ended");

    uint32_t qh = api("kernel32.dll", "CreateThread", 6, 0u, 0u, VA_QUICK_THREAD, 0u, 4u, tid);
    api("kernel32.dll", "Sleep", 1, 20u);
    api("kernel32.dll", "GetExitCodeThread", 2, qh, code);
    CHECK(MEM32(code) == 259u, "CREATE_SUSPENDED has not run");
    CHECK(api("kernel32.dll", "ResumeThread", 1, qh) == 1, "resume created-suspended");
    CHECK(api("kernel32.dll", "WaitForSingleObject", 2, qh, 5000u) == 0, "ran");
    api("kernel32.dll", "GetExitCodeThread", 2, qh, code);
    CHECK(MEM32(code) == 7, "exit code 7");
}

static void test_ddraw(void) {
    section("DirectDrawCreate: unspecified formats are RGB565, never the 32bpp desktop");
    uint32_t out = galloc(4);
    CHECK(api("ddraw.dll", "DirectDrawCreate", 3, 0u, out, 0u) == 0, "DirectDrawCreate");
    uint32_t dd = MEM32(out);
    CHECK(method(dd, 21, 3, 0u, 0u, 16u) != 0, "SetDisplayMode(0,0,16) rejected");
    CHECK(method(dd, 21, 3, 640u, 480u, 32u) == 0, "SetDisplayMode 32bpp");
    uint32_t desc = galloc(108);
    MEM32(desc) = 108, MEM32(desc + 4) = 7, MEM32(desc + 8) = 64, MEM32(desc + 12) = 128, MEM32(desc + 104) = 0x40;
    CHECK(method(dd, 6, 3, desc, out, 0u) == 0, "CreateSurface offscreen");
    uint32_t surf = MEM32(out);
    uint8_t *px;
    int w, h, pitch, bpp;
    CHECK(hle_dd_surface_pixels(surf, &px, &w, &h, &pitch, &bpp) && bpp == 16 && w == 128 && pitch == 256,
          "offscreen %dx%d bpp %d pitch %d", w, h, bpp, pitch);
    uint32_t pf = galloc(32);
    MEM32(pf) = 32;
    method(surf, 21, 1, pf);
    CHECK(MEM32(pf + 12) == 16 && MEM32(pf + 16) == 0xF800u && MEM32(pf + 20) == 0x07E0u && MEM32(pf + 24) == 0x001Fu,
          "GetPixelFormat RGB565");
    MEM32(desc + 4) = 1, MEM32(desc + 104) = 0x200;
    CHECK(method(dd, 6, 3, desc, out, 0u) == 0, "CreateSurface primary");
    CHECK(hle_dd_surface_pixels(MEM32(out), &px, &w, &h, &pitch, &bpp) && bpp == 16 && w == 640, "primary bpp %d", bpp);

    section("GDI on a DirectDraw surface DC");
    hle_dd_surface_pixels(surf, &px, &w, &h, &pitch, &bpp);
    px[0] = 0x00, px[1] = 0xF8;
    uint32_t hdcp = galloc(4);
    CHECK(method(surf, 17, 1, hdcp) == 0, "IDirectDrawSurface::GetDC");
    uint32_t hdc = MEM32(hdcp);
    CHECK(api("gdi32.dll", "GetPixel", 3, hdc, 0u, 0u) == 0x0000F8u, "GetPixel reads RGB565 red");
    uint32_t r = galloc(16);
    MEM32(r) = 2, MEM32(r + 4) = 1, MEM32(r + 8) = 4, MEM32(r + 12) = 2;
    api("gdi32.dll", "SetBkColor", 2, hdc, 0x00FF00u);
    CHECK(api("gdi32.dll", "ExtTextOutA", 8, hdc, 2u, 1u, 2u, r, gstr("hi"), 2u, 0u) == 1, "ExtTextOutA opaque");
    CHECK(px[pitch + 4] == 0xE0 && px[pitch + 5] == 0x07, "opaque fill is green 565");
    CHECK(method(surf, 26, 1, hdc) == 0, "ReleaseDC");
}

static uint32_t dd_surface(uint32_t dd, int w, int h, int bpp) {
    uint32_t desc = galloc(108), out = galloc(4);
    MEM32(desc) = 108, MEM32(desc + 4) = 7, MEM32(desc + 8) = (uint32_t)h, MEM32(desc + 12) = (uint32_t)w;
    MEM32(desc + 104) = 0x40;
    if (bpp == 8) {
        MEM32(desc + 4) |= 0x1000u;
        MEM32(desc + 72) = 32, MEM32(desc + 76) = 0x60, MEM32(desc + 84) = 8;
    }
    return method(dd, 6, 3, desc, out, 0u) == 0 ? MEM32(out) : 0;
}
static uint32_t grect(int l, int t, int r, int b) {
    uint32_t p = galloc(16);
    MEM32(p) = (uint32_t)l, MEM32(p + 4) = (uint32_t)t, MEM32(p + 8) = (uint32_t)r, MEM32(p + 12) = (uint32_t)b;
    return p;
}

/* dst (-2,-1)-(4,5) and src (-1,-3)-(5,3) clip to dst(X,Y) = src(X+1,Y-2)
 * for X in 0..3, Y in 2..4; every other destination pixel must survive. */
#define CW 8
#define CH 8
static uint32_t px_at(const uint8_t *px, int pitch, int bpp, int x, int y) {
    const uint8_t *p = px + y * pitch + x * (bpp / 8);
    return bpp == 16 ? (uint32_t)(p[0] | (p[1] << 8)) : p[0];
}
static void px_put(uint8_t *px, int pitch, int bpp, int x, int y, uint32_t v) {
    uint8_t *p = px + y * pitch + x * (bpp / 8);
    p[0] = (uint8_t)v;
    if (bpp == 16) p[1] = (uint8_t)(v >> 8);
}
static int keyed_blit_ok(uint32_t dd, int bpp, uint32_t flags, uint32_t lo, uint32_t hi, uint32_t key_px) {
    uint32_t ds = dd_surface(dd, CW, CH, bpp), ss = dd_surface(dd, CW, CH, bpp);
    uint8_t *dp, *sp;
    int w, h, dpitch, spitch, b;
    if (!ds || !ss || !hle_dd_surface_pixels(ds, &dp, &w, &h, &dpitch, &b) || b != bpp ||
        !hle_dd_surface_pixels(ss, &sp, &w, &h, &spitch, &b) || b != bpp)
        return 0;
    uint32_t fill = bpp == 16 ? 0x1234u : 0x77u;
    for (int y = 0; y < CH; y++)
        for (int x = 0; x < CW; x++) {
            px_put(dp, dpitch, bpp, x, y, fill);
            px_put(sp, spitch, bpp, x, y, bpp == 16 ? 0x0100u + (uint32_t)(y * 16 + x) : (uint32_t)(0x80 + y * 8 + x));
        }
    px_put(sp, spitch, bpp, 2, 1, key_px);
    uint32_t fx = galloc(100);
    MEM32(fx) = 100, MEM32(fx + 92) = lo, MEM32(fx + 96) = hi;
    if (flags & 0x8000u) {
        uint32_t ck = galloc(8);
        MEM32(ck) = lo, MEM32(ck + 4) = hi;
        method(ss, 29, 2, 8u, ck);
    }
    if (method(ds, 5, 5, grect(-2, -1, 4, 5), ss, grect(-1, -3, 5, 3), flags, fx) != 0) return 0;
    int ok = 1;
    for (int y = 0; y < CH; y++)
        for (int x = 0; x < CW; x++) {
            uint32_t want = fill;
            if (x <= 3 && y >= 2 && y <= 4) {
                uint32_t v = px_at(sp, spitch, bpp, x + 1, y - 2);
                if (v < lo || v > hi) want = v;
            }
            if (px_at(dp, dpitch, bpp, x, y) != want) {
                fprintf(stderr, "  bpp %d (%d,%d) = 0x%X want 0x%X\n", bpp, x, y, px_at(dp, dpitch, bpp, x, y), want);
                ok = 0;
            }
        }
    method(ds, 2, 0);
    method(ss, 2, 0);
    return ok;
}

static struct {
    int n, fill, keyed;
    uint32_t dst, src;
    int d[4], s[4];
} g_hb;
static void rec_blt(uint32_t dst, int dl, int dt, int dr, int db, uint32_t src, int sl, int st, int sr, int sb,
                    int keyed, uint32_t key_lo, uint32_t key_hi, int is_fill) {
    (void)key_lo, (void)key_hi;
    g_hb.n++, g_hb.dst = dst, g_hb.src = src, g_hb.keyed = keyed, g_hb.fill = is_fill;
    g_hb.d[0] = dl, g_hb.d[1] = dt, g_hb.d[2] = dr, g_hb.d[3] = db;
    g_hb.s[0] = sl, g_hb.s[1] = st, g_hb.s[2] = sr, g_hb.s[3] = sb;
}

static void test_glyph_blt_hook(uint32_t dd) {
    section("hle_dd_glyph_blt_hook hears every Blt, BltFast and colour fill");
    uint32_t a = dd_surface(dd, CW, CH, 16), b = dd_surface(dd, CW, CH, 16);
    hle_dd_glyph_blt_hook = rec_blt;
    method(a, 5, 5, grect(1, 2, 5, 6), b, grect(0, 0, 4, 4), 0u, 0u);
    CHECK(g_hb.n == 1 && g_hb.dst == a && g_hb.src == b && !g_hb.fill && g_hb.d[0] == 1 && g_hb.d[3] == 6 &&
              g_hb.s[2] == 4,
          "Blt reported");
    method(a, 7, 5, 3u, 2u, b, grect(0, 0, 2, 2), 0u);
    CHECK(g_hb.n == 2 && g_hb.d[0] == 3 && g_hb.d[1] == 2 && g_hb.d[2] == 5 && g_hb.d[3] == 4 && g_hb.s[3] == 2,
          "BltFast reported at its destination");
    uint32_t fx = galloc(100);
    MEM32(fx) = 100, MEM32(fx + 80) = 0x1234u;
    method(a, 5, 5, grect(0, 0, 8, 8), 0u, 0u, 0x400u, fx);
    CHECK(g_hb.n == 3 && g_hb.fill && !g_hb.src && g_hb.d[2] == 8, "colour fill reported");
    hle_dd_glyph_blt_hook = NULL;
    {
        uint8_t *px;
        int w, h, pitch, bpp;
        CHECK(hle_dd_surface_pixels(hle_dd_primary_surface_va(), &px, &w, &h, &pitch, &bpp), "primary surface VA");
    }
    method(a, 2, 0);
    method(b, 2, 0);
}

static void test_ddraw_bounds(void) {
    section("IDirectDraw::GetCaps honours dwSize; keyed Blt clips negative rects");
    uint32_t out = galloc(4);
    CHECK(api("ddraw.dll", "DirectDrawCreate", 3, 0u, out, 0u) == 0, "DirectDrawCreate");
    uint32_t dd = MEM32(out), caps = galloc(320);
    uint8_t *cp = hle_ptr(caps);
    for (uint32_t sz = 1; sz <= 3; sz++) {
        memset(cp, 0xAA, 320);
        MEM32(caps) = sz;
        CHECK(method(dd, 11, 2, caps, 0u) == 0x80070057u, "GetCaps dwSize %u -> DDERR_INVALIDPARAMS", sz);
        int intact = 1;
        for (int i = 4; i < 320; i++)
            intact &= cp[i] == 0xAA;
        CHECK(intact, "GetCaps dwSize %u wrote nothing", sz);
    }
    memset(cp, 0xAA, 320);
    MEM32(caps) = 16;
    CHECK(method(dd, 11, 2, caps, 0u) == 0, "GetCaps dwSize 16");
    CHECK(MEM32(caps + 4) == 0x04400240u && MEM32(caps + 12) == 0x200u, "dwCaps 0x%08X dwCKeyCaps 0x%08X",
          MEM32(caps + 4), MEM32(caps + 12));
    int intact = 1;
    for (int i = 16; i < 320; i++)
        intact &= cp[i] == 0xAA;
    CHECK(intact && MEM32(caps + 60) == 0xAAAAAAAAu && MEM32(caps + 64) == 0xAAAAAAAAu &&
              MEM32(caps + 104) == 0xAAAAAAAAu,
          "GetCaps dwSize 16 stops at byte 16");

    CHECK(keyed_blit_ok(dd, 16, 0x8000u, 0xF81Fu, 0xF81Fu, 0xF81Fu), "16bpp single-key Blt clipped");
    CHECK(keyed_blit_ok(dd, 16, 0x10000u, 0x0120u, 0x0122u, 0x0121u), "16bpp key-range Blt clipped");
    CHECK(keyed_blit_ok(dd, 8, 0x10000u, 0x00u, 0x00u, 0x00u), "8bpp keyed Blt clipped");
    test_glyph_blt_hook(dd);
    method(dd, 2, 0);
}

static void test_gdi_user(void) {
    section("GDI fonts and metrics, USER32/IMM32 additions");
    uint32_t dc = api("gdi32.dll", "CreateCompatibleDC", 1, 0u);
    uint32_t font = api("gdi32.dll", "CreateFontA", 14, (uint32_t)-12, 0u, 0u, 0u, 700u, 0u, 0u, 0u, 0u, 0u, 0u, 0u, 0u,
                        gstr("Arial"));
    CHECK(dc && font, "dc and font");
    CHECK(api("gdi32.dll", "SelectObject", 2, dc, font) != 0, "select font returns the old one");
    uint32_t tm = galloc(56);
    CHECK(api("gdi32.dll", "GetTextMetricsA", 2, dc, tm) == 1 && MEM32(tm) == 12 && MEM32(tm + 28) == 700,
          "TEXTMETRIC");
    uint32_t widths = galloc(4 * 96), abc = galloc(12 * 96);
    CHECK(api("gdi32.dll", "GetCharWidthA", 4, dc, 32u, 127u, widths) == 1 && MEM32(widths + 4 * ('A' - 32)) > 0,
          "widths");
    CHECK(api("gdi32.dll", "GetCharWidth32A", 4, dc, 65u, 65u, widths) == 1, "GetCharWidth32A");
    CHECK(api("gdi32.dll", "GetCharABCWidthsA", 4, dc, 32u, 127u, abc) == 1 &&
              MEM32(abc + 12 * ('A' - 32) + 4) == MEM32(widths),
          "ABC b == width");
    CHECK(api("gdi32.dll", "SetBkMode", 2, dc, 1u) == 2, "SetBkMode previous OPAQUE");
    CHECK(api("gdi32.dll", "SetMapMode", 2, dc, 1u) == 1, "SetMapMode previous MM_TEXT");
    CHECK(api("gdi32.dll", "GetDeviceCaps", 2, dc, 12u) == 16, "BITSPIXEL 16");
    uint32_t bmp = api("gdi32.dll", "CreateCompatibleBitmap", 3, dc, 8u, 8u);
    CHECK(bmp && api("gdi32.dll", "SelectObject", 2, dc, bmp), "bitmap selected");
    CHECK(api("gdi32.dll", "TextOutA", 5, dc, 0u, 0u, gstr("ab"), 2u) == 1, "TextOutA");
    uint32_t lp = galloc(4 + 4 * 4);
    MEM16(lp) = 0x300, MEM16(lp + 2) = 4;
    uint32_t pal = api("gdi32.dll", "CreatePalette", 1, lp);
    CHECK(pal && api("gdi32.dll", "SelectPalette", 3, dc, pal, 0u) && api("gdi32.dll", "RealizePalette", 1, dc) == 4,
          "palette");
    CHECK(api("gdi32.dll", "UnrealizeObject", 1, pal) == 1, "UnrealizeObject");
    CHECK(api("gdi32.dll", "DeleteObject", 1, font) == 1 && api("gdi32.dll", "DeleteDC", 1, dc) == 1, "delete");
    CHECK(api("gdi32.dll", "GetStockObject", 1, 17u) == api("gdi32.dll", "GetStockObject", 1, 17u), "stock cached");

    uint32_t wd = api("user32.dll", "GetDC", 1, 0u);
    CHECK(wd && api("user32.dll", "ReleaseDC", 2, 0u, wd) == 1, "GetDC/ReleaseDC");
    CHECK(api("user32.dll", "GetDoubleClickTime", 0) == 500, "GetDoubleClickTime");
    uint32_t mn = galloc(8);
    CHECK(api("user32.dll", "GetScrollRange", 4, 0u, 0u, mn, mn + 4) == 1, "GetScrollRange");
    CHECK(api("user32.dll", "SetScrollRange", 5, 0u, 0u, 0u, 10u, 1u) == 1 &&
              api("user32.dll", "ShowScrollBar", 3, 0u, 0u, 1u),
          "scroll bars");
    uint32_t rc = galloc(16);
    CHECK(api("user32.dll", "SystemParametersInfoA", 4, 0x30u, 0u, rc, 0u) == 1 && MEM32(rc + 8) == 640,
          "SPI_GETWORKAREA");
    CHECK(api("user32.dll", "FindWindowExA", 4, 0u, 0u, gstr("x"), 0u) == 0, "FindWindowExA");
    CHECK(api("user32.dll", "EnumThreadWindows", 3, 1u, VA_ENUM_CB, 0u) == 1, "EnumThreadWindows");
    CHECK(api("imm32.dll", "ImmGetDefaultIMEWnd", 1, 0u) == 0, "ImmGetDefaultIMEWnd");
    CHECK(api("user32.dll", "GetAsyncKeyState", 1, 0x41u) == 0 && api("user32.dll", "GetKeyState", 1, 0x41u) == 0,
          "keys up");
    CHECK(api("user32.dll", "MsgWaitForMultipleObjects", 5, 0u, 0u, 0u, 0u, 0xFFu) != 0xFFFFFFFFu, "MsgWait");
    uint32_t cmd = api("kernel32.dll", "GetCommandLineA", 0);
    CHECK(cmd && strstr((const char *)hle_ptr(cmd), "-r1024x768") != NULL, "GetCommandLineA has -r");
    uint32_t hk = galloc(4), rtype = galloc(4), rbuf = galloc(260), rcb = galloc(4);
    MEM32(rcb) = 260;
    CHECK(api("advapi32.dll", "RegOpenKeyExA", 5, 0x80000002u,
              gstr("Software\\Electronic Arts\\Maxis\\SimCity 3000 Unlimited"), 0u, 0x20019u, hk) == 0,
          "SC3U registry key seeded");
    CHECK(api("advapi32.dll", "RegQueryValueExA", 6, MEM32(hk), gstr("InstalledPath"), 0u, rtype, rbuf, rcb) == 0 &&
              !strcmp((const char *)hle_ptr(rbuf), "C:\\SC3K\\Apps"),
          "InstalledPath seeded");
    api("advapi32.dll", "RegCloseKey", 1, MEM32(hk));

    /* Real Windows delivers WM_SIZE and WM_MOVE synchronously during CreateWindowExA. */
    uint32_t wc = galloc(40), cls_name = gstr("Sc3kRectTest");
    MEM32(wc + 4) = VA_WNDPROC;
    MEM32(wc + 36) = cls_name;
    CHECK(api("user32.dll", "RegisterClassA", 1, wc) != 0, "RegisterClassA");
    g_wnd_msg_n = 0, g_wnd_saw_size = 0, g_wnd_saw_move = 0;
    g_wnd_create_idx = g_wnd_size_idx = g_wnd_move_idx = -1;
    g_wnd_size_lparam = 0, g_wnd_move_lparam = 0;
    uint32_t hw =
        api("user32.dll", "CreateWindowExA", 12, 0u, cls_name, gstr("Win"), 0u, 17u, 29u, 1024u, 768u, 0u, 0u, 0u, 0u);
    CHECK(hw != 0, "CreateWindowExA returns HWND");
    CHECK(g_wnd_saw_size == 1 && g_wnd_size_lparam == ((768u << 16) | 1024u),
          "CreateWindowExA sent WM_SIZE (%d, 0x%08X)", g_wnd_saw_size, g_wnd_size_lparam);
    CHECK(g_wnd_saw_move == 1 && g_wnd_move_lparam == ((29u << 16) | 17u), "CreateWindowExA sent WM_MOVE (%d, 0x%08X)",
          g_wnd_saw_move, g_wnd_move_lparam);
    CHECK(g_wnd_create_idx >= 0 && g_wnd_size_idx > g_wnd_create_idx && g_wnd_move_idx > g_wnd_size_idx,
          "WM_CREATE -> WM_SIZE -> WM_MOVE order (%d, %d, %d)", g_wnd_create_idx, g_wnd_size_idx, g_wnd_move_idx);
    CHECK(api("user32.dll", "DestroyWindow", 1, hw) == 1, "DestroyWindow");
}

static void test_cursor(void) {
    section("LoadCursorFromFileA: .cur AND/XOR -> ARGB, SetCursor/ShowCursor");
    uint8_t cur[22 + 40 + 8 + 128 + 128];
    memset(cur, 0, sizeof cur);
    put16(cur, 2, 2);
    put16(cur, 4, 1);
    cur[6] = 32, cur[7] = 32;
    put16(cur, 6 + 4, 3);
    put16(cur, 6 + 6, 5);
    put32(cur, 6 + 8, 40 + 8 + 256);
    put32(cur, 6 + 12, 22);
    uint8_t *bih = cur + 22;
    put32(bih, 0, 40);
    put32(bih, 4, 32);
    put32(bih, 8, 64);
    put16(bih, 12, 1);
    put16(bih, 14, 1);
    memset(bih + 44, 0xFF, 3);
    uint8_t *xb = bih + 48, *ab = xb + 128;
    memset(ab, 0xFF, 128);
    for (int y = 0; y < 8; y++)
        xb[(31 - y) * 4] = 0xFF, ab[(31 - y) * 4] = 0x00;
    make_file("Apps/test.cur", cur, sizeof cur);
    uint32_t h = api("user32.dll", "LoadCursorFromFileA", 1, gstr("C:\\SC3K\\Apps\\TEST.CUR"));
    CHECK(h != 0, "decoded");
    CHECK(api("user32.dll", "LoadCursorFromFileA", 1, gstr("C:\\SC3K\\Apps\\test.cur")) == h, "cached by path");
    api("user32.dll", "SetCursor", 1, h);
    CHECK(g_cursor_w == 32 && g_cursor_h == 32 && g_cursor_hx == 3 && g_cursor_hy == 5, "host cursor %dx%d hot %d,%d",
          g_cursor_w, g_cursor_h, g_cursor_hx, g_cursor_hy);
    CHECK(g_cursor_px0 == 0xFFFFFFFFu && g_cursor_px_last == 0, "white top-left, transparent elsewhere");
    CHECK(api("user32.dll", "GetCursor", 0) == h, "user32 kept the handle");
    int d0 = g_default_cursor;
    api("user32.dll", "SetCursor", 1, api("user32.dll", "LoadCursorA", 2, 0u, 32512u));
    CHECK(g_default_cursor == d0 + 1, "a system cursor is the host default");
    api("user32.dll", "SetCursor", 1, h);
    CHECK(api("user32.dll", "ShowCursor", 1, 0u) == 0xFFFFFFFFu && g_cursor_w == 1, "hidden: a clear cursor");
    CHECK(api("user32.dll", "ShowCursor", 1, 1u) == 0 && g_cursor_w == 32, "shown again");
    CHECK(api("user32.dll", "LoadCursorFromFileA", 1, gstr("C:\\SC3K\\Apps\\none.cur")) == 0, "missing file");
}

static void test_dsound(void) {
    section("DirectSoundCreate #1: buffers, Lock wrap, play cursor (audio disabled)");
    uint32_t out = galloc(4);
    uint32_t create = hle_resolve_import2("DSOUND.dll", NULL, 1, 1);
    uint32_t a1[3] = {0, out, 0};
    CHECK(create && call_va(create, 0, 3, a1, 1) == 0, "DSOUND #1");
    uint32_t ds = MEM32(out);
    CHECK(method(ds, 6, 2, 1u, 2u) == 0, "SetCooperativeLevel");
    uint32_t wfx = galloc(18), desc = galloc(20);
    MEM16(wfx) = 1, MEM16(wfx + 2) = 1, MEM32(wfx + 4) = 22050, MEM32(wfx + 8) = 44100, MEM16(wfx + 12) = 2,
    MEM16(wfx + 14) = 16;
    MEM32(desc) = 20, MEM32(desc + 4) = 0, MEM32(desc + 8) = 44100, MEM32(desc + 16) = wfx;
    CHECK(method(ds, 3, 3, desc, out, 0u) == 0, "CreateSoundBuffer");
    uint32_t sb = MEM32(out);
    uint32_t p = galloc(16);
    CHECK(method(sb, 11, 7, 44000u, 300u, p, p + 4, p + 8, p + 12, 0u) == 0, "Lock across the end");
    CHECK(MEM32(p + 4) == 100 && MEM32(p + 12) == 200 && MEM32(p + 8) == MEM32(p) - 44000u, "wrap split");
    memset(hle_ptr(MEM32(p)), 0x11, 100);
    CHECK(method(sb, 19, 4, MEM32(p), 100u, MEM32(p + 8), 200u) == 0, "Unlock");
    CHECK(method(sb, 12, 3, 0u, 0u, 1u) == 0, "Play looping");
    uint32_t st = galloc(4);
    method(sb, 9, 1, st);
    CHECK(MEM32(st) == 5u, "status PLAYING|LOOPING (%u)", MEM32(st));
    api("kernel32.dll", "Sleep", 1, 80u);
    uint32_t pc = galloc(8);
    method(sb, 4, 2, pc, pc + 4);
    CHECK(MEM32(pc) > 0 && MEM32(pc) < 44100 && MEM32(pc + 4) != MEM32(pc), "play cursor moved to %u", MEM32(pc));
    CHECK(method(sb, 18, 0) == 0, "Stop");
    method(sb, 9, 1, st);
    CHECK(MEM32(st) == 0, "stopped");
    CHECK(method(sb, 15, 1, (uint32_t)-600) == 0 && method(sb, 6, 1, p) == 0 && (int32_t)MEM32(p) == -600, "volume");
    uint32_t dup = galloc(4);
    CHECK(method(ds, 5, 2, sb, dup) == 0 && MEM32(dup) != sb, "DuplicateSoundBuffer");
    CHECK(method(MEM32(dup), 2, 0) == 0 && method(sb, 2, 0) == 0, "Release both");
    MEM32(desc + 8) = 2205;
    method(ds, 3, 3, desc, out, 0u);
    sb = MEM32(out);
    method(sb, 12, 3, 0u, 0u, 0u);
    api("kernel32.dll", "Sleep", 1, 150u);
    method(sb, 9, 1, st);
    CHECK(MEM32(st) == 0, "one-shot buffer finished");
    uint32_t iid3d = galloc(16), iid_ks = galloc(16), iid_lis = galloc(16), p3d = galloc(4);
    MEM32(iid3d) = 0x279AFA86u, MEM32(iid_ks) = 0x31EFAC30u, MEM32(iid_lis) = 0x279AFA84u;
    CHECK(method(sb, 0, 2, iid3d, p3d) == 0 && MEM32(p3d) != 0, "QI(IDirectSound3DBuffer)");
    uint32_t b3d = MEM32(p3d);
    CHECK(method(b3d, 0, 2, iid_ks, out) == 0x80004002u && MEM32(out) == 0,
          "3DBuffer QI(IKsPropertySet) -> E_NOINTERFACE");
    CHECK(method(b3d, 2, 0) == 0, "Release 3DBuffer");
    CHECK(method(sb, 0, 2, iid_lis, out) == 0 && MEM32(out) != 0, "QI(IDirectSound3DListener)");
    CHECK(method(MEM32(out), 17, 0) == 0 && method(MEM32(out), 2, 0) == 0, "Listener Commit+Release");
    method(sb, 2, 0);
    CHECK(api("dsound.dll", "DirectSoundEnumerateA", 2, VA_ENUM_CB, 0u) == 0 && g_enum_desc &&
              !strcmp((const char *)hle_ptr(g_enum_desc), "Primary Sound Driver"),
          "DSOUND #2 enumerates");
    CHECK(hle_resolve_import2("dsound.dll", NULL, 2, 1) == hle_resolve("dsound.dll#2"), "#2 by ordinal");

    if (getenv("SC3K_TEST_SDL_AUDIO")) {
        section("SDL3 audio stream (dummy driver)");
        g_cfg.audio_enabled = 1;
        CHECK(call_va(create, 0, 3, a1, 1) == 0, "DSOUND #1 with audio");
        ds = MEM32(out);
        MEM32(desc + 8) = 44100;
        method(ds, 3, 3, desc, out, 0u);
        sb = MEM32(out);
        method(sb, 12, 3, 0u, 0u, 1u);
        uint32_t t0 = hle_ticks_ms();
        do {
            api("kernel32.dll", "Sleep", 1, 10u);
            method(sb, 4, 2, pc, pc + 4);
        } while (!MEM32(pc) && hle_ticks_ms() - t0 < 3000);
        CHECK(MEM32(pc) > 0, "mixer advanced the play cursor to %u", MEM32(pc));
        method(sb, 18, 0);
        method(sb, 2, 0);
        sc3k_audio_shutdown();
        g_cfg.audio_enabled = 0;
    }
}

static void test_winmm(void) {
    section("WINMM mmio* and timeSetEvent");
    uint8_t wav[44 + 8];
    memset(wav, 0, sizeof wav);
    memcpy(wav, "RIFF", 4);
    put32(wav, 4, 36 + 8);
    memcpy(wav + 8, "WAVEfmt ", 8);
    put32(wav, 16, 16);
    put16(wav, 20, 1);
    put16(wav, 22, 1);
    put32(wav, 24, 22050);
    put32(wav, 28, 44100);
    put16(wav, 32, 2);
    put16(wav, 34, 16);
    memcpy(wav + 36, "data", 4);
    put32(wav, 40, 8);
    make_file("Apps/test.wav", wav, sizeof wav);
    uint32_t h = api("winmm.dll", "mmioOpenA", 3, gstr("C:\\SC3K\\Apps\\test.wav"), 0u, 0u);
    CHECK(h != 0, "mmioOpenA");
    uint32_t riff = galloc(20), ck = galloc(20), buf = galloc(16);
    memcpy(hle_ptr(riff + 8), "WAVE", 4);
    CHECK(api("winmm.dll", "mmioDescend", 4, h, riff, 0u, 0x20u) == 0, "descend RIFF WAVE");
    memcpy(hle_ptr(ck), "fmt ", 4);
    CHECK(api("winmm.dll", "mmioDescend", 4, h, ck, riff, 0x10u) == 0 && MEM32(ck + 4) == 16, "find fmt");
    CHECK(api("winmm.dll", "mmioRead", 3, h, buf, 16u) == 16 && MEM32(buf + 4) == 22050, "read fmt");
    CHECK(api("winmm.dll", "mmioClose", 2, h, 0u) == 0, "mmioClose");
    uint32_t id = api("winmm.dll", "timeSetEvent", 5, 5u, 1u, VA_TIMER_CB, 0u, 1u);
    CHECK(id != 0, "timeSetEvent");
    CHECK(wait_until(&g_timer_ticks, 1, 3000), "periodic ticks %d", g_timer_ticks);
    CHECK(api("winmm.dll", "timeKillEvent", 1, id) == 0, "timeKillEvent");
    int ticks = g_timer_ticks;
    api("kernel32.dll", "Sleep", 1, 30u);
    CHECK(g_timer_ticks == ticks, "no tick after the kill");
}

static void test_cxx_uv_net(void) {
    section("MSVCP60 std::bad_alloc / MSVCIRT exception (thiscall + guest vtables)");
    uint32_t e = galloc(12), e2 = galloc(12);
    uint32_t ctor = resolve("MSVCP60.DLL", "??0bad_alloc@std@@QAE@PBD@Z");
    CHECK(thiscall(ctor, e, 1, gstr("bad allocation")) == e, "bad_alloc(const char*) returns this");
    uint32_t vt = MEM32(e);
    CHECK(vt && MEM32(vt - 4) == 0, "vtable with a zero locator slot");
    uint32_t what = thiscall(MEM32(vt + 4), e, 0);
    CHECK(what && !strcmp((const char *)hle_ptr(what), "bad allocation"), "what()");
    CHECK(thiscall(resolve("msvcp60.dll", "??0bad_alloc@std@@QAE@ABV01@@Z"), e2, 1, e) == e2, "copy");
    CHECK(MEM32(e2 + 4) != MEM32(e + 4) && !strcmp((const char *)hle_ptr(MEM32(e2 + 4)), "bad allocation"),
          "deep copy");
    thiscall(resolve("msvcp60.dll", "??1bad_alloc@std@@UAE@XZ"), e2, 0);
    CHECK(MEM32(e2 + 4) == 0, "dtor freed what");
    uint32_t heap_obj = galloc(12);
    thiscall(ctor, heap_obj, 1, gstr("x"));
    CHECK(thiscall(MEM32(vt), heap_obj, 1, 1u) == heap_obj, "scalar deleting dtor");
    uint32_t x = galloc(12);
    CHECK(thiscall(resolve("MSVCIRT.dll", "??0exception@@QAE@XZ"), x, 0) == x, "exception()");
    what = thiscall(MEM32(MEM32(x) + 4), x, 0);
    CHECK(!strcmp((const char *)hle_ptr(what), "Unknown exception"), "default what()");
    CHECK(thiscall(resolve("msvcirt.dll", "??0exception@@QAE@ABV0@@Z"), e2, 1, x) == e2, "exception copy");
    thiscall(resolve("msvcirt.dll", "??1exception@@UAE@XZ"), x, 0);

    section("UV.DLL uV_* (cdecl) honours skip_intro");
    const char *uv[] = {"uV_Open",           "uV_Close",      "uV_Stop",           "uV_Pause",
                        "uV_SetAudioVolume", "uV_is_Playing", "uV_Play_FromHandle"};
    for (size_t i = 0; i < 7; i++)
        CHECK(hle_resolve_import2("UV.dll", uv[i], 0, 0) != 0, "%s resolves", uv[i]);
    uint32_t args[3] = {0, gstr("INTRO.TGQ"), 0};
    g_cfg.skip_intro = 1;
    CHECK(call_va(resolve("uv.dll", "uV_Open"), 0, 3, args, 0) == 0, "skip_intro: no movie");
    g_cfg.skip_intro = 0;
    uint32_t mv = call_va(resolve("uv.dll", "uV_Open"), 0, 3, args, 0);
    CHECK(mv != 0, "movie handle");
    CHECK(call_va(resolve("uv.dll", "uV_Play_FromHandle"), 0, 1, &mv, 0) == 0, "play starts");
    CHECK(call_va(resolve("uv.dll", "uV_is_Playing"), 0, 1, &mv, 0) == 0, "and is done");
    call_va(resolve("uv.dll", "uV_Close"), 0, 1, &mv, 0);

    section("SHELL32 web links");
    static const char k_exchange[] = "https://community.simtropolis.com/files/category/41-simcity-3000-files/";
    CHECK(api("shell32.dll", "ShellExecuteA", 6, 0u, gstr("open"), gstr("http://www.simcity.com/"), 0u, 0u, 1u) > 32u &&
              !strcmp(g_opened_url, k_exchange),
          "simcity.com opens the Simtropolis SC3000 exchange");
    CHECK(api("shell32.dll", "ShellExecuteA", 6, 0u, gstr("open"),
              gstr("url:file://C:\\SC3K\\Apps\\Res/Text/English/Publish.html"), 0u, 0u, 1u) > 32u &&
              !strcmp(g_opened_url, k_exchange),
          "the exchange button's Publish.html opens Simtropolis");
    char u[256];
    CHECK(!sc3k_shell_url("url:file://C:\\SC3K\\Apps\\Res/Text/English/Other.html", u, sizeof u) &&
              !sc3k_shell_url("file:///etc/Publish.html.bak", u, sizeof u),
          "other local files are refused");
    CHECK(sc3k_shell_url("HTTP://SimCity.com:80/en-us/CityFiles.html", u, sizeof u) && !strcmp(u, k_exchange),
          "any simcity.com page maps there");
    CHECK(sc3k_shell_url("https://example.org/a?b=1", u, sizeof u) && !strcmp(u, "https://example.org/a?b=1"),
          "other web URLs pass through");
    g_opened_url[0] = 0;
    CHECK(api("shell32.dll", "ShellExecuteA", 6, 0u, gstr("open"), gstr("C:\\SC3K\\Apps\\SC3U.exe"), 0u, 0u, 1u) ==
                  31u &&
              api("shell32.dll", "ShellExecuteA", 6, 0u, 0u, gstr("file:///etc/passwd"), 0u, 0u, 1u) == 31u &&
              api("shell32.dll", "ShellExecuteA", 6, 0u, gstr("print"), gstr("http://www.simcity.com/"), 0u, 0u, 1u) ==
                  31u &&
              !g_opened_url[0],
          "files, other schemes and verbs are refused");
    CHECK(!sc3k_shell_url("http://notsimcity.com/", u, sizeof u) || strcmp(u, k_exchange),
          "look-alike hosts are not remapped");

    section("WSOCK32 offline and MSVCRT fail stubs");
    uint32_t wsa = galloc(400);
    CHECK(api("wsock32.dll", "WSAStartup", 2, 0x101u, wsa) == 0 && MEM16(wsa) == 0x101, "WSAStartup");
    CHECK(api("wsock32.dll", "socket", 3, 2u, 1u, 0u) == 0xFFFFFFFFu, "socket fails");
    CHECK(api("wsock32.dll", "gethostbyname", 1, gstr("www.simcity.com")) == 0 &&
              api("wsock32.dll", "WSAGetLastError", 0) == 11001u,
          "no names resolve");
    CHECK(api("wsock32.dll", "connect", 3, 5u, 0u, 0u) == 0xFFFFFFFFu &&
              api("wsock32.dll", "shutdown", 2, 5u, 2u) == 0xFFFFFFFFu,
          "socket calls fail");
    CHECK(api("wsock32.dll", "inet_addr", 1, gstr("10.1.2.3")) == 0x0302010Au, "inet_addr");
    CHECK(!strcmp((const char *)hle_ptr(api("wsock32.dll", "inet_ntoa", 1, 0x0302010Au)), "10.1.2.3"), "inet_ntoa");
    uint32_t set = galloc(8);
    MEM32(set) = 1, MEM32(set + 4) = 77;
    CHECK(api("wsock32.dll", "__WSAFDIsSet", 2, 77u, set) == 1, "__WSAFDIsSet");
    CHECK(api("wsock32.dll", "WSAAsyncSelect", 4, 5u, 1u, 0x400u, 0x3Fu) == 0, "WSAAsyncSelect");
    CHECK(api("kernel32.dll", "CreateFileW", 7, 0u, 0u, 0u, 0u, 0u, 0u, 0u) == 0xFFFFFFFFu &&
              api("kernel32.dll", "GetLastError", 0) == 120u,
          "CreateFileW fails ERROR_CALL_NOT_IMPLEMENTED");
    CHECK(api("kernel32.dll", "CreateProcessW", 10, 0u, 0u, 0u, 0u, 0u, 0u, 0u, 0u, 0u, 0u) == 0, "CreateProcessW");
}

/* --imports FILE: lines "dll name" (or "dll #N"); every one must resolve. */
static int check_imports(const char *path) {
    FILE *f = fopen(path, "r");
    if (!f) return -1;
    char dll[128], name[256];
    int n = 0, bad = 0;
    while (fscanf(f, "%127s %255s", dll, name) == 2) {
        int by_ord = name[0] == '#';
        uint32_t va = hle_resolve_import2(dll, by_ord ? NULL : name, by_ord ? (uint32_t)atoi(name + 1) : 0u, by_ord);
        n++;
        if (!va) {
            bad++;
            fprintf(stderr, "unresolved %s!%s\n", dll, name);
        }
    }
    fclose(f);
    printf("-- strict bind of the game's system imports: %d resolved, %d unresolved\n", n - bad, bad);
    return bad;
}

static void register_all(void) {
    win32hle_register(win32hle_kernel32);
    win32hle_register(win32hle_kernel32_ext);
    win32hle_register(win32hle_kernel32_crt);
    win32hle_register(win32hle_module);
    win32hle_register(win32hle_gdi32);
    win32hle_register(win32hle_user32);
    win32hle_register(win32hle_winmm);
    win32hle_register(win32hle_wsock32);
    win32hle_register(win32hle_ole32);
    win32hle_register(win32hle_advapi32);
    win32hle_register(win32hle_ddraw);
    win32hle_register(win32hle_dinput);
    sc3k_win32_ext_register();
    sc3k_gzcom_hle_register();
    sc3k_uv_hle_register();
    sc3k_audio_register();
}

int main(int argc, char **argv) {
    /* sc3k_win32_ext_register chdirs into the guest's Apps dir: take the path first */
    static char imports_abs[1024];
    const char *imports = NULL;
    for (int i = 1; i + 1 < argc; i++)
        if (!strcmp(argv[i], "--imports")) imports = realpath(argv[i + 1], imports_abs) ? imports_abs : argv[i + 1];
    const char *root = getenv("SC3K_TEST_ROOT");
    snprintf(g_root, sizeof g_root, "%s", root ? root : "/tmp/sc3k_selftest_multidll");
    g_cfg.skip_intro = 1, g_cfg.headless = 0, g_cfg.audio_enabled = 0, g_cfg.audio_volume = 1.f;
    make_dirs();
    hle_mem_init();
    register_all();
    test_modules();
    test_pe_and_loader();
    test_paths();
    test_apc_threads();
    test_ddraw();
    test_ddraw_bounds();
    test_gdi_user();
    test_cursor();
    test_dsound();
    test_winmm();
    test_cxx_uv_net();
    if (imports) CHECK(check_imports(imports) == 0, "game imports all resolve in strict mode");
    printf("selftest_multidll: %d passed, %d failed\n", g_pass, g_fail);
    return g_fail ? 1 : 0;
}
