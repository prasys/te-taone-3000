#include "sc3k_config.h"
#include "sc3k_runtime.h"
#include "win32hle.h"

#include <SDL3/SDL.h>
#include <math.h>
#include <pthread.h>
#include <stdio.h>
#include <string.h>

/* DirectSound for GZSOUNDD/UV over guest-memory PCM buffers, mixed into one
 * SDL3 audio stream. The play cursor is the mixer's read position when a
 * device is open, and wall-clock time otherwise, so a streaming thread that
 * polls GetCurrentPosition keeps moving with audio disabled or headless. */

#define DS_OK 0u
#define DSERR_INVALIDPARAM 0x80070057u
#define DSERR_ALREADYINITIALIZED 0x88780082u
#define E_NOINTERFACE 0x80004002u
#define DSBCAPS_PRIMARYBUFFER 0x1u
#define DSBPLAY_LOOPING 0x1u
#define DSBLOCK_FROMWRITECURSOR 0x1u
#define DSBLOCK_ENTIREBUFFER 0x2u
#define DSBSTATUS_PLAYING 0x1u
#define DSBSTATUS_LOOPING 0x4u
#define OUT_RATE 44100

/* Lives in guest memory (hle_alloc) so the COM object can point at it by VA. */
typedef struct dsbuf {
    uint32_t self, data, size;
    uint32_t rate, channels, bits, block;
    int primary, playing, looping;
    int32_t volume, pan;
    uint32_t freq;
    double cursor;
    uint64_t clock_ns;
    int is3d;
    uint32_t mode3d, cone_in, cone_out;
    int32_t cone_vol;
    float pos3d[3], vel3d[3], ori3d[3], min_dist, max_dist;
    struct dsbuf *next;
} dsbuf_t;

static pthread_mutex_t g_mx = PTHREAD_MUTEX_INITIALIZER;
static dsbuf_t *g_bufs;
static uint32_t g_vt_ds, g_vt_buf, g_vt_3db, g_vt_lis, g_lis_obj;
static SDL_AudioStream *g_stream;
static int g_sdl_inited;
static struct {
    float pos[3], vel[3], front[3], top[3];
    float distf, rolloff, doppler;
} g_lis = {{0.f, 0.f, 0.f}, {0.f, 0.f, 0.f}, {0.f, 0.f, 1.f}, {0.f, 1.f, 0.f}, 1.f, 1.f, 1.f};

static dsbuf_t *B(uint32_t self) {
    return (dsbuf_t *)hle_ptr(MEM32(self + 8));
}

static uint32_t eff_rate(const dsbuf_t *b) {
    return b->freq ? b->freq : b->rate;
}

/* Data blocks are shared by DuplicateSoundBuffer: a count sits 16 bytes before the samples. */
static uint32_t data_new(uint32_t size) {
    uint8_t *p = (uint8_t *)hle_alloc(size + 16u);
    if (!p) return 0;
    MEM32(hle_va(p)) = 1;
    return hle_va(p) + 16u;
}
static void data_unref(uint32_t data) {
    if (data && --MEM32(data - 16u) == 0) hle_free(hle_ptr(data - 16u));
}

static void advance_by_clock(dsbuf_t *b) {
    uint64_t now = hle_mono_ns();
    if (g_stream || !b->playing || b->primary || !b->size) {
        b->clock_ns = now;
        return;
    }
    b->cursor += (double)(now - b->clock_ns) * eff_rate(b) * b->block / 1e9;
    b->clock_ns = now;
    if (b->cursor < b->size) return;
    if (b->looping) {
        b->cursor = fmod(b->cursor, (double)b->size);
    } else {
        b->cursor = 0;
        b->playing = 0;
    }
}

static float sample_at(const dsbuf_t *b, uint32_t frame, uint32_t ch) {
    uint32_t off = frame * b->block + (b->channels > 1 ? ch : 0u) * (b->bits / 8u);
    const uint8_t *p = (const uint8_t *)hle_ptr(b->data) + off;
    if (b->bits == 8) return ((float)p[0] - 128.f) / 128.f;
    int16_t v;
    memcpy(&v, p, 2);
    return (float)v / 32768.f;
}

static float db_gain(int32_t hundredths) {
    return hundredths <= -10000 ? 0.f : powf(10.f, (float)hundredths / 2000.f);
}

static void mix_buffer(dsbuf_t *b, float *out, int frames, float master) {
    uint32_t nframes = b->size / b->block;
    if (!nframes) return;
    float g = db_gain(b->volume) * master;
    float gl = g * (b->pan > 0 ? db_gain(-b->pan) : 1.f), gr = g * (b->pan < 0 ? db_gain(b->pan) : 1.f);
    double pos = b->cursor / b->block, step = (double)eff_rate(b) / OUT_RATE;
    for (int i = 0; i < frames; i++) {
        if (pos >= nframes) {
            if (!b->looping) {
                b->playing = 0;
                pos = 0;
                break;
            }
            pos = fmod(pos, (double)nframes);
        }
        uint32_t f = (uint32_t)pos;
        out[2 * i] += sample_at(b, f, 0) * gl;
        out[2 * i + 1] += sample_at(b, f, 1) * gr;
        pos += step;
    }
    b->cursor = pos * b->block;
}

