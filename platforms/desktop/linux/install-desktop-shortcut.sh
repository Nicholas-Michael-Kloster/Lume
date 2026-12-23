#!/usr/bin/env bash
set -euo pipefail

HERE="$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)"
if [ -f "$HERE/../../CMakeLists.txt" ]; then
  REPO_ROOT="$(cd "$HERE/../.." && pwd)"
else
  REPO_ROOT="$(cd "$HERE/../../.." && pwd)"
fi

if [ ! -x "$REPO_ROOT/build/lume" ] || [ ! -x "$REPO_ROOT/build/lume-gui" ]; then
  if command -v cmake >/dev/null 2>&1; then
    cmake -S "$REPO_ROOT" -B "$REPO_ROOT/build" -DCMAKE_BUILD_TYPE=Release >/dev/null
    cmake --build "$REPO_ROOT/build" -j"$(nproc 2>/dev/null || echo 4)" >/dev/null
  fi
fi

if [ -d "$HOME/bin" ]; then
  BIN_DIR="$HOME/bin"
else
  mkdir -p "$HOME/.local/bin"
  BIN_DIR="$HOME/.local/bin"
fi

cat > "$BIN_DIR/lume" <<EOF
#!/usr/bin/env bash
# Nuclide Research - Lume 2.0 Native C++20 & CUDA CLI launcher
set -euo pipefail
LUME_ROOT="\${LUME_REPO_ROOT:-$REPO_ROOT}"
if [ -x "\$LUME_ROOT/build/lume" ]; then
  LUME_REPO_ROOT="\$LUME_ROOT" exec "\$LUME_ROOT/build/lume" "\$@"
fi
PY_BIN="\${LUME_PYTHON:-\${ZOE_PYTHON:-}}"
if [ -z "\$PY_BIN" ]; then
  if [ -x "\$HOME/security-tools/bin/python3" ]; then
    PY_BIN="\$HOME/security-tools/bin/python3"
  else
    PY_BIN="\$(command -v python3)"
  fi
fi
if [ -f "\$LUME_ROOT/lume.py" ]; then
  exec "\$PY_BIN" "\$LUME_ROOT/lume.py" "\$@"
fi
exec "\$PY_BIN" "\$LUME_ROOT/python/lume.py" "\$@"
EOF

cat > "$BIN_DIR/lume-gui" <<EOF
#!/usr/bin/env bash
# Nuclide Research - Lume 2.0 Native C++20 & CUDA Desktop Studio launcher
set -euo pipefail
LUME_ROOT="\${LUME_REPO_ROOT:-$REPO_ROOT}"
if [ -x "\$LUME_ROOT/build/lume-gui" ]; then
  LUME_REPO_ROOT="\$LUME_ROOT" exec "\$LUME_ROOT/build/lume-gui" "\$@"
fi
PY_BIN="\${LUME_PYTHON:-\${ZOE_PYTHON:-}}"
if [ -z "\$PY_BIN" ]; then
  if [ -x "\$HOME/security-tools/bin/python3" ]; then
    PY_BIN="\$HOME/security-tools/bin/python3"
  else
    PY_BIN="\$(command -v python3)"
  fi
fi
if [ -f "\$LUME_ROOT/lume_gui.py" ]; then
  exec "\$PY_BIN" "\$LUME_ROOT/lume_gui.py" "\$@"
fi
exec "\$PY_BIN" "\$LUME_ROOT/python/lume_gui.py" "\$@"
EOF

cat > "$BIN_DIR/lume-header" <<EOF
#!/usr/bin/env bash
# Nuclide Research - Lume 2.0 GEM terminal banner launcher
set -euo pipefail
LUME_ROOT="\${LUME_REPO_ROOT:-$REPO_ROOT}"
if [ -x "\$LUME_ROOT/build/lume-header" ]; then
  exec "\$LUME_ROOT/build/lume-header" "\$@"
fi
if [ -f "\$LUME_ROOT/lume_header.py" ]; then
  exec python3 "\$LUME_ROOT/lume_header.py" "\$@"
fi
exec python3 "\$LUME_ROOT/python/lume_header.py" "\$@"
EOF

chmod 0755 "$BIN_DIR/lume" "$BIN_DIR/lume-gui" "$BIN_DIR/lume-header"
APP_BIN="$BIN_DIR/lume-gui"

HICOLOR="$HOME/.local/share/icons/hicolor"
for sz in 16 24 32 48 64 128 192 256 512; do
  mkdir -p "$HICOLOR/${sz}x${sz}/apps"
  if [ -f "$REPO_ROOT/assets/icons/lume-${sz}.png" ]; then
    cp -f "$REPO_ROOT/assets/icons/lume-${sz}.png" "$HICOLOR/${sz}x${sz}/apps/lume.png"
  fi
done
mkdir -p "$HICOLOR/scalable/apps"
if [ -f "$REPO_ROOT/assets/lume-icon.svg" ]; then
  cp -f "$REPO_ROOT/assets/lume-icon.svg" "$HICOLOR/scalable/apps/lume.svg"
fi

if [ -f /usr/share/icons/hicolor/index.theme ] && [ ! -f "$HICOLOR/index.theme" ]; then
  cp /usr/share/icons/hicolor/index.theme "$HICOLOR/index.theme"
fi
gtk-update-icon-cache -f -t "$HICOLOR" >/dev/null 2>&1 || true

mkdir -p "$HOME/.local/share/applications"
DESKTOP_FILE="$HOME/.local/share/applications/lume.desktop"

cat > "$DESKTOP_FILE" <<EOF
[Desktop Entry]
Version=1.0
Type=Application
Name=Lume
GenericName=Lume C++20 & CUDA Voice Studio
Comment=Low-latency C++20 & CUDA neural text-to-speech, book reader, 24 calibrated voices, and real-time 5-band Equalizer Studio
Exec=$APP_BIN
Icon=lume
Terminal=false
Categories=AudioVideo;Audio;Mixer;Utility;
Keywords=TTS;Voice;Speech;Book;Reader;Equalizer;Audio;CUDA;C++;Zoe;Lume;
StartupNotify=true
StartupWMClass=Lume
EOF

chmod 0755 "$DESKTOP_FILE"
update-desktop-database "$HOME/.local/share/applications" >/dev/null 2>&1 || true

if [ -d "$HOME/Desktop" ]; then
  DESKTOP_SHORTCUT="$HOME/Desktop/Lume.desktop"
  cp -f "$DESKTOP_FILE" "$DESKTOP_SHORTCUT"
  chmod 0755 "$DESKTOP_SHORTCUT"
  gio set "$DESKTOP_SHORTCUT" metadata::trusted true >/dev/null 2>&1 || true
fi

echo "Installed Lume 2.0 native C++20 desktop application, GEM icons, and CLI launchers at $DESKTOP_FILE"
