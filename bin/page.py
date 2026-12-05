"""The browser page of wc1-re's port, made from dosbox3d's page (bin/sync-wcnet.py runs it).

wc1-re's browser build (make modern-web) flies in dosbox3d's rooms and public lobby, so its page is dosbox3d's
page (web/ there, BSD 2-Clause), as it looks and as it speaks to the other pages, cut to the one game it flies and
running wc1-re's port (wc1re.js) where dosbox3d's runs DOSBox:

- COPIES: the page's modules as they are;
- gamefiles.js: dosbox3d's, cut to Wing Commander's data, found by its files (the Kilrathi Saga's, or the DOS
  release's), with the parts kept as they are;
- PATCHES: the changes to the rest, each a piece of dosbox3d's text that must be there once, so that a change there
  stops the sync rather than slipping through.
"""

# dosbox3d's path -> this tree's, unchanged.
COPIES = {
    "web/hall.js": "web/page/hall.js",
    "web/chatfilter.js": "web/page/chatfilter.js",
    "web/gamepad.js": "web/page/gamepad.js",
    "web/usbpad.js": "web/page/usbpad.js",
    "web/voice.js": "web/page/voice.js",
    "web/savezip.js": "web/page/savezip.js",
    "retrovega/web/touch.js": "web/page/touch.js",
    "retrovega/web/touch.css": "web/page/touch.css",
    "src/wclobby_web.js": "web/wclobby.js",
}

PAGE = "a copy of dosbox3d's web/{name} made by wc1-re-mp's bin/sync-wcnet.py (bin/page.py): change it there"

