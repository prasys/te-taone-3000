/*
 * module.c - modules and their resources: LoadLibraryA, GetModuleHandleA,
 * GetModuleFileNameA, GetProcAddress, FindResourceA and friends, LoadStringA,
 * and the current directory.
 *
 * Four kinds of module (HLE_MOD_*):
 *   - the main image, mapped by the host at its base (hle_module_add);
 *   - a lifted DLL, mapped by the host at its fixed dense-rebased base and
 *     registered (hle_module_register_lifted); LoadLibraryA runs its DllMain;
 *   - a DLL file nobody lifted, mapped wherever there is room and relocated
 *     (resource DLLs: its code, if any, is never run);
 *   - a system DLL (kernel32, ddraw, ...), which has no image: its handle is a
 *     pseudo-module whose GetProcAddress answers from the shim registry.
 */
#define _GNU_SOURCE
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <unistd.h>
#include "win32hle.h"
#include "pe_loader.h"

#define ERROR_MOD_NOT_FOUND       126u
#define ERROR_PROC_NOT_FOUND      127u
#define ERROR_RESOURCE_NOT_FOUND 1814u

#define ERROR_DLL_INIT_FAILED    1114u
#define LOAD_DONT_RESOLVE           1u        /* DONT_RESOLVE_DLL_REFERENCES */
#define LOAD_AS_DATAFILE            2u        /* LOAD_LIBRARY_AS_DATAFILE */

static hle_module_t g_mod[HLE_MAX_MODULES];
static int g_nmod;
static int g_main = -1;

/* msvcp60/msvcirt/uv are HLE'd for SC3K: answering them as pseudo-modules
 * keeps the plugin scan (LoadLibraryA of every *.dll) from mapping them. */
static const char *const g_system[] = {
    "kernel32", "user32", "gdi32", "advapi32", "shell32", "ole32", "oleaut32", "winmm",
    "wsock32", "ws2_32", "ddraw", "dsound", "dinput", "version", "comctl32", "comdlg32",
    "ntdll", "msvcrt", "imm32", "mpr", "rpcrt4", "uuid", "dplayx", "d3dim",
    "msvcp60", "msvcirt", "uv",
};

static void base_of(const char *path, char *out, size_t n) {
    const char *b = path + strlen(path);
    while (b > path && b[-1] != '\\' && b[-1] != '/' && b[-1] != ':') b--;
    size_t k = 0;
    for (; b[k] && k + 1 < n; k++) out[k] = (char)(b[k] >= 'A' && b[k] <= 'Z' ? b[k] + 32 : b[k]);
    out[k] = 0;
    if (!strchr(out, '.') && k + 4 < n) strcat(out, ".dll");
}

static int find_mod(uint32_t h) {
    if (!h && g_main >= 0) return g_main;
    for (int i = 0; i < g_nmod; i++) if (g_mod[i].base == h) return i;
    return -1;
}
static int find_by_name(const char *name) {
    char b[64];
    base_of(name, b, sizeof b);
    for (int i = 0; i < g_nmod; i++) if (!strcmp(g_mod[i].base_name, b)) return i;
    return -1;
}

static int module_new(const char *guest_path, uint32_t base, uint32_t rsrc_rva, uint32_t rsrc_size, int kind) {
    if (g_nmod >= HLE_MAX_MODULES) hle_fatal("module table full (%d): %s", HLE_MAX_MODULES, guest_path);
    int i = g_nmod++;
    memset(&g_mod[i], 0, sizeof g_mod[i]);
    snprintf(g_mod[i].guest, sizeof g_mod[i].guest, "%s", guest_path);
    base_of(guest_path, g_mod[i].base_name, sizeof g_mod[i].base_name);
    g_mod[i].base = base, g_mod[i].rsrc = rsrc_rva, g_mod[i].rsrc_size = rsrc_size, g_mod[i].refs = 1;
    g_mod[i].kind = kind;
    if (kind == HLE_MOD_MAIN) g_main = i;
    return i;
}

int hle_module_add(const char *guest_path, uint32_t base, uint32_t rsrc_rva, uint32_t rsrc_size, int main_image) {
    return module_new(guest_path, base, rsrc_rva, rsrc_size, main_image ? HLE_MOD_MAIN : HLE_MOD_DATAFILE);
}

