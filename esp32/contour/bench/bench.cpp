// Timing bench for QEMU (no panel): runs frames and prints how long each stage takes.
// With QEMU's -icount shift=0 every instruction counts as 1 ns, so the "us" printed are
// thousands of instructions: a rough guide to the real board's speed, not a measurement.
#include <Arduino.h>

#include "topo.h"

static topo::Topo tp;
static void *mem(size_t n) {
    void *p = heap_caps_get_free_size(MALLOC_CAP_INTERNAL) > n + 120 * 1024 ? heap_caps_calloc(1, n, MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT) : nullptr;
    return p ? p : heap_caps_calloc(1, n, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
}

static void run(uint16_t *fb, const char *label) {
    int64_t ts = 0, tp_ = 0, tr = 0;
    const int N = 6;
    for (int f = 0; f < N; f++) {
        int64_t a = esp_timer_get_time();
        tp.step();
        int64_t b = esp_timer_get_time();
        tp.prepare();
        int64_t c = esp_timer_get_time();
        tp.renderRows(fb, 0, topo::H);
        int64_t d = esp_timer_get_time();
        ts += b - a; tp_ += c - b; tr += d - c;
    }
    Serial.printf("BENCH %s per frame (k instructions): step %lld  prepare %lld  render(all rows) %lld\n", label, ts / N,
                  tp_ / N, tr / N);
}

void setup() {
    Serial.begin(115200);
    delay(200);
    uint16_t *fb = (uint16_t *)heap_caps_calloc(1, 2 * topo::W * topo::H, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (!fb) fb = (uint16_t *)calloc(1, 2 * topo::W * topo::H);
    if (!fb || !tp.begin(mem, 7)) { Serial.println("out of memory"); return; }
    tp.tilt(0, 0);
    tp.hintAlpha(0);
    run(fb, "dry");
    tp.toggleWater();
    for (int i = 0; i < 60; i++) tp.step();
    tp.tilt(0.3f, 0.1f);
    run(fb, "wet");
}
void loop() { delay(1000); }