# dosbox3d's path -> (this tree's, [patch, ...]): (old, new), new None to drop old; or (start, end, new), the text
# from start through end replaced.
PATCHES = {
    "web/build.js": ("web/page/build.js", [
        ("""export const buildFields = () => ({ build: PAGE_BUILD.id, built: PAGE_BUILD.at, site: PAGE_SITE });""",
         """// (wc1-re's page: its game is wc1-re's port, which flies the hooks' protocol with dosbox3d's pages and the native
// port alike, so it says what the native port says, "dev", which no page compares, and compares nothing either.)
export const buildFields = () => ({ build: "dev" });"""),
        ("""export function compareBuild(m) {""", """  return at > PAGE_BUILD.at ? "newer" : "older";
}""", """export function compareBuild() {
  return "same";
}"""),
    ]),
    "web/inno-worker.js": ("web/page/inno-worker.js", [
        ("""import createInnoextract from "./innoextract.js";""",
         """import createInnoextract from "./innoextract.js";
import { gameRoot, keepPath } from "./gamefiles.js";"""),
        ("""    const dirs = gameDirs(paths, detect);
    const withDisc = new Set(discs.map((d) => d.toUpperCase()));
    const dirOf = (p) => (p.includes("/") ? p.slice(0, p.lastIndexOf("/")) : "");
    const discGame = paths.some((p) => dirs.includes(dirOf(p)) && withDisc.has(p.slice(p.lastIndexOf("/") + 1).toUpperCase()));
    const big = discGame ? bigFilesOutside(dirs, paths, sizes) : [];
    if (dirs.length) log(`${paths.length} files in the installer: unpacking only ${dirs.join(", ")}${big.length ? ` and ${big.join(", ")}` : ""}`);
    const FS = await run(["--extract", ...common, ...[...dirs, ...big].flatMap((d) => ["--include", "/" + d]), "--output-dir", "/out"], log);""",
         """    // (wc1-re's page: the game's data, by gamefiles.js's rule: the Kilrathi Saga's GAMEDAT and STREAMS, or the DOS
    // release's GAMEDAT, without the videos the port does not play)
    const root = gameRoot(paths);
    const prefix = root ? root + "/" : "";
    const take = root === null ? [] : paths.filter((p) => p.toUpperCase().startsWith(prefix.toUpperCase()) && keepPath(p.slice(prefix.length)));
    if (take.length) log(`${paths.length} files in the installer: unpacking ${take.length} of ${root || "its top"}`);
    const FS = await run(["--extract", ...common, ...take.flatMap((p) => ["--include", "/" + p]), "--output-dir", "/out"], log);"""),
    ]),
    "web/wc.js": ("web/page/wc.js", [
        ("""import { loadSo3 } from "./so3.js";\n""", None),
        ("""import { createSetProvider, readTarGz } from "./rvsets.js";\n""", None),
        ("""const rvSets = createSetProvider({ base: "rv/", root: GAME_ROOT, status, log });\n""", None),
        ("""const DEMOS = [
  { id: "rv", title: "RetroVega", builtin: true },
  { id: "rap", file: "1rap12.zip", title: "Raptor's shareware" },
  { id: "tv", file: "3dtv12.zip", title: "Terminal Velocity's shareware" },
  { id: "tiedemo", file: "TIE_Fighter_Preview__Dodge_Neon.zip", title: "the TIE Fighter demo", from: "the Internet Archive",
    url: "https://archive.org/cors/StarWarsTIEFighter_1020/TIE_Fighter_Preview__Dodge_Neon.zip" },
];""", """const DEMOS = [];   // (wc1-re's page: its one game is the player's own)
// The game's language (Options), kept in this browser.
try { $("language").value = localStorage.getItem("wc1re:language") || ""; } catch (e) { /* the default */ }
$("language").addEventListener("change", () => {
  try { localStorage.setItem("wc1re:language", $("language").value); } catch (e) { /* not kept */ }
});"""),
        ("""const DATA_URL = "wc.tar.gz";""", """const DATA_URL = "game.zip";   // (wc1-re's page: a zip of the game's folder, should the site have one)"""),
        ("""      await useFiles(await readTarGz(DATA_URL), "this server", { persist: false });""",
         """      await useFiles(await readZip(new Uint8Array(await (await fetch(DATA_URL)).arrayBuffer())), "this server", { persist: false });"""),
        ("""    status("Loading the emulator…");
    const { default: createDOSBox } = await import("./dosbox.js");""",
         """    status("Loading wc1-re…");
    const { default: createWC1RE } = await import("./wc1re.js");"""),
        ("""      // The sprite accelerator asks for a bundle (src/hardware/rvgx.cpp, retrovega/docs/gx.md): it comes into the
      // emulator's memory whenever it comes, and the game draws its blocks until then.
      rvgxWant: (id, name) => {
        rvSets.fetchBundle(name).then((data) => {
          const at = config._malloc(data.length);
          config.HEAPU8.set(data, at);
          config._wc_web_rvgx_loaded(id, at, data.length);
          log(`sprite accelerator: ${name} in (${mb(data.length)})`);
        }).catch((e) => {
          log(`sprite accelerator: ${name}: ${e.message}`);
          config._wc_web_rvgx_loaded(id, 0, -1);
        });
      },
""", None),
        ("""    const Module = await createDOSBox(config);""", """    const Module = await createWC1RE(config);"""),
        ("""    // A game built into the page comes from the site now.
    if (source.builtin && !source.files.length) {
      status(`Fetching ${source.game.title}…`);
      source.files = await readTarGz(gameInfo().builtin);
      log(`fetched ${source.files.length} files of ${source.game.title} (${mb(totalSize(source.files))}) from this site`);
    }
""", None),
        ("""    // RetroVega's sprite sets (SHIPnn.RVH, retrovega/docs/engine.md "Flight")
    // are not installed here: a flight asks for the types it needs and the
    // page fetches their views and makes the sets then (rvSets.poll, below).
    // A program the page makes from the game (Special Operations 3): its
    // files come sealed from the site and open with the player's own copy.
    if (gameInfo() && gameInfo().addon === "so3") {
      const extra = await loadSo3(source.files, status);
      installFiles(Module.FS, GAME_ROOT, extra);
      log(`installed ${extra.length} files of the Culloden campaign`);
    }
""", """    // The port's own files beside it (SDL_GetBasePath(), the root): the game's text in other languages and the
    // Sega CD's voices, from the site.
    for (const name of ["translations/es.dat", "translations/fr.dat", "translations/ja.dat", "voices/segacd.dat"]) {
      try {
        const r = await fetch(name);
        if (!r.ok) throw new Error(`HTTP ${r.status}`);
        Module.FS.mkdirTree("/" + name.slice(0, name.lastIndexOf("/")));
        Module.FS.writeFile("/" + name, new Uint8Array(await r.arrayBuffer()));
      } catch (e) { log(`${name}: ${e.message || e}`); }
    }
    // Its settings (wc1-modern.cfg, in SDL's folder for them, /libsdl) kept in this browser.
    Module.FS.mkdirTree("/libsdl");
    Module.FS.mount(Module.FS.filesystems.IDBFS, {}, "/libsdl");
    await new Promise((resolve) => Module.FS.syncfs(true, (e) => { if (e) log(`settings: ${e.message || e}`); resolve(); }));
    const keepSettings = () => Module.FS.syncfs(false, (e) => { if (e) log(`settings: ${e.message || e}`); });
    setInterval(keepSettings, 4000);
    window.addEventListener("pagehide", keepSettings);
"""),
        # From the DOS command line to the port's: in the game's folder, the language picked, ?cmd= (WC1's own
        # "Origin ..." and the port's options).
        ("""    // ?cmd=... runs another DOS command instead of the game (debugging aid).""", """      setInterval(showFreeze, 5000);
    }
""", """    Module.FS.chdir(GAME_ROOT);
    const language = $("language").value;
    Module.callMain([...(language ? [`--language=${language}`] : []), ...(query.get("cmd") || "").split(" ").filter(Boolean)]);
"""),
        # (a lobby server's numbers, escaped as its words are: ?server= takes any server)
        ("""you are player ${game.selfId + 1} of it now""",
         """you are player ${esc(game.selfId + 1)} of it now"""),
        ("""player ${game.selfId + 1} of ${game.maxPlayers} in room ${esc(code)}""",
         """player ${esc(game.selfId + 1)} of ${esc(game.maxPlayers)} in room ${esc(code)}"""),
        # (the page's policy allows no inline handler: the canvas's is here)
        ("""const canvas = $("canvas");
""", """const canvas = $("canvas");
canvas.addEventListener("contextmenu", (e) => e.preventDefault());
"""),
    ]),
    "web/index.html": ("web/page/index.html", [
        ("""<title>Wing Commander multiplayer in the browser</title>""",
         """<title>Wing Commander in the browser: wc1-re</title>"""),
        ("""    <span class="sub">cooperative multiplayer in the browser</span>""",
         """    <span class="sub">wc1-re's port, cooperative in the browser &middot; <a href="https://github.com/neuromancer/wc1-re" target="_blank" rel="noopener">source</a> &middot; <a href="https://fireflyk64.github.io/dosbox/" target="_blank" rel="noopener" title="dosbox3d's page: the DOS games, Wing Commander's too, in DOSBox, in the same lobby">other DOS games</a></span>"""),
        ("""        <div class="dzrow"><span class="dztitle">Drop your GOG installer or game .zip here</span>
          <input type="file" id="gamefile" accept=".zip,.exe,.iso,application/zip,application/octet-stream">
          <button type="button" class="secondary" id="gamefileButton" title="Pick the file on your computer: a GOG installer (.exe) as you downloaded it, a .zip of your game's folder, or a CD's image (.iso)">Choose file&hellip;</button></div>
        <div class="dzwhat">Wing Commander I and II, Privateer, Armada, TIE Fighter, X-Wing, the full Raptor and Terminal Velocity: GOG's installer (<code>setup_&hellip;.exe</code>) as you downloaded it, or a <b>.zip</b> of the game's folder (X-Wing Collector's CD: its <b>.iso</b> works by itself too). Drag it anywhere onto this page, or choose it. Nothing is uploaded: the files are unpacked and kept in this browser only.</div>""",
         """        <div class="dzrow"><span class="dztitle">Drop your GOG installer or game .zip here</span>
          <input type="file" id="gamefile" accept=".zip,.exe,application/zip,application/octet-stream">
          <button type="button" class="secondary" id="gamefileButton" title="Pick the file on your computer: a GOG installer (.exe) as you downloaded it, or a .zip of your game's folder">Choose file&hellip;</button></div>
        <div class="dzwhat">Wing Commander: GOG's installer (<code>setup_&hellip;.exe</code>) of <b>Wing Commander: 35th Anniversary Edition</b> (the Kilrathi Saga in it) or of <b>Wing Commander - Legacy Edition</b>, as you downloaded it, or a <b>.zip</b> of the game's folder (one with GAMEDAT, and STREAMS for the Kilrathi Saga). Drag it anywhere onto this page, or choose it. Nothing is uploaded: the files are unpacked and kept in this browser only. The game is wc1-re's port of the Kilrathi Saga, in the same rooms as the pilots of the native port and of dosbox3d's DOS game.</div>"""),
        ("""      <details id="demos">""", """      <details id="demos" hidden>"""),
        ("""          <label class="check"><input type="checkbox" id="hint" checked> Show the game's hint about chatting with <kbd>0</kbd> or <kbd>Shift</kbd></label>""",
         """          <label title="The game's text: wc1-re's translations">Language <select id="language"><option value="">English</option><option value="es">Español</option><option value="fr">Français</option><option value="ja">日本語</option></select></label>
          <label class="check"><input type="checkbox" id="hint" checked> Show the game's hint about chatting with <kbd>0</kbd> or <kbd>Shift</kbd></label>"""),
        # (scripts from the page's own files only, and WebAssembly; workers from them or from a blob)
        ("""<meta name="viewport" content="width=device-width, initial-scale=1">
""", """<meta name="viewport" content="width=device-width, initial-scale=1">
<meta http-equiv="Content-Security-Policy" content="script-src 'self' 'wasm-unsafe-eval'; worker-src 'self' blob:; object-src 'none'; base-uri 'none'">
"""),
        (' oncontextmenu="event.preventDefault()"', ""),
    ]),
}


