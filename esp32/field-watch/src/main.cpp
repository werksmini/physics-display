// Field watch on the Waveshare ESP32-S3-Touch-AMOLED-1.8 (V2: CO5300 panel, CST820 touch).
//
// Time comes from the board's PCF85063 clock chip (I2C 0x51), which keeps running while the
// board has power (USB or battery). Set it over USB serial, at any baud rate:
//     T 2026-12-29 19:30:00      set the date and time
//     ?                          print the time
// setclock/index.html does this with one click from Chrome or Edge.
//
// Tap the screen for the glow-in-the-dark view; hold a finger on it for a second to switch
// between a quartz tick and a smooth sweep. Both are remembered across restarts.
#include <Arduino.h>
#include <Arduino_GFX_Library.h>
#include <Preferences.h>
#include <Wire.h>

#include "watch.h"

#ifndef PANEL_HZ
#define PANEL_HZ 40000000
#endif
#ifndef TILT_X
#define TILT_X 1
#endif
#ifndef TILT_Y
#define TILT_Y 1
#endif
#define PANEL_BRIGHTNESS 200

static Arduino_DataBus *bus = new Arduino_ESP32QSPI(12 /*CS*/, 11 /*SCK*/, 4, 5, 6, 7);
static Arduino_CO5300 *gfx = new Arduino_CO5300(bus, GFX_NOT_DEFINED, 0, watch::W, watch::H, 16, 0, 0, 0);
static watch::Face face;
static Preferences prefs;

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

// ------------------------------------------------------------------ the clock chip
static const uint8_t RTC = 0x51;
static inline uint8_t bcd(int v) { return (uint8_t)(((v / 10) << 4) | (v % 10)); }
static inline int unbcd(uint8_t b) { return (b >> 4) * 10 + (b & 15); }
struct DateTime { int y, mo, d, h, mi, s; bool valid; };

static bool rtcRead(DateTime &t) {
    uint8_t b[7];
    if (!i2cRead(RTC, 0x04, b, 7)) return false;
    t.valid = !(b[0] & 0x80);              // OS flag: the oscillator stopped, so the time is lost
    t.s = unbcd(b[0] & 0x7F); t.mi = unbcd(b[1] & 0x7F); t.h = unbcd(b[2] & 0x3F);
    t.d = unbcd(b[3] & 0x3F); t.mo = unbcd(b[5] & 0x1F); t.y = 2000 + unbcd(b[6]);
    return true;
}
static bool rtcWrite(const DateTime &t) {
    // weekday by Zeller-style count (0 = Sunday)
    int y = t.y, m = t.mo;
    if (m < 3) { m += 12; y--; }
    int wd = (t.d + 13 * (m + 1) / 5 + y + y / 4 - y / 100 + y / 400 + 6) % 7;
    i2cWrite(RTC, 0x00, 0x20);             // stop the clock while setting it
    Wire.beginTransmission(RTC);
    Wire.write(0x04);
    Wire.write(bcd(t.s)); Wire.write(bcd(t.mi)); Wire.write(bcd(t.h)); Wire.write(bcd(t.d));
    Wire.write((uint8_t)wd); Wire.write(bcd(t.mo)); Wire.write(bcd(t.y % 100));
    bool ok = Wire.endTransmission() == 0;
    i2cWrite(RTC, 0x00, 0x00);             // run, 24 h mode
    return ok;
}

// The chip counts whole seconds; the hands want fractions. Note when each second starts.
static DateTime now_;
static uint32_t secStart = 0;
static int lastSec = -1;
static bool haveRtc = false;
static void pollClock() {
    DateTime t;
    if (!rtcRead(t)) return;
    haveRtc = true;
    if (t.s != lastSec) { secStart = millis(); lastSec = t.s; }
    now_ = t;
}

// ------------------------------------------------------------------ serial: set the time
static void printTime(const char *prefix) {
    Serial.printf("%s%04d-%02d-%02d %02d:%02d:%02d%s\n", prefix, now_.y, now_.mo, now_.d, now_.h, now_.mi, now_.s,
                  now_.valid ? "" : " (not set)");
}
static void help() {
    Serial.println("Field watch. Commands:");
    Serial.println("  T 2026-12-29 19:30:00   set the date and time");
    Serial.println("  ?                       print the time");
}
static void pollSerial() {
    static char line[48];
    static int n = 0;
    while (Serial.available()) {
        char c = (char)Serial.read();
        if (c != '\n' && c != '\r') { if (n < (int)sizeof(line) - 1) line[n++] = c; continue; }
        line[n] = 0;
        if (n == 0) continue;
        n = 0;
        DateTime t{};
        if ((line[0] == 'T' || line[0] == 't') &&
            sscanf(line + 1, " %d-%d-%d %d:%d:%d", &t.y, &t.mo, &t.d, &t.h, &t.mi, &t.s) == 6 && t.y >= 2000 && t.y < 2100 &&
            t.mo >= 1 && t.mo <= 12 && t.d >= 1 && t.d <= 31 && t.h >= 0 && t.h < 24 && t.mi >= 0 && t.mi < 60 && t.s >= 0 &&
            t.s < 60) {
            if (rtcWrite(t)) { lastSec = -1; pollClock(); printTime("OK "); }
            else Serial.println("ERR the clock chip didn't answer");
        } else if (line[0] == '?') {
            printTime("");
        } else {
            help();
        }
    }
}

