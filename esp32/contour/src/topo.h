// Contour: the bare-bones topo sand table (werksmini/TopoVisualzer /bare) for the
// Waveshare ESP32-S3-Touch-AMOLED-1.8. A heightfield drawn as contour lines, which you
// sculpt with a finger, and water that fills it halfway and pours around as you tilt.
// Plain C++ with no board code, so the same file runs in the desktop bench.
#pragma once
#include <stddef.h>
#include <stdint.h>

namespace topo {

constexpr int W = 368, H = 448;          // panel pixels
constexpr int CELL = 4;                  // pixels per grid cell
constexpr int GW = W / CELL, GH = H / CELL, N = GW * GH;
constexpr int WCELL = 2 * CELL;          // the water runs on a half-resolution grid
constexpr int WW = W / WCELL, WH = H / WCELL, WN = WW * WH;

class Topo {
public:
    // alloc returns zeroed memory (PSRAM on the board); false if it ran out
    bool begin(void *(*alloc)(size_t), uint32_t seed);
    void step();                          // 1/60 s: sculpt under the finger, move the water
    void press(int x, int y, bool lower); // finger down (or moved) at panel pixel x, y
    void release();
    void toggleWater();
    void tilt(float gx, float gy);        // accelerometer x, y in g (screen axes)
    void prepare();                       // once per frame, before renderRows
    void renderRows(uint16_t *fb, int y0, int y1);   // big-endian RGB565, safe on two cores
    void hintAlpha(float a) { hint = a; }
    bool waterOn() const { return water; }

private:
    void simStep(float tx, float ty);
    void coarse();
    void buildLUTs();

    float *h;                            // terrain, per grid node
    float *hc, *w, *s, *fl, *fr, *ft, *fb_;   // water grid: terrain average, depth, surface, flows
    // per grid node, rebuilt by prepare()
    int32_t *nv, *ng;                    // contour value (16.16), 16/px-gradient (for line distance)
    int32_t *nw, *nwg, *nhs;             // water depth (12.4), its gradient, hatch phase (x256)
    uint8_t *wetCell;                    // 1 where any corner of the cell is wet
    uint16_t *colorLUT;                  // [tint 32][alpha 64], big-endian
    uint16_t *tintLUT, *ampLUT, *mulLUT; // by water depth (wq), scaled by the fade
    uint8_t majorLUT[64], minorLUT[64], shoreLUT[64], hatchLUT[256];

    bool water = false, touching = false, lowering = false;
    int px = 0, py = 0;
    float level = 0, wet = 0, lutWet = -1, hint = 1;
    float ax = 0, ay = 0, bx = 0, by = 0, gx = 0, gy = 0;   // accel, level baseline, smoothed tilt
    bool haveAccel = false;
};

}  // namespace topo
