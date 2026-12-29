/* Adapted from nanofives/sc3kre re/harness/src/sc3autosave.c and sc3resize.c PAUSEKEY/SPEEDKEYS (MIT).
 * The game's own pause, speed, Save and Load commands, called on the guest thread from the message pump only:
 * the pump runs between frames, outside any engine call, exactly where the File menu's Save runs.
 * Thread 0 never reads guest memory here; it only raises g_check once a second. Every guest pointer is
 * untrusted: objects are matched by vtable and every slot must resolve to lifted code before it is called. */
#include "sc3k_autosave.h"

#include "sc3k_config.h"
#include "sc3k_mods.h"
#include "win32hle.h"

#include <fcntl.h>
#include <pthread.h>
#include <stdarg.h>
#include <stdatomic.h>
#include <stdio.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#define SC3U_APP_PTR 0x004FA86Cu
#define SC3U_FRAMEWORK_PTR 0x004FAB74u
#define SC3U_OPERATOR_NEW 0x004B4890u
#define SC3U_COM_DIRECTOR 0x00484573u
#define SC3U_VARIANT_CTOR 0x0046ECC0u
#define SC3U_RZSTRING_COPY 0x00406F26u
#define SC3U_STDSTRING_FREE 0x0040204Bu
#define SC3U_WINDOW_MANAGER 0x004703A7u
#define SC3U_MAIN_MENU_PTR 0x004FAA3Cu
#define SC3U_MAIN_MENU_VT 0x004D2C20u
#define SC3U_MAIN_MENU_END 0x0043B6C3u
#define GZWIN_MANAGER_VT (0x006E0000u + 0x2DB80u)
#define SIMCITY_CITY_VT (0x007D0000u + 0x13260u)
#define GZSERVICE_MSG_VT (0x00620000u + 0x14618u)

#define SAVE_CMD_CLSID 0x410438DDu
#define SAVE_CMD_IID 0x006856F7u
#define LOAD_CMD_CLSID 0x610438A4u
#define LOAD_SAVED_CITY 0x83172AD7u
#define MENU_CLOSED 0x712BF5BDu
#define MSG_SERVER_CLSID 0x64063387u
#define MSG_SERVER_IID 0xC1085722u
#define MSG_PAUSE 0xC2A35D7Eu
#define MSG_RESUME 0xC2A35D80u
#define MSG_SPEED 0xC2684065u

#define CITY_PAUSE_DEPTH 0x140u
#define CITY_LOCK_COUNT 0x144u
#define CITY_MIN_BYTES 0x200u
#define WM_MODAL_WINDOW 0x30u
#define WM_MODAL_DEPTH 0x194u
#define WM_MIN_BYTES 0x198u
#define OPEN_WAIT_MS 60000u
#define GUEST_PATH_MAX 260
#define SCRATCH_BYTES 0x400u
#define SETTLE_MS 20000u
#define AUTOSAVE_SLOTS_MAX 9

static uint64_t mono_ms(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000u + (uint64_t)ts.tv_nsec / 1000000u;
}
uint64_t (*sc3k_autosave_clock_ms)(void) = mono_ms;

static atomic_int g_check;
static uint64_t g_host_last;
static __thread int t_game_thread;
static int g_busy;

static pthread_mutex_t g_status_mx = PTHREAD_MUTEX_INITIALIZER;
static char g_status[384] = "No autosave yet.";

__attribute__((format(printf, 1, 2))) static void set_status(const char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    pthread_mutex_lock(&g_status_mx);
    vsnprintf(g_status, sizeof g_status, fmt, ap);
    pthread_mutex_unlock(&g_status_mx);
    va_end(ap);
}

void sc3k_autosave_status(char *out, size_t n) {
    if (!out || !n) return;
    pthread_mutex_lock(&g_status_mx);
    snprintf(out, n, "%s", g_status);
    pthread_mutex_unlock(&g_status_mx);
}