static void SDLCALL audio_cb(void *ud, SDL_AudioStream *s, int additional, int total) {
    (void)ud;
    (void)total;
    float buf[2048];
    const sc3k_config_t *cfg = sc3k_config_global();
    float master = cfg ? cfg->audio_volume : 1.f;
    while (additional > 0) {
        int frames = additional / 8 < 1024 ? additional / 8 : 1024;
        if (frames <= 0) frames = 1;
        memset(buf, 0, sizeof buf);
        pthread_mutex_lock(&g_mx);
        for (dsbuf_t *b = g_bufs; b; b = b->next)
            if (b->playing && !b->primary) mix_buffer(b, buf, frames, master);
        pthread_mutex_unlock(&g_mx);
        for (int i = 0; i < frames * 2; i++)
            buf[i] = buf[i] > 1.f ? 1.f : buf[i] < -1.f ? -1.f : buf[i];
        SDL_PutAudioStreamData(s, buf, frames * 8);
        additional -= frames * 8;
    }
}

static void open_device_main(void *ud) {
    (void)ud;
    if (!g_sdl_inited) {
        if (!SDL_InitSubSystem(SDL_INIT_AUDIO)) {
            fprintf(stderr, "[audio] SDL audio unavailable: %s\n", SDL_GetError());
            return;
        }
        g_sdl_inited = 1;
    }
    SDL_AudioSpec spec = {SDL_AUDIO_F32, 2, OUT_RATE};
    g_stream = SDL_OpenAudioDeviceStream(SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK, &spec, audio_cb, NULL);
    if (!g_stream) {
        fprintf(stderr, "[audio] no playback device: %s\n", SDL_GetError());
        return;
    }
    SDL_ResumeAudioStreamDevice(g_stream);
}

static int audio_wanted(void) {
    const sc3k_config_t *cfg = sc3k_config_global();
    return cfg && cfg->audio_enabled && !cfg->headless && !sc3k_host_is_headless();
}

/* SDL init belongs to thread 0; the machine is released so thread 0 is never stuck behind us. */
static void ensure_device(void) {
    if (g_stream || !audio_wanted()) return;
    hle_block_begin();
    sc3k_host_run_on_main(open_device_main, NULL);
    hle_block_end();
}

static void close_device_main(void *ud) {
    (void)ud;
    if (g_stream) SDL_DestroyAudioStream(g_stream);
    g_stream = NULL;
    if (g_sdl_inited) SDL_QuitSubSystem(SDL_INIT_AUDIO);
    g_sdl_inited = 0;
}

void sc3k_audio_shutdown(void) {
    if (!g_stream && !g_sdl_inited) return;
    sc3k_host_run_on_main(close_device_main, NULL);
}

static void set_format(dsbuf_t *b, uint32_t wfx) {
    b->channels = MEM16(wfx + 2) ? MEM16(wfx + 2) : 1u;
    b->rate = MEM32(wfx + 4) ? MEM32(wfx + 4) : 22050u;
    b->bits = MEM16(wfx + 14) == 8 ? 8u : 16u;
    b->block = b->channels * b->bits / 8u;
}

static uint32_t buffer_new(int primary, uint32_t size, uint32_t wfx, uint32_t shared) {
    dsbuf_t *b = (dsbuf_t *)hle_alloc(sizeof *b);
    uint32_t o = hle_com_new(g_vt_buf, 12);
    MEM32(o + 8) = hle_va(b);
    b->self = o;
    b->primary = primary;
    b->channels = 2, b->rate = 22050, b->bits = 16, b->block = 4;
    if (wfx) set_format(b, wfx);
    b->size = primary ? 0u : size;
    b->data = shared ? shared : b->size ? data_new(b->size) : 0u;
    if (shared) MEM32(shared - 16u)++;
    b->clock_ns = hle_mono_ns();
    b->min_dist = 1.f, b->max_dist = 1e9f;
    b->cone_in = 360u, b->cone_out = 360u, b->ori3d[2] = 1.f;
    pthread_mutex_lock(&g_mx);
    b->next = g_bufs;
    g_bufs = b;
    pthread_mutex_unlock(&g_mx);
    return o;
}

static void buffer_free(dsbuf_t *b) {
    pthread_mutex_lock(&g_mx);
    for (dsbuf_t **p = &g_bufs; *p; p = &(*p)->next)
        if (*p == b) {
            *p = b->next;
            break;
        }
    pthread_mutex_unlock(&g_mx);
    data_unref(b->data);
    uint32_t self = b->self;
    hle_free(b);
    hle_com_free(self);
}

