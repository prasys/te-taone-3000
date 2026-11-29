/* Queues SDL3 input events on thread 0 and drains them into win32hle on the guest thread, so thread 0
 * never takes the machine lock (avoids deadlocking against synchronous main-thread cursor/window calls). */
#include "sc3k_autosave.h"
#include "sc3k_config.h"
#include "sc3k_mods.h"
#include "sc3k_runtime.h"
#include "win32hle.h"

#include <SDL3/SDL.h>
#include <pthread.h>
#include <stdint.h>
#include <string.h>

enum {
    EV_NONE = 0,
    EV_KEY,
    EV_CAMKEY,
    EV_GAMEKEY,
    EV_TAP,
    EV_PAN,
    EV_MOUSE,
    EV_WHEEL,
    EV_QUIT,
    EV_RESET,
};

/* Modern Camera: W A S D pan as the arrows, Q / E rotate as PageUp / PageDown, unless an edit box has focus. */
typedef struct {
    SDL_Scancode sc;
    uint32_t vk, scan;
} cam_key_t;
static const cam_key_t k_cam_keys[] = {
    {SDL_SCANCODE_W, 0x26, 0x48}, {SDL_SCANCODE_A, 0x25, 0x4B}, {SDL_SCANCODE_S, 0x28, 0x50},
    {SDL_SCANCODE_D, 0x27, 0x4D}, {SDL_SCANCODE_Q, 0x21, 0x49}, {SDL_SCANCODE_E, 0x22, 0x51},
};
#define CAM_KEYS ((int)(sizeof k_cam_keys / sizeof k_cam_keys[0]))

/* P pauses and 1-4 pick Turtle, Llama, Cheetah, African Swallow. The game's hotkey table binds these keys to
 * commands that neither pause nor change speed, so a handled press is swallowed with its release. */
static const SDL_Scancode k_game_keys[] = {SDL_SCANCODE_P, SDL_SCANCODE_1, SDL_SCANCODE_2, SDL_SCANCODE_3,
                                           SDL_SCANCODE_4};
#define GAME_KEYS ((int)(sizeof k_game_keys / sizeof k_game_keys[0]))
#define VK_ADD_KEY 0x6Bu
#define VK_SUBTRACT_KEY 0x6Du
#define VK_LEFT_KEY 0x25u
#define VK_RIGHT_KEY 0x27u
/* The camera pans from the arrows' polled state and never sees a key tap, so sideways scroll holds one for a
 * moment: a notch is a short pan and any movement keeps a live swipe fed. */
#define PAN_MS_PER_NOTCH 50
#define PAN_MS_TAIL 30
#define PAN_MS_MAX 150

#define EVQ_CAP 512

typedef struct {
    int kind;
    int a, b;
    uint32_t u;
} sc3k_in_ev_t;

static pthread_mutex_t g_in_mx = PTHREAD_MUTEX_INITIALIZER;
static sc3k_in_ev_t g_evq[EVQ_CAP];
static int g_head, g_tail, g_count;

static void q_push_ev(int kind, int a, int b, uint32_t u) {
    pthread_mutex_lock(&g_in_mx);
    if (g_count < EVQ_CAP) {
        g_evq[g_tail] = (sc3k_in_ev_t){kind, a, b, u};
        g_tail = (g_tail + 1) % EVQ_CAP;
        g_count++;
    } else if (kind == EV_RESET) {
        /* a dropped reset would leave keys stuck down; losing the newest event instead is harmless */
        g_evq[(g_tail + EVQ_CAP - 1) % EVQ_CAP] = (sc3k_in_ev_t){kind, a, b, u};
    }
    pthread_mutex_unlock(&g_in_mx);
}

