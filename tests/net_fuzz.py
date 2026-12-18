#!/usr/bin/env python3
"""Run the co-op session's fuzzer on a player's game data: WC1's
(tests/net_fuzz.c, on wc1-re's Kilrathi Saga installation) or, with --game
wc2, Wing Commander II's (tests/wc2_net_fuzz.c, on wc2-re's installation).

The installation is copied to a disposable directory. The seed messages
below are written to the corpus with protoc, replayed one by one, and then
libFuzzer mutates them for --time seconds. libFuzzer flags follow --.
"""
import argparse
import os
from pathlib import Path
import shutil
import struct
import subprocess
import sys
import tempfile

ROOT = Path(__file__).resolve().parent.parent

# A gun record as WC.EXE keeps it: type word, hardpoint word, disabled byte.
LASER = r'"\030\000\001\000\000"'
A_SHIP = r'"\000\000\001\000\000"'
DUMB_FIRE = r'"\034\000\001\000\000"'
FAR_HARDPOINT = r'"\030\000\350\003\000"'
HEALTH = "shield: 60 shield: 60 shield_max: 60 shield_max: 60 armor: 40 armor: 40 armor: 40 armor: 40"

# name: (a guest's message?, NetworkMessage texts). The out-of-range ones are
# what the reviews of 2026-12-01 and 2026-12-04 crashed or held the game with,
# and their neighbours.
SEEDS = {
    "guest-fire": (1, ["frame { event { fire { gun_id: 0 shooter: 1 client_seq: 1 } } }"]),
    "guest-fire-record": (1, [f"frame {{ event {{ fire {{ gun_id: 1 shooter: 1 gun: {LASER} guns: 4 }} }} }}"]),
    "guest-fire-far-gun": (1, ["frame { event { fire { gun_id: 2000 shooter: 1 } } }"]),
    "guest-fire-ship-type": (1, [f"frame {{ event {{ fire {{ gun_id: 0 shooter: 1 gun: {A_SHIP} guns: 4 }} }} }}"]),
    "guest-fire-many-guns": (1, [f"frame {{ event {{ fire {{ gun_id: 9 shooter: 1 gun: {LASER} guns: 200 }} }} }}"]),
    "guest-fire-far-hardpoint": (
        1, [f"frame {{ event {{ fire {{ gun_id: 0 shooter: 1 gun: {FAR_HARDPOINT} guns: 4 }} }} }}"]),
    "guest-fire-far-target": (1, ["frame { event { fire { gun_id: 0 shooter: 1 target: 70000 } } }"]),
    "guest-damage": (1, ["frame { event { damage { ship_id: 2 shooter: 1 quantity: 20 } } }"]),
    "guest-damage-far-shooter": (1, ["frame { event { damage { ship_id: 1 shooter: 30000 quantity: 20 } } }"]),
    "guest-damage-far-target": (1, ["frame { event { damage { ship_id: 30000 shooter: 1 quantity: 20 } } }"]),
    "guest-update": (
        1, [f"frame {{ update {{ ship_id: 1 loc {{ set_speed: 250 }} health {{ {HEALTH} state_byte: 200 "
            "gun_damage: 200 core_hp: 4 } } }"]),
    "guest-end": (1, [r'frame { player_end { state: EndLand objective_flags: "\001\001" } }']),
    "guest-zero-hits": (1, ["frame { " + "event { damage { ship_id: 2 shooter: 1 quantity: 0 } } " * 200 + "}"]),
    "guest-many-hits": (1, ["frame { " + "event { damage { ship_id: 2 shooter: 1 quantity: 1 } } " * 300 + "}"] * 4),
    "host-spawn": (0, ["frame { event { spawn { mission_ship_id: 2 situation_id: 0 ship_id: 3 pilot: 255 } } }"]),
    "host-spawn-far-ship": (0, ["frame { event { spawn { mission_ship_id: 20000 situation_id: 0 ship_id: 3 } } }"]),
    "host-spawn-far-nav": (0, ["frame { event { spawn { mission_ship_id: 2 situation_id: 20000 ship_id: 3 } } }"]),
    "host-spawn-far-pilot": (
        0, ["frame { event { spawn { mission_ship_id: 2 situation_id: 0 ship_id: 3 pilot: 200 again: true } } }",
            "frame { event { despawn { ship_id: 3 shooter: 0 explode: 1 destroyed: true } } }"]),
    "host-fire": (0, [f"frame {{ event {{ fire {{ gun_id: 0 shooter: 0 ship_id: 20 gun: {LASER} guns: 2 }} }} }}"]),
    "host-fire-far-gun": (0, ["frame { event { fire { gun_id: 2000 shooter: 0 } } }"]),
    # (more guns than a ship has, then the host gone: the game's AI fires every slot the count takes in)
    "host-fire-many-guns": (
        0, [f"frame {{ event {{ fire {{ gun_id: 9 shooter: {s} gun: {LASER} guns: 10 }} }} }}" for s in range(2, 10)]),
    # (a missile that fires: its missile in the slot of its shooter, gone, makes the owners a cycle)
    "host-fire-from-missile": (
        0, [f"frame {{ event {{ fire {{ gun_id: 0 shooter: 2 ship_id: 7 gun: {DUMB_FIRE} guns: 1 }} }} }}",
            "frame { event { despawn { ship_id: 2 } } }",
            f"frame {{ event {{ fire {{ gun_id: 0 shooter: 7 ship_id: 2 gun: {DUMB_FIRE} guns: 1 }} }} }}"]),
    "host-damage": (
        0, [f"frame {{ event {{ damage {{ ship_id: 0 shooter: 30000 quantity: 5 result {{ {HEALTH} state_byte: 200 }} }} }} }}"]),
    "host-despawn-far": (0, ["frame { event { despawn { ship_id: 0 shooter: 30000 explode: 1 } } }",
                             "frame { event { despawn { ship_id: 40 shooter: 63 } } }"]),
    "host-flyby": (0, ["frame { event { autopiloting { cam_ship_type: 12 cam_mode: 0 duration: 3 } } }",
                       "frame { event { autopiloting { finish_camera: true } } }"]),
    "host-flyby-far-ship": (0, ["frame { event { autopiloting { cam_ship_type: 12 cam_mode: 5000 duration: 3 } } }"]),
    "host-flyby-far-view": (0, ["frame { event { autopiloting { cam_ship_type: 5000 cam_mode: 0 duration: 3 } } }"]),
    "host-flyby-long": (0, ["frame { event { autopiloting { cam_ship_type: 12 cam_mode: 0 duration: 4000000 } } }"]),
    "host-flyby-carrier-view": (0, ["frame { event { autopiloting { cam_ship_type: 13 cam_mode: 0 duration: 3 } } }"]),
    "host-flyby-chain": (
        0, ["frame { " + "event { autopiloting { cam_ship_type: 12 cam_mode: 0 duration: 240 } } " * 50 + "}"]),
    "host-update": (
        0, [f"frame {{ update {{ ship_id: 0 loc {{ set_speed: 250 }} health {{ {HEALTH} state_byte: 200 "
            "gun_damage: 200 } } humans: 0 humans: 1 humans: 70000 rocks: 0 mode: 2 wing_bumps: 1 }"]),
    "host-start": (
        0, ["game { assigned_player_id: 70000 seat: 9 fps: 4000000 protocol: 2 starting_state { rocks: 2 } } "
            "epoch: 3 frame_number: 9"]),
    "host-end": (
        0, [r'frame { mission_end { game_update: EndLand victory_points_plus_one: 70000 landed_on_plus_one: 70000 '
            r'objective_flags: "\377\377\377" mission_tree_progress: "\377\377\377\377" } }']),
    "host-briefing": (
        0, ["briefing_start { mission_id: 70000 series_id: 70000 rocks: 9 mission_tree_progress: \""
            + r"\377" * 152 + "\" }"]),
}