/* ---- IDirectSound ---- */
static int iid_is(uint32_t iid, uint32_t d1) {
    return iid && (MEM32(iid) == d1 || MEM32(iid) == 0u);
}
static void ds_QueryInterface(void) {
    if (!iid_is(A32(1), 0x279AFA83u)) {
        if (A32(2)) MEM32(A32(2)) = 0;
        RET(E_NOINTERFACE, 3);
    }
    hle_com_QueryInterface();
}
static void ds_Release(void) {
    uint32_t n = MEM32(A32(0) + 4) ? --MEM32(A32(0) + 4) : 0u;
    RET(n, 1);
}
static void ds_CreateSoundBuffer(void) {
    uint32_t d = A32(1), out = A32(2);
    if (!d || !out || MEM32(d) < 20u) RET(DSERR_INVALIDPARAM, 4);
    int primary = (MEM32(d + 4) & DSBCAPS_PRIMARYBUFFER) != 0;
    uint32_t size = MEM32(d + 8), wfx = MEM32(d + 16);
    if (!primary && (!wfx || size < 4u || size > 0x0FFFFFFFu)) RET(DSERR_INVALIDPARAM, 4);
    MEM32(out) = buffer_new(primary, size, wfx, 0);
    RET(DS_OK, 4);
}
static void ds_GetCaps(void) {
    uint32_t c = A32(1);
    if (!c) RET(DSERR_INVALIDPARAM, 2);
    uint32_t n = MEM32(c) >= 8u ? MEM32(c) : 96u;
    memset(hle_ptr(c + 4), 0, n - 4);
    MEM32(c + 4) = 0x00000F0Fu;
    RET(DS_OK, 2);
}
static void ds_DuplicateSoundBuffer(void) {
    dsbuf_t *src = A32(1) ? B(A32(1)) : NULL;
    if (!src || !A32(2) || src->primary) RET(DSERR_INVALIDPARAM, 3);
    uint32_t o = buffer_new(0, src->size, 0, src->data);
    dsbuf_t *b = B(o);
    b->rate = src->rate, b->channels = src->channels, b->bits = src->bits, b->block = src->block;
    b->volume = src->volume, b->pan = src->pan, b->freq = src->freq;
    MEM32(A32(2)) = o;
    RET(DS_OK, 3);
}
static void ds_ok2(void) {
    RET(DS_OK, 2);
}
static void ds_SetCooperativeLevel(void) {
    RET(DS_OK, 3);
}
static void ds_ok1(void) {
    RET(DS_OK, 1);
}
static void ds_GetSpeakerConfig(void) {
    if (A32(1)) MEM32(A32(1)) = 4u;
    RET(DS_OK, 2);
}
static void ds_Initialize(void) {
    RET(DSERR_ALREADYINITIALIZED, 2);
}

