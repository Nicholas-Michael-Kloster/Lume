#!/usr/bin/env bash
set -euo pipefail

HERE="$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)"
REPO_ROOT="$(cd "$HERE/../.." && pwd)"
OUT_DIR="${1:-$REPO_ROOT/dist}"
mkdir -p "$OUT_DIR"

SDK_ANDROID_JAR="${ANDROID_JAR:-}"
SDK_R8_JAR="${R8_JAR:-}"

for cand_dir in \
  "$HERE/.sdk" \
  "/home/cowboy/zoe-aza/aza-terminal/android-app/.sdk" \
  "${ANDROID_HOME:-}" \
  "${ANDROID_SDK_ROOT:-}"; do
  if [ -z "$SDK_ANDROID_JAR" ] && [ -f "$cand_dir/android-34/android.jar" ]; then
    SDK_ANDROID_JAR="$cand_dir/android-34/android.jar"
  elif [ -z "$SDK_ANDROID_JAR" ] && [ -f "$cand_dir/platforms/android-34/android.jar" ]; then
    SDK_ANDROID_JAR="$cand_dir/platforms/android-34/android.jar"
  fi
  if [ -z "$SDK_R8_JAR" ] && [ -f "$cand_dir/r8.jar" ]; then
    SDK_R8_JAR="$cand_dir/r8.jar"
  fi
done

for tool in javac keytool aapt zipalign apksigner rsvg-convert; do
  if ! command -v "$tool" >/dev/null 2>&1; then
    echo "ERROR: Missing Android build tool: $tool" >&2
    exit 1
  fi
done

if [ ! -f "$SDK_ANDROID_JAR" ] || [ ! -f "$SDK_R8_JAR" ]; then
  echo "ERROR: Missing android.jar or r8.jar (set ANDROID_JAR and R8_JAR)" >&2
  exit 1
fi

STAGE="$(mktemp -d)"
trap 'rm -rf "$STAGE"' EXIT

mkdir -p "$STAGE/gen" "$STAGE/classes" "$STAGE/dex" "$STAGE/assets/www" "$STAGE/res"
cp -a "$HERE/res/." "$STAGE/res/"
cp -a "$REPO_ROOT/platforms/web/." "$STAGE/assets/www/"

# Render Lume GEM launcher icons across all Android mipmap densities
SVG="$REPO_ROOT/assets/lume-icon.svg"
for pair in "mdpi:48" "hdpi:72" "xhdpi:96" "xxhdpi:144" "xxxhdpi:192"; do
  dens="${pair%%:*}"
  px="${pair##*:}"
  mkdir -p "$STAGE/res/mipmap-${dens}"
  rsvg-convert -w "$px" -h "$px" "$SVG" -o "$STAGE/res/mipmap-${dens}/ic_launcher.png"
done

aapt package -f -m \
  -J "$STAGE/gen" \
  -M "$HERE/AndroidManifest.xml" \
  -S "$STAGE/res" \
  -A "$STAGE/assets" \
  -I "$SDK_ANDROID_JAR" \
  -F "$STAGE/lume.unaligned.apk"

javac -source 8 -target 8 -Xlint:-options -encoding UTF-8 \
  -bootclasspath "$SDK_ANDROID_JAR" \
  -d "$STAGE/classes" \
  "$STAGE/gen/research/nuclide/lume/R.java" \
  "$HERE/src/research/nuclide/lume/MainActivity.java"

java -cp "$SDK_R8_JAR" com.android.tools.r8.D8 \
  --min-api 26 \
  --lib "$SDK_ANDROID_JAR" \
  --output "$STAGE/dex" \
  $(find "$STAGE/classes" -name '*.class')

(cd "$STAGE/dex" && aapt add "$STAGE/lume.unaligned.apk" classes.dex >/dev/null)
zipalign -f -p 4 "$STAGE/lume.unaligned.apk" "$STAGE/lume.aligned.apk"

KEYSTORE="$STAGE/lume-release.keystore"
keytool -genkeypair -noprompt \
  -keystore "$KEYSTORE" \
  -alias lume \
  -keyalg RSA \
  -keysize 2048 \
  -validity 10000 \
  -storepass LumeStudio2026 \
  -keypass LumeStudio2026 \
  -dname "CN=Lume Voice Studio, OU=Research, O=Nuclide Research, L=Local, ST=US, C=US" >/dev/null 2>&1

VERSION="${LUME_VERSION:-2.0.0}"
OUT_APK="$OUT_DIR/Lume-v${VERSION}-android.apk"
apksigner sign \
  --ks "$KEYSTORE" \
  --ks-key-alias lume \
  --ks-pass pass:LumeStudio2026 \
  --key-pass pass:LumeStudio2026 \
  --v1-signing-enabled true \
  --v2-signing-enabled true \
  --v3-signing-enabled true \
  --out "$OUT_APK" \
  "$STAGE/lume.aligned.apk"

apksigner verify "$OUT_APK"
echo "Built and verified Android APK: $OUT_APK"
