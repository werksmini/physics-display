// Desktop test bench: runs the firmware's contour code and saves frames as PPM images.
//   g++ -O2 -std=c++17 -Isrc host/main_host.cpp src/topo.cpp -o host/topo && host/topo out/
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <string>

#include "topo.h"

static void *alloc(size_t n) { return calloc(1, n); }
static void save(const uint16_t *fb, const std::string &path) {
    FILE *f = fopen(path.c_str(), "wb");
    fprintf(f, "P6\n%d %d\n255\n", topo::W, topo::H);
    for (int i = 0; i < topo::W * topo::H; i++) {
        uint16_t v = (uint16_t)((fb[i] << 8) | (fb[i] >> 8));
        unsigned char px[3] = {(unsigned char)(((v >> 11) & 31) * 255 / 31), (unsigned char)(((v >> 5) & 63) * 255 / 63),
                               (unsigned char)((v & 31) * 255 / 31)};
        fwrite(px, 1, 3, f);
    }
    fclose(f);
}

int main(int argc, char **argv) {
    std::string out = argc > 1 ? argv[1] : "./";
    static topo::Topo t;
    if (!t.begin(alloc, 7)) return 1;
    static uint16_t fb[topo::W * topo::H];
    double tStep = 0, tPrep = 0, tRend = 0; int frames = 0;
    t.tilt(0, 0);
    for (int n = 0; n < 60 * 16; n++) {
        if (n == 30) t.hintAlpha(1);
        if (n == 60 * 2) t.hintAlpha(0);
        if (n >= 60 * 2 && n < 60 * 4) t.press(120 + (n - 120) * 1.2f, 200, false);   // drag a ridge
        if (n == 60 * 4) t.release();
        if (n >= 60 * 4 + 20 && n < 60 * 5) t.press(100, 340, true);       // dig a hole
        if (n == 60 * 5) t.release();
        if (n == 60 * 6) t.toggleWater();
        if (n == 60 * 10) t.tilt(0.4f, 0.2f);                               // pour toward bottom right
        auto a = std::chrono::steady_clock::now();
        t.step();
        auto b = std::chrono::steady_clock::now();
        t.prepare();
        auto c = std::chrono::steady_clock::now();
        t.renderRows(fb, 0, topo::H);
        auto d = std::chrono::steady_clock::now();
        using ms = std::chrono::duration<double, std::milli>;
        if (n > 60 * 7) { tStep += ms(b - a).count(); tPrep += ms(c - b).count(); tRend += ms(d - c).count(); frames++; }
        if (n == 30) save(fb, out + "c0_hint.ppm");
        if (n == 60 * 5 + 1) save(fb, out + "c1_sculpt.ppm");
        if (n == 60 * 8) save(fb, out + "c2_water.ppm");
        if (n == 60 * 15) save(fb, out + "c3_tilt.ppm");
    }
    printf("desktop ms/frame (wet): step %.2f  prepare %.2f  render %.2f\n", tStep / frames, tPrep / frames, tRend / frames);
}
