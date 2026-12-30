// Contour on the Waveshare ESP32-S3-Touch-AMOLED-1.8 (V2: CO5300 panel, CST820 touch).
// The bare-bones topo sand table: press to raise ground, tap then press to lower it,
// double-tap to flood it halfway, tilt the board to pour the water around.
//
// Board wiring (from Waveshare's own examples, same as esp32/adult-swim):
//   panel  QSPI: CS 12, SCK 11, D0..D3 = 4, 5, 6, 7       (368 x 448 AMOLED, CO5300)
//   I2C    SDA 15, SCL 14: touch CST820 @0x15, IMU QMI8658 @0x6B, IO expander TCA9554 @0x20
//
// Each frame: the terrain and water step at a fixed 60 Hz, both CPU cores draw half the
// rows each, and core 0 sends the frame to the panel while core 1 starts the next one.
// Frames per second are printed on the USB serial port.
#include <Arduino.h>
#include <Arduino_GFX_Library.h>
#include <Wire.h>

#include "topo.h"

#ifndef PANEL_HZ
#define PANEL_HZ 40000000          // QSPI clock; Waveshare's default. Try 80000000 for more fps.
#endif
#ifndef TILT_X
#define TILT_X 1                    // flip to -1 if tipping right pours the water left
#endif
#ifndef TILT_Y
#define TILT_Y 1                    // flip to -1 if tipping forward pours the water toward you
#endif
#define PANEL_BRIGHTNESS 200

static Arduino_DataBus *bus = new Arduino_ESP32QSPI(12 /*CS*/, 11 /*SCK*/, 4, 5, 6, 7);
static Arduino_CO5300 *gfx = new Arduino_CO5300(bus, GFX_NOT_DEFINED, 0, topo::W, topo::H, 16, 0, 0, 0);

static topo::Topo tp;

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
    // The sensor's axes are turned 90 degrees from the screen's: its y runs along the
    // screen's width and its x along the height.
    ax = TILT_X * -y / 8192.f;
    ay = TILT_Y * x / 8192.f;
    return true;
}

// ------------------------------------------------------------------ touch (one finger)
// A press held for 120 ms starts sculpting, so quick taps never dent the map. A press that
// starts right after a quick tap lowers instead of raising; if it's quick too, that's a
// double-tap, which turns the water on or off.
static bool touchDown = false, secondTouch = false, sculpting = false;
static int tx0, ty0, txLast, tyLast, tapX, tapY;
static uint32_t tDown, tTapUp = 0;
static float hintA = 0;
static bool touched = false;
static void pollTouch() {
    uint8_t b[5];
    bool down = false;
    int x = 0, y = 0;
    if (i2cRead(0x15, 0x02, b, 5) && (b[0] & 0x0F) > 0) {
        x = ((b[1] & 0x0F) << 8) | b[2];
        y = ((b[3] & 0x0F) << 8) | b[4];
        down = x < topo::W && y < topo::H;
    }
    uint32_t now = millis();
    if (down && !touchDown) {
        tx0 = txLast = x; ty0 = tyLast = y; tDown = now; sculpting = false; touched = true;
        int dx = x - tapX, dy = y - tapY;
        secondTouch = now - tTapUp < 350 && dx * dx + dy * dy < 50 * 50;
    }
    if (down) {
        txLast = x; tyLast = y;
        if (!sculpting && now - tDown > 120) sculpting = true;
        if (sculpting) tp.press(x, y, secondTouch);
    }
    if (!down && touchDown) {
        tp.release();
        int dx = txLast - tx0, dy = tyLast - ty0;
        bool tap = now - tDown < 220 && dx * dx + dy * dy < 20 * 20;
        if (tap && secondTouch) { tp.toggleWater(); tTapUp = 0; }
        else if (tap) { tTapUp = now; tapX = txLast; tapY = tyLast; }
        else tTapUp = 0;
    }
    touchDown = down;
}

// ------------------------------------------------------------------ the second core
// Core 0 runs a little queue of jobs in order: send a finished frame to the panel, then
// draw the top half of the next one. Core 1 (loop) steps the terrain and draws the bottom.
enum Job : uint8_t { PUSH, RENDER };
struct Cmd { Job job; uint16_t *fb; int rows; };
static QueueHandle_t jobs;
static SemaphoreHandle_t doneRender;
static volatile int64_t core0Done;
// Rows core 0 draws. Sending a frame keeps core 0 busy for a while, so the split moves a few
// rows each frame toward whichever core finished first, until both finish together.
static int split = topo::H / 2;

