// Adult Swim: simulation and rendering. See pool.h for the overview.
// Ported from physics-display/scenes/adultswim/scene.py (logic) and its fragment shader
// (look). Numbers match the Pi version unless a comment says otherwise.
#include "pool.h"

#include <math.h>
#include <string.h>

#include "caustics.h"
#include "titlecard.h"

namespace pool {

// ------------------------------------------------------------------ small helpers
static inline float clampf(float v, float a, float b) { return v < a ? a : (v > b ? b : v); }
static inline float smooth(float e0, float e1, float x) {
    float t = clampf((x - e0) / (e1 - e0), 0.f, 1.f);
    return t * t * (3.f - 2.f * t);
}
static inline float fractf(float x) { return x - floorf(x); }
static inline float wrapAngle(float a) {          // to [-pi, pi)
    a = fmodf(a + (float)M_PI, 2.f * (float)M_PI);
    if (a < 0) a += 2.f * (float)M_PI;
    return a - (float)M_PI;
}
static inline uint32_t ihash(int32_t x, int32_t y) {
    uint32_t h = (uint32_t)x * 374761393u + (uint32_t)y * 668265263u;
    h = (h ^ (h >> 13)) * 1274126177u;
    return h ^ (h >> 16);
}
static inline float hash01(int32_t x, int32_t y) { return (ihash(x, y) & 0xffff) / 65535.f; }
static inline uint16_t rgb565(float r, float g, float b) {
    int R = (int)(clampf(r, 0, 1) * 31.f + 0.5f), G = (int)(clampf(g, 0, 1) * 63.f + 0.5f),
        B = (int)(clampf(b, 0, 1) * 31.f + 0.5f);
    return (uint16_t)((R << 11) | (G << 5) | B);
}
static inline uint16_t avg565(uint16_t a, uint16_t b) {   // per-channel average, cheaply
    return (uint16_t)(((a & 0xF7DE) >> 1) + ((b & 0xF7DE) >> 1));
}
static inline uint16_t swap16(uint16_t v) { return (uint16_t)((v << 8) | (v >> 8)); }
static inline uint16_t blend565(uint16_t dst, uint16_t src, int a) {   // a: 0..256
    // the classic RGB565 blend: spread the channels apart in 32 bits so they can't
    // carry into each other, then mix with 5-bit alpha
    uint32_t a5 = (uint32_t)(a + 4) >> 3;
    if (a5 > 32) a5 = 32;
    uint32_t fg = (src | ((uint32_t)src << 16)) & 0x07E0F81Fu;
    uint32_t bg = (dst | ((uint32_t)dst << 16)) & 0x07E0F81Fu;
    bg += ((fg - bg) * a5) >> 5;
    bg &= 0x07E0F81Fu;
    return (uint16_t)(bg | (bg >> 16));
}

// a 4x4 ordered dither, so RGB565's 32 levels of blue don't band in the water
static const uint8_t BAYER[16] = {0, 8, 2, 10, 12, 4, 14, 6, 3, 11, 1, 9, 15, 7, 13, 5};

// sine table for the ambient waves
static const int SIN_N = 1024;
static float SIN_T[SIN_N];
static bool sinReady = false;
static inline float tsin(float x) {      // x in radians
    int i = (int)(x * (SIN_N / (2.f * (float)M_PI))) & (SIN_N - 1);
    return SIN_T[i];
}
static inline float tcos(float x) { return tsin(x + (float)M_PI * 0.5f); }

// palettes, as on the Pi
static const uint8_t SKIN[6][3] = {{236, 196, 166}, {208, 160, 120}, {170, 118, 82}, {122, 82, 56}, {226, 178, 150}, {96, 64, 44}};
static const uint8_t SUITS[6][3] = {{28, 40, 86}, {20, 20, 24}, {120, 30, 46}, {24, 104, 110}, {70, 46, 96}, {160, 60, 40}};
static const uint8_t CAPS[5][3] = {{240, 240, 236}, {232, 150, 176}, {150, 196, 228}, {210, 120, 200}, {120, 190, 150}};
static const uint8_t HAIR[5][3] = {{200, 200, 204}, {236, 236, 232}, {90, 60, 40}, {30, 26, 24}, {150, 120, 90}};
static const uint8_t YOU_CAP[3] = {246, 206, 60};
static const uint8_t NOODLES[4][3] = {{240, 90, 150}, {110, 220, 120}, {250, 200, 60}, {90, 170, 240}};
static const float TURN_R = 0.9f;        // tightest turning circle while swimming, metres

static float KERNEL[5][5];

// ------------------------------------------------------------------ setup
bool Pool::begin(void *(*alloc)(size_t), uint32_t seed) {
    rng = seed ? seed : 1;
    if (!sinReady) {
        for (int i = 0; i < SIN_N; i++) SIN_T[i] = sinf(2.f * (float)M_PI * i / SIN_N);
        for (int j = 0; j < 5; j++)
            for (int i = 0; i < 5; i++) {
                float a = -1.6f + 0.8f * i, b = -1.6f + 0.8f * j;
                KERNEL[j][i] = expf(-a * a) * expf(-b * b);
            }
        sinReady = true;
    }
    size_t g = sizeof(float) * GW * GH;
    hgt = (float *)alloc(g); vel = (float *)alloc(g); mask = (float *)alloc(g); sponge = (float *)alloc(g);
    cnx = (int16_t *)alloc(sizeof(int16_t) * GW * GH); cny = (int16_t *)alloc(sizeof(int16_t) * GW * GH);
    cspec = (uint8_t *)alloc(GW * GH);
    water = (uint16_t *)alloc(sizeof(uint16_t) * RW * RH);
    bodyRGB = (uint16_t *)alloc(sizeof(uint16_t) * RW * RH);
    bodyA = (uint8_t *)alloc(RW * RH);
    wallMul = (uint8_t *)alloc(RW * RH); lipMul = (uint8_t *)alloc(RW * RH);
    floorImg = (uint16_t *)alloc(sizeof(uint16_t) * W * H);
    // the deck covers a box in the top-left corner
    float T = s.deck, r = s.deckRadius;
    float reach = sqrtf((T + r) * (T + r) - r * r) - r + 0.05f;   // where the edge meets the screen sides
    deckW = (int)(reach * PXM) + 3;
    deckH = deckW;
    if (deckW > W) deckW = W;
    if (deckH > H) deckH = H;
    deckRGB = (uint16_t *)alloc(sizeof(uint16_t) * deckW * deckH);
    deckA = (uint8_t *)alloc(deckW * deckH);
    if (!hgt || !vel || !mask || !sponge || !cnx || !cny || !cspec || !water || !bodyRGB || !bodyA || !wallMul || !lipMul || !floorImg ||
        !deckRGB || !deckA)
        return false;
    memset(hgt, 0, g); memset(vel, 0, g);
    int wet = 0;
    for (int cy = 0; cy < GH; cy++)
        for (int cx = 0; cx < GW; cx++) {
            float x = (cx + 0.5f) * CELL / PXM, y = (cy + 0.5f) * CELL / PXM;
            if (dist(x, y) > 0) wet++;
            float in = dist(x, y) > 0 ? 1.f : 0.f;
            int border = cx < GW - 1 - cx ? cx : GW - 1 - cx;
            int by = cy < GH - 1 - cy ? cy : GH - 1 - cy;
            if (by < border) border = by;
            float k = clampf(1.f - border / 10.f, 0.f, 1.f);
            mask[cy * GW + cx] = in;
            sponge[cy * GW + cx] = (1.f - 0.10f * k * k) * in;   // ripples fade out at the screen edges
        }
    invWet = wet ? 1.f / wet : 0.f;
    for (int j = 0; j < RH; j++)                              // shading by the wall, worked out once
        for (int i = 0; i < RW; i++) {
            float d = dist((i + 0.5f) * 2.f / PXM, (j + 0.5f) * 2.f / PXM);
            if (d < -0.06f) { wallMul[j * RW + i] = 0; lipMul[j * RW + i] = 0; continue; }   // under the deck
            wallMul[j * RW + i] = (uint8_t)(255.f * (0.80f + 0.20f * smooth(0.f, 0.35f, d)));
            lipMul[j * RW + i] = (uint8_t)(255.f * (1.f - 0.22f * smooth(0.10f, 0.f, d)));
            if (wallMul[j * RW + i] == 0) wallMul[j * RW + i] = 1;
        }
    for (int k = 0; k < 256; k++) {                           // pow(n.h, 900) * 2.5 over the last 1.5%
        float ndh = 1.f - k * (0.015f / 255.f);
        specLUT[k] = (uint8_t)clampf(expf(900.f * logf(ndh)) * 2.5f * s.glints * 100.f, 0.f, 255.f);
    }
    laneX = 1.15f;
    float wy = wallY(laneX);
    laneEnd = (wy > -2.f ? wy : -3.f) + 0.45f;
    buildDeck();
    buildFloor();

    // you, treading water; and one person already floating
    Swimmer *you = add();
    you->you = true;
    you->x = SW * 0.55f; you->y = SH * 0.58f; you->a = -(float)M_PI / 2;
    memcpy(you->skin, SKIN[0], 3); memcpy(you->suit, SUITS[0], 3); memcpy(you->head, YOU_CAP, 3);
    you->cap = true;
    you->pace = 1.f;
    Swimmer *f = add();
    f->x = SW * 0.26f; f->y = SH * 0.80f; f->a = 0.4f;
    f->plan[0] = {T_FLOAT, uniform(30, 50), 0};
    f->plan[1] = {T_LEAVE, 0, 0};
    f->planLen = 2;
    nextTask(*f);
    return true;
}

float Pool::rnd() {                       // xorshift32, 0..1
    rng ^= rng << 13; rng ^= rng >> 17; rng ^= rng << 5;
    return (rng & 0xffffff) / 16777216.f;
}

// ------------------------------------------------------------------ the pool edge
// The Pi's "curved deck": a disc of deck in the top-left corner; the pool wraps around it.
float Pool::dist(float x, float y) const {
    float r = s.deckRadius < 0.02f ? 0.02f : s.deckRadius;
    return hypotf(x + r, y + r) - (s.deck + r);
}
void Pool::grad(float x, float y, float &nx, float &ny) const {
    const float e = 0.01f;
    float a = (dist(x + e, y) - dist(x - e, y)) / (2 * e), b = (dist(x, y + e) - dist(x, y - e)) / (2 * e);
    float n = hypotf(a, b);
    if (n < 1e-6f) n = 1.f;
    nx = a / n; ny = b / n;
}
void Pool::pushTo(float &x, float &y, float want) const {
    for (int i = 0; i < 4; i++) {
        float d = dist(x, y);
        if (fabsf(d - want) < 0.01f) break;
        float nx, ny;
        grad(x, y, nx, ny);
        x += nx * (want - d); y += ny * (want - d);
    }
}
float Pool::wallY(float x) const {
    if (dist(x, -1.f) > 0) return -3.f;
    for (float y = -1.f; y < SH; y += 0.02f)
        if (dist(x, y) > 0) return y;
    return -3.f;
}
bool Pool::offscreen(const Swimmer &w, float m) const { return w.x < -m || w.x > SW + m || w.y > SH + m; }

bool Pool::sidePoint(int side, float &x, float &y) {
    // side: 0 left, 1 right, 2 bottom, -1 any. A point just off screen where there's water.
    int order[4] = {0, 1, 2, 2};
    for (int i = 3; i > 0; i--) { int j = (int)(rnd() * (i + 1)); int t2 = order[i]; order[i] = order[j]; order[j] = t2; }
    for (int pass = 0; pass < 5; pass++) {
        int sd = (pass == 0 && side >= 0) ? side : order[(pass + 3) % 4];
        for (int k = 0; k < 12; k++) {
            if (sd == 0) { float yy = uniform(0.7f, SH - 0.6f); if (inPool(0.3f, yy, 1.f)) { x = -1.4f; y = yy; return true; } }
            else if (sd == 1) { float yy = uniform(0.7f, SH - 0.6f); if (inPool(SW - 0.3f, yy, 1.f)) { x = SW + 1.4f; y = yy; return true; } }
            else { float xx = uniform(0.6f, SW - 0.6f); if (inPool(xx, SH - 0.3f, 1.f)) { x = xx; y = SH + 1.4f; return true; } }
        }
    }
    x = SW * 0.5f; y = SH + 1.4f;
    return false;
}
void Pool::spot(float margin, float &x, float &y) {
    for (int i = 0; i < 30; i++) {
        x = uniform(margin, SW - margin); y = uniform(margin, SH - margin);
        if (inPool(x, y, 0.8f)) return;
    }
    x = SW * 0.6f; y = SH * 0.6f;
}

// ------------------------------------------------------------------ swimmers
Swimmer *Pool::add() {
    for (auto &w : sw)
        if (!w.used) {
            w = Swimmer();
            w.used = true;
            w.id = nextId++;
            w.phase = rnd();
            memcpy(w.skin, SKIN[(int)(rnd() * 6) % 6], 3);
            memcpy(w.suit, SUITS[(int)(rnd() * 6) % 6], 3);
            if (rnd() < 0.55f) { w.cap = true; memcpy(w.head, CAPS[(int)(rnd() * 5) % 5], 3); }
            else { w.cap = false; memcpy(w.head, HAIR[(int)(rnd() * 5) % 5], 3); }
            memcpy(w.noodle, NOODLES[(int)(rnd() * 4) % 4], 3);
            w.pace = uniform(0.85f, 1.1f);
            return &w;
        }
    return nullptr;
}

void Pool::arrive() {
    static const int KINDS[8] = {0, 0, 1, 2, 2, 3, 4, 5};   // laps x2, cross, float x2, noodle, chat, wall
    int kind = KINDS[(int)(rnd() * 8) % 8];
    Swimmer *w = add();
    if (!w) return;
    float sx, sy;
    int n = 0;
    if (kind == 0) {                                          // up the lane to the wall, rest, back
        float x = laneX + (rnd() < 0.5f ? -0.5f : 0.5f);
        sx = x; sy = SH + 1.4f;
        float wy = wallY(x);
        w->plan[n++] = {T_SWIM, x, wy > -2.f ? wy + 0.55f : 0.8f};
        w->plan[n++] = {T_REST, uniform(2, 7), 0};
        w->plan[n++] = {T_SWIM, x + uniform(-0.2f, 0.2f), SH + 1.4f};
    } else {
        int side = (int)(rnd() * 4) % 4;
        if (side == 3) side = 2;
        sidePoint(side, sx, sy);
        float ax, ay;
        if (kind == 1) {                                      // just passing through
            spot(1.2f, ax, ay);
            w->plan[n++] = {T_SWIM, ax, ay};
            float ex, ey;
            sidePoint(sx < 0 ? 1 : (sx > SW ? 0 : (rnd() < 0.5f ? 0 : 1)), ex, ey);
            w->plan[n++] = {T_SWIM, ex, ey};
        } else if (kind == 2) {
            spot(0.9f, ax, ay);
            w->plan[n++] = {T_SWIM, ax, ay};
            w->plan[n++] = {T_FLOAT, uniform(30, 70), 0};
            w->plan[n++] = {T_LEAVE, 0, 0};
        } else if (kind == 3) {
            spot(0.9f, ax, ay);
            w->noodler = true;
            w->plan[n++] = {T_SWIM, ax, ay};
            w->plan[n++] = {T_DRIFT, uniform(35, 80), 0};
            w->plan[n++] = {T_LEAVE, 0, 0};
        } else if (kind == 4) {
            w->plan[n++] = {T_CHAT, uniform(25, 50), 0};
            w->plan[n++] = {T_LEAVE, 0, 0};
        } else {                                              // hang on the wall by the deck
            bool found = false;
            for (int i = 0; i < 20 && !found; i++) {
                spot(0.5f, ax, ay);
                pushTo(ax, ay, 0.45f);
                if (ax > 0.4f && ax < SW - 0.4f && ay > 0.4f && ay < SH - 0.6f && fabsf(dist(ax, ay) - 0.45f) < 0.05f)
                    found = true;
            }
            if (found) {
                w->plan[n++] = {T_SWIM, ax, ay};
                w->plan[n++] = {T_REST, uniform(25, 55), 0};
            } else {
                spot(0.9f, ax, ay);
                w->plan[n++] = {T_SWIM, ax, ay};
                w->plan[n++] = {T_FLOAT, uniform(30, 70), 0};
            }
            w->plan[n++] = {T_LEAVE, 0, 0};
        }
    }
    w->planLen = n;
    w->x = sx; w->y = sy;
    w->a = atan2f(SH * 0.5f - sy, SW * 0.5f - sx);
    nextTask(*w);
}

void Pool::nextTask(Swimmer &w) {
    if (w.planLen == 0) { w.plan[0] = {T_LEAVE, 0, 0}; w.planLen = 1; }
    Step st = w.plan[0];
    for (int i = 1; i < w.planLen; i++) w.plan[i - 1] = w.plan[i];
    w.planLen--;
    w.task = st.task;
    w.timer = st.a;
    w.hasTarget = false;
    switch (st.task) {
        case T_SWIM:
            w.hasTarget = true; w.tx = st.a; w.ty = st.b; w.timer = 0;
            w.mode = w.noodler ? NOODLE : BREAST;
            break;
        case T_REST: w.mode = w.noodler ? NOODLE : TREAD; break;
        case T_FLOAT: w.mode = FLOAT; break;
        case T_DRIFT: w.mode = NOODLE; break;
        case T_CHAT: {                                        // drift over to the nearest person
            Swimmer *friendp = nullptr;
            float best = 1e9f;
            for (auto &o : sw)
                if (o.used && &o != &w && !o.leaving) {
                    float d2 = (o.x - w.x) * (o.x - w.x) + (o.y - w.y) * (o.y - w.y);
                    if (d2 < best) { best = d2; friendp = &o; }
                }
            float fx, fy;
            if (friendp) { fx = friendp->x; fy = friendp->y; } else spot(0.9f, fx, fy);
            w.tx = clampf(fx + uniform(-1.1f, 1.1f), 0.6f, SW - 0.6f);
            w.ty = clampf(fy + uniform(-1.1f, 1.1f), 0.6f, SH - 0.6f);
            w.hasTarget = true;
            w.mode = BREAST;
            for (int i = w.planLen; i > 0; i--) w.plan[i] = w.plan[i - 1];   // then rest there
            w.plan[0] = {T_REST, w.timer, 0};
            w.planLen++;
            w.task = T_SWIM;
            break;
        }
        case T_LEAVE: {
            w.leaving = true;
            float ex, ey;
            sidePoint(-1, ex, ey);
            w.tx = ex; w.ty = ey; w.hasTarget = true;
            w.mode = w.noodler ? NOODLE : BREAST;
            break;
        }
        default: break;
    }
}

void Pool::tap(int x, int y) {
    float mx = clampf(x / PXM, 0.4f, SW - 0.4f), my = clampf(y / PXM, 0.4f, SH - 0.4f);
    if (!inPool(mx, my, 0.45f)) pushTo(mx, my, 0.5f);         // tapped the deck: nearest water instead
    for (auto &w : sw)
        if (w.used && w.you) {
            w.tx = mx; w.ty = my; w.hasTarget = true; w.mode = BREAST;
        }
    poke(mx, my, 0.35f);                                       // a little plip where you tapped
    tapped = true;
}

void Pool::tilt(float ax, float ay) {
    // Tilting the board sloshes the water: a change in tilt nudges a gentle ramp into the
    // surface, which runs off as waves and bounces off the wall.
    if (!tiltInit) { tiltX = ax; tiltY = ay; tiltInit = true; return; }
    float dx = ax - tiltX, dy = ay - tiltY;
    tiltX += dx * 0.25f; tiltY += dy * 0.25f;
    if (fabsf(dx) + fabsf(dy) < 0.02f) return;
    float k = 0.06f * s.ripple;
    for (int cy = 0; cy < GH; cy++)
        for (int cx = 0; cx < GW; cx++) {
            float px = (cx - GW * 0.5f) / GW, py = (cy - GH * 0.5f) / GH;
            vel[cy * GW + cx] -= (dx * px + dy * py) * k * mask[cy * GW + cx];
        }
}

void Pool::step(float dt) {
    t += dt;
    int others = 0;
    for (auto &w : sw) if (w.used && !w.you) others++;
    nextArrival -= dt * s.busy;
    if (nextArrival <= 0) {
        if (others < s.others) arrive();
        nextArrival = uniform(12, 35);
    }
    for (auto &w : sw) if (w.used) move(w, dt);
    separate();
    for (auto &w : sw) if (w.used && w.gone) w.used = false;
    waves(dt);
}

void Pool::move(Swimmer &w, float dt) {
    if (!w.you && !w.hasTarget) {
        w.timer -= dt;
        if (w.timer <= 0) nextTask(w);
    }
    float pace = s.pace * w.pace;
    if (w.hasTarget && (w.mode == BREAST || w.mode == NOODLE)) {
        float dx = w.tx - w.x, dy = w.ty - w.y;
        float d = hypotf(dx, dy);
        float turn = wrapAngle(atan2f(dy, dx) - w.a);
        // steer like a swimmer: keep moving and curve round in an arc
        float cruise = (w.mode == BREAST ? 0.5f : 0.16f) * pace;
        float wmax = cruise / TURN_R;
        float want = clampf(turn * 1.2f, -wmax, wmax);
        w.w += (want - w.w) * fminf(1.f, dt * 2.f);
        w.a += w.w * dt;
        float fx = cosf(w.a), fy = sinf(w.a), v;
        if (w.mode == BREAST) {
            w.phase = fractf(w.phase + dt * pace / 2.3f);
            float ph = w.phase;
            float surge = 0.35f + 1.25f * expf(-fractf(ph - 0.6f) * 3.2f);   // glide after the kick
            v = 0.5f * pace * surge;
            if (ph > 0.05f && ph < 0.3f && t - w.lastSplash > 0.12f) {         // hands sweeping out
                float sx = -fy, sy = fx;
                for (int side = -1; side <= 1; side += 2)
                    poke(w.x + fx * 0.35f + sx * side * 0.4f, w.y + fy * 0.35f + sy * side * 0.4f, 0.5f);
                w.lastSplash = t;
            }
        } else {                                                                // kicking on a noodle
            w.phase = fractf(w.phase + dt * 0.35f);
            v = 0.16f * pace;
            if (t - w.lastSplash > 0.8f) { poke(w.x - fx * 0.5f, w.y - fy * 0.5f, 0.2f); w.lastSplash = t; }
        }
        if (d < 2.2f * TURN_R && fabsf(turn) > 0.8f) v *= 0.45f;   // tighten the arc, don't orbit
        v *= fminf(1.f, d / 0.8f + 0.25f);
        w.speed = v;
        w.x += fx * v * dt; w.y += fy * v * dt;
        poke(w.x + fx * 0.25f, w.y + fy * 0.25f, 0.10f * v);       // soft bow wave
        bool onScreenTarget = w.tx >= 0 && w.tx <= SW && w.ty <= SH;
        bool arrived = d < 0.3f || (w.leaving && offscreen(w, 1.f));
        if (!w.you && offscreen(w, 1.2f) && (w.leaving || (w.task == T_SWIM && !onScreenTarget))) {
            w.gone = true;
        } else if (arrived) {
            w.hasTarget = false; w.speed = 0;
            if (w.you) w.mode = TREAD;
            else if (w.leaving) w.gone = true;
            else nextTask(w);
        }
    } else {
        w.speed = 0;
        w.w *= 0.9f;
        float rate = w.mode == TREAD ? 0.55f : (w.mode == NOODLE ? 0.35f : (w.mode == FLOAT ? 0.18f : 0.5f));
        w.phase = fractf(w.phase + dt * rate);
        float fx = cosf(w.a), fy = sinf(w.a);
        if (w.mode == FLOAT) {                                 // drift slowly, turn lazily
            w.a += sinf(t * 0.05f + (w.id % 7)) * dt * 0.05f;
            w.x += fx * 0.03f * dt; w.y += fy * 0.03f * dt;
            if (t - w.lastSplash > 2.8f) { poke(w.x - fx * 0.9f, w.y - fy * 0.9f, 0.25f); w.lastSplash = t; }
        } else if (w.mode == NOODLE) {
            w.x += sinf(t * 0.07f + (w.id % 5)) * 0.03f * dt;
            w.y += cosf(t * 0.05f + (w.id % 3)) * 0.03f * dt;
            if (t - w.lastSplash > 1.6f) { poke(w.x, w.y, 0.15f); w.lastSplash = t; }
        } else if (t - w.lastSplash > 0.9f) {                 // treading: little sculling ripples
            int side = fmodf(t * 1.1f, 2.f) < 1.f ? 1 : -1;
            poke(w.x - fy * side * 0.45f, w.y + fx * side * 0.45f, 0.22f);
            poke(w.x, w.y, 0.12f);
            w.lastSplash = t;
        }
    }
    keepIn(w);
}

void Pool::keepIn(Swimmer &w) {
    if (dist(w.x, w.y) < 0.32f) pushTo(w.x, w.y, 0.32f);      // stay off the wall
    if (w.y < 0.3f) w.y = 0.3f;
    if (w.you) { w.x = clampf(w.x, 0.3f, SW - 0.3f); if (w.y > SH - 0.3f) w.y = SH - 0.3f; }
}

void Pool::separate() {
    for (int i = 0; i < MAX_SWIMMERS; i++)
        for (int j = i + 1; j < MAX_SWIMMERS; j++) {
            Swimmer &a = sw[i], &b = sw[j];
            if (!a.used || !b.used) continue;
            float dx = b.x - a.x, dy = b.y - a.y, d = hypotf(dx, dy);
            float need = (a.mode == FLOAT || b.mode == FLOAT) ? 1.0f : 0.8f;
            if (d > 1e-6f && d < need) {
                float push = (need - d) * 0.05f;
                a.x -= dx / d * push; a.y -= dy / d * push;
                b.x += dx / d * push; b.y += dy / d * push;
            }
        }
}

// ------------------------------------------------------------------ waves
void Pool::poke(float x, float y, float amount) {
    int cx = (int)(x * PXM / CELL), cy = (int)(y * PXM / CELL);
    if (cx < 2 || cx >= GW - 2 || cy < 2 || cy >= GH - 2) return;
    float k = amount * 0.6f * s.ripple;
    for (int j = 0; j < 5; j++)
        for (int i = 0; i < 5; i++) vel[(cy - 2 + j) * GW + (cx - 2 + i)] -= KERNEL[j][i] * k;
}

void Pool::waves(float dt) {
    // the wave equation on a grid: each cell is pulled toward the average of its neighbours.
    // The wall (masked cells) reflects ripples; the screen edges (sponge) let them go.
    float c = 0.045f * s.rippleSpeed * s.rippleSpeed;
    float damp = expf(-dt * 0.55f * s.rippleFade);
    for (int y = 0; y < GH; y++) {
        const float *up = hgt + (y > 0 ? y - 1 : 0) * GW, *row = hgt + y * GW, *dn = hgt + (y < GH - 1 ? y + 1 : GH - 1) * GW;
        float *v = vel + y * GW;
        const float *sp = sponge + y * GW;
        float l = row[0];
        for (int x = 0; x < GW; x++) {
            float m = row[x], r = row[x < GW - 1 ? x + 1 : GW - 1];
            float lap = up[x] + dn[x] + l + r - 4.f * m;
            v[x] = (v[x] + lap * c) * sp[x] * damp;
            l = m;
        }
    }
    float sum = 0.f, k = waterMean;
    for (int i = 0; i < GW * GH; i++) {
        float h = (hgt[i] + vel[i] - k) * mask[i];             // keep the water level (last step's mean)
        hgt[i] = h;
        sum += h;
    }
    waterMean = sum * invWet;
}

// ------------------------------------------------------------------ bodies (half resolution)
void Pool::headPos(const Swimmer &w, float &hx, float &hy) const {
    float off = w.mode == BREAST ? 0.36f : (w.mode == FLOAT ? 0.40f : 0.f);
    float bob = (w.mode == TREAD || w.mode == NOODLE) ? 0.02f * sinf(w.phase * 4.f * (float)M_PI) : 0.f;
    hx = w.x + cosf(w.a) * off;
    hy = w.y + sinf(w.a) * off + bob;
}

// a soft-edged capsule from (x0,y0) to (x1,y1), radius r, in half-res pixels
void Pool::limb(float x0, float y0, float x1, float y1, float r, const uint8_t *col, float alpha) {
    if (r < 1.f) r = 1.f;
    int bx0 = (int)floorf(fminf(x0, x1) - r - 1), bx1 = (int)ceilf(fmaxf(x0, x1) + r + 1);
    int by0 = (int)floorf(fminf(y0, y1) - r - 1), by1 = (int)ceilf(fmaxf(y0, y1) + r + 1);
    if (bx1 < 0 || by1 < 0 || bx0 >= RW || by0 >= RH) return;
    if (bx0 < 0) bx0 = 0;
    if (by0 < 0) by0 = 0;
    if (bx1 > RW) bx1 = RW;
    if (by1 > RH) by1 = RH;
    float dx = x1 - x0, dy = y1 - y0, L2 = dx * dx + dy * dy;
    float inv = L2 > 1e-6f ? 1.f / L2 : 0.f;
    const float rOut2 = (r + 0.5f) * (r + 0.5f), rIn2 = r > 0.5f ? (r - 0.5f) * (r - 0.5f) : 0.f;
    // tinted by the water above them (and the 4% sky mix) as they're drawn
    const float bkd = 0.55f * s.depth, sky = 0.957f;
    uint16_t c565 = rgb565(col[0] / 255.f * (1.f - bkd + bkd * 0.30f * 1.3f) * sky, col[1] / 255.f * (1.f - bkd + bkd * 0.72f * 1.3f) * sky,
                           col[2] / 255.f * (1.f - bkd + bkd * 0.82f * 1.3f) * sky);
    for (int y = by0; y < by1; y++)
        for (int x = bx0; x < bx1; x++) {
            float px = x + 0.5f - x0, py = y + 0.5f - y0;
            float tt = clampf((px * dx + py * dy) * inv, 0.f, 1.f);
            float ex = px - dx * tt, ey = py - dy * tt;
            float d2 = ex * ex + ey * ey;
            if (d2 >= rOut2) continue;
            float cov = d2 <= rIn2 ? 1.f : clampf(r - sqrtf(d2) + 0.5f, 0.f, 1.f);
            if (cov <= 0) continue;
            int a = (int)(cov * alpha * 255.f);
            int i = y * RW + x;
            // later limbs go over earlier ones, like drawing in order
            int old = bodyA[i];
            bodyRGB[i] = old ? blend565(bodyRGB[i], c565, (a * 256) / 255) : c565;
            int na = old + ((255 - old) * a) / 255;
            bodyA[i] = (uint8_t)(na > a ? na : a);
        }
}

static inline float lerpf(float a, float b, float f) { return a + (b - a) * f; }

void Pool::drawBodies() {
    memset(bodyA, 0, RW * RH);
    const float B = PXM / 2.f;                                  // half-res pixels per metre
    const float ALPHA = 235.f / 255.f;
    // the others first, you on top
    for (int pass = 0; pass < 2; pass++)
        for (auto &w : sw) {
            if (!w.used || w.you != (pass == 1)) continue;
            float fx = cosf(w.a), fy = sinf(w.a), sx = -fy, sy = fx;
            auto PX = [&](float fw, float sd) { return (w.x + fx * fw + sx * sd) * B; };
            auto PY = [&](float fw, float sd) { return (w.y + fy * fw + sy * sd) * B; };
            uint8_t deep[3] = {(uint8_t)(w.skin[0] * 0.7f), (uint8_t)(w.skin[1] * 0.7f), (uint8_t)(w.skin[2] * 0.7f)};
            float ph = w.phase * 2.f * (float)M_PI;
            if (w.mode == BREAST) {
                float f = w.phase, ang, reach;
                if (f < 0.35f) { float k = f / 0.35f; ang = lerpf(0.15f, 1.35f, k); reach = lerpf(0.62f, 0.38f, k); }
                else if (f < 0.55f) { float k = (f - 0.35f) / 0.2f; ang = lerpf(1.35f, 0.1f, k); reach = lerpf(0.38f, 0.62f, k); }
                else { ang = 0.12f; reach = 0.64f; }
                float kick = fmaxf(0.f, sinf(clampf((f - 0.38f) / 0.24f, 0.f, 1.f) * (float)M_PI));
                for (int side = -1; side <= 1; side += 2) {     // legs: frog kick
                    float hx = PX(-0.42f, side * 0.09f), hy = PY(-0.42f, side * 0.09f);
                    float kx = PX(-0.70f + 0.18f * kick, side * (0.12f + 0.30f * kick)), ky = PY(-0.70f + 0.18f * kick, side * (0.12f + 0.30f * kick));
                    float ftx = PX(-1.02f + 0.30f * kick, side * (0.10f + 0.20f * kick)), fty = PY(-1.02f + 0.30f * kick, side * (0.10f + 0.20f * kick));
                    limb(hx, hy, kx, ky, 0.075f * B, deep, ALPHA);
                    limb(kx, ky, ftx, fty, 0.06f * B, deep, ALPHA);
                }
                limb(PX(0.12f, 0), PY(0.12f, 0), PX(-0.42f, 0), PY(-0.42f, 0), 0.17f * B, w.suit, ALPHA);   // torso
                for (int side = -1; side <= 1; side += 2) {
                    float shx = PX(0.12f, side * 0.17f), shy = PY(0.12f, side * 0.17f);
                    float hdx = PX(0.12f + reach * cosf(ang), side * (0.17f + reach * sinf(ang)));
                    float hdy = PY(0.12f + reach * cosf(ang), side * (0.17f + reach * sinf(ang)));
                    float ex = (shx + hdx) / 2 + sx * side * 0.06f * B, ey = (shy + hdy) / 2 + sy * side * 0.06f * B;
                    limb(shx, shy, ex, ey, 0.065f * B, w.skin, ALPHA);
                    limb(ex, ey, hdx, hdy, 0.055f * B, w.skin, ALPHA);
                }
                limb(PX(0.2f, 0), PY(0.2f, 0), PX(0.3f, 0), PY(0.3f, 0), 0.09f * B, w.skin, ALPHA);       // neck
            } else if (w.mode == FLOAT) {                         // on the back, like a star
                for (int side = -1; side <= 1; side += 2)
                    limb(PX(-0.42f, side * 0.09f), PY(-0.42f, side * 0.09f), PX(-1.05f, side * (0.32f + 0.03f * sinf(ph))),
                         PY(-1.05f, side * (0.32f + 0.03f * sinf(ph))), 0.07f * B, deep, ALPHA);
                limb(PX(0.12f, 0), PY(0.12f, 0), PX(-0.42f, 0), PY(-0.42f, 0), 0.17f * B, w.suit, ALPHA);
                for (int side = -1; side <= 1; side += 2) {
                    float sc = 0.05f * sinf(ph * 2 + side);
                    limb(PX(0.12f, side * 0.17f), PY(0.12f, side * 0.17f), PX(0.05f + sc, side * 0.78f), PY(0.05f + sc, side * 0.78f),
                         0.06f * B, w.skin, ALPHA);
                }
                limb(PX(0.2f, 0), PY(0.2f, 0), PX(0.3f, 0), PY(0.3f, 0), 0.09f * B, w.skin, ALPHA);
            } else {                                              // upright: treading / noodle
                float slow = w.mode == NOODLE ? 0.6f : 1.f;
                for (int side = -1; side <= 1; side += 2) {     // eggbeater legs
                    float kx = 0.10f * cosf(ph * 2 + side * 1.4f) * slow, ky = 0.10f * sinf(ph * 2 + side * 1.4f) * slow;
                    limb(PX(-0.05f, side * 0.1f), PY(-0.05f, side * 0.1f), PX(-0.05f + kx, side * (0.32f + ky)),
                         PY(-0.05f + kx, side * (0.32f + ky)), 0.08f * B, deep, ALPHA);
                }
                limb(PX(0, -0.21f), PY(0, -0.21f), PX(0, 0.21f), PY(0, 0.21f), 0.14f * B, w.suit, ALPHA);   // shoulders
                for (int side = -1; side <= 1; side += 2) {
                    float hx, hy;
                    if (w.mode == NOODLE) { hx = PX(0.32f, side * 0.5f); hy = PY(0.32f, side * 0.5f); }
                    else {
                        float sc = sinf(ph * 2 + (side > 0 ? 0.f : (float)M_PI));
                        hx = PX(0.18f + 0.16f * sc, side * (0.5f + 0.08f * sc)); hy = PY(0.18f + 0.16f * sc, side * (0.5f + 0.08f * sc));
                    }
                    limb(PX(0, side * 0.2f), PY(0, side * 0.2f), hx, hy, 0.06f * B, w.skin, ALPHA);
                }
                if (w.mode == NOODLE)
                    limb(PX(0.28f, -0.85f), PY(0.28f, -0.85f), PX(0.28f, 0.85f), PY(0.28f, 0.85f), 0.07f * B, w.noodle, ALPHA);
            }
        }
    for (auto &w : sw) {                                        // heads too, so they cast shadows
        if (!w.used) continue;
        float hx, hy;
        headPos(w, hx, hy);
        limb(hx * B, hy * B, hx * B, hy * B, 0.11f * B, w.skin, ALPHA);
    }
}

void Pool::prepare() {
    // Per simulation cell (4 x 4 screen pixels): the surface slope from the ripples plus the
    // wind waves, the surface normal it gives, and the sun glint. The water renderer then just
    // interpolates these: far cheaper than working them out for every pixel.
    const float amb = s.ambient * 0.004f;
    static const float D1 = 1.f / sqrtf(1.f + 0.35f * 0.35f), D2 = 1.f / sqrtf(0.16f + 1.f), D4 = 1.f / sqrtf(1.f + 0.04f);
    const float wdx[4] = {D1, -0.4f * D2, 0.8f, -D4}, wdy[4] = {0.35f * D1, D2, -0.6f, -0.2f * D4};
    const float wk[4] = {9.f, 13.f, 21.f, 31.f}, ww[4] = {1.7f, 2.1f, 2.9f, 3.7f};
    const float wa[4] = {amb, amb * 0.7f, amb * 0.4f, amb * 0.25f}, wph[4] = {0.f, 1.3f, 2.1f, 0.4f};
    float hx = 0.35f, hy = -0.45f, hz = 0.82f + 1.f, hn = 1.f / sqrtf(hx * hx + hy * hy + hz * hz);
    hx *= hn; hy *= hn; hz *= hn;
    const float cm = CELL / PXM;
    const float rip = 0.30f / 255.f * s.ripple;
    for (int y = 0; y < GH; y++) {
        float py = (y + 0.5f) * cm;
        float ph[4], dph[4];
        for (int k = 0; k < 4; k++) {
            ph[k] = wdy[k] * py * wk[k] + t * ww[k] + wph[k] + wdx[k] * 0.5f * cm * wk[k];
            dph[k] = wdx[k] * cm * wk[k];
        }
        for (int x = 0; x < GW; x++) {
            float l = hgt[y * GW + (x > 0 ? x - 1 : x)], r = hgt[y * GW + (x < GW - 1 ? x + 1 : x)];
            float u = hgt[(y > 0 ? y - 1 : y) * GW + x], d = hgt[(y < GH - 1 ? y + 1 : y) * GW + x];
            float sx = (x > 0 && x < GW - 1) ? (r - l) * 0.5f : (r - l);
            float sy = (y > 0 && y < GH - 1) ? (d - u) * 0.5f : (d - u);
            // the Pi stores slopes as 128 + slope * 600 in a texture and reads them back * 0.30
            float gxv = clampf(sx * 600.f, -128.f, 127.f) * rip, gyv = clampf(sy * 600.f, -128.f, 127.f) * rip;
            for (int k = 0; k < 4; k++) {
                float c = wa[k] * wk[k] * tcos(ph[k]);
                gxv += wdx[k] * c; gyv += wdy[k] * c;
                ph[k] += dph[k];
            }
            float ux = -1.6f * gxv, uy = -1.6f * gyv;
            float u2 = ux * ux + uy * uy;                     // slopes are small: 1/sqrt(1+u2) by series
            float inz = 1.f - u2 * (0.5f - 0.375f * u2);
            float nx = ux * inz, ny = uy * inz;
            int i = y * GW + x;
            cnx[i] = (int16_t)(nx * 1024.f);
            cny[i] = (int16_t)(ny * 1024.f);
            float ndh = nx * hx + ny * hy + inz * hz;
            cspec[i] = ndh > 0.985f ? specLUT[(int)((1.f - ndh) * (255.f / 0.015f))] : 0;
        }
    }
    // this frame's caustics: blend two of the baked frames once, rather than per pixel
    float cf = fmodf(t / CAUSTIC_LOOP_S, 1.f) * CAUSTIC_FRAMES;
    int f0 = (int)cf % CAUSTIC_FRAMES, f1 = (f0 + 1) % CAUSTIC_FRAMES, fw = (int)((cf - floorf(cf)) * 256.f);
    const uint8_t *C0 = CAUSTICS + f0 * CAUSTIC_N * CAUSTIC_N, *C1 = CAUSTICS + f1 * CAUSTIC_N * CAUSTIC_N;
    int caus = (int)(s.caustics * 256.f);
    for (int i = 0; i < CAUSTIC_N * CAUSTIC_N; i++) {
        int c = (C0[i] + (((C1[i] - C0[i]) * fw) >> 8)) * caus >> 8;
        causNow[i] = (uint8_t)(c > 255 ? 255 : c);
    }
    drawBodies();
}

// ------------------------------------------------------------------ the water (half resolution)
void Pool::renderRows(int r0, int r1) {
    // Integer maths on lookup tables, kept short: the ESP32-S3 has no GPU, and this runs for
    // each of the 41,216 half-resolution pixels every frame. Colours that never change
    // (floor tint, body tint) were folded in when the floor and bodies were drawn.
    const float rpm = PXM / 2.f;                               // half-res pixels per metre
    const int OFFS = 64 << 8;                                  // keeps coordinates positive (8.8 fixed)
    const int kFloor2 = (int)(0.22f * s.refraction * PXM * 256.f / 1024.f + 0.5f);   // normal -> full-res 8.8
    const int kCaus = (int)((0.22f * s.refraction + 0.15f) * rpm * 256.f / 1024.f + 0.5f);
    const int kBodyX = (int)(0.012f * RW * s.refraction * 256.f / 1024.f + 0.5f), kBodyY = (int)(0.012f * RH * s.refraction * 256.f / 1024.f + 0.5f);
    const int kShX = (int)(0.01f * RW * 256.f / 1024.f + 0.5f), kShY = (int)(0.01f * RH * 256.f / 1024.f + 0.5f);
    const int shX = (int)(0.38f * rpm * 256.f), shY = (int)(-0.49f * rpm * 256.f);   // sun shadows: down-left
    const uint32_t causScale = (uint32_t)(4096.f * CAUSTIC_N / (CAUSTIC_TILE_M * rpm));   // 8.8 px -> 4.20 texels
    const uint8_t *CN = causNow;

    int rnx[GW], rny[GW];
    int16_t pnx[RW], pny[RW];
    for (int j = r0; j < r1; j++) {
        // normals for this row: cells interpolated 1:3 vertically, then 1:3 horizontally
        int ca = (j - 1) >> 1, cb = ca + 1;
        if (ca < 0) ca = 0;
        if (cb > GH - 1) cb = GH - 1;
        int wa = (j & 1) ? 3 : 1, wb = 4 - wa;
        const int16_t *ax = cnx + ca * GW, *bx = cnx + cb * GW, *ay = cny + ca * GW, *by = cny + cb * GW;
        for (int c = 0; c < GW; c++) { rnx[c] = ax[c] * wa + bx[c] * wb; rny[c] = ay[c] * wa + by[c] * wb; }
        pnx[0] = (int16_t)(rnx[0] >> 2); pny[0] = (int16_t)(rny[0] >> 2);
        for (int c = 0; c < GW; c++) {
            int c1 = c + 1 < GW ? c + 1 : c;
            pnx[2 * c + 1] = (int16_t)((rnx[c] * 3 + rnx[c1]) >> 4);
            pny[2 * c + 1] = (int16_t)((rny[c] * 3 + rny[c1]) >> 4);
            if (2 * c + 2 < RW) {
                pnx[2 * c + 2] = (int16_t)((rnx[c] + rnx[c1] * 3) >> 4);
                pny[2 * c + 2] = (int16_t)((rny[c] + rny[c1] * 3) >> 4);
            }
        }
        const uint8_t *spr = cspec + ((j >> 1) < GH ? (j >> 1) : GH - 1) * GW;
        uint16_t *out = water + j * RW;
        const uint8_t *wm = wallMul + j * RW, *lm = lipMul + j * RW;
        const uint8_t *bay = BAYER + (j & 3) * 4;
        const int jq = (j << 8) + 128;
        const int fyBase = (j << 9) + 256, syBase = jq + shY, byBase = jq;
        for (int i = 0; i < RW; i++) {
            if (!wm[i]) { out[i] = 0; continue; }              // under the deck: drawn at full res later
            const int nx = pnx[i], ny = pny[i];
            const int iq = (i << 8) + 128;

            // the floor, seen through the bent surface (full-res lookup, already tinted)
            int fxp = ((i << 9) + 256 + nx * kFloor2) >> 8, fyp = (fyBase + ny * kFloor2) >> 8;
            if ((unsigned)fxp >= (unsigned)W) fxp = fxp < 0 ? 0 : W - 1;
            if ((unsigned)fyp >= (unsigned)H) fyp = fyp < 0 ? 0 : H - 1;
            const uint32_t fc = floorImg[fyp * W + fxp];

            // swimmers' shadows on the floor
            int sh = 0;
            {
                int sx = (iq + shX + nx * kShX) >> 8, sy = (syBase + ny * kShY) >> 8;
                if ((unsigned)(sx - 1) < (unsigned)(RW - 2) && (unsigned)(sy - 1) < (unsigned)(RH - 2))
                    sh = (bodyA[sy * RW + sx + 1] + bodyA[(sy - 1) * RW + sx]) >> 1;
            }

            // caustic light: lit = (0.62 + 1.15 c (1 - 0.7 sh)) (1 - 0.38 sh), in 1/256ths
            int cu = (int)(((uint32_t)(iq + OFFS + nx * kCaus) * causScale) >> 20) & (CAUSTIC_N - 1);
            int cv = (int)(((uint32_t)(jq + OFFS + ny * kCaus) * causScale) >> 20) & (CAUSTIC_N - 1);
            int cl = CN[cv * CAUSTIC_N + cu];
            int lit = 159 + ((294 * cl * (256 - ((179 * sh) >> 8))) >> 16);
            if (sh) lit = (lit * (256 - ((97 * sh) >> 8))) >> 8;
            // RGB565 -> 8 bits per channel, lit, plus the 4% sky (8, 9, 10)
            int r = ((((fc >> 8) & 0xF8) * lit) >> 8) + 8;
            int g = ((((fc >> 3) & 0xFC) * lit) >> 8) + 9;
            int b = ((((fc << 3) & 0xF8) * lit) >> 8) + 10;

            // swimmers near the surface: bent less, dappled by the light
            int bxp = (iq + nx * kBodyX) >> 8, byp = (byBase + ny * kBodyY) >> 8;
            if ((unsigned)bxp < (unsigned)RW && (unsigned)byp < (unsigned)RH) {
                int bi = byp * RW + bxp, ba = bodyA[bi];
                if (ba) {
                    uint32_t bc = bodyRGB[bi];
                    int dap = 200 + ((141 * cl) >> 8);            // 0.78 + 0.55 * caustic
                    int br = ((((bc >> 8) & 0xF8) * dap) >> 8) + 8, bg = ((((bc >> 3) & 0xFC) * dap) >> 8) + 9,
                        bb = ((((bc << 3) & 0xF8) * dap) >> 8) + 10;
                    r += ((br - r) * ba) >> 8; g += ((bg - g) * ba) >> 8; b += ((bb - b) * ba) >> 8;
                }
            }

            // sun glints; the coping's lip shades the water under it
            int sp = spr[i >> 1];
            if (sp) { int k = (sp * 655) >> 8; r += k; g += (k * 247) >> 8; b += (k * 230) >> 8; }
            int lipm = lm[i];
            if (lipm != 255) { r = (r * lipm) >> 8; g = (g * lipm) >> 8; b = (b * lipm) >> 8; }

            // to RGB565, with a little ordered dither so the blues don't band
            int dz = bay[i & 3];
            r += dz >> 1; g += dz >> 2; b += dz >> 1;
            if (r > 255) r = 255;
            if (g > 255) g = 255;
            if (b > 255) b = 255;
            out[i] = (uint16_t)(((r & 0xF8) << 8) | ((g & 0xFC) << 3) | (b >> 3));
        }
    }
}

// ------------------------------------------------------------------ floor (made once, full res)
// The tiles never move, only the view of them through the moving surface does, so the floor
// is drawn once here (exactly the shader's tiles, grout, lane line and T, and the wall's
// shade) and the water renderer just looks it up at a refracted position.
void Pool::buildFloor() {
    const float ts = s.tile;
    for (int y = 0; y < H; y++)
        for (int x = 0; x < W; x++) {
            float qx = (x + 0.5f) / PXM, qy = (y + 0.5f) / PXM;
            float fx = qx / ts, fy = qy / ts;
            int cx = (int)floorf(fx), cy = (int)floorf(fy);
            float f1 = fx - cx, f2 = fy - cy;
            float grout = smooth(0.f, 0.045f, f1) * smooth(1.f, 0.955f, f1) * smooth(0.f, 0.045f, f2) * smooth(1.f, 0.955f, f2);
            float sh = 0.94f + 0.08f * hash01(cx, cy);
            float r = 0.60f + (0.80f * sh - 0.60f) * grout, g = 0.74f + (0.93f * sh - 0.74f) * grout, b = 0.78f + (0.95f * sh - 0.78f) * grout;
            float lane = smooth(0.13f, 0.11f, fabsf(qx - laneX)) * (qy >= laneEnd ? 1.f : 0.f);
            float tee = smooth(0.13f, 0.11f, fabsf(qy - laneEnd)) * smooth(0.42f, 0.40f, fabsf(qx - laneX));
            float lt = fmaxf(lane, tee);
            r += (0.08f - r) * lt; g += (0.16f - g) * lt; b += (0.36f - b) * lt;
            float d = dist(qx, qy);
            float wall = 0.80f + 0.20f * smooth(0.f, 0.35f, d);   // the wall shades the floor beside it
            // stored already tinted by the water's depth and the 4% sky mix, saving work per pixel
            const float dk = s.depth, sky = 0.957f;
            float tr = (1.f - dk + dk * 0.30f * 1.25f) * sky, tg = (1.f - dk + dk * 0.72f * 1.25f) * sky,
                  tb = (1.f - dk + dk * 0.82f * 1.25f) * sky;
            floorImg[y * W + x] = rgb565(r * wall * tr, g * wall * tg, b * wall * tb);
        }
}

// ------------------------------------------------------------------ deck (made once, full res)
void Pool::buildDeck() {
    const float T = s.deck, r = s.deckRadius;
    for (int y = 0; y < deckH; y++)
        for (int x = 0; x < deckW; x++) {
            // 4 samples per pixel for a smooth edge
            float cov = 0;
            float cr = 0, cg = 0, cb = 0;
            for (int sy = 0; sy < 2; sy++)
                for (int sx = 0; sx < 2; sx++) {
                    float pxs = x + 0.25f + 0.5f * sx, pys = y + 0.25f + 0.5f * sy;
                    float px = pxs / PXM, py = pys / PXM;
                    float d = dist(px, py);
                    if (d >= 0) continue;
                    cov += 0.25f;
                    float c = -d, R, G, Bc;
                    float relx = px + r, rely = py + r;
                    float along = atan2f(rely, relx) * (T + r);      // arc length around the deck
                    if (c < 0.30f) {                                  // stone bullnose coping
                        float k = c / 0.30f;
                        float q = 1.f - k * 1.6f;
                        float round = sqrtf(fmaxf(0.f, 1.f - q * q));
                        float base = (0.80f + 0.22f * round) * (0.95f + 0.06f * hash01((int)floorf(px * 60), (int)floorf(py * 60)));
                        R = 0.86f * base; G = 0.83f * base; Bc = 0.77f * base;
                        float joint = fabsf(fractf(along / 0.6f) - 0.5f) * 0.6f;
                        float jm = 1.f - 0.18f * (1.f - smooth(0.f, 0.012f, joint));
                        float em = 1.f - 0.25f * smooth(0.85f, 1.f, k);
                        R *= jm * em; G *= jm * em; Bc *= jm * em;
                    } else {                                           // concrete
                        float n = 0.92f + 0.10f * hash01((int)(pxs / 2), (int)(pys / 2)) + 0.05f * hash01((int)floorf(px * 3), (int)floorf(py * 3) + 99);
                        n *= 0.96f + 0.04f * sinf(px * 1.3f + py * 0.7f);
                        R = 0.80f * n; G = 0.76f * n; Bc = 0.69f * n;
                    }
                    cr += R * 0.88f * 0.25f; cg += G * 0.88f * 0.25f; cb += Bc * 0.88f * 0.25f;
                }
            int i = y * deckW + x;
            deckA[i] = (uint8_t)(cov * 255.f + 0.5f);
            if (cov > 0) {
                float dz = (BAYER[(y & 3) * 4 + (x & 3)] - 7.5f) * (1.f / 16.f);
                deckRGB[i] = rgb565(cr / cov + dz / 31.f, cg / cov + dz / 63.f, cb / cov + dz / 31.f);
            } else deckRGB[i] = 0;
        }
}

// ------------------------------------------------------------------ upscale + deck (full res)
void Pool::composeRows(uint16_t *fb, int y0, int y1) {
    // Upscale 2x with smooth (bilinear-style) in-betweens, lay the deck on top, and write the
    // pixels byte-swapped (big-endian), the way the panel takes them. y0 and y1 must be even.
    for (int y = y0; y < y1; y += 2) {
        int r = y >> 1;
        const uint16_t *h0 = water + r * RW;
        const uint16_t *h1 = water + (r + 1 < RH ? r + 1 : r) * RW;
        uint16_t *oe = fb + y * W, *oo = oe + W;
        uint16_t a = h0[0], c = h1[0];
        for (int i = 0; i < RW; i++) {
            uint16_t b = h0[i + 1 < RW ? i + 1 : i], d = h1[i + 1 < RW ? i + 1 : i];
            uint16_t ab = avg565(a, b), ac = avg565(a, c), bd = avg565(b, d);
            oe[2 * i] = a;
            oe[2 * i + 1] = ab;
            oo[2 * i] = ac;
            oo[2 * i + 1] = avg565(ac, bd);
            a = b; c = d;
        }
        for (int k = 0; k < 2; k++) {
            int yy = y + k;
            uint16_t *o = fb + yy * W;
            if (yy < deckH) {                                   // the deck, crisp, over the water
                const uint16_t *dr = deckRGB + yy * deckW;
                const uint8_t *da = deckA + yy * deckW;
                for (int x = 0; x < deckW; x++) {
                    int al = da[x];
                    if (al == 255) o[x] = dr[x];
                    else if (al) o[x] = blend565(o[x], dr[x], al + 1);
                }
            }
            uint32_t *o32 = (uint32_t *)o;                     // byte-swap two pixels at a time
            for (int x = 0; x < W / 2; x++) {
                uint32_t v = o32[x];
                o32[x] = ((v & 0x00FF00FFu) << 8) | ((v >> 8) & 0x00FF00FFu);
            }
        }
    }
}

// ------------------------------------------------------------------ overlays (full res, crisp)
static void disc(uint16_t *fb, float cx, float cy, float r, const uint8_t *col, float alpha) {
    // an anti-aliased filled circle, blended into the (byte-swapped) frame
    int x0 = (int)floorf(cx - r - 1), x1 = (int)ceilf(cx + r + 1), y0 = (int)floorf(cy - r - 1), y1 = (int)ceilf(cy + r + 1);
    if (x0 < 0) x0 = 0;
    if (y0 < 0) y0 = 0;
    if (x1 > W) x1 = W;
    if (y1 > H) y1 = H;
    uint16_t c = rgb565(col[0] / 255.f, col[1] / 255.f, col[2] / 255.f);
    for (int y = y0; y < y1; y++)
        for (int x = x0; x < x1; x++) {
            float dx = x + 0.5f - cx, dy = y + 0.5f - cy;
            float cov = clampf(r - sqrtf(dx * dx + dy * dy) + 0.5f, 0.f, 1.f) * alpha;
            if (cov <= 0) continue;
            uint16_t &p = fb[y * W + x];
            p = swap16(blend565(swap16(p), c, (int)(cov * 256)));
        }
}
static void ring(uint16_t *fb, float cx, float cy, float r, float width, const uint8_t *col, float alpha) {
    int x0 = (int)floorf(cx - r - width - 1), x1 = (int)ceilf(cx + r + width + 1);
    int y0 = (int)floorf(cy - r - width - 1), y1 = (int)ceilf(cy + r + width + 1);
    if (x0 < 0) x0 = 0;
    if (y0 < 0) y0 = 0;
    if (x1 > W) x1 = W;
    if (y1 > H) y1 = H;
    uint16_t c = rgb565(col[0] / 255.f, col[1] / 255.f, col[2] / 255.f);
    for (int y = y0; y < y1; y++)
        for (int x = x0; x < x1; x++) {
            float dx = x + 0.5f - cx, dy = y + 0.5f - cy;
            float cov = clampf(width * 0.5f - fabsf(sqrtf(dx * dx + dy * dy) - r) + 0.5f, 0.f, 1.f) * alpha;
            if (cov <= 0) continue;
            uint16_t &p = fb[y * W + x];
            p = swap16(blend565(swap16(p), c, (int)(cov * 256)));
        }
}
static void image(uint16_t *fb, const uint16_t *rgb, const uint8_t *alpha, int w, int h, int x0, int y0, float fade) {
    for (int y = 0; y < h; y++) {
        int sy = y0 + y;
        if (sy < 0 || sy >= H) continue;
        for (int x = 0; x < w; x++) {
            int sx = x0 + x;
            if (sx < 0 || sx >= W) continue;
            int a = (int)(alpha[y * w + x] * fade);
            if (!a) continue;
            uint16_t &p = fb[sy * W + sx];
            p = swap16(blend565(swap16(p), rgb[y * w + x], a + 1));
        }
    }
}

void Pool::overlay(uint16_t *fb) {
    static const uint8_t WHITE[3] = {255, 255, 255};
    const float r1 = 0.115f * PXM;
    for (auto &w : sw) {                                        // heads, above the water
        if (!w.used) continue;
        float hx, hy;
        headPos(w, hx, hy);
        float cx = hx * PXM, cy = hy * PXM;
        if (cx < -30 || cx > W + 30 || cy < -30 || cy > H + 30) continue;
        // the Pi draws heads facing one of 16 directions; here it's exact
        float fx = cosf(w.a), fy = sinf(w.a);
        disc(fb, cx, cy, r1 * 1.6f, WHITE, 34.f / 255.f);        // water ring
        ring(fb, cx, cy, r1 * 1.25f, 1.2f, WHITE, 60.f / 255.f);
        if (w.mode == FLOAT) {                                  // face up
            disc(fb, cx, cy, r1, w.skin, 1.f);
            disc(fb, cx - fx * r1 * 0.55f, cy - fy * r1 * 0.55f, r1 * 0.75f, w.head, 1.f);
            disc(fb, cx + fx * r1 * 0.25f, cy + fy * r1 * 0.25f, r1 * 0.72f, w.skin, 1.f);
        } else {
            disc(fb, cx + fx * r1 * 0.18f, cy + fy * r1 * 0.18f, r1 * 0.95f, w.skin, 1.f);
            disc(fb, cx - fx * r1 * 0.12f, cy - fy * r1 * 0.12f, r1 * 0.97f, w.head, 1.f);
        }
        disc(fb, cx + r1 * 0.3f, cy - r1 * 0.38f, r1 * 0.26f, WHITE, 140.f / 255.f);   // sun shine
    }
    // the title card fades in and out as it opens; then a hint until the first tap
    if (t < 3.4f) {
        float a = fminf(1.f, fminf(t / 0.3f, (3.4f - t) / 0.6f));
        float lift = 10.f * powf(1.f - fminf(1.f, t / 0.5f), 2.f);
        image(fb, TITLE_RGB, TITLE_A, TITLE_W, TITLE_H, (W - TITLE_W) / 2, (H - TITLE_H) / 2 + (int)lift, a);
    } else if (!tapped && t < 11.f) {
        float a = fminf(1.f, fminf((t - 3.4f) / 0.4f, (11.f - t) / 0.6f));
        image(fb, HINT_RGB, HINT_A, HINT_W, HINT_H, (W - HINT_W) / 2, H - 56, a);
    }
}

}  // namespace pool