def generated_gamefiles(src):
    """gamefiles.js: dosbox3d's, cut to the one game."""
    def between(start, end):
        a = src.index(start)
        return src[a:src.index(end, a)]

    series = between("// Wing Commander's Vega campaign: series 1.. and mission 0.. within the", "// The Secret Missions 2, the Crusade")
    hints = between("// What the page says under the mission menu, in a line: with a mission", "const WC2_HINTS = {")
    fps = between("// Wing Commander moves everything by a step a frame, so its frame rate is", "// RetroVega too, at 30")
    zipcode = between("// -- zip ----", "// -- installers ----")
    installer_check = between("export function looksLikeInstaller(bytes) {", "// (the installer: a File, read by the worker")
    install = between("export function installFiles(FS, root, files) {", "// -- IndexedDB cache ----")
    cache = src[src.index("// -- IndexedDB cache ----"):]
    old_db = """// The terrain branch's playtest copy of the page (fireflyk64.github.io/terrain/) shares the site's storage with
// /dosbox: it keeps its games in a database of its own, as its saves and made sets (web/wc.js saveKey, retrovega/web/rvsets.js).
const DB = typeof location !== "undefined" && /^\\/terrain\\//.test(location.pathname) ? "wc-web-terrain" : "wc-web";   // (no location: node's tests)"""
    if cache.count(old_db) != 1:
        raise SystemExit("page: dosbox3d's gamefiles.js names its database differently now")
    cache = cache.replace(old_db, """// (a database of its own, should the page share an origin with dosbox3d's)
const DB = "wc1-re-web";""")
    return GAMEFILES_HEAD + series + hints + fps + GAMEFILES_GAME + zipcode + GAMEFILES_INSTALLER.replace(
        "@CHECK@", installer_check) + GAMEFILES_WHICH + install + cache


