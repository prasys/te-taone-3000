/* Adapted from nanofives/sc3kre re/harness/src/sc3netmod_forcespan.c (MIT). */
/* Forced spans: the sticky tool mode, and the game's own Engineer's Report carrying our question or refusal.
 * The report formats its body with the money string, so a question holds one %s and a refusal none. A refusal is
 * queued and shown from the game thread's pump: a modal dialog inside the tool's mouse-up handler faults it.
 * Addresses are dense-rebased VAs (SIMNTWRK 0x00AC0000). */
#include "sc3k_mods.h"

#include "sc3k_guest_call.h"
#include "win32hle.h"

#include <stdatomic.h>
#include <stdio.h>
#include <string.h>

#define VA_REPORT 0x00AC6018u /* manager vt+0x140: (message id, cost), OK only when cost < 1, 1 on accept */
#define SLOT_REPORT 0x140u
#define MSG_QUESTION 0x253u
#define MSG_NOTICE 0x284u
#define BODY_MAX 511u

static atomic_int g_mode;

/* All guest-thread state: the thread that queued a refusal is the one that pumps the manager's messages. */
static _Thread_local struct {
    uint32_t manager;
    char text[BODY_MAX + 1];
} t_later;
static _Thread_local uint32_t t_buffer, t_body;
static _Thread_local int t_open;

void sc3k_forcespan_set(int mode) {
    atomic_store(&g_mode, mode == SC3K_SPAN_TUNNEL || mode == SC3K_SPAN_BRIDGE ? mode : SC3K_SPAN_OFF);
}

int sc3k_forcespan_get(void) {
    return atomic_load(&g_mode);
}

static int readable(uint32_t va, uint32_t bytes) {
    return va && hle_vm_readable_bytes(va) >= bytes;
}

static int manager_ok(uint32_t manager) {
    if (!readable(manager, 4u)) return 0;
    const uint32_t vt = MEM32(manager);
    return readable(vt, SLOT_REPORT + 4u) && MEM32(vt + SLOT_REPORT) == VA_REPORT;
}

/* The game's fonts are single byte: Latin-1 passes, anything else becomes '?'. */
static uint32_t guest_body(const char *utf8) {
    if (!t_buffer) {
        void *p = hle_alloc(12u + BODY_MAX + 1u);
        if (!p) return 0;
        t_buffer = hle_va(p);
    }
    const uint32_t chars = t_buffer + 12u;
    uint32_t n = 0;
    for (const unsigned char *s = (const unsigned char *)utf8; *s && n < BODY_MAX;) {
        unsigned c = *s++;
        if (c >= 0xC0u) {
            const unsigned lead = c;
            unsigned tail = 0;
            while ((*s & 0xC0u) == 0x80u)
                tail = *s++ & 0x3Fu;
            c = lead == 0xC2u || lead == 0xC3u ? (lead & 3u) << 6 | tail : '?';
        }
        MEM8(chars + n++) = (uint8_t)c;
    }
    MEM8(chars + n) = 0;
    /* an STLport string: start, finish, end of storage */
    MEM32(t_buffer) = chars, MEM32(t_buffer + 4u) = chars + n, MEM32(t_buffer + 8u) = chars + n + 1u;
    return t_buffer;
}

/* Post-lift hook on the report's copy of the looked-up body text. One copy per report takes ours. */
uint32_t sc3k_forcespan_body(uint32_t string_va) {
    const uint32_t ours = t_body;
    t_body = 0;
    return ours ? ours : string_va;
}

static int report(uint32_t manager, const char *body, uint32_t cost, uint32_t message) {
    if (t_open || !manager_ok(manager) || !recomp_lookup(VA_REPORT)) return 0;
    const uint32_t string = guest_body(body);
    if (!string) return 0;
    t_open = 1;
    t_body = string;
    const uint32_t args[2] = {message, cost};
    const uint32_t ret = sc3k_guest_call(VA_REPORT, manager, 2, args);
    t_body = 0;
    t_open = 0;
    return (ret & 0xFFu) != 0;
}

int sc3k_forcespan_ask(uint32_t manager_va, const char *body_format, uint32_t cost) {
    if (!cost || cost > INT32_MAX) return 0;
    return report(manager_va, body_format, cost, MSG_QUESTION);
}

void sc3k_forcespan_refuse(uint32_t manager_va, const char *reason) {
    if (!reason) return;
    fprintf(stderr, "[span] refused: %s\n", reason);
    size_t n = 0;
    for (; *reason && n + 2 < sizeof t_later.text; reason++) {
        if (*reason == '%') t_later.text[n++] = '%';
        t_later.text[n++] = *reason;
    }
    t_later.text[n] = 0;
    t_later.manager = manager_va;
}

int sc3k_forcespan_poll(void) {
    if (!t_later.manager || t_open) return 0;
    const uint32_t manager = t_later.manager;
    t_later.manager = 0; /* before the report: its own message loop polls again */
    if (!manager_ok(manager)) return 0;
    report(manager, t_later.text, 0, MSG_NOTICE);
    return 1;
}
