#!/usr/bin/env python3
"""Copy dosbox3d's Wing Commander multiplayer definitions into this tree.

wc1-re's SDL2 port plays in the same rooms as dosbox3d's WC1 multiplayer, so
it takes its protocol and its room library's contract from there rather than
keeping copies of its own:

    python3 bin/sync-wcnet.py /path/to/dosbox3d [--ref origin/retrovega]

- net/wc1.proto: the messages and fields of dosbox3d's src/wc.proto that WC1
  uses, with their names and numbers;
- wc2/wc2.proto: the same for Wing Commander II (wc2-re's port), which has
  WC1's and its own (turrets, cloaks, the copilot, the in-flight scenes);
- wclobby/include/wclobby.h: wclobby's C API, which wclobby/ implements in
  C++ on lobbylink's C++ client;
- tests/wc1_vectors.h: libprotobuf's encoding (protoc's, against the full
  wc.proto, and against it with its repeated numbers packed) of each message
  in tests/wc1_samples.txt; tests/wc2_vectors.h the same of
  tests/wc2_samples.txt, Wing Commander II's;
- web/wclobby.js: wclobby's C API in JavaScript (src/wclobby_web.js), for
  the port built for the browser;
- web/page/: the browser page, dosbox3d's page cut to wc1-re's port
  (bin/page.py has what is copied and what is changed); web/page-wc2/, the
  same for wc2-re's port of Wing Commander II (bin/page_wc2.py).

The files are read from the git objects at the given ref, so a dirty
checkout does not matter. With --check nothing is written and the exit
status says whether this tree differs. Run `make net-proto` afterwards to
regenerate the nanopb sources.
"""
import argparse
import io
import re
import shutil
import subprocess
import sys
import tarfile
import tempfile
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
import page  # noqa: E402
import page_wc2  # noqa: E402

ROOT = Path(__file__).resolve().parent.parent
PROTO_OUT = ROOT / "net/wc1.proto"
WC2_PROTO_OUT = ROOT / "wc2/wc2.proto"
WCLOBBY_OUT = ROOT / "wclobby/include"
SAMPLES = ROOT / "tests/wc1_samples.txt"
VECTORS_OUT = ROOT / "tests/wc1_vectors.h"
WC2_SAMPLES = ROOT / "tests/wc2_samples.txt"
WC2_VECTORS_OUT = ROOT / "tests/wc2_vectors.h"

# The messages WC1 sends, and the enums they use.
KEEP_TYPES = [
    "FixedVector", "Vector", "Location", "Damage", "WeaponFire", "ShipHealth",
    "Spawn", "Despawn", "ShipUpdate", "GameState", "AutoPilotState",
    "AutoPilotEvent", "Event", "MissionEnd", "PlayerEnd", "Frame", "Connect",
    "Game", "ClientStartMissionReq", "ClientStartBriefingReq", "Chat",
    "Presence", "ServerSendBriefingStart", "Auth", "NetworkMessage",
]

# Fields of those messages that only Wing Commander II, RetroVega or other
# games set. Fields whose type is left out go too.
DROP_FIELDS = {
    "ShipUpdate": {"cloak"},
    "MissionEnd": {"campaign_state"},
    "PlayerEnd": {"landed_on_plus_one"},
    "Frame": {"manned_turret"},
    "Game": {"start_view"},
    "ServerSendBriefingStart": {
        "campaign_state", "mission_ship_table", "nav_point_table",
        "player_mission_ship",
    },
    "NetworkMessage": {"restart_choice"},
    "Presence": {"place", "briefed"},
}

# What Wing Commander II sends besides: a gunner's shots, the stealth
# fighters' cloaks, a drone's copilot keys and the in-flight scenes.
WC2_KEEP_TYPES = KEEP_TYPES[:-1] + [
    "TurretFire", "Cloak", "Copilot", "InFlightScene", "NetworkMessage",
]

# WC2 keeps its own of DROP_FIELDS.
WC2_DROP_FIELDS = {
    "ShipUpdate": {"cloak"},
    "PlayerEnd": {"landed_on_plus_one"},
    "ServerSendBriefingStart": {
        "mission_ship_table", "nav_point_table", "player_mission_ship",
    },
    "NetworkMessage": {"restart_choice"},
    "Presence": {"place", "briefed"},
}

SCALARS = {
    "double", "float", "int32", "int64", "uint32", "uint64", "sint32",
    "sint64", "fixed32", "fixed64", "sfixed32", "sfixed64", "bool", "string",
    "bytes",
}

WCLOBBY_FILES = ["wclobby.h"]
FIELD_RE = re.compile(r"^\s*(optional|required|repeated)\s+([\w.]+)\s+(\w+)\s*=")


