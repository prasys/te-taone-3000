#include "sc3k_config.h"
#include "sc3k_runtime.h"
#include "win32hle.h"

#include <stdio.h>

/* SC3U's seven UV.DLL imports. Every uV_* export is __cdecl (each ends in a
 * bare `ret`; SC3U cleans its own stack after the call), so RET(x, 0) pops
 * only the return address. SC3U treats uV_Open == 0 as "no movie" and skips
 * the intro; uV_Play_FromHandle == 0 starts playback, and uV_is_Playing == 0
 * then ends it on the next poll. With no TGQ decoder the intro therefore
 * "plays" for zero frames unless skip_intro asks SC3U to skip it outright. */

#define UV_MAGIC 0x55563130u

static int skip_intro(void) {
    const sc3k_config_t *cfg = sc3k_config_global();
    return !cfg || cfg->skip_intro;
}

static void uv_open(void) {
    if (skip_intro()) RET(0, 0);
    uint32_t *h = (uint32_t *)hle_alloc(16);
    h[0] = UV_MAGIC;
    fprintf(stderr, "[uv] uV_Open: no TGQ decoder, the intro reports finished at once\n");
    RET(hle_va(h), 0);
}

static int is_movie(uint32_t h) {
    return h && hle_heap_ok(hle_ptr(h)) && MEM32(h) == UV_MAGIC;
}

static void uv_close(void) {
    uint32_t h = A32(0);
    if (is_movie(h)) {
        MEM32(h) = 0;
        hle_free(hle_ptr(h));
    }
    RET(0, 0);
}
static void uv_play_from_handle(void) {
    RET(is_movie(A32(0)) ? 0u : 1u, 0);
}
static void uv_is_playing(void) {
    RET(0, 0);
}
static void uv_nop(void) {
    RET(0, 0);
}

static const win32hle_shim g_shims[] = {
    {"uv.dll!uV_Open", uv_open},
    {"uv.dll!uV_Close", uv_close},
    {"uv.dll!uV_Stop", uv_nop},
    {"uv.dll!uV_Pause", uv_nop},
    {"uv.dll!uV_SetAudioVolume", uv_nop},
    {"uv.dll!uV_is_Playing", uv_is_playing},
    {"uv.dll!uV_Play_FromHandle", uv_play_from_handle},
    {0, 0},
};

void sc3k_uv_hle_register(void) {
    win32hle_register_override(g_shims);
}
