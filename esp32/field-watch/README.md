# Field watch on the ESP32-S3 (Waveshare 1.8" AMOLED)

![day](preview.png) ![lume](preview_lume.png)

A realistic analog field-watch face for the **Waveshare ESP32-S3-Touch-AMOLED-1.8 (V2)**:
- a black matte dial with raised cream lume numerals, a triangle at 12 and a date window at 3
- arrow-tipped hands with steel facets that catch the light as they turn, and shadows on the dial
- a soft reflection on the crystal that slides as you tilt the board

The time comes from the board's own clock chip.

- **Tap** the screen for the glow-in-the-dark view.
- **Hold a finger on it for a second** to switch between a quartz tick (the default) and a smooth sweep.

Both settings are remembered across restarts.

## Flash it

1. Plug the board in. In Chrome or Edge, open **https://espressif.github.io/esptool-js/** and click **Connect**.
2. Set **Flash Address** to `0x0` (not the default `0x1000`).
3. Choose **`firmware/field-watch-amoled18-v2.bin`**, then click **Program**.
4. Press reset when it's done.

## Set the time

**One click:** open `setclock/index.html` in Chrome or Edge, on the computer the board is plugged into. Click **Connect and set time** and pick the board's port. It sends the computer's time right at the start of a second, so the second hand lines up. Click Disconnect in the flasher first if it's still connected.

**By hand:** in any serial monitor (any baud rate), send:

```
T 2026-12-29 19:30:00
?
```

`T` sets the date and time; `?` prints them.

The clock chip keeps time while the board has power, from USB or a battery on its battery connector. If it loses power entirely, the board starts at 10:09:36 and says so over serial, and you set it again.

## Build it yourself

```bash
cd esp32/field-watch
python3 tools/gen_assets.py     # only if you change the artwork
pio run -t upload
```

The setup is the same as [Adult Swim](../adult-swim/README.md).

## How it works

- **Artwork:** `tools/gen_assets.py` draws the dial at 4x size and shrinks it, for smooth edges:
  - fine grain, light from the top left, and the case's inner wall shading the edge
  - lume numerals with a raised-paint highlight and shadow
  - a glow-in-the-dark version of the dial, plus 31 date-wheel windows
  - each hand as a sprite with five channels: coverage, lume, which facet, a blurred shadow and a blurred glow
- **Each frame:**
  - copy the dial and the date wheel
  - draw each hand's shadow, offset down-right (the seconds hand sits highest, so its shadow falls furthest)
  - rotate and draw each hand with bilinear sampling, both facets shaded from the hand's angle against the light
  - add the centre pin and the crystal reflection
  - core 0 sends each finished frame to the panel while core 1 draws the next
- **Speed:** about 6.5 million instructions per frame in the ESP32-S3 emulator, so roughly 25–30 fps on the board. The fps prints over serial every 10 s.
- **Tick:** the seconds hand snaps to each mark in about 30 ms, overshoots a hair and settles, like a quartz movement.
