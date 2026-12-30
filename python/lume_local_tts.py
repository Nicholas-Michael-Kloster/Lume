#!/usr/bin/env python3
"""Lume Open-Weight Local Voice Hub.

Locates, downloads, verifies, and runs open-weight local TTS models for Lume:
  1. Kokoro-82M (Apache 2.0): 54 v1.0 presets + v1.1 English extras + [510,1,256] live style blending
  2. Kyutai Pocket TTS (MIT / CC BY 4.0): 21+ CPU-streaming presets + LiteRT mobile bundle
  3. Chatterbox Turbo ONNX (MIT): q4f16 CPU ONNX with [laugh]/[chuckle]/[cough] cues
  4. Qwen3-TTS 0.6B CustomVoice (Apache 2.0): 9 studio presets across 10 languages + style prompts
  5. Orpheus 3B Q4_K_M GGUF + SNAC 24kHz ONNX (Apache 2.0 + Llama / MIT): 8 presets + emotion tags
  6. Curated CC0 LibriVox reference WAV clips (RPGForgeAI/librivox-character-voices)

All weights are stored outside git under ~/.local/share/lume/models (override via LUME_MODELS_DIR).
"""

from __future__ import annotations

import argparse
import gc
import hashlib
import http.server
import importlib.util
import io
import json
import math
import os
import re
import shutil
import signal
import socketserver
import subprocess
import sys
import tempfile
import threading
import time
import wave
from pathlib import Path
from typing import Any

# Warm in-memory cache for lightweight fast engines (Kokoro-82M ~150 MB, Pocket TTS ~350 MB)
_WARM_LOCK = threading.Lock()
_WARM_KOKORO: Any = None
_WARM_KOKORO_KEY: tuple[str, str] | None = None
_WARM_POCKET: Any = None
_WARM_POCKET_STATES: dict[str, Any] = {}