def git(repo, *args):
    return subprocess.run(["git", "-C", str(repo), *args], check=True,
                          capture_output=True).stdout


def archive(repo, ref, paths):
    """The files under paths at ref, as {relative path: bytes}."""
    data = git(repo, "archive", "--format=tar", ref, *paths)
    files = {}
    with tarfile.open(fileobj=io.BytesIO(data)) as tar:
        for member in tar.getmembers():
            if member.isfile():
                files[member.name] = tar.extractfile(member).read()
    return files


def top_level_blocks(text):
    """Split a proto file into (name, text) blocks; name is None between them."""
    blocks = []
    lines = text.splitlines(keepends=True)
    i = 0
    pending = []
    while i < len(lines):
        line = lines[i]
        m = re.match(r"^(message|enum)\s+(\w+)\s*\{", line)
        if not m:
            pending.append(line)
            i += 1
            continue
        # Comment lines right above a block belong to it.
        lead = []
        while pending and pending[-1].lstrip().startswith("//"):
            lead.insert(0, pending.pop())
        if pending:
            blocks.append((None, "".join(pending)))
        pending = []
        depth = 0
        body = []
        while True:
            body.append(lines[i])
            depth += lines[i].count("{") - lines[i].count("}")
            i += 1
            if depth == 0:
                break
        blocks.append((m.group(2), "".join(lead + body)))
    if pending:
        blocks.append((None, "".join(pending)))
    return blocks


def filter_block(name, text, keep, drop=None):
    """Drop the fields of a message that WC1 does not use."""
    drop = (DROP_FIELDS if drop is None else drop).get(name, set())
    # A type the message declares inside itself (Copilot.Action) is its own.
    keep = keep | set(re.findall(r"^\s+(?:enum|message)\s+(\w+)", text, re.M))
    lines = text.splitlines(keepends=True)
    out = []
    comments = []
    for line in lines:
        if line.lstrip().startswith("//"):
            comments.append(line)
            continue
        m = FIELD_RE.match(line)
        if m:
            ftype, fname = m.group(2), m.group(3)
            if fname in drop or (ftype not in SCALARS and ftype not in keep):
                comments = []
                continue
        out.extend(comments)
        comments = []
        out.append(line)
    out.extend(comments)
    return "".join(out)


def wc1_proto(source, origin, types=KEEP_TYPES, drop=None, game="Wing Commander 1"):
    keep = set(types)
    blocks = {name: text for name, text in top_level_blocks(source) if name}
    missing = [name for name in types if name not in blocks]
    if missing:
        sys.exit("sync-wcnet: wc.proto has no " + ", ".join(missing))
    parts = [
        "// The " + game + " part of dosbox3d's src/wc.proto, " + origin + ".\n"
        "// Generated by bin/sync-wcnet.py: change it there, not here. The package\n"
        "// names the C types and changes nothing on the wire.\n\n"
        'syntax = "proto2";\n\npackage wcnet;\n',
    ]
    for name in types:
        parts.append("\n" + filter_block(name, blocks[name], keep, drop).rstrip("\n") + "\n")
    return "".join(parts)


def samples(path):
    """The messages of a samples file, as (name, foreign, text)."""
    found = []
    for line in path.read_text().splitlines():
        if line.startswith("## "):
            words = line[3:].split()
            found.append([words[0], "foreign" in words[1:], ""])
        elif found and line and not line.startswith("#"):
            found[-1][2] += line + "\n"
    return found


def packed(source):
    """wc.proto with every repeated number packed, as nanopb always sends them."""
    def pack(m):
        line = m.group(0)
        return line if "packed" in line else line.replace(";", " [packed=true];", 1)
    numbers = "|".join(sorted(SCALARS - {"string", "bytes"}))
    return re.sub(r"^\s*repeated\s+(?:" + numbers + r")\s+\w+\s*=\s*\d+[^;]*;",
                  pack, source, flags=re.M)