/* A lifted DLL starts unloaded (refs 0): the guest's first LoadLibraryA
 * attaches it, as Windows does for a dynamically loaded plugin. */
void hle_module_register_lifted(const char *guest_path, uint32_t base, uint32_t span, uint32_t entry,
                                uint32_t rsrc_rva, uint32_t rsrc_size, int is_main) {
    int i = base ? find_mod(base) : -1;
    if (i < 0) i = module_new(guest_path, base, rsrc_rva, rsrc_size, is_main ? HLE_MOD_MAIN : HLE_MOD_LIFTED);
    hle_module_t *m = &g_mod[i];
    snprintf(m->guest, sizeof m->guest, "%s", guest_path);
    base_of(guest_path, m->base_name, sizeof m->base_name);
    m->kind = is_main ? HLE_MOD_MAIN : HLE_MOD_LIFTED;
    m->span = span, m->entry = entry, m->rsrc = rsrc_rva, m->rsrc_size = rsrc_size;
    m->refs = is_main ? 1 : 0;
    if (is_main) g_main = i;
}

const hle_module_t *hle_module_of(uint32_t va) {
    for (int i = 0; i < g_nmod; i++)
        if (g_mod[i].span && va - g_mod[i].base < g_mod[i].span) return &g_mod[i];
    return NULL;
}
const hle_module_t *hle_module_by_name(const char *name) {
    int i = name ? find_by_name(name) : -1;
    return i >= 0 ? &g_mod[i] : NULL;
}
int hle_module_count(void) { return g_nmod; }

int hle_eh_in_code(uint32_t va, uint32_t size) {
    if (hle_eh_in_code_hook) return hle_eh_in_code_hook(va, size);
    const hle_module_t *m = hle_module_of(va);
    return m && (m->kind == HLE_MOD_MAIN || m->kind == HLE_MOD_LIFTED) && va + size - m->base <= m->span;
}

int hle_module_call_dllmain(uint32_t h) {
    int i = find_mod(h);
    if (i < 0) return 0;
    hle_module_t *m = &g_mod[i];
    if (m->kind != HLE_MOD_LIFTED || m->attached) return 1;
    if (!m->entry || m->entry == m->base) return m->attached = 1;
    uint32_t args[3] = { m->base, 1u, 0u };              /* DLL_PROCESS_ATTACH */
    if (!hle_call_guest(m->entry, 3, args)) {
        fprintf(stderr, "[module] %s: DllMain(DLL_PROCESS_ATTACH) failed\n", m->base_name);
        return 0;
    }
    return m->attached = 1;
}

/* Older hosts set only the main image's path. */
void hle_set_module_path(const char *real) {
    char g[260];
    hle_guest_path(real, g, sizeof g);
    if (g_main >= 0) snprintf(g_mod[g_main].guest, sizeof g_mod[g_main].guest, "%s", g);
    else hle_module_add(g, 0x00400000u, 0, 0, 1);
}

static uint32_t system_module(const char *name) {
    char b[64];
    base_of(name, b, sizeof b);
    char *dot = strrchr(b, '.');
    if (dot && strcmp(dot, ".dll")) return 0;
    if (dot) *dot = 0;
    for (size_t k = 0; k < sizeof g_system / sizeof *g_system; k++)
        if (!strcmp(b, g_system[k])) {
            int i = find_by_name(name);
            if (i < 0) i = module_new(name, 0x7E000000u + 0x10000u * (uint32_t)k, 0, 0, HLE_MOD_SYSTEM);
            return g_mod[i].base;
        }
    return 0;
}

/* ---- exports ----
 * IMAGE_EXPORT_DIRECTORY at DataDirectory[0]: +0x10 Base, +0x14 NumberOfFunctions,
 * +0x18 NumberOfNames, +0x1C AddressOfFunctions, +0x20 AddressOfNames,
 * +0x24 AddressOfNameOrdinals. An RVA inside the directory is a forwarder
 * ("DLL.Name" or "DLL.#N"). */
