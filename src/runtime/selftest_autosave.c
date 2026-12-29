/* selftest_autosave: P / 1-4 keys, the rolling autosave and opening a city (sc3k_autosave.c) through the real
 * input queue and PeekMessage pump hook, with fake lifted functions at the game's own VAs standing in for the
 * Save and Load command chains. */
#include "sc3k_autosave.h"
#include "sc3k_config.h"
#include "win32hle.h"

#include <SDL3/SDL.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

void sc3k_input_register(void);
void sc3k_input_handle_sdl_event(const void *ev);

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

static void section(const char *name) {
    printf("-- %s\n", name);
}

/* ---- host stubs ---- */
static int g_focus;
int sc3k_mods_text_field_focused(void) {
    return g_focus;
}
int sc3k_host_get_viewport(int *vx, int *vy, int *vw, int *vh, int *draw_w, int *draw_h) {
    *vx = *vy = *vw = *vh = *draw_w = *draw_h = 0;
    return 0;
}
const char *sc3k_game_dir(void) {
    return "";
}
const char *sc3k_user_dir(void) {
    return "";
}
void sc3k_host_set_default_cursor(void) {}
int sc3k_host_open_url(const char *url) {
    (void)url;
    return 0;
}
void sc3k_host_set_cursor_argb(const uint32_t *argb, int w, int h, int hot_x, int hot_y) {
    (void)argb, (void)w, (void)h, (void)hot_x, (void)hot_y;
}

static uint64_t g_now = 1000000u;
static uint64_t fake_clock(void) {
    return g_now;
}

/* ---- the game's objects ---- */
#define APP_PTR 0x004FA86Cu
#define FRAMEWORK_PTR 0x004FAB74u
#define CITY_VT 0x007E3260u
#define MSG_VT 0x00634618u
#define F_DIR_CREATE 0x00DF0000u
#define F_CMD_RELEASE 0x00DF0010u
#define F_CMD_SETARG 0x00DF0020u
#define F_CMD_RESULT 0x00DF0030u
#define F_CMD_COUNT 0x00DF0040u
#define F_CMD_EXECUTE 0x00DF0050u
#define F_VAR_ADDREF 0x00DF0060u
#define F_VAR_RELEASE 0x00DF0070u
#define F_VAR_SETSTR 0x00DF0080u
#define F_RES_RELEASE 0x00DF0090u
#define F_RES_FLAG 0x00DF00A0u
#define F_CITY_LOCK 0x00DF00B0u
#define F_CITY_UNLOCK 0x00DF00C0u
#define F_CITY_GETNAME 0x00DF00D0u
#define F_CITY_SETNAME 0x00DF00E0u
#define F_FW_SERVICE 0x00DF00F0u
#define F_MSG_POST 0x00DF0100u
#define F_VAR_SETUINT 0x00DF0110u
#define F_VAR_SETBOOL 0x00DF0120u
#define MAIN_MENU_PTR 0x004FAA3Cu
#define MAIN_MENU_VT 0x004D2C20u
#define WM_VT 0x0070DB80u
#define LOAD_CLSID 0x610438A4u

static uint32_t g_city, g_dir, g_cmd, g_var_vt, g_res, g_flag, g_srv;
static uint32_t g_clsid, g_lock_at_exec, g_posts, g_post_id, g_post_arg;
static int g_exec_ok = 1, g_copies, g_frees, g_cmd_releases, g_var_refs, g_execs;
static char g_var_path[512], g_content[64] = "v1";
static uint32_t g_wm, g_menu, g_var_uint, g_var_bool = 99u, g_modal_at_load, g_menu_end_code, g_menu_end_this;
static int g_loads, g_menu_ends, g_tip, g_heartbeat_holds;

static uint32_t galloc(uint32_t n) {
    void *p = hle_alloc(n);
    if (!p) hle_fatal("selftest_autosave: hle_alloc(%u)", n);
    memset(p, 0, n);
    return hle_va(p);
}

/* A cRZString: vtable, begin, end, capacity. */
static void put_rzstring(uint32_t s, const char *text) {
    const uint32_t len = (uint32_t)strlen(text), b = galloc(len + 1u);
    memcpy(hle_ptr(b), text, len);
    MEM32(s + 4u) = b, MEM32(s + 8u) = b + len, MEM32(s + 12u) = b + len;
}

static void get_rzstring(uint32_t s, char *out, size_t n) {
    const uint32_t b = MEM32(s + 4u), e = MEM32(s + 8u);
    snprintf(out, n, "%.*s", (int)(e - b), b ? (const char *)hle_ptr(b) : "");
}

