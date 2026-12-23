#!/usr/bin/env python3
"""Build reproducible Lume 2.0 C++20 & CUDA release packages for Ubuntu, Linux, Windows, macOS, Android, and iOS."""

from __future__ import annotations

import hashlib
import os
import shutil
import stat
import subprocess
import sys
import tarfile
import tempfile
import zipfile
from pathlib import Path

VERSION = "2.0.0"

ROOT_CORE_FILES = (
    "CMakeLists.txt",
    "voice_profiles.json",
    "pyproject.toml",
    "README.md",
    "LICENSE",
)

PYTHON_FILES = (
    "lume.py",
    "lume_gui.py",
    "audio_fx.py",
    "lume_header.py",
    "lume_local_tts.py",
    "tts.py",
    "requirements.txt",
)


def repo_root() -> Path:
    return Path(__file__).resolve().parent.parent.parent


def sha256_file(path: Path) -> str:
    h = hashlib.sha256()
    with path.open("rb") as fh:
        for chunk in iter(lambda: fh.read(131072), b""):
            h.update(chunk)
    return h.hexdigest()


def ensure_cpp_binaries(root: Path) -> Path:
    build_dir = root / "build"
    if not (build_dir / "lume").is_file() or not (build_dir / "lume-gui").is_file():
        subprocess.run(
            ["cmake", "-S", str(root), "-B", str(build_dir), "-DCMAKE_BUILD_TYPE=Release"],
            check=True,
        )
        subprocess.run(
            ["cmake", "--build", str(build_dir), f"-j{os.cpu_count() or 4}"],
            check=True,
        )
    return build_dir


def add_dir_to_zip(zf: zipfile.ZipFile, src_dir: Path, prefix: str) -> None:
    for item in sorted(src_dir.rglob("*")):
        if item.is_dir() or "__pycache__" in item.parts or ".build" in item.parts:
            continue
        rel = item.relative_to(src_dir).as_posix()
        zi = zipfile.ZipInfo(f"{prefix}/{rel}")
        zi.compress_type = zipfile.ZIP_DEFLATED
        zi.external_attr = (item.stat().st_mode & 0xFFFF) << 16
        zf.writestr(zi, item.read_bytes())


def copy_core_tree(root: Path, dest: Path) -> None:
    dest.mkdir(parents=True, exist_ok=True)
    for f in ROOT_CORE_FILES:
        shutil.copy2(root / f, dest / f)
    for f in PYTHON_FILES:
        shutil.copy2(root / "python" / f, dest / f)
    for cpp_dir in ("include", "src", "tests"):
        shutil.copytree(root / cpp_dir, dest / cpp_dir, dirs_exist_ok=True)
    shutil.copytree(root / "assets", dest / "assets", dirs_exist_ok=True)
    shutil.copytree(root / "platforms" / "web", dest / "web", dirs_exist_ok=True)
    shutil.copytree(root / "platforms" / "extension", dest / "extension", dirs_exist_ok=True)


def build_linux_tarball(root: Path, build_dir: Path, staging: Path, out_dir: Path) -> Path:
    pkg = staging / "Lume-Linux"
    copy_core_tree(root, pkg)
    bin_dir = pkg / "bin"
    bin_dir.mkdir(parents=True, exist_ok=True)
    for bin_name in ("lume", "lume-gui", "lume-header"):
        src_bin = build_dir / bin_name
        if src_bin.is_file():
            dst_bin = bin_dir / bin_name
            shutil.copy2(src_bin, dst_bin)
            dst_bin.chmod(dst_bin.stat().st_mode | stat.S_IXUSR | stat.S_IXGRP | stat.S_IXOTH)
    shutil.copytree(root / "platforms" / "desktop" / "linux", pkg / "desktop" / "linux", dirs_exist_ok=True)
    for exe in (pkg / "lume.py", pkg / "lume_gui.py", pkg / "desktop" / "linux" / "install-desktop-shortcut.sh"):
        exe.chmod(exe.stat().st_mode | stat.S_IXUSR | stat.S_IXGRP | stat.S_IXOTH)
    archive = out_dir / f"lume-v{VERSION}-linux-x86_64.tar.gz"
    with tarfile.open(archive, "w:gz") as tf:
        tf.add(pkg, arcname="Lume")
    return archive


def build_ubuntu_deb(root: Path, out_dir: Path) -> Path | None:
    if not shutil.which("dpkg-deb"):
        return None
    arch = subprocess.check_output(["dpkg", "--print-architecture"], text=True).strip() or "amd64"
    subprocess.run(
        ["bash", str(root / "platforms" / "desktop" / "linux" / "build-deb.sh"), str(out_dir)],
        check=True,
    )
    return out_dir / f"lume_{VERSION}_{arch}.deb"


