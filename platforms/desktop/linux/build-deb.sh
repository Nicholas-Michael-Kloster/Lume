#!/usr/bin/env bash
set -euo pipefail

HERE="$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)"
REPO_ROOT="$(cd "$HERE/../../.." && pwd)"
VERSION="${LUME_VERSION:-2.0.0}"
OUT_DIR="${1:-$REPO_ROOT/dist}"
mkdir -p "$OUT_DIR"

BUILD_DIR="$REPO_ROOT/build"
if [ ! -x "$BUILD_DIR/lume" ] || [ ! -x "$BUILD_DIR/lume-gui" ] || [ ! -x "$BUILD_DIR/lume-header" ]; then
  cmake -S "$REPO_ROOT" -B "$BUILD_DIR" -DCMAKE_BUILD_TYPE=Release >/dev/null
  cmake --build "$BUILD_DIR" -j"$(nproc 2>/dev/null || echo 4)" >/dev/null
fi

ARCH="$(dpkg --print-architecture 2>/dev/null || echo amd64)"
STAGE="$(mktemp -d)"
trap 'rm -rf "$STAGE"' EXIT

PKG="$STAGE/lume_${VERSION}_${ARCH}"
mkdir -p \
  "$PKG/DEBIAN" \
  "$PKG/usr/bin" \
  "$PKG/usr/share/lume/assets/icons" \
  "$PKG/usr/share/applications" \
  "$PKG/usr/share/icons/hicolor/scalable/apps"

install -m 0755 "$BUILD_DIR/lume" "$PKG/usr/bin/lume"
install -m 0755 "$BUILD_DIR/lume-gui" "$PKG/usr/bin/lume-gui"
install -m 0755 "$BUILD_DIR/lume-header" "$PKG/usr/bin/lume-header"

for f in voice_profiles.json README.md LICENSE CMakeLists.txt; do
  install -m 0644 "$REPO_ROOT/$f" "$PKG/usr/share/lume/$f"
done
install -m 0644 "$REPO_ROOT/python/lume_local_tts.py" "$PKG/usr/share/lume/lume_local_tts.py"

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

cat > "$PKG/usr/share/applications/lume.desktop" <<'EOF'
[Desktop Entry]
Version=1.0
Type=Application
Name=Lume
GenericName=Lume C++20 & CUDA Voice Studio
Comment=Low-latency C++20 & CUDA neural text-to-speech, book reader, 24 calibrated voices, and real-time 5-band Equalizer Studio
Exec=/usr/bin/lume-gui
Icon=lume
Terminal=false
Categories=AudioVideo;Audio;Mixer;Utility;
Keywords=TTS;Voice;Speech;Book;Reader;Equalizer;Audio;CUDA;C++;Zoe;Lume;
StartupNotify=true
StartupWMClass=Lume
EOF
chmod 0644 "$PKG/usr/share/applications/lume.desktop"

cat > "$PKG/DEBIAN/control" <<EOF
Package: lume
Version: ${VERSION}
Section: sound
Priority: optional
Architecture: ${ARCH}
Depends: libc6, libstdc++6, libssl3t64 | libssl3, libportaudio2, libzip5 | libzip4, libxml2, libx11-6, libcairo2, libpango-1.0-0, libpangocairo-1.0-0
Recommends: ffmpeg, poppler-utils, zenity, xclip
Maintainer: Nuclide Research <ablation@nuclide-research.com>
Homepage: https://github.com/Nicholas-Michael-Kloster/Lume
Description: Lume 2.0 native C++20 & CUDA neural TTS reader and 5-band Voice Studio
 Lume 2.0 delivers sub-second neural text-to-speech on Ubuntu and Debian Linux
 via compiled C++20 & unified CUDA/AVX2 binaries (lume, lume-gui, lume-header)
 with zero Python runtime dependency, real-time PortAudio 5-band parametric
 biquad equalization, live 64-bin spectrum visualization, OPF-ordered EPUB/PDF
 reading, sample-exact pause/resume, and offline 44.1 kHz 3D formant failover.
EOF
chmod 0644 "$PKG/DEBIAN/control"

(cd "$PKG" && find usr -type f -exec md5sum {} + | LC_ALL=C sort -k 2 > DEBIAN/md5sums)
chmod 0644 "$PKG/DEBIAN/md5sums"

DEB_OUT="$OUT_DIR/lume_${VERSION}_${ARCH}.deb"
dpkg-deb --build --root-owner-group "$PKG" "$DEB_OUT" >/dev/null
sha256sum "$DEB_OUT" > "$OUT_DIR/SHA256SUMS.deb"
echo "Built Ubuntu/Debian C++20 package: $DEB_OUT"
