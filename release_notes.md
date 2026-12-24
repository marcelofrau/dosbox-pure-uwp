## 🎮 DOSBox Pure UWP 1.1.0.265

Major core sync, frame-pacing & audio overhaul, PUREMENU rendering/transparency fixes, Release build optimizations, and a brand-new built-in HTTP/JSON diagnostics probe server.

---

### 🧩 Upstream DOSBox Pure Sync (`1.0-preview8` + latest)

Synced `extern/dosbox-pure` from `65dd07d5` → `9f829672` (**48 upstream commits**, moved remote to Codeberg):

- **Nuked-SC55 MIDI synthesizer** support (with SC-55 ROMs)
- **Pentium `CMPXCHG8B` instruction** support
- **Unicode filename & path support** in ZIP archives and differencing VHDs
- **2448-byte sector ISO** support and broader `IMGMOUNT` hard-drive detection
- **Faster frequent memory access** via inline helpers + startup/restart speedups
- **Stability & crash fixes** for SoundBlaster save-state reloads, Tandy sound during fast-forward, CD audio fast-forward, small `.IMG` files inside ZIPs, zero-byte batch files, S3 hardware cursor reset, and `Grand Prix 2` keyboard mapping
- **OSD & YML improvements**: volume options in YML, better multi-disk OSD mounting, optional horizontal/vertical mouse axis disable, and CGA/Hercules `.conf` options

---

### 🖥️ In-Game Menu (PUREMENU) — Transparency & Flicker Fixed

- **True menu transparency restored** — `DBPS_SetMenuColorsFromTheme()` now preserves the translucent alpha convention expected by `AlphaBlendFillRect`, so PUREMENU blends cleanly over the live DOS screen using `dosbox_pure_menu_transparency`
- **Eliminated game-vs-menu fighting** — `dbp_osdbuf` is now triple-buffered 1:1 with `dbp_buffers[3]` with race-free sticky fallback, eliminating concurrent overwrite artifacts between the DOSBox render thread and video presentation
- **Clean fullscreen boot OSD** — skips unnecessary nearest-neighbor upscale during fullscreen boot/menu screens

---

### ⚡ Frame Pacing, Audio & Release Performance

- **99.9%+ emulation speed & zero audio blocking** — aligned `GET_THROTTLE_STATE` with `PaceFrame()` at the core's native refresh rate (fixing the 60 Hz / 85.6% cap on 70 Hz DOS modes)
- **Closed-loop Dynamic Rate Control (±0.5% max)** — gently centers the XAudio2 ring around **32 ms** without pitch shift, locking QPC pacing onto the hardware 48 kHz DAC clock (`audio_write_ms` max dropped from `3.11 ms` → `0.02 ms` on Xbox Series)
- **Redesigned XAudio2 ring (`8 × 8 ms = 64 ms`)** — finer granularity, lower steady-state latency (~32 ms vs ~40 ms), lock-free `GetQueuedFrames()`, and fast-refill cushion after boot/loading stalls
- **Fixed double-period sleep bug after heavy frames** — `PaceFrame()` now anchors to `now` when falling behind instead of `now + period`, eliminating post-stall underrun cascades (verified **0 underruns** during 3D racing in *Screamer 2* at 640×480 @ 70 Hz on Xbox)
- **Clean audio pause** — `PauseEmulation()` stops the XAudio2 voice so the ring does not starve while suspended
- **DirectX debug layers disabled by default** — `d3d11_3SDKLayers` and `d2d1debug3` are now opt-in (`ENABLE_DX_DEBUG_LAYERS`), removing debug-layer overhead
- **Explicit Release `/O2` speed flags** — `MaxSpeed`, `AnySuitable` inlining, intrinsics, `FavorSizeOrSpeed=Speed`, and function-level linking enabled in `Release|x64`
- **Removed hot-path log spam & input glitches** — eliminated ~120 lines/s of per-frame `retro_env` debug spam, temporary OSD/input traces, and redundant gamepad reset windows

---

### 🛰️ Built-In HTTP/JSON Diagnostics Probe (Replaces `xb-xray`)

- **Removed `xb-xray` (`extern/uwp-xray-depot`)** — vendored header-only `spdlog` and `nlohmann/json` directly under `dosbox-uwp/ThirdParty/include/`
- **New lightweight `ProbeServer`** (port `9090`, fallback `9090..9099`, zero hot-path overhead) exposing live telemetry over LAN:
  - `GET /health`, `GET /status`, `GET /perf`, `GET /perf/history?n=240`, `POST /perf/reset`
  - `GET /logs?n=100&level=&contains=`, `POST /logs/clear` (1,000-entry in-memory ring sink)
  - `GET /options`, `POST /option` (inspect or tweak core options live)
- Added `.env.template` for local Xbox probe scripts (`.env` stays gitignored)

---

### 🔧 Build & Toolchain

- Updated `PlatformToolset` to **Visual Studio 2026 (`v145`)** and migrated the GitHub Actions release workflow to `windows-2025-vs2026`

---

### 📦 Installation

Install on your Xbox Dev Mode console:

- **Xbox Web Portal** — open your console's Dev Mode home (`https://<xbox-ip>`), upload `dosbox-uwp_1.1.0.265_x64.msix` from the zip (add `Dependencies\x64\Microsoft.VCLibs.x64.14.00.appx` if prompted for a dependency)
- **XB Homebrew Vault** — https://github.com/marcelofrau/xb-homebrew-vault — browse and install straight to the console

> **Note:** Side-loading requires Developer Mode enabled on the console.

---

### 🔗 Links

- [Source Code](https://github.com/marcelofrau/dosbox-pure-uwp/tree/main)
- [DOSBox Pure Core](https://codeberg.org/schelling/dosbox-pure)
- [Libretro](https://www.libretro.com/)

---

**Full Changelog**: https://github.com/marcelofrau/dosbox-pure-uwp/compare/v1.0.0.236...v1.1.0.265
