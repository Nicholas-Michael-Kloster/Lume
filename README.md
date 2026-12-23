<div align="center">

<p>
  <img src="assets/lume-header.svg" alt="Lume 2.0 - Native C++20 and CUDA Voice Reader and Real-Time 5-Band Equalizer" width="100%" />
</p>

<p>
  <img src="assets/lume-icon.svg" alt="Lume GEM Application Icon" width="84" height="84" />
</p>

# Lume 2.0

**Native C++20 and CUDA neural voice reader, multi-format book player, and real-time 5-band parametric equalizer for Ubuntu, Linux, Windows, macOS, Android, and iPhone.**

<p>
  <a href="https://github.com/Nicholas-Michael-Kloster/Lume/releases/download/v2.0.0/lume_2.0.0_amd64.deb"><img src="https://img.shields.io/badge/Ubuntu_%2F_Debian-C%2B%2B20_.deb-e34560?style=for-the-badge" alt="Download Ubuntu Debian C++20 .deb" /></a>
  <a href="https://github.com/Nicholas-Michael-Kloster/Lume/releases/download/v2.0.0/lume-v2.0.0-linux-x86_64.tar.gz"><img src="https://img.shields.io/badge/Linux_x86__64-Native_.tar.gz-2b2b30?style=for-the-badge" alt="Download Linux tar.gz" /></a>
  <a href="https://github.com/Nicholas-Michael-Kloster/Lume/releases/download/v2.0.0/lume-v2.0.0-windows-x64.zip"><img src="https://img.shields.io/badge/Windows_10%2F11-.zip_Bundle-3b82f6?style=for-the-badge" alt="Download Windows zip" /></a>
</p>
<p>
  <a href="https://github.com/Nicholas-Michael-Kloster/Lume/releases/download/v2.0.0/lume-v2.0.0-macos.zip"><img src="https://img.shields.io/badge/macOS_13%2B-Lume.app_Bundle-1e1e20?style=for-the-badge" alt="Download macOS Lume.app" /></a>
  <a href="https://github.com/Nicholas-Michael-Kloster/Lume/releases/download/v2.0.0/Lume-v2.0.0-android.apk"><img src="https://img.shields.io/badge/Android_8.0%2B-Signed_.apk-059669?style=for-the-badge" alt="Download Android APK" /></a>
  <a href="https://github.com/Nicholas-Michael-Kloster/Lume/releases/download/v2.0.0/lume-v2.0.0-ios-xcode.zip"><img src="https://img.shields.io/badge/iPhone_%2F_iOS_17%2B-Xcode_%2B_Web_App-6366f1?style=for-the-badge" alt="Download iPhone iOS Xcode Bundle" /></a>
</p>

<p>
  <img src="assets/screenshots/lume-showcase.jpg" alt="Lume 2.0 running across the Light Ubuntu Desktop Reader, 5-Band Parametric Equalizer, and Mobile Reader" width="100%" />
</p>

</div>

---

## Overview

Lume 2.0 reads TXT, PDF, EPUB, HTML, and Markdown books aloud in native C++20 with sub-second startup latency, sample-exact pause and resume, and real-time PortAudio 5-band equalization.

Lume 2.0 replaces the Python/Tkinter desktop runtime on Linux and Ubuntu with compiled C++20 ELF executables (`lume`, `lume-gui`, and `lume-header`) built on OpenSSL TLS 1.3 WebSockets, PortAudio 44.1 kHz float32 streaming, `libzip` + `libxml2` OPF-ordered EPUB parsing, and unified CUDA / AVX2 SIMD DSP kernels (`src/cuda/lume_dsp_cuda.cu` and `src/cuda/lume_kernels.cuh`).

