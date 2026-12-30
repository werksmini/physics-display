// Timing bench for QEMU (no panel). With -icount shift=0 each "us" is ~1000 instructions.
#include <Arduino.h>

#include "watch.h"

static watch::Face face;
static void *mem(size_t n) {
    void *p = heap_caps_get_free_size(MALLOC_CAP_INTERNAL) > n + 100 * 1024 ? heap_caps_calloc(1, n, MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT) : nullptr;
    return p ? p : heap_caps_calloc(1, n, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
}
void setup() {
    Serial.begin(115200);
    delay(200);
    uint16_t *fb = (uint16_t *)heap_caps_calloc(1, 2 * watch::W * watch::H, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (!fb || !face.begin(mem)) { Serial.println("out of memory"); return; }
    face.clear(fb);
    for (int pass = 0; pass < 2; pass++) {
        face.lume = pass == 1;
        int64_t a = esp_timer_get_time();
        const int N = 6;
        for (int i = 0; i < N; i++) face.render(fb, {10, 9 + i * 7, i * 9, 25, 0.5f});
        Serial.printf("BENCH %s per frame (k instructions): %lld\n", pass ? "lume" : "day", (esp_timer_get_time() - a) / N);
    }
    Serial.println("BENCH done");
}
void loop() { delay(1000); }
