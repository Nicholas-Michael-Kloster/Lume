#!/usr/bin/env python3
"""Lume 1.0 Desktop GUI - low-latency neural TTS reader and docked 5-band Voice Studio."""

from __future__ import annotations

import asyncio
import json
import queue
import random
import re
import subprocess
import sys
import threading
import tkinter as tk
from pathlib import Path
from tkinter import filedialog, messagebox, simpledialog, ttk
from typing import Any, Callable

import audio_fx
import tts as _tts

# Enable sharp HiDPI rendering on Windows 10/11
if sys.platform == "win32":
    try:
        import ctypes
        ctypes.windll.shcore.SetProcessDpiAwareness(1)
    except Exception:
        pass

# ── Studio Palette (WCAG >= 4.5:1 body contrast, calm midnight-ruby surface) ──
BG         = "#111322"
BG_HEADER  = "#0c0e1a"
BG_CARD    = "#191c30"
BG_INPUT   = "#222640"
BG_HOVER   = "#2d3354"
BG_PLOT    = "#0d0f1c"
BORDER     = "#2a3050"
FG         = "#f2f4fc"
FG_MUTED   = "#9ba3c7"
ACCENT     = "#f35670"
ACCENT_HOV = "#ff6b84"
INDIGO     = "#6c8cff"
PURPLE     = "#c084fc"
GREEN      = "#34d399"
SPEAK_HL   = "#26305a"

if sys.platform == "darwin":
    UI_FAMILY, MONO_FAMILY = "SF Pro Text", "Menlo"
elif sys.platform == "win32":
    UI_FAMILY, MONO_FAMILY = "Segoe UI", "Consolas"
else:
    UI_FAMILY, MONO_FAMILY = "Inter", "JetBrains Mono"

FONT        = (UI_FAMILY, 11)
FONT_SM     = (UI_FAMILY, 9)
FONT_BOLD   = (UI_FAMILY, 10, "bold")
FONT_READER = (UI_FAMILY, 12)
MONO        = (MONO_FAMILY, 10)

PROGRESS_FILE = audio_fx.get_user_config_dir() / "progress.json"
LIBRARY_DIR   = Path.home() / "VDT" / "books"
PLACEHOLDER   = "Paste or type text here, or click Open Book to start reading."

AUDITION_LINES = [
    "Good evening. Starlight gathers gently over the quiet hills while our story begins.",
    "Precision and warmth together turn plain text into an effortless midnight broadcast.",
    "Notice the velvet room air, the crisp articulation, and the smooth studio presence.",
    "Every voice can be sculpted, saved, and shared right inside Lume Studio.",
]


class LumeGemIcon(tk.Canvas):
    """Faceted ruby Lume GEM emblem with smiling crown table."""

    _ASSETS_DIR = Path(__file__).resolve().parent / "assets"

    def __init__(self, parent, width: int = 44, height: int = 44, bg: str = BG_HEADER):
        super().__init__(parent, width=width, height=height, bg=bg, highlightthickness=0)
        self._icon_w = width
        self._icon_h = height
        self._photo: tk.PhotoImage | None = None
        self._draw()

    def _draw(self) -> None:
        self.delete("all")
        w, h = self._icon_w, self._icon_h
        target_sz = 48 if max(w, h) >= 46 else 32
        candidates = [
            self._ASSETS_DIR / "icons" / f"lume-{target_sz}.png",
            self._ASSETS_DIR / "zoe-app-emblem-42.png" if max(w, h) <= 46 else self._ASSETS_DIR / "zoe-app-emblem-56.png",
        ]
        for png_path in candidates:
            if png_path.is_file():
                try:
                    self._photo = tk.PhotoImage(file=str(png_path))
                    self.create_image(w / 2.0, h / 2.0, image=self._photo, anchor="center")
                    return
                except Exception:
                    self._photo = None

        scale = min((w - 2) / 100.0, (h - 2) / 100.0)
        ox = (w - 100.0 * scale) / 2.0
        oy = (h - 100.0 * scale) / 2.0

        def pt(gx: float, gy: float) -> tuple[float, float]:
            return ox + gx * scale, oy + gy * scale

        self.create_polygon(*pt(24, 10), *pt(76, 10), *pt(69, 18), *pt(31, 18), fill="#F35670", outline="")
        self.create_polygon(*pt(24, 10), *pt(31, 18), *pt(19, 35), *pt(5, 35), fill="#EB4561", outline="")
        self.create_polygon(*pt(76, 10), *pt(95, 35), *pt(81, 35), *pt(69, 18), fill="#CF2946", outline="")
        self.create_polygon(*pt(31, 18), *pt(50, 35), *pt(19, 35), fill="#F3879D", outline="")
        self.create_polygon(*pt(31, 18), *pt(69, 18), *pt(50, 35), fill="#FAB2C0", outline="")
        self.create_polygon(*pt(69, 18), *pt(81, 35), *pt(50, 35), fill="#EA637E", outline="")
        self.create_polygon(*pt(5, 35), *pt(19, 35), *pt(50, 77), *pt(50, 92), fill="#D2314F", outline="")
        self.create_polygon(*pt(81, 35), *pt(95, 35), *pt(50, 92), *pt(50, 77), fill="#DA3B59", outline="")
        self.create_polygon(*pt(19, 35), *pt(50, 35), *pt(50, 77), fill="#F07B92", outline="")
        self.create_polygon(*pt(50, 35), *pt(81, 35), *pt(50, 77), fill="#E15873", outline="")
        self.create_polygon(*pt(24, 10), *pt(76, 10), *pt(95, 35), *pt(50, 92), *pt(5, 35), fill="", outline="#FFE0E8", width=1.1)
        face_w = max(1.4, 2.7 * scale)
        self.create_line(*pt(37.8, 29.4), *pt(41.5, 23.2), *pt(45.2, 29.4), fill="#3B242E", width=face_w, smooth=True, capstyle="round")
        self.create_line(*pt(54.8, 29.4), *pt(58.5, 23.2), *pt(62.2, 29.4), fill="#3B242E", width=face_w, smooth=True, capstyle="round")
        self.create_line(*pt(46.9, 31.8), *pt(50.0, 36.2), *pt(53.1, 31.8), fill="#3B242E", width=face_w, smooth=True, capstyle="round")


class BookmarkBar(tk.Canvas):
    """Vertical chapter bookmark strip along the right edge of the reader."""

    W = 20
    MARGIN = 6

    def __init__(self, parent, on_seek):
        super().__init__(parent, width=self.W, bg=BG, highlightthickness=0, cursor="hand2")
        self._on_seek = on_seek
        self._total = 0
        self._current = 0
        self.bind("<Configure>", lambda _e: self._draw())
        self.bind("<Button-1>", self._click)

    def set_chapters(self, current: int, total: int) -> None:
        self._current = current
        self._total = total
        self._draw()

    def clear(self) -> None:
        self._total = 0
        self._current = 0
        self.delete("all")

    def _draw(self) -> None:
        self.delete("all")
        if self._total <= 1:
            return
        h = self.winfo_height()
        if h < 20:
            return
        usable = h - 2 * self.MARGIN
        slot_h = usable / self._total
        tab_h = max(4.0, min(slot_h - 2.0, 26.0))
        w = self.W

        for i in range(self._total):
            y0 = self.MARGIN + i * slot_h + (slot_h - tab_h) / 2.0
            y1 = y0 + tab_h
            ym = (y0 + y1) / 2.0
            active = i == self._current
            tip_x = 2 if active else 6
            fill = ACCENT if active else BG_HOVER
            pts = [w, y0, tip_x + 4, y0, tip_x, ym, tip_x + 4, y1, w, y1]
            self.create_polygon(pts, fill=fill, outline=BG, width=1)

    def _click(self, event) -> None:
        if self._total <= 1:
            return
        h = self.winfo_height()
        usable = h - 2 * self.MARGIN
        rel = max(0.0, min(float(usable - 1), float(event.y - self.MARGIN)))
        idx = min(int(rel / usable * self._total), self._total - 1)
        self._on_seek(idx)


class LibraryWindow(tk.Toplevel):
    """Modal book picker listing local books or opening a file/directory dialog."""

    def __init__(self, parent, progress: dict[str, int], on_open):
        super().__init__(parent)
        self.transient(parent)
        self.title("Lume - Open Book")
        self.geometry("560x500")
        self.minsize(420, 320)
        self.configure(bg=BG)
        self.resizable(True, True)
        self._on_open = on_open
        self._progress = progress
        self._all_books: list[tuple[str, str]] = []
        self._shown: list[tuple[str, str]] = []

        self._build()
        self._populate()
        self.grab_set()

    def _build(self) -> None:
        top = tk.Frame(self, bg=BG)
        top.pack(fill="x", padx=16, pady=(14, 8))
        tk.Label(top, text="Filter:", bg=BG, fg=FG_MUTED, font=FONT_SM).pack(side="left")
        self._q = tk.StringVar()
        self._q.trace_add("write", lambda *_: self._filter())
        ent = tk.Entry(
            top, textvariable=self._q, bg=BG_INPUT, fg=FG, insertbackground=FG,
            relief="flat", font=FONT,
        )
        ent.pack(side="left", fill="x", expand=True, padx=(8, 0), ipady=4)
        ent.focus_set()

        mid = tk.Frame(self, bg=BG)
        mid.pack(fill="both", expand=True, padx=16, pady=(0, 10))
        sb = tk.Scrollbar(mid, bg=BG_INPUT, troughcolor=BG, relief="flat")
        sb.pack(side="right", fill="y")
        self._lb = tk.Listbox(
            mid, yscrollcommand=sb.set, bg=BG_CARD, fg=FG,
            selectbackground=ACCENT, selectforeground="#ffffff",
            activestyle="none", relief="flat", font=FONT, bd=0, highlightthickness=0,
        )
        self._lb.pack(side="left", fill="both", expand=True)
        sb.config(command=self._lb.yview)
        self._lb.bind("<Double-Button-1>", self._open_selected)
        self._lb.bind("<Return>", self._open_selected)

        bot = tk.Frame(self, bg=BG)
        bot.pack(fill="x", padx=16, pady=(0, 14))
        tk.Button(
            bot, text="Open Selected", command=self._open_selected,
            bg=ACCENT, fg="#ffffff", activebackground=ACCENT_HOV, activeforeground="#ffffff",
            relief="flat", font=FONT_BOLD, padx=14, pady=6, cursor="hand2", highlightthickness=0, bd=0,
        ).pack(side="left", padx=(0, 8))
        tk.Button(
            bot, text="Browse File...", command=self._browse_file,
            bg=BG_INPUT, fg=FG, activebackground=BG_HOVER, activeforeground=FG,
            relief="flat", font=FONT, padx=12, pady=6, cursor="hand2", highlightthickness=0, bd=0,
        ).pack(side="left", padx=(0, 8))
        tk.Button(
            bot, text="Browse Folder...", command=self._browse_dir,
            bg=BG_INPUT, fg=FG, activebackground=BG_HOVER, activeforeground=FG,
            relief="flat", font=FONT, padx=12, pady=6, cursor="hand2", highlightthickness=0, bd=0,
        ).pack(side="left")

    @staticmethod
    def _dir_to_title(name: str) -> str:
        return name.replace("-", " ").replace("_", " ").title()

    def _populate(self) -> None:
        self._all_books = []
        if LIBRARY_DIR.exists():
            for entry in sorted(LIBRARY_DIR.iterdir()):
                if not entry.is_dir():
                    continue
                subdirs = [d for d in entry.iterdir() if d.is_dir()]
                md_files = list(entry.glob("*.md")) + list(entry.glob("*.txt"))
                if md_files and not subdirs:
                    label = f"Library / {self._dir_to_title(entry.name)}"
                    saved = self._progress.get(str(entry))
                    if saved:
                        label += f"  [ch {saved + 1}]"
                    self._all_books.append((label, str(entry)))
                elif subdirs:
                    cat = self._dir_to_title(entry.name)
                    for book_dir in sorted(subdirs):
                        label = f"{cat} / {self._dir_to_title(book_dir.name)}"
                        saved = self._progress.get(str(book_dir))
                        if saved:
                            label += f"  [ch {saved + 1}]"
                        self._all_books.append((label, str(book_dir)))
        self._refresh_list(self._all_books)

    def _filter(self) -> None:
        q = self._q.get().lower().strip()
        if not q:
            self._refresh_list(self._all_books)
        else:
            self._refresh_list([(l, p) for l, p in self._all_books if q in l.lower()])

    def _refresh_list(self, items: list[tuple[str, str]]) -> None:
        self._lb.delete(0, "end")
        self._shown = items
        for label, _ in items:
            self._lb.insert("end", f"  {label}")
        if items:
            self._lb.selection_set(0)

    def _open_selected(self, _event=None) -> None:
        sel = self._lb.curselection()
        if not sel:
            return
        _, path = self._shown[sel[0]]
        self.destroy()
        self._on_open(path)

    def _browse_file(self) -> None:
        path = filedialog.askopenfilename(
            parent=self,
            title="Open Book (TXT, PDF, EPUB, Markdown)",
            filetypes=[("Books & Text", "*.txt *.pdf *.epub *.md"), ("All files", "*.*")],
            initialdir=str(LIBRARY_DIR) if LIBRARY_DIR.exists() else str(Path.home()),
        )
        if path:
            self.destroy()
            self._on_open(path)

    def _browse_dir(self) -> None:
        path = filedialog.askdirectory(
            parent=self,
            title="Open Markdown / Text Chapter Directory",
            initialdir=str(LIBRARY_DIR) if LIBRARY_DIR.exists() else str(Path.home()),
        )
        if path:
            self.destroy()
            self._on_open(path)


