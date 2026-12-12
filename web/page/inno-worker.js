// Runs innoextract (compiled to WebAssembly, see scripts/build-web.sh) on an
// installer and posts the extracted files back.  Everything happens inside
// this worker; nothing leaves the browser.
//
// The installer is read where it is (a File: pieces of it as innoextract asks
// for them), never held whole: GOG's 35th Anniversary Editions of Wing
// Commander are 1.1 GB and 850 MB.  And of such an installer only the game is
// unpacked: its files are listed first, and when a program the page knows
// (`detect`, the registry's executables) sits in a directory of its own, only
// that directory is extracted (the Anniversary Editions' DOS/, 34 MB: the
// release sold before them, beside a Windows version and a patched one),
// and, for a game that comes with a disc (`discs`, X-Wing's BWING.EXE), every
// file of 8 MB and more outside it and outside the installer's furniture: its
// CD image may lie beside the game's folder or above it (the page finds it by
// what is in it, wherever it is).
//
// An installer in several files (GOG's: setup_....exe and setup_....-1.bin beside it) comes as `blobs`, each mounted
// under its own name, as innoextract looks for the slices by name.  And a file the page names in `stream` (Wing
// Commander III's DATA.DAT: 1.86 GB) never reaches memory: it is written, as innoextract unpacks it, into the
// browser's own file storage (OPFS, a synchronous access handle: workers only), and comes back as its name there.
import createInnoextract from "./innoextract.js";
import { gameRoot, keepPath } from "./gamefiles.js";

const OPFS_DIR = "wc-big";

// The installer as a file of innoextract's file system, read from the Blob in windows of 4 MB.
function mountBlob(FS, path, blob) {
  const node = FS.lookupPath(path, { parent: true }).node;
  const file = FS.createFile(node, path.slice(path.lastIndexOf("/") + 1), {}, true, false);
  const reader = new FileReaderSync();
  const WINDOW = 4 * 1048576;
  let at = -1, win = null;
  file.usedBytes = blob.size;   // (its size, as the memory file system reports and seeks by it)
  file.stream_ops = {
    llseek: file.stream_ops.llseek,
    read(stream, buffer, offset, length, position) {
      let done = 0;
      while (done < length && position < blob.size) {
        if (!win || position < at || position >= at + win.length) {
          at = position - (position % WINDOW);
          win = new Uint8Array(reader.readAsArrayBuffer(blob.slice(at, Math.min(blob.size, at + WINDOW))));
        }
        const n = Math.min(length - done, at + win.length - position);
        buffer.set(win.subarray(position - at, position - at + n), offset + done);
        done += n; position += n;
      }
      return done;
    },
  };
}

// The directories to extract, of a listing's paths: [] for everything.  The known program nearest the top says
// where the game is; of several as near, the one with GOG's DOSBox configuration beside it (the DOS release), else
// all of them.  Installer furniture is no place for a game.
const FURNITURE = new Set(["dosbox", "__redist", "__support", "commonappdata", "tmp", "app"]);
const BIG = 8 * 1048576;
// ... and the big files outside those directories (and outside the furniture): `sizes` maps a listed path to its size.
function bigFilesOutside(dirs, paths, sizes) {
  const under = (p, d) => p.toLowerCase().startsWith(d.toLowerCase() + "/");
  return paths.filter((p) => (sizes.get(p) || 0) >= BIG && !dirs.some((d) => under(p, d))
    && !p.split("/").slice(0, -1).some((part) => FURNITURE.has(part.toLowerCase())));
}
function gameDirs(paths, detect) {
  const want = new Set(detect.map((d) => d.toUpperCase()));
  const dirOf = (p) => (p.includes("/") ? p.slice(0, p.lastIndexOf("/")) : "");
  let dirs = [...new Set(paths.filter((p) => want.has(p.slice(p.lastIndexOf("/") + 1).toUpperCase())).map(dirOf))]
    .filter((d) => !d.split("/").some((part) => FURNITURE.has(part.toLowerCase())));
  if (!dirs.length) return [];
  const depth = (d) => (d ? d.split("/").length : 0);
  const top = Math.min(...dirs.map(depth));
  if (top === 0) return [];
  dirs = dirs.filter((d) => depth(d) === top);
  const dos = dirs.filter((d) => paths.some((p) => dirOf(p) === d && /^dosbox[^/]*\.conf$/i.test(p.slice(d.length + 1))));
  return dos.length ? dos : dirs;
}