static void f_new(void) {
    RET(galloc(A32(0)), 0);
}
static void f_dir(void) {
    RET(g_dir, 0);
}
static void f_var_ctor(void) {
    MEM32(g_ecx) = g_var_vt;
    RET(g_ecx, 0);
}
/* A corrupt source is copied as it is, as the game's own copy would. */
static void f_rz_copy(void) {
    char text[512];
    const uint32_t src = A32(0);
    MEM32(g_ecx) = 0x004CF4C4u;
    if (MEM32(src + 8u) < MEM32(src + 4u)) {
        MEM32(g_ecx + 4u) = MEM32(src + 4u), MEM32(g_ecx + 8u) = MEM32(src + 8u);
        g_copies++;
        RET(g_ecx, 1);
    }
    get_rzstring(src, text, sizeof text);
    put_rzstring(g_ecx, text);
    g_copies++;
    RET(g_ecx, 1);
}
static void f_str_free(void) {
    g_frees++;
    RETV(0);
}
static void f_dir_create(void) {
    g_clsid = A32(0);
    MEM32(A32(2)) = g_cmd;
    RET(1, 3);
}
static void f_cmd_release(void) {
    g_cmd_releases++;
    RET(0, 0);
}
static void f_cmd_setarg(void) {
    RET(A32(0) != 0, 1);
}
static void f_cmd_result(void) {
    MEM32(A32(0)) = g_res;
    RET(1, 1);
}
static void f_cmd_count(void) {
    RET(1, 0);
}
/* Like the game: write the file, then point the city's name at it. */
static void f_cmd_execute(void) {
    if (g_clsid == LOAD_CLSID) {
        g_loads++;
        g_modal_at_load = MEM32(g_wm + 0x194u);
        if (g_exec_ok) MEM32(MEM32(APP_PTR) + 0x48u) = g_city;
        if (g_exec_ok && g_tip) MEM32(g_wm + 0x194u) = 2u, MEM32(g_wm + 0x30u) = g_menu + 0x80u;
        RET(g_exec_ok, 0);
        return;
    }
    g_execs++;
    g_lock_at_exec = MEM32(g_city + 0x144u);
    if (g_exec_ok) {
        char host[1024];
        hle_host_path_for_write(g_var_path, host, sizeof host, 0);
        FILE *f = fopen(host, "wb");
        if (f) fputs(g_content, f), fclose(f);
        put_rzstring(g_city + 0x15Cu, g_var_path);
    }
    RET(g_exec_ok, 0);
}
static void f_var_addref(void) {
    g_var_refs++;
    RET(1, 0);
}
static void f_var_release(void) {
    g_var_refs--;
    RET(0, 0);
}
static void f_var_setstr(void) {
    snprintf(g_var_path, sizeof g_var_path, "%.*s", (int)A32(1), (const char *)hle_ptr(A32(0)));
    RET(1, 2);
}
static void f_var_setuint(void) {
    g_var_uint = A32(0);
    RET(1, 1);
}
static void f_var_setbool(void) {
    g_var_bool = A32(0);
    RET(1, 1);
}
static void f_wm(void) {
    RET(g_wm, 0);
}
/* Like the game: every modal loop that ends releases the open city, whose own count stops at 0 while the
 * animation heartbeat's does not; then ActivateMainMenu clears its pointer. */
static void f_menu_end(void) {
    const uint32_t city = MEM32(MEM32(APP_PTR) + 0x48u);
    if (city) {
        g_heartbeat_holds--;
        if (MEM32(city + 0x144u)) MEM32(city + 0x144u)--;
    }
    g_menu_ends++, g_menu_end_this = g_ecx, g_menu_end_code = A32(0);
    MEM32(MAIN_MENU_PTR) = 0u, MEM32(g_wm + 0x194u) = 0u, MEM32(g_wm + 0x30u) = 0u;
    RET(1, 1);
}
static void f_res_release(void) {
    RET(0, 0);
}
static void f_res_flag(void) {
    RET(g_flag, 0);
}
static void f_city_lock(void) {
    MEM32(g_ecx + 0x144u)++, g_heartbeat_holds++;
    RETV(0);
}
static void f_city_unlock(void) {
    MEM32(g_ecx + 0x144u)--, g_heartbeat_holds--;
    RETV(0);
}
static void f_city_getname(void) {
    RET(g_ecx + 0x15Cu, 0);
}
static void f_city_setname(void) {
    char text[512];
    get_rzstring(A32(0), text, sizeof text);
    put_rzstring(g_ecx + 0x15Cu, text);
    RETV(1);
}
static void f_fw_service(void) {
    MEM32(A32(2)) = g_srv;
    RET(1, 3);
}
static void f_msg_post(void) {
    g_posts++, g_post_id = MEM32(A32(0)), g_post_arg = MEM32(A32(0) + 4u);
    RET(1, 2);
}

