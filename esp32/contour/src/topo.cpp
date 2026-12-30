// Contour renderer and water. Mirrors the web version's shader and its virtual-pipe water,
// rewritten for a CPU: every grid node gets its contour value and line-width scale once a
// frame, then each pixel interpolates them with integer adds and a few table lookups.
#include "topo.h"

#include <math.h>
#include <string.h>

#include "hint.h"

namespace topo {

// ---- look ----
static constexpr float CI = 0.1f;             // height between contour lines (index line every 5th)
static constexpr float OFF = 5 * CI;          // keeps contour values positive (heights go down to -0.1)
static constexpr float LW = 1.25f;             // line weight (the web version's device-pixel ratio)
static constexpr float HATCH_PER = 8.f;       // px between the water's hatch lines
static const uint8_t PAPER[3] = {14, 15, 16}, INK[3] = {232, 233, 232}, WATER[3] = {88, 136, 170};
// ground shading by height: near black in the lows, mid grey on the peaks
static const uint8_t LOW[3] = {6, 7, 8}, HIGH[3] = {118, 120, 120};
static constexpr int ELEV = 32, TINTS = 16;   // colour table: [height 32][water tint 16][line 64]

// ---- water ----
static constexpr float C = 0.22f, D = 0.992f, K = 0.07f;   // K: tilt slope per water cell
static constexpr int SUBSTEPS = 2;    // with cells twice the size this pours about as fast as the web one
static constexpr float WQ_SCALE = 20480.f * 16.f;   // water depth to 12.4 fixed point (0.2 = 4096.0)

// fmaxf and float division are library calls on the ESP32-S3; these stay inline
static inline float pos(float x) { return x > 0.f ? x : 0.f; }
static inline float recip(float x) {            // 1/x for x > 0, good to ~1e-7
    union { float f; uint32_t u; } v{x};
    v.u = 0x7EF311C3u - v.u;
    float r = v.f;
    r = r * (2.f - x * r);
    r = r * (2.f - x * r);
    return r * (2.f - x * r);
}

static float smooth(float a, float b, float x) {
    float t = (x - a) / (b - a);
    t = t < 0 ? 0 : t > 1 ? 1 : t;
    return t * t * (3 - 2 * t);
}
static inline uint16_t be565(int r, int g, int b) {
    uint16_t v = (uint16_t)(((r >> 3) << 11) | ((g >> 2) << 5) | (b >> 3));
    return (uint16_t)((v << 8) | (v >> 8));
}

static uint32_t rng;
static uint32_t hash(int i, int j) {
    uint32_t n = (uint32_t)i * 374761393u + (uint32_t)j * 668265263u + rng * 1442695041u;
    n = (n ^ (n >> 13)) * 1274126177u;
    return n ^ (n >> 16);
}
static float vnoise(float x, float y) {
    int i = (int)floorf(x), j = (int)floorf(y);
    float fx = x - i, fy = y - j, u = fx * fx * (3 - 2 * fx), v = fy * fy * (3 - 2 * fy);
    float a = hash(i, j) / 4294967295.f, b = hash(i + 1, j) / 4294967295.f;
    float c = hash(i, j + 1) / 4294967295.f, d = hash(i + 1, j + 1) / 4294967295.f;
    return a + (b - a) * u + (c - a) * v + (a - b - c + d) * u * v;
}

bool Topo::begin(void *(*alloc)(size_t), uint32_t seed) {
    if (!(h = (float *)alloc(sizeof(float) * N))) return false;
    float **fs[] = {&hc, &w, &s, &fl, &fr, &ft, &fb_};
    for (float **p : fs) if (!(*p = (float *)alloc(sizeof(float) * WN))) return false;
    int32_t **is[] = {&nv, &ng, &nw, &nwg, &nhs};
    for (int32_t **p : is) if (!(*p = (int32_t *)alloc(sizeof(int32_t) * N))) return false;
    wetCell = (uint8_t *)alloc(N);
    colorLUT = (uint16_t *)alloc(sizeof(uint16_t) * ELEV * TINTS * 64);
    tintLUT = (uint16_t *)alloc(sizeof(uint16_t) * 4096);
    ampLUT = (uint16_t *)alloc(sizeof(uint16_t) * 4096);
    mulLUT = (uint16_t *)alloc(sizeof(uint16_t) * 4096);
    if (!wetCell || !colorLUT || !tintLUT || !ampLUT || !mulLUT) return false;

    rng = seed;                                    // terrain: 5 octaves of value noise, like the web one
    float mn = 1e9f, mx = -1e9f;
    for (int j = 0; j < GH; j++)
        for (int i = 0; i < GW; i++) {
            float f = 2.6f / GW, amp = 1, sum = 0;
            for (int o = 0; o < 3; o++) { sum += amp * vnoise(i * f + 17.3f, j * f + 5.1f); f *= 2.03f; amp *= 0.4f; }
            h[j * GW + i] = sum;
            if (sum < mn) mn = sum;
            if (sum > mx) mx = sum;
        }
    for (int k = 0; k < N; k++) h[k] = 0.06f + 0.86f * (h[k] - mn) / (mx - mn);

    for (int d = 0; d < 64; d++) {                 // line strength by distance (1/16 px) to the line
        float x = d / 16.f;
        majorLUT[d] = (uint8_t)(255 * (1 - smooth(1.15f * LW - 0.5f, 1.15f * LW + 0.6f, x)) * 0.95f);
        minorLUT[d] = (uint8_t)(255 * (1 - smooth(0.5f * LW - 0.5f, 0.5f * LW + 0.6f, x)) * 0.42f);
    }
    for (int p = 0; p < 256; p++) {                // hatch line strength by phase
        float f = p / 256.f, hd = (0.5f - fabsf(f - 0.5f)) * HATCH_PER;
        hatchLUT[p] = (uint8_t)(255 * (1 - smooth(0.3f * LW, 0.9f * LW, hd)));
    }
    for (int e = 0; e < ELEV; e++)                  // colour: ground grey by height, tinted toward
        for (int t = 0; t < TINTS; t++)             // water, then the line's ink on top
            for (int a = 0; a < 64; a++) {
                float ee = e / (ELEV - 1.f), tt = t / (TINTS - 1.f) * 0.65f, aa = a / 63.f;
                ee = ee * ee * (3 - 2 * ee) * 0.6f + ee * 0.4f;        // a little more contrast mid-range
                int c[3];
                for (int ch = 0; ch < 3; ch++) {
                    float ground = LOW[ch] + (HIGH[ch] - LOW[ch]) * ee;
                    float base = ground + (WATER[ch] - ground) * tt;
                    c[ch] = (int)(base + (INK[ch] - base) * aa + 0.5f);
                }
                colorLUT[(e * TINTS + t) * 64 + a] = be565(c[0], c[1], c[2]);
            }
    buildLUTs();
    return true;
}

void Topo::buildLUTs() {                           // depth-dependent water look, scaled by the fade
    lutWet = wet;
    for (int q = 0; q < 4096; q++) {
        float wd = q / 20480.f;
        float ws = smooth(0.0008f, 0.003f, wd) * wet, depth = fminf(wd / 0.18f, 1.f);
        tintLUT[q] = (uint16_t)fminf(255.f, ws * (0.3f + 0.35f * depth) / 0.65f * 255.f);
        ampLUT[q] = (uint16_t)(256 * ws * (0.1f + 0.16f * depth));
        mulLUT[q] = (uint16_t)(256 * (1 - 0.68f * ws));
    }
    for (int d = 0; d < 64; d++) {
        float x = d / 16.f;
        shoreLUT[d] = (uint8_t)(255 * (1 - smooth(0.55f * LW, 1.5f * LW, x)) * 0.9f * wet);
    }
}

void Topo::press(int x, int y, bool lower) {
    if (!touching) lowering = lower;
    touching = true;
    px = x; py = y;
}
void Topo::release() { touching = false; }

void Topo::coarse() {                          // terrain under each water cell: its 2x2 nodes' average
    for (int J = 0; J < WH; J++)
        for (int I = 0; I < WW; I++) {
            const float *a = h + (2 * J) * GW + 2 * I;
            hc[J * WW + I] = 0.25f * (a[0] + a[1] + a[GW] + a[GW + 1]);
        }
}

void Topo::toggleWater() {
    water = !water;
    if (!water) return;
    float a = 1e9f, b = -1e9f;
    for (int k = 0; k < N; k++) { a = fminf(a, h[k]); b = fmaxf(b, h[k]); }
    level = (a + b) * 0.5f;                        // fill halfway between the lowest and highest ground
    coarse();
    for (int k = 0; k < WN; k++) { w[k] = pos(level - hc[k]); fl[k] = fr[k] = ft[k] = fb_[k] = 0; }
    bx = ax; by = ay;                              // the way you're holding it now counts as level
    gx = gy = 0;
}

void Topo::tilt(float x, float y) {
    if (!haveAccel) { bx = x; by = y; haveAccel = true; }
    ax = x; ay = y;
}

void Topo::simStep(float tx, float ty) {
    for (int j = 0, k = 0; j < WH; j++) {
        float base = -ty * j;
        for (int i = 0; i < WW; i++, k++) s[k] = hc[k] + w[k] + base - tx * i;
    }
    for (int j = 0, k = 0; j < WH; j++)
        for (int i = 0; i < WW; i++, k++) {
            float wk = w[k];
            if (wk <= 0.f) { fl[k] = fr[k] = ft[k] = fb_[k] = 0.f; continue; }   // dry: nothing flows out
            float sk = s[k];
            float l = i > 0 ? fl[k] * D + C * (sk - s[k - 1]) : 0.f;
            float r = i < WW - 1 ? fr[k] * D + C * (sk - s[k + 1]) : 0.f;
            float t = j > 0 ? ft[k] * D + C * (sk - s[k - WW]) : 0.f;
            float b = j < WH - 1 ? fb_[k] * D + C * (sk - s[k + WW]) : 0.f;
            l = pos(l); r = pos(r); t = pos(t); b = pos(b);
            float tot = l + r + t + b;
            if (tot > wk) { float q = wk * recip(tot); l *= q; r *= q; t *= q; b *= q; }
            fl[k] = l; fr[k] = r; ft[k] = t; fb_[k] = b;
        }
    for (int j = 0, k = 0; j < WH; j++)
        for (int i = 0; i < WW; i++, k++) {
            float v = w[k] - (fl[k] + fr[k] + ft[k] + fb_[k]);
            if (i > 0) v += fr[k - 1];
            if (i < WW - 1) v += fl[k + 1];
            if (j > 0) v += fb_[k - WW];
            if (j < WH - 1) v += ft[k + WW];
            w[k] = v > 0.f ? v : 0.f;
        }
}

void Topo::step() {
    if (touching) {
        // A wide soft brush: raises (or lowers) the ground and smooths it at the same time,
        // so dragging a finger leaves broad, clean slopes rather than lots of little rings.
        const float r = 16.f, amt = 0.009f, inv = 1.f / (0.5f * r * r), smoothing = 0.35f;
        const int R = (int)ceilf(r * 1.6f);
        float sign = lowering ? -1.f : 1.f;
        float cx = (float)px / CELL - 0.5f, cy = (float)py / CELL - 0.5f;
        int i0 = (int)floorf(cx - R), i1 = (int)ceilf(cx + R), j0 = (int)floorf(cy - R), j1 = (int)ceilf(cy + R);
        if (i0 < 0) i0 = 0;
        if (j0 < 0) j0 = 0;
        if (i1 > GW - 1) i1 = GW - 1;
        if (j1 > GH - 1) j1 = GH - 1;
        for (int j = j0; j <= j1; j++)
            for (int i = i0; i <= i1; i++) {
                int k = j * GW + i;
                float dx = i - cx, dy = j - cy, g = expf(-(dx * dx + dy * dy) * inv);
                float l = h[i > 0 ? k - 1 : k], rr = h[i < GW - 1 ? k + 1 : k];
                float u = h[j > 0 ? k - GW : k], d = h[j < GH - 1 ? k + GW : k];
                float v = h[k];
                v += (0.25f * (l + rr + u + d) - v) * smoothing * g;
                v += sign * amt * g;
                h[k] = v < -0.1f ? -0.1f : v > 1.15f ? 1.15f : v;
            }
    }
    float tx = fmaxf(-0.87f, fminf(0.87f, ax - bx)), ty = fmaxf(-0.87f, fminf(0.87f, ay - by));   // ~60 degrees
    gx += (tx - gx) * 0.15f;
    gy += (ty - gy) * 0.15f;
    if (water) {
        coarse();
        for (int n = 0; n < SUBSTEPS; n++) simStep(gx * K, gy * K);
    }
    wet += ((water ? 1.f : 0.f) - wet) * 0.08f;
    if (wet < 0.002f && !water) wet = 0;
}

void Topo::prepare() {
    if (fabsf(wet - lutWet) > 0.004f || (wet == 0 && lutWet != 0)) buildLUTs();
    const float vs = 65536.f / CI;
    for (int k = 0; k < N; k++) nv[k] = (int32_t)((h[k] + OFF) * vs);
    // per node: how fast the value changes per pixel (like the shader's fwidth), kept as its
    // inverse so the renderer can turn "distance in value" into "distance in 1/16 px"
    auto slope = [](const int32_t *a, int i, int j, int k) -> uint32_t {
        int l = i > 0 ? k - 1 : k, r = i < GW - 1 ? k + 1 : k, u = j > 0 ? k - GW : k, d = j < GH - 1 ? k + GW : k;
        int32_t gx = a[r] - a[l], gy = a[d] - a[u];
        uint32_t ax = (uint32_t)(gx < 0 ? -gx : gx), ay = (uint32_t)(gy < 0 ? -gy : gy);
        if (r - l == 2) ax >>= 1;
        if (d - u == 2 * GW) ay >>= 1;
        return (ax + ay) / CELL;
    };
    for (int j = 0, k = 0; j < GH; j++)
        for (int i = 0; i < GW; i++, k++) {
            uint32_t g = slope(nv, i, j, k);
            ng[k] = g < 16 ? 65535 : (int32_t)((1u << 20) / g);
        }
    if (wet <= 0) return;
    // Water depth at each terrain node: the water grid's smooth surface minus the fine
    // terrain, so the shoreline follows the contours. Faded out where the water grid is dry.
    for (int j = 0, k = 0; j < GH; j++) {
        float fy = (j - 0.5f) * 0.5f;
        int J = fy < 0 ? 0 : (int)fy;
        float ty = fy < 0 ? 0.f : fy - J;
        int J1 = J < WH - 1 ? J + 1 : J;
        for (int i = 0; i < GW; i++, k++) {
            float fx = (i - 0.5f) * 0.5f;
            int I = fx < 0 ? 0 : (int)fx;
            float tx = fx < 0 ? 0.f : fx - I;
            int I1 = I < WW - 1 ? I + 1 : I;
            int a = J * WW + I, b = J * WW + I1, c = J1 * WW + I, d = J1 * WW + I1;
            float wa = w[a], wb = w[b], wc = w[c], wd = w[d];
            float su = (hc[a] + wa) + ((hc[b] + wb) - (hc[a] + wa)) * tx;
            float sl = (hc[c] + wc) + ((hc[d] + wd) - (hc[c] + wc)) * tx;
            float surf = su + (sl - su) * ty;
            float wu = wa + (wb - wa) * tx, wl = wc + (wd - wc) * tx, wi = wu + (wl - wu) * ty;
            float fade = wi * (1.f / 0.003f);
            float depth = pos(surf - h[k]) * (fade < 1.f ? fade : 1.f);
            float q = depth * WQ_SCALE;
            nw[k] = q < 65535.f ? (int32_t)q : 65535;
            nhs[k] = (int32_t)((h[k] + depth) * (70.f * 256.f));
        }
    }
    const int32_t th = (int32_t)(0.0004f * WQ_SCALE);
    for (int j = 0, k = 0; j < GH; j++)
        for (int i = 0; i < GW; i++, k++) {
            uint32_t g = slope(nw, i, j, k);
            nwg[k] = (int32_t)((1u << 20) / (g < 3 ? 3 : g));
            int r2 = i < GW - 1 ? 1 : 0, d2 = j < GH - 1 ? GW : 0;
            wetCell[k] = nw[k] > th || nw[k + r2] > th || nw[k + d2] > th || nw[k + r2 + d2] > th;
        }
}

// Pixel (x, y) sits between grid nodes at pixel centres 4i+2: x = 4i+2+t, t = 0..3.
void Topo::renderRows(uint16_t *fb, int y0, int y1) {
    int32_t rv[GW], rg[GW], rw[GW], rwg[GW], rhs[GW];
    const bool anyWet = wet > 0;
    // height 0..1 -> 0..ELEV-1 straight from the contour value
    const int32_t vOff = (int32_t)(OFF * 65536.f / CI);
    const int32_t eMul = (int32_t)((ELEV - 1) * 65536.f * 256.f / (65536.f / CI));
#define ELEV_OF(v) ({ int32_t e_ = (((v) - vOff) >> 8) * eMul >> 16; e_ < 0 ? 0 : e_ > ELEV - 1 ? ELEV - 1 : e_; })
    for (int y = y0; y < y1; y++) {
        int yy = y - CELL / 2, j = yy < 0 ? 0 : yy >> 2, ty = yy < 0 ? 0 : yy & 3;
        if (j >= GH - 1) { j = GH - 1; ty = 0; }
        int j1 = j < GH - 1 ? j + 1 : j;
        const int32_t *a, *b;
#define ROW(dst, src) a = src + j * GW; b = src + j1 * GW; for (int i = 0; i < GW; i++) dst[i] = a[i] + (((b[i] - a[i]) * ty) >> 2);
        ROW(rv, nv) ROW(rg, ng)
        if (anyWet) { ROW(rw, nw) ROW(rwg, nwg) ROW(rhs, nhs) }
#undef ROW
        uint16_t *out = fb + y * W;
        const int hatchY = y * (int)(256 / HATCH_PER);
        const uint8_t *wrow = wetCell + j * GW;
        int x = 0;
        for (int i = -1; i < GW; i++) {
            // segment: pixels from node i to node i+1 (clamped at the edges)
            int ia = i < 0 ? 0 : i, ib = i + 1 < GW ? i + 1 : GW - 1;
            int n = i < 0 ? CELL / 2 : (i == GW - 1 ? CELL / 2 : CELL);
            int32_t v = rv[ia], dv = (rv[ib] - rv[ia]) >> 2;
            int32_t g = rg[ia], dg = (rg[ib] - rg[ia]) >> 2;
            if (i < 0 || i == GW - 1) { dv = 0; dg = 0; }
            bool wetSeg = anyWet && wrow[ia];
            if (!wetSeg) {
                for (int t = 0; t < n; t++, x++, v += dv, g += dg) {
                    uint32_t f = (uint32_t)v & 0xFFFF, dist = f < 32768 ? f : 65536 - f;
                    uint32_t d16 = (dist * (uint32_t)g) >> 16;
                    const uint16_t *row = colorLUT + ELEV_OF(v) * (TINTS * 64);
                    if (d16 > 63) { out[x] = row[0]; continue; }
                    uint32_t idx = (uint32_t)(v + 32768) >> 16;
                    uint32_t q = (idx * 52429u) >> 18;
                    uint32_t al = (idx - q * 5 == 0) ? majorLUT[d16] : minorLUT[d16];
                    out[x] = row[al >> 2];
                }
            } else {
                int32_t wv = rw[ia], dw = (rw[ib] - rw[ia]) >> 2;
                int32_t wg = rwg[ia], dwg = (rwg[ib] - rwg[ia]) >> 2;
                int32_t hs = rhs[ia], dhs = (rhs[ib] - rhs[ia]) >> 2;
                if (i < 0 || i == GW - 1) { dw = dwg = dhs = 0; }
                for (int t = 0; t < n; t++, x++, v += dv, g += dg, wv += dw, wg += dwg, hs += dhs) {
                    uint32_t f = (uint32_t)v & 0xFFFF, dist = f < 32768 ? f : 65536 - f;
                    uint32_t d16 = (dist * (uint32_t)g) >> 16;
                    uint32_t al = 0;
                    if (d16 < 64) {
                        uint32_t idx = (uint32_t)(v + 32768) >> 16, q = (idx * 52429u) >> 18;
                        al = (idx - q * 5 == 0) ? majorLUT[d16] : minorLUT[d16];
                    }
                    int wq = wv < 0 ? 0 : wv >> 4;
                    if (wq > 4095) wq = 4095;
                    al = (al * mulLUT[wq]) >> 8;
                    uint32_t ha = (hatchLUT[(hatchY + hs) & 255] * (uint32_t)ampLUT[wq]) >> 8;
                    if (ha > al) al = ha;
                    int32_t dsh = wv - 41 * 16;                 // distance to the 0.002 shoreline
                    uint32_t ad = (uint32_t)(dsh < 0 ? -dsh : dsh);
                    if (ad < 4096) {
                        uint32_t sd = (ad * (uint32_t)wg) >> 16;
                        if (sd < 64 && shoreLUT[sd] > al) al = shoreLUT[sd];
                    }
                    out[x] = colorLUT[(ELEV_OF(v) * TINTS + (tintLUT[wq] >> 4)) * 64 + (al >> 2)];
                }
            }
        }
        // the hint, until the first touch: dark halo, then ink text
        if (hint > 0.01f && y >= HINT_Y && y < HINT_Y + HINT_H) {
            const uint8_t *hr = HINT_A + (y - HINT_Y) * HINT_W * 2;
            int ha = (int)(hint * 256);
            for (int k = 0; k < HINT_W; k++) {
                int halo = (hr[2 * k] * ha) >> 8, text = (hr[2 * k + 1] * ha * 200) >> 16;
                if (!halo && !text) continue;
                uint16_t p = out[HINT_X + k];
                p = (uint16_t)((p << 8) | (p >> 8));
                int r = (p >> 11) << 3, gg = ((p >> 5) & 63) << 2, bb = (p & 31) << 3;
                r += ((PAPER[0] - r) * halo) >> 8; gg += ((PAPER[1] - gg) * halo) >> 8; bb += ((PAPER[2] - bb) * halo) >> 8;
                r += ((INK[0] - r) * text) >> 8; gg += ((INK[1] - gg) * text) >> 8; bb += ((INK[2] - bb) * text) >> 8;
                out[HINT_X + k] = be565(r, gg, bb);
            }
        }
    }
}

#undef ELEV_OF

}  // namespace topo
