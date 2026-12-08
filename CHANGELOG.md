# Changelog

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

