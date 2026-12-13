"""The browser page of wc2-re's port: wc1-re's page (bin/page.py, dosbox3d's page cut to one game) for Wing Commander
II, its Special Operations beside it (bin/sync-wcnet.py runs it).

wc2-re's browser build (make modern-web in wc2-re) flies in dosbox3d's rooms as wc1-re's does, so its page is
wc1-re's with what differs: the port it runs (wc2re.js), its languages and its settings file, its games (WC2, SO1 and
SO2, as dosbox3d's registry has them, the campaign picked by the program's command line), their missions and seats,
how its data is found among the files, and its words. Each change is a piece of wc1-re's page that must be there:
a change there stops the sync.
"""
import page

DIR = "web/page-wc2/"

# wc1-re's page -> wc2-re's: (old, new) a piece that must be there; (old, new, count) one that is there count times.
CHANGES = {
    "wc.js": [
        ('"wc1re:language"', '"wc2re:language"', 2),
        ("wc1-re's page", "wc2-re's page", None),
        ("""    status("Loading wc1-re…");
    const { default: createWC1RE } = await import("./wc1re.js");""",
         """    status("Loading wc2-re…");
    const { default: createWC2RE } = await import("./wc2re.js");"""),
        ("""    const Module = await createWC1RE(config);""", """    const Module = await createWC2RE(config);"""),
        ("""    // The port's own files beside it (SDL_GetBasePath(), the root): the game's text in other languages and the
    // Sega CD's voices, from the site.
    for (const name of ["translations/es.dat", "translations/fr.dat", "translations/ja.dat", "voices/segacd.dat"]) {""",
         """    // The port's own files beside it (SDL_GetBasePath(), the root): the game's text in other languages, from
    // the site.
    for (const name of ["translations/es.dat", "translations/pl.dat"]) {"""),
        ("""    // Its settings (wc1-modern.cfg, in SDL's folder for them, /libsdl) kept in this browser.""",
         """    // Its settings (wc2-modern.cfg, in SDL's folder for them, /libsdl) kept in this browser."""),
        ("""    Module.callMain([...(language ? [`--language=${language}`] : []), ...(query.get("cmd") || "").split(" ").filter(Boolean)]);""",
         """    // The campaign is the program dosbox3d's page would run: Wing Commander II or a Special Operations.
    const program = { wc2so1: "so1", wc2so2: "so2" }[gameInfo() && gameInfo().id] || "wc2";
    Module.callMain([`--campaign=${program}`, ...(language ? [`--language=${language}`] : []),
      ...(query.get("cmd") || "").split(" ").filter(Boolean)]);"""),
    ],
    "inno-worker.js": [
        ("wc1-re's page", "wc2-re's page", None),
    ],
    "build.js": [
        ("wc1-re's page", "wc2-re's page", None),
    ],
    "index.html": [
        ("""<title>Wing Commander in the browser: wc1-re</title>""",
         """<title>Wing Commander II in the browser: wc2-re</title>"""),
        ("""    <h1>Wing Commander</h1>
    <span class="sub">wc1-re's port, cooperative in the browser &middot; <a href="https://github.com/neuromancer/wc1-re" target="_blank" rel="noopener">source</a>""",
         """    <h1>Wing Commander II</h1>
    <span class="sub">wc2-re's port, cooperative in the browser &middot; <a href="https://github.com/neuromancer/wc2-re" target="_blank" rel="noopener">source</a>"""),
        ("""        <div class="dzwhat">Wing Commander: GOG's installer (<code>setup_&hellip;.exe</code>) of <b>Wing Commander: 35th Anniversary Edition</b> (the Kilrathi Saga in it) or of <b>Wing Commander - Legacy Edition</b>, as you downloaded it, or a <b>.zip</b> of the game's folder (one with GAMEDAT, and STREAMS for the Kilrathi Saga). Drag it anywhere onto this page, or choose it. Nothing is uploaded: the files are unpacked and kept in this browser only. The game is wc1-re's port of the Kilrathi Saga, in the same rooms as the pilots of the native port and of dosbox3d's DOS game.</div>""",
         """        <div class="dzwhat">Wing Commander II: GOG's installer (<code>setup_&hellip;.exe</code>) of <b>Wing Commander II: Vengeance of the Kilrathi: 35th Anniversary Edition</b> (the Kilrathi Saga in it, with both Special Operations), as you downloaded it, or a <b>.zip</b> of the game's folder (one with GAMEDAT, and STREAMS for the Kilrathi Saga). Drag it anywhere onto this page, or choose it. Nothing is uploaded: the files are unpacked and kept in this browser only. The game is wc2-re's port of the Kilrathi Saga, in the same rooms as the pilots of the native port and of dosbox3d's DOS game.</div>"""),
        ("""          <label title="The game's text: wc1-re's translations">Language <select id="language"><option value="">English</option><option value="es">Español</option><option value="fr">Français</option><option value="ja">日本語</option></select></label>""",
         """          <label title="The game's text: wc2-re's translations">Language <select id="language"><option value="">English</option><option value="es">Español</option><option value="pl">Polski</option></select></label>"""),
    ],
}