const recomp_dispatch_entry_t recomp_dispatch_table[] = {
    {0x0040204Bu, f_str_free},
    {0x00406F26u, f_rz_copy},
    {0x0043B6C3u, f_menu_end},
    {0x0046ECC0u, f_var_ctor},
    {0x004703A7u, f_wm},
    {0x00484573u, f_dir},
    {0x004B4890u, f_new},
    {F_DIR_CREATE, f_dir_create},
    {F_CMD_RELEASE, f_cmd_release},
    {F_CMD_SETARG, f_cmd_setarg},
    {F_CMD_RESULT, f_cmd_result},
    {F_CMD_COUNT, f_cmd_count},
    {F_CMD_EXECUTE, f_cmd_execute},
    {F_VAR_ADDREF, f_var_addref},
    {F_VAR_RELEASE, f_var_release},
    {F_VAR_SETSTR, f_var_setstr},
    {F_RES_RELEASE, f_res_release},
    {F_RES_FLAG, f_res_flag},
    {F_CITY_LOCK, f_city_lock},
    {F_CITY_UNLOCK, f_city_unlock},
    {F_CITY_GETNAME, f_city_getname},
    {F_CITY_SETNAME, f_city_setname},
    {F_FW_SERVICE, f_fw_service},
    {F_MSG_POST, f_msg_post},
    {F_VAR_SETUINT, f_var_setuint},
    {F_VAR_SETBOOL, f_var_setbool},
};
const uint32_t recomp_dispatch_count = sizeof recomp_dispatch_table / sizeof *recomp_dispatch_table;

static uint32_t vtable(int slots) {
    return galloc(4u * (uint32_t)slots);
}

static void build_game(void) {
    g_dir = galloc(16), MEM32(g_dir) = vtable(8), MEM32(MEM32(g_dir) + 0x0Cu) = F_DIR_CREATE;
    g_cmd = galloc(16);
    const uint32_t cvt = vtable(16);
    MEM32(g_cmd) = cvt, MEM32(cvt + 0x08u) = F_CMD_RELEASE, MEM32(cvt + 0x0Cu) = F_CMD_SETARG;
    MEM32(cvt + 0x20u) = F_CMD_RESULT, MEM32(cvt + 0x24u) = F_CMD_COUNT, MEM32(cvt + 0x2Cu) = F_CMD_EXECUTE;
    g_var_vt = vtable(0x48);
    MEM32(g_var_vt + 0x04u) = F_VAR_ADDREF, MEM32(g_var_vt + 0x08u) = F_VAR_RELEASE;
    MEM32(g_var_vt + 0x11Cu) = F_VAR_SETSTR;
    MEM32(g_var_vt + 0x54u) = F_VAR_SETUINT, MEM32(g_var_vt + 0x24u) = F_VAR_SETBOOL;
    g_wm = galloc(0x200), MEM32(g_wm) = WM_VT;
    g_menu = galloc(0x100), MEM32(g_menu) = MAIN_MENU_VT;
    g_res = galloc(16), MEM32(g_res) = vtable(0x30);
    MEM32(MEM32(g_res) + 0x08u) = F_RES_RELEASE, MEM32(MEM32(g_res) + 0xBCu) = F_RES_FLAG;
    g_flag = galloc(4), MEM8(g_flag) = 1;
    MEM32(CITY_VT + 0x21Cu) = F_CITY_LOCK, MEM32(CITY_VT + 0x220u) = F_CITY_UNLOCK;
    MEM32(CITY_VT + 0x254u) = F_CITY_GETNAME, MEM32(CITY_VT + 0x258u) = F_CITY_SETNAME;
    g_city = galloc(0x400), MEM32(g_city) = CITY_VT;
    put_rzstring(g_city + 0x15Cu, "C:\\SC3K\\Cities\\Berlin.sc3");
    const uint32_t app = galloc(0x100);
    MEM32(APP_PTR) = app;
    const uint32_t fw = galloc(16);
    MEM32(fw) = vtable(8), MEM32(MEM32(fw) + 0x10u) = F_FW_SERVICE, MEM32(FRAMEWORK_PTR) = fw;
    g_srv = galloc(16), MEM32(g_srv) = MSG_VT, MEM32(MSG_VT + 0x10u) = F_MSG_POST;
}

static void set_city(int on) {
    MEM32(MEM32(APP_PTR) + 0x48u) = on ? g_city : 0u;
}

