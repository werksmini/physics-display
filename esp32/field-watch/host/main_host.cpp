// Desktop test bench: renders the watch face at a few times and saves PPM images.
//   g++ -O2 -std=c++17 -Isrc host/main_host.cpp src/watch.cpp -o host/watch && host/watch out/
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <string>

#include "watch.h"

static void *alloc(size_t n) { return calloc(1, n); }
static void save(const uint16_t *fb, const std::string &path) {
    FILE *f = fopen(path.c_str(), "wb");
    fprintf(f, "P6\n%d %d\n255\n", watch::W, watch::H);
    for (int i = 0; i < watch::W * watch::H; i++) {
        uint16_t v = (uint16_t)((fb[i] << 8) | (fb[i] >> 8));
        unsigned char px[3] = {(unsigned char)(((v >> 11) & 31) * 255 / 31), (unsigned char)(((v >> 5) & 63) * 255 / 63),
                               (unsigned char)((v & 31) * 255 / 31)};
        fwrite(px, 1, 3, f);
    }
    fclose(f);
}

int main(int argc, char **argv) {
    std::string out = argc > 1 ? argv[1] : "./";
    static watch::Face face;
    if (!face.begin(alloc)) return 1;
    static uint16_t fb[watch::W * watch::H];
    face.clear(fb);
    struct Shot { int h, m, s, day; float frac; bool lume; float gx, gy; const char *name; } shots[] = {
        {10, 9, 36, 25, 0.5f, false, 0, 0, "w_1009"},   {14, 48, 12, 8, 0.5f, false, 0.3f, 0.2f, "w_1448"},
        {7, 22, 50, 31, 0.5f, true, 0, 0, "w_lume"},     {3, 0, 0, 1, 0.5f, false, -0.3f, -0.2f, "w_0300"}};
    for (auto &s : shots) {
        face.lume = s.lume;
        for (int i = 0; i < 30; i++) face.tilt(s.gx, s.gy);
        face.render(fb, {s.h, s.m, s.s, s.day, s.frac});
        save(fb, out + s.name + ".ppm");
    }
    auto a = std::chrono::steady_clock::now();
    face.lume = false;
    for (int i = 0; i < 100; i++) face.render(fb, {10, 9, i % 60, 25, 0.5f});
    auto b = std::chrono::steady_clock::now();
    printf("desktop ms/frame: %.2f\n", std::chrono::duration<double, std::milli>(b - a).count() / 100);
}
