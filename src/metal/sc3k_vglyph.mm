/* Vector re-rasterization of the game's .fbf bitmap fonts. A .fbf sheet carries no face name, so the faces are the
 * system fonts whose fitted glyphs overlap the sheet's ink best. Every glyph is fitted to its own bitmap ink box
 * (centre and width) on a font-wide baseline and cap height, which keeps the game's metrics and layout exact; a
 * glyph no face resembles (icons, the Simoleon sign) stays a bitmap. */
#import <CoreGraphics/CoreGraphics.h>
#import <CoreText/CoreText.h>
#import <Foundation/Foundation.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <vector>

#include "sc3k_vglyph.h"

namespace {

constexpr float kRefSize = 1000.0f;
constexpr float kMinFontMatch = 0.62f;
constexpr float kMinGlyphMatch = 0.5f;
constexpr float kMaxStroke = 0.9f;
constexpr int kMaxCell = 256;
constexpr int kMaxFaces = 3;
constexpr uint8_t kNoFace = 0xFF;
constexpr float kSwitchMargin = 0.05f;
constexpr int kMaxColourPixels = 16;

/* PostScript names shipped with macOS (Supplemental faces included). */
const char *const kFaces[] = {"Arial-BoldMT",
                              "ArialMT",
                              "Helvetica-Bold",
                              "Helvetica",
                              "Verdana-Bold",
                              "Verdana",
                              "Tahoma-Bold",
                              "Tahoma",
                              "TrebuchetMS",
                              "TimesNewRomanPSMT",
                              "Georgia",
                              "ComicSansMS",
                              "ChalkboardSE-Regular",
                              "ArialRoundedMTBold",
                              "Avenir-Medium",
                              "Futura-Medium"};

const char kRefChars[] = "ABCDEGHKMNRSTabcdeghkmnopqrstuy0123456789";

struct Ink {
    int x0 = 0, y0 = 0, x1 = 0, y1 = 0;
    bool empty() const { return x1 <= x0 || y1 <= y0; }
};

struct Fit {
    CGGlyph glyph = 0;
    float k = 1.0f, x_off = 0.0f, y_off = 0.0f;
    bool ok = false;
};

struct Face {
    CTFontRef font = nullptr;
    float em = 0.0f, stroke = 0.0f, cap_v = 0.0f, score = 0.0f;
    char name[64] = {};
    Fit fit[256];
};

float bitmap_cov(uint8_t idx, uint8_t key, bool aa) {
    if (idx == key || idx == 0 || idx == 16 || idx == 17) return 0.0f;
    if (idx > 17) return 1.0f;
    return aa ? 1.0f - (float)(idx - 1) / 15.0f : 1.0f;
}

void release_face(Face *face) {
    if (face->font) CFRelease(face->font);
    face->font = nullptr;
}

} // namespace

struct sc3k_vfont {
    sc3k_glyph_cell_t cells[256];
    std::vector<float> cov; /* per sheet pixel, 0..1 */
    int w = 0, h = 0;
    Ink ink[256];
    bool valid[256] = {};
    float base = 0.0f, cap_b = 0.0f, stem_b = 0.0f;
    std::vector<Face> faces; /* best match first */
    uint8_t pick[256];
    ~sc3k_vfont() {
        for (Face &f : faces)
            release_face(&f);
    }
};