class BookLoader:
    """Parse books into (title, text) chapter lists from TXT, PDF, EPUB, or chapter folders."""

    ARCHIVE_RE = re.compile(r"\n===== FILE \d+/\d+: (.+?) =====\n")
    CHAPTER_RE = re.compile(r"\n(?=(?:Chapter|CHAPTER|Part|PART|Section|SECTION)\s+\d+)", re.M)
    SKIP_NAMES = {
        "toc", "cover", "nav", "ncx", "opf", "copyright", "title", "titlepage",
        "colophon", "halftitle", "fm", "fm2", "ata", "gla", "ack", "contents",
        "dedication", "about", "copy", "pre", "int", "p1", "p2",
    }

    def load(self, path: str) -> list[tuple[str, str]]:
        p = Path(path)
        if p.is_dir():
            return self._load_book_dir(p)
        ext = p.suffix.lower()
        if ext == ".pdf":
            return self._load_pdf(path)
        if ext == ".epub":
            return self._load_epub(path)
        return self._load_txt(path)

    def _load_book_dir(self, dirpath: Path) -> list[tuple[str, str]]:
        all_files = sorted(
            f for f in dirpath.iterdir() if f.suffix.lower() in (".md", ".txt") and f.is_file()
        )
        chapters: list[tuple[str, str]] = []
        for f in all_files:
            stem = re.sub(r"^\d+-", "", f.stem).lower()
            stem = re.sub(r"^[a-z]+-ch\d+-", "", stem)
            if stem in self.SKIP_NAMES:
                continue
            text = f.read_text(encoding="utf-8", errors="replace").strip()
            if len(text) < 150:
                continue
            title = stem.replace("-", " ").replace("_", " ").title()
            chapters.append((title, text))
        if not chapters:
            chapters = [
                (re.sub(r"^.*?-", "", f.stem).title(), f.read_text(errors="replace").strip())
                for f in all_files if f.stat().st_size > 50
            ]
        return chapters

    def _load_txt(self, path: str) -> list[tuple[str, str]]:
        text = Path(path).read_text(encoding="utf-8", errors="replace")
        if "===== FILE" in text:
            return self._parse_archive(text, Path(path).stem)
        parts = self.CHAPTER_RE.split(text)
        if len(parts) > 2:
            chapters = []
            for i, p in enumerate(parts):
                p = p.strip()
                if not p:
                    continue
                first = p.split("\n")[0].strip()
                chapters.append((first if first else f"Section {i + 1}", p))
            return chapters
        return self._chunk_plain(Path(path).stem, text)

    def _parse_archive(self, text: str, stem: str) -> list[tuple[str, str]]:
        m = re.search(r"^TITLE:\s*(.+)$", text, re.M)
        book_title = m.group(1).strip() if m else stem
        parts = self.ARCHIVE_RE.split(text)
        chapters = []
        for i in range(1, len(parts) - 1, 2):
            fname = parts[i].strip()
            content = parts[i + 1].strip()
            if len(content) < 200:
                continue
            base = re.sub(r"\.(x?html?|xhtml)$", "", fname, flags=re.I).lower()
            if any(skip in base for skip in self.SKIP_NAMES):
                continue
            title = (
                fname.replace(".xhtml", "").replace(".html", "")
                .replace("-", " ").replace("_", " ").title()
            )
            chapters.append((title, content))
        return chapters or [(book_title, text.strip())]

    @staticmethod
    def _chunk_plain(stem: str, text: str, words: int = 1500) -> list[tuple[str, str]]:
        word_list = text.split()
        chunks = []
        for i in range(0, len(word_list), words):
            part = " ".join(word_list[i:i + words])
            chunks.append((f"{stem} - Part {i // words + 1}", part))
        return chunks or [(stem, text.strip())]

    @staticmethod
    def _load_pdf(path: str) -> list[tuple[str, str]]:
        try:
            import pypdf
            reader = pypdf.PdfReader(path)
            per_chunk, chunks = 8, []
            for i in range(0, len(reader.pages), per_chunk):
                batch = reader.pages[i:i + per_chunk]
                text = "\n\n".join(p.extract_text() or "" for p in batch)
                if text.strip():
                    end = min(i + per_chunk, len(reader.pages))
                    chunks.append((f"Pages {i + 1}-{end}", text))
            return chunks or [("Document", "Could not extract text.")]
        except Exception as exc:
            return [("Error", f"PDF load failed: {exc}")]

    @staticmethod
    def _load_epub(path: str) -> list[tuple[str, str]]:
        try:
            import ebooklib
            from bs4 import BeautifulSoup
            from ebooklib import epub

            book = epub.read_epub(path)
            chapters = []
            for item in book.get_items_of_type(ebooklib.ITEM_DOCUMENT):
                soup = BeautifulSoup(item.get_content(), "html.parser")
                text = soup.get_text("\n", strip=True)
                if len(text) < 200:
                    continue
                h = soup.find(["h1", "h2", "h3"])
                title = h.get_text().strip() if h else item.get_name()
                chapters.append((title, text))
            return chapters
        except ImportError:
            return [("Error", "Install EPUB dependencies: pip install ebooklib beautifulsoup4")]
        except Exception as exc:
            return [("Error", f"EPUB load failed: {exc}")]


class TTSWorker:
    """Low-latency async TTS worker with instant lead-in micro-chunking and 3-chunk prefetch."""

    def __init__(self, on_chunk, on_done, on_error):
        self._loop = asyncio.new_event_loop()
        self._thread = threading.Thread(target=self._loop.run_forever, daemon=True)
        self._thread.start()
        self._lock = threading.Lock()
        self._gen = 0
        self._proc: subprocess.Popen[Any] | None = None
        self.on_chunk = on_chunk
        self.on_done = on_done
        self.on_error = on_error

    def _next_generation(self) -> int:
        with self._lock:
            self._gen += 1
            proc = self._proc
            self._proc = None
        if proc is not None:
            try:
                proc.kill()
            except Exception:
                pass
        return self._gen

    def _is_stale(self, gen: int) -> bool:
        with self._lock:
            return gen != self._gen

    def _register_proc(self, gen: int, proc: subprocess.Popen[Any] | None) -> None:
        kill_now = False
        with self._lock:
            if gen != self._gen:
                kill_now = proc is not None
            else:
                self._proc = proc
        if kill_now and proc is not None:
            try:
                proc.kill()
            except Exception:
                pass

    def load_voices(self, callback) -> None:
        async def _load():
            try:
                voices = await _tts.list_voices()
                callback(sorted(voices, key=lambda v: v["ShortName"]))
            except Exception:
                callback(None)

        asyncio.run_coroutine_threadsafe(_load(), self._loop)

    def play(
        self,
        text: str,
        voice_id: str,
        rate: str,
        pitch: str = "+0Hz",
        volume: str = "+0%",
        filtergraph: str = "",
        base_offset: int = 0,
    ) -> None:
        run_gen = self._next_generation()

        async def _speak() -> None:
            chunks = audio_fx.split_speech_chunks(text, first_max_chars=120, max_chars=300)
            total = len(chunks)
            if total == 0:
                if not self._is_stale(run_gen):
                    self.on_done()
                return

            queue: asyncio.Queue[tuple[int, str, int, int, bytes] | None] = asyncio.Queue(maxsize=3)

            async def _producer() -> None:
                try:
                    for idx, (chunk_txt, c_start, c_end) in enumerate(chunks):
                        if self._is_stale(run_gen):
                            break
                        audio_bytes = await _tts.synthesize_chunk_bytes(
                            chunk_txt, voice_id, rate=rate, pitch=pitch, volume=volume
                        )
                        if self._is_stale(run_gen):
                            break
                        if audio_bytes:
                            await queue.put((idx, chunk_txt, base_offset + c_start, base_offset + c_end, audio_bytes))
                finally:
                    await queue.put(None)

            prod_task = asyncio.create_task(_producer())
            try:
                while not self._is_stale(run_gen):
                    item = await queue.get()
                    if item is None or self._is_stale(run_gen):
                        break
                    idx, chunk_txt, abs_start, abs_end, audio_bytes = item
                    preview = chunk_txt[:64].replace("\n", " ") + ("..." if len(chunk_txt) > 64 else "")
                    self.on_chunk(idx + 1, total, preview, abs_start, abs_end)
                    await asyncio.to_thread(
                        audio_fx.play_audio_bytes_sync,
                        audio_bytes,
                        filtergraph,
                        is_cancelled=lambda: self._is_stale(run_gen),
                        register_proc=lambda p: self._register_proc(run_gen, p),
                    )
                if not self._is_stale(run_gen):
                    self.on_done()
            except Exception as exc:
                if not self._is_stale(run_gen):
                    self.on_error(str(exc))
            finally:
                if not prod_task.done():
                    prod_task.cancel()

        asyncio.run_coroutine_threadsafe(_speak(), self._loop)

    def play_song(self, song: str = "zoe", filtergraph: str = "") -> None:
        run_gen = self._next_generation()

        async def _sing() -> None:
            try:
                wav_bytes = await asyncio.to_thread(_tts.synthesize_zoe_song_wav, song)
                if not wav_bytes or self._is_stale(run_gen):
                    if not self._is_stale(run_gen):
                        self.on_done()
                    return
                await asyncio.to_thread(
                    audio_fx.play_audio_bytes_sync,
                    wav_bytes,
                    filtergraph,
                    is_cancelled=lambda: self._is_stale(run_gen),
                    register_proc=lambda p: self._register_proc(run_gen, p),
                )
                if not self._is_stale(run_gen):
                    self.on_done()
            except Exception as exc:
                if not self._is_stale(run_gen):
                    self.on_error(str(exc))

        asyncio.run_coroutine_threadsafe(_sing(), self._loop)

    def stop(self) -> None:
        self._next_generation()


