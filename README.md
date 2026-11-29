# Super Mario Kart NX (`smk-nx`)

A native **Nintendo Switch** (`aarch64-none-elf`, Horizon OS / `libnx`) homebrew port of **Super Mario Kart**, powered by **[crusader290/NeoSMK](https://github.com/crusader290/NeoSMK)** and **`snesrecomp` / `LakeSnes`**, rendering with **native EGL + OpenGL ES 3.0 (`switch-mesa`)** and **`libnx` `audout` (48 kHz audio)**.

---

## Highlights
- **True 16:9 Widescreen (No Stretching)**: PPU widescreen extension columns combined with reconstructed Mode-7 pinhole camera geometry (`16:9` default, switchable live to `16:10` or `4:3`).
- **Locked 60 FPS on Switch**: GPU Mode-7 floor shader (`kFloorFS`), depth-sorted sprite layer, and OpenGL ES 3.0 3D objects running natively on Tegra X1 with automatic **720p handheld / 1080p docked** dynamic scaling.
- **Fullscreen 1P + Configurable Corner Minimap**: Pushes the single-player camera fullscreen with Mario Kart 8-style HUD corner placement and a live-configurable minimap (`Bottom-Right`, `Top-Right`, `Bottom-Left`, `Off`; `50%` / `75%` / `100%` opacity), or toggle back to **Classic Split-Map**.
- **2-Player Local Split-Screen**:
  - **Vertical 16:9 Side-by-Side** (per-player GPU Mode-7 floor + 3D objects + shared compact minimap)
  - **Horizontal Full-Width 16:9** (full-width top/bottom 3D views + shared compact minimap)
  - **Classic 4:3**
- **NeoSMK 3D & Gameplay Enhancements** *(all toggleable live in the QoL Menu)*:
  - Spinning 3D Item Boxes, 3D Coins, 3D Track Walls, and 3D Warp Pipes
  - Mario Kart 8-style HUD layout
  - Mario Kart 64 Mini-Turbo sparks/boosts and MK64 item variants
- **In-Game Switch QoL Menu (`Hold -` for ~450 ms)**:
  - Open anytime without exiting (`Quick Tap -` still sends SNES `SELECT`)
  - Sharp-Bilinear, Nearest, Bilinear, and CRT Scanlines filters + optional FXAA + VSync + FPS / Frame-Time HUD
  - 5 Save State slots (`sdmc:/switch/smk-nx/savestates/`) and automatic battery SRAM (`save.srm`) persistence
  - Built-in HLE DSP-1 (no DSP-1 firmware dump required)

---

## Quick Start (Homebrew Users)

1. Download **`smk-nx.nro`** from the [Releases](https://github.com/Niecks90/supermk-nx/releases) page.
2. Copy `smk-nx.nro` to your Nintendo Switch SD card:
   ```text
   sdmc:/switch/smk-nx/smk-nx.nro
   ```
3. Place your legally dumped NTSC or PAL Super Mario Kart SNES ROM (`.sfc` or `.smc`) alongside it:
   ```text
   sdmc:/switch/smk-nx/smk.sfc
   ```
   *(Any valid `*.sfc` or `*.smc` in `sdmc:/switch/smk-nx/` is detected automatically; if missing, an on-screen instruction prompt explains the exact path.)*
4. Launch **Super Mario Kart NX** from the Homebrew Menu (title takeover or applet mode; title override recommended for full RAM).

### SD Card Runtime Files
Created automatically on first boot under `sdmc:/switch/smk-nx/`:
- `config.ini` — Saved QoL and NeoSMK settings
- `save.srm` — Automatic battery SRAM save
- `savestates/slot_1.state` .. `slot_5.state` — Save states
- `boot.log` — Startup and ROM detection diagnostics log

---

## Controls

Supports 2 local players (`Pad 1` + `Pad 2`: Handheld mode, Pro Controller, or Joy-Con pair). Left analog stick mirrors D-Pad steering cleanly with a calibrated deadzone.

| Action | Switch Natural *(Default)* | Classic SNES |
|---|---|---|
| Steer / Menu Navigation | D-Pad / Left Stick | D-Pad / Left Stick |
| Accelerate / Confirm | **A** | **B** |
| Brake / Reverse / Cancel | **B** | **Y** |
| Use Item | **Y** | **A** |
| Rear-View / HUD | **X** | **X** |
| Hop / Power-Slide | **R / ZR** or **L / ZL** | **R / ZR** or **L / ZL** |
| Start / Pause | **+** | **+** |
| SNES `SELECT` | Quick Tap **-** | Quick Tap **-** |
| **Open / Close QoL Menu** | **Hold - (~450 ms)** | **Hold - (~450 ms)** |

---

## Configuration (`config.ini`)

Settings are saved automatically whenever changed in the QoL Menu:

```ini
view_mode = fullscreen       # fullscreen | classic
aspect_ratio = 16:9          # 16:9 | 16:10 | 4:3
minimap_pos = bottom_right   # bottom_right | top_right | bottom_left | off
minimap_opacity = 75         # 50 | 75 | 100
split_mode = vertical        # vertical | horizontal | classic
video_filter = sharp4x       # sharp4x | nearest | bilinear | crt
fxaa = off                   # on | off
show_fps = off               # on | off
vsync = on                   # on | off
control_scheme = switch_natural  # switch_natural | classic_snes
```

NeoSMK feature flags (`neo_itemboxes`, `neo_coins3d`, `neo_walls3d`, `neo_pipes3d`, `neo_mk8_hud`, `neo_miniturbo`, `neo_items`, `neo_minimap`, `neo_debug_markers`) are persisted alongside the Switch settings in the same file.

---

## Architecture

- [`src/switch/`](src/switch/): Nintendo Switch HAL replacing desktop SDL3/ImGui (`platform_switch.c` EGL + GLES 3.0 + `audout`, `gl_switch.c`, `input_switch.c`, `menu_switch.cpp`, `mp_stub.c`)
- [`src/neosmk_nx/`](src/neosmk_nx/): Switch integrations on top of NeoSMK (`main_nx.c`, `snesrecomp_nx.c`, `renderer_nx.c`, `scene3d_nx.c`, `neo_overlay_nx.c`, `neo_minimap_nx.c`)
- [`src/ui/`](src/ui/): Zero-dependency RGBA8888 bitmap font renderer and QoL overlay menu
- `upstream_neosmk/` *(fetched recursively at build time, not vendored)*: Upstream `crusader290/NeoSMK` + `ext/snesrecomp` + `LakeSnes`

---

## Building from Source

Requires **devkitPro** with `devkitA64`, `libnx`, `switch-mesa`, `switch-libdrm_nouveau`, `switch-cmake`, and `switch-tools`:

```bash
git clone --recursive https://github.com/crusader290/NeoSMK.git upstream_neosmk
chmod +x build_switch.sh
./build_switch.sh build
```

Output binary: `build/smk-nx.nro`.

### Host QoL Config Tests
```bash
cmake -S . -B build_host -DCMAKE_BUILD_TYPE=Release
cmake --build build_host -j"$(nproc)"
ctest --test-dir build_host --output-on-failure
```

---

## Credits & Legal
- **[crusader290/NeoSMK](https://github.com/crusader290/NeoSMK)** — Static recompilation, widescreen Mode-7 reconstruction, 3D objects, and MK64/MK8 enhancements
- **LakeSnes** — Accurate SNES hardware backend & HLE DSP-1
- **devkitPro** (`devkitA64`, `libnx`, `switch-mesa`)

*This repository contains no copyrighted Nintendo ROMs, BIOS/DSP firmware dumps, graphics, or audio assets. Users must provide their own legally dumped Super Mario Kart ROM.*
