// Adult Swim: the Pi's "Adult Swim" vignette, ported to the ESP32-S3 (no GPU).
//
// This file and pool.cpp hold everything that isn't hardware: the wave simulation, the
// swimmers, and the renderer. They compile on the board and on a desktop (host/), so the
// picture can be checked without one.
//
// Rendering, per frame:
//   1. prepare()     (one core)  wave slopes, and the swimmers drawn as soft capsules into a
//                                 half-resolution "bodies" image
//   2. renderRows()  (both cores) the water at half resolution (184 x 224): refracted tiles,
//                                 baked caustics, shadows, bodies, sun glints
//   3. composeRows() (both cores) upscale to 368 x 448 with smooth interpolation, the deck
//                                 and coping from a full-resolution image made once at start
//   4. overlay()     (one core)  crisp heads above the water, title card, hint
// The frame is written byte-swapped (big-endian RGB565), ready to send to the panel as-is.
#pragma once
#include <stddef.h>
#include <stdint.h>

namespace pool {

constexpr int W = 368, H = 448;          // the panel
constexpr int RW = W / 2, RH = H / 2;    // water is rendered at half resolution
constexpr int CELL = 4;                  // wave simulation cell, in screen pixels
constexpr int GW = W / CELL, GH = H / CELL;
constexpr float VIEW_M = 5.2f;           // metres of pool from top to bottom of the screen
constexpr float PXM = H / VIEW_M;        // screen pixels per metre
constexpr float SW = W / PXM, SH = H / PXM;   // screen size in metres
constexpr int MAX_SWIMMERS = 6;          // you + up to 5 others
constexpr int MAX_PLAN = 6;

enum Mode : uint8_t { TREAD, BREAST, FLOAT, NOODLE };
enum Task : uint8_t { T_NONE, T_SWIM, T_REST, T_FLOAT, T_DRIFT, T_CHAT, T_LEAVE };

struct Step {
    Task task;
    float a, b;                          // swim: target x, y   rest/float/drift/chat: seconds
};

struct Swimmer {
    bool used = false, you = false, gone = false, leaving = false, noodler = false;
    float x = 0, y = 0, a = 0;           // metres, heading (radians)
    float w = 0;                         // turning rate
    float phase = 0, speed = 0, pace = 1, timer = 0, lastSplash = 0;
    bool hasTarget = false;
    float tx = 0, ty = 0;
    Mode mode = TREAD;
    Task task = T_NONE;
    Step plan[MAX_PLAN];
    int planLen = 0;
    uint8_t skin[3], suit[3], head[3], noodle[3];
    bool cap = true;
    uint32_t id = 0;
};

struct Settings {                        // the Pi's control-panel defaults
    int others = 3;
    float busy = 1.0f, pace = 1.0f, ripple = 1.0f, rippleSpeed = 1.0f, rippleFade = 1.0f;
    float ambient = 1.0f, caustics = 1.0f, refraction = 1.0f, glints = 1.0f, depth = 0.55f;
    float tile = 0.16f;
    float deck = 1.6f, deckRadius = 0.4f;   // the curved deck in the top-left corner (metres)
};

class Pool {
public:
    // alloc: where the big buffers go (PSRAM on the board). Returns false if out of memory.
    bool begin(void *(*alloc)(size_t), uint32_t seed = 1);
    void step(float dt);                 // advance the simulation (call at a fixed 60 Hz)
    void tap(int x, int y);              // a tap on the screen: swim there
    void tilt(float gx, float gy);       // gravity along the screen's x and y, in g: tilting sloshes
    void prepare();                      // once per frame, before rendering
    void renderRows(int r0, int r1);     // half-resolution water rows [r0, r1)
    void composeRows(uint16_t *fb, int y0, int y1);   // full-resolution rows [y0, y1)
    void overlay(uint16_t *fb);          // heads, title card, hint
    float time() const { return t; }
    Settings s;

private:
    // simulation
    float t = 0, nextArrival = 5.0f;
    uint32_t rng = 1, nextId = 1;
    float *hgt, *vel, *mask, *sponge;
    float waterMean = 0, invWet = 0;
    int16_t *cnx, *cny;                  // per sim cell: surface normal x, y (x 1024)
    uint8_t *cspec;                      // per sim cell: sun glint (x 100)
    Swimmer sw[MAX_SWIMMERS];
    float laneX = 1.15f, laneEnd = 0;
    float tiltX = 0, tiltY = 0;
    bool tiltInit = false, tapped = false;
    // rendering
    uint16_t *water;                     // half-res water, native RGB565
    uint16_t *bodyRGB;                   // half-res swimmers under the water
    uint8_t *bodyA;
    uint8_t *wallMul, *lipMul;           // half-res: shading near the pool wall (0 = under the deck)
    uint16_t *floorImg;                  // full-res pool floor (tiles, grout, lane, wall shade)
    uint8_t specLUT[256];                // sun glint brightness by how close the normal is to the sun
    uint8_t causNow[64 * 64];            // this frame's caustics (two baked frames blended)
    uint16_t *deckRGB;                   // full-res deck and coping (top-left box)
    uint8_t *deckA;
    int deckW = 0, deckH = 0;

    float rnd();
    float uniform(float a, float b) { return a + (b - a) * rnd(); }
    float dist(float x, float y) const;  // metres from the wall: >0 water, <0 deck
    void grad(float x, float y, float &nx, float &ny) const;
    void pushTo(float &x, float &y, float want) const;
    float wallY(float x) const;
    bool inPool(float x, float y, float m) const { return dist(x, y) > m; }
    bool offscreen(const Swimmer &w, float m) const;
    bool sidePoint(int side, float &x, float &y);
    void spot(float margin, float &x, float &y);
    Swimmer *add();
    void arrive();
    void nextTask(Swimmer &w);
    void move(Swimmer &w, float dt);
    void keepIn(Swimmer &w);
    void separate();
    void poke(float x, float y, float amount);
    void waves(float dt);
    void headPos(const Swimmer &w, float &hx, float &hy) const;
    void drawBodies();
    void limb(float x0, float y0, float x1, float y1, float r, const uint8_t *col, float alpha);
    void buildDeck();
    void buildFloor();
};

}  // namespace pool