/* ---- driving the guest ---- */
static uint32_t api(const char *dll, const char *name, int nargs, ...) {
    uint32_t args[8];
    va_list ap;
    va_start(ap, nargs);
    for (int i = 0; i < nargs; i++)
        args[i] = va_arg(ap, uint32_t);
    va_end(ap);
    const uint32_t va = hle_resolve_import2(dll, name, 0, 0);
    if (!va) hle_fatal("selftest_autosave: %s!%s unresolved", dll, name);
    return hle_call_guest(va, nargs, args);
}

static void key_poll(void) {
    api("user32.dll", "GetAsyncKeyState", 1, 0u);
}

static void guest_frame(void) {
    static uint32_t msg;
    if (!msg) msg = galloc(0x40);
    while (api("user32.dll", "PeekMessageA", 5, msg, 0u, 0u, 0u, 1u)) {
    }
}

static void send_key(SDL_Scancode sc, int down, SDL_Keymod mod) {
    SDL_Event e;
    memset(&e, 0, sizeof e);
    e.type = down ? SDL_EVENT_KEY_DOWN : SDL_EVENT_KEY_UP;
    e.key.scancode = sc, e.key.mod = mod, e.key.down = down;
    sc3k_input_handle_sdl_event(&e);
}

static int vk_down(uint32_t vk) {
    return (hle_input_vk(vk) & 0x80) != 0;
}

static void test_keys(sc3k_config_t *cfg) {
    section("P and 1-4: the game's pause and speed messages, only from the pump, never into a text field");
    set_city(0);
    send_key(SDL_SCANCODE_P, 1, SDL_KMOD_NONE);
    guest_frame();
    CHECK(vk_down('P') && g_posts == 0, "no city: P reaches the game as a key");
    send_key(SDL_SCANCODE_P, 0, SDL_KMOD_NONE);
    guest_frame();
    CHECK(!vk_down('P'), "and its release follows");

    set_city(1);
    send_key(SDL_SCANCODE_W, 1, SDL_KMOD_NONE);
    send_key(SDL_SCANCODE_P, 1, SDL_KMOD_NONE);
    send_key(SDL_SCANCODE_A, 1, SDL_KMOD_NONE);
    key_poll();
    CHECK(vk_down(0x26) && !vk_down(0x25) && g_posts == 0, "a key-state poll drains W but stops at P");
    guest_frame();
    CHECK(g_posts == 1 && g_post_id == 0xC2A35D7Eu, "the pump posts pause (0x%08X)", g_post_id);
    CHECK(!vk_down('P') && vk_down(0x25), "P is swallowed and A, queued after it, still pans");
    send_key(SDL_SCANCODE_P, 0, SDL_KMOD_NONE);
    send_key(SDL_SCANCODE_W, 0, SDL_KMOD_NONE);
    send_key(SDL_SCANCODE_A, 0, SDL_KMOD_NONE);
    guest_frame();
    CHECK(g_posts == 1 && !vk_down('P') && !vk_down(0x26) && !vk_down(0x25), "releases post nothing");

    MEM32(g_city + 0x140u) = 1;
    send_key(SDL_SCANCODE_P, 1, SDL_KMOD_NONE);
    send_key(SDL_SCANCODE_P, 0, SDL_KMOD_NONE);
    guest_frame();
    CHECK(g_posts == 2 && g_post_id == 0xC2A35D80u, "paused: P posts resume");
    MEM32(g_city + 0x140u) = 0;

    static const SDL_Scancode digits[] = {SDL_SCANCODE_1, SDL_SCANCODE_2, SDL_SCANCODE_3, SDL_SCANCODE_4};
    for (int i = 0; i < 4; i++) {
        send_key(digits[i], 1, SDL_KMOD_NONE);
        guest_frame();
        CHECK(g_post_id == 0xC2684065u && g_post_arg == (uint32_t)(i + 1) && !vk_down((uint32_t)('1' + i)),
              "%d sets speed %d", i + 1, i + 1);
        send_key(digits[i], 0, SDL_KMOD_NONE);
    }
    guest_frame();
    const uint32_t posts = g_posts;

    send_key(SDL_SCANCODE_P, 1, SDL_KMOD_LSHIFT);
    guest_frame();
    CHECK(vk_down('P') && g_posts == posts, "Shift+P is the game's own key");
    send_key(SDL_SCANCODE_P, 0, SDL_KMOD_NONE);
    guest_frame();
    CHECK(!vk_down('P'), "released without Shift still lifts it");

    g_focus = 1;
    send_key(SDL_SCANCODE_2, 1, SDL_KMOD_NONE);
    guest_frame();
    CHECK(vk_down('2') && g_posts == posts, "a focused text field gets the digit");
    send_key(SDL_SCANCODE_2, 0, SDL_KMOD_NONE);
    guest_frame();
    CHECK(!vk_down('2'), "and its release");
    g_focus = 0;

    cfg->speed_keys = 0;
    send_key(SDL_SCANCODE_3, 1, SDL_KMOD_NONE);
    guest_frame();
    CHECK(vk_down('3') && g_posts == posts, "speed_keys off: 3 is a plain key");
    SDL_Event lost;
    memset(&lost, 0, sizeof lost);
    lost.type = SDL_EVENT_WINDOW_FOCUS_LOST;
    sc3k_input_handle_sdl_event(&lost);
    guest_frame();
    CHECK(!vk_down('3'), "focus loss releases a passed-through game key");
    send_key(SDL_SCANCODE_3, 0, SDL_KMOD_NONE);
    guest_frame();
    cfg->speed_keys = 1;

    MEM32(g_city) = CITY_VT + 4u;
    send_key(SDL_SCANCODE_P, 1, SDL_KMOD_NONE);
    guest_frame();
    CHECK(vk_down('P') && g_posts == posts, "an unknown city object posts nothing");
    send_key(SDL_SCANCODE_P, 0, SDL_KMOD_NONE);
    guest_frame();
    MEM32(g_city) = CITY_VT;
}