/* ---- IDirectSoundBuffer ---- */
static void sb_QueryInterface(void) {
    uint32_t self = A32(0), iid = A32(1), out = A32(2);
    uint32_t d1 = iid ? MEM32(iid) : 0u;
    if (d1 == 0x279AFA86u && B(self)) {
        dsbuf_t *b = B(self);
        b->is3d = 1;
        uint32_t o = hle_com_new(g_vt_3db, 16);
        MEM32(o + 8) = hle_va(b), MEM32(o + 12) = self;
        MEM32(self + 4)++;
        if (out) MEM32(out) = o;
        RET(DS_OK, 3);
    }
    if (d1 == 0x279AFA84u) {
        if (!g_lis_obj) g_lis_obj = hle_com_new(g_vt_lis, 12);
        MEM32(g_lis_obj + 4)++;
        if (out) MEM32(out) = g_lis_obj;
        RET(DS_OK, 3);
    }
    if (!iid_is(iid, 0x279AFA85u)) {
        if (out) MEM32(out) = 0;
        RET(E_NOINTERFACE, 3);
    }
    hle_com_QueryInterface();
}
static void sb_Release(void) {
    uint32_t self = A32(0), n = MEM32(self + 4) ? --MEM32(self + 4) : 0u;
    if (!n) buffer_free(B(self));
    RET(n, 1);
}
static void sb_GetCaps(void) {
    dsbuf_t *b = B(A32(0));
    uint32_t c = A32(1);
    if (!c) RET(DSERR_INVALIDPARAM, 2);
    MEM32(c + 4) = b->primary ? DSBCAPS_PRIMARYBUFFER : 0u;
    MEM32(c + 8) = b->size;
    MEM32(c + 12) = 0, MEM32(c + 16) = 0;
    RET(DS_OK, 2);
}
static void sb_GetCurrentPosition(void) {
    dsbuf_t *b = B(A32(0));
    pthread_mutex_lock(&g_mx);
    advance_by_clock(b);
    uint32_t play = b->size ? ((uint32_t)b->cursor / b->block * b->block) % b->size : 0u;
    pthread_mutex_unlock(&g_mx);
    uint32_t ahead = eff_rate(b) * b->block / 100u;
    uint32_t write = b->size ? (play + (b->playing ? ahead : 0u)) % b->size : 0u;
    if (A32(1)) MEM32(A32(1)) = play;
    if (A32(2)) MEM32(A32(2)) = write;
    RET(DS_OK, 3);
}
static void sb_GetFormat(void) {
    dsbuf_t *b = B(A32(0));
    uint32_t w = A32(1), cap = A32(2);
    if (A32(3)) MEM32(A32(3)) = 18u;
    if (!w) RET(DS_OK, 4);
    if (cap < 16u) RET(DSERR_INVALIDPARAM, 4);
    MEM16(w) = 1, MEM16(w + 2) = (uint16_t)b->channels;
    MEM32(w + 4) = b->rate, MEM32(w + 8) = b->rate * b->block;
    MEM16(w + 12) = (uint16_t)b->block, MEM16(w + 14) = (uint16_t)b->bits;
    if (cap >= 18u) MEM16(w + 16) = 0;
    RET(DS_OK, 4);
}
static void sb_GetVolume(void) {
    if (A32(1)) MEM32(A32(1)) = (uint32_t)B(A32(0))->volume;
    RET(DS_OK, 2);
}
static void sb_GetPan(void) {
    if (A32(1)) MEM32(A32(1)) = (uint32_t)B(A32(0))->pan;
    RET(DS_OK, 2);
}
static void sb_GetFrequency(void) {
    if (A32(1)) MEM32(A32(1)) = eff_rate(B(A32(0)));
    RET(DS_OK, 2);
}
static void sb_GetStatus(void) {
    dsbuf_t *b = B(A32(0));
    pthread_mutex_lock(&g_mx);
    advance_by_clock(b);
    uint32_t st = (b->playing ? DSBSTATUS_PLAYING : 0u) | (b->playing && b->looping ? DSBSTATUS_LOOPING : 0u);
    pthread_mutex_unlock(&g_mx);
    if (A32(1)) MEM32(A32(1)) = st;
    RET(DS_OK, 2);
}
static void sb_Initialize(void) {
    RET(DSERR_ALREADYINITIALIZED, 3);
}
static void sb_Lock(void) {
    dsbuf_t *b = B(A32(0));
    uint32_t off = A32(1), n = A32(2), flags = A32(7);
    if (!b->size || !A32(3) || !A32(4)) RET(DSERR_INVALIDPARAM, 8);
    if (flags & DSBLOCK_ENTIREBUFFER) off = 0, n = b->size;
    if (flags & DSBLOCK_FROMWRITECURSOR) off = ((uint32_t)b->cursor + eff_rate(b) * b->block / 100u) % b->size;
    if (off >= b->size || !n || n > b->size) RET(DSERR_INVALIDPARAM, 8);
    uint32_t n1 = n < b->size - off ? n : b->size - off;
    MEM32(A32(3)) = b->data + off, MEM32(A32(4)) = n1;
    if (A32(5)) MEM32(A32(5)) = n1 < n ? b->data : 0u;
    if (A32(6)) MEM32(A32(6)) = n - n1;
    RET(DS_OK, 8);
}
static void sb_Play(void) {
    dsbuf_t *b = B(A32(0));
    pthread_mutex_lock(&g_mx);
    b->playing = 1;
    b->looping = (A32(3) & DSBPLAY_LOOPING) != 0;
    b->clock_ns = hle_mono_ns();
    pthread_mutex_unlock(&g_mx);
    RET(DS_OK, 4);
}
static void sb_SetCurrentPosition(void) {
    dsbuf_t *b = B(A32(0));
    pthread_mutex_lock(&g_mx);
    b->cursor = b->size ? (double)(A32(1) % b->size) : 0.;
    b->clock_ns = hle_mono_ns();
    pthread_mutex_unlock(&g_mx);
    RET(DS_OK, 2);
}
static void sb_SetFormat(void) {
    if (A32(1)) set_format(B(A32(0)), A32(1));
    RET(DS_OK, 2);
}
static int32_t clamp(int32_t v, int32_t lo, int32_t hi) {
    return v < lo ? lo : v > hi ? hi : v;
}
static void sb_SetVolume(void) {
    B(A32(0))->volume = clamp((int32_t)A32(1), -10000, 0);
    RET(DS_OK, 2);
}
static void sb_SetPan(void) {
    B(A32(0))->pan = clamp((int32_t)A32(1), -10000, 10000);
    RET(DS_OK, 2);
}
static void sb_SetFrequency(void) {
    B(A32(0))->freq = A32(1) >= 100u && A32(1) <= 200000u ? A32(1) : 0u;
    RET(DS_OK, 2);
}
static void sb_Stop(void) {
    pthread_mutex_lock(&g_mx);
    B(A32(0))->playing = 0;
    pthread_mutex_unlock(&g_mx);
    RET(DS_OK, 1);
}
static void sb_Unlock(void) {
    RET(DS_OK, 5);
}

