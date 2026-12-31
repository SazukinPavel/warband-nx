#!/usr/bin/env python3
"""Full end-to-end REAL Chromium UI test on ~/warband_linux + mock Workshop 48700/:
  1. Select real ~/warband_linux (3,915 files, TexturesHD included)
  2. Select Workshop container 48700/ (2 valid mods + Native + invalid subfolder)
  3. Click "Build for Switch" and verify live [mm:ss] timer + "emitting X/" lift progress
  4. Verify "Ready files" panel (#build-outputs-panel) appears with all direct buttons
  5. Verify clicking "Build for Switch" again triggers confirm() and dismissing preserves build
  6. Click real "Download Build Pack (ZIP)" and verify ZIP CRC + contents via Python zipfile
  7. Verify direct downloads (#out-dl-nro, #out-dl-dataz, #out-dl-shaders, #out-dl-modpack-0)
  8. Save warband_dk.nro to /tmp/full_ui_warband_dk.nro for ELF/TLS/SHA verification
"""
import os
import sys
import tempfile
import time
import zipfile
from playwright.sync_api import sync_playwright

URL = sys.argv[1] if len(sys.argv) > 1 else "http://127.0.0.1:8080/"
GAME = os.environ.get("WARBAND_DIR", "")
OUT_ZIP = "/tmp/full_ui_build.zip"
OUT_NRO = "/tmp/full_ui_warband_dk.nro"