void sc3k_autosave_mark_game_thread(void) {
    t_game_thread = 1;
}

void sc3k_autosave_host_tick(void) {
    const uint64_t now = sc3k_autosave_clock_ms();
    if (now - g_host_last < 1000u) return;
    g_host_last = now;
    atomic_store(&g_check, 1);
}

/* ---- guest calls ---- */

static int g_call_failed;

static uint32_t gcall(uint32_t va, uint32_t self, int nargs, const uint32_t *args) {
    if (!va || !recomp_lookup(va)) {
        g_call_failed = 1;
        return 0;
    }
    const uint32_t ecx = g_ecx;
    g_ecx = self;
    const uint32_t ret = hle_call_guest(va, nargs, args);
    g_ecx = ecx;
    return ret;
}

static uint32_t vslot(uint32_t obj, uint32_t off) {
    if (!obj || hle_vm_readable_bytes(obj) < 4u) return 0;
    const uint32_t vt = MEM32(obj);
    if (!vt || hle_vm_readable_bytes(vt) < off + 4u) return 0;
    return MEM32(vt + off);
}

static uint32_t vcall(uint32_t obj, uint32_t off, int nargs, const uint32_t *args) {
    return gcall(vslot(obj, off), obj, nargs, args);
}

/* Scratch below the live guest esp: hle_call_guest pushes beneath it and puts esp back after each call. */
static uint32_t scratch_open(uint32_t *saved_esp) {
    *saved_esp = g_esp;
    g_esp = (g_esp - SCRATCH_BYTES) & ~15u;
    memset(hle_ptr(g_esp), 0, SCRATCH_BYTES);
    return g_esp;
}

static uint32_t current_city(void) {
    if (hle_vm_readable_bytes(SC3U_APP_PTR) < 4u) return 0;
    const uint32_t app = MEM32(SC3U_APP_PTR);
    if (!app || hle_vm_readable_bytes(app + 0x48u) < 4u) return 0;
    const uint32_t city = MEM32(app + 0x48u);
    if (!city || hle_vm_readable_bytes(city) < CITY_MIN_BYTES) return 0;
    return MEM32(city) == SIMCITY_CITY_VT ? city : 0;
}

/* Posted, not sent, through the game's message server: the bottom bar's buttons light up as for a click. */
static int post_city_message(uint32_t id, uint32_t arg) {
    if (!t_game_thread || g_busy || !current_city()) return 0;
    if (hle_vm_readable_bytes(SC3U_FRAMEWORK_PTR) < 4u) return 0;
    const uint32_t fw = MEM32(SC3U_FRAMEWORK_PTR);
    if (!fw) return 0;
    uint32_t esp;
    const uint32_t s = scratch_open(&esp), psrv = s, msg = s + 0x10u;
    g_call_failed = 0;
    const uint32_t q[3] = {MSG_SERVER_CLSID, MSG_SERVER_IID, psrv};
    vcall(fw, 0x10u, 3, q);
    const uint32_t srv = MEM32(psrv);
    int ok = 0;
    if (!g_call_failed && srv && hle_vm_readable_bytes(srv) >= 4u && MEM32(srv) == GZSERVICE_MSG_VT) {
        MEM32(msg) = id, MEM32(msg + 4u) = arg;
        const uint32_t p[2] = {msg, 0u};
        vcall(srv, 0x10u, 2, p);
        ok = !g_call_failed;
    }
    g_esp = esp;
    return ok;
}

int sc3k_game_pause_toggle(void) {
    const uint32_t city = current_city();
    if (!city) return 0;
    const uint32_t depth = MEM32(city + CITY_PAUSE_DEPTH);
    if (!post_city_message(depth ? MSG_RESUME : MSG_PAUSE, 0)) return 0;
    fprintf(stderr, "[keys] %s\n", depth ? "resume" : "pause");
    return 1;
}