static const win32hle_shim g_ds_methods[] = {
    {"IDirectSound::QueryInterface", ds_QueryInterface},
    {"IDirectSound::AddRef", hle_com_AddRef},
    {"IDirectSound::Release", ds_Release},
    {"IDirectSound::CreateSoundBuffer", ds_CreateSoundBuffer},
    {"IDirectSound::GetCaps", ds_GetCaps},
    {"IDirectSound::DuplicateSoundBuffer", ds_DuplicateSoundBuffer},
    {"IDirectSound::SetCooperativeLevel", ds_SetCooperativeLevel},
    {"IDirectSound::Compact", ds_ok1},
    {"IDirectSound::GetSpeakerConfig", ds_GetSpeakerConfig},
    {"IDirectSound::SetSpeakerConfig", ds_ok2},
    {"IDirectSound::Initialize", ds_Initialize},
    {0, 0},
};
static float fa(int i) {
    uint32_t v = A32(i);
    float f;
    memcpy(&f, &v, 4);
    return f;
}

/* ---- IDirectSound3DBuffer ---- */
static void ds3db_QueryInterface(void) {
    uint32_t self = A32(0), iid = A32(1), out = A32(2);
    uint32_t d1 = iid ? MEM32(iid) : 0u;
    if (d1 == 0x279AFA85u) {
        uint32_t buf = MEM32(self + 12);
        MEM32(buf + 4)++;
        if (out) MEM32(out) = buf;
        RET(DS_OK, 3);
    }
    if (d1 != 0x279AFA86u && d1 != 0u) {
        if (out) MEM32(out) = 0;
        RET(E_NOINTERFACE, 3);
    }
    hle_com_QueryInterface();
}
static void ds3db_Release(void) {
    uint32_t self = A32(0), n = MEM32(self + 4) ? --MEM32(self + 4) : 0u;
    if (!n) {
        uint32_t buf = MEM32(self + 12);
        hle_com_free(self);
        if (buf && MEM32(buf + 4)) {
            MEM32(buf + 4)--;
            if (!MEM32(buf + 4)) buffer_free(B(buf));
        }
    }
    RET(n, 1);
}
static void ds3db_GetAllParameters(void) {
    dsbuf_t *b = B(A32(0));
    uint32_t p = A32(1);
    if (b && p) {
        memset(hle_ptr(p + 4), 0, 60);
        memcpy(hle_ptr(p + 4), b->pos3d, 12);
        memcpy(hle_ptr(p + 16), b->vel3d, 12);
        MEM32(p + 28) = b->cone_in, MEM32(p + 32) = b->cone_out;
        memcpy(hle_ptr(p + 36), b->ori3d, 12);
        MEM32(p + 48) = (uint32_t)b->cone_vol;
        memcpy(hle_ptr(p + 52), &b->min_dist, 4), memcpy(hle_ptr(p + 56), &b->max_dist, 4);
        MEM32(p + 60) = b->mode3d;
    }
    RET(DS_OK, 2);
}
static void ds3db_GetConeAngles(void) {
    dsbuf_t *b = B(A32(0));
    if (b && A32(1)) MEM32(A32(1)) = b->cone_in;
    if (b && A32(2)) MEM32(A32(2)) = b->cone_out;
    RET(DS_OK, 3);
}
static void ds3db_GetConeOrientation(void) {
    dsbuf_t *b = B(A32(0));
    if (b && A32(1)) memcpy(hle_ptr(A32(1)), b->ori3d, 12);
    RET(DS_OK, 2);
}
static void ds3db_GetConeOutsideVolume(void) {
    dsbuf_t *b = B(A32(0));
    if (b && A32(1)) MEM32(A32(1)) = (uint32_t)b->cone_vol;
    RET(DS_OK, 2);
}
static void ds3db_GetMaxDistance(void) {
    dsbuf_t *b = B(A32(0));
    if (b && A32(1)) memcpy(hle_ptr(A32(1)), &b->max_dist, 4);
    RET(DS_OK, 2);
}
static void ds3db_GetMinDistance(void) {
    dsbuf_t *b = B(A32(0));
    if (b && A32(1)) memcpy(hle_ptr(A32(1)), &b->min_dist, 4);
    RET(DS_OK, 2);
}
static void ds3db_GetMode(void) {
    dsbuf_t *b = B(A32(0));
    if (b && A32(1)) MEM32(A32(1)) = b->mode3d;
    RET(DS_OK, 2);
}
static void ds3db_GetPosition(void) {
    dsbuf_t *b = B(A32(0));
    if (b && A32(1)) memcpy(hle_ptr(A32(1)), b->pos3d, 12);
    RET(DS_OK, 2);
}
static void ds3db_GetVelocity(void) {
    dsbuf_t *b = B(A32(0));
    if (b && A32(1)) memcpy(hle_ptr(A32(1)), b->vel3d, 12);
    RET(DS_OK, 2);
}
static void ds3db_SetAllParameters(void) {
    dsbuf_t *b = B(A32(0));
    uint32_t p = A32(1);
    if (b && p) {
        memcpy(b->pos3d, hle_ptr(p + 4), 12);
        memcpy(b->vel3d, hle_ptr(p + 16), 12);
        b->cone_in = MEM32(p + 28), b->cone_out = MEM32(p + 32);
        memcpy(b->ori3d, hle_ptr(p + 36), 12);
        b->cone_vol = (int32_t)MEM32(p + 48);
        memcpy(&b->min_dist, hle_ptr(p + 52), 4), memcpy(&b->max_dist, hle_ptr(p + 56), 4);
        b->mode3d = MEM32(p + 60);
    }
    RET(DS_OK, 3);
}
static void ds3db_SetConeAngles(void) {
    dsbuf_t *b = B(A32(0));
    if (b) b->cone_in = A32(1), b->cone_out = A32(2);
    RET(DS_OK, 4);
}
static void ds3db_SetConeOrientation(void) {
    dsbuf_t *b = B(A32(0));
    if (b) b->ori3d[0] = fa(1), b->ori3d[1] = fa(2), b->ori3d[2] = fa(3);
    RET(DS_OK, 5);
}
static void ds3db_SetConeOutsideVolume(void) {
    dsbuf_t *b = B(A32(0));
    if (b) b->cone_vol = (int32_t)A32(1);
    RET(DS_OK, 3);
}
static void ds3db_SetMaxDistance(void) {
    dsbuf_t *b = B(A32(0));
    if (b) b->max_dist = fa(1);
    RET(DS_OK, 3);
}
static void ds3db_SetMinDistance(void) {
    dsbuf_t *b = B(A32(0));
    if (b) b->min_dist = fa(1);
    RET(DS_OK, 3);
}
static void ds3db_SetMode(void) {
    dsbuf_t *b = B(A32(0));
    if (b) b->mode3d = A32(1);
    RET(DS_OK, 3);
}
static void ds3db_SetPosition(void) {
    dsbuf_t *b = B(A32(0));
    if (b) b->pos3d[0] = fa(1), b->pos3d[1] = fa(2), b->pos3d[2] = fa(3);
    RET(DS_OK, 5);
}
static void ds3db_SetVelocity(void) {
    dsbuf_t *b = B(A32(0));
    if (b) b->vel3d[0] = fa(1), b->vel3d[1] = fa(2), b->vel3d[2] = fa(3);
    RET(DS_OK, 5);
}

