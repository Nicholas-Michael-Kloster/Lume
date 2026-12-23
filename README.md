<div align="center">

<img src="assets/lume-header.svg" alt="Lume" width="100%" />

# Lume

**Read books, PDFs, and web pages aloud with natural neural voices and a live 5-band equalizer.**

Linux · Windows · macOS · Android · iPhone · Browser

<a href="#download"><strong>Download</strong></a> ·
<a href="#quick-start"><strong>Quick start</strong></a> ·
<a href="#voices"><strong>Voices</strong></a> ·
<a href="#command-line"><strong>Command line</strong></a> ·
<a href="#build-from-source"><strong>Build from source</strong></a>

<img src="assets/screenshots/lume-showcase.jpg" alt="Lume desktop reader, equalizer, and mobile app" width="100%" />

</div>

## What it does

Open a book, paste some text, or pipe in an article, and Lume reads it aloud. You can pause and resume on the same syllable, click any sentence to jump to it, and shape the voice live with a 5-band equalizer while it plays.

- **Reads TXT, Markdown, HTML, PDF, and EPUB**, with EPUB chapters in their proper order.
- **Uses neural voices that run on your own machine** (Kokoro, Kyutai Pocket TTS, Chatterbox, Qwen3-TTS, Orpheus), plus online neural voices and a built-in offline fallback voice.
- **Lets you tune each voice:** drag the five equalizer bands (Warmth, Body, Mid, Presence, Air), add room presets such as Fireside or Cathedral, and save your settings as named profiles.
- **Exports MP3 or WAV**, so you can turn a chapter into an audio file.
- **Runs as a native app:** a C++20 desktop app and CLI, with optional NVIDIA CUDA acceleration and a CPU fallback.

## Download

