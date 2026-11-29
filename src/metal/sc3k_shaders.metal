#include <metal_stdlib>
using namespace metal;

struct sc3k_decode_params {
    uint2 origin;
    uint2 size;
};

static inline float4 unpack_565(uint v) {
    return float4(float((v >> 11) & 31u) / 31.0f, float((v >> 5) & 63u) / 63.0f, float(v & 31u) / 31.0f, 1.0f);
}

static inline float4 unpack_555(uint v) {
    return float4(float((v >> 10) & 31u) / 31.0f, float((v >> 5) & 31u) / 31.0f, float(v & 31u) / 31.0f, 1.0f);
}

kernel void sc3k_decode_rgb565(texture2d<uint, access::read> src [[texture(0)]],
                               texture2d<float, access::write> dst [[texture(1)]],
                               constant sc3k_decode_params &p [[buffer(0)]], uint2 gid [[thread_position_in_grid]]) {
    if (any(gid >= p.size)) return;
    uint2 xy = p.origin + gid;
    dst.write(unpack_565(src.read(xy).r), xy);
}

kernel void sc3k_decode_rgb555(texture2d<uint, access::read> src [[texture(0)]],
                               texture2d<float, access::write> dst [[texture(1)]],
                               constant sc3k_decode_params &p [[buffer(0)]], uint2 gid [[thread_position_in_grid]]) {
    if (any(gid >= p.size)) return;
    uint2 xy = p.origin + gid;
    dst.write(unpack_555(src.read(xy).r), xy);
}

/* Palette entries are 0xAARRGGBB; DirectDraw peFlags never mean alpha, so output is opaque. */
kernel void sc3k_decode_index8(texture2d<uint, access::read> src [[texture(0)]],
                               texture2d<float, access::write> dst [[texture(1)]],
                               constant sc3k_decode_params &p [[buffer(0)]], constant uint *pal [[buffer(1)]],
                               uint2 gid [[thread_position_in_grid]]) {
    if (any(gid >= p.size)) return;
    uint2 xy = p.origin + gid;
    uint c = pal[src.read(xy).r & 255u];
    dst.write(float4(float((c >> 16) & 255u), float((c >> 8) & 255u), float(c & 255u), 255.0f) / 255.0f, xy);
}

kernel void sc3k_decode_xrgb8888(texture2d<float, access::read> src [[texture(0)]],
                                 texture2d<float, access::write> dst [[texture(1)]],
                                 constant sc3k_decode_params &p [[buffer(0)]], uint2 gid [[thread_position_in_grid]]) {
    if (any(gid >= p.size)) return;
    uint2 xy = p.origin + gid;
    dst.write(float4(src.read(xy).rgb, 1.0f), xy);
}

struct sc3k_vout {
    float4 pos [[position]];
    float2 uv;
};

/* One oversized triangle; the viewport clips it to the letterboxed picture. */
vertex sc3k_vout sc3k_present_vs(uint vid [[vertex_id]]) {
    float2 uv = float2(float((vid << 1) & 2u), float(vid & 2u));
    sc3k_vout o;
    o.pos = float4(uv * float2(2.0f, -2.0f) + float2(-1.0f, 1.0f), 0.0f, 1.0f);
    o.uv = uv;
    return o;
}

struct sc3k_present_params {
    float2 src_size;
    float2 dst_size;
    float sharpness;
    uint mode;
    uint ui_mask;
};

constant uint kModeNearest = 0u;
constant uint kModeLinear = 1u;
constant uint kModeMetalFX = 2u;
constant uint kModeInteger = 4u;

/* Sharp-bilinear: each source texel stays a flat block and only a band of about one destination pixel
 * blends at texel edges, so integer scales come out pixel-exact and fractional scales do not shimmer. */
static inline float2 sharp_uv(float2 uv, float2 src_size, float2 dst_size) {
    float2 aa = min(0.5f * src_size / max(dst_size, float2(1.0f)), float2(0.5f));
    float2 p = uv * src_size - 0.5f;
    float2 fl = floor(p);
    float2 k = clamp((p - fl - (0.5f - aa)) / max(2.0f * aa, float2(1e-4f)), 0.0f, 1.0f);
    return (fl + 0.5f + k) / src_size;
}

static inline float3 sharp_sample(texture2d<float> tex, sampler lin, float2 uv, constant sc3k_present_params &p) {
    return tex.sample(lin, sharp_uv(uv, p.src_size, p.dst_size)).rgb;
}