static uint32_t export_forward(const char *fwd) {
    char dll[64], name[128];
    const char *dot = strchr(fwd, '.');
    if (!dot || (size_t)(dot - fwd) >= sizeof dll - 4) return 0;
    snprintf(dll, sizeof dll, "%.*s.dll", (int)(dot - fwd), fwd);
    snprintf(name, sizeof name, "%s", dot + 1);
    if (name[0] == '#') return hle_resolve_import2(dll, NULL, (uint32_t)atoi(name + 1), 1);
    return hle_resolve_import2(dll, name, 0, 0);
}
uint32_t hle_module_export(uint32_t base, const char *name, uint32_t ord, int by_ord) {
    if (!base || MEM16(base) != 0x5A4D) return 0;
    uint32_t nt = base + MEM32(base + 0x3C);
    if (MEM32(nt) != 0x00004550u || MEM16(nt + 24) != 0x10B) return 0;
    uint32_t dir_rva = MEM32(nt + 24 + 0x60), dir_size = MEM32(nt + 24 + 0x64);
    if (!dir_rva || !dir_size) return 0;
    uint32_t ed = base + dir_rva, nfunc = MEM32(ed + 0x14), nname = MEM32(ed + 0x18);
    uint32_t funcs = base + MEM32(ed + 0x1C), names = base + MEM32(ed + 0x20), ords = base + MEM32(ed + 0x24);
    uint32_t idx = 0xFFFFFFFFu;
    if (by_ord) {
        idx = ord - MEM32(ed + 0x10);
    } else if (name) {
        for (uint32_t lo = 0, hi = nname; lo < hi;) {     /* AddressOfNames is sorted */
            uint32_t mid = lo + (hi - lo) / 2;
            int c = strcmp((const char *)hle_ptr(base + MEM32(names + 4 * mid)), name);
            if (!c) { idx = MEM16(ords + 2 * mid); break; }
            if (c < 0) lo = mid + 1; else hi = mid;
        }
    }
    if (idx >= nfunc) return 0;
    uint32_t rva = MEM32(funcs + 4 * idx);
    if (!rva) return 0;
    if (rva - dir_rva < dir_size) return export_forward((const char *)hle_ptr(base + rva));
    return base + rva;
}

static uint32_t system_export(const char *base_name, const char *name, uint32_t ord, int by_ord) {
    char key[160];
    if (by_ord) {
        snprintf(key, sizeof key, "%s#%u", base_name, ord);
        return hle_resolve(key);
    }
    snprintf(key, sizeof key, "%s!%s", base_name, name);
    uint32_t va = hle_resolve(key);
    return va ? va : hle_resolve(name);
}

uint32_t hle_resolve_import2(const char *dll, const char *name, uint32_t ord, int by_ord) {
    char b[64];
    base_of(dll ? dll : "", b, sizeof b);
    if (!by_ord && name) {
        char key[160];
        snprintf(key, sizeof key, "%s!%s", b, name);
        uint32_t va = hle_resolve(key);
        if (va) return va;
    }
    int i = find_by_name(b);
    if (i >= 0 && (g_mod[i].kind == HLE_MOD_LIFTED || g_mod[i].kind == HLE_MOD_MAIN))
        return hle_module_export(g_mod[i].base, name, ord, by_ord);
    return system_export(b, name, ord, by_ord);
}

static void k_GetModuleHandleA(void) {
    const char *name = ASTR(0);
    if (!name) RET(g_main >= 0 ? g_mod[g_main].base : 0x00400000u, 1);
    int i = find_by_name(name);
    if (i >= 0 && (g_mod[i].refs > 0 || g_mod[i].kind == HLE_MOD_SYSTEM)) RET(g_mod[i].base, 1);
    uint32_t s = i < 0 ? system_module(name) : 0;
    if (!s) hle_set_last_error(ERROR_MOD_NOT_FOUND);
    RET(s, 1);
}

static void k_GetModuleFileNameA(void) {                 /* (hModule, buf, size) */
    int i = find_mod(A32(0));
    char *buf = ASTR(1);
    uint32_t size = A32(2);
    char sys[300];
    const char *p = i < 0                            ? NULL
                    : g_mod[i].kind == HLE_MOD_SYSTEM ? (snprintf(sys, sizeof sys, "C:\\WINDOWS\\SYSTEM32\\%s", g_mod[i].base_name), sys)
                                                      : g_mod[i].guest;
    if (!p) { hle_set_last_error(ERROR_MOD_NOT_FOUND); RET(0, 3); }
    uint32_t n = (uint32_t)strlen(p);
    if (!buf || !size) RET(0, 3);
    if (n >= size) n = size - 1;
    memcpy(buf, p, n), buf[n] = 0;
    RET(n, 3);
}

