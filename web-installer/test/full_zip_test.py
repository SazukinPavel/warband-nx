#!/usr/bin/env python3
"""The full-game ZIP of the page, compared file by file with what build.sh lays out for the SD card.

  full_zip_test.py <game> <built> <tmp> [<mod folder> ...]

The compile steps are replaced by finished files from <built> (warband_dk.nro, dksh.pack, programs.bin, dataz.pack, mod.pack);
choosing the folders, packing and saving are the page's own. <tmp> needs room for the ZIP, which stays there as full.zip."""
import fnmatch, hashlib, http.server, os, subprocess, sys, threading, time, zipfile
from playwright.sync_api import sync_playwright

WI = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
GAME, BUILT, TMP, MODS = os.path.abspath(sys.argv[1]), os.path.abspath(sys.argv[2]), os.path.abspath(sys.argv[3]), sys.argv[4:]
os.makedirs(TMP, exist_ok=True)
os.environ["TMPDIR"] = TMP
EXCL = ["*.so*", "*.sh", "installscript.vdf", "steam_appid.txt", "rgl_log.txt", "mbw_config_linux", "controls.txt", "waterdump"]  # build.sh, step 6
GET = 'const get = async (n) => new Uint8Array(await (await fetch("/__built/" + n)).arrayBuffer());\n'
PIPE = GET + """export const compileShadersInBrowser = async () => ({ dkshPack: await get("dksh.pack"), programsBin: await get("programs.bin"), shaderCount: 394, failedCount: 0 });
export const buildDatazInBrowser = async () => ({ datazPack: await get("dataz.pack") });
export const buildModPackInBrowser = async () => ({ modPack: await get("mod.pack") });
export const mergeModShadersOnlyNew = () => null;"""
NRO = GET + 'export const buildWarbandNroInBrowser = async () => ({ nroBytes: await get("warband_dk.nro"), hasIcon: true });'


class S(http.server.SimpleHTTPRequestHandler):
    extensions_map = {**http.server.SimpleHTTPRequestHandler.extensions_map, ".js": "text/javascript", ".mjs": "text/javascript"}
    def log_message(self, *a): pass
    def translate_path(self, p): return BUILT + p[8:] if p.startswith("/__built/") else super().translate_path(p)


def tree(root, dest):
    out = {}
    for d, ds, fs in os.walk(root):
        ds[:] = [x for x in ds if not any(fnmatch.fnmatchcase(x, e) for e in EXCL)]
        for f in fs:
            if not any(fnmatch.fnmatchcase(f, e) for e in EXCL): out[dest + os.path.relpath(f"{d}/{f}", root)] = f"{d}/{f}"
    return out


def sha(h):
    x = hashlib.sha256()
    while c := h.read(1 << 20): x.update(c)
    return x.digest()


def main():
    srv = http.server.ThreadingHTTPServer(("127.0.0.1", 0), lambda *a: S(*a, directory=WI))
    threading.Thread(target=srv.serve_forever, daemon=True).start()
    mem = lambda: sum(int(x) for x in subprocess.run(["ps", "-C", "chrome-headless-shell", "-o", "rss="], capture_output=True, text=True).stdout.split()) >> 10
    with sync_playwright() as p:
        b = p.chromium.launch(downloads_path=TMP)
        g = b.new_page(accept_downloads=True)
        g.set_default_timeout(0)
        errs = []
        g.on("pageerror", lambda e: errs.append(str(e)))
        g.route("**/lib/browser_pipeline.js", lambda r: r.fulfill(body=PIPE, content_type="text/javascript"))
        g.route("**/lib/browser_nro.js", lambda r: r.fulfill(body=NRO, content_type="text/javascript"))
        g.goto(f"http://127.0.0.1:{srv.server_port}/index.html")
        g.set_input_files("#game-dir-input", GAME)
        g.wait_for_selector("#game-status .alert.ok")
        for m in MODS:
            n = g.locator("#mods-list .mod-item").count()
            g.set_input_files("#mod-dir-input", m)
            while g.locator("#mods-list .mod-item").count() == n: g.wait_for_timeout(200)
        names = g.evaluate("[...document.querySelectorAll('#mods-list .mod-item input[type=text]')].map((x) => x.value)")
        g.click("#build-all-btn")
        g.wait_for_selector("#wasm-status .alert")
        print(g.inner_text("#wasm-status"))
        packed = g.inner_text("#build-outputs-panel")
        t, top = time.time(), 0
        with g.expect_download() as d:
            g.click("#download-all-btn")
            g.wait_for_timeout(300)
            while not g.is_visible("#wasm-status .alert >> text=saving"): top = max(top, mem()); g.wait_for_timeout(500)
        f = d.value.path()
        print(f"{d.value.suggested_filename}: {os.path.getsize(f)} bytes in {time.time() - t:.0f} s, {max(top, mem())} MB of memory at most\n{g.inner_text('#wasm-status')}")
        want = {**tree(GAME, "switch/warband/"), "switch/warband_dk.nro": BUILT + "/warband_dk.nro", "switch/warband/dkshaders/programs.bin": BUILT + "/programs.bin",
                **{f"switch/warband/{n}": f"{BUILT}/{n}" for n in ("dksh.pack", "dataz.pack")}}
        for m, n in zip(MODS, names):
            want.update({f"switch/warband/Modules/{n}/" + os.path.relpath(f"{d2}/{x}", m): f"{d2}/{x}" for d2, _, fs in os.walk(m) for x in fs})
            if f"{n}/mod.pack" in packed: want[f"switch/warband/Modules/{n}/mod.pack"] = BUILT + "/mod.pack"
        with zipfile.ZipFile(f) as z:
            have = z.namelist()
            bad = [n for n in have if n not in want or sha(z.open(n)) != sha(open(want[n], "rb"))]
        miss = sorted(set(want) - set(have))
        print(f"{len(have)} files, {len(want)} wanted, twice: {len(have) - len(set(have))}, mods: {names}; different or too many: {bad[:10] or 'none'}; missing: {miss[:10] or 'none'}; errors: {errs or 'none'}")
        keep = TMP + "/full.zip"
        if os.path.exists(keep): os.remove(keep)
        os.link(f, keep)
        b.close()
    sys.exit(bool(bad or miss or errs or len(have) != len(set(have))))


if __name__ == "__main__":
    main()