/* ---- autosave ---- */
static char g_root[256];

static void cities_path(const char *leaf, char *out, size_t n) {
    snprintf(out, n, "%s/overlay/SC3K/Cities/%s", g_root, leaf);
}

static int file_is(const char *leaf, const char *want) {
    char p[512], buf[64] = {0};
    cities_path(leaf, p, sizeof p);
    FILE *f = fopen(p, "rb");
    if (!f) return want == NULL;
    const size_t r = fread(buf, 1, sizeof buf - 1, f);
    fclose(f);
    buf[r] = 0;
    return want && !strcmp(buf, want);
}

/* One second of host time, then one guest frame. */
static void tick(int seconds) {
    for (int i = 0; i < seconds; i++) {
        g_now += 1000u;
        sc3k_autosave_host_tick();
        guest_frame();
    }
}

static int city_name_is(const char *want) {
    char now[512];
    get_rzstring(g_city + 0x15Cu, now, sizeof now);
    return !strcmp(now, want);
}

static void test_autosave(sc3k_config_t *cfg) {
    section("autosave: interval, deferral, rolling slots, name restore, failures");
    char status[384];
    cfg->autosave_minutes = 1, cfg->autosave_slots = 3;
    MEM32(g_city + 0x144u) = 3;
    set_city(1);
    tick(120);
    CHECK(g_execs == 0, "a city still loading (lock 3) never saves");
    MEM32(g_city + 0x144u) = 0;
    tick(59);
    CHECK(g_execs == 0, "the interval starts when the load ends");
    g_now += 2000u;
    sc3k_autosave_host_tick();
    key_poll();
    CHECK(g_execs == 0, "a key-state poll never runs the save");
    guest_frame();
    CHECK(g_execs == 1 && g_clsid == 0x410438DDu, "the pump runs the Save command");
    CHECK(g_lock_at_exec == 1u && MEM32(g_city + 0x144u) == 0u, "saved under one city hold, then released");
    CHECK(!strcmp(g_var_path, "C:\\SC3K\\Cities\\Berlin (auto).tmp.sc3"), "written to the temp name %s", g_var_path);
    CHECK(file_is("Berlin (auto 1).sc3", "v1") && file_is("Berlin (auto).tmp.sc3", NULL), "renamed into slot 1");
    CHECK(city_name_is("C:\\SC3K\\Cities\\Berlin.sc3"), "the city's own file name is back");
    char photo_name[64];
    sc3k_game_city_name(photo_name, sizeof photo_name);
    CHECK(!strcmp(photo_name, "Berlin"), "thread 0 is told the city's name for photos (%s)", photo_name);
    CHECK(g_copies == 1 && g_frees == 1 && g_cmd_releases == 1 && g_var_refs == 0, "every object released");
    sc3k_autosave_status(status, sizeof status);
    CHECK(strstr(status, "Saved Berlin (auto 1).sc3") != NULL, "status: %s", status);

    tick(59);
    hle_input_mouse(0x0201u, 10, 10);
    tick(3);
    CHECK(g_execs == 1, "a held mouse button defers");
    sc3k_autosave_status(status, sizeof status);
    CHECK(strstr(status, "mouse button") != NULL, "status: %s", status);
    hle_input_mouse(0x0202u, 10, 10);
    g_focus = 1;
    tick(3);
    CHECK(g_execs == 1, "a focused text field defers");
    g_focus = 0;
    MEM32(g_city + 0x144u) = 1;
    tick(3);
    CHECK(g_execs == 1, "an open dialog (city lock) defers");
    MEM32(g_city + 0x144u) = 0;
    tick(19);
    CHECK(g_execs == 1, "and the save waits 20 s after the dialog closes");
    snprintf(g_content, sizeof g_content, "v2");
    tick(2);
    CHECK(g_execs == 2 && file_is("Berlin (auto 1).sc3", "v2") && file_is("Berlin (auto 2).sc3", "v1"),
          "the next save shifts slot 1 to slot 2");

    tick(61);
    CHECK(g_execs == 3 && file_is("Berlin (auto 1).sc3", "v2") && file_is("Berlin (auto 3).sc3", NULL),
          "an unchanged city is dropped, no slot moves");
    sc3k_autosave_status(status, sizeof status);
    CHECK(strstr(status, "unchanged") != NULL, "status: %s", status);
    snprintf(g_content, sizeof g_content, "v3");
    tick(61);
    snprintf(g_content, sizeof g_content, "v4");
    tick(61);
    CHECK(file_is("Berlin (auto 1).sc3", "v4") && file_is("Berlin (auto 2).sc3", "v3") &&
              file_is("Berlin (auto 3).sc3", "v2") && file_is("Berlin (auto 4).sc3", NULL),
          "three rolling slots; the oldest drops off");

    g_exec_ok = 0;
    snprintf(g_content, sizeof g_content, "v5");
    tick(61);
    CHECK(g_execs == 6 && file_is("Berlin (auto 1).sc3", "v4") && file_is("Berlin (auto).tmp.sc3", NULL),
          "a failed save keeps every slot");
    CHECK(city_name_is("C:\\SC3K\\Cities\\Berlin.sc3") && MEM32(g_city + 0x144u) == 0u, "and restores name and lock");
    g_exec_ok = 1;

    put_rzstring(g_city + 0x15Cu, "C:\\SC3K\\Cities\\Berlin (auto 2).sc3");
    tick(61);
    CHECK(file_is("Berlin (auto 1).sc3", "v5") && city_name_is("C:\\SC3K\\Cities\\Berlin (auto 2).sc3"),
          "a loaded autosave saves into its city's slots and keeps its own name");
    put_rzstring(g_city + 0x15Cu, "");
    tick(61);
    CHECK(file_is("Untitled (auto 1).sc3", "v5") && city_name_is(""), "a never-saved city is Untitled");

    MEM32(g_city + 0x160u) = MEM32(g_city + 0x164u) + 8u;
    const int before = g_execs;
    tick(61);
    CHECK(g_execs == before && MEM32(g_city + 0x144u) == 0u, "a corrupt name string skips the save");
    put_rzstring(g_city + 0x15Cu, "C:\\SC3K\\Cities\\Berlin.sc3");
    MEM32(CITY_VT + 0x254u) = 0x12345678u;
    tick(61);
    CHECK(g_execs == before, "a city slot that is not lifted code is never called");
    MEM32(CITY_VT + 0x254u) = F_CITY_GETNAME;
    tick(1);

    cfg->autosave_minutes = 0;
    tick(600);
    CHECK(g_execs == before, "autosave off");
    cfg->autosave_minutes = 1;
    set_city(0);
    tick(61);
    set_city(1);
    tick(59);
    CHECK(g_execs == before, "a new city restarts the interval");
    tick(2);
    CHECK(g_execs == before + 1, "and saves one interval later");
}