/* Map a DLL nobody lifted (a resource-only DLL): its code is never run. */
static uint32_t load_datafile(const char *name) {
    char host[1024];
    int found = hle_host_path(name, host, sizeof host);
    if (!found && g_main >= 0) {                         /* the exe's own directory */
        char g[600];
        const char *bs = strrchr(g_mod[g_main].guest, '\\');
        snprintf(g, sizeof g, "%.*s\\%s", bs ? (int)(bs - g_mod[g_main].guest) : 0, g_mod[g_main].guest, name);
        found = hle_host_path(g, host, sizeof host);
    }
    pe_image img;
    if (!found || recomp_pe_map_any(host, &img) != 0) {
        fprintf(stderr, "[module] LoadLibrary(\"%s\"): not found\n", name);
        hle_set_last_error(ERROR_MOD_NOT_FOUND);
        return 0;
    }
    char g[600];
    hle_guest_path(host, g, sizeof g);
    int i = module_new(g, img.base, img.resource_rva, img.resource_size, HLE_MOD_DATAFILE);
    g_mod[i].span = img.span;
    fprintf(stderr, "[module] LoadLibrary(\"%s\") -> 0x%08X (data only: its code is not run)\n", name, img.base);
    return img.base;
}

static uint32_t load_library(const char *name, uint32_t flags) {
    if (!name) { hle_set_last_error(ERROR_MOD_NOT_FOUND); return 0; }
    int i = find_by_name(name);
    if (i < 0) {
        uint32_t s = system_module(name);
        return s ? s : load_datafile(name);
    }
    hle_module_t *m = &g_mod[i];
    m->refs++;
    if (m->kind != HLE_MOD_LIFTED || (flags & (LOAD_DONT_RESOLVE | LOAD_AS_DATAFILE))) return m->base;
    if (!hle_module_call_dllmain(m->base)) {
        m->refs--;
        hle_set_last_error(ERROR_DLL_INIT_FAILED);
        return 0;
    }
    return m->base;
}
static void k_LoadLibraryA(void) { RET(load_library(ASTR(0), 0), 1); }
static void k_LoadLibraryExA(void) { RET(load_library(ASTR(0), A32(2)), 3); }   /* (name, hFile, flags) */
/* Counting only: a lifted image's code and data stay where they are for the
 * whole run (another module may still hold its function pointers). */
static void k_FreeLibrary(void) {
    int i = find_mod(A32(0));
    if (i < 0 || !A32(0)) { hle_set_last_error(ERROR_MOD_NOT_FOUND); RET(0, 1); }
    if (g_mod[i].refs > 0 && g_mod[i].kind != HLE_MOD_MAIN) g_mod[i].refs--;
    RET(1, 1);
}
static void k_DisableThreadLibraryCalls(void) { RET(1, 1); }

static void k_GetProcAddress(void) {                     /* (hModule, name or ordinal) */
    int i = find_mod(A32(0));
    uint32_t n = A32(1), va = 0;
    int by_ord = n < 0x10000u;
    const char *name = by_ord ? NULL : (const char *)hle_ptr(n);
    if (i >= 0 && g_mod[i].kind == HLE_MOD_SYSTEM) va = system_export(g_mod[i].base_name, name, n, by_ord);
    else if (i >= 0) va = hle_module_export(g_mod[i].base, name, n, by_ord);
    if (!va) {
        char what[160];
        if (by_ord) snprintf(what, sizeof what, "#%u", n); else snprintf(what, sizeof what, "%s", name);
        if (win32hle_trace) fprintf(stderr, "[module] GetProcAddress(%s, %s): not answered\n", i >= 0 ? g_mod[i].base_name : "?", what);
        hle_set_last_error(ERROR_PROC_NOT_FOUND);
    }
    RET(va, 2);
}

/* ---- resources ----
 * The resource directory is a three-level tree (type, name, language) of
 * IMAGE_RESOURCE_DIRECTORY {.., u16 named, u16 ids} + {u32 name, u32 off}
 * entries; an offset with the top bit set is a subdirectory, else an
 * IMAGE_RESOURCE_DATA_ENTRY {rva, size, codepage, 0}. An HRSRC is the data
 * entry's address. */