int sc3k_game_set_speed(int speed) {
    if (speed < 1 || speed > 4 || !post_city_message(MSG_SPEED, (uint32_t)speed)) return 0;
    fprintf(stderr, "[keys] speed %d\n", speed);
    return 1;
}

/* ---- the city's file name (a cRZString: vtable, then begin/end pointers) ---- */

static int read_rzstring(uint32_t s, char *out, size_t n) {
    if (!s || hle_vm_readable_bytes(s) < 12u) return 0;
    const uint32_t b = MEM32(s + 4u), e = MEM32(s + 8u);
    if (!b && !e) {
        out[0] = 0;
        return 1;
    }
    if (e < b || (size_t)(e - b) >= n || hle_vm_readable_bytes(b) < e - b) return 0;
    memcpy(out, hle_ptr(b), e - b);
    out[e - b] = 0;
    return memchr(out, 0, e - b) == NULL;
}

static pthread_mutex_t g_leaf_mx = PTHREAD_MUTEX_INITIALIZER;
static char g_open_leaf[GUEST_PATH_MAX];

void sc3k_autosave_open_city(char *out, size_t n) {
    if (!out || !n) return;
    pthread_mutex_lock(&g_leaf_mx);
    snprintf(out, n, "%s", g_open_leaf);
    pthread_mutex_unlock(&g_leaf_mx);
}

static char g_leaf_seen[GUEST_PATH_MAX]; /* guest thread's copy: the mutex is only taken on a change */
static uint32_t g_name_off;              /* city-relative offset of the name string, learned from the getter */

static void publish_leaf(const char *leaf) {
    if (!strcmp(leaf, g_leaf_seen)) return;
    snprintf(g_leaf_seen, sizeof g_leaf_seen, "%s", leaf);
    pthread_mutex_lock(&g_leaf_mx);
    snprintf(g_open_leaf, sizeof g_open_leaf, "%s", leaf);
    pthread_mutex_unlock(&g_leaf_mx);
}

/* Guest thread, every pump call. The getter (a guest call) is used once, while the city is unlocked, to learn where
 * the name lives; after that the name is read straight from guest memory, a few bounded reads per call, so the latch
 * follows a load or Save As within one frame. A failed or corrupt read keeps the previous leaf: a stale guard beats
 * none. `may_call` limits the getter to the once-a-second tick for a city whose getter points outside the city. */
static void latch_open_leaf(uint32_t city, int may_call) {
    if (!city) return publish_leaf("");
    uint32_t obj = g_name_off ? city + g_name_off : 0;
    if (!obj && may_call && MEM32(city + CITY_LOCK_COUNT) == 0) {
        g_call_failed = 0;
        obj = vcall(city, 0x254u, 0, NULL);
        if (g_call_failed) return;
        if (obj > city && obj - city <= CITY_MIN_BYTES - 12u) g_name_off = obj - city;
    }
    char name[GUEST_PATH_MAX];
    if (!obj || !read_rzstring(obj, name, sizeof name)) return;
    const char *bs = strrchr(name, '\\'), *fs = strrchr(name, '/');
    const char *slash = bs > fs ? bs : fs;
    publish_leaf(slash ? slash + 1 : name);
}

/* "<dir>\<city>" with any extension and " (auto ...)" tail dropped, so an autosave of an autosave keeps its city. */
static int make_stem(const char *name, char *stem, size_t n) {
    const char *bs = strrchr(name, '\\'), *fs = strrchr(name, '/');
    const char *slash = bs > fs ? bs : fs;
    char base[GUEST_PATH_MAX];
    snprintf(base, sizeof base, "%s", slash ? slash + 1 : name);
    char *cut = strstr(base, " (auto");
    if (cut) *cut = 0;
    cut = strrchr(base, '.');
    if (cut && !strcasecmp(cut, ".sc3")) *cut = 0;
    const int dir_len = slash ? (int)(slash - name + 1) : 0;
    const int w =
        snprintf(stem, n, "%.*s%s%s", dir_len, name, dir_len ? "" : "C:\\SC3K\\Cities\\", base[0] ? base : "Untitled");
    return w > 0 && (size_t)w + 16u < n;
}