static void map_scancode(SDL_Scancode sc, uint32_t *vk, uint32_t *scan) {
    *vk = 0;
    *scan = 0;
    if (sc >= SDL_SCANCODE_A && sc <= SDL_SCANCODE_Z) {
        static const uint8_t s[26] = {
            0x1E, 0x30, 0x2E, 0x20, 0x12, 0x21, 0x22, 0x23, 0x17, 0x24, 0x25, 0x26, 0x32,
            0x31, 0x18, 0x19, 0x10, 0x13, 0x1F, 0x14, 0x16, 0x2F, 0x11, 0x2D, 0x15, 0x2C,
        };
        int idx = (int)(sc - SDL_SCANCODE_A);
        *vk = (uint32_t)('A' + idx);
        *scan = s[idx];
        return;
    }
    if (sc >= SDL_SCANCODE_1 && sc <= SDL_SCANCODE_0) {
        if (sc == SDL_SCANCODE_0) {
            *vk = '0';
            *scan = 0x0B;
        } else {
            int n = (int)(sc - SDL_SCANCODE_1);
            *vk = (uint32_t)('1' + n);
            *scan = (uint32_t)(0x02 + n);
        }
        return;
    }
    if (sc >= SDL_SCANCODE_F1 && sc <= SDL_SCANCODE_F10) {
        int f = (int)(sc - SDL_SCANCODE_F1);
        *vk = (uint32_t)(0x70 + f);
        *scan = (uint32_t)(0x3B + f);
        return;
    }
    switch (sc) {
    case SDL_SCANCODE_F11:
        *vk = 0x7A;
        *scan = 0x57;
        break;
    case SDL_SCANCODE_F12:
        *vk = 0x7B;
        *scan = 0x58;
        break;
    case SDL_SCANCODE_RETURN:
        *vk = 0x0D;
        *scan = 0x1C;
        break;
    case SDL_SCANCODE_ESCAPE:
        *vk = 0x1B;
        *scan = 0x01;
        break;
    case SDL_SCANCODE_BACKSPACE:
        *vk = 0x08;
        *scan = 0x0E;
        break;
    case SDL_SCANCODE_TAB:
        *vk = 0x09;
        *scan = 0x0F;
        break;
    case SDL_SCANCODE_SPACE:
        *vk = 0x20;
        *scan = 0x39;
        break;
    case SDL_SCANCODE_MINUS:
        *vk = 0xBD;
        *scan = 0x0C;
        break;
    case SDL_SCANCODE_EQUALS:
        *vk = 0xBB;
        *scan = 0x0D;
        break;
    case SDL_SCANCODE_LEFTBRACKET:
        *vk = 0xDB;
        *scan = 0x1A;
        break;
    case SDL_SCANCODE_RIGHTBRACKET:
        *vk = 0xDD;
        *scan = 0x1B;
        break;
    case SDL_SCANCODE_BACKSLASH:
        *vk = 0xDC;
        *scan = 0x2B;
        break;
    case SDL_SCANCODE_SEMICOLON:
        *vk = 0xBA;
        *scan = 0x27;
        break;
    case SDL_SCANCODE_APOSTROPHE:
        *vk = 0xDE;
        *scan = 0x28;
        break;
    case SDL_SCANCODE_GRAVE:
        *vk = 0xC0;
        *scan = 0x29;
        break;
    case SDL_SCANCODE_COMMA:
        *vk = 0xBC;
        *scan = 0x33;
        break;
    case SDL_SCANCODE_PERIOD:
        *vk = 0xBE;
        *scan = 0x34;
        break;
    case SDL_SCANCODE_SLASH:
        *vk = 0xBF;
        *scan = 0x35;
        break;
    case SDL_SCANCODE_CAPSLOCK:
        *vk = 0x14;
        *scan = 0x3A;
        break;
    case SDL_SCANCODE_PAUSE:
        *vk = 0x13;
        *scan = 0x45;
        break;
    case SDL_SCANCODE_INSERT:
        *vk = 0x2D;
        *scan = 0x52;
        break;
    case SDL_SCANCODE_HOME:
        *vk = 0x24;
        *scan = 0x47;
        break;
    case SDL_SCANCODE_PAGEUP:
        *vk = 0x21;
        *scan = 0x49;
        break;
    case SDL_SCANCODE_DELETE:
        *vk = 0x2E;
        *scan = 0x53;
        break;
    case SDL_SCANCODE_END:
        *vk = 0x23;
        *scan = 0x4F;
        break;
    case SDL_SCANCODE_PAGEDOWN:
        *vk = 0x22;
        *scan = 0x51;
        break;
    case SDL_SCANCODE_RIGHT:
        *vk = 0x27;
        *scan = 0x4D;
        break;
    case SDL_SCANCODE_LEFT:
        *vk = 0x25;
        *scan = 0x4B;
        break;
    case SDL_SCANCODE_DOWN:
        *vk = 0x28;
        *scan = 0x50;
        break;
    case SDL_SCANCODE_UP:
        *vk = 0x26;
        *scan = 0x48;
        break;
    case SDL_SCANCODE_KP_MINUS:
        *vk = 0x6D;
        *scan = 0x4A;
        break;
    case SDL_SCANCODE_KP_PLUS:
        *vk = 0x6B;
        *scan = 0x4E;
        break;
    case SDL_SCANCODE_KP_ENTER:
        *vk = 0x0D;
        *scan = 0x1C;
        break;
    case SDL_SCANCODE_KP_MULTIPLY:
        *vk = 0x6A;
        *scan = 0x37;
        break;
    case SDL_SCANCODE_KP_DIVIDE:
        *vk = 0x6F;
        *scan = 0x35;
        break;
    case SDL_SCANCODE_LCTRL:
        *vk = 0xA2;
        *scan = 0x1D;
        break;
    case SDL_SCANCODE_LSHIFT:
        *vk = 0xA0;
        *scan = 0x2A;
        break;
    case SDL_SCANCODE_LALT:
        *vk = 0xA4;
        *scan = 0x38;
        break;
    case SDL_SCANCODE_RCTRL:
        *vk = 0xA3;
        *scan = 0x1D;
        break;
    case SDL_SCANCODE_RSHIFT:
        *vk = 0xA1;
        *scan = 0x36;
        break;
    case SDL_SCANCODE_RALT:
        *vk = 0xA5;
        *scan = 0x38;
        break;
    default:
        break;
    }
}