static int name_matches(uint32_t root, uint32_t entry_name, uint32_t want) {
    if (want < 0x10000u) return !(entry_name & 0x80000000u) && entry_name == want;
    const char *w = (const char *)hle_ptr(want);
    if (w[0] == '#') return !(entry_name & 0x80000000u) && entry_name == (uint32_t)atoi(w + 1);
    if (!(entry_name & 0x80000000u)) return 0;
    uint32_t s = root + (entry_name & 0x7FFFFFFFu);
    uint16_t len = MEM16(s);
    if (strlen(w) != len) return 0;
    for (uint16_t k = 0; k < len; k++) {
        uint16_t c = MEM16(s + 2 + 2u * k);
        if ((c < 128 ? (c | 0x20) : c) != (uint16_t)((uint8_t)w[k] | 0x20)) return 0;
    }
    return 1;
}
/* Find `want` in the directory at dir; 0 for any (the first). Returns the
 * entry's offset word. */
static uint32_t dir_lookup(uint32_t root, uint32_t dir, uint32_t want, int any) {
    uint32_t n = (uint32_t)MEM16(dir + 12) + MEM16(dir + 14);
    for (uint32_t k = 0; k < n; k++) {
        uint32_t e = dir + 16 + 8 * k;
        if (any || name_matches(root, MEM32(e), want)) return MEM32(e + 4);
    }
    return 0xFFFFFFFFu;
}
/* The main image is registered before it is mapped (hle_set_module_path runs
 * first), so its resource directory is filled in lazily here, on the first
 * lookup, from the now-mapped PE's DataDirectory[2]. Without this an EXE's own
 * resources (MFC's strings, dialogs, menus) are invisible and MFC aborts. */
static void ensure_rsrc(int m) {
    if (m < 0 || g_mod[m].rsrc || !g_mod[m].base) return;
    uint32_t base = g_mod[m].base;
    if (MEM16(base) != 0x5A4D) return;                   /* 'MZ' */
    uint32_t nt = base + MEM32(base + 0x3C);
    if (MEM32(nt) != 0x00004550u || MEM16(nt + 24) != 0x10B) return;   /* 'PE\0\0', PE32 */
    uint32_t dd = nt + 24 + 0x70;                        /* optional header + DataDirectory[2] (resource) */
    g_mod[m].rsrc = MEM32(dd), g_mod[m].rsrc_size = MEM32(dd + 4);
}
static uint32_t find_resource(int m, uint32_t name, uint32_t type) {
    ensure_rsrc(m);
    if (m < 0 || !g_mod[m].rsrc) return 0;
    uint32_t root = g_mod[m].base + g_mod[m].rsrc;
    uint32_t t = dir_lookup(root, root, type, 0);
    if (t == 0xFFFFFFFFu || !(t & 0x80000000u)) return 0;
    uint32_t nm = dir_lookup(root, root + (t & 0x7FFFFFFFu), name, 0);
    if (nm == 0xFFFFFFFFu || !(nm & 0x80000000u)) return 0;
    uint32_t lang = dir_lookup(root, root + (nm & 0x7FFFFFFFu), 0, 1);
    if (lang == 0xFFFFFFFFu || (lang & 0x80000000u)) return 0;
    return root + lang;
}

uint32_t hle_find_resource(uint32_t hmod, uint32_t name, uint32_t type) {
    return find_resource(find_mod(hmod), name, type);
}
uint32_t hle_resource_data(uint32_t hmod, uint32_t hrsrc, uint32_t *size) {
    int m = find_mod(hmod);
    if (!hrsrc) return 0;
    if (m < 0) {                                          /* a NULL/odd module: find the owner */
        for (int i = 0; i < g_nmod && m < 0; i++)
            if (g_mod[i].rsrc && hrsrc >= g_mod[i].base + g_mod[i].rsrc && hrsrc < g_mod[i].base + g_mod[i].rsrc + g_mod[i].rsrc_size) m = i;
        if (m < 0) return 0;
    }
    if (size) *size = MEM32(hrsrc + 4);
    return g_mod[m].base + MEM32(hrsrc);
}

