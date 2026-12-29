// Adult Swim on the Waveshare ESP32-S3-Touch-AMOLED-1.8 (V2: CO5300 panel, CST820 touch).
//
// Board wiring (from Waveshare's own examples):
//   panel  QSPI: CS 12, SCK 11, D0..D3 = 4, 5, 6, 7       (368 x 448 AMOLED, CO5300)
//   I2C    SDA 15, SCL 14: touch CST820 @0x15, IMU QMI8658 @0x6B, IO expander TCA9554 @0x20
//   The expander's pins 0-2 hold the panel and touch in reset until we release them.
//
// Each frame: the simulation steps at a fixed 60 Hz, both CPU cores render half the water
// each and upscale half the frame each, heads and the title go on top, and core 0 sends the
// frame to the panel while core 1 starts the next one. Frames per second are printed on the
// USB serial port once a second; hold a finger still for 1.5 s to show them on screen.
#include <Arduino.h>
#include <Arduino_GFX_Library.h>
#include <Wire.h>

#include "pool.h"

#ifndef PANEL_HZ
#define PANEL_HZ 40000000          // QSPI clock; Waveshare's default. Try 80000000 for more fps.
#endif
#define PANEL_BRIGHTNESS 210      // 0..255

static Arduino_DataBus *bus = new Arduino_ESP32QSPI(12 /*CS*/, 11 /*SCK*/, 4, 5, 6, 7);
static Arduino_CO5300 *gfx = new Arduino_CO5300(bus, GFX_NOT_DEFINED, 0, pool::W, pool::H, 16, 0, 0, 0);

static pool::Pool pd;

// ------------------------------------------------------------------ I2C bits
static bool i2cWrite(uint8_t addr, uint8_t reg, uint8_t val) {
    Wire.beginTransmission(addr);
    Wire.write(reg);
    Wire.write(val);
    return Wire.endTransmission() == 0;
}
static bool i2cRead(uint8_t addr, uint8_t reg, uint8_t *buf, size_t n) {
    Wire.beginTransmission(addr);
    Wire.write(reg);
    if (Wire.endTransmission(false) != 0) return false;
    if (Wire.requestFrom((int)addr, (int)n) != (int)n) return false;
    for (size_t i = 0; i < n; i++) buf[i] = Wire.read();
    return true;
}

static void releaseResets() {              // TCA9554: pins 0..2 outputs, low then high
    i2cWrite(0x20, 0x03, 0xF8);
    i2cWrite(0x20, 0x01, 0x00);
    delay(20);
    i2cWrite(0x20, 0x01, 0x07);
    delay(50);
}

static bool imuOk = false;
static void imuBegin() {
    uint8_t who = 0;
    if (!i2cRead(0x6B, 0x00, &who, 1) || who != 0x05) return;
    i2cWrite(0x6B, 0x02, 0x40);            // CTRL1: auto-increment addresses, little-endian
    i2cWrite(0x6B, 0x03, 0x15);            // CTRL2: accelerometer +-4 g
    i2cWrite(0x6B, 0x08, 0x01);            // CTRL7: accelerometer on
    imuOk = true;
}
static bool imuRead(float &ax, float &ay) {
    uint8_t b[6];
    if (!imuOk || !i2cRead(0x6B, 0x35, b, 6)) return false;
    int16_t x = (int16_t)(b[0] | (b[1] << 8)), y = (int16_t)(b[2] | (b[3] << 8));
    ax = x / 8192.f;
    ay = -y / 8192.f;                      // so tilting the top edge down sends water up the screen
    return true;
}

// one touch at a time; a quick tap (short, still) tells your swimmer where to go
static bool touchDown = false;
static bool showFps = false;
static void drawFps(uint16_t *fb);
static int tx0, ty0, txLast, tyLast;
static uint32_t tDown;
static void pollTouch() {
    uint8_t b[5];
    bool down = false;
    int x = 0, y = 0;
    if (i2cRead(0x15, 0x02, b, 5) && (b[0] & 0x0F) > 0) {
        x = ((b[1] & 0x0F) << 8) | b[2];
        y = ((b[3] & 0x0F) << 8) | b[4];
        down = x < pool::W && y < pool::H;
    }
    uint32_t now = millis();
    static bool held = false;
    if (down && !touchDown) { tx0 = txLast = x; ty0 = tyLast = y; tDown = now; held = false; }
    if (down && !held && now - tDown > 1500) {
        int dx = x - tx0, dy = y - ty0;
        if (dx * dx + dy * dy < 30 * 30) { showFps = !showFps; held = true; }   // hold still: fps on / off
    }
    if (down) { txLast = x; tyLast = y; }
    if (!down && touchDown) {
        int dx = txLast - tx0, dy = tyLast - ty0;
        if (!held && now - tDown < 600 && dx * dx + dy * dy < 30 * 30) pd.tap(txLast, tyLast);
    }
    touchDown = down;
}