static void show_menu(uint32_t depth, uint32_t top) {
    MEM32(MAIN_MENU_PTR) = g_menu, MEM32(g_wm + 0x194u) = depth, MEM32(g_wm + 0x30u) = top;
}

static void test_open_city(sc3k_config_t *cfg) {
    section("open a city: the Load command from an idle main menu; over a city only with the player's yes");
    char longname[300];
    memset(longname, 'a', sizeof longname - 1);
    longname[sizeof longname - 1] = 0;
    cfg->autosave_minutes = 0;
    const int saves = g_execs, releases = g_cmd_releases;
    set_city(0);
    tick(1);
    CHECK(!sc3k_game_city_open(), "thread 0 is told no city is open");
    char no_name[64] = "?";
    sc3k_game_city_name(no_name, sizeof no_name);
    CHECK(!no_name[0], "and no city name");
    CHECK(!sc3k_game_open_city(NULL, 0) && !sc3k_game_open_city("", 0) && !sc3k_game_open_city("a\\b.sc3", 0) &&
              !sc3k_game_open_city("../b.sc3", 0) && !sc3k_game_open_city("C:b.sc3", 0) &&
              !sc3k_game_open_city(longname, 0),
          "only a bare file name that fits a guest path is taken");
    tick(2);
    CHECK(g_loads == 0, "a refused name queues nothing");

    CHECK(sc3k_game_open_city("Dropped Town.sc3", 0), "a city is queued");
    tick(3);
    CHECK(g_loads == 0, "it waits while there is no main menu (boot, intro)");
    show_menu(2u, g_menu + 0x80u);
    tick(3);
    CHECK(g_loads == 0, "and while a dialog is open over the menu");
    show_menu(1u, g_menu);
    MEM32(g_menu) = MAIN_MENU_VT + 4u;
    tick(2);
    CHECK(g_loads == 0, "an object that is not the main menu is not trusted");
    MEM32(g_menu) = MAIN_MENU_VT;
    g_now += 1000u;
    sc3k_autosave_host_tick();
    key_poll();
    CHECK(g_loads == 0, "a key-state poll never runs the load");
    guest_frame();
    CHECK(g_loads == 1 && g_clsid == LOAD_CLSID && g_modal_at_load == 1u, "the pump runs the Load command");
    CHECK(!strcmp(g_var_path, "C:\\SC3K\\Cities\\Dropped Town.sc3") && g_var_uint == 0x83172AD7u && g_var_bool == 0u,
          "as a saved city, no file dialog, path %s", g_var_path);
    CHECK(g_menu_ends == 1 && g_menu_end_this == g_menu && g_menu_end_code == 0x712BF5BDu,
          "then closes the main menu with its own result");
    CHECK(MEM32(g_city + 0x144u) == 0u && g_heartbeat_holds == 0, "the closing menu leaves the animation running");
    CHECK(g_var_refs == 0 && g_cmd_releases == releases + 1, "every object released");
    CHECK(sc3k_game_city_open(), "thread 0 is told a city is open");
    tick(5);
    CHECK(g_loads == 1 && g_menu_ends == 1, "one request loads once and closes the menu once");

    set_city(0);
    show_menu(1u, g_menu);
    g_tip = 1;
    sc3k_game_open_city("Tipped.sc3", 0);
    tick(4);
    CHECK(g_loads == 2 && g_menu_ends == 1, "a startup tip over the new city keeps the menu's loop alive");
    CHECK(MEM32(g_city + 0x144u) == 1u && g_heartbeat_holds == 1, "the city is held while the menu is still up");
    show_menu(1u, g_menu);
    tick(1);
    CHECK(g_menu_ends == 2 && g_menu_end_this == g_menu, "the menu is closed once the tip is dismissed");
    tick(3);
    CHECK(g_menu_ends == 2 && MEM32(g_city + 0x144u) == 0u && g_heartbeat_holds == 0, "and only once");
    g_tip = 0;

    set_city(0);
    show_menu(1u, g_menu);
    g_exec_ok = 0;
    CHECK(sc3k_game_open_city("Broken.sc3", 0), "a second city is queued");
    tick(1);
    CHECK(g_loads == 3 && g_menu_ends == 2 && !sc3k_game_city_open(), "a failed load leaves the main menu up");
    tick(3);
    CHECK(g_loads == 3 && g_menu_ends == 2, "and is not retried");
    g_exec_ok = 1;

    set_city(1);
    show_menu(0u, 0u);
    MEM32(MAIN_MENU_PTR) = 0u;
    sc3k_game_open_city("Other.sc3", 0);
    tick(2);
    set_city(0);
    show_menu(1u, g_menu);
    tick(2);
    CHECK(g_loads == 3, "an open city is never replaced without the player's yes, and the request is dropped");

    set_city(1);
    show_menu(0u, 0u);
    MEM32(MAIN_MENU_PTR) = 0u;
    sc3k_game_open_city("Other.sc3", 1);
    MEM32(g_city + 0x144u) = 1;
    tick(2);
    CHECK(g_loads == 3, "with the player's yes it still waits for a dialog to close (city lock)");
    MEM32(g_city + 0x144u) = 0, MEM32(g_wm + 0x194u) = 1;
    tick(2);
    CHECK(g_loads == 3, "for a modal window");
    MEM32(g_wm + 0x194u) = 0;
    hle_input_mouse(0x0201u, 10, 10);
    tick(2);
    hle_input_mouse(0x0202u, 10, 10);
    g_focus = 1;
    tick(2);
    g_focus = 0;
    CHECK(g_loads == 3, "for a held mouse button and a focused text field");
    MEM32(g_wm) = WM_VT + 4u;
    tick(2);
    CHECK(g_loads == 3, "and never trusts an object that is not the window manager");
    MEM32(g_wm) = WM_VT;
    tick(1);
    CHECK(g_loads == 4 && !strcmp(g_var_path, "C:\\SC3K\\Cities\\Other.sc3") && g_menu_ends == 2,
          "then loads over the idle city, with no menu to close");

    sc3k_game_open_city("Late.sc3", 1);
    MEM32(g_city + 0x144u) = 1;
    tick(61);
    MEM32(g_city + 0x144u) = 0;
    tick(2);
    CHECK(g_loads == 4, "a yes that could not be honoured within a minute is dropped");
    CHECK(g_execs == saves, "no save ran");
    cfg->autosave_minutes = 1;
}

