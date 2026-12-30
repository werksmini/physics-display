# Contour on the ESP32-S3 (Waveshare 1.8" AMOLED)

![preview](preview.png)

The bare-bones topo sand table from [TopoVisualzer](https://werksmini.github.io/TopoVisualzer/bare/), ported to the **Waveshare ESP32-S3-Touch-AMOLED-1.8 (V2)**. It shows a contour map, shaded grey from near black in the lows to mid grey on the peaks, with an index line every fifth contour. You sculpt it with a finger and flood it with blue water.

- **Press and hold** to raise the ground under your finger. The brush is wide (about a third of the screen) and smooths as it goes, so you can see what you're shaping around your finger.
- **Tap, then press and hold** to lower it. The board's touch chip only senses one finger, so this replaces the web version's two-finger press.
- **Double-tap** to fill the map with water, halfway between the lowest and highest ground. Double-tap again to drain it.
- **Tilt the board** to pour the water around. The way you're holding it when the water comes on counts as level.

Each boot makes a new random landscape. The hint at the bottom fades out at your first touch.

## Flash it (no tools to install)

1. Plug the board into your computer with a USB-C data cable.
2. In Chrome or Edge, open **https://espressif.github.io/esptool-js/**.
3. Under **Program**, click **Connect** and pick the board's port. On Windows it's usually "USB JTAG/serial debug unit".
4. Set **Flash Address** to `0x0`, choose the file **`firmware/contour-amoled18-v2.bin`**, then click **Program**.
5. When it says it's finished, press the board's reset button, or unplug it and plug it back in.

If Connect can't find the board, hold **BOOT** while plugging it in, then try again.

## Build it yourself

```bash
cd esp32/contour
pio run -t upload          # build and flash
pio device monitor         # fps over USB serial
```

The setup is the same as [Adult Swim](../adult-swim/README.md): Arduino core 3.3 (pioarduino 55.03.313) and Arduino_GFX 1.7.0.

**If the water pours the wrong way**, add `-DTILT_X=-1` (left/right) or `-DTILT_Y=-1` (forward/back) to `build_flags` in `platformio.ini` and rebuild. The motion sensor sits turned 90 degrees from the screen, so its axes are swapped in `main.cpp`.

## How it works

The web version draws in a GPU shader. This board has no GPU, so the same steps run on the CPU:

- **Terrain:** a 92 × 112 heightfield (one value per 4 × 4 pixels), made from 3 octaves of value noise: smoother than the web version, with contours twice as far apart, so it reads on a small screen.
- **Per frame, per grid point:** the contour value, plus how fast it changes per pixel (the shader's `fwidth`), stored as an inverse.
- **Per pixel:** interpolate those with integer adds. The distance to the nearest contour then comes from one multiply, and table lookups give line strength, water tint, the hatch lines and the shoreline. Both cores draw rows. Core 0 also sends each frame to the panel, so the split between them adjusts itself every frame until both cores finish together.
- **Water:** the same virtual-pipe shallow-water model as the web version, on a half-resolution grid (8 × 8 pixel cells), stepped twice per 1/60 s. Each frame, the water's surface is interpolated back onto the fine terrain, so the shoreline follows the contours.

In Espressif's ESP32-S3 emulator, a frame takes about 10 million instructions on dry land and about 18 million with water, plus about 0.5 million per water step. That suggests roughly 25–30 fps dry and 15–20 fps with water on the board. The real numbers are printed over USB serial.

| file | what |
|---|---|
| `src/topo.cpp`, `topo.h` | terrain, water and the renderer (plain C++, no board code) |
| `src/main.cpp` | display, touch, motion sensor, the two-core frame loop |
| `src/hint.h` | the start-up hint, made by `tools/gen_hint.py` |
| `host/main_host.cpp` | desktop test that saves frames as images |
| `bench/bench.cpp` | instruction counts in QEMU (`pio run -e bench`) |
