<div align="center">

<p>
  <img src="assets/lume-header.svg" alt="Lume 2.0 - Books, spoken with living warmth" width="100%" />
</p>

<p>
  <a href="#download"><strong>Download</strong></a> &nbsp;·&nbsp;
  <a href="#ai-agent-prompt-download"><strong>AI Agent Prompt</strong></a> &nbsp;·&nbsp;
  <a href="#inside"><strong>Inside</strong></a> &nbsp;·&nbsp;
  <a href="#colophon"><strong>CLI &amp; Source</strong></a>
</p>

<p>
  <img src="assets/lume-brochure-spread.svg" alt="01 Open every chapter in order · 02 Listen without waiting · 03 Shape the voice live" width="100%" />
</p>

</div>

---

## Download

Choose your device and open Lume in one step:

| Device | Direct Package | Start |
| :--- | :--- | :--- |
| **Ubuntu / Debian** | [**Download `lume_2.0.0_amd64.deb`**](https://github.com/Nicholas-Michael-Kloster/Lume/releases/download/v2.0.0/lume_2.0.0_amd64.deb) | `sudo apt install ./lume_2.0.0_amd64.deb` then open **Lume** |
| **Linux (`x86_64`)** | [**Download `lume-v2.0.0-linux-x86_64.tar.gz`**](https://github.com/Nicholas-Michael-Kloster/Lume/releases/download/v2.0.0/lume-v2.0.0-linux-x86_64.tar.gz) | Extract and run `./bin/lume-gui` |
| **Windows 10 / 11** | [**Download `lume-v2.0.0-windows-x64.zip`**](https://github.com/Nicholas-Michael-Kloster/Lume/releases/download/v2.0.0/lume-v2.0.0-windows-x64.zip) | Unzip and double-click `Launch Lume.bat` |
| **macOS 13+** | [**Download `lume-v2.0.0-macos.zip`**](https://github.com/Nicholas-Michael-Kloster/Lume/releases/download/v2.0.0/lume-v2.0.0-macos.zip) | Unzip and open `Lume.app` |
| **Android 8.0+** | [**Download `Lume-v2.0.0-android.apk`**](https://github.com/Nicholas-Michael-Kloster/Lume/releases/download/v2.0.0/Lume-v2.0.0-android.apk) | Open the `.apk` on your phone |
| **iPhone / iOS 17+** | [**Download `lume-v2.0.0-ios-xcode.zip`**](https://github.com/Nicholas-Michael-Kloster/Lume/releases/download/v2.0.0/lume-v2.0.0-ios-xcode.zip) | Open `apple/Lume.xcodeproj` in Xcode or add `web/index.html` to Home Screen |

All packages and checksums: [**Release `v2.0.0` & `SHA256SUMS.txt`**](https://github.com/Nicholas-Michael-Kloster/Lume/releases/tag/v2.0.0)

---

## AI Agent Prompt Download

Click the copy icon in the corner of the box below and paste it into **any AI coding agent** (Antigravity, Claude Code, Codex, Cursor, Windsurf, Gemini CLI, Copilot, Aider) on **Ubuntu, Linux, macOS, or Windows**:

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

## Inside

<p align="center">
  <img src="assets/screenshots/lume-showcase.jpg" alt="Lume 2.0 across Desktop Reader, Five-Band Equalizer, and Mobile Reader" width="100%" />
</p>

| Reader | Five-Band Equalizer |
| :---: | :---: |
| <img src="assets/screenshots/lume-desktop-reader.png" alt="Lume 2.0 Reader view" width="100%" /> | <img src="assets/screenshots/lume-desktop-studio.png" alt="Lume 2.0 Equalizer view" width="100%" /> |

<p align="center">
  <img src="assets/screenshots/lume-mobile-pair.png" alt="Lume 2.0 Mobile Reader and Equalizer" width="90%" />
</p>

---

<a id="colophon"></a>

## Technical Flaps

<details>
<summary><strong>Command-Line Studio &amp; Voices</strong> &nbsp;·&nbsp; speak from terminal, switch 24 voices, export MP3 or WAV</summary>
<br />

```bash
# Speak immediately with 3-sentence lookahead and real-time 44.1 kHz PortAudio EQ
lume "Starlight gathers over the quiet hills."
cat chapter.txt | lume

# Switch voices, room presets, or 100% offline 3D synthesis
lume -v helen "Hello from Helen."
lume -v zoe-app "Offline C++20 44.1 kHz 3D binaural voice."
lume -v zoe -e fireside --eq "warmth=3,air=4" "Evening reading."

# Export processed audio or save a custom preset
lume -v zoe -e podcast_pro -o chapter01.mp3 "Saved studio audio."
lume -v zoe -p -5Hz --eq "2,-1,0,2,4" -e whisper_asmr --save-profile midnight_zoe

# Inspect voices, effects, terminal GEM banner, and active CUDA / AVX2 backend
lume --list-female
lume --list-effects
lume --header
lume --gpu-info
```

</details>

<details>
<summary><strong>Desktop Controls &amp; Shortcuts</strong> &nbsp;·&nbsp; <code>lume-gui</code> keyboard and equalizer reference</summary>
<br />

- **Edit & Paste:** Click anywhere on the page to place the blinking cursor (`Ctrl+V` paste, `Ctrl+A` select all, `Ctrl+O` open book).
- **Listen & Seek:** `Ctrl+Enter` (or `Space` while playing) toggles Play, Pause, and exact-syllable Resume; click any sentence or press `Left` / `Right` to jump; `Esc` stops in `< 6 ms`.
- **Shape Live (`Ctrl+E`):** Switch to **Equalizer** and drag any node (`120 Hz` Warmth, `350 Hz` Body, `1.2 kHz` Mid, `3.2 kHz` Presence, `9 kHz` Air) while watching the live 64-bin spectrum respond behind the curve.

</details>

<details>
<summary><strong>Build From Source (C++20 &amp; Optional CUDA) &amp; Architecture</strong> &nbsp;·&nbsp; CMake, tests, repository map</summary>
<br />

```bash
# Compile native C++20 binaries (auto-enables nvcc CUDA kernels when CUDA Toolkit is present)
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build -j"$(nproc)"

# Run C++20 / CUDA kernel test suite, GUI self-test, and packaging verification
ctest --test-dir build --output-on-failure -V
./build/lume-gui --self-test
python3 -m unittest discover -s . -p "test_*.py" -v

# Build all 6 release packages + dist/SHA256SUMS.txt
python3 desktop/build_packages.py
```

```text
Lume/
├── CMakeLists.txt          # C++20 + auto-detected NVIDIA CUDA & AVX2/FMA build
├── include/lume/           # C++20 headers (audio_engine, book_loader, cuda_dsp, dsp, profiles, tts)
├── src/                    # C++20 engine, CLI (main_cli.cpp), and light Ubuntu GUI (main_gui.cpp)
│   └── cuda/               # Unified __host__/__device__ kernels & nvcc GPU backend
├── tests/test_lume_cpp.cpp # Native C++20 & CUDA kernel unit suite
├── voice_profiles.json     # 24+ calibrated voice profiles, 7 EQ curves, and 11 studio FX presets
├── assets/                 # Brochure SVG plates, light Yaru GEM icons, and screenshots
└── desktop/ android/ apple/ web/ extension/
```

</details>

---

<sub><strong>License &amp; Scope:</strong> GNU General Public License v3.0 (<code>GPL-3.0-only</code>). Open computational research and personal accessibility/workflow software only (<code>advisory_only=True</code>, <code>clinical_action_authorized=False</code>, <code>cure_claim=False</code>, <code>wet_lab_validation_required=True</code>, <code>sentience_claimed=False</code>, <code>zoe_clone_claimed=False</code>, <code>l5_agi_qualified=False</code>).</sub>