GAMEFILES_HEAD = '''// Bringing your own game files: everything stays in the browser.  dosbox3d's page's (web/gamefiles.js there, BSD
// 2-Clause), cut to the one game this page flies: Wing Commander in wc1-re's port.  Made by wc1-re-mp's
// bin/sync-wcnet.py (bin/page.py): change it there.
//
//   readZip(bytes)              -> [{path, data}] from a .zip (stored/deflate)
//   extractInstaller(file, cb)  -> [{path, data}] from a GOG installer, using innoextract compiled to WebAssembly in
//                                  a worker (inno-worker.js): only the game's data is unpacked
//   identifyGame(files)         -> the game's files, wherever they are among the dropped ones
//   saveGame / loadGame / forgetGame: IndexedDB cache so the files only have to be dropped once per browser
//
// The port plays the data of the Kilrathi Saga (1996, the Windows release: GAMEDAT and STREAMS) and of the DOS
// release (GAMEDAT), and finds which it has itself.  The page knows the game by its files, not by a program: a
// folder with GAMEDAT/MODULE.000, the Kilrathi Saga's (STREAMS beside it) before the DOS release's, wherever it
// lies in a drop.  GOG's "Wing Commander: 35th Anniversary Edition" installer holds both (Kilrathi_Saga/ and DOS/),
// "Wing Commander - Legacy Edition" the DOS release.

'''