// a tiny 3x5 digit font, for the frame rate readout (hold a finger still for 1.5 s to toggle)
static const uint16_t DIGITS[10] = {0x7B6F, 0x2492, 0x73E7, 0x73CF, 0x5BC9, 0x79CF, 0x79EF, 0x7249, 0x7BEF, 0x7BCF};
// (showFps is declared with the touch code above)
static int fpsShown = 0;
static void drawFps(uint16_t *fb) {
    char buf[8];
    int n = snprintf(buf, sizeof buf, "%d", fpsShown);
    const int S = 3, x0 = pool::W - 12 - n * 4 * S, y0 = 10;
    for (int y = y0 - 3; y < y0 + 5 * S + 3; y++)
        for (int x = x0 - 4; x < pool::W - 8; x++) fb[y * pool::W + x] = 0;
    for (int k = 0; k < n; k++) {
        uint16_t g = DIGITS[buf[k] - '0'];
        for (int r = 0; r < 5; r++)
            for (int c = 0; c < 3; c++)
                if (g & (1 << (14 - (r * 3 + c))))
                    for (int dy = 0; dy < S; dy++)
                        for (int dx = 0; dx < S; dx++) fb[(y0 + r * S + dy) * pool::W + x0 + k * 4 * S + c * S + dx] = 0xFFFF;
    }
}

// ------------------------------------------------------------------ the second core
// Core 0 runs a little queue of jobs, in order: send a finished frame to the panel, render
// the top half of the water, upscale the top half of the frame. Core 1 (loop) does the
// simulation and the other halves, so the panel transfer overlaps the next frame's work.
enum Job : uint8_t { PUSH, WATER, COMPOSE };
struct Cmd { Job job; uint16_t *fb; };
static QueueHandle_t jobs;
static SemaphoreHandle_t doneWater, doneCompose;

static void helperTask(void *) {
    Cmd c;
    for (;;) {
        if (xQueueReceive(jobs, &c, portMAX_DELAY) != pdTRUE) continue;
        if (c.job == PUSH) gfx->draw16bitBeRGBBitmap(0, 0, c.fb, pool::W, pool::H);
        else if (c.job == WATER) { pd.renderRows(0, pool::RH / 2); xSemaphoreGive(doneWater); }
        else { pd.composeRows(c.fb, 0, pool::H / 2); xSemaphoreGive(doneCompose); }
    }
}

static void *psram(size_t n) { return heap_caps_calloc(1, n, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT); }
static uint16_t *frames[2];

void setup() {
    Serial.begin(115200);
    Wire.begin(15, 14, 400000);
    releaseResets();
    if (!gfx->begin(PANEL_HZ)) Serial.println("panel did not start");
    gfx->fillScreen(RGB565_BLACK);
    gfx->setBrightness(PANEL_BRIGHTNESS);
    imuBegin();
    frames[0] = (uint16_t *)psram(sizeof(uint16_t) * pool::W * pool::H);
    frames[1] = (uint16_t *)psram(sizeof(uint16_t) * pool::W * pool::H);
    if (!frames[0] || !frames[1] || !pd.begin(psram, esp_random())) {
        gfx->setTextColor(RGB565_WHITE);
        gfx->setCursor(20, 200);
        gfx->setTextSize(2);
        gfx->println("out of memory (PSRAM?)");
        for (;;) delay(1000);
    }
    jobs = xQueueCreate(4, sizeof(Cmd));
    doneWater = xSemaphoreCreateBinary();
    doneCompose = xSemaphoreCreateBinary();
    xTaskCreatePinnedToCore(helperTask, "render", 8192, nullptr, 2, nullptr, 0);
}

void loop() {
    static uint32_t last = micros(), fpsT = millis(), imuT = 0;
    static float acc = 0;
    static int count = 0, cur = 0;
    uint32_t now = micros();
    acc += fminf((now - last) * 1e-6f, 2.f / 60.f);          // catch up at most 2 steps
    last = now;
    pollTouch();
    if (millis() - imuT > 40) {
        float ax, ay;
        if (imuRead(ax, ay)) pd.tilt(ax, ay);
        imuT = millis();
    }
    while (acc >= 1.f / 60.f) { pd.step(1.f / 60.f); acc -= 1.f / 60.f; }

    uint16_t *fb = frames[cur];
    pd.prepare();
    Cmd c{WATER, fb};
    xQueueSend(jobs, &c, portMAX_DELAY);                     // core 0: top half (after any push)
    pd.renderRows(pool::RH / 2, pool::RH);                   // this core: bottom half
    xSemaphoreTake(doneWater, portMAX_DELAY);
    c = {COMPOSE, fb};
    xQueueSend(jobs, &c, portMAX_DELAY);
    pd.composeRows(fb, pool::H / 2, pool::H);
    xSemaphoreTake(doneCompose, portMAX_DELAY);
    pd.overlay(fb);
    if (showFps) drawFps(fb);
    c = {PUSH, fb};
    xQueueSend(jobs, &c, portMAX_DELAY);                     // core 0 sends it while we start the next
    cur ^= 1;

    count++;
    if (millis() - fpsT >= 1000) {
        fpsShown = count;
        Serial.printf("%d fps\n", count);
        count = 0;
        fpsT = millis();
    }
}