# Wing Commander II's campaign record (CampaignGlobals, wc2-re's
# include/game_data.h) as STARTGLB.000 starts it: 769 words, campaign 0,
# series 1, 32 pilots alive. FIELDS changes words of it by byte offset.
def wc2_record(words=769, **fields):
    offsets = {"word_count": 0x00, "slot": 0x02, "series": 0x04, "mission": 0x06, "chalkboard": 0x0E,
               "arcade_state": 0x12, "pilot_count": 0x9E}
    record = bytearray(words * 2)
    values = {"word_count": words, "series": 1, "pilot_count": 32, **fields}
    for name, value in values.items():
        struct.pack_into("<h" if value < 0 else "<H", record, offsets[name], value)
    for pilot in range(32):
        struct.pack_into("<H", record, 0xA0 + 2 * pilot, 1)
    return '"' + "".join(f"\\{byte:03o}" for byte in record) + '"'


def wc2_briefing(record, series=1, mission=0):
    return f"briefing_start {{ series_id: {series} mission_id: {mission} rocks: 1 campaign_state: {record} }}"


# Wing Commander II's (wc2.proto): WC1's messages that it shares, its own
# events, and the host's briefing, whose campaign record replaces the
# wingman's own. The review of 2026-12-18 stopped a wingman's game with a
# record of 31 pilots; the others are the record's other values the engine
# trusts, and their neighbours.
WC2_SEEDS = {
    **{name: SEEDS[name] for name in (
        "guest-fire", "guest-fire-far-gun", "guest-damage", "guest-damage-far-shooter", "guest-end",
        "host-spawn", "host-spawn-far-ship", "host-spawn-far-nav", "host-fire-far-gun", "host-despawn-far",
        "host-flyby", "host-flyby-far-view", "host-update", "host-start", "host-end")},
    "guest-turret": (1, ["frame { event { turret { right { x: 256 y: 0 z: 0 } up { x: 0 y: 256 z: 0 } "
                         "fore { x: 0 y: 0 z: 256 } offset { x: 0 y: 0 z: 0 } barrels: 9 } } manned_turret: 7 }"]),
    "guest-copilot": (1, ["frame { event { copilot { action: SHIELDS_TO_GUNS } } "
                          "event { copilot { action: SPEED_UP } } }"]),
    "host-cloak": (0, ["frame { event { cloak { ship_id: 3 on: true } } event { cloak { ship_id: 30000 } } }"]),
    "host-scene": (0, ["in_flight_scene { scene: 70000 }", "in_flight_scene { scene: 1 }"]),
    "host-end-record": (0, ["frame { mission_end { game_update: EndLand campaign_state: "
                            + wc2_record(pilot_count=31) + " } }"]),
    "host-briefing": (0, [wc2_briefing(wc2_record())]),
    "host-briefing-far-mission": (0, [wc2_briefing(wc2_record(), series=70000, mission=70000)]),
    "host-briefing-short-record": (0, [wc2_briefing(wc2_record(words=200))]),
    "host-briefing-31-pilots": (0, [wc2_briefing(wc2_record(pilot_count=31))]),
    "host-briefing-no-pilots": (0, [wc2_briefing(wc2_record(pilot_count=-1))]),
    "host-briefing-other-length": (0, [wc2_briefing(wc2_record(word_count=770))]),
    "host-briefing-other-campaign": (0, [wc2_briefing(wc2_record(slot=2))]),
    "host-briefing-far-outcome": (0, [wc2_briefing(wc2_record(arcade_state=9))]),
    "host-briefing-far-cockpit": (0, [wc2_briefing(wc2_record(chalkboard=7))]),
    "host-briefing-far-wipe": (0, [wc2_briefing(wc2_record(chalkboard=0x0A00))]),
    "host-briefing-twice": (0, [wc2_briefing(wc2_record(pilot_count=31)), wc2_briefing(wc2_record())]),
}