GAMEFILES_GAME = '''// The game, as the registry of dosbox3d's page describes one: its id (wc1) and its rooms' tag (WC1) are dosbox3d's
// Wing Commander's, so the pilots of both pages meet in the same rooms.  `saves`, relative to the game's folder.
export const GAMES = [
  { id: "wc1", tag: "WC1", title: "Wing Commander", detect: [], multiplayer: true, fps: WC1_FPS,
    saves: ["GAMEDAT/SAVEGAME.WLD"], campaign: { series: WC1_SERIES, hints: WC1_HINTS } },
];
export const gameById = (id) => GAMES.find((g) => g.id === id) || null;
export const gameByTag = (tag) => GAMES.find((g) => g.tag === tag) || null;
// The programs among a game's files: the one game, for files identifyGame made.
export const programsIn = (files) => (files.length ? [GAMES[0]] : []);
// (dosbox3d's page asks whether a program is the build its hooks know; the port needs no program at all)
export const knownBuild = () => true;

// Where the game is sold: what to tell a pilot whose files hold no game.
export const LEGACY = {
  wc1: { title: "Wing Commander", legacy: "Wing Commander - Legacy Edition",
         pack: "Wing Commander: 35th Anniversary Edition", url: "https://www.gog.com/en/game/wing_commander_35th_anniversary_edition" },
};
export function legacyOf(name) {
  return /wing[\\s_.-]*commander|kilrathi/i.test(String(name || "")) ? "wc1" : "";
}
export function legacyAdvice(which) {
  const l = LEGACY[which];
  return l ? { text: `This page flies the game's data: drop the installer of ${l.pack} (the Kilrathi Saga is in it), or of "${l.legacy}", as you downloaded it from your GOG library, or a zip of the game's folder.`,
               link: l.url, linkText: `${l.title} on GOG` } : null;
}

'''

GAMEFILES_INSTALLER = '''// -- installers --------------------------------------------------------------

@CHECK@// (the installer: a File, read by the worker where it is, or its bytes)
export function extractInstaller(file, onLog) {
  const blob = file instanceof Blob ? file : new Blob([file]);
  return new Promise((resolve, reject) => {
    const worker = new Worker(new URL("./inno-worker.js", import.meta.url), { type: "module" });
    worker.onmessage = (ev) => {
      const m = ev.data;
      if (m.type === "log") onLog?.(m.line);
      else if (m.type === "done") { worker.terminate(); resolve(m.files.map((f) => ({ path: f.path, data: new Uint8Array(f.data) }))); }
      else if (m.type === "error") { worker.terminate(); reject(new Error(m.message)); }
    };
    worker.onerror = (e) => { worker.terminate(); reject(new Error("installer extraction failed: " + (e.message || e))); };
    worker.postMessage({ type: "extract", blob });
  });
}

'''