namespace {

float cov_at(const sc3k_vfont &f, int x, int y) {
    return f.cov[(size_t)y * (size_t)f.w + (size_t)x];
}

Ink ink_box(const sc3k_vfont &f, const sc3k_glyph_cell_t &c) {
    Ink b{1 << 20, 1 << 20, -1, -1};
    for (int y = c.t; y < c.b; y++)
        for (int x = c.l; x < c.r; x++)
            if (cov_at(f, x, y) >= 0.5f) {
                b.x0 = std::min(b.x0, x - c.l), b.x1 = std::max(b.x1, x - c.l + 1);
                b.y0 = std::min(b.y0, y - c.t), b.y1 = std::max(b.y1, y - c.t + 1);
            }
    return b.x1 < 0 ? Ink{} : b;
}

bool unichar_of(int ch, UniChar *out) {
    const uint8_t b = (uint8_t)ch;
    CFStringRef s = CFStringCreateWithBytes(nullptr, &b, 1, kCFStringEncodingWindowsLatin1, false);
    if (!s) return false;
    const bool ok = CFStringGetLength(s) == 1;
    if (ok) *out = CFStringGetCharacterAtIndex(s, 0);
    CFRelease(s);
    return ok;
}

CGRect glyph_bounds(CTFontRef font, CGGlyph g) {
    CGRect r;
    CTFontGetBoundingRectsForGlyphs(font, kCTFontOrientationHorizontal, &g, &r, 1);
    return r;
}

int first_inked(const sc3k_vfont &f, const char *chars) {
    for (const char *c = chars; *c; c++)
        if (f.valid[(uint8_t)*c] && !f.ink[(uint8_t)*c].empty()) return (uint8_t)*c;
    return -1;
}

/* Coverage summed across the middle row of a stem glyph: the bitmap's stroke weight in guest pixels. */
float stem_width(const sc3k_vfont &f, int ch) {
    const sc3k_glyph_cell_t &c = f.cells[ch];
    const int y = c.t + (f.ink[ch].y0 + f.ink[ch].y1) / 2;
    float s = 0.0f;
    for (int x = c.l; x < c.r; x++)
        s += cov_at(f, x, y);
    return s;
}

int raster(const sc3k_vfont &f, const Face &face, int ch, float sx, float sy, float phase_x, int pad, uint8_t *out,
           int out_w, int out_h) {
    const Fit &fit = face.fit[ch];
    memset(out, 0, (size_t)out_w * (size_t)out_h);
    if (!fit.ok) return -1;
    CGPathRef path = CTFontCreatePathForGlyph(face.font, fit.glyph, nullptr);
    if (!path) return -1;
    CGContextRef ctx = CGBitmapContextCreate(out, (size_t)out_w, (size_t)out_h, 8, (size_t)out_w, nullptr,
                                             (CGBitmapInfo)kCGImageAlphaOnly);
    if (!ctx) return CGPathRelease(path), -1;
    /* Baseline and cap height land on whole output pixels so horizontal stems stay crisp. */
    const float base_out = std::round((f.base + fit.y_off) * sy);
    const float cap_out = std::max(1.0f, std::round(f.cap_b * sy) - face.stroke * sy);
    const CGAffineTransform t =
        CGAffineTransformMake(sx * fit.k * face.em / kRefSize, 0, 0, cap_out / (face.cap_v * kRefSize),
                              (float)pad + phase_x + sx * fit.x_off, (float)out_h - (float)pad - base_out);
    CGPathRef dev = CGPathCreateCopyByTransformingPath(path, &t);
    CGContextSetShouldAntialias(ctx, true);
    CGContextSetGrayFillColor(ctx, 1.0, 1.0);
    CGContextSetGrayStrokeColor(ctx, 1.0, 1.0);
    CGContextSetLineJoin(ctx, kCGLineJoinRound);
    CGContextSetLineWidth(ctx, face.stroke * sx);
    CGContextAddPath(ctx, dev);
    CGContextDrawPath(ctx, face.stroke > 0.0f ? kCGPathFillStroke : kCGPathFill);
    CGPathRelease(dev);
    CGPathRelease(path);
    CGContextRelease(ctx);
    return 0;
}

/* 1-2-1 blur into a buffer one pixel larger on every side, so a half-pixel offset is not a mismatch. */
std::vector<float> blur(const std::vector<float> &src, int w, int h) {
    std::vector<float> out((size_t)(w + 2) * (size_t)(h + 2), 0.0f);
    static const float k[3] = {0.25f, 0.5f, 0.25f};
    for (int y = 0; y < h; y++)
        for (int x = 0; x < w; x++) {
            const float v = src[(size_t)y * (size_t)w + (size_t)x];
            if (v <= 0.0f) continue;
            for (int j = 0; j < 3; j++)
                for (int i = 0; i < 3; i++)
                    out[(size_t)(y + j) * (size_t)(w + 2) + (size_t)(x + i)] += v * k[i] * k[j];
        }
    return out;
}

/* Soft IoU of the fitted vector glyph against the bitmap at 1:1. */
float glyph_match(const sc3k_vfont &f, const Face &face, int ch) {
    const sc3k_glyph_cell_t &c = f.cells[ch];
    const int w = c.r - c.l, h = c.b - c.t;
    std::vector<uint8_t> buf((size_t)w * (size_t)h);
    if (raster(f, face, ch, 1.0f, 1.0f, 0.0f, 0, buf.data(), w, h) != 0) return 0.0f;
    std::vector<float> a((size_t)w * (size_t)h), b((size_t)w * (size_t)h);
    for (int y = 0; y < h; y++)
        for (int x = 0; x < w; x++) {
            a[(size_t)y * (size_t)w + (size_t)x] = buf[(size_t)y * (size_t)w + (size_t)x] / 255.0f;
            b[(size_t)y * (size_t)w + (size_t)x] = cov_at(f, c.l + x, c.t + y);
        }
    const std::vector<float> ba = blur(a, w, h), bb = blur(b, w, h);
    float inter = 0.0f, uni = 0.0f;
    for (size_t i = 0; i < ba.size(); i++)
        inter += std::min(ba[i], bb[i]), uni += std::max(ba[i], bb[i]);
    return uni > 0.0f ? inter / uni : 0.0f;
}

bool fit_glyph(const sc3k_vfont &f, Face *face, int ch) {
    Fit &fit = face->fit[ch];
    fit = Fit{};
    UniChar u;
    if (!f.valid[ch] || f.ink[ch].empty() || !unichar_of(ch, &u) || u < 0x21) return false;
    if (!CTFontGetGlyphsForCharacters(face->font, &u, &fit.glyph, 1) || !fit.glyph) return false;
    const CGRect r = glyph_bounds(face->font, fit.glyph);
    const float unit = face->em / kRefSize, vw = (float)r.size.width * unit;
    if (vw < 0.05f || r.size.height <= 0.0) return false;
    const Ink &b = f.ink[ch];
    const float bw = (float)(b.x1 - b.x0);
    fit.k = bw <= 2.0f ? 1.0f : std::clamp((bw - face->stroke) / vw, 0.65f, 1.4f);
    fit.x_off = 0.5f * (float)(b.x0 + b.x1) - fit.k * unit * (float)(r.origin.x + 0.5 * r.size.width);
    /* Marks clear of the baseline (dashes, quotes, '=') are centred on the bitmap's; letters keep the baseline. */
    if ((float)b.y1 <= f.base - 2.0f) {
        const float vy = f.base - unit * (float)(r.origin.y + 0.5 * r.size.height);
        fit.y_off = std::clamp(0.5f * (float)(b.y0 + b.y1) - vy, -3.0f, 3.0f);
    }
    fit.ok = true;
    return true;
}

/* em and stroke together make the stroked 'H' as tall as the bitmap's and its stems as wide. */
bool fit_face(const sc3k_vfont &f, Face *face, int cap_ch, int stem_ch) {
    UniChar u[2] = {(UniChar)cap_ch, (UniChar)stem_ch};
    CGGlyph g[2];
    if (!CTFontGetGlyphsForCharacters(face->font, u, g, 2) || !g[0] || !g[1]) return false;
    face->cap_v = (float)glyph_bounds(face->font, g[0]).size.height / kRefSize;
    const float stem_v = (float)glyph_bounds(face->font, g[1]).size.width / kRefSize;
    if (face->cap_v <= 0.0f || stem_v <= 0.0f) return false;
    face->stroke = 0.0f;
    for (int i = 0; i < 2; i++) {
        face->em = (f.cap_b - face->stroke) / face->cap_v;
        face->stroke = std::clamp(f.stem_b - face->em * stem_v, 0.0f, kMaxStroke);
    }
    face->em = (f.cap_b - face->stroke) / face->cap_v;
    return face->em > 0.0f;
}

float score_face(const sc3k_vfont &f, Face *face) {
    float sum = 0.0f;
    int n = 0;
    for (const char *c = kRefChars; *c; c++) {
        const int ch = (uint8_t)*c;
        if (!f.valid[ch] || f.ink[ch].empty()) continue;
        n++;
        if (fit_glyph(f, face, ch)) sum += glyph_match(f, *face, ch);
    }
    return n ? sum / (float)n : 0.0f;
}

/* CTFontCreateWithName substitutes a fallback for a missing face; only exact names compete. */
bool open_face(const char *name, Face *face) {
    CFStringRef n = CFStringCreateWithCString(nullptr, name, kCFStringEncodingUTF8);
    if (!n) return false;
    face->font = CTFontCreateWithName(n, kRefSize, nullptr);
    CFRelease(n);
    CFStringRef got = face->font ? CTFontCopyPostScriptName(face->font) : nullptr;
    char got_name[64] = {};
    if (got) {
        CFStringGetCString(got, got_name, sizeof got_name, kCFStringEncodingUTF8);
        CFRelease(got);
    }
    snprintf(face->name, sizeof face->name, "%s", name);
    return strcmp(got_name, name) == 0;
}

void match_faces(sc3k_vfont *f, int cap_ch, int stem_ch) {
    for (const char *name : kFaces) {
        Face cand;
        if (open_face(name, &cand) && fit_face(*f, &cand, cap_ch, stem_ch)) cand.score = score_face(*f, &cand);
        if (cand.score < kMinFontMatch) {
            release_face(&cand);
            continue;
        }
        f->faces.push_back(cand);
    }
    std::sort(f->faces.begin(), f->faces.end(), [](const Face &a, const Face &b) { return a.score > b.score; });
    while (f->faces.size() > (size_t)kMaxFaces) {
        release_face(&f->faces.back());
        f->faces.pop_back();
    }
    /* A glyph keeps the best face unless a runner-up resembles its bitmap clearly better. */
    for (int ch = 0; ch < 256; ch++) {
        float best = kMinGlyphMatch;
        for (size_t i = 0; i < f->faces.size(); i++) {
            Face &face = f->faces[i];
            const float m = fit_glyph(*f, &face, ch) ? glyph_match(*f, face, ch) : 0.0f;
            const float need = f->pick[ch] == kNoFace ? best : best + kSwitchMargin;
            if (m >= need) best = m, f->pick[ch] = (uint8_t)i;
        }
    }
}

const Face *face_of(const sc3k_vfont_t *f, int ch) {
    if (!f || ch < 0 || ch >= 256 || f->pick[ch] == kNoFace) return nullptr;
    return &f->faces[f->pick[ch]];
}

} // namespace