# What each game's fuzzer needs: its messages, the installation's
# directories (the first required), where the disposable copy goes, and what
# stays out of it (saves and settings, which the game writes beside the data).
GAMES = {
    "wc1": {"proto": ROOT / "net" / "wc1.proto", "seeds": SEEDS, "needs": ("GAMEDAT", "STREAMS"),
            "takes": (), "variable": "WC1_FLIGHT_DATA", "excluded": ("SAVEGAME.WLD", "WINGCMDR.CFG"),
            "about": "Kilrathi Saga installation (GAMEDAT and STREAMS)"},
    "wc2": {"proto": ROOT / "wc2" / "wc2.proto", "seeds": WC2_SEEDS, "needs": ("GAMEDAT",),
            "takes": ("STREAMS",), "variable": "WC2_TEST_ROOT",
            "unset": ("WC2_FLIGHT_SEEDS", "WC2_FLIGHT_LIST"),
            "excluded": ("WC2.CFG", "WINGCMDR.CFG", "TAPE.TMP", "MEM.$$$", "ERR.$$$", "LOGFILE.TXT",
                         "SAVEGAME", "TEMPGLOB"),
            "about": "Wing Commander II installation (GAMEDAT; STREAMS optional)"},
}


def write_seeds(corpus, game):
    proto = game["proto"]
    for name, (from_client, messages) in game["seeds"].items():
        data = bytes([from_client])
        for text in messages:
            encoded = subprocess.run(
                ["protoc", f"--proto_path={proto.parent}", "--encode=wcnet.NetworkMessage", proto.name],
                input=text.encode(), stdout=subprocess.PIPE, check=True).stdout
            data += struct.pack("<H", len(encoded)) + encoded
        (corpus / name).write_bytes(data)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("fuzzer", type=Path)
    parser.add_argument("data", type=Path, help="the game's installation: WC1's Kilrathi Saga (GAMEDAT and "
                        "STREAMS) or Wing Commander II's (GAMEDAT)")
    parser.add_argument("--game", choices=GAMES, default="wc1", help="whose session the fuzzer runs")
    parser.add_argument("--time", type=int, default=60, help="seconds of fuzzing after the seeds (0: seeds only)")
    parser.add_argument("--corpus", type=Path, help="persistent input corpus; defaults beside the fuzzer")
    parser.add_argument("--replay", type=Path, help="replay one saved input and stop")
    arguments = sys.argv[1:]
    split = arguments.index("--") if "--" in arguments else len(arguments)
    args = parser.parse_args(arguments[:split])
    game = GAMES[args.game]
    fuzzer = args.fuzzer.resolve()
    if not fuzzer.is_file():
        parser.error(f"build the fuzzer first: {fuzzer}")
    directories = ({path.name.upper(): path for path in args.data.resolve().iterdir() if path.is_dir()}
                   if args.data.is_dir() else {})
    if not set(game["needs"]) <= directories.keys():
        parser.error(f"supply a {game['about']}")
    corpus = (args.corpus or fuzzer.parent / "net-corpus").resolve()
    artifacts = fuzzer.parent / "net-artifacts"
    corpus.mkdir(parents=True, exist_ok=True)
    artifacts.mkdir(parents=True, exist_ok=True)
    write_seeds(corpus, game)
    env = dict(os.environ, SDL_VIDEODRIVER="dummy", SDL_AUDIODRIVER="dummy", ASAN_OPTIONS="detect_leaks=0",
               UBSAN_OPTIONS="halt_on_error=0:print_stacktrace=1")
    with tempfile.TemporaryDirectory(prefix=f"{args.game}-net-fuzz-") as scratch:
        # The game writes its saves and settings beside the data.
        def ignore(_directory, names):
            return [name for name in names if name.upper().startswith(game["excluded"])]

        for directory in (*game["needs"], *game["takes"]):
            if directory in directories:
                shutil.copytree(directories[directory], Path(scratch) / directory, ignore=ignore)
        env[game["variable"]] = scratch
        for variable in game.get("unset", ()):
            env.pop(variable, None)
        common = ["-timeout=120", "-detect_leaks=0", f"-artifact_prefix={artifacts}{os.sep}"]
        if args.replay:
            runs = [[str(fuzzer), str(args.replay.resolve()), *common]]
        else:
            runs = [[str(fuzzer), *(str(corpus / name) for name in game["seeds"]), *common]]
            if args.time > 0:
                runs.append([str(fuzzer), str(corpus), "-max_len=4096", f"-max_total_time={args.time}",
                             *common, *arguments[split + 1:]])
        for command in runs:
            # The game's own undefined behaviour is reported and goes on (the flight fuzzer's
            # rule); an index out of its table is what this fuzzer is for, and fails the run.
            indexes = 0
            with subprocess.Popen(command, env=env, stdout=subprocess.PIPE, stderr=subprocess.STDOUT,
                                  text=True, encoding="utf-8", errors="replace") as process:
                for line in process.stdout:
                    print(line, end="", flush=True)
                    indexes += "out of bounds for type" in line
                status = process.wait()
            if status:
                raise SystemExit(f"The session's fuzzer exited with status {status}; inputs in {artifacts}")
            if indexes:
                raise SystemExit(f"The session's fuzzer indexed out of bounds {indexes} times; see above")


if __name__ == "__main__":
    main()