def gamefiles(src):
    """gamefiles.js: dosbox3d's, cut to Wing Commander II and its Special Operations, in wc2-re's port."""
    def between(start, end):
        a = src.index(start)
        return src[a:src.index(end, a)]

    series = between("// Wing Commander II: twelve series of four missions", "// Special Operations 3, the Culloden")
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
const DB = "wc2-re-web";""")
    which = page.GAMEFILES_WHICH
    for old, new in WHICH_CHANGES:
        if which.count(old) != 1:
            raise SystemExit(f"page: wc1-re's gamefiles.js lacks {old[:60]!r}")
        which = which.replace(old, new)
    return (HEAD + series + HINTS + GAME + zipcode + page.GAMEFILES_INSTALLER.replace("@CHECK@", installer_check)
            + which + install + cache)


HEAD = '''// Bringing your own game files: everything stays in the browser.  dosbox3d's page's (web/gamefiles.js there, BSD
// 2-Clause), cut to the one game this page flies: Wing Commander II, with its Special Operations, in wc2-re's port.
// Made by wc1-re-mp's bin/sync-wcnet.py (bin/page_wc2.py): change it there.
//
//   readZip(bytes)              -> [{path, data}] from a .zip (stored/deflate)
//   extractInstaller(file, cb)  -> [{path, data}] from a GOG installer, using innoextract compiled to WebAssembly in
//                                  a worker (inno-worker.js): only the game's data is unpacked
//   identifyGame(files)         -> the game's files, wherever they are among the dropped ones
//   saveGame / loadGame / forgetGame: IndexedDB cache so the files only have to be dropped once per browser
//
// The port plays the data of the Kilrathi Saga (1996, the Windows release: GAMEDAT and STREAMS) and of the DOS
// release (GAMEDAT), and finds which it has itself.  The page knows the game by its files: a folder with
// GAMEDAT/CAMPAIGN.S00, the Kilrathi Saga's (STREAMS beside it) before the DOS release's, wherever it lies in a drop.
// GOG's "Wing Commander II: Vengeance of the Kilrathi: 35th Anniversary Edition" installer holds both.

// (dosbox3d's install and cache keep the big games' files in the browser's own storage, lazyfile.js; this game's
// never are, but the code that copes with them is dosbox3d's as it is)
import { OpfsBytes, isOpfs, opfsRemove } from "./lazyfile.js";

'''

# The mission menu's line, as dosbox3d's WC2_HINTS says it, for this port: a picked mission flies on from the
# barracks by itself; a seat is the wing's, a turret or the drone's (no ship is made for a seat here).
HINTS = '''const WC2_HINTS = {
  forced: "Everyone flies it from that point of the story, with the callsigns entered above: the barracks fly on to the briefing by themselves.",
  host: "The barracks: your saved game decides the mission; click \\"Fly mission\\" and wingmen get your mission.",
  wing: "The host flies from the barracks: click \\"Fly mission\\" and you get the host's mission.",
  help: "The players meet at the door the game calls \\"Fly mission\\" in the barracks: wingmen take the host's place in the story there, then its briefing and its mission. A second player flies the mission's wingman; in a mission flown alone the second player is the gunner if the ship has turrets (starting in the rear turret; F2 and F3 are the side turrets, F4 the rear one, F1 the pilot's view), and otherwise rides as a drone behind the leader, as its copilot: Up and Down shift the leader's shields to the rear and the front, Space puts shields into the guns, Enter guns into the weakest shield, + and - set the leader's cruising speed, and its gauges show the leader's. Nothing sees or hits the drone; 0, then /chase and Enter, flies it free." };

'''

GAME = '''// The game, as the registry of dosbox3d's page describes one: the ids (wc2, wc2so1, wc2so2) and their rooms' tags
// (WC2, SO1, SO2) are dosbox3d's, so the pilots of both pages meet in the same rooms.  A Special Operations is the
// same folder's, when its data is there.  `saves`, relative to the game's folder.
export const GAMES = [
  { id: "wc2", tag: "WC2", title: "Wing Commander II", detect: [], multiplayer: true, firstName: true,
    saves: ["GAMEDAT/SAVEGAME.WC2"], campaign: { series: WC2_SERIES, hints: WC2_HINTS } },
  { id: "wc2so1", tag: "SO1", partOf: "wc2", title: "Wing Commander II: Special Operations 1", detect: [], multiplayer: true,
    firstName: true, saves: ["GAMEDAT/SAVEGAME.SO1"], campaign: { series: SO1_SERIES, hints: WC2_HINTS } },
  { id: "wc2so2", tag: "SO2", partOf: "wc2", title: "Wing Commander II: Special Operations 2", detect: [], multiplayer: true,
    firstName: true, saves: ["GAMEDAT/SAVEGAME.SO2"], campaign: { series: SO2_SERIES, hints: WC2_HINTS } },
];
export const gameById = (id) => GAMES.find((g) => g.id === id) || null;
export const gameByTag = (tag) => GAMES.find((g) => g.tag === tag) || null;
// The programs among a game's files: Wing Commander II, and each Special Operations whose module is there.
export const programsIn = (files) => (files.length ? GAMES.filter((g) => g.id === "wc2" ||
  files.some((f) => f.path.toUpperCase() === (g.id === "wc2so1" ? "GAMEDAT/MODULE.001" : "GAMEDAT/MODULE.002"))) : []);
// (dosbox3d's page asks whether a program is the build its hooks know; the port needs no program at all)
export const knownBuild = () => true;

// Where the game is sold: what to tell a pilot whose files hold no game.
export const LEGACY = {
  wc2: { title: "Wing Commander II", legacy: "Wing Commander II: Vengeance of the Kilrathi",
         pack: "Wing Commander II: Vengeance of the Kilrathi: 35th Anniversary Edition", url: "https://www.gog.com/en/game/wing_commander_ii_vengeance_of_the_kilrathi_35th_anniversary_edition" },
};
export function legacyOf(name) {
  return /wing[\\s_.-]*commander|kilrathi|vengeance/i.test(String(name || "")) ? "wc2" : "";
}
export function legacyAdvice(which) {
  const l = LEGACY[which];
  return l ? { text: `This page flies the game's data: drop the installer of ${l.pack} (the Kilrathi Saga is in it), as you downloaded it from your GOG library, or a zip of the game's folder.`,
               link: l.url, linkText: `${l.title} on GOG` } : null;
}

'''

# wc1-re's rule for the game's folder -> WC2's: its folder has GAMEDAT/CAMPAIGN.S00.
WHICH_CHANGES = [
    ("""// The game's folder among paths: one with GAMEDAT/MODULE.000, the Kilrathi Saga's (STREAMS/*.STR beside it) before
