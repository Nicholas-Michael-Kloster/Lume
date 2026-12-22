<p align="center">
  <img src="assets/lume-header.svg" alt="Lume 1.0 - Neural Voice Reader and 5-Band Studio" width="100%" />
</p>

<p align="center">
  <img src="assets/lume-icon.svg" alt="Lume GEM Application Icon" width="96" height="96" />
</p>

# Lume 1.0

Lume 1.0 is an open source, low-latency neural text-to-speech application, multi-format book reader, and 5-band equalizer voice studio for **Linux, Ubuntu, Windows, macOS, Android, and iPhone (iOS)**.

Lume eliminates startup delay on long books by splitting chapter prose into a compact `<= 120`-character lead-in sentence followed by a 3-chunk asynchronous lookahead prefetch queue. First audio begins in under half a second even on 50,000-word books, while subsequent sentences stream back-to-back with live active-sentence highlighting and zero inter-sentence synthesis gaps.

- **Clean Two-Mode Studio GUI (`Reader` | `Studio & EQ`):** Keeps the reading canvas uncluttered with one transport bar, live sentence highlighting, selection reading, and a vertical chapter bookmark bar, while docking the interactive 5-band EQ curve canvas, prosody faders, voice search, and A/B audition tools in the `Studio & EQ` tab.
- **Six-Platform Support with the Lume GEM Icon:** Ships native installers and bundles for **Ubuntu / Debian** (`.deb`), **Linux** (XDG `.desktop` + Hicolor icons + `.tar.gz`), **Windows 10/11** (`.zip` with `.ico` Start Menu shortcut and zero-Python Edge WebView fallback), **macOS** (`Lume.app` bundle with CoreAudio `afplay` fallback), **Android** (signed offline `.apk` bridging `android.speech.tts.TextToSpeech`), and **iPhone / iPad** (`Lume.xcodeproj` SwiftUI + `WKWebView` + `AVSpeechSynthesizer` background audio + offline Home Screen Web App).
- **24 Calibrated Voices & 5-Band Equalizer:** Shapes Warmth (`120 Hz`), Body (`350 Hz`), Mid (`1.2 kHz`), Presence (`3.2 kHz`), and Air (`9 kHz`) across `-12 dB` to `+12 dB` alongside 10 audio filtergraph presets, optional Zoe x Natasha 44.1 kHz 3D binaural DSP fusion, and epistemic confidence cues (`build_trust_lume_cue`).

---

## Cross-Platform Quick Start

| Platform | Artifact / Entrypoint | How to Install & Run |
|----------|-----------------------|----------------------|
| **Ubuntu / Debian** | `dist/lume_1.0.0_all.deb` | `bash desktop/linux/build-deb.sh && sudo dpkg -i dist/lume_1.0.0_all.deb` then launch **Lume** from the Ubuntu app grid or run `lume-gui`. |
| **Linux (Any Distro)** | `desktop/linux/install-desktop-shortcut.sh` | `pip install -e . && bash desktop/linux/install-desktop-shortcut.sh` installs `lume`, `lume-gui`, `Lume.desktop`, and 9 Hicolor GEM icon sizes (`16x16` to `512x512` + SVG). |
| **Windows 10 / 11** | `desktop/windows/Launch Lume.bat` | Double-click `Launch Lume.bat` (runs `lume_gui.py` via `pythonw` or falls back automatically to zero-Python `LumeDesktop.ps1`); run `install-windows-shortcut.ps1` to pin **Lume** with `assets/lume-icon.ico`. |
| **macOS (13+)** | `Lume.app` (`dist/lume-v1.0.0-macos.zip`) | Run `python3 desktop/build_packages.py`, unzip `lume-v1.0.0-macos.zip`, and open **`Lume.app`** (uses `mpv`, `ffplay`, or built-in macOS CoreAudio `/usr/bin/afplay`). |
| **Android (8.0+)** | `dist/Lume-v1.0.0-android.apk` | Build with `bash android/build_apk.sh` or install `Lume-v1.0.0-android.apk` (`research.nuclide.lume`, zero `INTERNET` permission, native `TextToSpeech` + Android `Share -> Lume` support). |
| **iPhone / iOS (17+)** | `apple/Lume.xcodeproj` & `web/` PWA | Open `apple/Lume.xcodeproj` in Xcode 16+ (`AVSpeechSynthesizer` with background spoken audio), or open `web/index.html` in Safari and tap **Share -> Add to Home Screen**. |

Build all six release packages and `dist/SHA256SUMS.txt` in one command:

```bash
python3 desktop/build_packages.py
```

---

## Desktop GUI & Docked 5-Band Studio

```bash
lume-gui
# Open a book or start directly on the docked Studio & EQ tab:
lume-gui --book /path/to/book.epub --studio
```

- **Reader Tab:**
  - Press **`▶ Play`** (`Ctrl+Enter` / `Cmd+Enter`) to begin speaking in `< 0.4s`; highlight any passage first to read only that selection.
  - Press **`■ Stop`** (`Esc`) to cut audio immediately (`< 10 ms`) without advancing chapters.
  - Follow the **live highlighted sentence** and slim progress bar as Lume reads through TXT, PDF, EPUB, or Markdown chapter directories.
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

## Verification & Tests

```bash
# Python unit, DSP, low-latency chunker, packaging, and hygiene suite
python3 -m unittest discover -s . -p "test_*.py" -v

# Swift 6 iOS / macOS LumeCore unit suite
(cd apple/LumeCore && swift test)
```

---

## Scope & License

Released under the **GNU General Public License v3.0** (`GPL-3.0-only`). Open computational research and personal accessibility/workflow software only (`advisory_only=True`, `clinical_action_authorized=False`, `sentience_claimed=False`).
