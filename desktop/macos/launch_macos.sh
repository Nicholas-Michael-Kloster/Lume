#!/usr/bin/env bash
set -euo pipefail
HERE="$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)"
RES_DIR="$(cd "$HERE/../Resources/app" && pwd)"

if command -v python3 >/dev/null 2>&1; then
  if python3 -c "import tkinter, edge_tts" >/dev/null 2>&1; then
    exec python3 "$RES_DIR/lume_gui.py" "$@"
  fi
fi

open "$RES_DIR/web/index.html"
