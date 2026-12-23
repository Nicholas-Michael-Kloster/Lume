"""Audio equalizer, creative effect presets, low-latency chunking, and cross-platform playback for Lume."""

from __future__ import annotations

import copy
import json
import math
import os
import re
import shutil
import subprocess
import sys
import tempfile
import threading
from pathlib import Path
from typing import Any, Callable


def get_user_config_dir() -> Path:
    """Return the OS-appropriate per-user configuration directory for Lume."""
    override = os.environ.get("LUME_CONFIG_DIR")
    if override:
        return Path(override).expanduser()
    if sys.platform == "win32":
        appdata = os.environ.get("APPDATA")
        base = Path(appdata) if appdata else (Path.home() / "AppData" / "Roaming")
        return base / "Lume"
    if sys.platform == "darwin":
        return Path.home() / "Library" / "Application Support" / "Lume"
    xdg = os.environ.get("XDG_CONFIG_HOME")
    base = Path(xdg).expanduser() if xdg else (Path.home() / ".config")
    return base / "lume"


_HERE = Path(__file__).resolve().parent
REPO_PROFILES_FILE = (
    _HERE / "voice_profiles.json"
    if (_HERE / "voice_profiles.json").is_file()
    else (_HERE.parent / "voice_profiles.json")
)
USER_PROFILES_FILE = get_user_config_dir() / "voice_profiles.json"

EQ_BANDS: list[dict[str, Any]] = [
    {"key": "warmth",   "freq": 120,  "q": 1.0, "label": "Warmth",   "hz_label": "120 Hz"},
    {"key": "body",     "freq": 350,  "q": 1.0, "label": "Body",     "hz_label": "350 Hz"},
    {"key": "mid",      "freq": 1200, "q": 1.0, "label": "Mid",      "hz_label": "1.2 kHz"},
    {"key": "presence", "freq": 3200, "q": 1.1, "label": "Presence", "hz_label": "3.2 kHz"},
    {"key": "air",      "freq": 9000, "q": 0.9, "label": "Air",      "hz_label": "9 kHz"},
]

DEFAULT_EQ: dict[str, float] = {b["key"]: 0.0 for b in EQ_BANDS}

MALE_SHORTCUTS: dict[str, str] = {
    "guy":     "en-US-GuyNeural",
    "ryan":    "en-GB-RyanNeural",
    "william": "en-AU-WilliamNeural",
    "connor":  "en-IE-ConnorNeural",
    "alex":    "en-US-BrianMultilingualNeural",
    "brian":   "en-US-BrianNeural",
}


def clamp(val: float, lo: float, hi: float, *, default: float | None = None) -> float:
    """Clamp numeric value cleanly between lo and hi, guarding against NaN/Inf."""
    fval = float(val)
    if not math.isfinite(fval):
        if default is not None:
            return max(lo, min(hi, float(default)))
        raise ValueError(f"Non-finite numeric value: {val!r}")
    return max(lo, min(hi, fval))


def format_pitch(hz: int | float) -> str:
    """Format an integer pitch offset like '-4Hz' or '+0Hz'."""
    val = int(round(clamp(float(hz), -200.0, 200.0, default=0.0)))
    return f"{val:+d}Hz"


def format_rate(pct: int | float) -> str:
    """Format an integer speed offset like '-4%' or '+15%'."""
    val = int(round(clamp(float(pct), -100.0, 300.0, default=0.0)))
    return f"{val:+d}%"


def format_volume(pct: int | float) -> str:
    """Format an integer volume offset like '+0%' or '+10%'."""
    val = int(round(clamp(float(pct), -100.0, 200.0, default=0.0)))
    return f"{val:+d}%"