static void slot_path(const char *stem, int i, char *out, size_t n) {
    snprintf(out, n, "%s (auto %d).sc3", stem, i);
}

/* ---- the Save command, as the File menu runs it (SC3U 0x004108F3..0x004113CE) ---- */

static int run_save_command(uint32_t city, const char *path, uint32_t s) {
    const uint32_t pcmd = s, pres = s + 4u, pstr = s + 0x40u;
    const uint32_t dir = gcall(SC3U_COM_DIRECTOR, 0, 0, NULL);
    if (!dir) return 0;
    const uint32_t c[3] = {SAVE_CMD_CLSID, SAVE_CMD_IID, pcmd};
    if (!(vcall(dir, 0x0Cu, 3, c) & 0xFFu) || !MEM32(pcmd)) return 0;
    const uint32_t cmd = MEM32(pcmd), size = 0x28u;
    vcall(city, 0x21Cu, 0, NULL);
    const uint32_t v = gcall(SC3U_OPERATOR_NEW, 0, 1, &size);
    int ok = 0;
    if (v && hle_vm_readable_bytes(v) >= size) {
        const uint32_t len = (uint32_t)strlen(path);
        gcall(SC3U_VARIANT_CTOR, v, 0, NULL);
        vcall(v, 0x04u, 0, NULL);
        memcpy(hle_ptr(pstr), path, len + 1u);
        const uint32_t sa[2] = {pstr, len};
        vcall(v, 0x11Cu, 2, sa);
        vcall(cmd, 0x0Cu, 1, &v);
        vcall(v, 0x08u, 0, NULL);
        ok = (vcall(cmd, 0x2Cu, 0, NULL) & 0xFFu) && vcall(cmd, 0x24u, 0, NULL) >= 1u;
        if (ok) {
            vcall(cmd, 0x20u, 1, &pres);
            const uint32_t r = MEM32(pres), flag = r ? vcall(r, 0xBCu, 0, NULL) : 0;
            ok = flag && hle_vm_readable_bytes(flag) >= 1u && MEM8(flag);
            if (r) vcall(r, 0x08u, 0, NULL);
        }
    }
    vcall(cmd, 0x08u, 0, NULL);
    vcall(city, 0x220u, 0, NULL);
    return ok && !g_call_failed;
}

/* ---- the Load command, as cWinSC3::DoLoadCity runs it (SC3U 0x0043E718): kind, "ask for a file" off, path ---- */

static void add_argument(uint32_t cmd, uint32_t setter, int nargs, const uint32_t *args) {
    const uint32_t size = 0x28u, v = gcall(SC3U_OPERATOR_NEW, 0, 1, &size);
    if (!v || hle_vm_readable_bytes(v) < size) {
        g_call_failed = 1;
        return;
    }
    gcall(SC3U_VARIANT_CTOR, v, 0, NULL);
    vcall(v, 0x04u, 0, NULL);
    vcall(v, setter, nargs, args);
    vcall(cmd, 0x0Cu, 1, &v);
    vcall(v, 0x08u, 0, NULL);
}

