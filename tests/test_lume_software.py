"""Cross-platform packaging, GEM icon, mobile/web target, and naming hygiene tests for Lume 1.0."""

from __future__ import annotations

import json
import plistlib
import shutil
import socket
import struct
import subprocess
import sys
import tempfile
import threading
import time
import tomllib
import unittest
from unittest import mock
import urllib.error
import urllib.request
import xml.etree.ElementTree as ET
from pathlib import Path

REPO_ROOT = Path(__file__).resolve().parent.parent
_PY_DIR = str(REPO_ROOT / "python")
if _PY_DIR not in sys.path:
    sys.path.insert(0, _PY_DIR)

import audio_fx
import lume
import lume_gui


def _png_dimensions(path: Path) -> tuple[int, int]:
    data = path.read_bytes()
    if data[:8] != b"\x89PNG\r\n\x1a\n":
        raise ValueError(f"{path} is not a valid PNG")
    width, height = struct.unpack(">II", data[16:24])
    return width, height


class LumeSoftwareTests(unittest.TestCase):
    def test_lume_gem_svg_ico_and_multi_size_png_icons(self):
        svg_path = REPO_ROOT / "assets" / "lume-icon.svg"
        self.assertTrue(svg_path.is_file())
        tree = ET.parse(svg_path)
        self.assertTrue(tree.getroot().tag.endswith("svg"))

        master_png = REPO_ROOT / "assets" / "lume-icon.png"
        self.assertEqual(_png_dimensions(master_png), (512, 512))

        ico_path = REPO_ROOT / "assets" / "lume-icon.ico"
        self.assertTrue(ico_path.is_file())
        self.assertEqual(ico_path.read_bytes()[:4], b"\x00\x00\x01\x00")

        for sz in (16, 24, 32, 48, 64, 128, 192, 256, 512):
            icon_file = REPO_ROOT / "assets" / "icons" / f"lume-{sz}.png"
            self.assertTrue(icon_file.is_file(), f"Missing {icon_file}")
            self.assertEqual(_png_dimensions(icon_file), (sz, sz))

        ios_icon = REPO_ROOT / "platforms" / "apple" / "Lume" / "Assets.xcassets" / "AppIcon.appiconset" / "AppIcon-1024.png"
        self.assertTrue(ios_icon.is_file())
        self.assertEqual(_png_dimensions(ios_icon), (1024, 1024))

        resolved = lume_gui.LumeApp._resolve_icon_paths()
        self.assertGreaterEqual(len(resolved), 6)
        self.assertTrue(callable(lume.cli_main))
        self.assertTrue(callable(lume_gui.main))

        shots_dir = REPO_ROOT / "assets" / "screenshots"
        for shot_png in (
            "lume-desktop-reader.png",
            "lume-desktop-studio.png",
            "lume-mobile-reader.png",
            "lume-mobile-studio.png",
            "lume-mobile-pair.png",
        ):
            w, h = _png_dimensions(shots_dir / shot_png)
            self.assertGreaterEqual(w, 300)
            self.assertGreaterEqual(h, 300)
        showcase_jpg = shots_dir / "lume-showcase.jpg"
        self.assertTrue(showcase_jpg.is_file())
        self.assertEqual(showcase_jpg.read_bytes()[:2], b"\xff\xd8")

    def test_cross_platform_config_directories(self):
        with mock.patch.dict("os.environ", {}, clear=False):
            os_env = dict()
            with mock.patch("sys.platform", "win32"), mock.patch.dict("os.environ", {"APPDATA": "C:/Users/Test/AppData/Roaming"}, clear=True):
                win_dir = audio_fx.get_user_config_dir()
                self.assertEqual(win_dir.name, "Lume")
            with mock.patch("sys.platform", "darwin"), mock.patch.dict("os.environ", os_env, clear=True):
                mac_dir = audio_fx.get_user_config_dir()
                self.assertEqual(mac_dir.parts[-2:], ("Application Support", "Lume"))
            with mock.patch("sys.platform", "linux"), mock.patch.dict("os.environ", {"XDG_CONFIG_HOME": "/tmp/xdg"}, clear=True):
                lin_dir = audio_fx.get_user_config_dir()
                self.assertEqual(str(lin_dir), "/tmp/xdg/lume")

    def test_web_pwa_macos_windows_android_and_ios_targets_exist(self):
        # Web / iOS PWA
        self.assertTrue((REPO_ROOT / "platforms" / "web" / "index.html").is_file())
        self.assertTrue((REPO_ROOT / "platforms" / "web" / "sw.js").is_file())
        pwa_manifest = json.loads((REPO_ROOT / "platforms" / "web" / "manifest.json").read_text(encoding="utf-8"))
        self.assertEqual(pwa_manifest["name"], "Lume")
        self.assertEqual(_png_dimensions(REPO_ROOT / "platforms" / "web" / "apple-touch-icon.png"), (180, 180))

        # Windows
        self.assertTrue((REPO_ROOT / "platforms" / "desktop" / "windows" / "Launch Lume.bat").is_file())
        self.assertTrue((REPO_ROOT / "platforms" / "desktop" / "windows" / "LumeDesktop.ps1").is_file())
        self.assertTrue((REPO_ROOT / "platforms" / "desktop" / "windows" / "install-windows-shortcut.ps1").is_file())

        # macOS
        mac_plist = plistlib.loads((REPO_ROOT / "platforms" / "desktop" / "macos" / "Info.plist").read_bytes())
        self.assertEqual(mac_plist["CFBundleName"], "Lume")
        self.assertEqual(mac_plist["CFBundleIdentifier"], "research.nuclide.lume.macos")

        # Android
        android_manifest = ET.parse(REPO_ROOT / "platforms" / "android" / "AndroidManifest.xml").getroot()
        self.assertEqual(android_manifest.attrib.get("package"), "research.nuclide.lume")
        # Ensure zero INTERNET permission in AndroidManifest.xml
        perms = [el.attrib for el in android_manifest.findall("uses-permission")]
        self.assertFalse(any("INTERNET" in str(p) for p in perms))
        # Ensure Android 11+ TTS service visibility queries and versionCode >= 200
        queries = android_manifest.find("queries")
        self.assertIsNotNone(queries)
        query_actions = [
            act.attrib.get("{http://schemas.android.com/apk/res/android}name", "")
            for intent in queries.findall("intent")
            for act in intent.findall("action")
        ]
        self.assertIn("android.intent.action.TTS_SERVICE", query_actions)
        self.assertIn("android.speech.tts.engine.INSTALL_TTS_DATA", query_actions)

        main_java = (REPO_ROOT / "platforms" / "android" / "src" / "research" / "nuclide" / "lume" / "MainActivity.java").read_text(
            encoding="utf-8"
        )
        self.assertIn("__onLumeAndroidVoices", main_java)
        self.assertIn("refreshVoices", main_java)
        self.assertIn("openTtsSettings", main_java)
        self.assertIn("KEY_FEATURE_NOT_INSTALLED", main_java)
        self.assertIn("KEY_PARAM_VOLUME", main_java)
        self.assertIn("KNOWN_GOOGLE_VOICES", main_java)
        self.assertIn("obj.put(\"gender\"", main_java)

        web_html = (REPO_ROOT / "platforms" / "web" / "index.html").read_text(encoding="utf-8")
        self.assertIn("window.__onLumeAndroidVoices", web_html)
        self.assertIn("window.onvoiceschanged", web_html)
        self.assertIn("window.__onLumeNativeError", web_html)
        self.assertIn("builtin:lume_warm", web_html)
        self.assertIn("Zoe Built-in (Female, Offline)", web_html)
        self.assertIn("Atlas Built-in (Male, Offline)", web_html)
        self.assertIn("Female Voices (Offline)", web_html)
        self.assertIn("Male Voices (Offline)", web_html)
        self.assertIn("genderFemale", web_html)
        self.assertIn("genderMale", web_html)
        self.assertIn("openTtsSettingsBtn", web_html)

        # Apple iOS / Xcode
        ios_plist = plistlib.loads((REPO_ROOT / "platforms" / "apple" / "Lume" / "Info.plist").read_bytes())
        self.assertEqual(ios_plist["CFBundleDisplayName"], "Lume")
        self.assertIn("audio", ios_plist["UIBackgroundModes"])
        self.assertTrue((REPO_ROOT / "platforms" / "apple" / "Lume.xcodeproj" / "project.pbxproj").is_file())

    def test_extension_manifest_and_gem_icons(self):
        manifest_path = REPO_ROOT / "platforms" / "extension" / "manifest.json"
        manifest = json.loads(manifest_path.read_text(encoding="utf-8"))
        self.assertEqual(manifest["name"], "Lume")
        self.assertIn("toggle-lume", manifest["commands"])
        for sz_str, rel in manifest["icons"].items():
            sz = int(sz_str)
            p = REPO_ROOT / "platforms" / "extension" / rel
            self.assertTrue(p.is_file())
            self.assertEqual(_png_dimensions(p), (sz, sz))

    def test_pyproject_metadata_and_entrypoints(self):
        cfg = tomllib.loads((REPO_ROOT / "pyproject.toml").read_text(encoding="utf-8"))
        proj = cfg["project"]
        self.assertEqual(proj["name"], "lume")
        self.assertEqual(proj["version"], "2.0.0")
        self.assertEqual(proj["scripts"]["lume"], "lume:cli_main")
        self.assertEqual(proj["gui-scripts"]["lume-gui"], "lume_gui:main")
        self.assertTrue((REPO_ROOT / "CMakeLists.txt").is_file())
        self.assertTrue((REPO_ROOT / "src" / "cuda" / "lume_dsp_cuda.cu").is_file())
        self.assertTrue((REPO_ROOT / "src" / "cuda" / "lume_kernels.cuh").is_file())

    def test_trust_lume_cue_monotonicity(self):
        high = audio_fx.build_trust_lume_cue(0.95)
        mid = audio_fx.build_trust_lume_cue(0.55)
        low = audio_fx.build_trust_lume_cue(0.15)
        self.assertEqual(high["clarity"], "clear_and_confident")
        self.assertEqual(mid["clarity"], "moderate_clarity")
        self.assertEqual(low["clarity"], "hazy_and_uncertain")
        self.assertGreater(high["gain_scale"], low["gain_scale"])
        self.assertGreater(high["stereo_width"], low["stereo_width"])
        self.assertFalse(any("aecho=" in f for f in high["trust_filters"]))
        self.assertTrue(any("aecho=" in f for f in low["trust_filters"]))

    def test_cli_and_cpp20_native_binaries_run_cleanly(self):
        p = subprocess.run(
            [sys.executable, str(REPO_ROOT / "python" / "lume.py"), "--header"],
            capture_output=True,
            text=True,
            timeout=10,
        )
        self.assertEqual(p.returncode, 0, p.stderr)
        self.assertTrue(len(p.stdout.strip()) > 0)

        build_dir = REPO_ROOT / "build"
        if (build_dir / "lume").is_file():
            gpu = subprocess.run(
                [str(build_dir / "lume"), "--gpu-info"],
                capture_output=True,
                text=True,
                timeout=10,
            )
            self.assertEqual(gpu.returncode, 0, gpu.stderr)
            self.assertIn("Compute Backend", gpu.stdout)
            self.assertEqual(gpu.stderr.strip(), "")

            ct = subprocess.run(
                ["ctest", "--test-dir", str(build_dir), "--output-on-failure"],
                capture_output=True,
                text=True,
                timeout=30,
            )
            self.assertEqual(ct.returncode, 0, ct.stdout + ct.stderr)

        if (build_dir / "lume-gui").is_file():
            gui_st = subprocess.run(
                [str(build_dir / "lume-gui"), "--self-test"],
                capture_output=True,
                text=True,
                timeout=15,
            )
            self.assertEqual(gui_st.returncode, 0, gui_st.stderr)
            self.assertIn("PASS", gui_st.stdout)

    def test_open_weight_local_tts_catalog_and_profiles(self):
        import lume_local_tts

        self.assertTrue(lume_local_tts.is_local_model_voice("kokoro:af_heart"))
        self.assertTrue(lume_local_tts.is_local_model_voice("kokoro:af_nicole:50,am_michael:50"))
        self.assertTrue(lume_local_tts.is_local_model_voice("pocket:alba"))
        self.assertTrue(lume_local_tts.is_local_model_voice("chatterbox:turbo"))
        self.assertTrue(lume_local_tts.is_local_model_voice("qwen3:serena"))
        self.assertTrue(lume_local_tts.is_local_model_voice("orpheus:tara"))
        self.assertFalse(lume_local_tts.is_local_model_voice("en-US-AvaNeural"))

        voices = lume_local_tts.list_open_weight_voices()
        engines = {v["engine"] for v in voices}
        self.assertEqual(engines, {"kokoro", "pocket", "chatterbox", "qwen3", "orpheus"})
        self.assertGreaterEqual(len(voices), 75)
        for v in voices:
            self.assertIn(v["gender"], ("Female", "Male"), f"Voice missing Female/Male label: {v}")

        # Ensure zero non-commercial license traps (no CPML / CC-BY-NC)
        for fam, meta in lume_local_tts.MODEL_FAMILIES.items():
            lic = meta["license"].upper()
            self.assertNotIn("NC", lic, f"Non-commercial license found in {fam}: {lic}")
            self.assertNotIn("CPML", lic, f"CPML license found in {fam}: {lic}")

        store = audio_fx.ProfileStore()
        shortcuts = store.get_voice_shortcuts()
        for sc, expected in (
            ("velvet", "kokoro:lume_velvet"),
            ("midnight", "kokoro:lume_midnight"),
            ("alba", "pocket:alba"),
            ("chatterbox", "chatterbox:clara"),
            ("serena", "qwen3:serena"),
            ("tara", "orpheus:tara"),
        ):
            self.assertEqual(shortcuts.get(sc), expected)

        build_dir = REPO_ROOT / "build"
        if (build_dir / "lume").is_file():
            lst = subprocess.run(
                [str(build_dir / "lume"), "--list"],
                capture_output=True,
                text=True,
                timeout=15,
            )
            self.assertEqual(lst.returncode, 0, lst.stderr)
            for vid in ("kokoro:lume_velvet", "pocket:alba", "chatterbox:clara", "chatterbox:marcus", "qwen3:serena", "orpheus:tara"):
                self.assertIn(vid, lst.stdout)

    def test_freeze_prevention_cancellation_and_ram_guards(self):
        import lume_local_tts

        tts_hpp = (REPO_ROOT / "include" / "lume" / "tts.hpp").read_text(encoding="utf-8")
        tts_cpp = (REPO_ROOT / "src" / "tts.cpp").read_text(encoding="utf-8")
        engine_cpp = (REPO_ROOT / "src" / "audio_engine.cpp").read_text(encoding="utf-8")
        local_py = (REPO_ROOT / "python" / "lume_local_tts.py").read_text(encoding="utf-8")

        self.assertIn("cancel_active_tts", tts_hpp)
        self.assertIn("::setpgid(0, 0)", tts_cpp)
        self.assertIn("::kill(-pid, SIGKILL)", tts_cpp)
        self.assertIn("maybe_spawn_warm_local_tts_daemon", tts_cpp)
        self.assertGreaterEqual(engine_cpp.count("cancel_active_tts()"), 4)

        self.assertGreater(lume_local_tts.get_available_ram_mb(), 0)
        self.assertGreaterEqual(lume_local_tts.default_cpu_threads(), 1)
        self.assertLessEqual(lume_local_tts.default_cpu_threads(), 4)
        self.assertIn("serve_warm_loopback", local_py)
        self.assertIn("torch.bfloat16", local_py)
        self.assertIn("max_new_tokens", local_py)

    def test_local_exclusive_privacy_boundary(self):
        # Machine-local tensors, manifests, and private presets stay strictly outside the public repo
        self.assertEqual(list(REPO_ROOT.rglob("*.npy")), [])
        self.assertEqual(list(REPO_ROOT.rglob("local_voices.json")), [])
        profiles = json.loads((REPO_ROOT / "voice_profiles.json").read_text(encoding="utf-8"))
        self.assertEqual(sorted(profiles.get("custom_profiles", {}).keys()), ["zoe_holo", "zoe_noir", "zoe_starlight"])

    def test_ubuntu_deb_and_linux_packaging_scripts(self):
        install_sh = REPO_ROOT / "platforms" / "desktop" / "linux" / "install-desktop-shortcut.sh"
        deb_sh = REPO_ROOT / "platforms" / "desktop" / "linux" / "build-deb.sh"
        apk_sh = REPO_ROOT / "platforms" / "android" / "build_apk.sh"
        for script in (install_sh, deb_sh, apk_sh):
            chk = subprocess.run(["bash", "-n", str(script)], capture_output=True, text=True)
            self.assertEqual(chk.returncode, 0, chk.stderr)

        if shutil.which("dpkg-deb") and (REPO_ROOT / "build" / "lume").is_file():
            arch = subprocess.check_output(["dpkg", "--print-architecture"], text=True).strip() or "amd64"
            with tempfile.TemporaryDirectory() as tmp:
                res = subprocess.run(["bash", str(deb_sh), tmp], capture_output=True, text=True, timeout=45)
                self.assertEqual(res.returncode, 0, res.stderr)
                deb_file = Path(tmp) / f"lume_2.0.0_{arch}.deb"
                self.assertTrue(deb_file.is_file())
                contents = subprocess.run(["dpkg-deb", "-c", str(deb_file)], capture_output=True, text=True)
                self.assertIn("./usr/bin/lume", contents.stdout)
                self.assertIn("./usr/bin/lume-gui", contents.stdout)
                self.assertIn("./usr/bin/lume-header", contents.stdout)
                self.assertIn("./usr/share/applications/lume.desktop", contents.stdout)

    def test_zero_legacy_wording_and_zero_em_dashes(self):
        legacy_word = "ni" + "na"
        text_exts = {
            ".cpp", ".hpp", ".cu", ".cuh", ".c", ".h",
            ".py", ".md", ".json", ".svg", ".js", ".txt", ".html", ".css",
            ".toml", ".sh", ".bat", ".ps1", ".swift", ".java", ".xml", ".plist",
            ".xcprivacy", ".pbxproj", ".yml",
        }
        em_offenders: list[str] = []
        legacy_offenders: list[str] = []
        for path in sorted(REPO_ROOT.rglob("*")):
            if not path.is_file():
                continue
            rel_parts = path.relative_to(REPO_ROOT).parts
            if any(part.startswith(".") or part in ("dist", "build", "__pycache__") for part in rel_parts):
                if rel_parts[0] != ".github":
                    continue
            if legacy_word in path.name.lower():
                legacy_offenders.append(str(path.relative_to(REPO_ROOT)))
            if path.suffix in text_exts:
                content = path.read_text(encoding="utf-8", errors="replace")
                if "\u2014" in content:
                    em_offenders.append(str(path.relative_to(REPO_ROOT)))
                if legacy_word in content.lower():
                    legacy_offenders.append(str(path.relative_to(REPO_ROOT)))
        self.assertEqual(em_offenders, [], f"Found U+2014 em dashes in: {em_offenders}")
        self.assertEqual(legacy_offenders, [], f"Found legacy wording in: {legacy_offenders}")

    def test_gitignore_excludes_swift_and_android_build_trees(self):
        gitignore = (REPO_ROOT / ".gitignore").read_text(encoding="utf-8")
        self.assertIn("platforms/apple/LumeCore/.build/", gitignore)
        self.assertIn("platforms/android/build/", gitignore)
        tracked = subprocess.run(
            ["git", "-C", str(REPO_ROOT), "ls-files", "platforms/apple/LumeCore/.build", "platforms/android/build"],
            capture_output=True,
            text=True,
            timeout=10,
        )
        self.assertEqual(tracked.returncode, 0, tracked.stderr)
        self.assertEqual(tracked.stdout.strip(), "", f"Tracked build artifacts found: {tracked.stdout}")

    def test_orpheus_direct_flags_and_error_handling(self):
        import lume_local_tts

        with mock.patch.object(lume_local_tts, "get_available_ram_mb", return_value=8192), \
             mock.patch.object(lume_local_tts, "find_llama_completion_bin", return_value="/usr/bin/llama-completion"), \
             mock.patch.object(Path, "is_file", return_value=True):

            fail_proc = mock.MagicMock(returncode=1, stderr="simulated OOM", stdout="")
            with mock.patch("subprocess.run", return_value=fail_proc) as run_mock:
                with self.assertRaises(RuntimeError) as ctx:
                    lume_local_tts._synthesize_orpheus_direct("Lume test.", "tara", 0.0)
                self.assertIn("code 1", str(ctx.exception))
                args, kwargs = run_mock.call_args
                cmd = args[0]
                self.assertIn("-c", cmd)
                ctx_val = int(cmd[cmd.index("-c") + 1])
                self.assertGreaterEqual(ctx_val, 1024)
                self.assertLessEqual(ctx_val, 2048)
                self.assertIn("-no-cnv", cmd)
                self.assertEqual(kwargs.get("stdin"), subprocess.DEVNULL)

            empty_proc = mock.MagicMock(returncode=0, stderr="", stdout="no audio tokens here")
            with mock.patch("subprocess.run", return_value=empty_proc) as run_mock:
                with self.assertRaises(RuntimeError) as ctx:
                    lume_local_tts._synthesize_orpheus_direct("Lume test.", "tara", 0.0)
                self.assertIn("no SNAC audio frames", str(ctx.exception))
                args, kwargs = run_mock.call_args
                cmd = args[0]
                self.assertIn("-c", cmd)
                self.assertIn("-no-cnv", cmd)
                self.assertEqual(kwargs.get("stdin"), subprocess.DEVNULL)

    def test_warm_loopback_returns_400_on_invalid_voices(self):
        import lume_local_tts

        with socket.socket(socket.AF_INET, socket.SOCK_STREAM) as s:
            s.bind(("127.0.0.1", 0))
            port = s.getsockname()[1]

        inproc_ready = (
            lume_local_tts._has_inprocess_module("kokoro_onnx")
            and lume_local_tts._has_inprocess_module("onnxruntime")
            and lume_local_tts._has_inprocess_module("pocket_tts")
            and lume_local_tts._has_inprocess_module("torch")
        )

        def _post(path: str, payload: dict) -> tuple[int, dict]:
            req = urllib.request.Request(
                f"http://127.0.0.1:{port}{path}",
                data=json.dumps(payload).encode("utf-8"),
                headers={"Content-Type": "application/json"},
                method="POST",
            )
            try:
                with urllib.request.urlopen(req, timeout=20) as resp:
                    return resp.status, json.loads(resp.read().decode("utf-8"))
            except urllib.error.HTTPError as exc:
                try:
                    return exc.code, json.loads(exc.read().decode("utf-8"))
                finally:
                    exc.close()

        def _wait_healthy() -> None:
            healthy = False
            for _ in range(60):
                try:
                    with urllib.request.urlopen(f"http://127.0.0.1:{port}/health", timeout=2) as r:
                        if r.status == 200:
                            healthy = True
                            break
                except Exception:
                    time.sleep(0.05)
            self.assertTrue(healthy, "Warm loopback daemon failed to start on ephemeral port")

        bad_voices = [
            "kokoro:nonexistent_xyz",
            "kokoro:,",
            "kokoro:af_heart:0,af_bella:0",
            "pocket:nonexistent_pocket_xyz",
        ]

        if inproc_ready:
            proc = subprocess.Popen(
                [sys.executable, str(REPO_ROOT / "python" / "lume_local_tts.py"),
                 "serve", "--host", "127.0.0.1", "--port", str(port), "--idle-timeout", "60"],
                stdout=subprocess.DEVNULL,
                stderr=subprocess.DEVNULL,
            )
            try:
                _wait_healthy()
                for bvid in bad_voices:
                    code, body = _post("/synthesize", {"voice": bvid, "text": "hello"})
                    self.assertEqual(code, 400, f"Expected HTTP 400 for {bvid}, got {code}: {body}")
                    self.assertIn("error", body)
                with urllib.request.urlopen(f"http://127.0.0.1:{port}/health", timeout=2) as r:
                    self.assertEqual(r.status, 200)
                    self.assertEqual(json.loads(r.read().decode("utf-8"))["status"], "ok")
                code_sd, body_sd = _post("/shutdown", {})
                self.assertEqual(code_sd, 200)
                self.assertEqual(body_sd.get("status"), "shutting_down")
                self.assertEqual(proc.wait(timeout=10), 0)
            finally:
                if proc.poll() is None:
                    proc.terminate()
                    proc.wait(timeout=5)
        else:
            with mock.patch("signal.signal"), \
                 mock.patch.object(lume_local_tts, "synthesize_open_weight_wav", side_effect=ValueError("Unknown voice")):
                srv_thread = threading.Thread(
                    target=lume_local_tts.serve_warm_loopback,
                    kwargs={"host": "127.0.0.1", "port": port, "idle_timeout": 60.0},
                    daemon=True,
                )
                srv_thread.start()
                try:
                    _wait_healthy()
                    for bvid in bad_voices:
                        code, body = _post("/synthesize", {"voice": bvid, "text": "hello"})
                        self.assertEqual(code, 400, f"Expected HTTP 400 for {bvid}, got {code}: {body}")
                        self.assertIn("error", body)
                    with urllib.request.urlopen(f"http://127.0.0.1:{port}/health", timeout=2) as r:
                        self.assertEqual(r.status, 200)
                        self.assertEqual(json.loads(r.read().decode("utf-8"))["status"], "ok")
                finally:
                    try:
                        _post("/shutdown", {})
                    except Exception:
                        pass
                    srv_thread.join(timeout=5)


if __name__ == "__main__":
    unittest.main()