class EQCurveCanvas(tk.Canvas):
    """Interactive 5-band frequency response curve with Catmull-Rom interpolation."""

    PAD_X = 38
    PAD_Y = 18

    def __init__(self, parent, bands: list[dict[str, Any]], eq: dict[str, float], on_band_change):
        super().__init__(
            parent, height=122, bg=BG_PLOT, highlightthickness=1,
            highlightbackground=BORDER, cursor="hand2",
        )
        self._bands = bands
        self._eq = audio_fx.normalize_eq(eq)
        self._on_band_change = on_band_change
        self._drag_idx: int | None = None
        self._hover_idx: int | None = None

        self.bind("<Configure>", lambda _e: self._draw())
        self.bind("<Button-1>", self._on_press)
        self.bind("<B1-Motion>", self._on_drag)
        self.bind("<ButtonRelease-1>", self._on_release)
        self.bind("<Motion>", self._on_motion)
        self.bind("<Leave>", self._on_leave)

    def set_eq(self, eq: dict[str, float]) -> None:
        self._eq = audio_fx.normalize_eq(eq)
        self._draw()

    def _plot_bounds(self) -> tuple[float, float, float, float]:
        w = max(240, self.winfo_width() or 580)
        h = max(108, self.winfo_height() or 144)
        return float(self.PAD_X), float(self.PAD_Y), float(w - self.PAD_X), float(h - self.PAD_Y - 14)

    def _band_xy(self, idx: int) -> tuple[float, float]:
        x0, y0, x1, y1 = self._plot_bounds()
        n = max(1, len(self._bands) - 1)
        x = x0 + (idx / n) * (x1 - x0)
        gain = self._eq.get(self._bands[idx]["key"], 0.0)
        y = y0 + ((12.0 - gain) / 24.0) * (y1 - y0)
        return x, y

    def _gain_from_y(self, y: float) -> float:
        _x0, y0, _x1, y1 = self._plot_bounds()
        frac = audio_fx.clamp((y - y0) / max(1.0, (y1 - y0)), 0.0, 1.0, default=0.5)
        return round((12.0 - frac * 24.0) * 2.0) / 2.0

    @staticmethod
    def _catmull_rom(pts: list[tuple[float, float]], y_min: float, y_max: float) -> list[tuple[float, float]]:
        if len(pts) < 2:
            return pts
        padded = [pts[0]] + pts + [pts[-1]]
        out: list[tuple[float, float]] = []
        steps = 14
        for i in range(1, len(padded) - 2):
            p0, p1, p2, p3 = padded[i - 1], padded[i], padded[i + 1], padded[i + 2]
            for s in range(steps):
                t = s / steps
                t2, t3 = t * t, t * t * t
                x = 0.5 * (
                    (2 * p1[0]) + (-p0[0] + p2[0]) * t
                    + (2 * p0[0] - 5 * p1[0] + 4 * p2[0] - p3[0]) * t2
                    + (-p0[0] + 3 * p1[0] - 3 * p2[0] + p3[0]) * t3
                )
                y = 0.5 * (
                    (2 * p1[1]) + (-p0[1] + p2[1]) * t
                    + (2 * p0[1] - 5 * p1[1] + 4 * p2[1] - p3[1]) * t2
                    + (-p0[1] + 3 * p1[1] - 3 * p2[1] + p3[1]) * t3
                )
                out.append((x, audio_fx.clamp(y, y_min, y_max, default=y_min)))
        out.append(pts[-1])
        return out

    def _draw(self) -> None:
        self.delete("all")
        x0, y0, x1, y1 = self._plot_bounds()
        y_zero = (y0 + y1) / 2.0

        for db in (12, 6, 0, -6, -12):
            y = y0 + ((12.0 - db) / 24.0) * (y1 - y0)
            color = "#353c63" if db == 0 else "#1c2036"
            self.create_line(x0, y, x1, y, fill=color, width=1)
            if db in (12, 0, -12):
                lbl = f"{db:+d}" if db != 0 else "0 dB"
                self.create_text(x0 - 7, y, text=lbl, fill=FG_MUTED, anchor="e", font=(UI_FAMILY, 8))

        pts = [self._band_xy(i) for i in range(len(self._bands))]
        for i, (px, _py) in enumerate(pts):
            self.create_line(px, y0, px, y1, fill="#1c2036", dash=(2, 3))
            self.create_text(px, y1 + 12, text=self._bands[i]["hz_label"], fill=FG_MUTED, font=(UI_FAMILY, 8))

        smooth = self._catmull_rom(pts, y0, y1)
        poly_coords: list[float] = [smooth[0][0], y_zero]
        line_coords: list[float] = []
        for sx, sy in smooth:
            poly_coords.extend((sx, sy))
            line_coords.extend((sx, sy))
        poly_coords.extend((smooth[-1][0], y_zero))

        self.create_polygon(poly_coords, fill="#251d3a", outline="")
        self.create_line(line_coords, fill=ACCENT, width=2.5, smooth=False)

        for i, (px, py) in enumerate(pts):
            active = i == self._drag_idx or i == self._hover_idx
            r = 6.5 if active else 5.0
            fill = PURPLE if active else ACCENT
            self.create_oval(px - r, py - r, px + r, py + r, fill=fill, outline="#ffffff", width=1.5)
            if active:
                gain = self._eq.get(self._bands[i]["key"], 0.0)
                ty = py - 14 if py > y0 + 18 else py + 14
                self.create_text(px, ty, text=f"{gain:+.1f} dB", fill="#ffffff", font=(UI_FAMILY, 8, "bold"))

    def _nearest_band(self, x: float) -> int:
        pts = [self._band_xy(i)[0] for i in range(len(self._bands))]
        return min(range(len(pts)), key=lambda i: abs(pts[i] - x))

    def _on_motion(self, event) -> None:
        if self._drag_idx is not None:
            return
        idx = self._nearest_band(event.x)
        px, py = self._band_xy(idx)
        new_hover = idx if abs(px - event.x) <= 22 and abs(py - event.y) <= 22 else None
        if new_hover != self._hover_idx:
            self._hover_idx = new_hover
            self._draw()

    def _on_leave(self, _event) -> None:
        if self._hover_idx is not None and self._drag_idx is None:
            self._hover_idx = None
            self._draw()

    def _on_press(self, event) -> None:
        self._drag_idx = self._nearest_band(event.x)
        self._apply_drag(event.y)

    def _on_drag(self, event) -> None:
        if self._drag_idx is not None:
            self._apply_drag(event.y)

    def _on_release(self, _event) -> None:
        self._drag_idx = None
        self._draw()

    def _apply_drag(self, y: float) -> None:
        if self._drag_idx is None:
            return
        key = self._bands[self._drag_idx]["key"]
        val = self._gain_from_y(y)
        self._eq[key] = val
        self._draw()
        self._on_band_change(key, val)


