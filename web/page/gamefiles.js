// Bringing your own game files: everything stays in the browser.  dosbox3d's page's (web/gamefiles.js there, BSD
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

// (dosbox3d's install and cache keep the big games' files in the browser's own storage, lazyfile.js; this game's
// never are, but the code that copes with them is dosbox3d's as it is)
import { OpfsBytes, isOpfs, opfsRemove } from "./lazyfile.js";

// Wing Commander's Vega campaign: series 1.. and mission 0.. within the
// series (what the MIS / SERIES environment of the hooks takes).  The system
// of each series and the number of missions were read off the game's own
// briefing screens (an index past the last mission shows a black screen);
// series 14 and up do not exist in WC.EXE.  40 missions in all.
const WC1_SERIES = [
  { series: 1, name: "Enyo", missions: 2 },
  { series: 2, name: "McAuliffe", missions: 3 },
  { series: 3, name: "Gateway", missions: 3 },
  { series: 4, name: "Gimle", missions: 3 },
  { series: 5, name: "Brimstone", missions: 3 },
  { series: 6, name: "Chengdu", missions: 3 },
  { series: 7, name: "Dakota", missions: 3 },
  { series: 8, name: "Port Hedland", missions: 3 },
  { series: 9, name: "Kurasawa", missions: 3 },
  { series: 10, name: "Rostov", missions: 3 },
  { series: 11, name: "Hubble's Star", missions: 3 },
  { series: 12, name: "Venice", missions: 4 },
  { series: 13, name: "Hell's Kitchen", missions: 4 },
];

// What the page says under the mission menu, in a line: with a mission
// picked (`forced`), and for the barracks, to the host and to a wingman.
// The whole story (`help`) is under the game, folded: Fly stays in view.
const WC1_HINTS = {
  forced: "Everyone flies it from a fresh start with the callsigns entered above.",
  host: "The barracks: your save game and your walk to the briefing decide the mission; wingmen get it in the briefing room.",
  wing: "The host flies from the barracks: walk into the briefing room after the host has started, and you get the host's mission.",
  help: "From the barracks (no mission picked): the host's save game and walk to the briefing room decide the mission; a wingman walks into the briefing room on their own ship after the host has started, and gets the host's mission there. With a mission picked, everyone flies it from a fresh start with the callsigns entered above. The second player flies the mission's wingman; a third gets a second copy of that wingman, which the host's game launches for them (where the mission has more wingmen of its own, one of those)." };
// Wing Commander moves everything by a step a frame, so its frame rate is
// its speed: some missions were made for a slower one (the host's choice).
const WC1_FPS = { def: 20, min: 8, max: 60 };
// The game, as the registry of dosbox3d's page describes one: its id (wc1) and its rooms' tag (WC1) are dosbox3d's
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
  return /wing[\s_.-]*commander|kilrathi/i.test(String(name || "")) ? "wc1" : "";
}
export function legacyAdvice(which) {
  const l = LEGACY[which];
  return l ? { text: `This page flies the game's data: drop the installer of ${l.pack} (the Kilrathi Saga is in it), or of "${l.legacy}", as you downloaded it from your GOG library, or a zip of the game's folder.`,
               link: l.url, linkText: `${l.title} on GOG` } : null;
}

// -- zip ---------------------------------------------------------------------

export async function readZip(bytes) {
  const dv = new DataView(bytes.buffer, bytes.byteOffset, bytes.byteLength);
  let eocd = -1;
  for (let i = bytes.length - 22; i >= Math.max(0, bytes.length - 65558); i--) {
    if (dv.getUint32(i, true) === 0x06054b50) { eocd = i; break; }
  }
  if (eocd < 0) throw new Error("not a zip file (no end-of-central-directory record)");
  const count = dv.getUint16(eocd + 10, true);
  const cdSize = dv.getUint32(eocd + 12, true);
  let off = dv.getUint32(eocd + 16, true);
  if (off === 0xffffffff) throw new Error("zip64 archives are not supported");
  // (a zip with bytes before it, an installer's header or a stub: its offsets count from the zip's own start)
  const shift = eocd - cdSize - off > 0 ? eocd - cdSize - off : 0;
  off += shift;
  const files = [];
  for (let n = 0; n < count; n++) {
    if (dv.getUint32(off, true) !== 0x02014b50) throw new Error("corrupt zip central directory");
    const flags = dv.getUint16(off + 8, true);
    const method = dv.getUint16(off + 10, true);
    const csize = dv.getUint32(off + 20, true);
    const usize = dv.getUint32(off + 24, true);
    const nlen = dv.getUint16(off + 28, true);
    const elen = dv.getUint16(off + 30, true);
    const clen = dv.getUint16(off + 32, true);
    const local = dv.getUint32(off + 42, true) + shift;
    const utf8 = (flags & 0x800) !== 0;
    const name = new TextDecoder(utf8 ? "utf-8" : "latin1").decode(bytes.subarray(off + 46, off + 46 + nlen));
    off += 46 + nlen + elen + clen;
    if (name.endsWith("/")) continue;
    if (flags & 1) throw new Error(`"${name}" is encrypted`);
    if (dv.getUint32(local, true) !== 0x04034b50) throw new Error("corrupt zip local header");
    const start = local + 30 + dv.getUint16(local + 26, true) + dv.getUint16(local + 28, true);
    const packed = bytes.subarray(start, start + csize);
    let data;
    if (method === 0) {
      data = packed.slice();
    } else if (method === 8) {
      const stream = new Blob([packed]).stream().pipeThrough(new DecompressionStream("deflate-raw"));
      data = new Uint8Array(await new Response(stream).arrayBuffer());
    } else {
      throw new Error(`"${name}" uses unsupported zip compression method ${method}`);
    }
    if (data.length !== usize) throw new Error(`"${name}": size mismatch after decompression`);
    files.push({ path: name, data });
  }
  return files;
}