// ------------------------------------------------------------------ touch and tilt
static bool touchDown = false, held = false;
static uint32_t tDown;
static void pollTouch() {
    uint8_t b[5];
    bool down = i2cRead(0x15, 0x02, b, 5) && (b[0] & 0x0F) > 0;
    uint32_t now = millis();
    if (down && !touchDown) { tDown = now; held = false; }
    if (down && !held && now - tDown > 1000) {             // hold: tick <-> sweep
        held = true;
        face.sweep = !face.sweep;
        prefs.putBool("sweep", face.sweep);
    }
    if (!down && touchDown && !held && now - tDown < 500) { // tap: lume view on / off
        face.lume = !face.lume;
        prefs.putBool("lume", face.lume);
    }
    touchDown = down;
}

static bool imuOk = false;
static void imuBegin() {
    uint8_t who = 0;
    if (!i2cRead(0x6B, 0x00, &who, 1) || who != 0x05) return;
    i2cWrite(0x6B, 0x02, 0x40);
    i2cWrite(0x6B, 0x03, 0x15);
    i2cWrite(0x6B, 0x08, 0x01);
    imuOk = true;
}
static void pollTilt() {                    // same axis mapping as esp32/contour
    uint8_t b[6];
    if (!imuOk || !i2cRead(0x6B, 0x35, b, 6)) return;
    int16_t x = (int16_t)(b[0] | (b[1] << 8)), y = (int16_t)(b[2] | (b[3] << 8));
    face.tilt(TILT_X * -y / 8192.f, TILT_Y * x / 8192.f);
}

// ------------------------------------------------------------------ frames
// Core 1 draws one framebuffer while core 0 sends the other to the panel.
static uint16_t *frames[2];
static QueueHandle_t pushes;
static SemaphoreHandle_t free_[2];
static void pushTask(void *) {
    int i;
    for (;;) {
        if (xQueueReceive(pushes, &i, portMAX_DELAY) != pdTRUE) continue;
        gfx->draw16bitBeRGBBitmap(0, 0, frames[i], watch::W, watch::H);
        xSemaphoreGive(free_[i]);
    }
}

static void *psram(size_t n) { return heap_caps_calloc(1, n, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT); }
static void *fast(size_t n) {
    if (heap_caps_get_free_size(MALLOC_CAP_INTERNAL) > n + 100 * 1024) {
        void *p = heap_caps_calloc(1, n, MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
        if (p) return p;
    }
    return psram(n);
}

void setup() {
    Serial.begin(115200);
    Wire.begin(15, 14, 400000);
    releaseResets();
    if (!gfx->begin(PANEL_HZ)) Serial.println("panel did not start");
    gfx->fillScreen(RGB565_BLACK);
    gfx->setBrightness(PANEL_BRIGHTNESS);
    imuBegin();
    prefs.begin("watch", false);
    face.lume = prefs.getBool("lume", false);
    face.sweep = prefs.getBool("sweep", false);

    // the big dial images go to PSRAM; the hand sprites to internal RAM when there's room
    frames[0] = (uint16_t *)psram(sizeof(uint16_t) * watch::W * watch::H);
    frames[1] = (uint16_t *)psram(sizeof(uint16_t) * watch::W * watch::H);
    if (!frames[0] || !frames[1] || !face.begin(fast)) {
        gfx->setTextColor(RGB565_WHITE);
        gfx->setCursor(20, 200);
        gfx->setTextSize(2);
        gfx->println("out of memory (PSRAM?)");
        for (;;) delay(1000);
    }
    face.clear(frames[0]);
    face.clear(frames[1]);

    pollClock();
    if (haveRtc && !now_.valid) {           // never set: start at the classic 10:09 and say so
        DateTime t{2026, 1, 1, 10, 9, 36, true};
        rtcWrite(t);
        Serial.println("The clock wasn't set. Send: T YYYY-MM-DD HH:MM:SS");
    }
    if (!haveRtc) Serial.println("No answer from the clock chip at 0x51; running from the board's timer.");
    help();
    printTime("Now ");

    pushes = xQueueCreate(2, sizeof(int));
    free_[0] = xSemaphoreCreateBinary();
    free_[1] = xSemaphoreCreateBinary();
    xSemaphoreGive(free_[0]);
    xSemaphoreGive(free_[1]);
    xTaskCreatePinnedToCore(pushTask, "push", 4096, nullptr, 2, nullptr, 0);
}

void loop() {
    static int cur = 0, count = 0;
    static uint32_t fpsT = millis(), touchT = 0, tiltT = 0;
    pollSerial();
    pollClock();
    if (millis() - touchT > 20) { pollTouch(); touchT = millis(); }
    if (millis() - tiltT > 30) { pollTilt(); tiltT = millis(); }

    watch::Time t;
    if (haveRtc) {
        t = {now_.h, now_.mi, now_.s, now_.d, fminf((millis() - secStart) / 1000.f, 0.999f)};
    } else {                                // no clock chip: count from 10:09:36 using millis
        uint32_t s = millis() / 1000 + 10 * 3600 + 9 * 60 + 36;
        t = {(int)(s / 3600 % 24), (int)(s / 60 % 60), (int)(s % 60), 1, (millis() % 1000) / 1000.f};
    }

    xSemaphoreTake(free_[cur], portMAX_DELAY);   // wait until the panel has this buffer
    face.render(frames[cur], t);
    xQueueSend(pushes, &cur, portMAX_DELAY);
    cur ^= 1;

    count++;
    if (millis() - fpsT >= 10000) {             // every 10 s, quietly, so the serial page stays readable
        Serial.printf("# %d fps\n", count / 10);
        count = 0;
        fpsT = millis();
    }
}
