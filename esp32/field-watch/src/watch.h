// Field watch face for the Waveshare ESP32-S3-Touch-AMOLED-1.8 (368 x 448). The dial,
// date wheel and hands are pre-rendered artwork (tools/gen_assets.py); this turns and
// shades the hands, casts their shadows, and slides a glare across the crystal with tilt.
// Plain C++ with no board code, so the same file runs in the desktop bench.
#pragma once
#include <stddef.h>
#include <stdint.h>

namespace watch {

constexpr int W = 368, H = 448;
constexpr int DIAL_Y = (H - 368) / 2;     // the round dial sits in the middle, black above and below

struct Time {
    int h, m, s, day;    // 24 h clock, day of month 1..31
    float frac;          // seconds since s began (0..1)
};

struct Sprite;

class Face {
public:
    bool begin(void *(*alloc)(size_t));     // copies artwork into fast memory
    void clear(uint16_t *fb);               // black borders, once per framebuffer
    void render(uint16_t *fb, const Time &t);
    void tilt(float gx, float gy);          // accelerometer in g, screen axes
    bool lume = false;                      // glow-in-the-dark view
    bool sweep = false;                     // smooth seconds instead of a quartz tick

private:
    void drawHand(uint16_t *fb, const Sprite &s, float deg, int pass, float ox, float oy);
    void drawCap(uint16_t *fb);
    void drawGlare(uint16_t *fb);
    uint16_t *dialDay = nullptr, *dialLume = nullptr;
    float gx = 0, gy = 0;
};

}  // namespace watch
