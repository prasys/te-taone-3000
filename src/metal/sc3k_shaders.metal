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

fragment float4 sc3k_present_fs(sc3k_vout in [[stage_in]], texture2d<float> tex [[texture(0)]],
                                sampler smp [[sampler(0)]]) {
    return float4(tex.sample(smp, in.uv).rgb, 1.0f);
}