static void helperTask(void *) {
    Cmd c;
    for (;;) {
        if (xQueueReceive(jobs, &c, portMAX_DELAY) != pdTRUE) continue;
        if (c.job == PUSH) gfx->draw16bitBeRGBBitmap(0, 0, c.fb, topo::W, topo::H);
        else { tp.renderRows(c.fb, 0, c.rows); core0Done = esp_timer_get_time(); xSemaphoreGive(doneRender); }
    }
}

static void *psram(size_t n) { return heap_caps_calloc(1, n, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT); }
static void *fast(size_t n) {                // internal RAM while plenty is left, then PSRAM
    if (heap_caps_get_free_size(MALLOC_CAP_INTERNAL) > n + 120 * 1024) {
        void *p = heap_caps_calloc(1, n, MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
        if (p) return p;
    }
    return psram(n);
}
static uint16_t *frames[2];

void setup() {
    Serial.begin(115200);
    Wire.begin(15, 14, 400000);
    releaseResets();
    if (!gfx->begin(PANEL_HZ)) Serial.println("panel did not start");
    gfx->fillScreen(RGB565_BLACK);
    gfx->setBrightness(PANEL_BRIGHTNESS);
    imuBegin();
    frames[0] = (uint16_t *)psram(sizeof(uint16_t) * topo::W * topo::H);
    frames[1] = (uint16_t *)psram(sizeof(uint16_t) * topo::W * topo::H);
    if (!frames[0] || !frames[1] || !tp.begin(fast, esp_random())) {
        gfx->setTextColor(RGB565_WHITE);
        gfx->setCursor(20, 200);
        gfx->setTextSize(2);
        gfx->println("out of memory (PSRAM?)");
        for (;;) delay(1000);
    }
    float ax, ay;
    if (imuRead(ax, ay)) tp.tilt(ax, ay);
    jobs = xQueueCreate(4, sizeof(Cmd));
    doneRender = xSemaphoreCreateBinary();
    xTaskCreatePinnedToCore(helperTask, "render", 8192, nullptr, 2, nullptr, 0);
}

void loop() {
    static uint32_t last = micros(), fpsT = millis(), imuT = 0, t0 = millis();
    static float acc = 0;
    static int count = 0, cur = 0;
    uint32_t now = micros();
    acc += fminf((now - last) * 1e-6f, 2.f / 60.f);          // catch up at most 2 steps
    last = now;
    pollTouch();
    if (millis() - imuT > 30) {
        float ax, ay;
        if (imuRead(ax, ay)) tp.tilt(ax, ay);
        imuT = millis();
    }
    while (acc >= 1.f / 60.f) {
        tp.step();
        acc -= 1.f / 60.f;
        float target = touched ? 0.f : (millis() - t0 > 400 ? 1.f : 0.f);   // hint fades in, then out at the first touch
        hintA += (target - hintA) * (touched ? 0.08f : 0.05f);
    }
    tp.hintAlpha(hintA);

    uint16_t *fb = frames[cur];
    tp.prepare();
    Cmd c{RENDER, fb, split};
    xQueueSend(jobs, &c, portMAX_DELAY);                     // core 0: top rows (after any push)
    tp.renderRows(fb, split, topo::H);                       // this core: the rest
    int64_t mine = esp_timer_get_time();
    xSemaphoreTake(doneRender, portMAX_DELAY);
    int64_t lag = core0Done - mine;                          // > 0: core 0 was the slow one
    if (lag > 500) split -= 4;
    else if (lag < -500) split += 4;
    split = split < 32 ? 32 : split > topo::H - 32 ? topo::H - 32 : split;
    c = {PUSH, fb, 0};
    xQueueSend(jobs, &c, portMAX_DELAY);                     // core 0 sends it while we start the next
    cur ^= 1;

    count++;
    if (millis() - fpsT >= 1000) {
        Serial.printf("%d fps%s, core 0 draws %d rows\n", count, tp.waterOn() ? " (water)" : "", split);
        count = 0;
        fpsT = millis();
    }
}