class StudioPanel(tk.Frame):
    """Docked in-window 5-Band Equalizer, Voice Browser, Prosody, and A/B Audition panel."""

    def __init__(
        self,
        parent,
        store: audio_fx.ProfileStore,
        initial_voice_id: str,
        initial_voice_label: str,
        initial_state: dict[str, Any],
        on_change,
        on_saved,
        on_select_voice,
        on_filter_change,
    ):
        super().__init__(parent, bg=BG)
        self._store = store
        self._voice_id = initial_voice_id
        self._voice_label = initial_voice_label
        self._on_change = on_change
        self._on_saved = on_saved
        self._on_select_voice = on_select_voice
        self._on_filter_change = on_filter_change
        self._updating_ui = False
        self._audition_idx = 0
        self._current_audition_line = AUDITION_LINES[0]
        self._preview_ui_queue: queue.SimpleQueue[Callable[[], None]] = queue.SimpleQueue()

        self._preview_worker = TTSWorker(
            on_chunk=lambda *_a: None,
            on_done=self._on_preview_done,
            on_error=self._on_preview_error,
        )

        self._build_ui()
        self._poll_preview_queue()
        self.sync_voice(initial_voice_id, initial_voice_label, initial_state)

    def _poll_preview_queue(self) -> None:
        try:
            while True:
                fn = self._preview_ui_queue.get_nowait()
                fn()
        except queue.Empty:
            pass
        self.after(35, self._poll_preview_queue)

    def stop_preview(self) -> None:
        self._preview_worker.stop()

    def _build_ui(self) -> None:
        # Pack bottom Audition & Profile Persistence Action Bar first so it is never clipped
        bot = tk.Frame(self, bg=BG)
        bot.pack(side="bottom", fill="x", padx=18, pady=(4, 12))

        self._mk_btn(bot, "Preview Tuned", self._preview_tuned, ACCENT, bold=True)
        self._mk_btn(bot, "Compare Raw", self._preview_raw, BG_INPUT)
        if _tts.has_native_zoe_voice():
            self._mk_btn(bot, "Sing Theme", self._sing_zoe, "#9f1d45")
        self._mk_btn(bot, "Stop", self._preview_worker.stop, BG_INPUT)

        self._mk_btn(bot, "Save Voice", self._save_for_voice, "#1f6f54")
        self._mk_btn(bot, "Save Preset...", self._save_preset, BG_INPUT)
        self._mk_btn(bot, "Reset Default", self._reset_default_tune, BG_INPUT)
        self._mk_btn(bot, "Import", self._import_json, BG_INPUT)
        self._mk_btn(bot, "Export", self._export_json, BG_INPUT)

        self._preview_status = tk.Label(bot, text="Ready", bg=BG, fg=FG_MUTED, font=FONT_SM, anchor="e")
        self._preview_status.pack(side="right", fill="x", expand=True)

        # 1. Voice Browser & Fine-Tune Toggle Card
        top_card = tk.Frame(self, bg=BG_CARD, padx=14, pady=8, highlightthickness=1, highlightbackground=BORDER)
        top_card.pack(fill="x", padx=18, pady=(4, 6))

        row1 = tk.Frame(top_card, bg=BG_CARD)
        row1.pack(fill="x")
        tk.Label(row1, text="Voice", bg=BG_CARD, fg=FG_MUTED, font=FONT_BOLD).pack(side="left", padx=(0, 8))
        self._studio_voice_var = tk.StringVar()
        self._studio_voice_box = ttk.Combobox(
            row1, textvariable=self._studio_voice_var, state="readonly", width=28,
        )
        self._studio_voice_box.pack(side="left", padx=(0, 8))
        self._studio_voice_box.bind("<<ComboboxSelected>>", self._on_voice_picked)

        tk.Button(
            row1, text="Set Default", command=self._set_as_default_voice,
            bg=BG_INPUT, fg=FG, activebackground=ACCENT, activeforeground="#ffffff",
            relief="flat", font=FONT_SM, padx=10, pady=4, cursor="hand2", highlightthickness=0, bd=0,
        ).pack(side="left", padx=(0, 12))

        tk.Label(row1, text="Search:", bg=BG_CARD, fg=FG_MUTED, font=FONT_SM).pack(side="left")
        self.search_var = tk.StringVar()
        self.search_var.trace_add("write", lambda *_: self._on_filter_change())
        tk.Entry(
            row1, textvariable=self.search_var, bg=BG_INPUT, fg=FG, insertbackground=FG,
            relief="flat", font=FONT_SM, width=16, highlightthickness=1, highlightbackground=BORDER,
        ).pack(side="left", padx=(6, 10), ipady=3)

        self.female_only_var = tk.BooleanVar(value=False)
        tk.Checkbutton(
            row1, text="Female only", variable=self.female_only_var,
            command=self._on_filter_change, bg=BG_CARD, fg=FG_MUTED, selectcolor=BG_INPUT,
            activebackground=BG_CARD, activeforeground=FG, font=FONT_SM, cursor="hand2",
            highlightthickness=0, bd=0,
        ).pack(side="left")

        self._enabled_var = tk.BooleanVar(value=True)
        tk.Checkbutton(
            row1, text="Enable EQ & FX", variable=self._enabled_var,
            command=self._emit_change, bg=BG_CARD, fg=FG, selectcolor=BG_INPUT,
            activebackground=BG_CARD, activeforeground=FG, font=FONT_BOLD, cursor="hand2",
            highlightthickness=0, bd=0,
        ).pack(side="right")

        self._tagline_lbl = tk.Label(top_card, text="", bg=BG_CARD, fg=FG_MUTED, font=FONT_SM, anchor="w")
        self._tagline_lbl.pack(fill="x", pady=(4, 0))

        # 2. 5-Band Graphic Equalizer Card
        eq_card = tk.Frame(self, bg=BG_CARD, padx=14, pady=8, highlightthickness=1, highlightbackground=BORDER)
        eq_card.pack(fill="x", padx=18, pady=(0, 6))

        eq_hdr = tk.Frame(eq_card, bg=BG_CARD)
        eq_hdr.pack(fill="x", pady=(0, 4))
        tk.Label(
            eq_hdr, text="5-Band Parametric Equalizer (drag curve nodes or vertical faders)",
            bg=BG_CARD, fg=FG, font=FONT_BOLD,
        ).pack(side="left")
        tk.Button(
            eq_hdr, text="Flat 0 dB", command=self._set_flat,
            bg=BG_INPUT, fg=FG_MUTED, activebackground=BG_HOVER, activeforeground=FG,
            relief="flat", font=FONT_SM, padx=10, pady=2, cursor="hand2", highlightthickness=0, bd=0,
        ).pack(side="right")

        self._bands = self._store.eq_bands
        self._curve_canvas = EQCurveCanvas(eq_card, self._bands, dict(audio_fx.DEFAULT_EQ), self._on_canvas_band)
        self._curve_canvas.pack(fill="x", pady=(0, 6))

        sliders_row = tk.Frame(eq_card, bg=BG_CARD)
        sliders_row.pack(fill="x")
        self._eq_vars: dict[str, tk.DoubleVar] = {}
        self._eq_val_lbls: dict[str, tk.Label] = {}

        for band in self._bands:
            key = band["key"]
            col = tk.Frame(sliders_row, bg=BG_CARD)
            col.pack(side="left", fill="x", expand=True)
            tk.Label(col, text=band["label"], bg=BG_CARD, fg=FG, font=FONT_SM).pack()
            var = tk.DoubleVar(value=0.0)
            sc = tk.Scale(
                col, from_=12.0, to=-12.0, resolution=0.5, orient="vertical",
                length=68, variable=var, showvalue=False, bg=BG_CARD, fg=FG,
                troughcolor=BG_PLOT, activebackground=ACCENT, highlightthickness=0, bd=0,
                command=lambda v, k=key: self._on_slider_band(k, float(v)),
            )
            sc.pack(pady=1)
            val_lbl = tk.Label(col, text="+0.0 dB", bg=BG_CARD, fg=ACCENT, font=MONO)
            val_lbl.pack()
            self._eq_vars[key] = var
            self._eq_val_lbls[key] = val_lbl

        # 3. Two-Column Prosody & Presets Row
        mid = tk.Frame(self, bg=BG)
        mid.pack(fill="x", padx=18, pady=(0, 4))

        pros_card = tk.Frame(mid, bg=BG_CARD, padx=14, pady=8, highlightthickness=1, highlightbackground=BORDER)
        pros_card.pack(side="left", fill="both", expand=True, padx=(0, 6))
        tk.Label(pros_card, text="Prosody", bg=BG_CARD, fg=FG, font=FONT_BOLD).pack(anchor="w", pady=(0, 2))

        self._pitch_var = tk.IntVar(value=0)
        self._rate_var = tk.IntVar(value=0)
        self._vol_var = tk.IntVar(value=0)
        self._pitch_lbl = self._add_hslider(pros_card, "Pitch", self._pitch_var, -30, 30, "Hz")
        self._rate_lbl = self._add_hslider(pros_card, "Pace", self._rate_var, -30, 40, "%")
        self._vol_lbl = self._add_hslider(pros_card, "Volume", self._vol_var, -25, 25, "%")

        fx_card = tk.Frame(mid, bg=BG_CARD, padx=14, pady=8, highlightthickness=1, highlightbackground=BORDER)
        fx_card.pack(side="left", fill="both", expand=True, padx=(6, 0))
        fx_top = tk.Frame(fx_card, bg=BG_CARD)
        fx_top.pack(fill="x", pady=(0, 4))
        tk.Label(fx_top, text="Curves & Studio FX", bg=BG_CARD, fg=FG, font=FONT_BOLD).pack(side="left")
        tk.Button(
            fx_top, text="Surprise Me", command=self._surprise_me,
            bg=PURPLE, fg="#111322", activebackground="#d8b4fe", activeforeground="#111322",
            relief="flat", font=FONT_SM, padx=10, pady=2, cursor="hand2", highlightthickness=0, bd=0,
        ).pack(side="right")

        r1 = tk.Frame(fx_card, bg=BG_CARD)
        r1.pack(fill="x", pady=2)
        tk.Label(r1, text="EQ Curve", bg=BG_CARD, fg=FG_MUTED, width=9, anchor="w", font=FONT_SM).pack(side="left")
        self._eq_curve_var = tk.StringVar()
        self._eq_curve_box = ttk.Combobox(r1, textvariable=self._eq_curve_var, state="readonly", width=22)
        self._eq_curve_box.pack(side="left", fill="x", expand=True)
        self._eq_curve_box.bind("<<ComboboxSelected>>", self._on_curve_selected)

        r2 = tk.Frame(fx_card, bg=BG_CARD)
        r2.pack(fill="x", pady=2)
        tk.Label(r2, text="Effect", bg=BG_CARD, fg=FG_MUTED, width=9, anchor="w", font=FONT_SM).pack(side="left")
        self._effect_var = tk.StringVar()
        self._effect_box = ttk.Combobox(r2, textvariable=self._effect_var, state="readonly", width=22)
        self._effect_box.pack(side="left", fill="x", expand=True)
        self._effect_box.bind("<<ComboboxSelected>>", self._on_effect_selected)

        self._fx_desc_lbl = tk.Label(
            fx_card, text="", bg=BG_CARD, fg=FG_MUTED, font=FONT_SM,
            wraplength=340, justify="left", anchor="w",
        )
        self._fx_desc_lbl.pack(fill="x", pady=(4, 0))
        self._refresh_preset_boxes()

    @staticmethod
    def _mk_btn(parent, text: str, cmd, bg: str, *, bold: bool = False) -> tk.Button:
        b = tk.Button(
            parent, text=text, command=cmd, bg=bg, fg="#ffffff" if bold else FG,
            activebackground=ACCENT if bold else BG_HOVER, activeforeground="#ffffff",
            relief="flat", font=FONT_BOLD if bold else FONT_SM, padx=10, pady=6,
            cursor="hand2", highlightthickness=0, bd=0,
        )
        b.pack(side="left", padx=(0, 6))
        return b

    def _add_hslider(self, parent, label: str, var: tk.IntVar, lo: int, hi: int, unit: str) -> tk.Label:
        row = tk.Frame(parent, bg=BG_CARD)
        row.pack(fill="x", pady=2)
        tk.Label(row, text=label, bg=BG_CARD, fg=FG_MUTED, width=7, anchor="w", font=FONT_SM).pack(side="left")
        val_lbl = tk.Label(row, text=f"+0{unit}", bg=BG_CARD, fg=ACCENT, width=6, anchor="e", font=MONO)
        sc = tk.Scale(
            row, from_=lo, to=hi, resolution=1, orient="horizontal", variable=var,
            showvalue=False, bg=BG_CARD, fg=FG, troughcolor=BG_PLOT,
            activebackground=ACCENT, highlightthickness=0, bd=0,
            command=lambda _v, u=unit, vr=var, lb=val_lbl: self._on_prosody_slide(vr, lb, u),
        )
        sc.pack(side="left", fill="x", expand=True, padx=4)
        val_lbl.pack(side="right")
        return val_lbl

    def _refresh_preset_boxes(self) -> None:
        curves = self._store.list_eq_curves()
        self._curve_label_to_key = {v.get("label", k): k for k, v in curves.items()}
        self._curve_key_to_label = {k: v.get("label", k) for k, v in curves.items()}
        self._eq_curve_box["values"] = list(self._curve_label_to_key.keys())

        effects = self._store.list_effect_presets()
        self._effect_label_to_key = {v.get("label", k): k for k, v in effects.items()}
        self._effect_key_to_label = {k: v.get("label", k) for k, v in effects.items()}
        self._effect_box["values"] = list(self._effect_label_to_key.keys())

    def set_voice_choices(self, choices: list[str], current_label: str | None = None) -> None:
        self._studio_voice_box["values"] = list(choices)
        if current_label:
            self._studio_voice_var.set(current_label)

    def _on_voice_picked(self, _event=None) -> None:
        if self._updating_ui:
            return
        picked = self._studio_voice_var.get()
        if picked:
            self._on_select_voice(picked)

    def _set_as_default_voice(self) -> None:
        path = self._store.save_default_voice(self._voice_id)
        self._on_saved()
        self._preview_status.config(text=f"Default saved ({path.name})")

    def sync_voice(self, voice_id: str, voice_label: str, state: dict[str, Any]) -> None:
        self._voice_id = voice_id
        self._voice_label = voice_label
        prof = self._store.get_voice_profile(voice_id, tuned=True)
        tagline = prof.get("tagline") or f"Voice ID: {voice_id}"

        self._updating_ui = True
        try:
            self._studio_voice_var.set(voice_label)
            self._tagline_lbl.config(text=tagline)
            self._enabled_var.set(bool(state.get("enabled", True)))
            self._apply_state_to_widgets(state)
        finally:
            self._updating_ui = False

    def _apply_state_to_widgets(self, state: dict[str, Any]) -> None:
        eq = audio_fx.normalize_eq(state.get("eq"))
        for key, var in self._eq_vars.items():
            val = eq.get(key, 0.0)
            var.set(val)
            self._eq_val_lbls[key].config(text=f"{val:+.1f} dB")
        self._curve_canvas.set_eq(eq)

        pitch = int(state.get("pitch", 0))
        rate = int(state.get("rate", 0))
        vol = int(state.get("volume", 0))
        self._pitch_var.set(pitch)
        self._rate_var.set(rate)
        self._vol_var.set(vol)
        self._pitch_lbl.config(text=f"{pitch:+d}Hz")
        self._rate_lbl.config(text=f"{rate:+d}%")
        self._vol_lbl.config(text=f"{vol:+d}%")

        eff_key = str(state.get("effect", "flat"))
        eff_label = self._effect_key_to_label.get(eff_key, self._effect_key_to_label.get("flat", "Clean / Dry"))
        self._effect_var.set(eff_label)
        eff_info = self._store.list_effect_presets().get(eff_key, {})
        self._fx_desc_lbl.config(text=eff_info.get("description", ""))

        matched_curve = ""
        for k, cfg in self._store.list_eq_curves().items():
            if audio_fx.normalize_eq(cfg.get("eq")) == eq:
                matched_curve = self._curve_key_to_label.get(k, "")
                break
        self._eq_curve_var.set(matched_curve or "Custom")

    def current_state(self) -> dict[str, Any]:
        eq = {k: round(float(v.get()), 2) for k, v in self._eq_vars.items()}
        eff_key = self._effect_label_to_key.get(self._effect_var.get(), "flat")
        return {
            "enabled": bool(self._enabled_var.get()),
            "pitch": int(self._pitch_var.get()),
            "rate": int(self._rate_var.get()),
            "volume": int(self._vol_var.get()),
            "eq": eq,
            "effect": eff_key,
        }

    def _emit_change(self) -> None:
        if not self._updating_ui:
            self._on_change(self.current_state())

    def _on_canvas_band(self, key: str, val: float) -> None:
        if self._updating_ui:
            return
        self._updating_ui = True
        try:
            self._eq_vars[key].set(val)
            self._eq_val_lbls[key].config(text=f"{val:+.1f} dB")
            self._eq_curve_var.set("Custom")
        finally:
            self._updating_ui = False
        self._emit_change()

    def _on_slider_band(self, key: str, val: float) -> None:
        if self._updating_ui:
            return
        self._eq_val_lbls[key].config(text=f"{val:+.1f} dB")
        eq = {k: round(float(v.get()), 2) for k, v in self._eq_vars.items()}
        self._curve_canvas.set_eq(eq)
        self._eq_curve_var.set("Custom")
        self._emit_change()

    def _on_prosody_slide(self, var: tk.IntVar, lbl: tk.Label, unit: str) -> None:
        lbl.config(text=f"{int(var.get()):+d}{unit}")
        self._emit_change()

    def _on_curve_selected(self, _event=None) -> None:
        key = self._curve_label_to_key.get(self._eq_curve_var.get())
        if not key:
            return
        curve = self._store.list_eq_curves().get(key)
        if not curve:
            return
        eq = audio_fx.normalize_eq(curve.get("eq"))
        self._updating_ui = True
        try:
            for band_key, var in self._eq_vars.items():
                val = eq[band_key]
                var.set(val)
                self._eq_val_lbls[band_key].config(text=f"{val:+.1f} dB")
            self._curve_canvas.set_eq(eq)
        finally:
            self._updating_ui = False
        self._emit_change()

    def _on_effect_selected(self, _event=None) -> None:
        key = self._effect_label_to_key.get(self._effect_var.get(), "flat")
        eff_info = self._store.list_effect_presets().get(key, {})
        self._fx_desc_lbl.config(text=eff_info.get("description", ""))
        self._emit_change()

    def _surprise_me(self) -> None:
        effects = [k for k in self._store.list_effect_presets() if k != "flat"]
        chosen_fx = random.choice(effects) if effects else "zoe_velvet"
        rand_eq = {b["key"]: round(random.uniform(-4.5, 5.5) * 2.0) / 2.0 for b in self._bands}
        state = self.current_state()
        state["enabled"] = True
        state["eq"] = rand_eq
        state["effect"] = chosen_fx
        self._updating_ui = True
        try:
            self._enabled_var.set(True)
            self._apply_state_to_widgets(state)
        finally:
            self._updating_ui = False
        self._emit_change()
        self._preview_status.config(text="Rolled creative EQ + effect blend")

    def _preview_tuned(self) -> None:
        self._current_audition_line = AUDITION_LINES[self._audition_idx % len(AUDITION_LINES)]
        self._audition_idx += 1
        st = self.current_state()
        if st.get("enabled", True):
            fg = audio_fx.build_filtergraph(st["eq"], st["effect"], store=self._store)
            rate = audio_fx.format_rate(st["rate"])
            pitch = audio_fx.format_pitch(st["pitch"])
            vol = audio_fx.format_volume(st["volume"])
            self._preview_status.config(text=f"Previewing Tuned ({st['effect']})...")
        else:
            fg, rate, pitch, vol = "", "+0%", "+0Hz", "+0%"
            self._preview_status.config(text="Previewing (EQ/FX disabled)...")
        self._preview_worker.play(
            self._current_audition_line, self._voice_id, rate,
            pitch=pitch, volume=vol, filtergraph=fg,
        )

    def _preview_raw(self) -> None:
        self._preview_status.config(text="Comparing Raw (0 dB, Dry)...")
        self._preview_worker.play(
            self._current_audition_line, self._voice_id, "+0%",
            pitch="+0Hz", volume="+0%", filtergraph="",
        )

    def _sing_zoe(self) -> None:
        st = self.current_state()
        fg = audio_fx.build_filtergraph(st["eq"], st["effect"], store=self._store) if st.get("enabled", True) else ""
        self._preview_status.config(text=f"Singing soprano theme ({st['effect']})...")
        self._preview_worker.play_song("zoe", filtergraph=fg)

    def _on_preview_done(self) -> None:
        self._preview_ui_queue.put(lambda: self._preview_status.config(text="Ready"))

    def _on_preview_error(self, msg: str) -> None:
        self._preview_ui_queue.put(lambda: self._preview_status.config(text=f"Error: {msg}"))

    def _save_for_voice(self) -> None:
        st = self.current_state()
        path = self._store.save_voice_override(self._voice_id, st)
        self._on_saved()
        self._preview_status.config(text=f"Saved voice tune ({path.name})")

    def _save_preset(self) -> None:
        name = simpledialog.askstring("Lume - Save Preset", "Preset name (e.g. midnight_velvet):", parent=self)
        if not name or not name.strip():
            return
        st = self.current_state()
        st["voice_id"] = self._voice_id
        self._store.save_custom_profile(name.strip(), st)
        self._on_saved()
        self._preview_status.config(text=f"Saved preset '{name.strip()}'")

    def _reset_default_tune(self) -> None:
        self._store.reset_voice_override(self._voice_id)
        repo_def = self._store.get_repo_voice_default(self._voice_id)
        state = {
            "enabled": True,
            "pitch": repo_def["pitch"],
            "rate": repo_def["rate"],
            "volume": repo_def["volume"],
            "eq": repo_def["eq"],
            "effect": repo_def["effect"],
        }
        self._updating_ui = True
        try:
            self._enabled_var.set(True)
            self._apply_state_to_widgets(state)
        finally:
            self._updating_ui = False
        self._emit_change()
        self._on_saved()
        self._preview_status.config(text="Restored calibrated defaults")

    def _set_flat(self) -> None:
        state = {
            "enabled": self._enabled_var.get(),
            "pitch": 0,
            "rate": 0,
            "volume": 0,
            "eq": dict(audio_fx.DEFAULT_EQ),
            "effect": "flat",
        }
        self._updating_ui = True
        try:
            self._apply_state_to_widgets(state)
        finally:
            self._updating_ui = False
        self._emit_change()
        self._preview_status.config(text="Set flat (0 dB / Dry)")

    def _export_json(self) -> None:
        path = filedialog.asksaveasfilename(
            parent=self, title="Lume - Export Voice Profile JSON",
            defaultextension=".json", filetypes=[("JSON files", "*.json"), ("All files", "*.*")],
        )
        if not path:
            return
        st = self.current_state()
        st["voice_id"] = self._voice_id
        self._store.export_profile(path, st)
        self._preview_status.config(text=f"Exported {Path(path).name}")

    def _import_json(self) -> None:
        path = filedialog.askopenfilename(
            parent=self, title="Lume - Import Voice Profile JSON",
            filetypes=[("JSON files", "*.json"), ("All files", "*.*")],
        )
        if not path:
            return
        try:
            imported = self._store.import_profile(path)
        except Exception as exc:
            messagebox.showerror("Lume", f"Could not import profile:\n{exc}", parent=self)
            return
        imported["enabled"] = True
        self._updating_ui = True
        try:
            self._enabled_var.set(True)
            self._apply_state_to_widgets(imported)
        finally:
            self._updating_ui = False
        self._emit_change()
        self._preview_status.config(text=f"Imported {Path(path).name}")