static void map_mouse_xy(SDL_WindowID wid, float wx, float wy, int *gx, int *gy) {
    int gw = 0, gh = 0, bpp = 0;
    hle_dd_mode(&gw, &gh, &bpp);
    if (gw <= 0 || gh <= 0) {
        const sc3k_config_t *cfg = sc3k_config_global();
        gw = cfg && cfg->start_w > 0 ? cfg->start_w : 1024;
        gh = cfg && cfg->start_h > 0 ? cfg->start_h : 768;
    }
    SDL_Window *win = wid ? SDL_GetWindowFromID(wid) : NULL;
    int ww = 0, wh = 0, vx = 0, vy = 0, vw = 0, vh = 0, dw = 0, dh = 0;
    const int have_win = win && SDL_GetWindowSize(win, &ww, &wh) && ww > 0 && wh > 0;
    if (have_win && sc3k_host_get_viewport(&vx, &vy, &vw, &vh, &dw, &dh) && vw > 0 && vh > 0 && dw > 0 && dh > 0) {
        /* the viewport is in drawable pixels; SDL hands the mouse in window points */
        const float sx = (float)ww / (float)dw, sy = (float)wh / (float)dh;
        *gx = (int)((wx - (float)vx * sx) * (float)gw / ((float)vw * sx));
        *gy = (int)((wy - (float)vy * sy) * (float)gh / ((float)vh * sy));
    } else if (!have_win) {
        *gx = (int)wx;
        *gy = (int)wy;
    } else {
        float sx = (float)ww / (float)gw;
        float sy = (float)wh / (float)gh;
        float sc = sx < sy ? sx : sy;
        if (sc <= 0.0f) sc = 1.0f;
        float ox = ((float)ww - (float)gw * sc) * 0.5f;
        float oy = ((float)wh - (float)gh * sc) * 0.5f;
        *gx = (int)((wx - ox) / sc);
        *gy = (int)((wy - oy) / sc);
    }
    if (*gx < 0) *gx = 0;
    if (*gy < 0) *gy = 0;
    if (*gx >= gw) *gx = gw - 1;
    if (*gy >= gh) *gy = gh - 1;
}

static int modern_camera(void) {
    const sc3k_config_t *cfg = sc3k_config_global();
    return cfg && cfg->modern_camera;
}

static int cam_key_index(SDL_Scancode sc) {
    for (int i = 0; i < CAM_KEYS; i++)
        if (k_cam_keys[i].sc == sc) return i;
    return -1;
}

static int game_key_index(SDL_Scancode sc) {
    for (int i = 0; i < GAME_KEYS; i++)
        if (k_game_keys[i] == sc) return i;
    return -1;
}

static int g_m3_dragging;
static float g_wheel_acc, g_wheel_acc_x;
static int g_last_gx, g_last_gy;

