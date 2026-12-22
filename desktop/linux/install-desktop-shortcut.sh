#!/usr/bin/env bash
set -euo pipefail

HERE="$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)"
REPO_ROOT="$(cd "$HERE/../.." && pwd)"

if [ -d "$HOME/bin" ]; then
  BIN_DIR="$HOME/bin"
else
  mkdir -p "$HOME/.local/bin"
  BIN_DIR="$HOME/.local/bin"
fi

cat > "$BIN_DIR/lume" <<EOF
#!/usr/bin/env bash
# Nuclide Research - Lume 1.0 CLI launcher
set -euo pipefail
PY_BIN="\${LUME_PYTHON:-\${ZOE_PYTHON:-}}"
if [ -z "\$PY_BIN" ]; then
  if [ -x "\$HOME/security-tools/bin/python3" ]; then
    PY_BIN="\$HOME/security-tools/bin/python3"
  else
    PY_BIN="\$(command -v python3)"
  fi
fi
LUME_ROOT="\${LUME_REPO_ROOT:-$REPO_ROOT}"
exec "\$PY_BIN" "\$LUME_ROOT/lume.py" "\$@"
EOF

cat > "$BIN_DIR/lume-gui" <<EOF
#!/usr/bin/env bash
# Nuclide Research - Lume 1.0 Desktop GUI launcher
set -euo pipefail
PY_BIN="\${LUME_PYTHON:-\${ZOE_PYTHON:-}}"
if [ -z "\$PY_BIN" ]; then
  if [ -x "\$HOME/security-tools/bin/python3" ]; then
    PY_BIN="\$HOME/security-tools/bin/python3"
  else
    PY_BIN="\$(command -v python3)"
  fi
fi
LUME_ROOT="\${LUME_REPO_ROOT:-$REPO_ROOT}"
exec "\$PY_BIN" "\$LUME_ROOT/lume_gui.py" "\$@"
EOF

chmod 0755 "$BIN_DIR/lume" "$BIN_DIR/lume-gui"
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
GenericName=Lume Voice Studio & Book Reader
Comment=Open source neural text-to-speech, book reader, 24 calibrated voices, and 5-band Equalizer Studio
Exec=$APP_BIN
Icon=lume
Terminal=false
Categories=AudioVideo;Audio;Mixer;Utility;
Keywords=TTS;Voice;Speech;Book;Reader;Equalizer;Audio;Zoe;Lume;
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

echo "Installed Lume desktop application, GEM icons, and CLI launchers at $DESKTOP_FILE"
