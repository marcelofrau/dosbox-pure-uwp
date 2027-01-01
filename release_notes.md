## 🎮 DOSBox Pure Unleashed 1.2.0.270

A new feature release adding `dosboxpure:` URI activation, stronger host-side test coverage, and a modernized workflow for building, running, and managing Xbox/PC deployments.

---

### ✨ Added

- Added `dosboxpure:` protocol activation for launching games through `dosboxpure:?cmd=<command line>&launchOnExit=<frontend URI>`, including LaunchPass/RetroPass-style return support and `forceExit`. See [the URI protocol contract](docs/URI_PROTOCOL.md) for percent-encoding, accepted command forms, warm-activation behavior and limitations.
- Added host unit tests for protocol parsing, probe responses, file browsing, log rings, settings management, and configuration overrides.
- Added CI coverage, LLVM coverage reporting, and automated test execution on GitHub Actions.
- Added unified PowerShell workflows for local builds, PC launch, Xbox deployment, and Xbox Dev Mode management.

### 🔧 Changed

- Modernized build, deployment, run, and console-control scripts with clearer configuration, diagnostics, and failure handling.
- Updated CI to prefer the Visual Studio 2026 LLVM toolchain while allowing the required STL version compatibility setting.
- Added `.env` templates and safer ignore rules for local Xbox configuration and generated deployment files.

### 🛠️ Developer Experience

- Refactored helpers for file browsing and diagnostics so key behavior can be exercised by host-side tests.
- Added independent test shims and a dedicated test script for fast verification without a full UWP build.
- Expanded automation for packaging, installing, launching, stopping, and inspecting the Xbox build.

---

### 📦 Installation

Install on an Xbox in Developer Mode:

1. Download `dosbox-uwp_1.2.0.270_x64.zip`.
2. Extract the archive.
3. Open your console's Developer Mode web portal and upload the included MSIX.
4. Install `Dependencies\x64\Microsoft.VCLibs.x64.14.00.appx` if prompted.

> **Note:** Side-loading requires Developer Mode to be enabled on the target Windows or Xbox device.

---

### 🔗 Links

- [Source Code](https://github.com/marcelofrau/dosbox-pure-uwp/tree/main)
- [DOSBox Pure Core](https://codeberg.org/schelling/dosbox-pure)
- [Libretro](https://www.libretro.com/)
- [XB Homebrew Vault](https://github.com/marcelofrau/xb-homebrew-vault)

---

**Full Changelog**: https://github.com/marcelofrau/dosbox-pure-uwp/compare/v1.1.0.265...v1.2.0.270
