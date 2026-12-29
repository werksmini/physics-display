// Desktop test bench: runs the firmware's pool code and saves frames as PPM images.
//   g++ -O2 -std=c++17 -Isrc host/main_host.cpp src/pool.cpp -o host/pool && host/pool out/
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <string>

#include "pool.h"

static void *alloc(size_t n) { return calloc(1, n); }

static void save(const uint16_t *fb, const std::string &path) {
    FILE *f = fopen(path.c_str(), "wb");
    fprintf(f, "P6\n%d %d\n255\n", pool::W, pool::H);
    for (int i = 0; i < pool::W * pool::H; i++) {
        uint16_t v = (uint16_t)((fb[i] << 8) | (fb[i] >> 8));      // frames are big-endian
        unsigned char px[3] = {(unsigned char)(((v >> 11) & 31) * 255 / 31), (unsigned char)(((v >> 5) & 63) * 255 / 63),
                               (unsigned char)((v & 31) * 255 / 31)};
        fwrite(px, 1, 3, f);
    }
    fclose(f);
}

int main(int argc, char **argv) {
    std::string out = argc > 1 ? argv[1] : "./";
    static pool::Pool p;
    if (!p.begin(alloc, 5)) { printf("out of memory\n"); return 1; }
    static uint16_t fb[pool::W * pool::H];
    const float dt = 1.f / 60.f;
    double tPrep = 0, tRender = 0, tCompose = 0, tOver = 0; int frames = 0;
    struct Shot { float at; const char *name; } shots[] = {{1.5f, "t01_title"}, {6.f, "t06_hint"}, {20.f, "t20"}, {45.f, "t45"}, {90.f, "t90"}};
    int next = 0;
    for (int stepn = 0; stepn < 60 * 92; stepn++) {
        float t = stepn * dt;
        if (stepn == 60 * 12) p.tap(250, 150);                 // swim up and to the right
        if (stepn == 60 * 30) p.tap(80, 380);                  // then back down to the left
        if (stepn == 60 * 60) p.tilt(0.f, 0.f);
        if (stepn == 60 * 61) p.tilt(0.35f, 0.1f);             // a tilt: the water sloshes
        p.step(dt);
        if (stepn % 2 == 0) {                                  // render at 30 fps
            auto a = std::chrono::steady_clock::now();
            p.prepare();
            auto b = std::chrono::steady_clock::now();
            p.renderRows(0, pool::RH);
            auto c = std::chrono::steady_clock::now();
            p.composeRows(fb, 0, pool::H);
            auto d = std::chrono::steady_clock::now();
            p.overlay(fb);
            auto e = std::chrono::steady_clock::now();
            using ms = std::chrono::duration<double, std::milli>;
            tPrep += ms(b - a).count(); tRender += ms(c - b).count(); tCompose += ms(d - c).count(); tOver += ms(e - d).count();
            frames++;
            if (next < 5 && t >= shots[next].at) { save(fb, out + shots[next].name + ".ppm"); next++; }
        }
    }
    printf("desktop ms/frame: prepare %.2f  water %.2f  compose %.2f  overlay %.2f\n", tPrep / frames, tRender / frames,
           tCompose / frames, tOver / frames);
    return 0;
}