/* ---- IDirectSound3DListener ---- */
static void ds3dl_QueryInterface(void) {
    if (!iid_is(A32(1), 0x279AFA84u)) {
        if (A32(2)) MEM32(A32(2)) = 0;
        RET(E_NOINTERFACE, 3);
    }
    hle_com_QueryInterface();
}
static void ds3dl_Release(void) {
    uint32_t self = A32(0);
    if (MEM32(self + 4) > 1u) MEM32(self + 4)--;
    RET(MEM32(self + 4) - 1u, 1);
}
static void ds3dl_GetAllParameters(void) {
    uint32_t p = A32(1);
    if (p) {
        memset(hle_ptr(p + 4), 0, 60);
        memcpy(hle_ptr(p + 4), g_lis.pos, 12);
        memcpy(hle_ptr(p + 16), g_lis.vel, 12);
        memcpy(hle_ptr(p + 28), g_lis.front, 12);
        memcpy(hle_ptr(p + 40), g_lis.top, 12);
        memcpy(hle_ptr(p + 52), &g_lis.distf, 4);
        memcpy(hle_ptr(p + 56), &g_lis.rolloff, 4);
        memcpy(hle_ptr(p + 60), &g_lis.doppler, 4);
    }
    RET(DS_OK, 2);
}
static void ds3dl_GetDistanceFactor(void) {
    if (A32(1)) memcpy(hle_ptr(A32(1)), &g_lis.distf, 4);
    RET(DS_OK, 2);
}
static void ds3dl_GetDopplerFactor(void) {
    if (A32(1)) memcpy(hle_ptr(A32(1)), &g_lis.doppler, 4);
    RET(DS_OK, 2);
}
static void ds3dl_GetOrientation(void) {
    if (A32(1)) memcpy(hle_ptr(A32(1)), g_lis.front, 12);
    if (A32(2)) memcpy(hle_ptr(A32(2)), g_lis.top, 12);
    RET(DS_OK, 3);
}
static void ds3dl_GetPosition(void) {
    if (A32(1)) memcpy(hle_ptr(A32(1)), g_lis.pos, 12);
    RET(DS_OK, 2);
}
static void ds3dl_GetRolloffFactor(void) {
    if (A32(1)) memcpy(hle_ptr(A32(1)), &g_lis.rolloff, 4);
    RET(DS_OK, 2);
}
static void ds3dl_GetVelocity(void) {
    if (A32(1)) memcpy(hle_ptr(A32(1)), g_lis.vel, 12);
    RET(DS_OK, 2);
}
static void ds3dl_SetAllParameters(void) {
    uint32_t p = A32(1);
    if (p) {
        memcpy(g_lis.pos, hle_ptr(p + 4), 12);
        memcpy(g_lis.vel, hle_ptr(p + 16), 12);
        memcpy(g_lis.front, hle_ptr(p + 28), 12);
        memcpy(g_lis.top, hle_ptr(p + 40), 12);
        memcpy(&g_lis.distf, hle_ptr(p + 52), 4);
        memcpy(&g_lis.rolloff, hle_ptr(p + 56), 4);
        memcpy(&g_lis.doppler, hle_ptr(p + 60), 4);
    }
    RET(DS_OK, 3);
}
static void ds3dl_SetDistanceFactor(void) {
    g_lis.distf = fa(1);
    RET(DS_OK, 3);
}
static void ds3dl_SetDopplerFactor(void) {
    g_lis.doppler = fa(1);
    RET(DS_OK, 3);
}
static void ds3dl_SetOrientation(void) {
    g_lis.front[0] = fa(1), g_lis.front[1] = fa(2), g_lis.front[2] = fa(3);
    g_lis.top[0] = fa(4), g_lis.top[1] = fa(5), g_lis.top[2] = fa(6);
    RET(DS_OK, 8);
}
static void ds3dl_SetPosition(void) {
    g_lis.pos[0] = fa(1), g_lis.pos[1] = fa(2), g_lis.pos[2] = fa(3);
    RET(DS_OK, 5);
}
static void ds3dl_SetRolloffFactor(void) {
    g_lis.rolloff = fa(1);
    RET(DS_OK, 3);
}
static void ds3dl_SetVelocity(void) {
    g_lis.vel[0] = fa(1), g_lis.vel[1] = fa(2), g_lis.vel[2] = fa(3);
    RET(DS_OK, 5);
}