void sc3k_input_handle_sdl_event(const void *sdl_event) {
    const SDL_Event *ev = (const SDL_Event *)sdl_event;
    if (!ev) return;
    switch (ev->type) {
    case SDL_EVENT_QUIT:
        q_push_ev(EV_QUIT, 0, 0, 0);
        break;
    case SDL_EVENT_KEY_DOWN:
    case SDL_EVENT_KEY_UP: {
        if (ev->type == SDL_EVENT_KEY_DOWN && ev->key.repeat) break;
        uint32_t vk = 0, scan = 0;
        map_scancode(ev->key.scancode, &vk, &scan);
        const int down = ev->type == SDL_EVENT_KEY_DOWN, ck = cam_key_index(ev->key.scancode);
        const int gk = game_key_index(ev->key.scancode);
        const int plain = !(ev->key.mod & (SDL_KMOD_CTRL | SDL_KMOD_SHIFT | SDL_KMOD_ALT | SDL_KMOD_GUI));
        /* the guest decides letter or camera key: only it can see whether an edit box has focus */
        if (ck >= 0)
            q_push_ev(EV_CAMKEY, down, ck, 0);
        else if (gk >= 0 && (plain || !down))
            q_push_ev(EV_GAMEKEY, down, gk, vk | scan << 16);
        else if (vk)
            q_push_ev(EV_KEY, down, (int)scan, vk);
        break;
    }
    case SDL_EVENT_MOUSE_MOTION: {
        int gx = 0, gy = 0;
        map_mouse_xy(ev->motion.windowID, ev->motion.x, ev->motion.y, &gx, &gy);
        g_last_gx = gx, g_last_gy = gy;
        q_push_ev(EV_MOUSE, gx, gy, 0x0200u);
        break;
    }
    case SDL_EVENT_MOUSE_BUTTON_DOWN:
    case SDL_EVENT_MOUSE_BUTTON_UP: {
        int down = ev->type == SDL_EVENT_MOUSE_BUTTON_DOWN;
        uint32_t msg = 0;
        if (ev->button.button == SDL_BUTTON_LEFT)
            msg = down ? 0x0201u : 0x0202u;
        else if (ev->button.button == SDL_BUTTON_RIGHT)
            msg = down ? 0x0204u : 0x0205u;
        else if (ev->button.button == SDL_BUTTON_MIDDLE && (modern_camera() || g_m3_dragging)) {
            if (down == g_m3_dragging) break;
            g_m3_dragging = down;
            msg = down ? 0x0204u : 0x0205u;
        } else if (ev->button.button == SDL_BUTTON_MIDDLE)
            msg = down ? 0x0207u : 0x0208u;
        if (!msg) break;
        int gx = 0, gy = 0;
        map_mouse_xy(ev->button.windowID, ev->button.x, ev->button.y, &gx, &gy);
        g_last_gx = gx, g_last_gy = gy;
        q_push_ev(EV_MOUSE, gx, gy, msg);
        break;
    }
    case SDL_EVENT_MOUSE_WHEEL: {
        float x = ev->wheel.x, y = ev->wheel.y;
        if (ev->wheel.direction == SDL_MOUSEWHEEL_FLIPPED) x = -x, y = -y;
        int delta = (int)(y * 120.0f);
        if (delta) q_push_ev(EV_WHEEL, delta, 0, 0);
        if (!modern_camera()) {
            g_wheel_acc = g_wheel_acc_x = 0.0f;
            break;
        }
        /* trackpads send fractions: integrate them so each whole notch is one zoom step */
        g_wheel_acc += y;
        const int steps = (int)g_wheel_acc;
        g_wheel_acc -= (float)steps;
        for (int k = 0; k < steps; k++)
            q_push_ev(EV_TAP, 0x4E, 0, VK_ADD_KEY);
        for (int k = 0; k > steps; k--)
            q_push_ev(EV_TAP, 0x4A, 0, VK_SUBTRACT_KEY);
        /* The view pans from the arrows' polled state, so sideways scroll feeds a held arrow instead of a tap:
         * whole notches buy time, and any movement keeps a live swipe's arrow down. */
        g_wheel_acc_x += x;
        const int steps_x = (int)g_wheel_acc_x;
        g_wheel_acc_x -= (float)steps_x;
        if (x != 0.0f) q_push_ev(EV_PAN, steps_x, x > 0.0f ? 1 : -1, 0);
        break;
    }
    /* releases never arrive once the window loses focus, so drop every held key, button and both wheel fractions */
    case SDL_EVENT_WINDOW_FOCUS_LOST:
    case SDL_EVENT_WINDOW_MINIMIZED:
    case SDL_EVENT_WINDOW_HIDDEN:
        g_wheel_acc = g_wheel_acc_x = 0.0f;
        if (g_m3_dragging) {
            g_m3_dragging = 0;
            q_push_ev(EV_MOUSE, g_last_gx, g_last_gy, 0x0205u);
        }
        q_push_ev(EV_RESET, 0, 0, 0);
        break;
    default:
        break;
    }
}

