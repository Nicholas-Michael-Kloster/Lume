<div align="center">

<p>
  <img src="assets/lume-header.svg" alt="Lume 1.0 - Neural Voice Reader and 5-Band Studio" width="100%" />
</p>

<p>
  <img src="assets/lume-icon.svg" alt="Lume GEM Application Icon" width="88" height="88" />
</p>

# Lume 1.0

**Low-latency open source neural voice reader, multi-format book player, and 5-band parametric equalizer studio for Linux, Ubuntu, Windows, macOS, Android, and iPhone.**

<p>
  <a href="https://github.com/Nicholas-Michael-Kloster/Lume/releases/download/v1.0.0/lume_1.0.0_all.deb"><img src="https://img.shields.io/badge/Ubuntu_%2F_Debian-.deb_Package-f35670?style=for-the-badge" alt="Download Ubuntu Debian .deb" /></a>
  <a href="https://github.com/Nicholas-Michael-Kloster/Lume/releases/download/v1.0.0/lume-v1.0.0-linux.tar.gz"><img src="https://img.shields.io/badge/Linux-Portable_.tar.gz-1e2440?style=for-the-badge" alt="Download Linux tar.gz" /></a>
  <a href="https://github.com/Nicholas-Michael-Kloster/Lume/releases/download/v1.0.0/lume-v1.0.0-windows-x64.zip"><img src="https://img.shields.io/badge/Windows_10%2F11-.zip_Bundle-3b82f6?style=for-the-badge" alt="Download Windows zip" /></a>
</p>
<p>
  <a href="https://github.com/Nicholas-Michael-Kloster/Lume/releases/download/v1.0.0/lume-v1.0.0-macos.zip"><img src="https://img.shields.io/badge/macOS_13%2B-Lume.app_Bundle-111827?style=for-the-badge" alt="Download macOS Lume.app" /></a>
  <a href="https://github.com/Nicholas-Michael-Kloster/Lume/releases/download/v1.0.0/Lume-v1.0.0-android.apk"><img src="https://img.shields.io/badge/Android_8.0%2B-Signed_.apk-059669?style=for-the-badge" alt="Download Android APK" /></a>
  <a href="https://github.com/Nicholas-Michael-Kloster/Lume/releases/download/v1.0.0/lume-v1.0.0-ios-xcode.zip"><img src="https://img.shields.io/badge/iPhone_%2F_iOS_17%2B-Xcode_%2B_Web_App-6c8cff?style=for-the-badge" alt="Download iPhone iOS Xcode Bundle" /></a>
</p>

<p>
  <img src="assets/screenshots/lume-showcase.jpg" alt="Lume 1.0 running across Desktop Reader, 5-Band Parametric Equalizer Studio, and Mobile Reader" width="100%" />
</p>

</div>

---

## Overview

Lume 1.0 reads TXT, PDF, EPUB, and Markdown books or pasted articles aloud with sub-second startup latency and real-time 5-band equalization.

Lume eliminates the long wait after pressing Play on large chapters by splitting prose into a compact `<= 120`-character lead-in sentence followed by a 3-chunk asynchronous lookahead prefetch queue. Speech begins in under half a second even on 50,000-word books, while subsequent sentences synthesize ahead of playback for gapless transitions and live sentence highlighting.

- **Clean Two-Mode Studio GUI (`Reader` | `Studio & EQ`):** Keeps the reading desk uncluttered with a single transport bar, live highlighted sentence tracking, selection reading, slim progress bar, and vertical chapter bookmark strip, while docking the interactive 5-band parametric equalizer, voice search, prosody sliders, and A/B audition tools inside `Studio & EQ`.
- **Six-Platform Native & Web Support:** Ships ready-to-run builds with the faceted **Lume GEM** application icon across **Ubuntu / Debian** (`.deb`), **Linux** (XDG `.desktop` + 9 Hicolor icon sizes + `.tar.gz`), **Windows 10/11** (`Launch Lume.bat` + `.ico` shortcut installer + zero-Python `LumeDesktop.ps1` fallback), **macOS** (`Lume.app` + CoreAudio `afplay` fallback), **Android** (v2/v3-signed `.apk` bridging `android.speech.tts.TextToSpeech` with zero `INTERNET` permission), and **iPhone / iOS** (`Lume.xcodeproj` SwiftUI + `AVSpeechSynthesizer` background audio + offline Home Screen Web App).
- **24 Calibrated Voices & 5-Band Equalizer:** Sculpts Warmth (`120 Hz`), Body (`350 Hz`), Mid (`1.2 kHz`), Presence (`3.2 kHz`), and Air (`9 kHz`) from `-12 dB` to `+12 dB` alongside 10 studio filtergraph presets, optional Zoe x Natasha 44.1 kHz 3D binaural DSP fusion, and epistemic confidence audio cues (`build_trust_lume_cue`).

---

## Screenshots

### Desktop Reader & Docked 5-Band Equalizer Studio