def main():
    t0 = time.time()
    errs = []
    seen_labels = []
    saw_timer = False
    saw_emit_prog = False
    saw_confirm = False

    with tempfile.TemporaryDirectory() as td:
        ws = os.path.join(td, "48700")
        for rel in (
            "ModAlpha/module.ini",
            "ModAlpha/Data/test.txt",
            "ModBeta/module.ini",
            "ModBeta/Textures/t.txt",
            "Native/module.ini",
            "JunkDir/readme.txt",
        ):
            p = os.path.join(ws, rel)
            os.makedirs(os.path.dirname(p), exist_ok=True)
            with open(p, "wb") as f:
                f.write(b"module_name = test\n" * 64)

        with sync_playwright() as p:
            browser = p.chromium.launch(headless=True)
            ctx = browser.new_context(accept_downloads=True)
            page = ctx.new_page()
            page.on("pageerror", lambda e: errs.append(f"PAGEERROR: {e}"))
            page.on("console", lambda m: errs.append(f"CONSOLE: {m.text}") if m.type == "error" else None)

            def on_dialog(d):
                nonlocal saw_confirm
                saw_confirm = True
                print(f"DIALOG ({d.type}): {d.message}", flush=True)
                d.dismiss()

            page.on("dialog", on_dialog)
            page.goto(URL, wait_until="networkidle")
            print(f"[{time.time()-t0:.0f}s] Loaded {URL}", flush=True)

            page.set_input_files("#game-dir-input", GAME)
            page.wait_for_function("document.querySelector('#global-badge')?.innerText.includes('Verified: Linux 1.174')", timeout=60000)
            print(f"[{time.time()-t0:.0f}s] Game folder verified (8/8 OK)", flush=True)

            page.set_input_files("#mod-dir-input", ws)
            page.wait_for_function("document.querySelector('#detected-mods-status')?.innerText.includes('Added 2')", timeout=30000)
            print(f"[{time.time()-t0:.0f}s] Workshop 48700/ added: {page.locator('#detected-mods-status').inner_text()}", flush=True)

            page.click("#build-all-btn")
            print(f"[{time.time()-t0:.0f}s] Clicked Build for Switch — polling progress...", flush=True)

            last = ""
            while True:
                status_txt = page.locator("#wasm-status").inner_text().strip()
                prog_txt = page.locator("#wasm-progress-label").inner_text().strip()
                if prog_txt and prog_txt != last:
                    last = prog_txt
                    seen_labels.append(prog_txt)
                    if prog_txt.startswith("[") and ":" in prog_txt[:8]:
                        saw_timer = True
                    if "emitting " in prog_txt:
                        saw_emit_prog = True
                    if any(k in prog_txt for k in ("Step 1/3", "Step 2/3", "analysis done", "emitting 500", "emitting 5000", "emitting 10000", "emitting 15000", "wrote ", "Compiled 1/", "Compiled 50/", "Compiled 100/", "Compiled 153/", "Linking", "Packaging", "Packing mod")):
                        print(f"[{time.time()-t0:.0f}s] {prog_txt}", flush=True)
                if "Done! Ready for your Switch SD card." in status_txt:
                    print(f"[{time.time()-t0:.0f}s] BUILD DONE: {status_txt}", flush=True)
                    break
                if "Build failed:" in status_txt or "cancelled" in status_txt.lower():
                    raise RuntimeError(f"Build aborted: {status_txt}")
                if time.time() - t0 > 3600:
                    raise TimeoutError("Full UI build exceeded 60 min")
                time.sleep(2)

            assert saw_timer, "Expected live [mm:ss] elapsed timer during build!"
            assert saw_emit_prog, f"Expected live emitting X/N progress during lift! Seen sample: {seen_labels[:20]}"

            # Check Ready files panel
            page.wait_for_selector("#build-outputs-panel:not([hidden])", timeout=10000)
            panel_txt = page.locator("#build-outputs-panel").inner_text()
            for needle in ("warband_dk.nro", "dataz.pack", "Shaders ZIP", "ModAlpha/mod.pack", "ModBeta/mod.pack"):
                assert needle in panel_txt, f"Missing {needle} in #build-outputs-panel: {panel_txt}"
            print(f"[{time.time()-t0:.0f}s] #build-outputs-panel OK", flush=True)

            # Verify accidental rebuild guard
            page.click("#build-all-btn")
            time.sleep(0.5)
            assert saw_confirm, "Expected confirm() dialog on accidental rebuild click!"
            assert "Done! Ready for your Switch SD card." in page.locator("#wasm-status").inner_text()
            print(f"[{time.time()-t0:.0f}s] Accidental rebuild confirm() guard OK", flush=True)

            # Click REAL "Download Build Pack (ZIP)"
            with page.expect_download(timeout=180000) as dl_info:
                page.click("#download-all-btn")
            dl = dl_info.value
            dl.save_as(OUT_ZIP)
            zsz = os.path.getsize(OUT_ZIP)
            print(f"[{time.time()-t0:.0f}s] Downloaded {dl.suggested_filename}: {zsz} B", flush=True)

            with zipfile.ZipFile(OUT_ZIP, "r") as zf:
                bad = zf.testzip()
                assert bad is None, f"ZIP CRC failed on {bad}!"
                names = set(zf.namelist())
                for req in (
                    "switch/warband_dk.nro",
                    "switch/warband/dksh.pack",
                    "switch/warband/dkshaders/programs.bin",
                    "switch/warband/dataz.pack",
                    "switch/warband/Modules/ModAlpha/mod.pack",
                    "switch/warband/Modules/ModBeta/mod.pack",
                ):
                    assert req in names, f"Missing {req} in ZIP! Got: {sorted(names)[:20]}"
                nro_bytes = zf.read("switch/warband_dk.nro")
                assert nro_bytes[16:20] == b"NRO0", "Bad NRO0 magic!"
                open(OUT_NRO, "wb").write(nro_bytes)
                print(f"[{time.time()-t0:.0f}s] ZIP CRC OK, {len(names)} entries, NRO={len(nro_bytes)} B", flush=True)

            # Verify direct per-file download buttons
            for btn_id in ("#out-dl-nro", "#out-dl-dataz", "#out-dl-shaders", "#out-dl-modpack-0"):
                with page.expect_download(timeout=60000) as dl_i:
                    page.click(btn_id)
                print(f"[{time.time()-t0:.0f}s] Direct {btn_id} -> {dl_i.value.suggested_filename}", flush=True)

            browser.close()

    assert not errs, f"Browser errors: {errs}"
    print(f"PASS: FULL REAL CHROMIUM UI E2E PASSED IN {time.time()-t0:.1f}s (0 errors)!", flush=True)


if __name__ == "__main__":
    main()
