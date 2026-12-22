#!/usr/bin/env bash
set -euo pipefail

HERE="$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)"
REPO_ROOT="$(cd "$HERE/../.." && pwd)"
VERSION="${LUME_VERSION:-1.0.0}"
OUT_DIR="${1:-$REPO_ROOT/dist}"
mkdir -p "$OUT_DIR"

STAGE="$(mktemp -d)"
trap 'rm -rf "$STAGE"' EXIT

PKG="$STAGE/lume_${VERSION}_all"
mkdir -p \
  "$PKG/DEBIAN" \
  "$PKG/usr/bin" \
  "$PKG/usr/share/lume/assets/icons" \
  "$PKG/usr/share/applications" \
  "$PKG/usr/share/icons/hicolor/scalable/apps"

for f in lume.py lume_gui.py audio_fx.py lume_header.py tts.py voice_profiles.json README.md LICENSE; do
  install -m 0644 "$REPO_ROOT/$f" "$PKG/usr/share/lume/$f"
done
chmod 0755 "$PKG/usr/share/lume/lume.py" "$PKG/usr/share/lume/lume_gui.py" "$PKG/usr/share/lume/lume_header.py"

for asset in lume-header.svg lume-icon.svg lume-icon.png lume-icon.ico zoe-app-emblem.svg zoe-app-emblem-42.png zoe-app-emblem-56.png; do
  if [ -f "$REPO_ROOT/assets/$asset" ]; then
    install -m 0644 "$REPO_ROOT/assets/$asset" "$PKG/usr/share/lume/assets/$asset"
  fi
done

for sz in 16 24 32 48 64 128 192 256 512; do
  mkdir -p "$PKG/usr/share/icons/hicolor/${sz}x${sz}/apps"
  install -m 0644 "$REPO_ROOT/assets/icons/lume-${sz}.png" "$PKG/usr/share/lume/assets/icons/lume-${sz}.png"
  install -m 0644 "$REPO_ROOT/assets/icons/lume-${sz}.png" "$PKG/usr/share/icons/hicolor/${sz}x${sz}/apps/lume.png"
done
install -m 0644 "$REPO_ROOT/assets/lume-icon.svg" "$PKG/usr/share/icons/hicolor/scalable/apps/lume.svg"

cat > "$PKG/usr/bin/lume" <<'EOF'
#!/usr/bin/env bash
set -euo pipefail
exec python3 /usr/share/lume/lume.py "$@"
EOF

cat > "$PKG/usr/bin/lume-gui" <<'EOF'
#!/usr/bin/env bash
set -euo pipefail
exec python3 /usr/share/lume/lume_gui.py "$@"
EOF

chmod 0755 "$PKG/usr/bin/lume" "$PKG/usr/bin/lume-gui"

cat > "$PKG/usr/share/applications/lume.desktop" <<'EOF'
[Desktop Entry]
Version=1.0
Type=Application
Name=Lume
GenericName=Lume Voice Studio & Book Reader
Comment=Open source neural text-to-speech, book reader, 24 calibrated voices, and 5-band Equalizer Studio
Exec=/usr/bin/lume-gui
Icon=lume
Terminal=false
Categories=AudioVideo;Audio;Mixer;Utility;
Keywords=TTS;Voice;Speech;Book;Reader;Equalizer;Audio;Zoe;Lume;
StartupNotify=true
StartupWMClass=Lume
EOF
chmod 0644 "$PKG/usr/share/applications/lume.desktop"

cat > "$PKG/DEBIAN/control" <<EOF
Package: lume
Version: ${VERSION}
Section: sound
Priority: optional
Architecture: all
Depends: python3 (>= 3.10), python3-tk, mpv
Recommends: ffmpeg
Maintainer: Nuclide Research <ablation@nuclide-research.com>
Homepage: https://github.com/Nicholas-Michael-Kloster/Lume
Description: Lume 1.0 open source neural TTS, book reader, and 5-band Voice Studio
 Lume delivers low-latency neural text-to-speech on Ubuntu and Debian Linux
 through a CLI, a clean desktop GUI book reader (TXT, PDF, EPUB, Markdown),
 24 acoustically calibrated voice profiles, Zoe x Natasha 3D spatial DSP
 fusion, and a docked 5-band Equalizer & Audio Effects Studio.
EOF
chmod 0644 "$PKG/DEBIAN/control"

(cd "$PKG" && find usr -type f -exec md5sum {} + | LC_ALL=C sort -k 2 > DEBIAN/md5sums)
chmod 0644 "$PKG/DEBIAN/md5sums"

DEB_OUT="$OUT_DIR/lume_${VERSION}_all.deb"
dpkg-deb --build --root-owner-group "$PKG" "$DEB_OUT" >/dev/null
sha256sum "$DEB_OUT" > "$OUT_DIR/SHA256SUMS.deb"
echo "Built Ubuntu/Debian software package: $DEB_OUT"