GAMEFILES_WHICH = '''// -- which game --------------------------------------------------------------

const base = (p) => p.slice(p.lastIndexOf("/") + 1);
const dir = (p) => (p.includes("/") ? p.slice(0, p.lastIndexOf("/")) : "");
const ext = (p) => { const b = base(p); return b.includes(".") ? b.slice(b.lastIndexOf(".") + 1).toLowerCase() : ""; };

// The game's folder among paths: one with GAMEDAT/MODULE.000, the Kilrathi Saga's (STREAMS/*.STR beside it) before
// the DOS release's, the shallowest of each; null for none.  (inno-worker.js picks from an installer's list by it.)
export function gameRoot(paths) {
  const roots = paths.filter((p) => /(^|\\/)GAMEDAT\\/MODULE\\.000$/i.test(p)).map((p) => dir(dir(p)));
  if (!roots.length) return null;
  const streams = (r) => paths.some((p) => p.toUpperCase().startsWith((r ? r + "/" : "").toUpperCase() + "STREAMS/") && ext(p) === "str");
  const depth = (r) => (r ? r.split("/").length : 0);
  return roots.sort((a, b) => (streams(b) - streams(a)) || depth(a) - depth(b))[0];
}
// What of the game's folder the port reads: GAMEDAT and STREAMS, not the Kilrathi Saga's videos (MP4s and their
// zip: the port plays none), and the settings files beside them.
export const keepPath = (rel) => (/^(GAMEDAT|STREAMS)\\/[^/]+$/i.test(rel) && !/\\.(mp4|zip)$/i.test(rel)) || /^[^/]+\\.CFG$/i.test(rel);

// Finds the game among the files: its folder (gameRoot), whose files the port reads become the game's.
export function identifyGame(files) {
  const normalized = files.map((f) => ({ path: f.path.replace(/\\\\/g, "/").replace(/^\\.?\\/+/, ""), data: f.data }));
  const root = gameRoot(normalized.map((f) => f.path));
  if (root === null) {
    const exes = normalized.filter((f) => ["exe", "com", "bat"].includes(ext(f.path))).map((f) => f.path);
    return { game: null, root: "", files: [], candidates: exes.slice(0, 40) };
  }
  const prefix = root ? root + "/" : "";
  const gameFiles = normalized.filter((f) => f.path.toUpperCase().startsWith(prefix.toUpperCase()))
    .map((f) => ({ path: f.path.slice(prefix.length), data: f.data })).filter((f) => keepPath(f.path));
  return { game: GAMES[0], root, files: gameFiles, gathered: [] };
}

// A zip among the dropped files that holds the game (a backup wrapped once more): its files beside the others.
export async function expandInnerZips(files) {
  let out = files, n = 0;
  for (const f of files) {
    if (ext(f.path) !== "zip" || n >= 8 || /videos\\.zip$/i.test(f.path)) continue;
    let inside;
    try { inside = await readZip(f.data); } catch (e) { continue; }
    if (gameRoot(inside.map((g) => g.path.replace(/\\\\/g, "/"))) === null) continue;
    const at = f.path.replace(/\\\\/g, "/").replace(/\\.zip$/i, "") + "/";
    out = out.filter((g) => g !== f).concat(inside.map((g) => ({ path: at + g.path.replace(/\\\\/g, "/"), data: g.data })));
    n++;
  }
  return out;
}
// (dosbox3d's page also takes split zips and CD images, which no release of this game comes as)
export const expandSplitZips = async (files) => files;
export const expandCdImages = (files) => files;
export const ISO_LAYOUTS = [];

'''


def page_files(read):
    """{this tree's path: bytes} of the page, from READ(dosbox3d path) -> text."""
    out = {}
    for src, dst in COPIES.items():
        out[dst] = read(src).encode()
    for src, (dst, patches) in PATCHES.items():
        text = read(src)
        for patch in patches:
            for piece in patch[:-1]:
                if text.count(piece) != 1:
                    raise SystemExit(f"page: {src} has {text.count(piece)} of the text a patch needs:\n{piece[:300]}")
            if len(patch) == 2:
                text = text.replace(patch[0], patch[1] or "")
            else:
                start = text.index(patch[0])
                end = text.index(patch[1], start) + len(patch[1])
                text = text[:start] + patch[2] + text[end:]
        out[dst] = text.encode()
    out["web/page/gamefiles.js"] = generated_gamefiles(read("web/gamefiles.js")).encode()
    return out