sc3k_vfont_t *sc3k_vfont_create(const uint8_t *px8, int w, int h, int pitch, uint8_t key_idx, int is_aa,
                                const sc3k_glyph_cell_t *cells256) {
    if (!px8 || !cells256 || w <= 0 || h <= 0 || pitch < w) return nullptr;
    auto *f = new sc3k_vfont;
    f->w = w, f->h = h;
    memcpy(f->cells, cells256, sizeof f->cells);
    memset(f->pick, kNoFace, sizeof f->pick);
    f->cov.resize((size_t)w * (size_t)h);
    int colour = 0;
    for (int y = 0; y < h; y++)
        for (int x = 0; x < w; x++) {
            const uint8_t idx = px8[(size_t)y * (size_t)pitch + (size_t)x];
            colour += idx > 17 && idx != key_idx;
            f->cov[(size_t)y * (size_t)w + (size_t)x] = bitmap_cov(idx, key_idx, is_aa != 0);
        }
    for (int ch = 0; ch < 256; ch++) {
        const sc3k_glyph_cell_t &c = f->cells[ch];
        f->valid[ch] = c.l >= 0 && c.t >= 0 && c.r <= w && c.b <= h && c.r > c.l && c.b > c.t &&
                       c.r - c.l <= kMaxCell && c.b - c.t <= kMaxCell;
        if (f->valid[ch]) f->ink[ch] = ink_box(*f, c);
    }
    const int cap_ch = first_inked(*f, "HEIT"), stem_ch = first_inked(*f, "lI|");
    /* Multicolour sheets (the load/save button faces) carry art, not a single-colour ramp: they stay bitmaps. */
    if (cap_ch < 0 || stem_ch < 0 || colour > kMaxColourPixels) return f;
    f->base = (float)f->ink[cap_ch].y1;
    f->cap_b = (float)(f->ink[cap_ch].y1 - f->ink[cap_ch].y0);
    f->stem_b = stem_width(*f, stem_ch);
    @autoreleasepool {
        match_faces(f, cap_ch, stem_ch);
    }
    return f;
}