/* Guest thread: the virtual key each camera key's press was sent as, so its release always matches. */
static uint32_t g_cam_sent[CAM_KEYS];
/* Guest thread: scan code | 0x10000 of every plain key held down (bit 16 keeps scan 0 distinguishable). */
static uint32_t g_key_down_scan[256];
/* Guest thread: the arrow sideways scroll is holding (+1 Right, -1 Left), the tick it ends at, and, when the
 * pan itself pressed it, the k_pan_keys index it owns so only that press is released. */
static int g_pan_dir;
static uint64_t g_pan_until;
static int g_pan_held = -1;

static const struct {
    int dir;
    uint32_t vk, scan;
} k_pan_keys[] = {{-1, VK_LEFT_KEY, 0x4B}, {1, VK_RIGHT_KEY, 0x4D}};

/* A plain arrow or the A/D that aliases it owns its key: the pan must neither press over it nor lift it. */
static int arrow_owned_elsewhere(uint32_t vk) {
    if (g_key_down_scan[vk]) return 1;
    for (int i = 0; i < CAM_KEYS; i++)
        if (g_cam_sent[i] == vk) return 1;
    return 0;
}

static void pan_hold(void) {
    if (g_pan_dir && g_pan_until <= SDL_GetTicks()) g_pan_dir = 0;
    const int want = g_pan_dir > 0 ? 1 : g_pan_dir < 0 ? 0 : -1;
    if (g_pan_held >= 0 && g_pan_held != want) {
        const uint32_t vk = k_pan_keys[g_pan_held].vk;
        if (!arrow_owned_elsewhere(vk)) hle_input_key(0, vk, k_pan_keys[g_pan_held].scan);
        g_pan_held = -1;
    }
    /* pressing an arrow a held key already owns would make its release ours */
    if (want >= 0 && g_pan_held < 0 && !(hle_input_vk(k_pan_keys[want].vk) & 0x80)) {
        hle_input_key(1, k_pan_keys[want].vk, k_pan_keys[want].scan);
        g_pan_held = want;
    }
}

static void pan_feed(int dir, int notches) {
    const uint64_t now = SDL_GetTicks();
    if (dir != g_pan_dir) g_pan_until = now; /* the other way starts from now, not from the old hold */
    g_pan_dir = dir;
    if (notches < 0) notches = -notches;
    uint64_t until = now + PAN_MS_TAIL + (uint64_t)notches * PAN_MS_PER_NOTCH;
    if (until > now + PAN_MS_MAX) until = now + PAN_MS_MAX;
    if (until > g_pan_until) g_pan_until = until;
}

static void release_cam_keys(void) {
    for (int i = 0; i < CAM_KEYS; i++)
        if (g_cam_sent[i] && g_cam_sent[i] != 1u) {
            hle_input_key(0, g_cam_sent[i], k_cam_keys[i].scan);
            g_cam_sent[i] = 0;
        }
}

static void cam_key(int down, int idx, int camera) {
    uint32_t letter_vk = 0, letter_scan = 0;
    map_scancode(k_cam_keys[idx].sc, &letter_vk, &letter_scan);
    if (!down) {
        const uint32_t sent = g_cam_sent[idx];
        g_cam_sent[idx] = 0;
        if (sent > 1u) hle_input_key(0, sent, k_cam_keys[idx].scan);
        if (sent == 1u) hle_input_key(0, letter_vk, letter_scan);
        return;
    }
    if (camera) {
        g_cam_sent[idx] = k_cam_keys[idx].vk;
        hle_input_key(1, k_cam_keys[idx].vk, k_cam_keys[idx].scan);
    } else {
        g_cam_sent[idx] = 1u;
        hle_input_key(1, letter_vk, letter_scan);
    }
}

/* Guest thread: per game key, 0 idle, 1 passed to the game as a plain key, 2 handled and swallowed. */
static int g_game_sent[GAME_KEYS];

static int game_command(int idx) {
    const sc3k_config_t *cfg = sc3k_config_global();
    if (!cfg || !cfg->speed_keys || sc3k_mods_text_field_focused()) return 0;
    return idx == 0 ? sc3k_game_pause_toggle() : sc3k_game_set_speed(idx);
}