def vectors(source, origin, path=SAMPLES):
    """wc1_vectors.h (wc2_vectors.h from wc2_samples.txt): each sample as
    libprotobuf encodes it, from the proto as it is (what DOSBox sends) and
    with its numbers packed (what nanopb sends)."""
    protoc = shutil.which("protoc")
    if protoc is None:
        sys.exit(f"sync-wcnet: protoc is needed to encode tests/{path.name}")
    out = [
        f"/* libprotobuf's encoding of each message in {path.name}, by the\n"
        f"   src/wc.proto of {origin}: as it is, and with every repeated number\n"
        "   packed. Generated by bin/sync-wcnet.py. */\n\n",
    ]
    table = []

    def array(name, data):
        rows = [", ".join(f"0x{b:02x}" for b in data[i:i + 12])
                for i in range(0, len(data), 12)]
        return (f"static const unsigned char {name}[] = {{\n    "
                + ",\n    ".join(rows) + "\n};\n")

    with tempfile.TemporaryDirectory() as tmp:
        Path(tmp, "wc.proto").write_text(source)
        Path(tmp, "packed.proto").write_text(packed(source))
        for name, foreign, text in samples(path):
            encoded = []
            for proto in ("wc.proto", "packed.proto"):
                run = subprocess.run([protoc, "-I", tmp, "--encode=NetworkMessage", proto],
                                     input=text.encode(), capture_output=True)
                if run.returncode != 0:
                    sys.exit(f"sync-wcnet: protoc cannot encode sample {name}:\n"
                             + run.stderr.decode())
                encoded.append(run.stdout)
            out.append(array(f"kSent_{name}", encoded[0]))
            out.append(array(f"kPacked_{name}", encoded[1]))
            table.append(f'    {{ "{name}", {int(foreign)}, kSent_{name}, sizeof(kSent_{name}),\n'
                         f"      kPacked_{name}, sizeof(kPacked_{name}) }},\n")
    out.append("\nstatic const struct {\n    const char *name;\n    int foreign;\n"
               "    const unsigned char *data;\n    size_t size;\n"
               "    const unsigned char *packed;\n    size_t packedSize;\n} kVectors[] = {\n"
               + "".join(table) + "};\n")
    return "".join(out)


def tree(files, prefix, out_dir, extra):
    """The wanted contents of out_dir, as {path: bytes}."""
    wanted = {}
    for path, data in files.items():
        wanted[out_dir / path[len(prefix):]] = data
    for path, data in extra.items():
        wanted[out_dir / path] = data
    return wanted


def main():
    parser = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    parser.add_argument("dosbox3d", type=Path, help="a dosbox3d checkout")
    parser.add_argument("--ref", default="origin/retrovega",
                        help="the dosbox3d commit to copy (default %(default)s)")
    parser.add_argument("--check", action="store_true",
                        help="report differences and write nothing")
    parser.add_argument("--no-page", action="store_true",
                        help="leave web/ as it is: the protocol and the rooms' contract only "
                             "(the page's patches follow dosbox3d's page at their own pace)")
    args = parser.parse_args()

    repo = args.dosbox3d
    commit = git(repo, "rev-parse", "--verify", args.ref + "^{commit}").decode().strip()
    origin = f"dosbox3d {commit[:10]}"

    source = git(repo, "show", f"{commit}:src/wc.proto").decode()
    wanted = {
        PROTO_OUT: wc1_proto(source, origin).encode(),
        WC2_PROTO_OUT: wc1_proto(source, origin, WC2_KEEP_TYPES, WC2_DROP_FIELDS,
                                 "Wing Commander II").encode(),
        VECTORS_OUT: vectors(source, origin).encode(),
        WC2_VECTORS_OUT: vectors(source, origin, WC2_SAMPLES).encode(),
    }

    # The C API, unchanged, beside this tree's C++ implementation of it.
    wclobby = archive(repo, commit, ["wclobby/include/" + f for f in WCLOBBY_FILES])
    wanted.update(tree(wclobby, "wclobby/include/", WCLOBBY_OUT, {}))

    # The browser's: the rooms' library, and the page.
    if not args.no_page:
        read = lambda path: git(repo, "show", f"{commit}:{path}").decode()  # noqa: E731
        wc1 = page.page_files(read)
        for rel, data in list(wc1.items()) + list(page_wc2.page_files(read, wc1).items()):
            wanted[ROOT / rel] = data

    stale = []
    for out_dir in (WCLOBBY_OUT,) if args.no_page else (WCLOBBY_OUT, ROOT / "web/page", ROOT / "web/page-wc2"):
        if out_dir.exists():
            stale += [p for p in out_dir.rglob("*") if p.is_file() and p not in wanted]
    changed = [p for p, data in sorted(wanted.items())
               if not p.exists() or p.read_bytes() != data]

    for path in changed:
        print(("differs: " if args.check else "updated: ") + str(path.relative_to(ROOT)))
    for path in stale:
        print(("extra:   " if args.check else "removed: ") + str(path.relative_to(ROOT)))
    if args.check:
        return 1 if changed or stale else 0
    for path in changed:
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_bytes(wanted[path])
    for path in stale:
        path.unlink()
    if not changed and not stale:
        print(f"Up to date with {origin}.")
    return 0


if __name__ == "__main__":
    sys.exit(main())