| Reader View (Live Sentence Highlight & Chapter Tabs) | Studio & 5-Band Parametric Equalizer |
|:---:|:---:|
| <img src="assets/screenshots/lume-desktop-reader.png" alt="Lume 1.0 Desktop Reader with live sentence highlight and chapter bookmarks" width="100%" /> | <img src="assets/screenshots/lume-desktop-studio.png" alt="Lume 1.0 Docked 5-Band Parametric Equalizer and Voice Studio" width="100%" /> |

### Mobile App (iPhone / iOS & Android)

<p align="center">
  <img src="assets/screenshots/lume-mobile-pair.png" alt="Lume 1.0 Mobile Reader and 5-Band Touch Equalizer on iPhone and Android" width="92%" />
</p>

---

## Cross-Platform Quick Start

| Platform | Package / Entrypoint | How to Install & Run |
|----------|----------------------|----------------------|
| **Ubuntu / Debian** | [`lume_1.0.0_all.deb`](https://github.com/Nicholas-Michael-Kloster/Lume/releases/download/v1.0.0/lume_1.0.0_all.deb) | Run `sudo dpkg -i lume_1.0.0_all.deb` (or build from source via `bash desktop/linux/build-deb.sh`), then launch **Lume** from the Ubuntu app grid or run `lume-gui`. |
| **Linux (Any Distro)** | `desktop/linux/install-desktop-shortcut.sh` | Run `pip install -e . && bash desktop/linux/install-desktop-shortcut.sh` to install `lume`, `lume-gui`, `Lume.desktop`, and Hicolor GEM icons (`16x16` to `512x512` + SVG). |
| **Windows 10 / 11** | [`lume-v1.0.0-windows-x64.zip`](https://github.com/Nicholas-Michael-Kloster/Lume/releases/download/v1.0.0/lume-v1.0.0-windows-x64.zip) | Double-click `Launch Lume.bat` (launches `lume_gui.py` via `pythonw` or falls back automatically to zero-Python `LumeDesktop.ps1`); run `install-windows-shortcut.ps1` to pin **Lume** with `assets/lume-icon.ico`. |
| **macOS (13+)** | [`lume-v1.0.0-macos.zip`](https://github.com/Nicholas-Michael-Kloster/Lume/releases/download/v1.0.0/lume-v1.0.0-macos.zip) | Unzip and open **`Lume.app`** (streams through `mpv`, `ffplay`, or built-in macOS CoreAudio `/usr/bin/afplay`). |
| **Android (8.0+)** | [`Lume-v1.0.0-android.apk`](https://github.com/Nicholas-Michael-Kloster/Lume/releases/download/v1.0.0/Lume-v1.0.0-android.apk) | Install `Lume-v1.0.0-android.apk` (`research.nuclide.lume`, zero `INTERNET` permission, native `TextToSpeech` bridge, EPUB/TXT picker, and Android `Share -> Lume` support) or build via `bash android/build_apk.sh`. |
| **iPhone / iOS (17+)** | [`lume-v1.0.0-ios-xcode.zip`](https://github.com/Nicholas-Michael-Kloster/Lume/releases/download/v1.0.0/lume-v1.0.0-ios-xcode.zip) | Open `apple/Lume.xcodeproj` in Xcode 16+ (`AVSpeechSynthesizer` with background spoken audio), or open `web/index.html` in Safari and tap **Share -> Add to Home Screen**. |

Build all six release packages and `dist/SHA256SUMS.txt` reproducibly from source:

```bash
python3 desktop/build_packages.py
```

---

## Desktop GUI & Docked 5-Band Studio

```bash
lume-gui
# Pre-load a book or open directly onto the Studio & EQ tab:
lume-gui --book /path/to/book.epub --studio
```

- **Reader Tab:**
  - Press **`▶ Play`** (`Ctrl+Enter` / `Cmd+Enter`) to begin speaking in `< 0.4s`; highlight any passage first to read only that selection.
  - Press **`■ Stop`** (`Esc`) to cut audio immediately (`< 10 ms`) without advancing chapters.
  - Follow the **live highlighted sentence** and slim progress bar across TXT, PDF, EPUB, or Markdown chapter directories.
- **Studio & EQ Tab:**
  - Drag nodes directly on the **5-Band Parametric Equalizer Curve** or adjust the vertical dB faders.
  - Search voices, filter female profiles, set your personal default voice, tune **Pitch**, **Pace**, and **Volume**, and A/B test **Preview Tuned** against **Compare Raw** on the exact same sentence.
  - Export and import shareable `.json` presets; user settings persist automatically in `~/.config/lume/` (Linux/Ubuntu), `%APPDATA%\Lume\` (Windows), or `~/Library/Application Support/Lume/` (macOS).

---

## Command-Line Usage

```bash
# Read text aloud with instant first-sentence streaming and lookahead prefetch
lume "Starlight gathers over the quiet hills."
cat article.txt | lume

# Switch calibrated voice profiles or studio effects
lume -v helen "Hello from Helen."
lume -v zoe -e cathedral "Spacious reverberant playback."
lume -v zoe_noir "It was a rainy Tuesday night downtown."

# Customize pitch, speed, volume, and 5-band EQ (120Hz, 350Hz, 1.2kHz, 3.2kHz, 9kHz)
lume -v zoe -p -6Hz -r "-5%" --eq "2.5,-1.5,0,2,4" "Custom velvet tone."
lume -v aria --eq "warmth=3,air=4" -e fireside "Cozy evening reading."

# Bypass all fine-tuning, EQ, and effects
lume -v helen --raw "Dry unprocessed output."

# Export EQ and effect-processed audio to MP3 or WAV
lume -v zoe -e podcast_pro -o output.mp3 "Save studio-processed audio."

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

## Calibrated Voice Shortcuts & Studio FX

| Shortcut | Locale | Calibrated Character |
|----------|--------|----------------------|
| `zoe` | `en-AU` / 3D | Signature Zoe x Natasha 3D spatial studio voice (default; offline fallback to `zoe-app`) |
| `zoe-app` | Offline 3D | Standalone offline 44.1 kHz Rosenberg-Klatt + Woodworth binaural HRTF voice (`ZoeNative-3D`) |
| `ava` / `emma` / `aria` / `jenny` / `michelle` / `ana` | `en-US` | Pre-tuned US female narrative, broadcast, and conversational profiles |
| `helen` | `en-IE` | Warm Irish storytelling voice |
| `libby` / `sonia` / `maisie` | `en-GB` | Calibrated British female profiles |
| `natasha` / `clara` / `molly` | `en-AU` / `CA` / `NZ` | Australian, Canadian, and New Zealand female profiles |
| `yan` / `neerja` / `asilia` / `ezinne` / `rosa` / `luna` / `imani` / `leah` | Global `en-*` | Calibrated international English female profiles |
| `alex` / `brian` / `guy` / `ryan` / `william` / `connor` | `en-*` | Male voice shortcuts |

| Effect Preset | Filtergraph Character |
|---------------|-----------------------|
| `zoe_velvet` | Warm studio compression with subtle room air |
| `flat` | Clean dry path (5-band EQ still applies unless `--raw` is set) |
| `podcast_pro` | Broadcast dynamics compression and presence articulation |
| `fireside` | Rolled-off highs and low-mid warmth for long reading sessions |
| `cathedral` | Multi-tap spacious reverb for poetry and narrative prose |
| `vintage_radio` | 1940s tube-radio bandpass and tight compression |
| `cyber_holo` | Subtle phaser shimmer and spatial widening |
| `whisper_asmr` | Close intimate dynamics with soft breathy air |
| `vinyl_lofi` | Analog tape rolloff with relaxed dynamics |
| `stage_chorus` | Gentle flanger chorus and soft echo |

---

## Browser Extension & Bookmarklet

- **Chromium Extension (`extension/`):** Load `extension/` as an unpacked extension in Brave, Chrome, Edge, or Chromium. Press `Ctrl+Shift+U` or click the **Lume GEM** toolbar icon to read any webpage aloud with live paragraph highlighting.
- **Bookmarklet (`bookmarklet.txt`):** Paste the single-line `javascript:...` URL from `bookmarklet.txt` into a browser bookmark on desktop or mobile to toggle the floating Lume read-aloud bar on any article.

---

## Repository Layout

```text
Lume/
├── lume.py                 # Low-latency CLI reader with 3-chunk async lookahead prefetch
├── lume_gui.py             # Clean 2-mode Desktop GUI (Reader + docked 5-Band Equalizer Studio)
├── audio_fx.py             # 5-band parametric EQ, 10 FX presets, sentence chunker, OS audio backends
├── tts.py                  # Neural TTS + Zoe x Natasha 44.1 kHz 3D binaural DSP fusion wrapper
├── lume_header.py          # Faceted Lume GEM truecolor terminal banner renderer
├── voice_profiles.json     # 24 calibrated voice profiles, EQ curves, and studio FX filtergraphs
├── assets/                 # Lume GEM SVG, multi-size PNGs (16..512), Windows .ico, and screenshots/
├── desktop/                # Linux XDG, Ubuntu .deb, Windows .bat/.ps1, macOS Lume.app, build_packages.py
├── android/                # Native Android APK source (TextToSpeech bridge, zero INTERNET permission)
├── apple/                  # Xcode iOS/macOS project (AVSpeechSynthesizer) + Swift 6 LumeCore package
├── web/                    # Zero-CDN offline PWA (Web Speech + WebAudio 5-band BiquadFilterNode EQ)
└── extension/              # Manifest V3 Chromium read-aloud browser extension
```

---

## Verification & Tests

```bash
# Python unit, DSP, low-latency chunker, packaging, screenshot, and hygiene suite
python3 -m unittest discover -s . -p "test_*.py" -v

# Swift 6 iOS / macOS LumeCore unit suite
(cd apple/LumeCore && swift test)
```

---

## Scope & License

Released under the **GNU General Public License v3.0** (`GPL-3.0-only`). Open computational research and personal accessibility/workflow software only (`advisory_only=True`, `clinical_action_authorized=False`, `sentience_claimed=False`).