/* 5-tap contrast-adaptive sharpening; clamping to the neighbourhood min/max makes halos impossible. */
static inline float3 cas(texture2d<float> tex, sampler lin, float2 uv, constant sc3k_present_params &p) {
    float2 d = 1.0f / max(p.dst_size, float2(1.0f));
    float3 c = sharp_sample(tex, lin, uv, p);
    float3 n = sharp_sample(tex, lin, uv + float2(0.0f, -d.y), p);
    float3 s = sharp_sample(tex, lin, uv + float2(0.0f, d.y), p);
    float3 e = sharp_sample(tex, lin, uv + float2(d.x, 0.0f), p);
    float3 w = sharp_sample(tex, lin, uv + float2(-d.x, 0.0f), p);
    float3 mn = min(c, min(min(n, s), min(e, w)));
    float3 mx = max(c, max(max(n, s), max(e, w)));
    float3 amp = sqrt(clamp(min(mn, 1.0f - mx) / max(mx, float3(1e-5f)), 0.0f, 1.0f));
    float3 lobe = clamp(p.sharpness, 0.0f, 1.0f) * 0.45f * amp;
    return clamp(c + lobe * (4.0f * c - (n + s + e + w)), mn, mx);
}

fragment float4 sc3k_present_fs(sc3k_vout in [[stage_in]], constant sc3k_present_params &p [[buffer(0)]],
                                texture2d<float> tex [[texture(0)]], sampler nearest [[sampler(0)]],
                                sampler lin [[sampler(1)]], texture2d<uint> ui_mask [[texture(2)]],
                                texture2d<float> original [[texture(3)]]) {
    if (p.mode == kModeMetalFX && p.ui_mask != 0u) {
        uint2 xy = min(uint2(in.uv * float2(ui_mask.get_width(), ui_mask.get_height())),
                       uint2(ui_mask.get_width() - 1u, ui_mask.get_height() - 1u));
        if (ui_mask.read(xy).r != 0u) return float4(original.sample(nearest, in.uv).rgb, 1.0f);
    }
    if (p.mode == kModeNearest || p.mode == kModeInteger) return float4(tex.sample(nearest, in.uv).rgb, 1.0f);
    if (p.mode == kModeLinear || (p.mode == kModeMetalFX && p.sharpness <= 0.0f))
        return float4(tex.sample(lin, in.uv).rgb, 1.0f);
    if (p.sharpness <= 0.0f) return float4(sharp_sample(tex, lin, in.uv, p), 1.0f);
    return float4(cas(tex, lin, in.uv, p), 1.0f);
}

/* Mirrors sc3k_gpu_glyph_t in sc3k_metal.h (28 bytes, 4-byte aligned). */
struct sc3k_gpu_glyph_t {
    ushort src_x, src_y, src_w, src_h;
    ushort atlas_x, atlas_y, atlas_w, atlas_h;
    uint font_id;
    uint fg_rgba;
    uchar is_aa;
    uchar key_idx;
    ushort flags;
};

struct sc3k_glyph_params {
    float2 dst_size;
    float2 view_origin;
    float2 view_size;
    float2 src_size;
    float sharpness;
};

struct sc3k_glyph_vout {
    float4 pos [[position]];
    float2 texel;
    float4 fg [[flat]];
    float2 tex_per_px [[flat]];
    uint4 bounds [[flat]];
    uint is_aa [[flat]];
    uint key_idx [[flat]];
};

vertex sc3k_glyph_vout sc3k_glyph_vs(uint vid [[vertex_id]], uint iid [[instance_id]],
                                     const device sc3k_gpu_glyph_t *glyphs [[buffer(0)]],
                                     constant sc3k_glyph_params &p [[buffer(1)]]) {
    const float2 corners[6] = {float2(0, 0), float2(1, 0), float2(0, 1), float2(1, 0), float2(1, 1), float2(0, 1)};
    sc3k_gpu_glyph_t g = glyphs[iid];
    float2 c = corners[vid % 6u];
    float2 guest = float2(g.src_x, g.src_y) + c * float2(g.src_w, g.src_h);
    float2 px = p.view_origin + guest / max(p.src_size, float2(1.0f)) * p.view_size;
    float2 ndc = px / max(p.dst_size, float2(1.0f)) * 2.0f - 1.0f;
    float2 dst_wh = float2(g.src_w, g.src_h) / max(p.src_size, float2(1.0f)) * p.view_size;
    sc3k_glyph_vout o;
    o.pos = float4(ndc.x, -ndc.y, 0.0f, 1.0f);
    o.texel = float2(g.atlas_x, g.atlas_y) + c * float2(g.atlas_w, g.atlas_h);
    o.fg = float4(float(g.fg_rgba & 255u), float((g.fg_rgba >> 8) & 255u), float((g.fg_rgba >> 16) & 255u),
                  float(g.fg_rgba >> 24)) /
           255.0f;
    o.tex_per_px = float2(g.atlas_w, g.atlas_h) / max(dst_wh, float2(1e-3f));
    o.bounds = uint4(g.atlas_x, g.atlas_y, uint(g.atlas_x) + max(uint(g.atlas_w), 1u) - 1u,
                     uint(g.atlas_y) + max(uint(g.atlas_h), 1u) - 1u);
    o.is_aa = g.is_aa;
    o.key_idx = g.key_idx;
    return o;
}