static int run_load_command(const char *path, uint32_t s) {
    const uint32_t pcmd = s, pres = s + 4u, pstr = s + 0x40u;
    const uint32_t dir = gcall(SC3U_COM_DIRECTOR, 0, 0, NULL);
    if (!dir) return 0;
    const uint32_t c[3] = {LOAD_CMD_CLSID, SAVE_CMD_IID, pcmd};
    if (!(vcall(dir, 0x0Cu, 3, c) & 0xFFu) || !MEM32(pcmd)) return 0;
    const uint32_t cmd = MEM32(pcmd), len = (uint32_t)strlen(path);
    const uint32_t kind = LOAD_SAVED_CITY, ask = 0u, str[2] = {pstr, len};
    memcpy(hle_ptr(pstr), path, len + 1u);
    add_argument(cmd, 0x54u, 1, &kind);
    add_argument(cmd, 0x24u, 1, &ask);
    add_argument(cmd, 0x11Cu, 2, str);
    int ok = !g_call_failed && (vcall(cmd, 0x2Cu, 0, NULL) & 0xFFu) && vcall(cmd, 0x24u, 0, NULL) >= 1u;
    if (ok) {
        vcall(cmd, 0x20u, 1, &pres);
        const uint32_t r = MEM32(pres), flag = r ? vcall(r, 0xBCu, 0, NULL) : 0;
        ok = flag && hle_vm_readable_bytes(flag) >= 1u && MEM8(flag);
        if (r) vcall(r, 0x08u, 0, NULL);
    }
    vcall(cmd, 0x08u, 0, NULL);
    return ok && !g_call_failed;
}

/* ---- opening a city the player handed to the app ---- */

static atomic_int g_city_open;
static struct {
    char path[GUEST_PATH_MAX];
    int replace;
    uint64_t since;
} g_open;

int sc3k_game_city_open(void) {
    return atomic_load(&g_city_open);
}

static char g_city_name[GUEST_PATH_MAX];

void sc3k_game_city_name(char *out, size_t n) {
    if (!out || !n) return;
    pthread_mutex_lock(&g_status_mx);
    snprintf(out, n, "%s", g_city_name);
    pthread_mutex_unlock(&g_status_mx);
}

int sc3k_game_open_city(const char *file_name, int replace) {
    char path[GUEST_PATH_MAX];
    if (!file_name || !*file_name || strpbrk(file_name, "/\\:")) return 0;
    if ((size_t)snprintf(path, sizeof path, "C:\\SC3K\\Cities\\%s", file_name) >= sizeof path) return 0;
    pthread_mutex_lock(&g_status_mx);
    memcpy(g_open.path, path, sizeof path);
    g_open.replace = replace, g_open.since = sc3k_autosave_clock_ms();
    pthread_mutex_unlock(&g_status_mx);
    atomic_store(&g_check, 1);
    return 1;
}

static uint32_t window_manager(void) {
    g_call_failed = 0;
    const uint32_t wm = gcall(SC3U_WINDOW_MANAGER, 0, 0, NULL);
    if (g_call_failed || !wm || hle_vm_readable_bytes(wm) < WM_MIN_BYTES) return 0;
    return MEM32(wm) == GZWIN_MANAGER_VT ? wm : 0;
}

/* The main menu while it is the only modal window: not under Preferences, Load City or a question box. */
static uint32_t idle_main_menu(uint32_t wm) {
    if (!wm || hle_vm_readable_bytes(SC3U_MAIN_MENU_PTR) < 4u) return 0;
    const uint32_t menu = MEM32(SC3U_MAIN_MENU_PTR);
    if (!menu || hle_vm_readable_bytes(menu) < 8u || MEM32(menu) != SC3U_MAIN_MENU_VT) return 0;
    return MEM32(wm + WM_MODAL_DEPTH) == 1u && MEM32(wm + WM_MODAL_WINDOW) == menu ? menu : 0;
}

static const char *city_busy(uint32_t wm, uint32_t city) {
    if (MEM32(wm + WM_MODAL_DEPTH) != 0 || MEM32(city + CITY_LOCK_COUNT) != 0) return "a dialog is open";
    if (hle_input_vk(0x01) >= 0x80u || hle_input_vk(0x02) >= 0x80u || hle_input_vk(0x04) >= 0x80u)
        return "a mouse button is held";
    return sc3k_mods_text_field_focused() ? "a text field has focus" : NULL;
}

/* The menu's own "closed" result ends its loop as a load picked there would. A startup tip that opens
 * over the new city swallows that message, so it is sent again whenever the menu is the idle top window. */
static uint32_t g_menu_done;