/* The last dialog template looked up, so a dialog made from its bytes
 * (CreateDialogIndirectParamA) can still be named by its resource ID. A game
 * may copy the template first (to edit its styles), so this is the last one
 * found, not one at the template's address. */
static uint32_t g_last_dialog_id, g_last_dialog_rsrc;
uint32_t hle_dialog_resource_id(uint32_t tmpl) {
    (void)tmpl;
    return g_last_dialog_rsrc ? g_last_dialog_id : 0;
}
static void k_FindResourceA(void) {                      /* (hModule, name, type) */
    uint32_t r = hle_find_resource(A32(0), A32(1), A32(2));
    if (r && A32(2) == 5 && A32(1) < 0x10000u) g_last_dialog_id = A32(1), g_last_dialog_rsrc = r;
    if (!r) hle_set_last_error(ERROR_RESOURCE_NOT_FOUND);
    RET(r, 3);
}
static void k_LoadResource(void)   { RET(hle_resource_data(A32(0), A32(1), NULL), 2); }
static void k_LockResource(void)   { RET(A32(0), 1); }
static void k_FreeResource(void)   { RET(0, 1); }
static void k_SizeofResource(void) { uint32_t n = 0; hle_resource_data(A32(0), A32(1), &n); RET(n, 2); }

/* LoadStringA(hInstance, id, buf, n): string tables are blocks of 16 counted
 * UTF-16 strings, block id/16 + 1. */
int hle_load_string(uint32_t hmod, uint32_t id, char *buf, int n) {
    uint32_t r = hle_find_resource(hmod, id / 16 + 1, 6);
    uint32_t size = 0, p = r ? hle_resource_data(hmod, r, &size) : 0;
    if (!p || !buf || n <= 0) { if (buf && n > 0) buf[0] = 0; return 0; }
    for (uint32_t k = 0; k < id % 16; k++) p += 2 + 2u * MEM16(p);
    int len = MEM16(p), k = 0;
    for (; k < len && k < n - 1; k++) {
        uint16_t c = MEM16(p + 2 + 2u * (uint32_t)k);
        buf[k] = (char)(c < 256 ? c : '?');
    }
    buf[k] = 0;
    return k;
}
static void k_LoadStringA(void) { RET((uint32_t)hle_load_string(A32(0), A32(1), ASTR(2), (int)A32(3)), 4); }

/* ---- the current directory, as the guest sees it ---- */
static void k_GetCurrentDirectoryA(void) {               /* (size, buf) */
    char cwd[1024], g[1024];
    if (!getcwd(cwd, sizeof cwd)) cwd[0] = 0;
    hle_guest_path(cwd, g, sizeof g);
    uint32_t n = (uint32_t)strlen(g), size = A32(0);
    char *buf = ASTR(1);
    if (!buf || n + 1 > size) RET(n + 1, 2);
    memcpy(buf, g, n + 1);
    RET(n, 2);
}
static void k_SetCurrentDirectoryA(void) {
    char host[1024];
    if (hle_host_path(ASTR(0), host, sizeof host) && chdir(host) == 0) RET(1, 1);
    hle_set_last_error(3u);                               /* ERROR_PATH_NOT_FOUND */
    RET(0, 1);
}

const win32hle_shim win32hle_module[] = {
    { "GetModuleHandleA",     k_GetModuleHandleA },
    { "GetModuleFileNameA",   k_GetModuleFileNameA },
    { "LoadLibraryA",         k_LoadLibraryA },
    { "LoadLibraryExA",       k_LoadLibraryExA },
    { "DisableThreadLibraryCalls", k_DisableThreadLibraryCalls },
    { "FreeLibrary",          k_FreeLibrary },
    { "GetProcAddress",       k_GetProcAddress },
    { "FindResourceA",        k_FindResourceA },
    { "LoadResource",         k_LoadResource },
    { "LockResource",         k_LockResource },
    { "FreeResource",         k_FreeResource },
    { "SizeofResource",       k_SizeofResource },
    { "LoadStringA",          k_LoadStringA },
    { "GetCurrentDirectoryA", k_GetCurrentDirectoryA },
    { "SetCurrentDirectoryA", k_SetCurrentDirectoryA },
    { 0, 0 }
};
