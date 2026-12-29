// Timing bench for QEMU (no panel): renders frames and prints how long each stage takes.
// With QEMU's -icount shift=0 every instruction counts as 1 ns, so the "us" printed are
// thousands of instructions: a rough guide to the real board's speed, not a measurement.
#include <Arduino.h>

#include "pool.h"

static pool::Pool pd;
static void *mem(size_t n) {
    void *p = heap_caps_calloc(1, n, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    return p ? p : calloc(1, n);
}

void setup() {
    Serial.begin(115200);
    delay(200);
    Serial.printf("psram %u free\n", (unsigned)heap_caps_get_free_size(MALLOC_CAP_SPIRAM));
    uint16_t *fb = (uint16_t *)mem(sizeof(uint16_t) * pool::W * pool::H);
    if (!fb || !pd.begin(mem, 5)) { Serial.println("out of memory"); return; }
    for (int i = 0; i < 60 * 14; i++) {                      // get some swimmers and ripples going
        if (i == 60 * 6) pd.tap(250, 150);
        pd.step(1.f / 60.f);
    }
    int64_t tp = 0, tw = 0, tc = 0, to = 0, ts = 0;
    const int N = 8;
    for (int f = 0; f < N; f++) {
        int64_t a = esp_timer_get_time();
        pd.step(1.f / 60.f); pd.step(1.f / 60.f);
        int64_t b = esp_timer_get_time();
        pd.prepare();
        int64_t c = esp_timer_get_time();
        pd.renderRows(0, pool::RH);
        int64_t d = esp_timer_get_time();
        pd.composeRows(fb, 0, pool::H);
        int64_t e = esp_timer_get_time();
        pd.overlay(fb);
        int64_t g = esp_timer_get_time();
        ts += b - a; tp += c - b; tw += d - c; tc += e - d; to += g - e;
    }
    Serial.printf("BENCH per frame (k instructions): sim(2 steps) %lld  prepare %lld  water %lld  compose %lld  overlay %lld\n",
                  ts / N, tp / N, tw / N, tc / N, to / N);
}
void loop() { delay(1000); }