static void close_loaded_menu(void) {
    if (!g_menu_done) return;
    const uint32_t closed = MENU_CLOSED;
    if (hle_vm_readable_bytes(SC3U_MAIN_MENU_PTR) < 4u || MEM32(SC3U_MAIN_MENU_PTR) != g_menu_done)
        g_menu_done = 0, fprintf(stderr, "[open] main menu closed\n");
    else if (idle_main_menu(window_manager()) == g_menu_done)
        gcall(SC3U_MAIN_MENU_END, g_menu_done, 1, &closed);
}

/* Loading replaces the open city without the game asking, so that needs the player's yes (replace);
 * from the main menu the load runs inside the menu's loop, which is then told to end. */
static void check_open(void) {
    char path[GUEST_PATH_MAX];
    pthread_mutex_lock(&g_status_mx);
    memcpy(path, g_open.path, sizeof path);
    const int replace = g_open.replace;
    const uint64_t since = g_open.since;
    pthread_mutex_unlock(&g_status_mx);
    const uint32_t city = current_city();
    atomic_store(&g_city_open, city != 0);
    close_loaded_menu();
    if (!path[0]) return;
    const char *drop = NULL;
    uint32_t menu = 0;
    if (city && !replace) {
        drop = "a city is already open";
    } else if (city && sc3k_autosave_clock_ms() - since > OPEN_WAIT_MS) {
        drop = "the game stayed busy";
    } else {
        const uint32_t wm = window_manager();
        if (!wm) return;
        if (!city) menu = idle_main_menu(wm);
        if (city ? city_busy(wm, city) != NULL : !menu) return;
    }
    pthread_mutex_lock(&g_status_mx);
    g_open.path[0] = 0;
    pthread_mutex_unlock(&g_status_mx);
    if (drop) {
        fprintf(stderr, "[open] %s not opened: %s; it is in Load City\n", path, drop);
        return;
    }
    const uint64_t t0 = sc3k_autosave_clock_ms();
    uint32_t esp;
    const uint32_t s = scratch_open(&esp);
    g_call_failed = 0;
    const int ok = run_load_command(path, s);
    /* The menu took its hold before this city existed, yet releases it on the city when it closes. */
    const uint32_t loaded = menu ? current_city() : 0;
    if (loaded) vcall(loaded, 0x21Cu, 0, NULL);
    g_esp = esp;
    if (ok) g_menu_done = menu;
    close_loaded_menu();
    atomic_store(&g_city_open, current_city() != 0);
    fprintf(stderr, "[open] %s %s (%u ms, %s)\n", path, ok ? "loaded" : "FAILED to load",
            (unsigned)(sc3k_autosave_clock_ms() - t0), menu ? "from the main menu" : "over the open city");
}

/* ---- files (host side; guest paths resolve through the overlay like the game's own writes) ---- */

static int files_equal(const char *a, const char *b) {
    struct stat sa, sb;
    if (stat(a, &sa) != 0 || stat(b, &sb) != 0 || sa.st_size != sb.st_size) return 0;
    const int fa = open(a, O_RDONLY | O_CLOEXEC), fb = fa >= 0 ? open(b, O_RDONLY | O_CLOEXEC) : -1;
    int same = fa >= 0 && fb >= 0;
    static char ba[65536], bb[65536];
    for (ssize_t ra = 1; same && ra > 0;) {
        ra = read(fa, ba, sizeof ba);
        same = ra >= 0 && read(fb, bb, (size_t)ra) == ra && memcmp(ba, bb, (size_t)ra) == 0;
    }
    if (fa >= 0) close(fa);
    if (fb >= 0) close(fb);
    return same;
}

static int move_slot(const char *from_guest, const char *to_guest) {
    char from[1024], to[1024];
    if (!hle_host_path(from_guest, from, sizeof from)) return 1;
    hle_host_path_for_write(to_guest, to, sizeof to, 0);
    if (rename(from, to) == 0) return 1;
    fprintf(stderr, "[autosave] rename %s -> %s failed\n", from, to);
    return 0;
}