- **Zero-Python Native C++20 Runtime & Hybrid CUDA / AVX2 Kernels:** Compiles `src/cuda/lume_dsp_cuda.cu` automatically via `nvcc` when the NVIDIA CUDA Toolkit is present (Turing through Hopper `sm_75..sm_90`) and executes identical `__host__ __device__` (`LUME_HD`) kernel math through AVX2/FMA SIMD on CPU-only workstations (`lume --gpu-info`).
- **Light, Minimal Ubuntu Desktop Interface (`lume-gui`):** Features a single unified light Ubuntu HeaderBar (`Reader | Equalizer` switcher on the left, standalone faceted Ruby GEM centered in the middle, and native circular window controls on the right), an explicit focus ring with a live `500 ms` blinking caret and click-to-cursor placement (`XC_xterm` I-beam cursor), and tear-free double-buffered X11 + Cairo/Pango rendering marshaled over a Linux `eventfd`.
- **Real-Time 5-Band Parametric Equalizer & Live 64-Bin Spectrum:** Processes audio inside a persistent `256`-frame (`5.8 ms`) PortAudio stream using Direct Form II Transposed RBJ biquad filters with 1-pole click-free smoothing. Dragging any node along the 5-band frequency response curve shapes live playback immediately while a 64-bin logarithmic Goertzel spectrum analyzer renders behind the curve at 60 FPS.
- **Multi-Tier Offline Voice Failover:** Connects directly to neural voices over C++20 OpenSSL TLS 1.3 (`Sec-MS-GEC` v2), bridges local loopback Kokoro-82M (`127.0.0.1:8766`), and falls back automatically to a built-in C++20 44.1 kHz Rosenberg-Klatt 5-formant + Woodworth 3D binaural synthesizer (`ZoeNative-3D`) when offline.

---

## Screenshots

### Light Ubuntu C++20 Desktop Reader & Real-Time 5-Band Equalizer

| Reader View (Focus Ring, Live Caret & Clickable Sentences) | Equalizer View (5-Band Parametric Curve & Live Spectrum) |
|:---:|:---:|
| <img src="assets/screenshots/lume-desktop-reader.png" alt="Lume 2.0 Light Ubuntu C++20 Desktop Reader with centered GEM header, focus ring, and blinking text cursor" width="100%" /> | <img src="assets/screenshots/lume-desktop-studio.png" alt="Lume 2.0 Light Ubuntu C++20 5-Band Parametric Equalizer" width="100%" /> |

### Mobile App (iPhone / iOS & Android)

<p align="center">
  <img src="assets/screenshots/lume-mobile-pair.png" alt="Lume 2.0 Light Mobile Reader and 5-Band Touch Equalizer on iPhone and Android" width="92%" />
</p>

---

## Building From Source (C++20 & Optional CUDA)

```bash
# Configure and compile native C++20 binaries (auto-enables CUDA if nvcc is installed)
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build -j"$(nproc)"

# Run C++20 & unified CUDA/AVX2 kernel unit suite and GUI self-test
ctest --test-dir build --output-on-failure -V
./build/lume-gui --self-test
./build/lume --gpu-info

# Install desktop launchers, Hicolor GEM icons, and ~/bin entrypoints
bash desktop/linux/install-desktop-shortcut.sh
```

To force CPU-only AVX2 compilation on a host with `nvcc` installed, pass `-DLUME_ENABLE_CUDA=OFF` to `cmake`.

---

## Cross-Platform Quick Start

