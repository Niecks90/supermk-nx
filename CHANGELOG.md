# Changelog

## [0.2.1] - 2026-12-13

### Fixed
- **Audio resampling & NTSC/PAL pacing:** Implemented cross-packet linear interpolation (`32040 Hz` LakeSnes DSP to `48000 Hz` Switch `audout`) with dynamic DSP ring draining (`drain_audio`) and exact hardware tick limiting (`60.0988 Hz` NTSC / `50.0070 Hz` PAL), fixing audio clicks, pitch drift, and fast-forward speed issues.
- **Controller mapping & config safety:** Added `Switch Natural` (`A` = Accelerate, `B` = Brake, `X/L/ZL` = Use Item, `Y` = Rear View, `R/ZR` = Hop/Drift) and `Classic SNES` presets with safe fallback handling for older config files.
- **Rendering stability:** Restored clean PPU/GLES3 baseline on Horizon OS and Ryujinx, resolving boot black screens and sprite clipping regressions.

All notable changes to this project will be documented in this file.
## [0.2.0] - 2026-12-08
### Added
- True 1P fullscreen Mode 7 rendering (eliminating the classic 50/50 split) with compact corner minimap options.
- Multiple 2P split-screen layout modes (Vertical 16:9, Horizontal Full-Width, Classic 4:3).
- In-game QoL Overlay Menu (hold `-` for ~450 ms) with 5 save-state slots, video filters, and display/3D toggles (3D enhancements disabled by default for optimal performance).
- Native Nintendo Switch `libnx` + EGL/GLES 3.0 (`switch-mesa`) + `audout` 48 kHz audio backend.

### Fixed
- Resolved PPU scanline rasterization bottlenecks and Mode 7 widescreen viewport framing on handheld (720p) and docked (1080p) modes.
- Fixed race HUD visibility, bottom-screen sprite clipping, and sprite overlap rendering.