class LumeApp(tk.Tk):
    """Main Lume 1.0 Desktop Window uniting the clean Reader and docked 5-Band Voice Studio."""

    _ICON_SIZES: tuple[int, ...] = (256, 128, 64, 48, 32, 16)
    _DISPLAY_NAMES = {
        "EmilyNeural": "Helen",
        "en-US-BrianMultilingualNeural": "Brian (ML)",
    }

    @classmethod
    def _resolve_icon_paths(cls) -> list[Path]:
        here = Path(__file__).resolve().parent
        assets_dir = here / "assets" if (here / "assets").is_dir() else (here.parent / "assets")
        icons_dir = assets_dir / "icons"
        paths = [icons_dir / f"lume-{sz}.png" for sz in cls._ICON_SIZES if (icons_dir / f"lume-{sz}.png").is_file()]
        if not paths:
            for fallback in (assets_dir / "lume-icon.png", assets_dir / "zoe-app-emblem-56.png"):
                if fallback.is_file():
                    paths.append(fallback)
                    break
        return paths

    def _apply_window_icon(self) -> None:
        assets_dir = Path(__file__).resolve().parent / "assets"
        if sys.platform == "win32":
            ico_file = assets_dir / "lume-icon.ico"
            if ico_file.is_file():
                try:
                    self.iconbitmap(default=str(ico_file))
                except Exception:
                    pass
        self._window_icons: list[tk.PhotoImage] = []
        for icon_path in self._resolve_icon_paths():
            try:
                self._window_icons.append(tk.PhotoImage(file=str(icon_path)))
            except Exception:
                continue
        if self._window_icons:
            try:
                self.iconphoto(True, *self._window_icons)
            except Exception:
                pass

    def __init__(self):
        super().__init__(className="Lume")
        self.title("Lume")
        self._apply_window_icon()
        self.geometry("1000x720")
        self.minsize(860, 660)
        self.configure(bg=BG)
        self._configure_style()
        self.protocol("WM_DELETE_WINDOW", self._on_app_close)

        self._store = audio_fx.ProfileStore()
        self._ui_queue: queue.SimpleQueue[Callable[[], None]] = queue.SimpleQueue()
        self._has_user_text = False
        self._paused_offset: int | None = None
        self._last_chunk_start = 0
        self._playing = False
        self._reading_selection = False
        self._voices: list[dict[str, Any]] = []
        self._voice_map: dict[str, str] = {}
        self._voice_meta: dict[str, dict[str, Any]] = {}
        self._fx_enabled = True
        self._mode = "reader"

        pref_id = self._store.preferred_voice_id
        pref_prof = self._store.get_voice_profile(pref_id, tuned=True)
        self._active_tuning: dict[str, Any] = {
            "enabled": True,
            "pitch": pref_prof["pitch"],
            "rate": pref_prof["rate"],
            "volume": pref_prof["volume"],
            "eq": pref_prof["eq"],
            "effect": pref_prof["effect"],
        }

        self._book_chapters: list[tuple[str, str]] = []
        self._chapter_idx = 0
        self._book_path: str | None = None
        self._progress: dict[str, int] = self._load_progress()

        self._loader = BookLoader()
        self._worker = TTSWorker(
            on_chunk=self._on_chunk,
            on_done=self._on_done,
            on_error=self._on_error,
        )

        self._build_ui()
        self._bind_shortcuts()
        self._poll_ui_queue()
        self._load_voices()

    def _enqueue_ui(self, fn) -> None:
        self._ui_queue.put(fn)

    def _poll_ui_queue(self) -> None:
        try:
            while True:
                fn = self._ui_queue.get_nowait()
                fn()
        except queue.Empty:
            pass
        self.after(30, self._poll_ui_queue)

    def _configure_style(self) -> None:
        style = ttk.Style(self)
        style.theme_use("clam")
        style.configure(
            ".", background=BG, foreground=FG, fieldbackground=BG_INPUT,
            selectbackground=ACCENT, selectforeground="#ffffff", insertcolor=FG, font=FONT,
        )
        style.configure(
            "TCombobox", background=BG_INPUT, foreground=FG, fieldbackground=BG_INPUT,
            arrowcolor=FG, bordercolor=BORDER, lightcolor=BG_INPUT, darkcolor=BG_INPUT, padding=4,
        )
        style.map(
            "TCombobox",
            fieldbackground=[("readonly", BG_INPUT), ("disabled", BG)],
            foreground=[("readonly", FG), ("disabled", FG_MUTED)],
            selectforeground=[("readonly", FG)],
            selectbackground=[("readonly", BG_INPUT)],
        )
        style.configure(
            "Lume.Horizontal.TProgressbar",
            troughcolor=BG_HEADER, background=ACCENT, bordercolor=BG_HEADER,
            lightcolor=ACCENT, darkcolor=ACCENT, thickness=4,
        )

    def _bind_shortcuts(self) -> None:
        self.bind("<Escape>", lambda _e: self._stop())
        self.bind("<Control-Return>", lambda _e: self._toggle_play())
        self.bind("<Control-o>", lambda _e: self._open_book())
        self.bind("<Control-e>", lambda _e: self._switch_mode("studio" if self._mode == "reader" else "reader"))
        if sys.platform == "darwin":
            self.bind("<Command-Return>", lambda _e: self._toggle_play())
            self.bind("<Command-o>", lambda _e: self._open_book())
            self.bind("<Command-e>", lambda _e: self._switch_mode("studio" if self._mode == "reader" else "reader"))

    def _build_ui(self) -> None:
        # ── 1. Clean Studio Top Header ────────────────────────────────────────
        header = tk.Frame(self, bg=BG_HEADER, highlightthickness=1, highlightbackground=BORDER)
        header.pack(fill="x")

        hdr_in = tk.Frame(header, bg=BG_HEADER)
        hdr_in.pack(fill="x", padx=18, pady=10)

        LumeGemIcon(hdr_in, width=40, height=40, bg=BG_HEADER).pack(side="left", padx=(0, 10))

        title_box = tk.Frame(hdr_in, bg=BG_HEADER)
        title_box.pack(side="left")
        tk.Label(
            title_box, text="Lume", bg=BG_HEADER, fg=FG,
            font=(UI_FAMILY, 15, "bold"), anchor="w",
        ).pack(anchor="w")
        tk.Label(
            title_box, text="Neural Voice Reader & 5-Band Studio",
            bg=BG_HEADER, fg=FG_MUTED, font=FONT_SM, anchor="w",
        ).pack(anchor="w")

        # Mode Switcher Pills (Reader | Studio & EQ)
        nav_pills = tk.Frame(hdr_in, bg=BG_INPUT, padx=3, pady=3)
        nav_pills.pack(side="right", padx=(14, 0))

        self._tab_reader_btn = tk.Button(
            nav_pills, text="Reader", command=lambda: self._switch_mode("reader"),
            bg=ACCENT, fg="#ffffff", activebackground=ACCENT_HOV, activeforeground="#ffffff",
            relief="flat", font=FONT_BOLD, padx=14, pady=5, cursor="hand2", highlightthickness=0, bd=0,
        )
        self._tab_reader_btn.pack(side="left", padx=(0, 2))

        self._tab_studio_btn = tk.Button(
            nav_pills, text="Studio & EQ", command=lambda: self._switch_mode("studio"),
            bg=BG_INPUT, fg=FG_MUTED, activebackground=BG_HOVER, activeforeground=FG,
            relief="flat", font=FONT_BOLD, padx=14, pady=5, cursor="hand2", highlightthickness=0, bd=0,
        )
        self._tab_studio_btn.pack(side="left")

        self._status_lbl = tk.Label(
            hdr_in, text="Loading voices...", bg=BG_HEADER, fg=FG_MUTED, font=FONT_SM, anchor="e",
        )
        self._status_lbl.pack(side="right")

        # Slim live progress bar right below header
        self._prog_var = tk.DoubleVar(value=0.0)
        self._prog_bar = ttk.Progressbar(
            self, variable=self._prog_var, maximum=100.0, style="Lume.Horizontal.TProgressbar",
        )
        self._prog_bar.pack(fill="x")

        # ── 2. Body Container (Reader View vs Studio View) ────────────────────
        self._body = tk.Frame(self, bg=BG)
        self._body.pack(fill="both", expand=True)

        self._reader_view = tk.Frame(self._body, bg=BG)
        self._reader_view.pack(fill="both", expand=True)

        # Single Clean Transport & Voice Bar (pack right actions first so they never clip)
        bar = tk.Frame(self._reader_view, bg=BG)
        bar.pack(fill="x", padx=18, pady=(12, 8))

        tk.Button(
            bar, text="Clear", command=self._clear_text,
            bg=BG_INPUT, fg=FG_MUTED, activebackground=BG_HOVER, activeforeground=FG,
            relief="flat", font=FONT_SM, padx=10, pady=7, cursor="hand2", highlightthickness=0, bd=0,
        ).pack(side="right")
        tk.Button(
            bar, text="Paste", command=self._paste_clipboard,
            bg=BG_INPUT, fg=FG, activebackground=BG_HOVER, activeforeground=FG,
            relief="flat", font=FONT_SM, padx=10, pady=7, cursor="hand2", highlightthickness=0, bd=0,
        ).pack(side="right", padx=(0, 6))
        tk.Button(
            bar, text="Open Book", command=self._open_book,
            bg=BG_INPUT, fg=FG, activebackground=BG_HOVER, activeforeground=FG,
            relief="flat", font=FONT_BOLD, padx=12, pady=7, cursor="hand2", highlightthickness=0, bd=0,
        ).pack(side="right", padx=(0, 10))

        self._play_btn = tk.Button(
            bar, text="▶  Play", command=self._toggle_play,
            bg=ACCENT, fg="#ffffff", activebackground=ACCENT_HOV, activeforeground="#ffffff",
            relief="flat", font=FONT_BOLD, padx=16, pady=7, cursor="hand2", highlightthickness=0, bd=0,
        )
        self._play_btn.pack(side="left", padx=(0, 6))

        self._stop_btn = tk.Button(
            bar, text="■  Stop", command=self._stop,
            bg=BG_INPUT, fg=FG, activebackground=BG_HOVER, activeforeground=FG,
            relief="flat", font=FONT, padx=12, pady=7, cursor="hand2", highlightthickness=0, bd=0,
        )
        self._stop_btn.pack(side="left", padx=(0, 12))

        tk.Label(bar, text="Voice", bg=BG, fg=FG_MUTED, font=FONT_SM).pack(side="left")
        self._voice_var = tk.StringVar(value="Loading...")
        self._voice_box = ttk.Combobox(bar, textvariable=self._voice_var, state="readonly", width=22)
        self._voice_box.pack(side="left", padx=(6, 10))
        self._voice_box.bind("<<ComboboxSelected>>", self._on_voice_selected)

        tk.Label(bar, text="Speed", bg=BG, fg=FG_MUTED, font=FONT_SM).pack(side="left")
        self._rate_var = tk.StringVar(value="+0%")
        rate_box = ttk.Combobox(
            bar, textvariable=self._rate_var, state="readonly", width=5,
            values=["-25%", "-15%", "+0%", "+15%", "+25%", "+50%", "+75%"],
        )
        rate_box.pack(side="left", padx=(6, 10))

        tk.Label(bar, text="FX", bg=BG, fg=FG_MUTED, font=FONT_SM).pack(side="left")
        self._effect_var = tk.StringVar()
        self._effect_box = ttk.Combobox(bar, textvariable=self._effect_var, state="readonly", width=15)
        self._effect_box.pack(side="left", padx=(6, 6))
        self._effect_box.bind("<<ComboboxSelected>>", self._on_quick_effect_selected)
        self._refresh_effect_dropdown()

        # Contextual Book Navigation Bar (hidden unless a book is loaded)
        self._book_bar = tk.Frame(
            self._reader_view, bg=BG_CARD, highlightthickness=1, highlightbackground=BORDER,
        )
        b_in = tk.Frame(self._book_bar, bg=BG_CARD)
        b_in.pack(fill="x", padx=12, pady=6)

        self._book_title_lbl = tk.Label(b_in, text="", bg=BG_CARD, fg=INDIGO, font=FONT_BOLD, anchor="w")
        self._book_title_lbl.pack(side="left")

        nav = tk.Frame(b_in, bg=BG_CARD)
        nav.pack(side="right")
        self._prev_ch_btn = tk.Button(
            nav, text="◀", command=self._prev_chapter, bg=BG_INPUT, fg=FG,
            activebackground=ACCENT, activeforeground="#ffffff", relief="flat",
            font=FONT_SM, padx=8, pady=2, cursor="hand2", highlightthickness=0, bd=0,
        )
        self._prev_ch_btn.pack(side="left", padx=(0, 4))
        self._chapter_var = tk.StringVar()
        self._chapter_box = ttk.Combobox(nav, textvariable=self._chapter_var, state="readonly", width=28)
        self._chapter_box.pack(side="left", padx=(0, 4))
        self._chapter_box.bind("<<ComboboxSelected>>", self._on_chapter_selected)
        self._next_ch_btn = tk.Button(
            nav, text="▶", command=self._next_chapter, bg=BG_INPUT, fg=FG,
            activebackground=ACCENT, activeforeground="#ffffff", relief="flat",
            font=FONT_SM, padx=8, pady=2, cursor="hand2", highlightthickness=0, bd=0,
        )
        self._next_ch_btn.pack(side="left")

        # Editorial Reader Card
        self._reader_card = tk.Frame(
            self._reader_view, bg=BG_CARD, highlightthickness=1, highlightbackground=BORDER,
        )
        self._reader_card.pack(fill="both", expand=True, padx=18, pady=(0, 14))

        self._bm_bar = BookmarkBar(self._reader_card, on_seek=self._on_scrub)
        self._bm_bar.pack(side="right", fill="y", padx=(2, 2))

        scrollbar = tk.Scrollbar(self._reader_card, bg=BG_INPUT, troughcolor=BG_CARD, relief="flat", width=10)
        self._text = tk.Text(
            self._reader_card, bg=BG_CARD, fg=FG, insertbackground=FG,
            selectbackground=INDIGO, selectforeground="#ffffff",
            relief="flat", font=FONT_READER, padx=22, pady=16, wrap="word", undo=True,
            spacing1=3, spacing2=5, spacing3=10, highlightthickness=0, bd=0,
        )
        self._text.tag_configure("speaking", background=SPEAK_HL, foreground="#ffffff")
        self._text.pack(side="left", fill="both", expand=True)
        self._text.insert("1.0", PLACEHOLDER)
        self._text.bind("<FocusIn>", self._clear_placeholder)
        self._text.bind("<KeyPress>", self._clear_placeholder)

        scrollbar.config(command=self._text.yview)
        scrollbar.pack(side="right", fill="y")
        self._text.config(yscrollcommand=scrollbar.set)

        # Docked Studio View (created eagerly so voice choices stay synced instantaneously)
        self._studio_panel = StudioPanel(
            self._body,
            store=self._store,
            initial_voice_id=self._store.preferred_voice_id,
            initial_voice_label="★ Zoe × Natasha (Native 3D)",
            initial_state=self._active_tuning,
            on_change=self._on_studio_change,
            on_saved=self._on_studio_saved,
            on_select_voice=self._on_studio_voice_selected,
            on_filter_change=self._filter_voices,
        )

    def _switch_mode(self, mode: str) -> None:
        if mode == self._mode:
            return
        self._mode = mode
        if mode == "studio":
            self._reader_view.pack_forget()
            label = self._voice_var.get()
            vid = self._voice_map.get(label, self._store.preferred_voice_id)
            self._studio_panel.sync_voice(vid, label, self._active_tuning)
            self._studio_panel.pack(fill="both", expand=True, pady=(6, 0))
            self._tab_studio_btn.config(bg=ACCENT, fg="#ffffff")
            self._tab_reader_btn.config(bg=BG_INPUT, fg=FG_MUTED)
        else:
            self._studio_panel.stop_preview()
            self._studio_panel.pack_forget()
            self._reader_view.pack(fill="both", expand=True)
            self._tab_reader_btn.config(bg=ACCENT, fg="#ffffff")
            self._tab_studio_btn.config(bg=BG_INPUT, fg=FG_MUTED)

    def _open_studio(self) -> None:
        self._switch_mode("studio")

    def _refresh_effect_dropdown(self) -> None:
        presets = self._store.list_effect_presets()
        self._fx_label_to_key = {cfg.get("label", k): k for k, cfg in presets.items()}
        self._fx_key_to_label = {k: cfg.get("label", k) for k, cfg in presets.items()}
        self._effect_box["values"] = list(self._fx_label_to_key.keys())
        cur_fx = self._active_tuning.get("effect", "zoe_velvet")
        self._effect_var.set(self._fx_key_to_label.get(cur_fx, "Zoe's Velvet Studio"))

    def _on_quick_effect_selected(self, _event=None) -> None:
        eff_key = self._fx_label_to_key.get(self._effect_var.get(), "flat")
        self._active_tuning["effect"] = eff_key
        self._fx_enabled = True
        self._active_tuning["enabled"] = True
        label = self._voice_var.get()
        vid = self._voice_map.get(label, self._store.preferred_voice_id)
        self._studio_panel.sync_voice(vid, label, self._active_tuning)

    def _on_voice_selected(self, _event=None) -> None:
        label = self._voice_var.get()
        meta = self._voice_meta.get(label)
        if not meta:
            return
        voice_id = meta["voice_id"]
        if meta.get("is_custom") and meta.get("custom_name"):
            prof = self._store.get_custom_profile(meta["custom_name"]) or {}
        else:
            prof = self._store.get_voice_profile(voice_id, tuned=True)

        self._active_tuning = {
            "enabled": self._fx_enabled,
            "pitch": int(prof.get("pitch", 0)),
            "rate": int(prof.get("rate", 0)),
            "volume": int(prof.get("volume", 0)),
            "eq": audio_fx.normalize_eq(prof.get("eq")),
            "effect": str(prof.get("effect", "flat")),
        }
        self._effect_var.set(self._fx_key_to_label.get(self._active_tuning["effect"], "Clean / Dry"))
        self._studio_panel.sync_voice(voice_id, label, self._active_tuning)

    def _on_studio_change(self, state: dict[str, Any]) -> None:
        self._fx_enabled = bool(state.get("enabled", True))
        self._active_tuning = dict(state)
        self._effect_var.set(self._fx_key_to_label.get(state.get("effect", "flat"), "Clean / Dry"))

    def _on_studio_saved(self) -> None:
        if self._voices:
            self._rebuild_voice_list(self._voices, keep_selection=True)

    def _on_studio_voice_selected(self, label: str) -> None:
        if label in self._voice_map:
            self._voice_var.set(label)
            self._on_voice_selected()

    def _show_book_bar(self) -> None:
        self._book_bar.pack(fill="x", padx=18, pady=(0, 8), before=self._reader_card)

    def _hide_book_bar(self) -> None:
        self._book_bar.pack_forget()

    def _open_book(self) -> None:
        if self._mode != "reader":
            self._switch_mode("reader")
        LibraryWindow(self, self._progress, self._open_book_path)

    def _open_book_path(self, path: str) -> None:
        if not path:
            return
        self._stop()
        self._status(f"Loading {Path(path).name}...")
        self.update_idletasks()

        chapters = self._loader.load(path)
        if not chapters:
            messagebox.showerror("Lume", "Could not extract any readable text from this file.")
            return

        self._book_path = path
        self._book_chapters = chapters
        saved = self._progress.get(path, 0)
        self._chapter_idx = max(0, min(saved, len(chapters) - 1))

        titles = [f"{i + 1}. {t}" for i, (t, _) in enumerate(chapters)]
        self._chapter_box["values"] = titles
        self._chapter_var.set(titles[self._chapter_idx])

        short = Path(path).stem[:54]
        self._book_title_lbl.config(text=f"{short}  ({len(chapters)} chapters)")
        self._show_book_bar()
        self._load_chapter(self._chapter_idx)
        self._status(f"Loaded {Path(path).name}")

    def _load_chapter(self, idx: int) -> None:
        _title, text = self._book_chapters[idx]
        self._has_user_text = True
        self._paused_offset = None
        self._last_chunk_start = 0
        self._text.config(state="normal")
        self._text.tag_remove("speaking", "1.0", "end")
        self._text.delete("1.0", "end")
        self._text.insert("1.0", text)
        self._text.see("1.0")

        total = len(self._book_chapters)
        titles = self._chapter_box["values"]
        if titles:
            self._chapter_var.set(titles[idx])
        self._bm_bar.set_chapters(idx, total)
        self._prev_ch_btn.config(state="normal" if idx > 0 else "disabled")
        self._next_ch_btn.config(state="normal" if idx < total - 1 else "disabled")
        self._prog_var.set(0.0)

    def _on_scrub(self, idx: int) -> None:
        if idx == self._chapter_idx:
            return
        self._stop()
        self._chapter_idx = idx
        self._load_chapter(idx)
        self._save_progress()

    def _on_chapter_selected(self, _event=None) -> None:
        idx = self._chapter_box.current()
        if idx < 0:
            return
        self._stop()
        self._chapter_idx = idx
        self._load_chapter(idx)
        self._save_progress()

    def _prev_chapter(self) -> None:
        if self._chapter_idx > 0:
            self._stop()
            self._chapter_idx -= 1
            self._load_chapter(self._chapter_idx)
            self._save_progress()

    def _next_chapter(self) -> None:
        if self._chapter_idx < len(self._book_chapters) - 1:
            self._stop()
            self._chapter_idx += 1
            self._load_chapter(self._chapter_idx)
            self._save_progress()

    def _load_progress(self) -> dict[str, int]:
        try:
            if PROGRESS_FILE.exists():
                data = json.loads(PROGRESS_FILE.read_text(encoding="utf-8"))
                if isinstance(data, dict):
                    return {str(k): int(v) for k, v in data.items()}
        except Exception:
            pass
        return {}

    def _save_progress(self) -> None:
        if not self._book_path:
            return
        self._progress[self._book_path] = self._chapter_idx
        try:
            PROGRESS_FILE.parent.mkdir(parents=True, exist_ok=True)
            PROGRESS_FILE.write_text(json.dumps(self._progress, indent=2) + "\n", encoding="utf-8")
        except Exception:
            pass

    def _load_voices(self) -> None:
        def callback(voices):
            def _on_main():
                if not voices:
                    self._status("Offline mode - check network or use native voices")
                    return
                self._voices = voices
                self._rebuild_voice_list(voices)
            self._enqueue_ui(_on_main)

        self._worker.load_voices(callback)

    def _rebuild_voice_list(self, voices: list[dict[str, Any]], keep_selection: bool = False) -> None:
        prev_sel = self._voice_var.get()
        en_voices = [v for v in voices if v.get("Locale", "").startswith("en-")]
        display_names = self._store.get_display_names()
        pref_id = self._store.preferred_voice_id

        entries: list[str] = []
        native_entries: list[tuple[str, str, dict[str, Any]]] = []
        new_map: dict[str, str] = {}
        new_meta: dict[str, dict[str, Any]] = {}
        pref_entry = None

        for v in en_voices:
            name = v["ShortName"]
            gender = v.get("Gender") or "Female"
            is_native = bool(v.get("NativeApp") or name in _tts.NATIVE_VOICE_IDS)
            if is_native:
                display = display_names.get(name) or v.get("FriendlyName") or name
                label = f"★ {display}" if f"({gender}" in display else f"★ {display} ({gender})"
            else:
                parts = name.split("-")
                frag = parts[2] if len(parts) > 2 else name
                raw = frag.replace("Neural", "").replace("Multilingual", " (ML)")
                display = display_names.get(name) or self._DISPLAY_NAMES.get(frag, raw)
                prefix = "★ " if name == pref_id else ""
                label = f"{prefix}{display} ({gender}, {v['Locale']})"
            meta = {
                "voice_id": name,
                "gender": v.get("Gender", "Unknown"),
                "is_custom": False,
                "custom_name": None,
                "is_native": is_native,
            }
            if name == pref_id:
                pref_entry = (label, name, meta)
            elif is_native:
                native_entries.append((label, name, meta))
            else:
                entries.append(label)
                new_map[label] = name
                new_meta[label] = meta

        ordered: list[str] = []
        if pref_entry:
            lbl, vid, meta = pref_entry
            ordered.append(lbl)
            new_map[lbl] = vid
            new_meta[lbl] = meta

        for lbl, vid, meta in native_entries:
            ordered.append(lbl)
            new_map[lbl] = vid
            new_meta[lbl] = meta

        for cname, cfg in self._store.list_custom_profiles().items():
            vid = cfg.get("voice_id", pref_id)
            lbl = f"✦ {cname} (Preset)"
            ordered.append(lbl)
            new_map[lbl] = vid
            new_meta[lbl] = {
                "voice_id": vid,
                "gender": "Female",
                "is_custom": True,
                "custom_name": cname,
            }

        ordered.extend(entries)

        self._voice_map = new_map
        self._voice_meta = new_meta
        self._filter_voices()
        if keep_selection and prev_sel in self._voice_map:
            self._voice_var.set(prev_sel)
        elif pref_entry and pref_entry[0] in self._voice_box["values"]:
            self._voice_var.set(pref_entry[0])
            self._on_voice_selected()
        elif ordered:
            self._voice_var.set(ordered[0])
            self._on_voice_selected()
        self._studio_panel.set_voice_choices(list(self._voice_box["values"]), self._voice_var.get())
        self._status(f"Ready  ·  {len(en_voices)} voices")

    def _filter_voices(self, *_) -> None:
        q = self._studio_panel.search_var.get().lower().strip()
        fem_only = self._studio_panel.female_only_var.get()
        filtered = [
            k for k, meta in self._voice_meta.items()
            if (q in k.lower()) and (not fem_only or meta.get("gender") == "Female")
        ]
        self._voice_box["values"] = filtered
        if filtered and self._voice_var.get() not in filtered:
            self._voice_var.set(filtered[0])
            self._on_voice_selected()
        self._studio_panel.set_voice_choices(filtered, self._voice_var.get())

    def _effective_tts_params(self) -> tuple[str, str, str, str]:
        user_rate = audio_fx.parse_signed_int(self._rate_var.get(), "%")
        if not self._fx_enabled:
            return audio_fx.format_rate(user_rate), "+0Hz", "+0%", ""
        prof_rate = int(self._active_tuning.get("rate", 0))
        eff_rate = audio_fx.format_rate(audio_fx.clamp(user_rate + prof_rate, -60, 120, default=0))
        eff_pitch = audio_fx.format_pitch(self._active_tuning.get("pitch", 0))
        eff_vol = audio_fx.format_volume(self._active_tuning.get("volume", 0))
        fg = audio_fx.build_filtergraph(
            self._active_tuning.get("eq"),
            self._active_tuning.get("effect", "flat"),
            store=self._store,
        )
        return eff_rate, eff_pitch, eff_vol, fg

    def _toggle_play(self) -> None:
        if self._playing:
            self._worker.stop()
            self._playing = False
            self._paused_offset = self._last_chunk_start
            self._play_btn.config(text="▶  Resume", bg=ACCENT)
            self._status("Paused (press Resume to continue)")
            return

        self._studio_panel.stop_preview()

        # Read highlighted selection if active; resume from paused offset if paused; else read full editor text
        base_offset = 0
        self._reading_selection = False
        if self._text.tag_ranges("sel"):
            sel_text = self._text.get("sel.first", "sel.last")
            if sel_text.strip():
                text = sel_text
                base_offset = len(self._text.get("1.0", "sel.first"))
                self._reading_selection = True
                self._paused_offset = None
            else:
                text = self._text.get("1.0", "end-1c")
        elif self._paused_offset is not None:
            full_text = self._text.get("1.0", "end-1c")
            off = max(0, min(self._paused_offset, len(full_text)))
            text = full_text[off:]
            base_offset = off
            self._paused_offset = None
            if not text.strip():
                text = full_text
                base_offset = 0
        else:
            text = self._text.get("1.0", "end-1c")

        if not text.strip() or (not self._has_user_text and text.strip() == PLACEHOLDER):
            messagebox.showwarning("Lume", "Paste text or open a book first.")
            return
        self._has_user_text = True

        voice_label = self._voice_var.get()
        voice_id = self._voice_map.get(voice_label)
        if not voice_id:
            messagebox.showerror("Lume", f"Voice not ready yet: {voice_label}")
            return

        rate, pitch, volume, fg = self._effective_tts_params()
        self._playing = True
        self._play_btn.config(text="⏸  Pause", bg=BG_HOVER)
        self._status("Starting...")
        self._worker.play(
            text, voice_id, rate, pitch=pitch, volume=volume,
            filtergraph=fg, base_offset=base_offset,
        )

    def _stop(self) -> None:
        self._playing = False
        self._paused_offset = None
        self._last_chunk_start = 0
        self._worker.stop()
        self._play_btn.config(text="▶  Play", bg=ACCENT)
        self._text.tag_remove("speaking", "1.0", "end")
        self._prog_var.set(0.0)
        self._status("Ready")

    def _on_chunk(self, idx: int, total: int, preview: str, abs_start: int, abs_end: int) -> None:
        def _ui():
            if not self._playing:
                return
            self._last_chunk_start = abs_start
            pct = (idx / max(1, total)) * 100.0
            self._prog_var.set(pct)
            self._status(f"Speaking {idx}/{total}  ·  {preview}")
            self._text.tag_remove("speaking", "1.0", "end")
            start_idx = f"1.0+{abs_start}c"
            end_idx = f"1.0+{abs_end}c"
            self._text.tag_add("speaking", start_idx, end_idx)
            self._text.see(start_idx)

        self._enqueue_ui(_ui)

    def _on_done(self) -> None:
        def _done():
            if not self._playing:
                return
            self._paused_offset = None
            self._last_chunk_start = 0
            self._text.tag_remove("speaking", "1.0", "end")
            if (
                not self._reading_selection
                and self._book_chapters
                and self._chapter_idx < len(self._book_chapters) - 1
            ):
                self._chapter_idx += 1
                self._load_chapter(self._chapter_idx)
                self._save_progress()
                _, text = self._book_chapters[self._chapter_idx]
                voice_id = self._voice_map.get(self._voice_var.get())
                if voice_id and self._playing:
                    rate, pitch, volume, fg = self._effective_tts_params()
                    self._status(f"Chapter {self._chapter_idx + 1}...")
                    self._worker.play(text, voice_id, rate, pitch=pitch, volume=volume, filtergraph=fg)
                    return
            self._playing = False
            self._play_btn.config(text="▶  Play", bg=ACCENT)
            self._prog_var.set(0.0)
            self._status("Book complete" if (self._book_chapters and not self._reading_selection) else "Done")

        self._enqueue_ui(_done)

    def _on_error(self, msg: str) -> None:
        def _err():
            self._playing = False
            self._play_btn.config(text="▶  Play", bg=ACCENT)
            self._text.tag_remove("speaking", "1.0", "end")
            self._status(f"Error: {msg}")

        self._enqueue_ui(_err)

    def _status(self, msg: str) -> None:
        self._status_lbl.config(text=msg)

    def _clear_placeholder(self, _event=None) -> None:
        if not self._has_user_text and self._text.get("1.0", "end").strip() == PLACEHOLDER:
            self._text.delete("1.0", "end")
            self._has_user_text = True

    def _paste_clipboard(self) -> None:
        try:
            text = self.clipboard_get()
            self._stop()
            self._has_user_text = True
            self._text.delete("1.0", "end")
            self._text.insert("1.0", text)
        except tk.TclError:
            messagebox.showinfo("Lume", "Clipboard is empty.")

    def _clear_text(self) -> None:
        self._stop()
        self._book_chapters = []
        self._book_path = None
        self._has_user_text = False
        self._hide_book_bar()
        self._bm_bar.clear()
        self._text.delete("1.0", "end")
        self._text.insert("1.0", PLACEHOLDER)

    def _on_app_close(self) -> None:
        self._playing = False
        self._worker.stop()
        self._studio_panel.stop_preview()
        self.destroy()


def main() -> None:
    import argparse

    p = argparse.ArgumentParser(prog="lume-gui")
    p.add_argument("--book", metavar="PATH", help="Pre-load a book on startup")
    p.add_argument(
        "--studio", action="store_true",
        help="Open directly onto the docked Voice Studio & 5-Band Equalizer tab",
    )
    args = p.parse_args()

    app = LumeApp()
    if args.book:
        app.after(150, lambda: app._open_book_path(args.book))
    if args.studio:
        app.after(180, app._open_studio)
    app.mainloop()


if __name__ == "__main__":
    main()