void sc3k_vfont_destroy(sc3k_vfont_t *f) {
    delete f;
}

const char *sc3k_vfont_face(const sc3k_vfont_t *f) {
    return f && !f->faces.empty() ? f->faces[0].name : nullptr;
}

float sc3k_vfont_match(const sc3k_vfont_t *f) {
    return f && !f->faces.empty() ? f->faces[0].score : 0.0f;
}

int sc3k_vfont_has(const sc3k_vfont_t *f, int ch) {
    return face_of(f, ch) != nullptr;
}

const sc3k_glyph_cell_t *sc3k_vfont_cell(const sc3k_vfont_t *f, int ch) {
    return f && ch >= 0 && ch < 256 && f->valid[ch] ? &f->cells[ch] : nullptr;
}

void sc3k_vfont_entry_size(const sc3k_vfont_t *f, int ch, float sx, float sy, int pad, int *w, int *h) {
    const sc3k_glyph_cell_t *c = sc3k_vfont_cell(f, ch);
    *w = c ? (int)std::ceil((float)(c->r - c->l) * sx) + 1 + 2 * pad : 0;
    *h = c ? (int)std::ceil((float)(c->b - c->t) * sy) + 2 * pad : 0;
}

int sc3k_vfont_raster(const sc3k_vfont_t *f, int ch, float sx, float sy, float phase_x, int pad, uint8_t *out,
                      int out_w, int out_h) {
    const Face *face = face_of(f, ch);
    if (!face || !out || !(sx > 0.0f) || !(sy > 0.0f) || sx > 16.0f || sy > 16.0f || pad < 0) return -1;
    int w, h;
    sc3k_vfont_entry_size(f, ch, sx, sy, pad, &w, &h);
    if (out_w < w || out_h < h) return -1;
    return raster(*f, *face, ch, sx, sy, std::clamp(phase_x, 0.0f, 1.0f), pad, out, out_w, out_h);
}