// -- installers --------------------------------------------------------------

export function looksLikeInstaller(bytes) {
  return bytes.length > 2 && bytes[0] === 0x4d && bytes[1] === 0x5a; // "MZ"
}

// (the installer: a File, read by the worker where it is, or its bytes)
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

// -- which game --------------------------------------------------------------

const base = (p) => p.slice(p.lastIndexOf("/") + 1);
const dir = (p) => (p.includes("/") ? p.slice(0, p.lastIndexOf("/")) : "");
const ext = (p) => { const b = base(p); return b.includes(".") ? b.slice(b.lastIndexOf(".") + 1).toLowerCase() : ""; };

// The game's folder among paths: one with GAMEDAT/MODULE.000, the Kilrathi Saga's (STREAMS/*.STR beside it) before
// the DOS release's, the shallowest of each; null for none.  (inno-worker.js picks from an installer's list by it.)
export function gameRoot(paths) {
  const roots = paths.filter((p) => /(^|\/)GAMEDAT\/MODULE\.000$/i.test(p)).map((p) => dir(dir(p)));
  if (!roots.length) return null;
  const streams = (r) => paths.some((p) => p.toUpperCase().startsWith((r ? r + "/" : "").toUpperCase() + "STREAMS/") && ext(p) === "str");
  const depth = (r) => (r ? r.split("/").length : 0);
  return roots.sort((a, b) => (streams(b) - streams(a)) || depth(a) - depth(b))[0];
}
// What of the game's folder the port reads: GAMEDAT and STREAMS, not the Kilrathi Saga's videos (MP4s and their
// zip: the port plays none), and the settings files beside them.
export const keepPath = (rel) => (/^(GAMEDAT|STREAMS)\/[^/]+$/i.test(rel) && !/\.(mp4|zip)$/i.test(rel)) || /^[^/]+\.CFG$/i.test(rel);

// Finds the game among the files: its folder (gameRoot), whose files the port reads become the game's.
export function identifyGame(files) {
  const normalized = files.map((f) => ({ path: f.path.replace(/\\/g, "/").replace(/^\.?\/+/, ""), data: f.data }));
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
    if (ext(f.path) !== "zip" || n >= 8 || /videos\.zip$/i.test(f.path)) continue;
    let inside;
    try { inside = await readZip(f.data); } catch (e) { continue; }
    if (gameRoot(inside.map((g) => g.path.replace(/\\/g, "/"))) === null) continue;
    const at = f.path.replace(/\\/g, "/").replace(/\.zip$/i, "") + "/";
    out = out.filter((g) => g !== f).concat(inside.map((g) => ({ path: at + g.path.replace(/\\/g, "/"), data: g.data })));
    n++;
  }
  return out;
}
// (dosbox3d's page also takes split zips and CD images, which no release of this game comes as)
export const expandSplitZips = async (files) => files;
export const expandCdImages = (files) => files;
export const ISO_LAYOUTS = [];

export function installFiles(FS, root, files) {
  const made = new Set();
  const mkdirp = (path) => {
    if (made.has(path)) return;
    const parent = dir(path);
    if (parent) mkdirp(parent);
    try { FS.mkdir(path); } catch (e) { /* exists */ }
    made.add(path);
  };
  mkdirp(root);
  const lazy = [];
  for (const f of files) {
    const parent = dir(f.path);
    if (parent) mkdirp(root + "/" + parent);
    if (isOpfs(f.data)) {
      // (a file kept in the browser's storage, read by the emulator as it asks: here only its name and size, for
      // DOSBox's stat; web/lazyfile.js)
      FS.writeFile(root + "/" + f.path, new Uint8Array(0));
      FS.lookupPath(root + "/" + f.path).node.usedBytes = f.data.length;
      lazy.push({ path: root + "/" + f.path, opfs: f.data.opfs, size: f.data.length });
    } else {
      FS.writeFile(root + "/" + f.path, f.data);
    }
  }
  return lazy;
}

