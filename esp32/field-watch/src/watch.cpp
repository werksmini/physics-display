#include "watch.h"

#include <math.h>
#include <string.h>

#include "assets.h"

namespace watch {

static constexpr float CX = 184.f, CY = DIAL_Y + 184.f;    // where the hands turn
static const int LUME_DAY[3] = {226, 228, 206}, LUME_GLOW[3] = {125, 255, 155};

// a hand sprite, repacked so one read gets every channel: A, L, S, B (and G alongside)
struct Sprite {
    int w, h;
    int32_t px, py;          // pivot, 16.16
    uint32_t *texel;         // A | L << 8 | S << 16 | B << 24
    uint8_t *glow;
};
static Sprite hour, minute, second;

static bool pack(Sprite &d, const HandSprite &s, void *(*alloc)(size_t)) {
    d.w = s.w; d.h = s.h;
    d.px = (int32_t)(s.px * 65536.f); d.py = (int32_t)(s.py * 65536.f);
    d.texel = (uint32_t *)alloc(sizeof(uint32_t) * s.w * s.h);
    d.glow = (uint8_t *)alloc(s.w * s.h);
    if (!d.texel || !d.glow) return false;
    for (int i = 0; i < s.w * s.h; i++) {
        d.texel[i] = s.a[i] | (s.l[i] << 8) | (s.s[i] << 16) | ((uint32_t)s.b[i] << 24);
        d.glow[i] = s.g[i];
    }
    return true;
}

bool Face::begin(void *(*alloc)(size_t)) {
    dialDay = (uint16_t *)alloc(sizeof(uint16_t) * DIAL * DIAL);
    dialLume = (uint16_t *)alloc(sizeof(uint16_t) * DIAL * DIAL);
    if (!dialDay || !dialLume) return false;
    memcpy(dialDay, DIAL_DAY, sizeof(uint16_t) * DIAL * DIAL);
    memcpy(dialLume, DIAL_LUME, sizeof(uint16_t) * DIAL * DIAL);
    return pack(::watch::hour, HOUR_HAND, alloc) && pack(::watch::minute, MINUTE_HAND, alloc) &&
           pack(::watch::second, SECOND_HAND, alloc);
}

void Face::clear(uint16_t *fb) { memset(fb, 0, sizeof(uint16_t) * W * H); }

void Face::tilt(float x, float y) {
    gx += (x - gx) * 0.2f;
    gy += (y - gy) * 0.2f;
}

static inline void unpack(uint16_t be, int &r, int &g, int &b) {
    uint16_t v = (uint16_t)((be << 8) | (be >> 8));
    r = (v >> 8) & 0xF8; g = (v >> 3) & 0xFC; b = (v << 3) & 0xF8;
    r |= r >> 5; g |= g >> 6; b |= b >> 5;
}
static inline uint16_t pack565(int r, int g, int b) {
    uint16_t v = (uint16_t)(((r & 0xF8) << 8) | ((g & 0xFC) << 3) | (b >> 3));
    return (uint16_t)((v << 8) | (v >> 8));
}

// Hand colours for this frame. Each hand has two facets meeting along its centre; how
// bright each one is depends on which way the hand points relative to the light (top left).
struct Shade { int l[3], r[3], lume[3]; };
static Shade shadeFor(float deg, bool lumeView, float bright) {
    Shade s;
    float a = deg * (float)M_PI / 180.f, c = cosf(a), sn = sinf(a);
    // facet normals in screen space (x right, y down), tipped toward the viewer
    float nl[3] = {-c * 0.55f, -sn * 0.55f, 0.83f}, nr[3] = {c * 0.55f, sn * 0.55f, 0.83f};
    const float L[3] = {-0.42f, -0.58f, 0.70f};
    auto lit = [&](const float *n) {
        float d = n[0] * L[0] + n[1] * L[1] + n[2] * L[2];
        d = d < 0 ? 0 : d;
        float v = 0.18f + 0.62f * d * d + 0.45f * powf(d, 24.f);   // steel: dim body, sharp highlight
        return v > 1 ? 1.f : v;
    };
    float vl = lit(nl) * bright, vr = lit(nr) * bright;
    const int steel[3] = {232, 234, 238};
    for (int k = 0; k < 3; k++) {
        s.l[k] = lumeView ? 10 : (int)(steel[k] * vl);
        s.r[k] = lumeView ? 10 : (int)(steel[k] * vr);
        s.lume[k] = lumeView ? LUME_GLOW[k] : LUME_DAY[k];
    }
    return s;
}

// pass 0: shadow (darken by the blurred coverage), 1: glow (lume view), 2: the hand itself
static Shade cur;
void Face::drawHand(uint16_t *fb, const Sprite &sp, float deg, int pass, float ox, float oy) {
    float a = deg * (float)M_PI / 180.f, c = cosf(a), s = sinf(a);
    // screen (X, Y) relative to the pivot -> sprite: u = X c + Y s, v = -X s + Y c (+ pivot)
    const float pxf = sp.px / 65536.f, pyf = sp.py / 65536.f;
    float cx = CX + ox, cy = CY + oy;
    // the sprite's rotated corners give the rows to visit
    float ymin = 1e9f, ymax = -1e9f;
    const float cu[4] = {-pxf, sp.w - 1 - pxf, -pxf, sp.w - 1 - pxf}, cv[4] = {-pyf, -pyf, sp.h - 1 - pyf, sp.h - 1 - pyf};
    for (int k = 0; k < 4; k++) {
        float Y = cu[k] * s + cv[k] * c;
        ymin = fminf(ymin, Y); ymax = fmaxf(ymax, Y);
    }
    int y0 = (int)floorf(cy + ymin), y1 = (int)ceilf(cy + ymax);
    if (y0 < 0) y0 = 0;
    if (y1 > H - 1) y1 = H - 1;
    const int32_t du = (int32_t)(c * 65536.f), dv = (int32_t)(-s * 65536.f);
    const int32_t umax = (sp.w - 1) << 16, vmax = (sp.h - 1) << 16;
    for (int y = y0; y <= y1; y++) {
        float Y = y + 0.5f - cy;
        // u(X) = u0 + X c, v(X) = v0 - X s; keep 0 <= u < w-1 and 0 <= v < h-1
        float u0 = Y * s + pxf, v0 = Y * c + pyf;
        float xa = -1e9f, xb = 1e9f;
        auto clip = [&](float base, float slope, float hi) {
            if (fabsf(slope) < 1e-6f) { if (base < 0 || base >= hi) { xa = 1; xb = 0; } return; }
            float t0 = (0 - base) / slope, t1 = (hi - base) / slope;
            if (t0 > t1) { float t = t0; t0 = t1; t1 = t; }
            xa = fmaxf(xa, t0); xb = fminf(xb, t1);
        };
        clip(u0, c, sp.w - 1.001f);
        clip(v0, -s, sp.h - 1.001f);
        if (xa > xb) continue;
        int x0 = (int)ceilf(cx + xa - 0.5f), x1 = (int)floorf(cx + xb - 0.5f);
        if (x0 < 0) x0 = 0;
        if (x1 > W - 1) x1 = W - 1;
        if (x0 > x1) continue;
        float X0 = x0 + 0.5f - cx;
        int32_t u = (int32_t)((u0 + X0 * c) * 65536.f), v = (int32_t)((v0 - X0 * s) * 65536.f);
        uint16_t *out = fb + y * W;
        for (int x = x0; x <= x1; x++, u += du, v += dv) {
            if ((uint32_t)u >= (uint32_t)umax || (uint32_t)v >= (uint32_t)vmax) continue;
            int iu = u >> 16, iv = v >> 16, fu = (u >> 8) & 255, fv = (v >> 8) & 255;
            int k = iv * sp.w + iu;
            int w00 = (256 - fu) * (256 - fv), w10 = fu * (256 - fv), w01 = (256 - fu) * fv, w11 = fu * fv;   // sum 65536
            if (pass == 1) {
                const uint8_t *g = sp.glow + k;
                int gl = (g[0] * w00 + g[1] * w10 + g[sp.w] * w01 + g[sp.w + 1] * w11) >> 16;
                if (gl < 2) continue;
                int r, gg, b;
                unpack(out[x], r, gg, b);
                r += (LUME_GLOW[0] * gl) >> 8; gg += (LUME_GLOW[1] * gl) >> 8; b += (LUME_GLOW[2] * gl) >> 8;
                out[x] = pack565(r > 255 ? 255 : r, gg > 255 ? 255 : gg, b > 255 ? 255 : b);
                continue;
            }
            const uint32_t *t = sp.texel + k;
            uint32_t t00 = t[0], t10 = t[1], t01 = t[sp.w], t11 = t[sp.w + 1];
#define CH(sh) ((int)(((t00 >> sh) & 255) * w00 + ((t10 >> sh) & 255) * w10 + ((t01 >> sh) & 255) * w01 + ((t11 >> sh) & 255) * w11) >> 16)
            if (pass == 0) {
                int sh = CH(24);
                if (sh < 2) continue;
                int r, gg, b;
                unpack(out[x], r, gg, b);
                int keep = 256 - ((sh * 150) >> 8);                 // shadows take up to ~60% of the light
                out[x] = pack565((r * keep) >> 8, (gg * keep) >> 8, (b * keep) >> 8);
                continue;
            }
            int al = CH(0);
            if (al < 2) continue;
            int lu = CH(8), sd = CH(16);
            int r, gg, b;
            unpack(out[x], r, gg, b);
            int hr = cur.l[0] + (((cur.r[0] - cur.l[0]) * sd) >> 8);
            int hg = cur.l[1] + (((cur.r[1] - cur.l[1]) * sd) >> 8);
            int hb = cur.l[2] + (((cur.r[2] - cur.l[2]) * sd) >> 8);
            hr += ((cur.lume[0] - hr) * lu) >> 8; hg += ((cur.lume[1] - hg) * lu) >> 8; hb += ((cur.lume[2] - hb) * lu) >> 8;
            r += ((hr - r) * al) >> 8; gg += ((hg - gg) * al) >> 8; b += ((hb - b) * al) >> 8;
            out[x] = pack565(r, gg, b);
#undef CH
        }
    }
}

void Face::drawCap(uint16_t *fb) {           // the polished pin holding the hands
    const float R = 6.2f;
    for (int y = (int)(CY - R - 1); y <= (int)(CY + R + 1); y++)
        for (int x = (int)(CX - R - 1); x <= (int)(CX + R + 1); x++) {
            float dx = x + 0.5f - CX, dy = y + 0.5f - CY, d = sqrtf(dx * dx + dy * dy);
            float cov = R - d + 0.5f;
            if (cov <= 0) continue;
            cov = cov > 1 ? 1 : cov;
            float hl = expf(-((dx + 2.2f) * (dx + 2.2f) + (dy + 2.4f) * (dy + 2.4f)) / 5.f);
            float v = lume ? 0.04f : 0.30f + 0.25f * (1 - d / R) + 0.6f * hl;
            v = v > 1 ? 1 : v;
            int r, g, b;
            unpack(fb[y * W + x], r, g, b);
            int c = (int)(v * 236);
            r += (int)((c - r) * cov); g += (int)((c - g) * cov); b += (int)((c + 2 - b) * cov);
            fb[y * W + x] = pack565(r, g, b > 255 ? 255 : b);
        }
}

void Face::drawGlare(uint16_t *fb) {          // a soft window reflection on the crystal
    float fx = gx * 40.f, fy = gy * 40.f;
    int ox = (int)(GLARE_M - fx), oy = (int)(GLARE_M - fy);
    ox = ox < 0 ? 0 : ox > 2 * GLARE_M ? 2 * GLARE_M : ox;
    oy = oy < 0 ? 0 : oy > 2 * GLARE_M ? 2 * GLARE_M : oy;
    const int R = DIAL_R;
    for (int y = 0; y < DIAL; y++) {
        int dy = y - DIAL / 2;
        if (dy * dy >= R * R) continue;
        int half = (int)sqrtf((float)(R * R - dy * dy));
        const uint8_t *g = GLARE + (y + oy) * GLARE_N + ox;
        uint16_t *out = fb + (y + DIAL_Y) * W;
        for (int x = DIAL / 2 - half; x < DIAL / 2 + half; x++) {
            int a = g[x];
            if (a == 0) continue;
            int r, gg, b;
            unpack(out[x], r, gg, b);
            r += ((255 - r) * a) >> 8; gg += ((255 - gg) * a) >> 8; b += ((255 - b) * a) >> 8;
            out[x] = pack565(r, gg, b);
        }
    }
}

// The quartz tick: the second hand snaps to the next mark in about 30 ms, overshoots a
// hair and settles, like the real thing.
static float tickEase(float t) {
    if (t > 0.25f) return 1.f;
    return 1.f - expf(-t / 0.012f) * cosf(t * 90.f);
}

void Face::render(uint16_t *fb, const Time &t) {
    memcpy(fb + DIAL_Y * W, lume ? dialLume : dialDay, sizeof(uint16_t) * DIAL * DIAL);
    // the date wheel shows through its window
    const uint16_t *d = (lume ? DATES_LUME : DATES) + (t.day - 1) * DATE_W * DATE_H;
    for (int y = 0; y < DATE_H; y++) memcpy(fb + (DATE_Y + DIAL_Y + y) * W + DATE_X, d + y * DATE_W, 2 * DATE_W);

    float secs = sweep ? t.s + t.frac : (t.s - 1) + tickEase(t.frac);
    float stepped = (float)t.s;                                      // quartz minute hands step with the seconds
    float mins = t.m + (sweep ? t.s + t.frac : stepped) / 60.f;
    float hours = (t.h % 12) + mins / 60.f;
    float aH = hours * 30.f, aM = mins * 6.f, aS = secs * 6.f;

    if (!lume) {                                                    // shadows fall down and right; higher hands cast further
        drawHand(fb, hour, aH, 0, 2.5f, 3.5f);
        drawHand(fb, minute, aM, 0, 3.5f, 5.f);
        drawHand(fb, second, aS, 0, 5.f, 7.f);
    } else {
        drawHand(fb, hour, aH, 1, 0, 0);
        drawHand(fb, minute, aM, 1, 0, 0);
        drawHand(fb, second, aS, 1, 0, 0);
    }
    cur = shadeFor(aH, lume, 0.95f); drawHand(fb, hour, aH, 2, 0, 0);
    cur = shadeFor(aM, lume, 1.0f);  drawHand(fb, minute, aM, 2, 0, 0);
    cur = shadeFor(aS, lume, 1.05f); drawHand(fb, second, aS, 2, 0, 0);
    drawCap(fb);
    if (!lume) drawGlare(fb);
}

}  // namespace watch