static void leaf_is(const char *want, const char *what) {
    char leaf[512];
    sc3k_autosave_open_city(leaf, sizeof leaf);
    CHECK(!strcmp(leaf, want), "%s ('%s', wanted '%s')", what, leaf, want);
}

static void test_open_leaf(void) {
    section("open city leaf: latched on every pump call, readable from any thread");
    set_city(0);
    tick(2);
    leaf_is("", "no city: empty");
    set_city(1);
    tick(2);
    leaf_is("Berlin.sc3", "the open city's leaf, directory dropped");

    /* No host tick between these: only the pump runs, as when a load finishes between two once-a-second checks. */
    put_rzstring(g_city + 0x15Cu, "C:/SC3K/Cities/Rom, Italy.sc3");
    guest_frame();
    leaf_is("Rom, Italy.sc3", "a forward-slash path and a Save As rename follow within one pump call");
    put_rzstring(g_city + 0x15Cu, "");
    guest_frame();
    leaf_is("", "a never-saved city has no leaf");
    put_rzstring(g_city + 0x15Cu, "C:\\SC3K\\Cities\\Kyoto.sc3");
    guest_frame();
    MEM32(g_city + 0x160u) = MEM32(g_city + 0x164u) + 8u;
    guest_frame();
    leaf_is("Kyoto.sc3", "a corrupt name keeps the previous leaf");
    MEM32(g_city + 0x144u) = 2;
    put_rzstring(g_city + 0x15Cu, "C:\\SC3K\\Cities\\Loading.sc3");
    guest_frame();
    leaf_is("Loading.sc3", "a city being loaded (locked) is named at once");
    MEM32(g_city + 0x144u) = 0;
    set_city(0);
    guest_frame();
    leaf_is("", "city closed: empty");
    char tiny[4];
    set_city(1);
    put_rzstring(g_city + 0x15Cu, "C:\\SC3K\\Cities\\Berlin.sc3");
    guest_frame();
    sc3k_autosave_open_city(tiny, sizeof tiny);
    CHECK(!strcmp(tiny, "Ber"), "a short buffer is truncated, terminated ('%s')", tiny);
}