// the DOS release's, the shallowest of each; null for none.  (inno-worker.js picks from an installer's list by it.)
export function gameRoot(paths) {
  const roots = paths.filter((p) => /(^|\\/)GAMEDAT\\/MODULE\\.000$/i.test(p)).map((p) => dir(dir(p)));""",
     """// The game's folder among paths: one with GAMEDAT/CAMPAIGN.S00, the Kilrathi Saga's (STREAMS/*.STR beside it) before
// the DOS release's, the shallowest of each; null for none.  (inno-worker.js picks from an installer's list by it.)
export function gameRoot(paths) {
  const roots = paths.filter((p) => /(^|\\/)GAMEDAT\\/CAMPAIGN\\.S00$/i.test(p)).map((p) => dir(dir(p)));"""),
    ("""  return { game: GAMES[0], root, files: gameFiles, gathered: [] };""",
     """  return { game: GAMES[0], root, files: gameFiles, gathered: [] };   // (the program, among programsIn's, the page's choice)"""),
]


def page_files(read, wc1):
    """{this tree's path: bytes} of wc2-re's page, from wc1-re's (WC1: page.page_files's) and READ(dosbox3d path)."""
    out = {}
    for path, data in wc1.items():
        if not path.startswith("web/page/"):
            continue
        name = path[len("web/page/"):]
        text = data.decode()
        if name == "gamefiles.js":
            text = gamefiles(read("web/gamefiles.js"))
        for change in CHANGES.get(name, []):
            old, new = change[0], change[1]
            count = change[2] if len(change) > 2 else 1
            have = text.count(old)
            if (count is None and have == 0) or (count is not None and have != count):
                raise SystemExit(f"page_wc2: wc1-re's {name} has {have} of {old[:80]!r}")
            text = text.replace(old, new)
        out[DIR + name] = text.encode()
    return out