// The files to stream (their paths under /out, upper case) to OPFS: each open for writing has its writes sent to the
// file's synchronous handle instead of memory (the node's size kept, for seeks from the end).
function streamWrites(FS, targets) {
  const open = FS.open;
  FS.open = function (path, flags, mode) {
    const stream = open.apply(this, arguments);
    const p = (typeof path === "string" ? path : stream.path || "").toUpperCase();
    const t = targets.get(p);
    const writing = typeof flags === "number" ? (flags & 3) !== 0 : /[wa+]/.test(String(flags));
    if (t && writing) {
      stream.stream_ops = Object.assign({}, stream.stream_ops, {
        write(st, buffer, offset, length, position) {
          t.handle.write(buffer.subarray(offset, offset + length), { at: position });
          t.size = Math.max(t.size, position + length);
          st.node.usedBytes = t.size;
          return length;
        },
      });
    }
    return stream;
  };
}

self.onmessage = async (ev) => {
  const { type, detect = [], discs = [], stream = [], streams = [] } = ev.data;
  if (type !== "extract") return;
  const blobs = ev.data.blobs || [{ name: "setup.exe", blob: ev.data.blob }];
  const blob = blobs[0].blob;
  const safe = (n) => n.replace(/[\\/:*?"<>|]/g, "_");
  const main = "/in/" + safe(blobs[0].name);
  const log = (line) => self.postMessage({ type: "log", line });
  try {
    // (a run of innoextract: a module of its own each time, as a program is run once)
    const run = async (args, print, setup) => {
      const Module = await createInnoextract({ print, printErr: log, locateFile: (p) => new URL(p, import.meta.url).href });
      Module.FS.mkdir("/in"); Module.FS.mkdir("/out");
      for (const b of blobs) mountBlob(Module.FS, "/in/" + safe(b.name), b.blob);
      if (setup) setup(Module.FS);
      const status = Module.callMain([...args, main]);
      if (status) throw new Error(`innoextract exited with status ${status}`);
      return Module.FS;
    };
    // --gog also picks up GOG Galaxy style split files; --exclude-temp skips the
    // installer's own temp files; the language filter keeps one copy of
    // files that exist per language.
    const common = ["--quiet", "--gog", "--exclude-temp", "--language", "en-US"];
    log(`running innoextract on ${(blobs.reduce((n, b) => n + b.blob.size, 0) / 1048576).toFixed(1)} MB${blobs.length > 1 ? ` (${blobs.length} files)` : ""}`);
    const paths = [], sizes = new Map();
    const UNITS = { B: 1, KiB: 1024, MiB: 1048576, GiB: 1073741824 };
    // (the listing without --quiet, which leaves the sizes out: its file lines only, " - "game.gog" [en-US] (85.3 MiB)",
    // several names sharing one file's bytes before its size)
    await run(["--list", "--color=false", "--progress=false", ...common.filter((o) => o !== "--quiet")], (line) => {
      if (!/^\s*- "/.test(line)) return;
      const size = /\(([\d.]+) (B|KiB|MiB|GiB)\)(?: - overwritten)?\s*$/.exec(line);
      for (const m of line.matchAll(/"([^"]+)"/g)) {
        const p = m[1].replace(/\\/g, "/");
        paths.push(p);
        if (size) sizes.set(p, Number(size[1]) * UNITS[size[2]]);
      }
    });
    // (wc1-re's page: the game's data, by gamefiles.js's rule: the Kilrathi Saga's GAMEDAT and STREAMS, or the DOS
    // release's GAMEDAT, without the videos the port does not play; nothing goes to the browser's own storage)
    const root = gameRoot(paths);
    const prefix = root ? root + "/" : "";
    const take = root === null ? [] : paths.filter((p) => p.toUpperCase().startsWith(prefix.toUpperCase()) && keepPath(p.slice(prefix.length)));
    if (take.length) log(`${paths.length} files in the installer: unpacking ${take.length} of ${root || "its top"}`);
    const FS = await run(["--extract", ...common, ...take.flatMap((p) => ["--include", "/" + p]), "--output-dir", "/out"], log);
    const streamed = new Map();
    const files = [];
    const walk = (dirPath, rel) => {
      for (const name of FS.readdir(dirPath)) {
        if (name === "." || name === "..") continue;
        const full = dirPath + "/" + name;
        const st = FS.stat(full);
        const path = rel ? rel + "/" + name : name;
        if (FS.isDir(st.mode)) walk(full, path);
        else if (streamed.has(path.toUpperCase())) { const t = streamed.get(path.toUpperCase()); files.push({ path, opfs: t.opfs, size: t.size }); }
        else files.push({ path, data: FS.readFile(full).buffer });
      }
    };
    walk("/out", "");
    log(`extracted ${files.length} files`);
    self.postMessage({ type: "done", files }, files.filter((f) => f.data).map((f) => f.data));
  } catch (e) {
    self.postMessage({ type: "error", message: e && e.message ? e.message : String(e) });
  }
};