static const win32hle_shim g_ds3db_methods[] = {
    {"IDirectSound3DBuffer::QueryInterface", ds3db_QueryInterface},
    {"IDirectSound3DBuffer::AddRef", hle_com_AddRef},
    {"IDirectSound3DBuffer::Release", ds3db_Release},
    {"IDirectSound3DBuffer::GetAllParameters", ds3db_GetAllParameters},
    {"IDirectSound3DBuffer::GetConeAngles", ds3db_GetConeAngles},
    {"IDirectSound3DBuffer::GetConeOrientation", ds3db_GetConeOrientation},
    {"IDirectSound3DBuffer::GetConeOutsideVolume", ds3db_GetConeOutsideVolume},
    {"IDirectSound3DBuffer::GetMaxDistance", ds3db_GetMaxDistance},
    {"IDirectSound3DBuffer::GetMinDistance", ds3db_GetMinDistance},
    {"IDirectSound3DBuffer::GetMode", ds3db_GetMode},
    {"IDirectSound3DBuffer::GetPosition", ds3db_GetPosition},
    {"IDirectSound3DBuffer::GetVelocity", ds3db_GetVelocity},
    {"IDirectSound3DBuffer::SetAllParameters", ds3db_SetAllParameters},
    {"IDirectSound3DBuffer::SetConeAngles", ds3db_SetConeAngles},
    {"IDirectSound3DBuffer::SetConeOrientation", ds3db_SetConeOrientation},
    {"IDirectSound3DBuffer::SetConeOutsideVolume", ds3db_SetConeOutsideVolume},
    {"IDirectSound3DBuffer::SetMaxDistance", ds3db_SetMaxDistance},
    {"IDirectSound3DBuffer::SetMinDistance", ds3db_SetMinDistance},
    {"IDirectSound3DBuffer::SetMode", ds3db_SetMode},
    {"IDirectSound3DBuffer::SetPosition", ds3db_SetPosition},
    {"IDirectSound3DBuffer::SetVelocity", ds3db_SetVelocity},
    {0, 0},
};
static const win32hle_shim g_ds3dl_methods[] = {
    {"IDirectSound3DListener::QueryInterface", ds3dl_QueryInterface},
    {"IDirectSound3DListener::AddRef", hle_com_AddRef},
    {"IDirectSound3DListener::Release", ds3dl_Release},
    {"IDirectSound3DListener::GetAllParameters", ds3dl_GetAllParameters},
    {"IDirectSound3DListener::GetDistanceFactor", ds3dl_GetDistanceFactor},
    {"IDirectSound3DListener::GetDopplerFactor", ds3dl_GetDopplerFactor},
    {"IDirectSound3DListener::GetOrientation", ds3dl_GetOrientation},
    {"IDirectSound3DListener::GetPosition", ds3dl_GetPosition},
    {"IDirectSound3DListener::GetRolloffFactor", ds3dl_GetRolloffFactor},
    {"IDirectSound3DListener::GetVelocity", ds3dl_GetVelocity},
    {"IDirectSound3DListener::SetAllParameters", ds3dl_SetAllParameters},
    {"IDirectSound3DListener::SetDistanceFactor", ds3dl_SetDistanceFactor},
    {"IDirectSound3DListener::SetDopplerFactor", ds3dl_SetDopplerFactor},
    {"IDirectSound3DListener::SetOrientation", ds3dl_SetOrientation},
    {"IDirectSound3DListener::SetPosition", ds3dl_SetPosition},
    {"IDirectSound3DListener::SetRolloffFactor", ds3dl_SetRolloffFactor},
    {"IDirectSound3DListener::SetVelocity", ds3dl_SetVelocity},
    {"IDirectSound3DListener::CommitDeferredSettings", ds_ok1},
    {0, 0},
};