/* Slot 1 is the newest; older saves shift up and the last one drops off. */
static int store_autosave(const char *stem, const char *tmp_guest, int slots, char *saved, size_t n) {
    char tmp[1024], newest_g[GUEST_PATH_MAX + 16], newest[1024];
    if (!hle_host_path(tmp_guest, tmp, sizeof tmp)) return 0;
    slot_path(stem, 1, newest_g, sizeof newest_g);
    if (hle_host_path(newest_g, newest, sizeof newest) && files_equal(tmp, newest)) {
        unlink(tmp);
        hle_path_changed();
        snprintf(saved, n, "%s", newest);
        return 2;
    }
    for (int i = slots; i >= 2; i--) {
        char from[GUEST_PATH_MAX + 16], to[GUEST_PATH_MAX + 16];
        slot_path(stem, i - 1, from, sizeof from);
        slot_path(stem, i, to, sizeof to);
        move_slot(from, to);
    }
    hle_host_path_for_write(newest_g, newest, sizeof newest, 0);
    const int ok = rename(tmp, newest) == 0;
    if (!ok) unlink(tmp);
    hle_path_changed();
    snprintf(saved, n, "%s", newest);
    return ok;
}

static void autosave_city(uint32_t city, int slots) {
    const uint64_t t0 = sc3k_autosave_clock_ms();
    if (slots < 1) slots = 1;
    if (slots > AUTOSAVE_SLOTS_MAX) slots = AUTOSAVE_SLOTS_MAX;
    uint32_t esp;
    const uint32_t s = scratch_open(&esp), copy = s + 0x300u;
    g_call_failed = 0;
    const uint32_t name_obj = vcall(city, 0x254u, 0, NULL);
    char name[GUEST_PATH_MAX] = "", stem[GUEST_PATH_MAX], tmp[GUEST_PATH_MAX + 16], host[1024];
    int ok = 0, kept = 0;
    if (name_obj && !g_call_failed) gcall(SC3U_RZSTRING_COPY, copy, 1, &name_obj);
    const int have_copy = name_obj && !g_call_failed;
    if (have_copy && read_rzstring(copy, name, sizeof name) && make_stem(name, stem, sizeof stem)) {
        snprintf(tmp, sizeof tmp, "%s (auto).tmp.sc3", stem);
        if (hle_host_path(tmp, host, sizeof host)) unlink(host);
        ok = run_save_command(city, tmp, s);
        vcall(city, 0x258u, 1, &copy);
        char now_name[GUEST_PATH_MAX];
        kept = read_rzstring(vcall(city, 0x254u, 0, NULL), now_name, sizeof now_name) && !strcmp(now_name, name);
        if (!kept) fprintf(stderr, "[autosave] city file name NOT restored (wanted '%s')\n", name);
    }
    if (have_copy) gcall(SC3U_STDSTRING_FREE, copy + 4u, 0, NULL);
    g_esp = esp;
    const unsigned ms = (unsigned)(sc3k_autosave_clock_ms() - t0);
    if (!ok) {
        if (have_copy && hle_host_path(tmp, host, sizeof host)) {
            unlink(host);
            hle_path_changed();
        }
        fprintf(stderr, "[autosave] failed (%u ms); next try in one interval\n", ms);
        set_status("Last autosave failed; the next one runs in one interval.");
        return;
    }
    char saved[1024];
    const int r = store_autosave(stem, tmp, slots, saved, sizeof saved);
    const char *leaf = strrchr(saved, '/') ? strrchr(saved, '/') + 1 : saved;
    char when[16];
    const time_t wall = time(NULL);
    struct tm lt;
    strftime(when, sizeof when, "%H:%M", localtime_r(&wall, &lt));
    if (r == 2) {
        fprintf(stderr, "[autosave] unchanged since %s, dropped (%u ms)\n", saved, ms);
        set_status("%s unchanged at %s; nothing new to save.", leaf, when);
    } else if (r) {
        struct stat st;
        const long long size = stat(saved, &st) == 0 ? (long long)st.st_size : -1;
        fprintf(stderr, "[autosave] saved %s (%lld bytes, %u ms; city file %s %s)\n", saved, size, ms,
                name[0] ? name : "(never saved)", kept ? "kept" : "NOT restored");
        set_status("Saved %s at %s.", leaf, when);
    } else {
        fprintf(stderr, "[autosave] could not store %s\n", saved);
        set_status("Last autosave could not be stored (%s).", leaf);
    }
}