/* AA sheets store coverage as palette ramp indices 1 (solid) .. 17 (clear); the key index is always clear. */
static inline float glyph_cov(texture2d<uint> sheet, int ix, int iy, uint4 bounds, uint key_idx, uint is_aa) {
    uint2 xy = uint2(clamp(ix, int(bounds.x), int(bounds.z)), clamp(iy, int(bounds.y), int(bounds.w)));
    uint idx = sheet.read(xy).r;
    if (idx == key_idx) return 0.0f;
    if (is_aa == 0u) return 1.0f;
    return clamp(1.0f - float(idx - 1u) / 16.0f, 0.0f, 1.0f);
}

static inline float4 catmull_rom(float t) {
    float t2 = t * t, t3 = t2 * t;
    return float4(-0.5f * t3 + t2 - 0.5f * t, 1.5f * t3 - 2.5f * t2 + 1.0f, -1.5f * t3 + 2.0f * t2 + 0.5f * t,
                  0.5f * t3 - 0.5f * t2);
}

fragment float4 sc3k_glyph_fs(sc3k_glyph_vout in [[stage_in]], texture2d<uint> sheet [[texture(0)]],
                              constant sc3k_glyph_params &p [[buffer(1)]]) {
    float2 q = in.texel - 0.5f;
    float2 fl = floor(q);
    int ix = int(fl.x), iy = int(fl.y);
    float cov = 0.0f;
    if (in.is_aa != 0u) {
        float4 wx = catmull_rom(q.x - fl.x), wy = catmull_rom(q.y - fl.y);
        for (int j = 0; j < 4; j++) {
            float row = 0.0f;
            for (int i = 0; i < 4; i++)
                row += wx[i] * glyph_cov(sheet, ix + i - 1, iy + j - 1, in.bounds, in.key_idx, in.is_aa);
            cov += wy[j] * row;
        }
        cov = clamp(0.5f + (cov - 0.5f) * (1.2f + clamp(p.sharpness, 0.0f, 1.0f) * 1.8f), 0.0f, 1.0f);
    } else {
        float2 aa = min(0.5f * in.tex_per_px, float2(0.5f));
        float2 k = clamp((q - fl - (0.5f - aa)) / max(2.0f * aa, float2(1e-4f)), 0.0f, 1.0f);
        float c00 = glyph_cov(sheet, ix, iy, in.bounds, in.key_idx, 0u);
        float c10 = glyph_cov(sheet, ix + 1, iy, in.bounds, in.key_idx, 0u);
        float c01 = glyph_cov(sheet, ix, iy + 1, in.bounds, in.key_idx, 0u);
        float c11 = glyph_cov(sheet, ix + 1, iy + 1, in.bounds, in.key_idx, 0u);
        cov = mix(mix(c00, c10, k.x), mix(c01, c11, k.x), k.y);
    }
    return float4(in.fg.rgb, in.fg.a * cov);
}

/* Mirrors VGlyphInst in sc3k_metal.mm (64 bytes). Rects are in drawable pixels: dst is the text quad, vis the
 * glyph's visible guest rect. atlas = pixel + atlas_delta; sheet = guest pixel + sheet_delta inside sheet_rect. */
struct sc3k_vglyph_t {
    float4 dst;
    float4 vis;
    int2 atlas_delta;
    int2 sheet_delta;
    ushort4 sheet_rect;
    uint fg_rgba;
    uint key;
};

struct sc3k_vglyph_vout {
    float4 pos [[position]];
    uint iid [[flat]];
};

static inline sc3k_vglyph_vout vglyph_corner(float4 rect, uint vid, uint iid, constant sc3k_glyph_params &p) {
    const float2 corners[6] = {float2(0, 0), float2(1, 0), float2(0, 1), float2(1, 0), float2(1, 1), float2(0, 1)};
    float2 px = mix(rect.xy, rect.zw, corners[vid % 6u]);
    float2 ndc = px / max(p.dst_size, float2(1.0f)) * 2.0f - 1.0f;
    sc3k_vglyph_vout o;
    o.pos = float4(ndc.x, -ndc.y, 0.0f, 1.0f);
    o.iid = iid;
    return o;
}