int main(void) {
    sc3k_config_t *cfg = sc3k_config_global();
    cfg->modern_camera = 1;
    hle_mem_init();
    if (!hle_vm_reserve(0x00400000u, 0x009B0000u)) hle_fatal("selftest_autosave: dense span not reservable");
    win32hle_register(win32hle_kernel32);
    win32hle_register(win32hle_kernel32_ext);
    win32hle_register(win32hle_user32);
    snprintf(g_root, sizeof g_root, "/tmp/sc3k-autosave.XXXXXX");
    if (!mkdtemp(g_root)) hle_fatal("selftest_autosave: mkdtemp");
    char d[512], o[512];
    snprintf(d, sizeof d, "%s/drive_c/SC3K/Cities", g_root);
    snprintf(o, sizeof o, "mkdir -p '%s' '%s/overlay/SC3K/Cities'", d, g_root);
    if (system(o) != 0) hle_fatal("selftest_autosave: mkdir");
    snprintf(d, sizeof d, "%s/drive_c", g_root);
    snprintf(o, sizeof o, "%s/overlay", g_root);
    hle_set_drive('C', d);
    hle_set_overlay(d, o);
    sc3k_autosave_clock_ms = fake_clock;
    sc3k_autosave_mark_game_thread();
    sc3k_input_register();
    build_game();
    test_keys(cfg);
    test_autosave(cfg);
    test_open_city(cfg);
    cfg->autosave_minutes = 0;
    test_open_leaf();
    snprintf(o, sizeof o, "rm -rf '%s'", g_root);
    if (system(o) != 0) fprintf(stderr, "could not remove %s\n", g_root);
    printf("selftest_autosave: %d passed, %d failed\n", g_pass, g_fail);
    return g_fail ? 1 : 0;
}