def get_available_ram_mb() -> int:
    """Return available system RAM in MiB on Linux (fallback 8192 MiB elsewhere)."""
    meminfo = Path("/proc/meminfo")
    if meminfo.is_file():
        try:
            for line in meminfo.read_text(encoding="utf-8", errors="ignore").splitlines():
                if line.startswith("MemAvailable:"):
                    kb = int(line.split()[1])
                    return max(0, kb // 1024)
        except Exception:
            pass
    return 8192


def default_cpu_threads() -> int:
    """Cap local TTS CPU threads so desktop X11/Wayland and audio remain responsive."""
    env = os.environ.get("LUME_TTS_THREADS", "").strip()
    if env.isdigit() and int(env) > 0:
        return int(env)
    cores = os.cpu_count() or 4
    return max(1, min(4, cores // 2 if cores >= 4 else cores))


def _has_inprocess_module(module_name: str) -> bool:
    try:
        return importlib.util.find_spec(module_name) is not None
    except Exception:
        return False


def _ort_session_options(threads: int | None = None):
    import onnxruntime as ort

    opts = ort.SessionOptions()
    t = threads or default_cpu_threads()
    opts.intra_op_num_threads = t
    opts.inter_op_num_threads = 1
    opts.execution_mode = ort.ExecutionMode.ORT_SEQUENTIAL
    return opts

# ---------------------------------------------------------------------------
# Paths & Runtime Discovery
# ---------------------------------------------------------------------------

def get_models_dir() -> Path:
    env = os.environ.get("LUME_MODELS_DIR", "").strip()
    if env:
        return Path(env).expanduser()
    xdg = os.environ.get("XDG_DATA_HOME", "").strip()
    if xdg:
        return Path(xdg).expanduser() / "lume" / "models"
    return Path.home() / ".local" / "share" / "lume" / "models"


def get_local_exclusive_manifest_path() -> Path:
    env = os.environ.get("LUME_LOCAL_VOICES_MANIFEST", "").strip()
    if env:
        return Path(env).expanduser()
    cfg_dir = os.environ.get("LUME_CONFIG_DIR", "").strip()
    if cfg_dir:
        return Path(cfg_dir).expanduser() / "local_voices.json"
    xdg = os.environ.get("XDG_CONFIG_HOME", "").strip()
    if xdg:
        return Path(xdg).expanduser() / "lume" / "local_voices.json"
    return Path.home() / ".config" / "lume" / "local_voices.json"


def load_local_exclusive_voices() -> list[dict[str, Any]]:
    """Load optional machine-local exclusive voices from ~/.config/lume/local_voices.json (never shipped in git)."""
    p = get_local_exclusive_manifest_path()
    if not p.is_file():
        return []
    try:
        data = json.loads(p.read_text(encoding="utf-8"))
        voices = data.get("voices", []) if isinstance(data, dict) else []
        return [v for v in voices if isinstance(v, dict) and v.get("id")]
    except Exception:
        return []


def find_local_exclusive_spec(voice_id: str) -> dict[str, Any] | None:
    low = voice_id.strip().lower()
    for item in load_local_exclusive_voices():
        if str(item.get("id", "")).strip().lower() == low:
            return item
        if str(item.get("tensor", "")).strip().lower() == low:
            return item
    return None


def _apply_pitch_formant_rubberband(
    samples,
    sample_rate: int,
    formant_scale: float = 1.0,
    pitch_scale: float = 1.0,
):
    """Apply clean 2-stage formant + preserved pitch shift via ffmpeg rubberband when requested."""
    import numpy as np

    f_scale = max(0.75, min(1.35, float(formant_scale)))
    p_scale = max(0.65, min(1.60, float(pitch_scale)))
    if abs(f_scale - 1.0) < 0.005 and abs(p_scale - 1.0) < 0.005:
        return samples
    ffmpeg_bin = shutil.which("ffmpeg")
    if not ffmpeg_bin:
        return samples

    arr = np.asarray(samples, dtype=np.float32).reshape(-1)
    if arr.size < 64:
        return arr

    filters: list[str] = []
    if abs(f_scale - 1.0) >= 0.005:
        filters.append(f"rubberband=pitch={f_scale:.4f}:formant=shifted:pitchq=quality:transients=smooth")
    if abs(p_scale - 1.0) >= 0.005:
        filters.append(f"rubberband=pitch={p_scale:.4f}:formant=preserved:pitchq=quality:transients=smooth")

    try:
        proc = subprocess.run(
            [
                ffmpeg_bin,
                "-hide_banner",
                "-loglevel", "error",
                "-f", "f32le",
                "-ar", str(int(sample_rate)),
                "-ac", "1",
                "-i", "pipe:0",
                "-af", ",".join(filters),
                "-f", "f32le",
                "-ar", str(int(sample_rate)),
                "-ac", "1",
                "pipe:1",
            ],
            input=arr.tobytes(),
            capture_output=True,
            timeout=20,
        )
        if proc.returncode == 0 and len(proc.stdout) >= 256:
            return np.frombuffer(proc.stdout, dtype=np.float32).copy()
    except Exception:
        pass
    return arr


def get_lume_venv_dir() -> Path:
    env = os.environ.get("LUME_TTS_VENV", "").strip()
    if env:
        return Path(env).expanduser()
    xdg = os.environ.get("XDG_DATA_HOME", "").strip()
    if xdg:
        return Path(xdg).expanduser() / "lume" / "venv"
    return Path.home() / ".local" / "share" / "lume" / "venv"


_PYTHON_WITH_MODULE_CACHE: dict[str, str | None] = {}


def find_python_with_module(module_name: str) -> str | None:
    """Return a Python executable path that can import module_name (cached)."""
    if module_name in _PYTHON_WITH_MODULE_CACHE:
        cached = _PYTHON_WITH_MODULE_CACHE[module_name]
        if cached is None or Path(cached).is_file():
            return cached
    candidates = [
        str(get_lume_venv_dir() / "bin" / "python"),
        "/home/cowboy/zoe-voice/.venv/bin/python",
        "/home/cowboy/security-tools/bin/python3",
        sys.executable,
        shutil.which("python3") or "",
    ]
    seen: set[str] = set()
    for py in candidates:
        if not py or py in seen or not Path(py).is_file():
            continue
        seen.add(py)
        try:
            rc = subprocess.run(
                [py, "-c", f"import importlib.util, sys; sys.exit(0 if importlib.util.find_spec({module_name!r}) else 1)"],
                stdout=subprocess.DEVNULL,
                stderr=subprocess.DEVNULL,
                timeout=10,
            )
            if rc.returncode == 0:
                _PYTHON_WITH_MODULE_CACHE[module_name] = py
                return py
        except Exception:
            continue
    _PYTHON_WITH_MODULE_CACHE[module_name] = None
    return None


def find_llama_completion_bin() -> str | None:
    """Locate local llama.cpp binary (llama-completion or llama-cli) for Orpheus GGUF."""
    candidates = [
        os.environ.get("LUME_LLAMA_BIN", "").strip(),
        "/home/cowboy/bin/llama.cpp/x64/llama-b13171/llama-completion",
        "/home/cowboy/bin/llama.cpp/x64/llama-b13171/llama-cli",
        "/home/cowboy/bin/llama.cpp/vulkan-x64/llama-b13171/llama-completion",
        shutil.which("llama-completion") or "",
        shutil.which("llama-cli") or "",
    ]
    for cand in candidates:
        if cand and Path(cand).is_file() and os.access(cand, os.X_OK):
            return cand
    return None


# ---------------------------------------------------------------------------
# Canonical Open-Weight Model & Voice Registry
# ---------------------------------------------------------------------------

KOKORO_SIGNATURE_BLENDS: dict[str, dict[str, str]] = {
    "lume_velvet": {
        "recipe": "af_heart:55,bf_lily:45",
        "label": "Lume Velvet (Kokoro Blend US/UK)",
        "gender": "Female",
        "locale": "en-US",
        "lang_code": "en-us",
    },
    "lume_midnight": {
        "recipe": "af_nicole:60,am_michael:40",
        "label": "Lume Midnight (Kokoro Warm Blend)",
        "gender": "Female",
        "locale": "en-US",
        "lang_code": "en-us",
    },
    "lume_hearth": {
        "recipe": "af_bella:55,bf_isabella:45",
        "label": "Lume Hearth (Kokoro Fireside Blend)",
        "gender": "Female",
        "locale": "en-US",
        "lang_code": "en-us",
    },
    "lume_starlight": {
        "recipe": "af_sky:55,af_aoede:45",
        "label": "Lume Starlight (Kokoro Airy Blend)",
        "gender": "Female",
        "locale": "en-US",
        "lang_code": "en-us",
    },
    "lume_baritone": {
        "recipe": "bm_george:55,am_onyx:45",
        "label": "Lume Baritone (Kokoro Deep Blend)",
        "gender": "Male",
        "locale": "en-GB",
        "lang_code": "en-gb",
    },
}

KOKORO_ENGLISH_VOICES: tuple[tuple[str, str, str, str], ...] = (
    ("af_heart", "Heart (Kokoro US)", "Female", "en-US"),
    ("af_bella", "Bella (Kokoro US)", "Female", "en-US"),
    ("af_nicole", "Nicole (Kokoro US)", "Female", "en-US"),
    ("af_sarah", "Sarah (Kokoro US)", "Female", "en-US"),
    ("af_sky", "Sky (Kokoro US)", "Female", "en-US"),
    ("af_aoede", "Aoede (Kokoro US)", "Female", "en-US"),
    ("af_kore", "Kore (Kokoro US)", "Female", "en-US"),
    ("af_nova", "Nova (Kokoro US)", "Female", "en-US"),
    ("af_river", "River (Kokoro US)", "Female", "en-US"),
    ("af_alloy", "Alloy (Kokoro US)", "Female", "en-US"),
    ("af_jessica", "Jessica (Kokoro US)", "Female", "en-US"),
    ("af_maple", "Maple (Kokoro v1.1 US)", "Female", "en-US"),
    ("af_sol", "Sol (Kokoro v1.1 US)", "Female", "en-US"),
    ("am_michael", "Michael (Kokoro US)", "Male", "en-US"),
    ("am_adam", "Adam (Kokoro US)", "Male", "en-US"),
    ("am_echo", "Echo (Kokoro US)", "Male", "en-US"),
    ("am_eric", "Eric (Kokoro US)", "Male", "en-US"),
    ("am_fenrir", "Fenrir (Kokoro US)", "Male", "en-US"),
    ("am_liam", "Liam (Kokoro US)", "Male", "en-US"),
    ("am_onyx", "Onyx (Kokoro US)", "Male", "en-US"),
    ("am_puck", "Puck (Kokoro US)", "Male", "en-US"),
    ("am_santa", "Santa (Kokoro US)", "Male", "en-US"),
    ("bf_emma", "Emma (Kokoro UK)", "Female", "en-GB"),
    ("bf_lily", "Lily (Kokoro UK)", "Female", "en-GB"),
    ("bf_alice", "Alice (Kokoro UK)", "Female", "en-GB"),
    ("bf_isabella", "Isabella (Kokoro UK)", "Female", "en-GB"),
    ("bf_vale", "Vale (Kokoro v1.1 UK)", "Female", "en-GB"),
    ("bm_george", "George (Kokoro UK)", "Male", "en-GB"),
    ("bm_daniel", "Daniel (Kokoro UK)", "Male", "en-GB"),
    ("bm_fable", "Fable (Kokoro UK)", "Male", "en-GB"),
    ("bm_lewis", "Lewis (Kokoro UK)", "Male", "en-GB"),
)

POCKET_VOICES: tuple[tuple[str, str, str, str], ...] = (
    ("alba", "Alba (Kyutai Pocket TTS)", "Female", "en-US"),
    ("cosette", "Cosette (Kyutai Pocket TTS)", "Female", "en-US"),
    ("eponine", "Eponine (Kyutai Pocket TTS)", "Female", "en-US"),
    ("fantine", "Fantine (Kyutai Pocket TTS)", "Female", "en-US"),
    ("azelma", "Azelma (Kyutai Pocket TTS)", "Female", "en-US"),
    ("marius", "Marius (Kyutai Pocket TTS)", "Male", "en-US"),
    ("javert", "Javert (Kyutai Pocket TTS)", "Male", "en-US"),
    ("jean", "Jean (Kyutai Pocket TTS)", "Male", "en-US"),
    ("anna", "Anna (Kyutai Pocket v3)", "Female", "en-US"),
    ("eve", "Eve (Kyutai Pocket v3)", "Female", "en-US"),
    ("jane", "Jane (Kyutai Pocket v3)", "Female", "en-US"),
    ("mary", "Mary (Kyutai Pocket v3)", "Female", "en-US"),
    ("vera", "Vera (Kyutai Pocket v3)", "Female", "en-US"),
    ("george", "George (Kyutai Pocket v3)", "Male", "en-GB"),
    ("charles", "Charles (Kyutai Pocket v3)", "Male", "en-GB"),
    ("michael", "Michael (Kyutai Pocket v3)", "Male", "en-US"),
    ("paul", "Paul (Kyutai Pocket v3)", "Male", "en-US"),
    ("bill_boerst", "Bill Boerst (Kyutai Pocket v3)", "Male", "en-US"),
    ("caro_davy", "Caro Davy (Kyutai Pocket v3)", "Female", "en-US"),
    ("peter_yearsley", "Peter Yearsley (Kyutai Pocket v3)", "Male", "en-GB"),
    ("stuart_bell", "Stuart Bell (Kyutai Pocket v3)", "Male", "en-GB"),
)

CHATTERBOX_REF_CLIPS: dict[str, str] = {
    "clara": "-1kXipDAU4wfRxDteKQXA.wav",   # Verified 200.0 Hz Female CC0 LibriVox clip
    "elena": "-4GLF0vlubDusi8W-vFH2.wav",   # Verified 210.5 Hz Female CC0 LibriVox clip
    "marcus": "-3eBJIJPpWeslqUYI62Xj.wav",  # Verified 106.7 Hz Male CC0 LibriVox clip
    "julian": "--iGf9NWxyhIN5w_KPcpU.wav",  # Verified 143.3 Hz Male CC0 LibriVox clip
    "turbo": "-1kXipDAU4wfRxDteKQXA.wav",   # Alias -> Clara (Female)
}

CHATTERBOX_VOICES: tuple[tuple[str, str, str, str], ...] = (
    ("clara", "Clara (Female, Chatterbox Turbo)", "Female", "en-US"),
    ("elena", "Elena (Female, Chatterbox Turbo)", "Female", "en-US"),
    ("marcus", "Marcus (Male, Chatterbox Turbo)", "Male", "en-US"),
    ("julian", "Julian (Male, Chatterbox Turbo)", "Male", "en-US"),
)

QWEN3_VOICES: tuple[tuple[str, str, str, str], ...] = (
    ("serena", "Serena (Qwen3-TTS 0.6B)", "Female", "en-US"),
    ("vivian", "Vivian (Qwen3-TTS 0.6B)", "Female", "en-US"),
    ("ryan", "Ryan (Qwen3-TTS 0.6B)", "Male", "en-US"),
    ("aiden", "Aiden (Qwen3-TTS 0.6B)", "Male", "en-US"),
    ("eric", "Eric (Qwen3-TTS 0.6B)", "Male", "en-US"),
    ("dylan", "Dylan (Qwen3-TTS 0.6B)", "Male", "en-US"),
    ("ono_anna", "Ono Anna (Qwen3-TTS 0.6B)", "Female", "ja-JP"),
    ("sohee", "Sohee (Qwen3-TTS 0.6B)", "Female", "ko-KR"),
    ("uncle_fu", "Uncle Fu (Qwen3-TTS 0.6B)", "Male", "zh-CN"),
)

ORPHEUS_VOICES: tuple[tuple[str, str, str, str], ...] = (
    ("tara", "Tara (Orpheus 3B GGUF)", "Female", "en-US"),
    ("leah", "Leah (Orpheus 3B GGUF)", "Female", "en-US"),
    ("jess", "Jess (Orpheus 3B GGUF)", "Female", "en-US"),
    ("mia", "Mia (Orpheus 3B GGUF)", "Female", "en-US"),
    ("zoe", "Zoe (Orpheus 3B GGUF)", "Female", "en-US"),
    ("leo", "Leo (Orpheus 3B GGUF)", "Male", "en-US"),
    ("dan", "Dan (Orpheus 3B GGUF)", "Male", "en-US"),
    ("zac", "Zac (Orpheus 3B GGUF)", "Male", "en-US"),
)

MODEL_FAMILIES: dict[str, dict[str, Any]] = {
    "kokoro": {
        "name": "Kokoro-82M",
        "license": "Apache-2.0",
        "repo": "onnx-community/Kokoro-82M-v1.0-ONNX",
        "subdir": "kokoro-82m",
        "marker": "kokoro-v1.0.int8.onnx",
        "description": "82M ONNX neural TTS with 54+ presets and live [510,1,256] voice blending",
    },
    "pocket": {
        "name": "Kyutai Pocket TTS",
        "license": "MIT code / CC-BY-4.0 weights",
        "repo": "kyutai/pocket-tts-without-voice-cloning",
        "subdir": "pocket-tts",
        "marker": "tts_b6369a24.safetensors",
        "description": "100M CPU streaming TTS (~200 ms first chunk) + 21 presets + LiteRT bundle",
    },
    "chatterbox": {
        "name": "Chatterbox Turbo ONNX",
        "license": "MIT (PerTh watermarked)",
        "repo": "ResembleAI/chatterbox-turbo-ONNX",
        "subdir": "chatterbox-turbo-onnx",
        "marker": "onnx/language_model_q4f16.onnx_data",
        "description": "4-bit ONNX Chatterbox Turbo with [laugh]/[chuckle]/[cough] expressive cues",
    },
    "qwen3": {
        "name": "Qwen3-TTS 0.6B CustomVoice",
        "license": "Apache-2.0",
        "repo": "Qwen/Qwen3-TTS-12Hz-0.6B-CustomVoice",
        "subdir": "qwen3-tts-0.6b",
        "marker": "model.safetensors",
        "description": "0.6B multilingual neural TTS with 9 studio speakers and style instructions",
    },
    "orpheus": {
        "name": "Orpheus 3B Q4_K_M GGUF + SNAC",
        "license": "Apache-2.0 (+ Llama terms) / MIT SNAC",
        "repo": "isaiahbjork/orpheus-3b-0.1-ft-Q4_K_M-GGUF",
        "subdir": "orpheus-3b-gguf",
        "marker": "orpheus-3b-0.1-ft-q4_k_m.gguf",
        "description": "3B GGUF CPU/Vulkan model with 8 English voices and inline emotion tags",
    },
    "refs": {
        "name": "LibriVox CC0 Reference Voices",
        "license": "CC0-1.0",
        "repo": "RPGForgeAI/librivox-character-voices",
        "subdir": "reference-voices",
        "marker": "index.json",
        "description": "Curated CC0 LibriVox 10s WAV reference clips for zero-shot voice cloning",
    },
}


# ---------------------------------------------------------------------------
# Helpers: Audio Encoding, SHA-256, Manifest
# ---------------------------------------------------------------------------

def sha256_file(path: Path) -> str:
    h = hashlib.sha256()
    with path.open("rb") as fh:
        for chunk in iter(lambda: fh.read(1 << 20), b""):
            h.update(chunk)
    return h.hexdigest()


def encode_stereo_44k_wav(samples, sample_rate: int, volume_pct: float = 0.0) -> bytes:
    """Resample mono or stereo float audio to 44.1 kHz stereo PCM16 WAV bytes."""
    import numpy as np

    arr = np.asarray(samples, dtype=np.float32)
    if arr.ndim == 2:
        if arr.shape[0] <= 2 and arr.shape[1] > 2:
            arr = arr.T
        mono = arr.mean(axis=1)
    else:
        mono = arr.reshape(-1)

    if mono.size == 0:
        mono = np.zeros(256, dtype=np.float32)

    target_sr = 44100
    if sample_rate > 0 and sample_rate != target_sr:
        ratio = float(target_sr) / float(sample_rate)
        out_len = max(1, int(round(mono.size * ratio)))
        x_old = np.linspace(0.0, 1.0, mono.size, endpoint=False)
        x_new = np.linspace(0.0, 1.0, out_len, endpoint=False)
        mono = np.interp(x_new, x_old, mono).astype(np.float32)

    gain = max(0.25, min(1.75, 1.0 + volume_pct / 100.0))
    mono = mono * gain
    peak = float(np.max(np.abs(mono))) if mono.size else 0.0
    if peak > 0.94:
        mono = mono * (0.94 / peak)

    stereo = np.stack([mono, mono], axis=-1)
    pcm = np.clip(np.round(stereo * 32767.0), -32768, 32767).astype(np.int16)

    buf = io.BytesIO()
    with wave.open(buf, "wb") as wf:
        wf.setnchannels(2)
        wf.setsampwidth(2)
        wf.setframerate(target_sr)
        wf.writeframes(pcm.tobytes())
    return buf.getvalue()


def _parse_offset(raw: str | int | float, default: float = 0.0) -> float:
    if isinstance(raw, (int, float)):
        return float(raw)
    m = re.search(r"[+-]?\d+(?:\.\d+)?", str(raw or ""))
    return float(m.group(0)) if m else default


def is_local_model_voice(voice_id: str) -> bool:
    low = (voice_id or "").strip().lower()
    return any(low.startswith(p) for p in ("kokoro:", "pocket:", "chatterbox:", "qwen3:", "orpheus:"))


# ---------------------------------------------------------------------------
# Voice Catalog & Status Inspection
# ---------------------------------------------------------------------------

def resolve_kokoro_paths() -> tuple[Path | None, Path | None, Path]:
    models_dir = get_models_dir() / "kokoro-82m"
    extra_dir = models_dir / "extra_voices"
    onnx_candidates = [
        models_dir / "kokoro-v1.0.int8.onnx",
        models_dir / "onnx" / "model_q4f16.onnx",
        models_dir / "onnx" / "model_quantized.onnx",
        Path("/home/cowboy/zoe-voice/models/kokoro-v1.0.int8.onnx"),
    ]
    voices_candidates = [
        models_dir / "voices-v1.0.bin",
        Path("/home/cowboy/zoe-voice/models/voices-v1.0.bin"),
    ]
    onnx_path = next((p for p in onnx_candidates if p.is_file()), None)
    voices_path = next((p for p in voices_candidates if p.is_file()), None)
    return onnx_path, voices_path, extra_dir


def get_family_status() -> dict[str, dict[str, Any]]:
    root = get_models_dir()
    out: dict[str, dict[str, Any]] = {}
    for key, meta in MODEL_FAMILIES.items():
        d = root / meta["subdir"]
        marker = d / meta["marker"]
        installed = marker.is_file()
        if key == "kokoro" and not installed:
            onnx_p, voices_p, _ = resolve_kokoro_paths()
            installed = bool(onnx_p and voices_p)
        total_bytes = 0
        file_count = 0
        if d.is_dir():
            for fp in d.rglob("*"):
                if fp.is_file():
                    file_count += 1
                    total_bytes += fp.stat().st_size
        out[key] = {
            "family": key,
            "name": meta["name"],
            "license": meta["license"],
            "repo": meta["repo"],
            "path": str(d),
            "installed": installed,
            "files": file_count,
            "size_mb": round(total_bytes / (1024 * 1024), 2),
            "description": meta["description"],
        }
    return out


def list_open_weight_voices(engine: str | None = None) -> list[dict[str, Any]]:
    """Return all open-weight voice entries across the 5 local TTS families."""
    status = get_family_status()
    entries: list[dict[str, Any]] = []

    if engine in (None, "", "kokoro"):
        k_ready = status["kokoro"]["installed"]
        for lv in load_local_exclusive_voices():
            vid = str(lv.get("id", "")).strip()
            if not vid.lower().startswith("kokoro:"):
                continue
            entries.append({
                "id": vid,
                "engine": "kokoro",
                "name": str(lv.get("display_name") or vid),
                "gender": str(lv.get("gender") or "Female"),
                "locale": str(lv.get("locale") or "en-US"),
                "license": "Local-Exclusive",
                "installed": k_ready,
                "local_exclusive": True,
            })
        for bid, bspec in KOKORO_SIGNATURE_BLENDS.items():
            entries.append({
                "id": f"kokoro:{bid}",
                "engine": "kokoro",
                "name": bspec["label"],
                "gender": bspec["gender"],
                "locale": bspec["locale"],
                "license": "Apache-2.0",
                "installed": k_ready,
                "blend": bspec["recipe"],
            })
        for vid, label, gender, loc in KOKORO_ENGLISH_VOICES:
            entries.append({
                "id": f"kokoro:{vid}",
                "engine": "kokoro",
                "name": label,
                "gender": gender,
                "locale": loc,
                "license": "Apache-2.0",
                "installed": k_ready,
            })

    if engine in (None, "", "pocket"):
        p_ready = status["pocket"]["installed"]
        for vid, label, gender, loc in POCKET_VOICES:
            entries.append({
                "id": f"pocket:{vid}",
                "engine": "pocket",
                "name": label,
                "gender": gender,
                "locale": loc,
                "license": "CC-BY-4.0",
                "installed": p_ready,
            })

    if engine in (None, "", "chatterbox"):
        c_ready = status["chatterbox"]["installed"]
        for vid, label, gender, loc in CHATTERBOX_VOICES:
            entries.append({
                "id": f"chatterbox:{vid}",
                "engine": "chatterbox",
                "name": label,
                "gender": gender,
                "locale": loc,
                "license": "MIT",
                "installed": c_ready,
            })

    if engine in (None, "", "qwen3"):
        q_ready = status["qwen3"]["installed"]
        for vid, label, gender, loc in QWEN3_VOICES:
            entries.append({
                "id": f"qwen3:{vid}",
                "engine": "qwen3",
                "name": label,
                "gender": gender,
                "locale": loc,
                "license": "Apache-2.0",
                "installed": q_ready,
            })

    if engine in (None, "", "orpheus"):
        o_ready = status["orpheus"]["installed"]
        for vid, label, gender, loc in ORPHEUS_VOICES:
            entries.append({
                "id": f"orpheus:{vid}",
                "engine": "orpheus",
                "name": label,
                "gender": gender,
                "locale": loc,
                "license": "Apache-2.0",
                "installed": o_ready,
            })

    return entries


# ---------------------------------------------------------------------------
# Model Downloaders (HuggingFace Hub, Clean Open Licenses Only)
# ---------------------------------------------------------------------------

def _hf_download(repo_id: str, filename: str, local_dir: Path, repo_type: str = "model") -> Path:
    from huggingface_hub import hf_hub_download

    local_dir.mkdir(parents=True, exist_ok=True)
    dst = local_dir / filename
    if dst.is_file() and dst.stat().st_size > 0:
        return dst
    path = hf_hub_download(
        repo_id=repo_id,
        filename=filename,
        local_dir=str(local_dir),
        repo_type=repo_type,
    )
    return Path(path)


def _convert_pt_voice_to_npy(pt_path: Path, npy_path: Path) -> None:
    """Convert a Kokoro v1.1 .pt [510,1,256] voice tensor to pure numpy .npy for zero-torch ONNX use."""
    if npy_path.is_file():
        return
    import numpy as np
    import torch

    tensor = torch.load(str(pt_path), map_location="cpu", weights_only=True)
    arr = tensor.detach().cpu().numpy().astype(np.float32)
    npy_path.parent.mkdir(parents=True, exist_ok=True)
    np.save(str(npy_path), arr)


def download_kokoro(models_root: Path) -> dict[str, Any]:
    dst = models_root / "kokoro-82m"
    dst.mkdir(parents=True, exist_ok=True)

    # Reuse existing verified Kokoro v1.0 INT8 + 54-voice pack if present locally.
    zoe_onnx = Path("/home/cowboy/zoe-voice/models/kokoro-v1.0.int8.onnx")
    zoe_voices = Path("/home/cowboy/zoe-voice/models/voices-v1.0.bin")
    dst_onnx = dst / "kokoro-v1.0.int8.onnx"
    dst_voices = dst / "voices-v1.0.bin"

    if zoe_onnx.is_file() and not dst_onnx.exists():
        os.symlink(zoe_onnx, dst_onnx)
    if zoe_voices.is_file() and not dst_voices.exists():
        os.symlink(zoe_voices, dst_voices)

    # Also fetch onnx-community/Kokoro-82M-v1.0-ONNX q4f16 + tokenizer metadata (Apache 2.0)
    for fn in ("config.json", "tokenizer.json", "tokenizer_config.json", "onnx/model_q4f16.onnx"):
        _hf_download("onnx-community/Kokoro-82M-v1.0-ONNX", fn, dst)

    # Fetch Kokoro v1.1 new English voices (af_maple, af_sol, bf_vale) and export to .npy
    extra_dir = dst / "extra_voices"
    extra_dir.mkdir(parents=True, exist_ok=True)
    for vname in ("af_maple", "af_sol", "bf_vale"):
        pt_p = _hf_download("hexgrad/Kokoro-82M-v1.1-zh", f"voices/{vname}.pt", dst / "v1_1_pt")
        try:
            _convert_pt_voice_to_npy(pt_p, extra_dir / f"{vname}.npy")
        except Exception as exc:
            print(f"  [kokoro] note: could not convert {vname}.pt -> .npy: {exc}", file=sys.stderr)

    return {"family": "kokoro", "status": "ok", "path": str(dst)}


def download_pocket(models_root: Path) -> dict[str, Any]:
    dst = models_root / "pocket-tts"
    dst.mkdir(parents=True, exist_ok=True)
    repo = "kyutai/pocket-tts-without-voice-cloning"

    core_files = [
        "README.md",
        "tts_b6369a24.safetensors",
        "tokenizer.model",
        "tokenizer.json",
    ]
    for fn in core_files:
        _hf_download(repo, fn, dst)

    for v in ("alba", "azelma", "cosette", "eponine", "fantine", "javert", "jean", "marius"):
        _hf_download(repo, f"embeddings/{v}.safetensors", dst)

    # Download v4 English embeddings matching pocket-tts v4.0+ checkpoints
    for v, _, _, _ in POCKET_VOICES:
        try:
            _hf_download(repo, f"languages/english/embeddings/{v}.safetensors", dst)
        except Exception:
            try:
                _hf_download(repo, f"embeddings_v3/{v}.safetensors", dst)
            except Exception:
                pass

    # Also fetch the 155 MB English INT8 LiteRT mobile bundle (CC BY 4.0)
    _hf_download("litert-community/pocket-tts", "pocket_tts_en_int8.litertlm", dst / "litert")

    return {"family": "pocket", "status": "ok", "path": str(dst)}


def download_chatterbox(models_root: Path) -> dict[str, Any]:
    dst = models_root / "chatterbox-turbo-onnx"
    dst.mkdir(parents=True, exist_ok=True)
    repo = "ResembleAI/chatterbox-turbo-ONNX"

    files = [
        "README.md",
        "config.json",
        "generation_config.json",
        "preprocessor_config.json",
        "tokenizer.json",
        "tokenizer_config.json",
        "onnx/embed_tokens_q4f16.onnx",
        "onnx/embed_tokens_q4f16.onnx_data",
        "onnx/language_model_q4f16.onnx",
        "onnx/language_model_q4f16.onnx_data",
        "onnx/speech_encoder_q4f16.onnx",
        "onnx/speech_encoder_q4f16.onnx_data",
        "onnx/conditional_decoder_q4f16.onnx",
        "onnx/conditional_decoder_q4f16.onnx_data",
    ]
    for fn in files:
        _hf_download(repo, fn, dst)

    return {"family": "chatterbox", "status": "ok", "path": str(dst)}


def download_qwen3(models_root: Path) -> dict[str, Any]:
    dst = models_root / "qwen3-tts-0.6b"
    dst.mkdir(parents=True, exist_ok=True)
    repo = "Qwen/Qwen3-TTS-12Hz-0.6B-CustomVoice"

    files = [
        "README.md",
        "config.json",
        "generation_config.json",
        "merges.txt",
        "vocab.json",
        "tokenizer_config.json",
        "preprocessor_config.json",
        "model.safetensors",
        "speech_tokenizer/config.json",
        "speech_tokenizer/configuration.json",
        "speech_tokenizer/preprocessor_config.json",
        "speech_tokenizer/model.safetensors",
    ]
    for fn in files:
        _hf_download(repo, fn, dst)

    return {"family": "qwen3", "status": "ok", "path": str(dst)}


def download_orpheus(models_root: Path) -> dict[str, Any]:
    dst = models_root / "orpheus-3b-gguf"
    dst.mkdir(parents=True, exist_ok=True)

    _hf_download("isaiahbjork/orpheus-3b-0.1-ft-Q4_K_M-GGUF", "orpheus-3b-0.1-ft-q4_k_m.gguf", dst)
    _hf_download("onnx-community/snac_24khz-ONNX", "config.json", dst / "snac_24khz")
    _hf_download("onnx-community/snac_24khz-ONNX", "onnx/decoder_model_int8.onnx", dst / "snac_24khz")

    return {"family": "orpheus", "status": "ok", "path": str(dst)}


def download_reference_clips(models_root: Path, count: int = 8) -> dict[str, Any]:
    """Download curated CC0 LibriVox 10-second reference WAV clips for zero-shot cloning."""
    from huggingface_hub import HfApi

    dst = models_root / "reference-voices"
    dst.mkdir(parents=True, exist_ok=True)
    repo = "RPGForgeAI/librivox-character-voices"
    api = HfApi()
    info = api.dataset_info(repo, files_metadata=True)
    wavs = sorted(
        [s for s in (info.siblings or []) if s.rfilename.endswith(".wav") and (s.size or 0) <= 1_500_000],
        key=lambda s: s.rfilename,
    )[:count]

    downloaded: list[dict[str, Any]] = []
    for s in wavs:
        p = _hf_download(repo, s.rfilename, dst, repo_type="dataset")
        downloaded.append({
            "file": s.rfilename,
            "local_path": str(p),
            "bytes": p.stat().st_size,
            "license": "CC0-1.0 / CC-BY (see RPGForgeAI/librivox-character-voices)",
        })
    idx = {"dataset": repo, "clips": downloaded}
    (dst / "index.json").write_text(json.dumps(idx, indent=2) + "\n", encoding="utf-8")
    return {"family": "refs", "status": "ok", "clips": len(downloaded), "path": str(dst)}


def write_models_manifest(models_root: Path) -> Path:
    status = get_family_status()
    manifest_path = models_root / "manifest.json"
    key_hashes: dict[str, str] = {}
    for fam, meta in MODEL_FAMILIES.items():
        marker = models_root / meta["subdir"] / meta["marker"]
        if marker.is_file():
            key_hashes[fam] = sha256_file(marker)
    payload = {
        "schema": "lume-open-weight-tts-manifest/v1",
        "models_dir": str(models_root),
        "families": status,
        "marker_sha256": key_hashes,
    }
    models_root.mkdir(parents=True, exist_ok=True)
    manifest_path.write_text(json.dumps(payload, indent=2) + "\n", encoding="utf-8")
    return manifest_path


def download_families(families: list[str]) -> dict[str, Any]:
    models_root = get_models_dir()
    handlers = {
        "kokoro": download_kokoro,
        "pocket": download_pocket,
        "chatterbox": download_chatterbox,
        "qwen3": download_qwen3,
        "orpheus": download_orpheus,
        "refs": download_reference_clips,
    }
    targets = list(handlers.keys()) if ("all" in families or not families) else families
    results: dict[str, Any] = {}
    for fam in targets:
        if fam not in handlers:
            raise ValueError(f"Unknown model family: {fam}. Expected one of {sorted(handlers)}")
        print(f"[Lume] Downloading {MODEL_FAMILIES[fam]['name']} ({MODEL_FAMILIES[fam]['license']})...", flush=True)
        results[fam] = handlers[fam](models_root)
    manifest = write_models_manifest(models_root)
    return {"manifest": str(manifest), "results": results, "status": get_family_status()}


# ---------------------------------------------------------------------------
# Unified Local Synthesis Across All 5 Engines
# ---------------------------------------------------------------------------

def _kokoro_lang_for_voice(voice_spec: str) -> str:
    first = voice_spec.split(",")[0].split(":")[0].strip().lower()
    if first in KOKORO_SIGNATURE_BLENDS:
        return KOKORO_SIGNATURE_BLENDS[first]["lang_code"]
    prefix_map = {
        "af_": "en-us", "am_": "en-us",
        "bf_": "en-gb", "bm_": "en-gb",
        "ef_": "es", "em_": "es",
        "ff_": "fr-fr",
        "hf_": "hi", "hm_": "hi",
        "if_": "it", "im_": "it",
        "jf_": "ja", "jm_": "ja",
        "pf_": "pt-br", "pm_": "pt-br",
        "zf_": "cmn", "zm_": "cmn",
    }
    for pref, code in prefix_map.items():
        if first.startswith(pref):
            return code
    return "en-us"


def _load_kokoro_model(onnx_p: Path, voices_p: Path, reuse_cache: bool = False):
    global _WARM_KOKORO, _WARM_KOKORO_KEY
    key = (str(onnx_p), str(voices_p))
    if reuse_cache and _WARM_KOKORO is not None and _WARM_KOKORO_KEY == key:
        return _WARM_KOKORO
    import onnxruntime as ort
    from kokoro_onnx import Kokoro

    sess = ort.InferenceSession(
        str(onnx_p),
        sess_options=_ort_session_options(),
        providers=["CPUExecutionProvider"],
    )
    model = Kokoro.from_session(sess, str(voices_p))
    if reuse_cache:
        _WARM_KOKORO = model
        _WARM_KOKORO_KEY = key
    return model


def _synthesize_kokoro_inprocess(
    text: str,
    spec: str,
    rate_pct: float,
    volume_pct: float,
    *,
    pitch_hz: float = 0.0,
    reuse_cache: bool = False,
) -> bytes:
    import numpy as np

    onnx_p, voices_p, extra_dir = resolve_kokoro_paths()
    if not onnx_p or not voices_p:
        raise RuntimeError("Kokoro-82M weights not found. Run: lume --download-models kokoro")

    excl_dir = get_models_dir() / "kokoro-82m" / "local_exclusive"
    local_meta = find_local_exclusive_spec(f"kokoro:{spec}") or find_local_exclusive_spec(spec)

    recipe = KOKORO_SIGNATURE_BLENDS[spec]["recipe"] if spec in KOKORO_SIGNATURE_BLENDS else spec
    if not recipe.strip():
        raise ValueError("Kokoro voice specification cannot be empty.")
    lang = str(local_meta.get("lang_code")) if (local_meta and local_meta.get("lang_code")) else _kokoro_lang_for_voice(spec)
    base_speed = float(local_meta.get("speed_scale", 1.0)) if local_meta else 1.0
    speed = max(0.5, min(2.0, base_speed * (1.0 + rate_pct / 100.0)))

    kokoro = _load_kokoro_model(onnx_p, voices_p, reuse_cache=reuse_cache)

    def load_style(name: str):
        if local_meta and local_meta.get("tensor_path") and name in (spec, str(local_meta.get("tensor", ""))):
            tp = Path(str(local_meta["tensor_path"])).expanduser()
            if tp.is_file():
                return np.load(str(tp)).astype(np.float32)
        excl_npy = excl_dir / f"{name}.npy"
        if excl_npy.is_file():
            return np.load(str(excl_npy)).astype(np.float32)
        if name in kokoro.voices:
            return np.asarray(kokoro.voices[name], dtype=np.float32)
        npy = extra_dir / f"{name}.npy"
        if npy.is_file():
            return np.load(str(npy)).astype(np.float32)
        raise ValueError(f"Unknown Kokoro voice: {name}")

    if "," in recipe or ":" in recipe:
        acc = None
        wsum = 0.0
        for part in recipe.split(","):
            part = part.strip()
            if not part:
                continue
            if ":" in part:
                vname, wraw = part.split(":", 1)
                try:
                    w = float(wraw)
                except ValueError as exc:
                    raise ValueError(f"Invalid Kokoro blend weight in '{part}': {wraw}") from exc
                if not math.isfinite(w) or w < 0.0:
                    raise ValueError(f"Invalid Kokoro blend weight in '{part}': {wraw}")
            else:
                vname, w = part, 1.0
            vname = vname.strip()
            if not vname:
                raise ValueError(f"Empty voice name in Kokoro blend: {recipe}")
            vec = load_style(vname)
            acc = vec * w if acc is None else (acc + vec * w)
            wsum += w
        if acc is None or wsum <= 0.0:
            raise ValueError(f"Invalid Kokoro blend specification: {recipe}")
        voice_arg = (acc / wsum).astype(np.float32)
    else:
        voice_arg = load_style(recipe)

    samples, sr = kokoro.create(text, voice=voice_arg, speed=float(speed), lang=lang)
    formant_scale = float(local_meta.get("formant_scale", 1.0)) if local_meta else 1.0
    pitch_scale = float(local_meta.get("pitch_scale", 1.0)) if local_meta else 1.0
    if abs(pitch_hz) >= 0.5:
        pitch_scale *= max(0.72, min(1.45, 1.0 + (float(pitch_hz) / 210.0)))
    samples = _apply_pitch_formant_rubberband(samples, int(sr), formant_scale=formant_scale, pitch_scale=pitch_scale)
    return encode_stereo_44k_wav(samples, int(sr), volume_pct=volume_pct)


def _synthesize_kokoro_direct(
    text: str,
    spec: str,
    rate_pct: float,
    volume_pct: float,
    *,
    pitch_hz: float = 0.0,
    reuse_cache: bool = False,
) -> bytes:
    """Synthesize via Kokoro-82M ONNX with optional [510,1,256] voice blending."""
    if _has_inprocess_module("kokoro_onnx") and _has_inprocess_module("onnxruntime"):
        return _synthesize_kokoro_inprocess(
            text, spec, rate_pct, volume_pct, pitch_hz=pitch_hz, reuse_cache=reuse_cache
        )

    onnx_p, voices_p, extra_dir = resolve_kokoro_paths()
    if not onnx_p or not voices_p:
        raise RuntimeError("Kokoro-82M weights not found. Run: lume --download-models kokoro")

    py_bin = find_python_with_module("kokoro_onnx")
    if not py_bin:
        raise RuntimeError("kokoro_onnx package not found in Python runtime.")

    proc = subprocess.run(
        [
            py_bin,
            str(Path(__file__).resolve()),
            "speak",
            "--voice", f"kokoro:{spec}",
            "--text", text,
            "--rate", str(rate_pct),
            "--pitch", str(pitch_hz),
            "--volume", str(volume_pct),
            "--stdout-wav",
        ],
        capture_output=True,
        timeout=60,
    )
    if proc.returncode != 0 or not proc.stdout.startswith(b"RIFF"):
        raise RuntimeError(f"Kokoro synthesis failed: {proc.stderr.decode('utf-8', 'replace').strip()}")
    return proc.stdout


def _synthesize_pocket_inprocess(
    text: str,
    voice_name: str,
    volume_pct: float,
    *,
    reuse_cache: bool = False,
) -> bytes:
    global _WARM_POCKET
    if not voice_name.strip():
        raise ValueError("Pocket voice name cannot be empty.")
    import torch
    from pocket_tts import TTSModel

    torch.set_num_threads(default_cpu_threads())
    pocket_dir = get_models_dir() / "pocket-tts"
    voice_arg = voice_name
    v4_cand = pocket_dir / "languages" / "english" / "embeddings" / f"{voice_name}.safetensors"
    if Path(voice_name).is_file():
        voice_arg = str(Path(voice_name).resolve())
    elif v4_cand.is_file():
        voice_arg = str(v4_cand)

    if reuse_cache and _WARM_POCKET is not None:
        model = _WARM_POCKET
    else:
        model = TTSModel.load_model()
        if reuse_cache:
            _WARM_POCKET = model

    if reuse_cache and voice_arg in _WARM_POCKET_STATES:
        state = _WARM_POCKET_STATES[voice_arg]
    else:
        state = model.get_state_for_audio_prompt(voice_arg)
        if reuse_cache:
            if len(_WARM_POCKET_STATES) >= 8:
                _WARM_POCKET_STATES.clear()
            _WARM_POCKET_STATES[voice_arg] = state

    audio = model.generate_audio(state, text)
    arr = audio.detach().cpu().numpy()
    return encode_stereo_44k_wav(arr, int(model.sample_rate), volume_pct=volume_pct)


def _synthesize_pocket_direct(
    text: str,
    voice_name: str,
    volume_pct: float,
    *,
    reuse_cache: bool = False,
) -> bytes:
    """Synthesize via Kyutai Pocket TTS on CPU (~200 ms first chunk)."""
    if _has_inprocess_module("pocket_tts") and _has_inprocess_module("torch"):
        return _synthesize_pocket_inprocess(text, voice_name, volume_pct, reuse_cache=reuse_cache)

    py_bin = find_python_with_module("pocket_tts")
    if not py_bin:
        raise RuntimeError("pocket_tts package not installed in Lume venv.")

    proc = subprocess.run(
        [
            py_bin,
            str(Path(__file__).resolve()),
            "speak",
            "--voice", f"pocket:{voice_name}",
            "--text", text,
            "--volume", str(volume_pct),
            "--stdout-wav",
        ],
        capture_output=True,
        timeout=90,
    )
    if proc.returncode != 0 or not proc.stdout.startswith(b"RIFF"):
        raise RuntimeError(f"Pocket TTS synthesis failed: {proc.stderr.decode('utf-8', 'replace').strip()}")
    return proc.stdout


def _synthesize_orpheus_direct(text: str, voice_name: str, volume_pct: float) -> bytes:
    """Synthesize via Orpheus 3B Q4_K_M GGUF (llama.cpp) + SNAC 24 kHz ONNX decoder."""
    min_ram = int(os.environ.get("LUME_ORPHEUS_MIN_RAM_MB", "2400"))
    avail_ram = get_available_ram_mb()
    if avail_ram < min_ram:
        raise RuntimeError(
            f"Orpheus 3B requires >= {min_ram} MiB available RAM (currently {avail_ram} MiB); "
            "falling back to fast local Kokoro."
        )

    orpheus_dir = get_models_dir() / "orpheus-3b-gguf"
    gguf_path = orpheus_dir / "orpheus-3b-0.1-ft-q4_k_m.gguf"
    snac_onnx = orpheus_dir / "snac_24khz" / "onnx" / "decoder_model_int8.onnx"
    llama_bin = find_llama_completion_bin()
    if not gguf_path.is_file() or not snac_onnx.is_file():
        raise RuntimeError("Orpheus GGUF or SNAC ONNX not found. Run: lume --download-models orpheus")
    if not llama_bin:
        raise RuntimeError("llama-completion / llama-cli binary not found for Orpheus GGUF.")

    word_count = max(1, len(text.split()))
    # Orpheus SNAC 24kHz emits 7 tokens/frame @ ~12Hz (~84 tok/s, ~42-56 tok/word);
    # stop cleanly at <custom_token_2> (end-of-speech) so full sentences never truncate.
    n_pred = min(840, max(224, word_count * 56))
    prompt = f"<|audio|>{voice_name}: {text}<|eot_id|><custom_token_4>"
    ctx_size = min(2048, max(1024, len(prompt) + n_pred + 128))
    proc = subprocess.run(
        [
            llama_bin,
            "-m", str(gguf_path),
            "-p", prompt,
            "-n", str(n_pred),
            "-c", str(ctx_size),
            "-no-cnv",
            "-r", "<custom_token_2>",
            "-t", str(default_cpu_threads()),
            "--temp", "0.6",
            "--top-p", "0.9",
            "--repeat-penalty", "1.1",
            "--no-display-prompt",
            "--special",
            "-ngl", "0",
        ],
        stdin=subprocess.DEVNULL,
        capture_output=True,
        text=True,
        timeout=max(75, int(n_pred * 0.45) + 30),
    )
    if proc.returncode != 0:
        err_tail = (proc.stderr or proc.stdout or "").strip().splitlines()[-8:]
        detail = " | ".join(err_tail) if err_tail else "unknown error"
        raise RuntimeError(f"Orpheus llama-completion exited with code {proc.returncode}: {detail}")
    raw_out = proc.stdout or ""
    eos_pos = raw_out.find("<custom_token_2>")
    if eos_pos >= 0:
        raw_out = raw_out[:eos_pos]
    tok_ids = [int(m) for m in re.findall(r"<custom_token_(\d+)>", raw_out)]
    # Orpheus audio codes start at custom_token_10 (offset 10) in 7-token SNAC frames
    codes = [t - 10 for t in tok_ids if t >= 10]
    n_frames = len(codes) // 7
    if n_frames < 1:
        raise RuntimeError("Orpheus produced no SNAC audio frames.")

    import numpy as np
    import onnxruntime as ort

    l0, l1, l2 = [], [], []
    for i in range(n_frames):
        base = i * 7
        c0 = codes[base + 0] % 4096
        c1 = (codes[base + 1] - 4096) % 4096
        c2 = (codes[base + 2] - 2 * 4096) % 4096
        c3 = (codes[base + 3] - 3 * 4096) % 4096
        c4 = (codes[base + 4] - 4 * 4096) % 4096
        c5 = (codes[base + 5] - 5 * 4096) % 4096
        c6 = (codes[base + 6] - 6 * 4096) % 4096
        l0.append(c0)
        l1.extend([c1, c4])
        l2.extend([c2, c3, c5, c6])

    sess = ort.InferenceSession(
        str(snac_onnx),
        sess_options=_ort_session_options(),
        providers=["CPUExecutionProvider"],
    )
    in_names = [inp.name for inp in sess.get_inputs()]
    feeds = {
        in_names[0]: np.asarray([l0], dtype=np.int64),
        in_names[1]: np.asarray([l1], dtype=np.int64),
        in_names[2]: np.asarray([l2], dtype=np.int64),
    }
    audio = sess.run(None, feeds)[0].reshape(-1)
    return encode_stereo_44k_wav(audio, 24000, volume_pct=volume_pct)


def _synthesize_qwen3_inprocess(text: str, voice_name: str, volume_pct: float, instruct: str = "") -> bytes:
    import torch
    from qwen_tts import Qwen3TTSModel

    qwen_dir = get_models_dir() / "qwen3-tts-0.6b"
    torch.set_num_threads(default_cpu_threads())
    word_count = max(1, len(text.split()))
    max_tokens = min(220, max(64, word_count * 14))

    try:
        model = Qwen3TTSModel.from_pretrained(str(qwen_dir), device_map="cpu", dtype=torch.bfloat16)
    except Exception:
        model = Qwen3TTSModel.from_pretrained(str(qwen_dir), device_map="cpu", dtype=torch.float32)

    try:
        wavs, sr = model.generate_custom_voice(
            text=text,
            language="English",
            speaker=voice_name,
            instruct=instruct or None,
            max_new_tokens=max_tokens,
        )
        return encode_stereo_44k_wav(wavs[0], int(sr), volume_pct=volume_pct)
    finally:
        del model
        gc.collect()


def _synthesize_qwen3_direct(text: str, voice_name: str, volume_pct: float, instruct: str = "") -> bytes:
    """Synthesize via Qwen3-TTS-12Hz-0.6B-CustomVoice (Apache 2.0) with RAM guard and bfloat16."""
    min_ram = int(os.environ.get("LUME_QWEN3_MIN_RAM_MB", "2800"))
    avail_ram = get_available_ram_mb()
    if avail_ram < min_ram:
        raise RuntimeError(
            f"Qwen3-TTS 0.6B requires >= {min_ram} MiB available RAM (currently {avail_ram} MiB); "
            "falling back to fast local Kokoro."
        )

    qwen_dir = get_models_dir() / "qwen3-tts-0.6b"
    if not (qwen_dir / "model.safetensors").is_file():
        raise RuntimeError("Qwen3-TTS 0.6B weights not found. Run: lume --download-models qwen3")

    if _has_inprocess_module("qwen_tts") and _has_inprocess_module("torch"):
        return _synthesize_qwen3_inprocess(text, voice_name, volume_pct, instruct=instruct)

    py_bin = find_python_with_module("qwen_tts")
    if not py_bin:
        raise RuntimeError("qwen-tts runtime package not installed in Lume venv.")

    proc = subprocess.run(
        [
            py_bin,
            str(Path(__file__).resolve()),
            "speak",
            "--voice", f"qwen3:{voice_name}",
            "--text", text,
            "--volume", str(volume_pct),
            "--instruct", instruct,
            "--stdout-wav",
        ],
        capture_output=True,
        timeout=90,
    )
    if proc.returncode != 0 or not proc.stdout.startswith(b"RIFF"):
        raise RuntimeError(f"Qwen3-TTS synthesis failed: {proc.stderr.decode('utf-8', 'replace').strip()}")
    return proc.stdout


def _synthesize_chatterbox_inprocess(text: str, cb_dir: Path, ref_wav: Path, volume_pct: float) -> bytes:
    import numpy as np
    import onnxruntime as ort
    import soundfile as sf
    from tokenizers import Tokenizer

    start_speech_token = 6561
    stop_speech_token = 6562
    silence_token = 4299
    num_kv_heads = 16
    head_dim = 64

    tok = Tokenizer.from_file(str(cb_dir / "tokenizer.json"))
    ref, sr = sf.read(str(ref_wav), dtype="float32")
    if ref.ndim == 2:
        ref = ref.mean(axis=1)
    if sr != 24000:
        out_len = max(1, int(round(ref.size * 24000 / sr)))
        ref = np.interp(
            np.linspace(0, 1, out_len, endpoint=False),
            np.linspace(0, 1, ref.size, endpoint=False),
            ref,
        ).astype(np.float32)
    ref = ref[: 24000 * 10]
    audio_values = ref[np.newaxis, :].astype(np.float32)

    opts = _ort_session_options()
    enc_sess = ort.InferenceSession(str(cb_dir / "onnx" / "speech_encoder_q4f16.onnx"), sess_options=opts, providers=["CPUExecutionProvider"])
    emb_sess = ort.InferenceSession(str(cb_dir / "onnx" / "embed_tokens_q4f16.onnx"), sess_options=opts, providers=["CPUExecutionProvider"])
    lm_sess = ort.InferenceSession(str(cb_dir / "onnx" / "language_model_q4f16.onnx"), sess_options=opts, providers=["CPUExecutionProvider"])
    dec_sess = ort.InferenceSession(str(cb_dir / "onnx" / "conditional_decoder_q4f16.onnx"), sess_options=opts, providers=["CPUExecutionProvider"])

    input_ids = np.asarray([tok.encode(text).ids], dtype=np.int64)
    penalty = 1.2
    past_key_values: dict[str, Any] = {}
    attention_mask_buf = None
    cur_mask_len = 0
    position_ids = None
    prompt_token = None
    speaker_embeddings = None
    speaker_features = None

    max_steps = min(220, max(60, len(text.split()) * 16))
    gen_buf = np.empty((1, max_steps + 1), dtype=np.int64)
    gen_buf[0, 0] = start_speech_token
    gen_len = 1
    for step in range(max_steps):
        inputs_embeds = emb_sess.run(None, {"input_ids": input_ids})[0]
        if step == 0:
            cond_emb, prompt_token, speaker_embeddings, speaker_features = enc_sess.run(
                None, {"audio_values": audio_values}
            )
            inputs_embeds = np.concatenate((cond_emb, inputs_embeds), axis=1)
            batch_size, seq_len, _ = inputs_embeds.shape
            past_key_values = {
                inp.name: np.zeros(
                    [batch_size, num_kv_heads, 0, head_dim],
                    dtype=np.float16 if inp.type == "tensor(float16)" else np.float32,
                )
                for inp in lm_sess.get_inputs()
                if "past_key_values" in inp.name
            }
            attention_mask_buf = np.ones((batch_size, seq_len + max_steps + 1), dtype=np.int64)
            cur_mask_len = seq_len
            position_ids = np.arange(seq_len, dtype=np.int64).reshape(1, -1).repeat(batch_size, axis=0)

        outs = lm_sess.run(
            None,
            dict(
                inputs_embeds=inputs_embeds,
                attention_mask=attention_mask_buf[:, :cur_mask_len],
                position_ids=position_ids,
                **past_key_values,
            ),
        )
        logits = outs[0][:, -1, :]
        present_key_values = outs[1:]

        gen_view = gen_buf[:, :gen_len]
        score = np.take_along_axis(logits, gen_view, axis=1)
        score = np.where(score < 0, score * penalty, score / penalty)
        logits_proc = logits.copy()
        np.put_along_axis(logits_proc, gen_view, score, axis=1)

        input_ids = np.argmax(logits_proc, axis=-1, keepdims=True).astype(np.int64)
        gen_buf[:, gen_len] = input_ids[:, 0]
        gen_len += 1
        if (input_ids.flatten() == stop_speech_token).all():
            break

        cur_mask_len += 1
        position_ids = position_ids[:, -1:] + 1
        for j, key in enumerate(past_key_values):
            past_key_values[key] = present_key_values[j]

    generate_tokens = gen_buf[:, :gen_len]

    speech_tokens = generate_tokens[:, 1:-1] if generate_tokens.shape[1] > 2 else generate_tokens[:, 1:]
    silence_tokens = np.full((speech_tokens.shape[0], 3), silence_token, dtype=np.int64)
    speech_tokens = np.concatenate([prompt_token, speech_tokens, silence_tokens], axis=1)

    wav = dec_sess.run(
        None,
        dict(
            speech_tokens=speech_tokens,
            speaker_embeddings=speaker_embeddings,
            speaker_features=speaker_features,
        ),
    )[0].reshape(-1)
    return encode_stereo_44k_wav(wav, 24000, volume_pct=volume_pct)


def _synthesize_chatterbox_direct(text: str, voice_name: str, volume_pct: float) -> bytes:
    """Synthesize via Chatterbox Turbo ONNX (q4f16 CPU ONNX runtime)."""
    min_ram = int(os.environ.get("LUME_CHATTERBOX_MIN_RAM_MB", "1100"))
    avail_ram = get_available_ram_mb()
    if avail_ram < min_ram:
        raise RuntimeError(
            f"Chatterbox Turbo requires >= {min_ram} MiB available RAM (currently {avail_ram} MiB); "
            "falling back to fast local Kokoro."
        )

    cb_dir = get_models_dir() / "chatterbox-turbo-onnx"
    if not (cb_dir / "onnx" / "language_model_q4f16.onnx_data").is_file():
        raise RuntimeError("Chatterbox Turbo ONNX weights not found. Run: lume --download-models chatterbox")

    # Select reference WAV (explicit path, named Female/Male Chatterbox preset, or first CC0 clip)
    ref_wav: Path | None = None
    refs_dir = get_models_dir() / "reference-voices" / "data"
    if Path(voice_name).is_file():
        ref_wav = Path(voice_name)
    elif voice_name.lower() in CHATTERBOX_REF_CLIPS:
        cand = refs_dir / CHATTERBOX_REF_CLIPS[voice_name.lower()]
        if cand.is_file():
            ref_wav = cand
    if ref_wav is None and refs_dir.is_dir():
        cands = sorted(refs_dir.glob("*.wav"))
        if cands:
            ref_wav = cands[0]
    if ref_wav is None:
        raise RuntimeError("Chatterbox requires a reference WAV clip. Run: lume --download-models refs")

    if (
        _has_inprocess_module("onnxruntime")
        and _has_inprocess_module("soundfile")
        and _has_inprocess_module("tokenizers")
    ):
        return _synthesize_chatterbox_inprocess(text, cb_dir, ref_wav, volume_pct)

    py_bin = find_python_with_module("onnxruntime")
    if not py_bin:
        raise RuntimeError("onnxruntime not available.")

    proc = subprocess.run(
        [
            py_bin,
            str(Path(__file__).resolve()),
            "speak",
            "--voice", f"chatterbox:{voice_name}",
            "--text", text,
            "--volume", str(volume_pct),
            "--stdout-wav",
        ],
        capture_output=True,
        timeout=90,
    )
    if proc.returncode != 0 or not proc.stdout.startswith(b"RIFF"):
        raise RuntimeError(f"Chatterbox synthesis failed: {proc.stderr.decode('utf-8', 'replace').strip()}")
    return proc.stdout


def synthesize_open_weight_wav(
    text: str,
    voice_id: str,
    *,
    rate: str | int | float = 0,
    pitch: str | int | float = 0,
    volume: str | int | float = 0,
    instruct: str = "",
    reuse_cache: bool = False,
) -> bytes:
    """Synthesize 44.1 kHz stereo PCM16 WAV bytes from any open-weight local TTS engine."""
    if ":" not in voice_id:
        raise ValueError(f"Expected '<engine>:<voice>' voice ID, got: {voice_id}")
    engine, spec = voice_id.split(":", 1)
    engine = engine.strip().lower()
    spec = spec.strip()
    rate_pct = _parse_offset(rate, 0.0)
    pitch_hz = _parse_offset(pitch, 0.0)
    vol_pct = _parse_offset(volume, 0.0)

    if engine == "kokoro":
        return _synthesize_kokoro_direct(text, spec, rate_pct, vol_pct, pitch_hz=pitch_hz, reuse_cache=reuse_cache)
    if engine == "pocket":
        return _synthesize_pocket_direct(text, spec, vol_pct, reuse_cache=reuse_cache)
    if engine == "chatterbox":
        return _synthesize_chatterbox_direct(text, spec, vol_pct)
    if engine == "qwen3":
        return _synthesize_qwen3_direct(text, spec, vol_pct, instruct=instruct)
    if engine == "orpheus":
        return _synthesize_orpheus_direct(text, spec, vol_pct)
    raise ValueError(f"Unsupported local engine: {engine}")


# ---------------------------------------------------------------------------
# Lightweight Warm Loopback Daemon (:8779) for Fast Kokoro & Pocket TTS
# ---------------------------------------------------------------------------

class _ReusableThreadingHTTPServer(socketserver.ThreadingMixIn, http.server.HTTPServer):
    daemon_threads = True
    allow_reuse_address = True


def serve_warm_loopback(host: str = "127.0.0.1", port: int = 8779, idle_timeout: float = 600.0) -> int:
    """Serve fast local TTS engines (kokoro, pocket) from warm RAM on loopback with auto idle-exit."""
    last_activity = [time.monotonic()]
    stop_event = threading.Event()

    class Handler(http.server.BaseHTTPRequestHandler):
        def log_message(self, fmt: str, *args: Any) -> None:
            return

        def _send_json(self, code: int, payload: dict[str, Any]) -> None:
            raw = json.dumps(payload).encode("utf-8")
            self.send_response(code)
            self.send_header("Content-Type", "application/json")
            self.send_header("Content-Length", str(len(raw)))
            self.end_headers()
            self.wfile.write(raw)

        def do_GET(self) -> None:
            last_activity[0] = time.monotonic()
            if self.path == "/health":
                self._send_json(
                    200,
                    {
                        "status": "ok",
                        "engines": ["kokoro", "pocket"],
                        "loaded": {
                            "kokoro": _WARM_KOKORO is not None,
                            "pocket": _WARM_POCKET is not None,
                        },
                        "available_ram_mb": get_available_ram_mb(),
                        "threads": default_cpu_threads(),
                    },
                )
                return
            self._send_json(404, {"error": "not found"})

        def do_POST(self) -> None:
            last_activity[0] = time.monotonic()
            if self.path == "/shutdown":
                self._send_json(200, {"status": "shutting_down"})
                stop_event.set()
                threading.Thread(target=self.server.shutdown, daemon=True).start()
                return
            if self.path != "/synthesize":
                self._send_json(404, {"error": "not found"})
                return

            try:
                length = int(self.headers.get("Content-Length", "0"))
                if length <= 0 or length > 262144:
                    self._send_json(400, {"error": "invalid payload length"})
                    return
                body = json.loads(self.rfile.read(length).decode("utf-8"))
                if not isinstance(body, dict):
                    self._send_json(400, {"error": "expected JSON object"})
                    return
                voice_id = str(body.get("voice", "")).strip()
                text = str(body.get("text", "")).strip()
                engine = voice_id.split(":", 1)[0].lower() if ":" in voice_id else ""
                if engine not in ("kokoro", "pocket") or not text:
                    self._send_json(400, {"error": "warm loopback handles kokoro and pocket voices only"})
                    return

                with _WARM_LOCK:
                    wav = synthesize_open_weight_wav(
                        text,
                        voice_id,
                        rate=body.get("rate", 0),
                        pitch=body.get("pitch", 0),
                        volume=body.get("volume", 0),
                        reuse_cache=True,
                    )
                last_activity[0] = time.monotonic()
                self.send_response(200)
                self.send_header("Content-Type", "audio/wav")
                self.send_header("Content-Length", str(len(wav)))
                self.end_headers()
                self.wfile.write(wav)
            except ValueError as exc:
                self._send_json(400, {"error": str(exc)})
            except Exception as exc:
                self._send_json(500, {"error": str(exc)})

    try:
        server = _ReusableThreadingHTTPServer((host, int(port)), Handler)
    except OSError:
        # Another warm Lume loopback server is already listening on this port.
        return 0

    def _on_signal(_signum: int, _frame: Any) -> None:
        stop_event.set()
        threading.Thread(target=server.shutdown, daemon=True).start()

    signal.signal(signal.SIGTERM, _on_signal)
    signal.signal(signal.SIGINT, _on_signal)

    if idle_timeout > 0:
        def _watchdog() -> None:
            while not stop_event.wait(5.0):
                if (time.monotonic() - last_activity[0]) >= idle_timeout:
                    stop_event.set()
                    server.shutdown()
                    return

        threading.Thread(target=_watchdog, daemon=True).start()

    try:
        server.serve_forever(poll_interval=0.5)
    finally:
        server.server_close()
    return 0


# ---------------------------------------------------------------------------
# CLI Entrypoint
# ---------------------------------------------------------------------------

def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(prog="lume-local-tts", description="Lume Open-Weight Local Voice Hub")
    sub = parser.add_subparsers(dest="cmd", required=True)

    p_stat = sub.add_parser("status", help="Show local open-weight model download status")
    p_stat.add_argument("--json", action="store_true")

    p_list = sub.add_parser("list-voices", help="List available open-weight local voices")
    p_list.add_argument("--engine", default="")
    p_list.add_argument("--json", action="store_true")

    p_dl = sub.add_parser("download", help="Download open-weight local TTS models")
    p_dl.add_argument("families", nargs="*", default=["all"])
    p_dl.add_argument("--json", action="store_true")

    p_sp = sub.add_parser("speak", help="Synthesize text to 44.1 kHz stereo WAV")
    p_sp.add_argument("--voice", required=True, help="e.g. kokoro:af_heart, kokoro:lume_velvet, pocket:alba, orpheus:tara")
    p_sp.add_argument("--text", required=True)
    p_sp.add_argument("--rate", default="0")
    p_sp.add_argument("--pitch", default="0")
    p_sp.add_argument("--volume", default="0")
    p_sp.add_argument("--instruct", default="")
    p_sp.add_argument("--output", default="")
    p_sp.add_argument("--stdout-wav", action="store_true")

    p_srv = sub.add_parser("serve", help="Run lightweight warm loopback server for fast Kokoro/Pocket TTS")
    p_srv.add_argument("--host", default="127.0.0.1")
    p_srv.add_argument("--port", type=int, default=8779)
    p_srv.add_argument("--idle-timeout", type=float, default=600.0)

    args = parser.parse_args(argv)

    if args.cmd == "serve":
        return serve_warm_loopback(host=args.host, port=args.port, idle_timeout=args.idle_timeout)

    if args.cmd == "status":
        st = get_family_status()
        if args.json:
            print(json.dumps({"models_dir": str(get_models_dir()), "families": st}, indent=2))
        else:
            print(f"Lume Open-Weight Models Directory: {get_models_dir()}")
            for fam, info in st.items():
                mark = "READY" if info["installed"] else "NOT DOWNLOADED"
                print(f"  {fam:<12} [{mark:<14}] {info['size_mb']:7.1f} MB  {info['name']} ({info['license']})")
        return 0

    if args.cmd == "list-voices":
        items = list_open_weight_voices(args.engine or None)
        if args.json:
            print(json.dumps(items, indent=2))
        else:
            for item in items:
                flag = "OK" if item["installed"] else "--"
                extra = f"  [blend: {item['blend']}]" if item.get("blend") else ""
                print(f"  [{flag}] {item['id']:<26} {item['gender']:<7} {item['locale']:<6} {item['name']}{extra}")
        return 0

    if args.cmd == "download":
        res = download_families(args.families)
        if args.json:
            print(json.dumps(res, indent=2))
        else:
            print(f"Manifest written: {res['manifest']}")
            for fam, info in res["status"].items():
                mark = "READY" if info["installed"] else "PENDING"
                print(f"  {fam:<12} [{mark:<7}] {info['size_mb']:7.1f} MB  {info['name']}")
        return 0

    if args.cmd == "speak":
        wav_bytes = synthesize_open_weight_wav(
            args.text,
            args.voice,
            rate=args.rate,
            pitch=args.pitch,
            volume=args.volume,
            instruct=args.instruct,
        )
        if args.stdout_wav:
            sys.stdout.buffer.write(wav_bytes)
            sys.stdout.buffer.flush()
        elif args.output:
            out_p = Path(args.output)
            out_p.parent.mkdir(parents=True, exist_ok=True)
            out_p.write_bytes(wav_bytes)
            print(f"Wrote {len(wav_bytes)} bytes to {out_p}")
        else:
            print(f"Synthesized {len(wav_bytes)} WAV bytes for {args.voice}")
        return 0

    return 1


if __name__ == "__main__":
    raise SystemExit(main())