def parse_signed_int(raw: str | int | float, unit: str = "") -> int:
    """Parse strings like '-4Hz', '+15%', '0', or finite numbers into a signed int."""
    if isinstance(raw, (int, float)) and not isinstance(raw, bool):
        if not math.isfinite(float(raw)):
            raise ValueError(f"Non-finite value: {raw!r}")
        return int(round(raw))
    if not isinstance(raw, str):
        raise ValueError(f"Invalid value: {raw!r}")
    s = raw.strip()
    if unit:
        s = re.sub(rf"{re.escape(unit)}$", "", s, flags=re.IGNORECASE).strip()
    s = re.sub(r"(?:hz|%)$", "", s, flags=re.IGNORECASE).strip()
    if not re.fullmatch(r"[+-]?\d+", s):
        raise ValueError(f"Expected signed integer (e.g. +0{unit}, -4{unit}), got {raw!r}")
    return int(s)


def normalize_eq(eq: dict[str, Any] | None) -> dict[str, float]:
    """Return a clean 5-band EQ dict clamped to [-12.0, 12.0] dB (non-finite -> 0.0)."""
    out = dict(DEFAULT_EQ)
    if not isinstance(eq, dict):
        return out
    for key in DEFAULT_EQ:
        if key in eq:
            try:
                fval = float(eq[key])
            except (TypeError, ValueError):
                fval = 0.0
            out[key] = round(clamp(fval, -12.0, 12.0, default=0.0), 2)
    return out


def parse_eq_arg(raw: str, base_eq: dict[str, float] | None = None) -> dict[str, float]:
    """Parse a 5-band EQ spec from '1.5,-1,0,2,3.5' or 'warmth=2,air=3.5'."""
    if not isinstance(raw, str) or not raw.strip():
        raise ValueError("EQ specification cannot be empty.")
    text = raw.strip()
    band_keys = [b["key"] for b in EQ_BANDS]

    if "=" in text:
        out = normalize_eq(base_eq)
        for token in text.split(","):
            part = token.strip()
            if not part:
                continue
            if "=" not in part:
                raise ValueError(f"Invalid key=value token in EQ spec: {part!r}")
            k, v = part.split("=", 1)
            key = k.strip().lower()
            if key not in DEFAULT_EQ:
                raise ValueError(f"Unknown EQ band {key!r}. Valid bands: {', '.join(band_keys)}")
            fval = float(v.strip())
            if not math.isfinite(fval):
                raise ValueError(f"Non-finite EQ gain for {key!r}: {v!r}")
            out[key] = round(clamp(fval, -12.0, 12.0), 2)
        return out

    parts = [p.strip() for p in text.split(",")]
    if len(parts) != len(band_keys):
        raise ValueError(
            f"Positional EQ spec must have {len(band_keys)} comma-separated numbers "
            f"({', '.join(band_keys)}), got {len(parts)}"
        )
    out = {}
    for key, val in zip(band_keys, parts):
        fval = float(val)
        if not math.isfinite(fval):
            raise ValueError(f"Non-finite EQ gain for {key!r}: {val!r}")
        out[key] = round(clamp(fval, -12.0, 12.0), 2)
    return out


_SENTENCE_SPLIT_RE = re.compile(r"(?<=[.!?])(?:\s+|$)|\n+")
_CLAUSE_SPLIT_RE = re.compile(r"(?<=[,;:])\s+")


