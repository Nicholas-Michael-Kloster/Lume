<div align="center">

<p>
  <img src="assets/lume-header.svg" alt="Lume 2.0 - Native C++20 and CUDA Voice Reader and Real-Time 5-Band Equalizer" width="100%" />
</p>

<p>
  <img src="assets/lume-icon.svg" alt="Lume GEM Application Icon" width="84" height="84" />
</p>

# Lume 2.0

**Native C++20 and CUDA voice reader, book player, and real-time 5-band parametric equalizer for Ubuntu, Linux, Windows, macOS, Android, and iPhone.**

<p>
  <a href="#download"><strong>Download</strong></a> ·
  <a href="#ai-agent-prompt-download"><strong>AI Agent Prompt Download</strong></a> ·
  <a href="#screenshots"><strong>Screenshots</strong></a> ·
  <a href="#command-line-usage"><strong>CLI Usage</strong></a> ·
  <a href="#building-from-source-c20--optional-cuda"><strong>Build From Source</strong></a>
</p>

<p>
  <img src="assets/screenshots/lume-showcase.jpg" alt="Lume 2.0 running across the Light Ubuntu Desktop Reader, 5-Band Parametric Equalizer, and Mobile Reader" width="100%" />
</p>

</div>

---

## Download

Pick your device below to download the ready-to-run `v2.0.0` release directly:

| Platform | Direct Download | Run It |
| :--- | :--- | :--- |
| **Ubuntu / Debian** | [**Download `lume_2.0.0_amd64.deb`**](https://github.com/Nicholas-Michael-Kloster/Lume/releases/download/v2.0.0/lume_2.0.0_amd64.deb) | `sudo apt install ./lume_2.0.0_amd64.deb` then open **Lume** |
| **Linux (`x86_64`)** | [**Download `lume-v2.0.0-linux-x86_64.tar.gz`**](https://github.com/Nicholas-Michael-Kloster/Lume/releases/download/v2.0.0/lume-v2.0.0-linux-x86_64.tar.gz) | Extract and run `./bin/lume-gui` |
| **Windows 10 / 11** | [**Download `lume-v2.0.0-windows-x64.zip`**](https://github.com/Nicholas-Michael-Kloster/Lume/releases/download/v2.0.0/lume-v2.0.0-windows-x64.zip) | Unzip and double-click `Launch Lume.bat` |
| **macOS 13+** | [**Download `lume-v2.0.0-macos.zip`**](https://github.com/Nicholas-Michael-Kloster/Lume/releases/download/v2.0.0/lume-v2.0.0-macos.zip) | Unzip and open `Lume.app` |
| **Android 8.0+** | [**Download `Lume-v2.0.0-android.apk`**](https://github.com/Nicholas-Michael-Kloster/Lume/releases/download/v2.0.0/Lume-v2.0.0-android.apk) | Open the `.apk` on your phone to install |
| **iPhone / iOS 17+** | [**Download `lume-v2.0.0-ios-xcode.zip`**](https://github.com/Nicholas-Michael-Kloster/Lume/releases/download/v2.0.0/lume-v2.0.0-ios-xcode.zip) | Open `apple/Lume.xcodeproj` in Xcode or add `web/index.html` to Home Screen |

All release files and cryptographic checksums: [**GitHub Release `v2.0.0` & `SHA256SUMS.txt`**](https://github.com/Nicholas-Michael-Kloster/Lume/releases/tag/v2.0.0)

---

## AI Agent Prompt Download

Copy the prompt below (click the copy icon in the top-right corner of the box) and paste it into **any AI coding agent** (Antigravity, Claude Code, Codex, Cursor, Windsurf, Gemini CLI, Copilot, Aider) on **Linux, Ubuntu, macOS, or Windows**. The agent will detect your system, verify the SHA-256 checksum, install Lume 2.0, and launch it for you:

```text
Download, verify, install, and launch Lume v2.0.0 from https://github.com/Nicholas-Michael-Kloster/Lume on my machine:

1. Detect my operating system and CPU architecture.
2. Fetch https://github.com/Nicholas-Michael-Kloster/Lume/releases/download/v2.0.0/SHA256SUMS.txt and download the matching v2.0.0 package from https://github.com/Nicholas-Michael-Kloster/Lume/releases/download/v2.0.0/ :
   - Ubuntu / Debian (x86_64): lume_2.0.0_amd64.deb
   - Other Linux (x86_64): lume-v2.0.0-linux-x86_64.tar.gz
   - Windows 10/11 (x64): lume-v2.0.0-windows-x64.zip
   - macOS 13+: lume-v2.0.0-macos.zip
   (If my machine is Linux ARM64 or has NVIDIA nvcc and I want native CUDA compilation, clone https://github.com/Nicholas-Michael-Kloster/Lume.git and build with: cmake -S . -B build -DCMAKE_BUILD_TYPE=Release && cmake --build build -j)
3. Verify the downloaded archive's SHA-256 hash against SHA256SUMS.txt before installing. Stop if the checksum does not match.
4. Install and wire shortcuts cleanly for my OS:
   - Ubuntu / Debian: install lume_2.0.0_amd64.deb via apt so /usr/bin/lume and /usr/bin/lume-gui are on PATH.
   - Other Linux: extract lume-v2.0.0-linux-x86_64.tar.gz to ~/.local/share/lume and run bash desktop/linux/install-desktop-shortcut.sh (or symlink bin/lume and bin/lume-gui into ~/.local/bin).
   - macOS: unzip lume-v2.0.0-macos.zip and move Lume.app into ~/Applications (or /Applications).
   - Windows: extract lume-v2.0.0-windows-x64.zip to $env:LOCALAPPDATA\Lume and run powershell -ExecutionPolicy Bypass -File desktop\windows\install-windows-shortcut.ps1.
5. Run a quick verification check (lume-gui --self-test or Launch Lume) and open the Lume desktop app for me.
```

---

## Overview

Lume 2.0 reads TXT, PDF, EPUB, HTML, and Markdown books aloud in native C++20 with sub-second startup latency, sample-exact pause and resume, and real-time PortAudio 5-band equalization.

Lume 2.0 replaces the Python/Tkinter desktop runtime on Linux and Ubuntu with compiled C++20 ELF executables (`lume`, `lume-gui`, and `lume-header`) built on OpenSSL TLS 1.3 WebSockets, PortAudio 44.1 kHz float32 streaming, `libzip` + `libxml2` OPF-ordered EPUB parsing, and unified CUDA / AVX2 SIMD DSP kernels (`src/cuda/lume_dsp_cuda.cu` and `src/cuda/lume_kernels.cuh`).

- **Zero-Python Native C++20 Runtime & Hybrid CUDA / AVX2 Kernels:** Compiles `src/cuda/lume_dsp_cuda.cu` automatically via `nvcc` when the NVIDIA CUDA Toolkit is present (Turing through Hopper `sm_75..sm_90`) and executes identical `__host__ __device__` (`LUME_HD`) kernel math through AVX2/FMA SIMD on CPU-only workstations (`lume --gpu-info`).
- **Light, Minimal Ubuntu Desktop Interface (`lume-gui`):** Features a single unified light Ubuntu HeaderBar (`Reader | Equalizer` switcher on the left, standalone faceted Ruby GEM centered in the middle, and native circular window controls on the right), an explicit focus ring with a live `500 ms` blinking caret and click-to-cursor placement (`XC_xterm` I-beam cursor), and tear-free double-buffered X11 + Cairo/Pango rendering marshaled over a Linux `eventfd`.
- **Real-Time 5-Band Parametric Equalizer & Live 64-Bin Spectrum:** Processes audio inside a persistent `256`-frame (`5.8 ms`) PortAudio stream using Direct Form II Transposed RBJ biquad filters with 1-pole click-free smoothing. Dragging any node along the 5-band frequency response curve shapes live playback immediately while a 64-bin logarithmic Goertzel spectrum analyzer renders behind the curve at 60 FPS.
- **Multi-Tier Open-Weight Offline Voices & Live Kokoro Blending:** Supports five clean-license local neural TTS families (`Kokoro-82M` Apache 2.0 with 54+ presets and live `[510, 1, 256]` voice blending such as `kokoro:af_nicole:50,am_michael:50`, `Kyutai Pocket TTS v4` MIT/CC BY 4.0, `Chatterbox Turbo ONNX` MIT with `[laugh]`/`[chuckle]`/`[cough]` cues, `Qwen3-TTS 0.6B CustomVoice` Apache 2.0, and `Orpheus 3B Q4_K_M GGUF + SNAC ONNX` Apache 2.0), accelerated by an auto-spawning warm loopback daemon (`127.0.0.1:8779`, auto idle-exit) for fast Kokoro/Pocket synthesis, RAM-guarded `bfloat16` / 4-thread heavy workers, immediate `< 150 ms` process-group cancellation on Stop or voice switch, plus local loopback Kokoro-82M (`127.0.0.1:8766`), C++20 OpenSSL TLS 1.3 neural voices, and built-in 44.1 kHz Rosenberg-Klatt 3D synthesis (`ZoeNative-3D`).
- **Android 8.0+ Named Voices, Gender Filter & Built-In Fallback:** `MainActivity.java` synchronizes Android `TextToSpeech` voice catalogs asynchronously across cold starts, retries delayed engine metadata caches, assigns human names with explicit `Female` / `Male` labels grouped offline-first (`All | Female | Male` filter pill), exposes one-tap Android TTS Settings, and pairs with named WebAudio offline fallback voices (`Zoe Built-in (Female)` and `Atlas Built-in (Male)`) routed through the 5-band equalizer.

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

# Inspect terminal GEM header, voices, calibrated profiles, open-weight local models, and effects
lume --models
lume --download-models all
lume --list-local
lume -v velvet "Lume Velvet Apache 2.0 Kokoro blend running locally."
lume -v "kokoro:af_nicole:50,am_michael:50" "Custom 50/50 on-the-fly Kokoro blend."
lume -v alba "Kyutai Pocket TTS v4 running locally on CPU."
lume -v chatterbox "Chatterbox Turbo ONNX [chuckle] running on CPU."
lume -v serena "Qwen3-TTS 0.6B CustomVoice speaking locally."
lume -v tara "Orpheus 3B GGUF decoded with SNAC 24 kHz ONNX."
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

## Building From Source (C++20 & Optional CUDA)

```bash
# Configure and compile native C++20 binaries (auto-enables CUDA if nvcc is installed)
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build -j"$(nproc)"

# Run C++20 & unified CUDA/AVX2 kernel unit suite and GUI self-test
ctest --test-dir build --output-on-failure -V
./build/lume-gui --self-test
./build/lume --gpu-info

# Build all 6 cross-platform release packages + dist/SHA256SUMS.txt
python3 desktop/build_packages.py
```

To force CPU-only AVX2 compilation on a host with `nvcc` installed, pass `-DLUME_ENABLE_CUDA=OFF` to `cmake`.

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