Download the [latest release (v2.0.0)](https://github.com/Nicholas-Michael-Kloster/Lume/releases/tag/v2.0.0) for your device:

| Platform | File | Install |
| :--- | :--- | :--- |
| Ubuntu / Debian | [`lume_2.0.0_amd64.deb`](https://github.com/Nicholas-Michael-Kloster/Lume/releases/download/v2.0.0/lume_2.0.0_amd64.deb) | `sudo apt install ./lume_2.0.0_amd64.deb`, then open **Lume** |
| Other Linux (x86_64) | [`lume-v2.0.0-linux-x86_64.tar.gz`](https://github.com/Nicholas-Michael-Kloster/Lume/releases/download/v2.0.0/lume-v2.0.0-linux-x86_64.tar.gz) | Extract and run `./bin/lume-gui` |
| Windows 10 / 11 | [`lume-v2.0.0-windows-x64.zip`](https://github.com/Nicholas-Michael-Kloster/Lume/releases/download/v2.0.0/lume-v2.0.0-windows-x64.zip) | Unzip and double-click `Launch Lume.bat` |
| macOS 13+ | [`lume-v2.0.0-macos.zip`](https://github.com/Nicholas-Michael-Kloster/Lume/releases/download/v2.0.0/lume-v2.0.0-macos.zip) | Unzip and open `Lume.app` |
| Android 8.0+ | [`Lume-v2.0.0-android.apk`](https://github.com/Nicholas-Michael-Kloster/Lume/releases/download/v2.0.0/Lume-v2.0.0-android.apk) | Open the `.apk` on your phone |
| iPhone (iOS 17+) | [`lume-v2.0.0-ios-xcode.zip`](https://github.com/Nicholas-Michael-Kloster/Lume/releases/download/v2.0.0/lume-v2.0.0-ios-xcode.zip) | Open `apple/Lume.xcodeproj` in Xcode, or add `web/index.html` to your Home Screen |

Each file has a checksum in [`SHA256SUMS.txt`](https://github.com/Nicholas-Michael-Kloster/Lume/releases/download/v2.0.0/SHA256SUMS.txt). To check a download on Linux or macOS, run `sha256sum -c SHA256SUMS.txt --ignore-missing`.

<details>
<summary><strong>Install with an AI coding agent</strong></summary>

Paste this into any AI coding agent (Claude Code, Codex, Cursor, Gemini CLI, Copilot, Aider, and others) to download, verify, and install Lume for your system:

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

</details>

## Quick start

**Desktop app:** open **Lume** from your app menu, or run `lume-gui`.

| To | Do this |
| :--- | :--- |
| Open a book | **Open** (`Ctrl+O`): TXT, Markdown, HTML, PDF, EPUB, or a folder of chapters |
| Play / pause | **Play** (`Ctrl+Enter`); **Pause** and **Resume** continue from the same syllable |
| Jump to a sentence | Click it, or press `Left` / `Right` |
| Stop | **Stop** (`Esc`) |
| Tune the voice | **Equalizer** (`Ctrl+E`): drag the curve, pick a room preset, adjust pitch, speed, and gain, then **Save** |

**Terminal:**

```bash
lume "Starlight gathers over the quiet hills."
cat article.txt | lume
lume -v helen -e fireside -o chapter1.mp3 < chapter1.txt
```

## Screenshots

| Reader | Equalizer |
| :---: | :---: |
| <img src="assets/screenshots/lume-desktop-reader.png" alt="Lume desktop reader" width="100%" /> | <img src="assets/screenshots/lume-desktop-studio.png" alt="Lume 5-band equalizer with live spectrum" width="100%" /> |

<p align="center">
  <img src="assets/screenshots/lume-mobile-pair.png" alt="Lume on iPhone and Android" width="92%" />
</p>

## Voices

Lume can use several kinds of voices, and you can switch between them at any time with `-v` or the voice picker.

| Type | Examples | Needs internet |
| :--- | :--- | :---: |
| Local neural models | Kokoro-82M, Kyutai Pocket TTS, Chatterbox Turbo, Qwen3-TTS 0.6B, Orpheus 3B | Only to download the model once |
| Online neural voices | `helen`, `aria`, `zoe`, and the full online catalog (`lume --list`) | Yes |
| Built-in fallback | `zoe-app`, an offline synthesized voice | No |
| Android system voices | Your phone's installed TTS voices, filterable by Female / Male | Depends on the voice |

All local models use permissive licenses (Apache 2.0, MIT, or CC BY 4.0). To set them up:

```bash
lume --models                    # show which models are installed and where
lume --download-models all       # or: kokoro, pocket, chatterbox, qwen3, orpheus
lume --list-local                # list every local voice
lume -v "kokoro:af_nicole:50,am_michael:50" "Blend two Kokoro voices 50/50."
```

## Command line

```bash
lume [options] [text ...]
```

| Option | Purpose |
| :--- | :--- |
| `-v, --voice NAME` | Voice, saved profile, or Kokoro blend |
| `-r, --rate` / `-p, --pitch` / `--volume` | Speed (`-10%`), pitch (`-4Hz`), volume (`+10%`) |
| `--eq SPEC` | 5-band EQ in dB: `"2.5,-1.5,0,2,4"` or `"warmth=3,air=4"` |
| `-e, --effect PRESET` | Room preset such as `fireside`, `cathedral`, or `podcast_pro` |
| `--raw` | Skip all EQ and effects |
| `-o, --output FILE` | Save to MP3 or WAV instead of playing |
| `-l, --list`, `--list-local`, `--list-effects` | List voices and presets |
| `--save-profile NAME` | Save the current voice, EQ, and effects as a profile |
| `--tune-voice`, `--set-default` | Save personal settings for a voice, or make it the default |
| `--gpu-info` | Show whether CUDA or the CPU path is active |

Profiles and presets are stored in `~/.config/lume/`.

## Build from source

Requirements: CMake, a C++20 compiler, PortAudio, OpenSSL, libzip, libxml2, X11, Cairo, and Pango. CUDA is optional.

```bash
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release   # uses CUDA automatically if nvcc is installed
cmake --build build -j"$(nproc)"
./build/lume-gui
```

Add `-DLUME_ENABLE_CUDA=OFF` to build for CPU only. To build every release package and its checksums, run `python3 platforms/desktop/build_packages.py`.

### Tests

```bash
ctest --test-dir build --output-on-failure            # C++ and DSP kernel tests
./build/lume-gui --self-test                          # headless GUI check
python3 -m unittest discover -s tests -p "test_*.py"  # packaging and audio tests
(cd platforms/apple/LumeCore && swift test)           # iOS / macOS core tests
```

GitHub Actions runs the C++, Python, and Swift tests on every push.

## Repository layout

```text
src/            C++20 engine, CLI (main_cli.cpp), and desktop GUI (main_gui.cpp)
src/cuda/       GPU audio kernels, shared with the CPU path
include/lume/   C++ headers
python/         Local voice model manager and Python fallback modules
platforms/      desktop/ (deb, Windows, macOS), android/, apple/, web/, extension/
tests/          C++, Python, and audio tests
assets/         Icons and screenshots
voice_profiles.json   Voice profiles, EQ curves, and room presets
```

## License

GPL-3.0-only. See [LICENSE](LICENSE).

Lume is personal reading and accessibility software. It is not a medical device and makes no clinical claims.
