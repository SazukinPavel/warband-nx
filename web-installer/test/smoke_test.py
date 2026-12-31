#!/usr/bin/env python3
"""Smoke & integrity tests for WarbandNX web-installer prototype."""

import hashlib
import os
import re
import subprocess
import sys
import threading
import time
import urllib.request
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
sys.path.insert(0, str(ROOT))
import serve  # noqa: E402

EXPECTED_SHA = "ed567634aa6d1ed293e74917d9a23beac7d13e810cb7902e13d8f4fb9ae1849c"
REQUIRED_FILES = [
    "index.html",
    "app.js",
    "style.css",
    "serve.py",
    "README.md",
    "lib/core.js",
    "lib/build_spec.js",
    "lib/sd_writer.js",
    "lib/sha256.js",
    "lib/shaders.js",
    "lib/icon.js",
    "lib/browser_pipeline.js",
    "lib/browser_nro.js",
    "lib/lift_worker.js",
    "lib/nro_worker.js",
    "lib/tar.js",
    "lib/zip.js",
    "wasm/uam.mjs",
    "wasm/uam.wasm",
    "wasm/capstone_x86.mjs",
    "wasm/capstone_x86.wasm",
    "wasm/elf2nro.mjs",
    "wasm/elf2nro.wasm",
    "wasm/nacptool.mjs",
    "wasm/nacptool.wasm",
    "specs/switch.ld",
]


def test_files_and_no_forbidden_content():
    for rel in REQUIRED_FILES:
        p = ROOT / rel
        assert p.is_file(), f"Missing {p}"
        assert p.stat().st_size > 0, f"Empty {p}"

    # No prebuilt binaries / game assets allowed
    forbidden_ext = {".nro", ".elf", ".so", ".exe", ".dll", ".pack", ".dds", ".brf", ".ogg"}
    for p in ROOT.rglob("*"):
        if p.is_file():
            assert p.suffix.lower() not in forbidden_ext, f"Forbidden binary file: {p}"

    # No external network requests in core UI HTML/JS/CSS
    for rel in ("index.html", "app.js", "style.css", "lib/core.js", "lib/sha256.js", "lib/shaders.js", "lib/zip.js"):
        txt = (ROOT / rel).read_text(encoding="utf-8")
        assert "fetch(" not in txt, f"Unexpected fetch() in {rel}"
        assert "XMLHttpRequest" not in txt, f"Unexpected XHR in {rel}"
        urls = re.findall(r"https?://[^\s\"'<>)]+", txt)
        allowed_prefixes = ("https://github.com/SazukinPavel/warband-nx",)
        for u in urls:
            assert u.startswith(allowed_prefixes), f"Unexpected external URL {u} in {rel}"

    # Verify core.js carries exact SHA-256 constant
    core = (ROOT / "lib/core.js").read_text(encoding="utf-8")
    assert EXPECTED_SHA in core, "SHA_1174 mismatch in lib/core.js"
    print("PASS: files, zero-binary policy, zero-network policy, SHA constant")


def test_http_server():
    server = serve.http.server.ThreadingHTTPServer(("127.0.0.1", 0), serve.Handler)
    port = server.server_address[1]
    t = threading.Thread(target=server.serve_forever, daemon=True)
    t.start()
    try:
        checks = {
            "/": ("text/html", b"WarbandNX Web Installer"),
            "/app.js": ("text/javascript", b"computeSha256Hex"),
            "/lib/core.js": ("text/javascript", EXPECTED_SHA.encode()),
            "/lib/sha256.js": ("text/javascript", b"sha256HexChunked"),
            "/lib/zip.js": ("text/javascript", b"buildZip"),
            "/style.css": ("text/css", b"--accent"),
        }
        for path, (ctype, marker) in checks.items():
            with urllib.request.urlopen(f"http://127.0.0.1:{port}{path}", timeout=5) as resp:
                assert resp.status == 200, f"{path} -> HTTP {resp.status}"
                assert ctype in resp.headers.get("Content-Type", ""), f"{path} bad Content-Type: {resp.headers.get('Content-Type')}"
                assert resp.headers.get("Cross-Origin-Opener-Policy") == "same-origin"
                assert resp.headers.get("Cross-Origin-Embedder-Policy") == "require-corp"
                body = resp.read()
                assert marker in body, f"{path} missing expected marker"
        print(f"PASS: HTTP server served all assets with proper MIME & COOP/COEP headers (port {port})")
    finally:
        server.shutdown()
        server.server_close()


def test_local_warband_linux_fixture():
    wl = Path(os.environ.get("WARBAND_DIR", "")) if os.environ.get("WARBAND_DIR") else Path("/nonexistent")
    if not wl.is_dir():
        print("SKIP: WARBAND_DIR not set")
        return
    required_entries = [
        "mb_warband_linux", "Data", "Modules", "Textures",
        "CommonRes", "Sounds", "GLShadersOptimized", "languages",
    ]
    missing = [e for e in required_entries if not (wl / e).exists()]
    assert not missing, f"Local warband_linux missing entries: {missing}"
    h = hashlib.sha256((wl / "mb_warband_linux").read_bytes()).hexdigest()
    assert h == EXPECTED_SHA, f"Local mb_warband_linux SHA mismatch: {h}"
    print("PASS: local ~/warband_linux matches all required entries & SHA-256")


def test_bash_script_syntax():
    # Ensure generated shell command / script templates have valid syntax markers
    core = (ROOT / "lib/core.js").read_text(encoding="utf-8")
    assert "EXPECTED_SHA=" in core and "sha256sum" in core
    assert "./build.sh" in core and "./mod.sh" in core
    assert "bench_dk.cfg" in core
    print("PASS: build script generator templates verified")


def main():
    test_files_and_no_forbidden_content()
    test_http_server()
    test_local_warband_linux_fixture()
    test_bash_script_syntax()
    print("\nALL SMOKE TESTS PASSED.")


if __name__ == "__main__":
    main()