static const win32hle_shim g_buf_methods[] = {
    {"IDirectSoundBuffer::QueryInterface", sb_QueryInterface},
    {"IDirectSoundBuffer::AddRef", hle_com_AddRef},
    {"IDirectSoundBuffer::Release", sb_Release},
    {"IDirectSoundBuffer::GetCaps", sb_GetCaps},
    {"IDirectSoundBuffer::GetCurrentPosition", sb_GetCurrentPosition},
    {"IDirectSoundBuffer::GetFormat", sb_GetFormat},
    {"IDirectSoundBuffer::GetVolume", sb_GetVolume},
    {"IDirectSoundBuffer::GetPan", sb_GetPan},
    {"IDirectSoundBuffer::GetFrequency", sb_GetFrequency},
    {"IDirectSoundBuffer::GetStatus", sb_GetStatus},
    {"IDirectSoundBuffer::Initialize", sb_Initialize},
    {"IDirectSoundBuffer::Lock", sb_Lock},
    {"IDirectSoundBuffer::Play", sb_Play},
    {"IDirectSoundBuffer::SetCurrentPosition", sb_SetCurrentPosition},
    {"IDirectSoundBuffer::SetFormat", sb_SetFormat},
    {"IDirectSoundBuffer::SetVolume", sb_SetVolume},
    {"IDirectSoundBuffer::SetPan", sb_SetPan},
    {"IDirectSoundBuffer::SetFrequency", sb_SetFrequency},
    {"IDirectSoundBuffer::Stop", sb_Stop},
    {"IDirectSoundBuffer::Unlock", sb_Unlock},
    {"IDirectSoundBuffer::Restore", ds_ok1},
    {0, 0},
};

static void build_vtables(void) {
    if (g_vt_ds) return;
    g_vt_ds = hle_com_vtable(g_ds_methods);
    g_vt_buf = hle_com_vtable(g_buf_methods);
    g_vt_3db = hle_com_vtable(g_ds3db_methods);
    g_vt_lis = hle_com_vtable(g_ds3dl_methods);
}

static uint32_t create_ds(void) {
    build_vtables();
    ensure_device();
    return hle_com_new(g_vt_ds, 8);
}

static void s_DirectSoundCreate(void) {
    if (!A32(1)) RET(DSERR_INVALIDPARAM, 3);
    MEM32(A32(1)) = create_ds();
    RET(DS_OK, 3);
}

/* DSENUMCALLBACKA(lpGuid, lpcstrDescription, lpcstrModule, lpContext) */
static void s_DirectSoundEnumerateA(void) {
    static uint32_t desc, module;
    if (!desc) desc = hle_guest_strdup("Primary Sound Driver"), module = hle_guest_strdup("");
    if (!A32(0)) RET(DSERR_INVALIDPARAM, 2);
    uint32_t args[4] = {0, desc, module, A32(1)};
    hle_call_guest(A32(0), 4, args);
    RET(DS_OK, 2);
}

const win32hle_shim win32hle_dsound[] = {
    {"dsound.dll#1", s_DirectSoundCreate},
    {"DirectSoundCreate", s_DirectSoundCreate},
    {"dsound.dll#2", s_DirectSoundEnumerateA},
    {"DirectSoundEnumerateA", s_DirectSoundEnumerateA},
    {0, 0},
};

static uint32_t com_create(const uint8_t *iid, uint32_t *out) {
    (void)iid;
    *out = create_ds();
    return DS_OK;
}

void hle_dsound_register_com(void) {
    static const uint8_t clsid_ds[16] = {0x46, 0xD9, 0xD4, 0x47, 0xE8, 0x62, 0xCF, 0x11,
                                         0x93, 0xBC, 0x44, 0x45, 0x53, 0x54, 0x00, 0x00};
    hle_com_register_class(clsid_ds, com_create);
}

void sc3k_audio_register(void) {
    win32hle_register_override(win32hle_dsound);
    build_vtables();
    hle_dsound_register_com();
}