def split_speech_chunks(
    text: str,
    *,
    first_max_chars: int = 120,
    max_chars: int = 300,
) -> list[tuple[str, int, int]]:
    """Split arbitrary text into low-latency (chunk_text, start_char, end_char) spans.

    Chunk 0 is kept compact (<= first_max_chars) so time-to-first-audio stays sub-second
    even when reading 50,000-word books, while subsequent chunks group natural sentences
    up to max_chars for smooth prosody and background prefetching.
    """
    if not text or not text.strip():
        return []

    # Step 1: Collect raw non-empty sentence/line spans with exact character offsets
    atoms: list[tuple[str, int, int]] = []
    pos = 0
    n = len(text)
    for m in _SENTENCE_SPLIT_RE.finditer(text):
        seg_end = m.end()
        raw = text[pos:seg_end]
        lstripped = raw.lstrip()
        if lstripped:
            s_idx = pos + (len(raw) - len(lstripped))
            e_idx = pos + len(raw.rstrip())
            if e_idx > s_idx:
                atoms.append((text[s_idx:e_idx], s_idx, e_idx))
        pos = seg_end
    if pos < n:
        raw = text[pos:]
        lstripped = raw.lstrip()
        if lstripped:
            s_idx = pos + (len(raw) - len(lstripped))
            e_idx = pos + len(raw.rstrip())
            if e_idx > s_idx:
                atoms.append((text[s_idx:e_idx], s_idx, e_idx))

    # Step 2: Subdivide any atom longer than its target budget at clause or word boundaries
    refined: list[tuple[str, int, int]] = []
    for idx, (atom_txt, a_start, a_end) in enumerate(atoms):
        budget = first_max_chars if (idx == 0 and not refined) else max_chars
        if len(atom_txt) <= budget:
            refined.append((atom_txt, a_start, a_end))
            continue

        cur_offset = 0
        while cur_offset < len(atom_txt):
            active_budget = first_max_chars if not refined else max_chars
            rem = atom_txt[cur_offset:]
            if len(rem) <= active_budget:
                sub = rem.strip()
                if sub:
                    lead = len(rem) - len(rem.lstrip())
                    s0 = a_start + cur_offset + lead
                    refined.append((sub, s0, s0 + len(sub)))
                break

            window = rem[:active_budget]
            # Prefer breaking after a clause separator (, ; :), else last whitespace
            cut = -1
            for cm in _CLAUSE_SPLIT_RE.finditer(window):
                if cm.end() >= max(24, active_budget // 3):
                    cut = cm.end()
            if cut <= 0:
                ws = window.rfind(" ")
                cut = ws + 1 if ws >= 16 else active_budget

            piece = rem[:cut]
            sub = piece.strip()
            if sub:
                lead = len(piece) - len(piece.lstrip())
                s0 = a_start + cur_offset + lead
                refined.append((sub, s0, s0 + len(sub)))
            cur_offset += cut

    # Step 3: Coalesce tiny adjacent sentences AFTER Chunk 0 up to max_chars for natural cadence
    if len(refined) <= 2:
        return refined

    out: list[tuple[str, int, int]] = [refined[0]]
    cur_txt, cur_s, cur_e = refined[1]
    for nxt_txt, nxt_s, nxt_e in refined[2:]:
        # Keep paragraph breaks (\n\n) separated; merge short adjacent sentences in same paragraph
        gap = text[cur_e:nxt_s]
        if "\n\n" not in gap and (len(cur_txt) + 1 + len(nxt_txt)) <= max_chars:
            cur_txt = text[cur_s:nxt_e].strip()
            cur_e = nxt_e
        else:
            out.append((cur_txt, cur_s, cur_e))
            cur_txt, cur_s, cur_e = nxt_txt, nxt_s, nxt_e
    out.append((cur_txt, cur_s, cur_e))
    return out


def _deep_merge(base: dict[str, Any], override: dict[str, Any]) -> dict[str, Any]:
    """Recursively merge override dictionary into a deep copy of base."""
    result = copy.deepcopy(base)
    for k, v in override.items():
        if isinstance(v, dict) and isinstance(result.get(k), dict):
            result[k] = _deep_merge(result[k], v)
        else:
            result[k] = copy.deepcopy(v)
    return result


class ProfileStore:
    """Loads repo voice profiles and layers user customizations on top."""

    def __init__(
        self,
        repo_path: str | Path = REPO_PROFILES_FILE,
        user_path: str | Path | None = None,
    ) -> None:
        self.repo_path = Path(repo_path)
        self.user_path = Path(user_path) if user_path is not None else (get_user_config_dir() / "voice_profiles.json")
        self._repo_data: dict[str, Any] = {}
        self._user_data: dict[str, Any] = {}
        self._data: dict[str, Any] = {}
        self.reload()

    def reload(self) -> None:
        """Reload repository defaults and merge user overrides cleanly."""
        if self.repo_path.exists():
            self._repo_data = json.loads(self.repo_path.read_text(encoding="utf-8"))
        else:
            self._repo_data = {
                "version": 1,
                "default_voice": "zoe",
                "preferred_voice_id": "en-US-AvaMultilingualNeural",
                "eq_bands": copy.deepcopy(EQ_BANDS),
                "eq_curves": {"flat": {"label": "Flat (0 dB)", "eq": dict(DEFAULT_EQ)}},
                "effect_presets": {
                    "flat": {"label": "Clean / Dry", "description": "Unprocessed audio", "filters": []}
                },
                "female_profiles": {},
                "custom_profiles": {},
            }

        self._user_data = {}
        if self.user_path.exists():
            try:
                loaded = json.loads(self.user_path.read_text(encoding="utf-8"))
                if isinstance(loaded, dict):
                    self._user_data = loaded
            except Exception:
                self._user_data = {}

        self._data = _deep_merge(self._repo_data, self._user_data)

    def _save_user_data(self) -> Path:
        self.user_path.parent.mkdir(parents=True, exist_ok=True)
        tmp_path = self.user_path.with_suffix(self.user_path.suffix + ".tmp")
        tmp_path.write_text(
            json.dumps(self._user_data, indent=2) + "\n",
            encoding="utf-8",
        )
        tmp_path.replace(self.user_path)
        self._data = _deep_merge(self._repo_data, self._user_data)
        return self.user_path

    @property
    def default_voice(self) -> str:
        return str(self._data.get("default_voice", "zoe"))

    @property
    def preferred_voice_id(self) -> str:
        return str(self._data.get("preferred_voice_id", "ZoeNatasha-3D"))

    @property
    def eq_bands(self) -> list[dict[str, Any]]:
        bands = self._data.get("eq_bands")
        return copy.deepcopy(bands) if isinstance(bands, list) and bands else copy.deepcopy(EQ_BANDS)

    def list_female_profiles(self) -> dict[str, dict[str, Any]]:
        return copy.deepcopy(self._data.get("female_profiles", {}))

    def list_effect_presets(self) -> dict[str, dict[str, Any]]:
        return copy.deepcopy(self._data.get("effect_presets", {}))

    def list_eq_curves(self) -> dict[str, dict[str, Any]]:
        return copy.deepcopy(self._data.get("eq_curves", {}))

    def list_custom_profiles(self) -> dict[str, dict[str, Any]]:
        return copy.deepcopy(self._data.get("custom_profiles", {}))

    def get_voice_shortcuts(self) -> dict[str, str]:
        """Build full shortcut -> voice_id map from calibrated profiles and male aliases."""
        shortcuts = dict(MALE_SHORTCUTS)
        for vid, cfg in self._data.get("female_profiles", {}).items():
            sc = cfg.get("shortcut")
            if sc:
                shortcuts[str(sc).lower()] = vid
        shortcuts.setdefault("zoe", self.preferred_voice_id)
        shortcuts.setdefault("ava-ml", "en-US-AvaMultilingualNeural")
        return shortcuts

    def get_display_names(self) -> dict[str, str]:
        """Return mapping of ShortName or ShortName fragment -> friendly GUI label."""
        names: dict[str, str] = {"en-US-BrianMultilingualNeural": "Brian (ML)"}
        for vid, cfg in self._data.get("female_profiles", {}).items():
            dn = cfg.get("display_name")
            if dn:
                names[vid] = str(dn)
                frag = vid.split("-")[-1]
                if vid == "en-IE-EmilyNeural":
                    names[frag] = str(dn)
        return names

    def _normalize_profile_dict(
        self, voice_id: str, raw: dict[str, Any] | None, *, is_tuned: bool
    ) -> dict[str, Any]:
        src = raw or {}
        return {
            "voice_id": voice_id,
            "pitch": int(round(clamp(float(src.get("pitch", 0)), -50, 50, default=0.0))),
            "rate": int(round(clamp(float(src.get("rate", 0)), -60, 120, default=0.0))),
            "volume": int(round(clamp(float(src.get("volume", 0)), -50, 50, default=0.0))),
            "eq": normalize_eq(src.get("eq")),
            "effect": str(src.get("effect", "flat" if not is_tuned else "zoe_velvet")),
            "tagline": str(src.get("tagline", src.get("description", ""))),
            "display_name": src.get("display_name"),
            "is_tuned_default": is_tuned,
        }

    def get_repo_voice_default(self, voice_id: str) -> dict[str, Any]:
        """Return the unmodified repo default for a voice (flat if not in female_profiles)."""
        fem = self._repo_data.get("female_profiles", {})
        if voice_id in fem:
            return self._normalize_profile_dict(voice_id, fem[voice_id], is_tuned=True)
        return self._normalize_profile_dict(voice_id, None, is_tuned=False)

    def get_voice_profile(self, voice_id: str, tuned: bool = True) -> dict[str, Any]:
        """Return effective merged profile (repo + user override), or raw flat settings."""
        if not tuned:
            return {
                "voice_id": voice_id,
                "pitch": 0,
                "rate": 0,
                "volume": 0,
                "eq": dict(DEFAULT_EQ),
                "effect": "flat",
                "tagline": "Raw unprocessed voice",
                "display_name": None,
                "is_tuned_default": False,
            }
        fem = self._data.get("female_profiles", {})
        overrides = self._data.get("voice_overrides", {})
        base = copy.deepcopy(fem.get(voice_id, {}))
        is_tuned = voice_id in fem or voice_id in overrides
        if voice_id in overrides and isinstance(overrides[voice_id], dict):
            base = _deep_merge(base, overrides[voice_id])
        if not base:
            return self._normalize_profile_dict(voice_id, None, is_tuned=False)
        return self._normalize_profile_dict(voice_id, base, is_tuned=is_tuned)

    def get_custom_profile(self, name: str) -> dict[str, Any] | None:
        """Case-insensitive lookup in custom_profiles."""
        if not name:
            return None
        target = name.strip().lower()
        for k, v in self._data.get("custom_profiles", {}).items():
            if k.lower() == target:
                out = copy.deepcopy(v)
                out["name"] = k
                out["eq"] = normalize_eq(out.get("eq"))
                return out
        return None

    def save_default_voice(self, voice_id: str, shortcut: str | None = None) -> Path:
        """Persist the user's chosen default voice in the user config file."""
        self._user_data["preferred_voice_id"] = str(voice_id)
        if shortcut:
            self._user_data["default_voice"] = str(shortcut)
        else:
            found = None
            for sc, vid in self.get_voice_shortcuts().items():
                if vid == voice_id:
                    found = sc
                    break
            self._user_data["default_voice"] = found or str(voice_id)
        return self._save_user_data()

    def save_voice_override(self, voice_id: str, settings: dict[str, Any]) -> Path:
        """Persist fine-tuning overrides for a voice into the user config file."""
        overrides = self._user_data.setdefault("voice_overrides", {})
        overrides[voice_id] = {
            "pitch": int(round(clamp(float(settings.get("pitch", 0)), -50, 50, default=0.0))),
            "rate": int(round(clamp(float(settings.get("rate", 0)), -60, 120, default=0.0))),
            "volume": int(round(clamp(float(settings.get("volume", 0)), -50, 50, default=0.0))),
            "eq": normalize_eq(settings.get("eq")),
            "effect": str(settings.get("effect", "flat")),
        }
        return self._save_user_data()

    def reset_voice_override(self, voice_id: str) -> None:
        """Remove any user override for voice_id so repo defaults apply again."""
        overrides = self._user_data.get("voice_overrides")
        if isinstance(overrides, dict) and voice_id in overrides:
            del overrides[voice_id]
            if not overrides:
                del self._user_data["voice_overrides"]
            self._save_user_data()

    def save_custom_profile(self, name: str, settings: dict[str, Any]) -> Path:
        """Save a named voice + EQ + effect recipe into user custom_profiles."""
        clean_name = re.sub(r"\s+", "_", name.strip())
        if not clean_name:
            raise ValueError("Profile name cannot be empty.")
        customs = self._user_data.setdefault("custom_profiles", {})
        customs[clean_name] = {
            "voice_id": str(settings.get("voice_id", self.preferred_voice_id)),
            "pitch": int(round(clamp(float(settings.get("pitch", 0)), -50, 50, default=0.0))),
            "rate": int(round(clamp(float(settings.get("rate", 0)), -60, 120, default=0.0))),
            "volume": int(round(clamp(float(settings.get("volume", 0)), -50, 50, default=0.0))),
            "eq": normalize_eq(settings.get("eq")),
            "effect": str(settings.get("effect", "zoe_velvet")),
            "description": str(settings.get("description", f"Custom profile '{clean_name}'")),
        }
        return self._save_user_data()

    def save_eq_curve(self, name: str, label: str, eq: dict[str, float]) -> Path:
        """Save a reusable 5-band EQ curve into user eq_curves."""
        clean_name = re.sub(r"\s+", "_", name.strip().lower())
        if not clean_name:
            raise ValueError("Curve name cannot be empty.")
        curves = self._user_data.setdefault("eq_curves", {})
        curves[clean_name] = {
            "label": label.strip() or clean_name,
            "eq": normalize_eq(eq),
        }
        return self._save_user_data()

    def export_profile(self, path: str | Path, payload: dict[str, Any]) -> None:
        """Export a single voice/EQ profile as clean shareable JSON."""
        out_path = Path(path)
        out_path.parent.mkdir(parents=True, exist_ok=True)
        clean = {
            "voice_id": str(payload.get("voice_id", self.preferred_voice_id)),
            "pitch": int(round(clamp(float(payload.get("pitch", 0)), -50, 50, default=0.0))),
            "rate": int(round(clamp(float(payload.get("rate", 0)), -60, 120, default=0.0))),
            "volume": int(round(clamp(float(payload.get("volume", 0)), -50, 50, default=0.0))),
            "eq": normalize_eq(payload.get("eq")),
            "effect": str(payload.get("effect", "zoe_velvet")),
        }
        if payload.get("name"):
            clean["name"] = str(payload["name"])
        if payload.get("description"):
            clean["description"] = str(payload["description"])
        out_path.write_text(json.dumps(clean, indent=2) + "\n", encoding="utf-8")

    def import_profile(self, path: str | Path) -> dict[str, Any]:
        """Load and validate an exported JSON profile."""
        raw = json.loads(Path(path).read_text(encoding="utf-8"))
        if not isinstance(raw, dict):
            raise ValueError("Profile JSON must be an object.")
        return {
            "voice_id": str(raw.get("voice_id", self.preferred_voice_id)),
            "pitch": int(round(clamp(float(raw.get("pitch", 0)), -50, 50, default=0.0))),
            "rate": int(round(clamp(float(raw.get("rate", 0)), -60, 120, default=0.0))),
            "volume": int(round(clamp(float(raw.get("volume", 0)), -50, 50, default=0.0))),
            "eq": normalize_eq(raw.get("eq")),
            "effect": str(raw.get("effect", "flat")),
            "name": raw.get("name"),
            "description": raw.get("description", ""),
        }


def build_filtergraph(
    eq: dict[str, float] | None,
    effect_key: str = "flat",
    store: ProfileStore | None = None,
    extra_filters: list[str] | None = None,
) -> str:
    """Build an mpv/ffmpeg lavfi filtergraph string for EQ + creative effects."""
    active_store = store or ProfileStore()
    bands = active_store.eq_bands
    clean_eq = normalize_eq(eq)

    filters: list[str] = []
    has_positive_boost = False
    for band in bands:
        key = band["key"]
        gain = clean_eq.get(key, 0.0)
        if abs(gain) >= 0.05:
            if gain > 0:
                has_positive_boost = True
            filters.append(
                f"equalizer=f={band['freq']}:t=q:w={band['q']}:g={gain:.2f}"
            )

    presets = active_store.list_effect_presets()
    preset = presets.get(effect_key) or presets.get("flat") or {}
    for flt in preset.get("filters", []):
        if flt:
            filters.append(flt)

    if extra_filters:
        for flt in extra_filters:
            if flt:
                filters.append(flt)

    if has_positive_boost and not any(f.startswith("alimiter") for f in filters):
        filters.append("alimiter=limit=0.95")

    return ",".join(filters)


def mpv_args(filtergraph: str = "", *, low_latency: bool = True) -> list[str]:
    """Return mpv command arguments with optional lavfi EQ/effect chain and zero-cache start."""
    args = ["mpv", "--no-video", "--really-quiet", "--audio-display=no"]
    if low_latency:
        args.extend(["--cache=no", "--demuxer-lavf-o=fflags=+nobuffer"])
    if filtergraph:
        args.append(f"--af=lavfi=[{filtergraph}]")
    args.append("-")
    return args


def detect_audio_backend() -> str:
    """Detect the best available cross-platform audio player on Linux, Ubuntu, macOS, or Windows."""
    if shutil.which("mpv"):
        return "mpv"
    if shutil.which("ffplay"):
        return "ffplay"
    if sys.platform == "darwin" and shutil.which("afplay"):
        return "afplay"
    if sys.platform == "win32":
        return "windows"
    for linux_player in ("pw-play", "paplay", "aplay"):
        if shutil.which(linux_player):
            return linux_player
    return "none"


def play_audio_bytes_sync(
    audio_bytes: bytes,
    filtergraph: str = "",
    *,
    is_cancelled: Callable[[], bool] | None = None,
    register_proc: Callable[[subprocess.Popen[Any] | None], None] | None = None,
) -> None:
    """Play synthesized MP3 or WAV bytes across Linux, Ubuntu, macOS, and Windows."""
    if not audio_bytes or (is_cancelled and is_cancelled()):
        return

    backend = detect_audio_backend()
    if backend == "mpv":
        proc = subprocess.Popen(mpv_args(filtergraph, low_latency=True), stdin=subprocess.PIPE)
        if register_proc:
            register_proc(proc)
        try:
            if proc.stdin is not None:
                proc.stdin.write(audio_bytes)
                proc.stdin.close()
            proc.wait()
        except BrokenPipeError:
            pass
        finally:
            if register_proc:
                register_proc(None)
        return

    if backend == "ffplay":
        cmd = ["ffplay", "-nodisp", "-autoexit", "-loglevel", "quiet"]
        if filtergraph:
            cmd.extend(["-af", filtergraph])
        cmd.append("-")
        proc = subprocess.Popen(cmd, stdin=subprocess.PIPE)
        if register_proc:
            register_proc(proc)
        try:
            if proc.stdin is not None:
                proc.stdin.write(audio_bytes)
                proc.stdin.close()
            proc.wait()
        except BrokenPipeError:
            pass
        finally:
            if register_proc:
                register_proc(None)
        return

    # Native OS fallbacks (macOS afplay, Windows winsound/PowerShell, Linux pw-play/paplay/aplay)
    is_wav = audio_bytes.startswith(b"RIFF")
    ext = ".wav" if is_wav else ".mp3"
    with tempfile.TemporaryDirectory(prefix="lume-audio-") as tmp:
        target = Path(tmp) / f"clip{ext}"
        if filtergraph and shutil.which("ffmpeg"):
            filtered = Path(tmp) / "filtered.wav"
            if apply_ffmpeg_filter(audio_bytes, filtergraph, filtered):
                target = filtered
                is_wav = True
            else:
                target.write_bytes(audio_bytes)
        elif not is_wav and backend in ("windows", "aplay") and shutil.which("ffmpeg"):
            wav_target = Path(tmp) / "decoded.wav"
            if apply_ffmpeg_filter(audio_bytes, "", wav_target):
                target = wav_target
                is_wav = True
            else:
                target.write_bytes(audio_bytes)
        else:
            target.write_bytes(audio_bytes)

        if is_cancelled and is_cancelled():
            return

        if backend == "afplay":
            cmd = ["afplay", str(target)]
        elif backend == "windows":
            if is_wav:
                import winsound  # type: ignore
                winsound.PlaySound(str(target), winsound.SND_FILENAME)
                return
            ps_script = (
                "Add-Type -AssemblyName presentationCore; "
                "$p = New-Object System.Windows.Media.MediaPlayer; "
                f"$p.Open([Uri]::new({json.dumps(str(target.resolve()))})); "
                "$p.Play(); Start-Sleep -Milliseconds 250; "
                "while ($p.NaturalDuration.HasTimeSpan -and $p.Position -lt $p.NaturalDuration.TimeSpan) "
                "{ Start-Sleep -Milliseconds 100 }; $p.Close()"
            )
            cmd = ["powershell", "-NoProfile", "-NonInteractive", "-Command", ps_script]
        elif backend in ("pw-play", "paplay", "aplay"):
            cmd = [backend, str(target)]
        else:
            raise RuntimeError("No audio player found. Install mpv or ffmpeg.")

        proc = subprocess.Popen(cmd)
        if register_proc:
            register_proc(proc)
        try:
            proc.wait()
        finally:
            if register_proc:
                register_proc(None)


def build_trust_lume_cue(
    output_trust: float,
    *,
    base_eq: dict[str, float] | None = None,
    effect_key: str = "flat",
    store: ProfileStore | None = None,
) -> dict[str, Any]:
    """Encode continuous output_trust [0.0, 1.0] into Lume 1.0 voice audio cues."""
    trust = clamp(float(output_trust), 0.0, 1.0, default=0.5)
    uncertainty = 1.0 - trust
    delay_ms = round(30.0 + uncertainty * 120.0, 2)
    decay = round(0.1 + uncertainty * 0.3, 4)
    iterations = 2 + int(uncertainty * 4)
    stereo_width = round(0.3 + trust * 0.7, 4)
    gain_scale = round(0.45 + 0.55 * trust, 4)
    extra_m = round(0.25 + trust * 0.95, 3)

    trust_filters: list[str] = [
        f"volume={gain_scale:.3f}",
        f"extrastereo=m={extra_m:.3f}",
    ]
    if trust < 0.75:
        trust_filters.append(f"aecho=0.8:0.88:{int(round(delay_ms))}:{decay:.3f}")

    fg = build_filtergraph(
        eq=base_eq,
        effect_key=effect_key,
        store=store,
        extra_filters=trust_filters,
    )
    clarity = (
        "clear_and_confident"
        if trust > 0.7
        else "hazy_and_uncertain"
        if trust < 0.4
        else "moderate_clarity"
    )
    return {
        "output_trust": round(trust, 4),
        "clarity": clarity,
        "gain_scale": gain_scale,
        "stereo_width": stereo_width,
        "reverb": {
            "delay_ms": delay_ms,
            "decay": decay,
            "iterations": iterations,
        },
        "trust_filters": trust_filters,
        "filtergraph": fg,
        "mpv_args": mpv_args(fg),
    }


def apply_ffmpeg_filter(audio_bytes: bytes, filtergraph: str, output_path: str | Path) -> bool:
    """Process MP3 or WAV audio bytes through ffmpeg with filtergraph and write output_path."""
    out = Path(output_path)
    out.parent.mkdir(parents=True, exist_ok=True)
    is_wav = audio_bytes.startswith(b"RIFF")
    want_wav = out.suffix.lower() == ".wav"

    if not filtergraph and ((want_wav and is_wav) or (not want_wav and not is_wav)):
        out.write_bytes(audio_bytes)
        return True

    ffmpeg_bin = shutil.which("ffmpeg")
    if not ffmpeg_bin:
        return False

    cmd = [
        ffmpeg_bin, "-hide_banner", "-loglevel", "error", "-y",
        "-i", "pipe:0",
    ]
    if filtergraph:
        cmd.extend(["-af", filtergraph])
    if want_wav:
        cmd.extend(["-c:a", "pcm_s16le", str(out)])
    else:
        cmd.extend(["-c:a", "libmp3lame", "-q:a", "2", str(out)])
    proc = subprocess.run(cmd, input=audio_bytes, capture_output=True)
    return proc.returncode == 0