vertex sc3k_vglyph_vout sc3k_vglyph_vs(uint vid [[vertex_id]], uint iid [[instance_id]],
                                       const device sc3k_vglyph_t *glyphs [[buffer(0)]],
                                       constant sc3k_glyph_params &p [[buffer(1)]]) {
    return vglyph_corner(glyphs[iid].dst, vid, iid, p);
}

vertex sc3k_vglyph_vout sc3k_vglyph_erase_vs(uint vid [[vertex_id]], uint iid [[instance_id]],
                                             const device sc3k_vglyph_t *glyphs [[buffer(0)]],
                                             constant sc3k_glyph_params &p [[buffer(1)]]) {
    return vglyph_corner(glyphs[iid].vis + float4(-1.0f, -1.0f, 1.0f, 1.0f), vid, iid, p);
}

/* Any non-clear sheet texel changed the guest pixel under it, faint AA ramp entries included. */
static inline bool vglyph_ink(texture2d<uint> sheet, int2 guest, const device sc3k_vglyph_t &g) {
    int2 s = guest + g.sheet_delta;
    if (any(s < int2(g.sheet_rect.xy)) || any(s >= int2(g.sheet_rect.zw))) return false;
    uint idx = sheet.read(uint2(s)).r;
    return idx != g.key && idx != 0u && idx != 16u && idx != 17u;
}

/* Replaces the game's own bitmap ink under a vector glyph with the nearest clean pixel of the same cell, so the
 * scaled bitmap never shows around the sharper outline. Pixels whose footprint holds no ink are left alone. */
fragment float4 sc3k_vglyph_erase_fs(sc3k_vglyph_vout in [[stage_in]], const device sc3k_vglyph_t *glyphs [[buffer(0)]],
                                     constant sc3k_glyph_params &p [[buffer(1)]], texture2d<uint> sheet [[texture(0)]],
                                     texture2d<float> frame [[texture(1)]]) {
    const device sc3k_vglyph_t &g = glyphs[in.iid];
    float2 scale = p.view_size / max(p.src_size, float2(1.0f));
    float2 gp = (in.pos.xy - p.view_origin) / scale;
    float2 half_px = 0.5f / scale;
    int2 lo = int2(floor(gp - half_px)), hi = int2(floor(gp + half_px - 1e-3f));
    hi = min(hi, lo + 2);
    bool dirty = false;
    for (int y = lo.y; y <= hi.y && !dirty; y++)
        for (int x = lo.x; x <= hi.x && !dirty; x++)
            dirty = vglyph_ink(sheet, int2(x, y), g);
    if (!dirty) discard_fragment();
    int2 c = int2(floor(gp));
    int2 lim = int2(frame.get_width(), frame.get_height()) - 1;
    for (int r = 1; r <= 8; r++) {
        const int2 offs[8] = {int2(0, -r), int2(0, r), int2(-r, 0), int2(r, 0),
                              int2(-r, -r), int2(r, -r), int2(-r, r), int2(r, r)};
        for (int k = 0; k < 8; k++) {
            int2 q = c + offs[k], s = q + g.sheet_delta;
            if (any(s < int2(g.sheet_rect.xy)) || any(s >= int2(g.sheet_rect.zw)) || vglyph_ink(sheet, q, g)) continue;
            return float4(frame.read(uint2(clamp(q, int2(0), lim))).rgb, 1.0f);
        }
    }
    int2 above = int2(c.x, int(g.sheet_rect.y) - g.sheet_delta.y - 1);
    return float4(frame.read(uint2(clamp(above, int2(0), lim))).rgb, 1.0f);
}

fragment float4 sc3k_vglyph_fs(sc3k_vglyph_vout in [[stage_in]], const device sc3k_vglyph_t *glyphs [[buffer(0)]],
                               texture2d<float> atlas [[texture(0)]]) {
    const device sc3k_vglyph_t &g = glyphs[in.iid];
    float cov = atlas.read(uint2(int2(floor(in.pos.xy)) + g.atlas_delta)).r;
    float4 fg = float4(float(g.fg_rgba & 255u), float((g.fg_rgba >> 8) & 255u), float((g.fg_rgba >> 16) & 255u),
                       float(g.fg_rgba >> 24)) /
                255.0f;
    return float4(fg.rgb, fg.a * cov);
}