/* A press with a modifier went to the game as a plain key (EV_KEY), so only a swallowed press swallows its release. */
static void game_key(int down, int idx, uint32_t packed) {
    const uint32_t vk = packed & 0xFFFFu, scan = packed >> 16;
    if (idx < 0 || idx >= GAME_KEYS) return;
    if (!down) {
        const int swallowed = g_game_sent[idx] == 2;
        g_game_sent[idx] = 0;
        if (vk < 256u) g_key_down_scan[vk] = 0;
        if (!swallowed) hle_input_key(0, vk, scan);
        return;
    }
    g_game_sent[idx] = game_command(idx) ? 2 : 1;
    if (g_game_sent[idx] == 1) hle_input_key(1, vk, scan);
}

static void release_all_keys(void) {
    for (int i = 0; i < CAM_KEYS; i++)
        if (g_cam_sent[i]) cam_key(0, i, 0);
    for (int i = 0; i < GAME_KEYS; i++)
        if (g_game_sent[i]) {
            uint32_t vk = 0, scan = 0;
            map_scancode(k_game_keys[i], &vk, &scan);
            game_key(0, i, vk | scan << 16);
        }
    for (uint32_t vk = 0; vk < 256u; vk++)
        if (g_key_down_scan[vk]) {
            hle_input_key(0, vk, g_key_down_scan[vk] & 0xFFFFu);
            g_key_down_scan[vk] = 0;
        }
}

/* Game keys run guest commands, so they wait for the pump (between frames); a key-state poll from deep inside
 * the engine drains only the events queued before them. */
static void drain_input(int at_pump) {
    sc3k_in_ev_t local[EVQ_CAP];
    int n = 0;
    pthread_mutex_lock(&g_in_mx);
    while (g_count > 0 && n < EVQ_CAP && (at_pump || g_evq[g_head].kind != EV_GAMEKEY)) {
        local[n++] = g_evq[g_head];
        g_head = (g_head + 1) % EVQ_CAP;
        g_count--;
    }
    pthread_mutex_unlock(&g_in_mx);

    const int camera = modern_camera() && !sc3k_mods_text_field_focused();
    if (!camera) {
        release_cam_keys();
        g_pan_dir = 0;
    }
    for (int i = 0; i < n; i++) {
        switch (local[i].kind) {
        case EV_KEY:
            if (local[i].u < 256u) g_key_down_scan[local[i].u] = local[i].a ? (uint32_t)local[i].b | 0x10000u : 0u;
            hle_input_key(local[i].a, local[i].u, (uint32_t)local[i].b);
            break;
        case EV_CAMKEY:
            cam_key(local[i].a, local[i].b, camera);
            break;
        case EV_GAMEKEY:
            game_key(local[i].a, local[i].b, local[i].u);
            break;
        case EV_TAP:
            if (!camera) break;
            hle_input_key(1, local[i].u, (uint32_t)local[i].a);
            hle_input_key(0, local[i].u, (uint32_t)local[i].a);
            break;
        case EV_PAN:
            if (!camera) break;
            pan_feed(local[i].b, local[i].a);
            break;
        case EV_MOUSE:
            hle_input_mouse(local[i].u, local[i].a, local[i].b);
            break;
        case EV_WHEEL:
            hle_input_wheel(local[i].a);
            break;
        case EV_QUIT:
            hle_post_message(0, 0x0012u, 0, 0);
            break;
        case EV_RESET:
            g_pan_dir = 0;
            release_all_keys();
            break;
        default:
            break;
        }
    }
    pan_hold();
}

static void flush_guest_input(void) {
    drain_input(0);
}

static void pump_hook(void) {
    drain_input(1);
    sc3k_autosave_pump();
}

static recomp_func_t orig_GetKeyState, orig_GetAsyncKeyState, orig_GetCursorPos;

static void in_GetKeyState(void) {
    flush_guest_input();
    if (orig_GetKeyState) orig_GetKeyState();
}

static void in_GetAsyncKeyState(void) {
    flush_guest_input();
    if (orig_GetAsyncKeyState) orig_GetAsyncKeyState();
}

static void in_GetCursorPos(void) {
    flush_guest_input();
    if (orig_GetCursorPos) orig_GetCursorPos();
}

void sc3k_input_register(void) {
    hle_set_pump_hook(pump_hook);
    orig_GetKeyState = hle_shim_fn("GetKeyState");
    orig_GetAsyncKeyState = hle_shim_fn("GetAsyncKeyState");
    orig_GetCursorPos = hle_shim_fn("GetCursorPos");
    static const win32hle_shim ovr[] = {
        {"GetKeyState", in_GetKeyState},
        {"GetAsyncKeyState", in_GetAsyncKeyState},
        {"GetCursorPos", in_GetCursorPos},
        {NULL, NULL},
    };
    win32hle_register_override(ovr);
}