/* ---- when to save ---- */

static uint32_t g_city;
static int g_ready;
static uint64_t g_last_save_ms, g_settled_ms;
static const char *g_last_why;

/* The city lock (city+0x144) is held by the game's own Save and Load and by modal windows such as Load City. */
static const char *defer_reason(uint32_t city, uint64_t now) {
    if (MEM32(city + CITY_LOCK_COUNT) != 0) return "a dialog is open or the game is busy";
    if (now - g_settled_ms < SETTLE_MS) return "the city was just loaded or a dialog just closed";
    if (hle_input_vk(0x01) >= 0x80u || hle_input_vk(0x02) >= 0x80u || hle_input_vk(0x04) >= 0x80u)
        return "a mouse button is held";
    if (sc3k_mods_text_field_focused()) return "a text field has focus";
    return NULL;
}

static void check_due(void) {
    const sc3k_config_t *c = sc3k_config_global();
    const uint64_t now = sc3k_autosave_clock_ms();
    const uint32_t city = current_city();
    if (city != g_city) g_city = city, g_ready = 0, g_last_why = NULL;
    if (!city) return;
    if (MEM32(city + CITY_LOCK_COUNT) != 0) g_settled_ms = now;
    if (!g_ready) {
        if (MEM32(city + CITY_LOCK_COUNT) != 0) return;
        g_ready = 1, g_last_save_ms = g_settled_ms = now;
        return;
    }
    if (c->autosave_minutes <= 0) {
        g_last_save_ms = now;
        return;
    }
    if (now - g_last_save_ms < (uint64_t)c->autosave_minutes * 60000u) return;
    const char *why = defer_reason(city, now);
    if (why) {
        if (why != g_last_why) {
            fprintf(stderr, "[autosave] due, deferred: %s\n", why);
            set_status("Autosave waiting: %s.", why);
        }
        g_last_why = why;
        return;
    }
    g_last_why = NULL;
    g_last_save_ms = now;
    autosave_city(city, c->autosave_slots);
}

/* Game thread, once a second: thread 0 names photos after the city and may not read guest memory itself. */
static void latch_city_name(uint32_t city) {
    char path[GUEST_PATH_MAX] = "";
    g_call_failed = 0;
    const uint32_t name = city ? vcall(city, 0x254u, 0, NULL) : 0;
    if (g_call_failed || !read_rzstring(name, path, sizeof path)) path[0] = 0;
    char *bs = strrchr(path, '\\'), *fs = strrchr(path, '/');
    char *slash = bs > fs ? bs : fs, *leaf = slash ? slash + 1 : path, *ext = strrchr(leaf, '.');
    if (ext && !strcasecmp(ext, ".sc3")) *ext = 0;
    pthread_mutex_lock(&g_status_mx);
    snprintf(g_city_name, sizeof g_city_name, "%s", leaf);
    pthread_mutex_unlock(&g_status_mx);
}

void sc3k_autosave_pump(void) {
    if (!t_game_thread || g_busy) return;
    g_busy = 1;
    const int tick = atomic_exchange(&g_check, 0);
    if (tick) check_open();
    const uint32_t city = current_city();
    latch_open_leaf(city, tick);
    if (tick) {
        latch_city_name(city);
        check_due();
    }
    g_busy = 0;
}