| Platform | Package / Entrypoint | How to Install & Run |
|----------|----------------------|----------------------|
| **Ubuntu / Debian** | [`lume_2.0.0_amd64.deb`](https://github.com/Nicholas-Michael-Kloster/Lume/releases/download/v2.0.0/lume_2.0.0_amd64.deb) | Run `sudo apt install ./lume_2.0.0_amd64.deb` (or build via `bash desktop/linux/build-deb.sh`), then launch **Lume** from the Ubuntu app grid/dock or run `lume-gui`. Zero Python runtime required. |
| **Linux (`x86_64`)** | [`lume-v2.0.0-linux-x86_64.tar.gz`](https://github.com/Nicholas-Michael-Kloster/Lume/releases/download/v2.0.0/lume-v2.0.0-linux-x86_64.tar.gz) | Extract and run `./bin/lume-gui` or `bash desktop/linux/install-desktop-shortcut.sh`. |
| **Windows 10 / 11** | [`lume-v2.0.0-windows-x64.zip`](https://github.com/Nicholas-Michael-Kloster/Lume/releases/download/v2.0.0/lume-v2.0.0-windows-x64.zip) | Build with CMake + MSVC/MinGW or double-click `Launch Lume.bat` (auto-falls back to zero-dependency `LumeDesktop.ps1`); run `install-windows-shortcut.ps1` to pin **Lume**. |
| **macOS (13+)** | [`lume-v2.0.0-macos.zip`](https://github.com/Nicholas-Michael-Kloster/Lume/releases/download/v2.0.0/lume-v2.0.0-macos.zip) | Unzip and open **`Lume.app`** or build native binaries via `cmake -S . -B build`. |
| **Android (8.0+)** | [`Lume-v2.0.0-android.apk`](https://github.com/Nicholas-Michael-Kloster/Lume/releases/download/v2.0.0/Lume-v2.0.0-android.apk) | Install `Lume-v2.0.0-android.apk` (`research.nuclide.lume`, zero `INTERNET` permission, native `TextToSpeech` bridge, OPF-ordered EPUB picker, and `Share -> Lume` support). |
| **iPhone / iOS (17+)** | [`lume-v2.0.0-ios-xcode.zip`](https://github.com/Nicholas-Michael-Kloster/Lume/releases/download/v2.0.0/lume-v2.0.0-ios-xcode.zip) | Open `apple/Lume.xcodeproj` in Xcode 16+ (`AVSpeechSynthesizer` background audio) or add `web/index.html` to the Home Screen. |

Build all six release packages and `dist/SHA256SUMS.txt` reproducibly from source:

```bash
python3 desktop/build_packages.py
```

---

## Native C++20 Desktop GUI (`lume-gui`)

```bash
lume-gui
lume-gui --book /path/to/book.epub --studio
lume-gui --self-test
lume-gui --render-screenshots reader.png studio.png
```

- **Reader View:**
  - Click anywhere inside the white paper card to place the blinking cursor (with native `XC_xterm` I-beam pointer and ruby focus ring), type directly, or use `Ctrl+V` (paste) and `Ctrl+A` (select all).
  - Press **`Play`** (`Ctrl+Enter` or `Space` while playing) to speak in `< 0.4s`; press **`Pause`** to freeze the exact audio sample cursor and **`Resume`** from the same syllable.
  - Click any sentence during playback or press `Left` / `Right` (`<` / `>`) to jump directly to that sentence; press **`Stop`** (`Esc`) to halt audio in `< 6 ms`.
  - Click **`Open`** (`Ctrl+O`) to load TXT, Markdown, HTML, PDF, chapter folders (`~/VDT/books`), or EPUB archives ordered accurately by OPF `<spine>`.
- **Equalizer View (`Ctrl+E`):**
  - Drag any of the five control nodes directly on the **5-Band Parametric Equalizer Curve** (`Warmth 120 Hz`, `Body 350 Hz`, `Mid 1.2 kHz`, `Presence 3.2 kHz`, `Air 9 kHz`) while watching the **Live 64-Bin Spectrum** respond behind the curve in real time.
  - Switch calibrated voices, EQ curves, and studio space presets (`Zoe 3D Binaural Master`, `Zoe's Velvet Studio`, `Podcast Pro`, `Fireside`, `Cathedral`, and more), toggle the live DSP pill switch mid-sentence, adjust `Pitch`, `Speed`, and `Gain`, audition with **`Preview`**, and persist named presets with **`Save`** (`~/.config/lume/`).

---

## Command-Line Usage

```bash
# Instant lead-in sentence streaming with 3-chunk lookahead prefetch and real-time PortAudio DSP
lume "Starlight gathers over the quiet hills."
cat article.txt | lume

# Inspect active C++20 CUDA or AVX2 SIMD compute backend
lume --gpu-info

# Switch calibrated voice profiles, local Kokoro (:8766), offline C++20 3D voice, or studio FX
lume -v helen "Hello from Helen."
lume -v zoe-app "100% offline C++20 44.1 kHz Rosenberg-Klatt 3D voice."
lume -v kokoro "Local loopback Kokoro studio synthesis."
lume -v zoe -e cathedral "Spacious Schroeder reverberant playback."

# Customize pitch, speed, volume, and 5-band EQ (120Hz, 350Hz, 1.2kHz, 3.2kHz, 9kHz)
lume -v zoe -p -6Hz -r "-5%" --eq "2.5,-1.5,0,2,4" "Custom velvet tone."
lume -v aria --eq "warmth=3,air=4" -e fireside "Cozy evening reading."
lume -v helen --raw "Dry unprocessed output."

# Export C++20 EQ and effect-processed audio to MP3 or WAV
lume -v zoe -e podcast_pro -o output.mp3 "Save studio-processed audio."
lume -v zoe-app -e zoe_3d_master -o offline_3d.wav "Offline stereo WAV export."

# Inspect terminal GEM header, voices, calibrated profiles, and effects
lume --header
lume --list
lume --list-female
lume --list-effects

# Persist custom profiles or personal voice overrides
lume -v zoe -p -5Hz --eq "2,-1,0,2,4" -e whisper_asmr --save-profile midnight_zoe
lume -v helen -p -2Hz -e fireside --tune-voice
lume -v helen --set-default
```

---

## Repository Layout

```text
Lume/
├── CMakeLists.txt          # C++20 + auto-detected NVIDIA CUDA & AVX2/FMA build configuration
├── include/lume/           # C++20 public headers (json, profiles, cuda_dsp, dsp, tts, audio_engine, book_loader, header)
├── src/                    # C++20 core implementation, CLI (main_cli.cpp), and light Ubuntu X11/Cairo/Pango GUI (main_gui.cpp)
│   └── cuda/               # Unified __host__/__device__ kernels (lume_kernels.cuh) & nvcc GPU backend (lume_dsp_cuda.cu)
├── tests/test_lume_cpp.cpp # Native C++20 & CUDA kernel unit suite (JSON, chunker, Sec-MS-GEC, 64-bin spectrum, DSP, EPUB spine)
├── voice_profiles.json     # 24+ calibrated voice profiles, 7 EQ curves, and 11 studio FX presets
├── assets/                 # Light Ubuntu Yaru GEM SVG, multi-size PNGs (16..512), Windows .ico, and screenshots/
├── desktop/                # Linux XDG, Ubuntu amd64 .deb, Windows .bat/.ps1, macOS Lume.app, build_packages.py
├── android/                # Native Android APK source (TextToSpeech bridge, zero INTERNET permission)
├── apple/                  # Xcode iOS/macOS project (AVSpeechSynthesizer) + Swift 6 LumeCore package
├── web/                    # Zero-CDN offline PWA (OPF-ordered EPUB + WebAudio 5-band BiquadFilterNode EQ)
└── extension/              # Manifest V3 Chromium read-aloud browser extension
```

---

## Verification & Tests

```bash
# 1. Native C++20 & unified CUDA/AVX2 kernel unit suite + GUI self-test
ctest --test-dir build --output-on-failure -V
./build/lume-gui --self-test

# 2. End-to-end packaging, DSP filtergraph, icon, and zero-em-dash hygiene suite
python3 -m unittest discover -s . -p "test_*.py" -v

# 3. Swift 6 iOS / macOS LumeCore unit suite
(cd apple/LumeCore && swift test)
```

---

## Scope & License

Released under the **GNU General Public License v3.0** (`GPL-3.0-only`). Open computational research and personal accessibility/workflow software only (`advisory_only=True`, `clinical_action_authorized=False`, `cure_claim=False`, `wet_lab_validation_required=True`, `sentience_claimed=False`, `zoe_clone_claimed=False`, `l5_agi_qualified=False`).