// -- IndexedDB cache ---------------------------------------------------------
//
// A game is one record in "games" (its files inline), but a browser holds a
// record of some 127 MB at most (Chrome: "the serialized keys and/or value
// are too large"), and TIE Fighter's disc image alone is 594 MB.  So a big
// file (PART_FROM and up), and every file once the record's inline files
// reach INLINE_BUDGET, is kept out of the record, in "parts": pieces of
// PART_SIZE under the keys <game id>/<path>#<n>, the record holding
// { parts, size } in their place.  Records of the first version (every file
// inline) read as they are.

// (a database of its own, should the page share an origin with dosbox3d's)
const DB = "wc1-re-web";
const PART_SIZE = 32 * 1048576, PART_FROM = 8 * 1048576, INLINE_BUDGET = 64 * 1048576;
function openDb() {
  return new Promise((resolve, reject) => {
    const req = indexedDB.open(DB, 2);
    req.onupgradeneeded = () => {
      const db = req.result;
      if (!db.objectStoreNames.contains("games")) db.createObjectStore("games", { keyPath: "id" });
      if (!db.objectStoreNames.contains("parts")) db.createObjectStore("parts", { keyPath: "id" });
    };
    req.onsuccess = () => resolve(req.result);
    req.onerror = () => reject(req.error);
  });
}
function tx(db, mode, fn, stores = ["games"]) {
  return new Promise((resolve, reject) => {
    const t = db.transaction(stores, mode);
    const r = fn(...stores.map((n) => t.objectStore(n)));
    t.oncomplete = () => resolve(r && r.result);
    t.onerror = () => reject(t.error);
    t.onabort = () => reject(t.error);
  });
}
const partKey = (id, path, n) => `${id}/${path}#${n}`;
const partRange = (id) => IDBKeyRange.bound(`${id}/`, `${id}/\uffff`);
export async function saveGame(record) {
  try {
    const db = await openDb();
    let inline = 0;
    const files = [], parts = [];
    for (const f of record.files) {
      const size = f.data.byteLength;
      if (isOpfs(f.data)) {
        files.push({ path: f.path, opfs: f.data.opfs, size });     // (in the browser's file storage already)
      } else if (size >= PART_FROM || inline + size > INLINE_BUDGET) {
        let n = 0;
        for (let at = 0; at < size; at += PART_SIZE, n++) parts.push({ id: partKey(record.id, f.path, n), data: f.data.slice(at, Math.min(size, at + PART_SIZE)) });
        files.push({ path: f.path, parts: n, size });
      } else {
        inline += size;
        files.push(f);
      }
    }
    await tx(db, "readwrite", (games, store) => {
      store.delete(partRange(record.id));
      for (const p of parts) store.put(p);
      games.put({ ...record, files });
    }, ["games", "parts"]);
    db.close();
    return true;
  } catch (e) { console.warn("cannot save the game files in this browser:", e); return false; }
}
export async function loadGames() {
  try {
    const db = await openDb();
    const all = (await tx(db, "readonly", (s) => s.getAll())) || [];
    for (const g of all) {
      g.files = g.files.map((f) => (f.opfs ? { path: f.path, data: new OpfsBytes(f.opfs, f.size) } : f));
      if (!g.files.some((f) => f.parts)) continue;
      const parts = (await tx(db, "readonly", (s) => s.getAll(partRange(g.id)), ["parts"])) || [];
      const byId = new Map(parts.map((p) => [p.id, p.data]));
      g.files = g.files.map((f) => {
        if (!f.parts || isOpfs(f.data)) return f;
        const data = new Uint8Array(f.size);
        let at = 0;
        for (let n = 0; n < f.parts; n++) {
          const piece = byId.get(partKey(g.id, f.path, n));
          if (!piece) throw new Error(`${g.title}: ${f.path} is missing part ${n} in this browser's cache`);
          data.set(new Uint8Array(piece), at); at += piece.byteLength;
        }
        return { path: f.path, data };
      });
    }
    db.close();
    return all;
  } catch (e) { console.warn("cannot read the saved games in this browser:", e); return []; }
}
export async function forgetGame(id) {
  try {
    const db = await openDb();
    // (its files in the browser's file storage go with it)
    const g = await tx(db, "readonly", (s) => s.get(id));
    for (const f of (g && g.files) || []) if (f.opfs) await opfsRemove(f.opfs);
    await tx(db, "readwrite", (games, parts) => { parts.delete(partRange(id)); games.delete(id); }, ["games", "parts"]);
    db.close();
  } catch (e) { /* ignore */ }
}

export function totalSize(files) { return files.reduce((n, f) => n + f.data.byteLength, 0); }