def build_windows_zip(root: Path, staging: Path, out_dir: Path) -> Path:
    pkg = staging / "Lume-Windows"
    copy_core_tree(root, pkg)
    for win_file in ("Launch Lume.bat", "LumeDesktop.ps1", "install-windows-shortcut.ps1"):
        shutil.copy2(root / "platforms" / "desktop" / "windows" / win_file, pkg / win_file)
    archive = out_dir / f"lume-v{VERSION}-windows-x64.zip"
    with zipfile.ZipFile(archive, "w", compression=zipfile.ZIP_DEFLATED, compresslevel=9) as zf:
        add_dir_to_zip(zf, pkg, "Lume-Windows")
    return archive


def build_macos_zip(root: Path, staging: Path, out_dir: Path) -> Path:
    pkg = staging / "Lume-macOS"
    app = pkg / "Lume.app"
    macos_dir = app / "Contents" / "MacOS"
    res_dir = app / "Contents" / "Resources"
    app_payload = res_dir / "app"
    macos_dir.mkdir(parents=True, exist_ok=True)
    app_payload.mkdir(parents=True, exist_ok=True)

    shutil.copy2(root / "platforms" / "desktop" / "macos" / "Info.plist", app / "Contents" / "Info.plist")
    launcher = macos_dir / "Lume"
    shutil.copy2(root / "platforms" / "desktop" / "macos" / "launch_macos.sh", launcher)
    launcher.chmod(launcher.stat().st_mode | stat.S_IXUSR | stat.S_IXGRP | stat.S_IXOTH)
    shutil.copy2(root / "assets" / "lume-icon.png", res_dir / "lume-icon.png")
    copy_core_tree(root, app_payload)
    shutil.copy2(root / "README.md", pkg / "README.md")

    archive = out_dir / f"lume-v{VERSION}-macos.zip"
    with zipfile.ZipFile(archive, "w", compression=zipfile.ZIP_DEFLATED, compresslevel=9) as zf:
        add_dir_to_zip(zf, pkg, "Lume-macOS")
    return archive


def build_ios_xcode_zip(root: Path, staging: Path, out_dir: Path) -> Path:
    pkg = staging / "Lume-iOS-Xcode"
    shutil.copytree(
        root / "platforms" / "apple",
        pkg / "apple",
        ignore=shutil.ignore_patterns(".build", "*.xcuserdata", "DerivedData"),
    )
    shutil.copytree(root / "platforms" / "web", pkg / "web")
    shutil.copy2(root / "README.md", pkg / "README.md")
    shutil.copy2(root / "LICENSE", pkg / "LICENSE")
    archive = out_dir / f"lume-v{VERSION}-ios-xcode.zip"
    with zipfile.ZipFile(archive, "w", compression=zipfile.ZIP_DEFLATED, compresslevel=9) as zf:
        add_dir_to_zip(zf, pkg, "Lume-iOS")
    return archive


def build_android_apk(root: Path, out_dir: Path) -> Path | None:
    apk_script = root / "platforms" / "android" / "build_apk.sh"
    res = subprocess.run(["bash", str(apk_script), str(out_dir)], capture_output=True, text=True)
    if res.returncode != 0:
        print(f"Android APK build skipped/failed: {res.stderr.strip()}", file=sys.stderr)
        return None
    return out_dir / f"Lume-v{VERSION}-android.apk"


def main() -> int:
    root = repo_root()
    out_dir = Path(sys.argv[1]) if len(sys.argv) > 1 else (root / "dist")
    out_dir.mkdir(parents=True, exist_ok=True)
    for stale in out_dir.glob("*"):
        if stale.is_file():
            stale.unlink()

    build_dir = ensure_cpp_binaries(root)

    artifacts: list[Path] = []
    with tempfile.TemporaryDirectory(prefix="lume-pkg-") as tmp:
        staging = Path(tmp)
        deb = build_ubuntu_deb(root, out_dir)
        if deb and deb.is_file():
            artifacts.append(deb)
        artifacts.append(build_linux_tarball(root, build_dir, staging, out_dir))
        artifacts.append(build_windows_zip(root, staging, out_dir))
        artifacts.append(build_macos_zip(root, staging, out_dir))
        apk = build_android_apk(root, out_dir)
        if apk and apk.is_file():
            artifacts.append(apk)
        artifacts.append(build_ios_xcode_zip(root, staging, out_dir))

    sums_lines = []
    for art in artifacts:
        digest = sha256_file(art)
        kb = art.stat().st_size / 1024.0
        sums_lines.append(f"{digest}  {art.name}")
        print(f"Built {art.name:<36} ({kb:8.1f} KB)  SHA-256={digest}")

    sums_file = out_dir / "SHA256SUMS.txt"
    sums_file.write_text("\n".join(sums_lines) + "\n", encoding="utf-8")
    print(f"Wrote {sums_file}")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
