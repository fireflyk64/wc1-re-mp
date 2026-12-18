# wc1-re-mp

Co-op multiplayer for [wc1-re](https://github.com/neuromancer/wc1-re)'s SDL2 port of Wing Commander, on the protocol of [dosbox3d](https://github.com/fireflyk64/dosbox3d)'s Wing Commander multiplayer. With it, the SDL2 port, a native DOSBox and the [browser version](https://fireflyk64.github.io/dosbox/) can fly one mission together, in any mix: over TCP, or in lobbylink's WebRTC rooms, which are the browser's only way to play.

wc1-re takes this repository as a submodule, `third_party/wc1-re-mp`, so the port's multiplayer lives here and wc1-re keeps only the calls into it. [wc2-re](https://github.com/neuromancer/wc2-re)'s port of Wing Commander II takes it the same way, for dosbox3d's WC2 multiplayer: its session is `wc2/`, on the same transport, rooms, lobby and launcher tab.

## License

BSD 2-Clause (`LICENSE`), so the code can be reused under other licenses, wc1-re's GPL 3 among them. The libraries under `third_party/` are submodules under their own licenses: see the table below.

## What is here

| Directory | What it is |
| --- | --- |
| `net/` | The port's co-op session, a host or a wingman following dosbox3d's WC1 layer step by step: the handshake, briefing, start state, frame exchange, shared endings and score (`session.c`); who decides what (`hooks.c`: the host owns the NPCs, each human their own ship's damage); the other side's events played into the game (`replay.c`); the game's structs as the messages (`wire.c`); TCP and rooms (`transport.c`, `link.c`); the page's lobby inside a room (`lobby.c`); the chat line (`chat.c`); the launcher's and command line's co-op choices (`launch.c`). They define what wc1-re declares in `src/port/net/net.h` and `launch.h`, the calls of its original files and its launcher. |
| `net/wc1.proto`, `wc1.pb.*` | The WC1 part of dosbox3d's `src/wc.proto`, and the C that nanopb generates from it (`make net-proto` in wc1-re). |
| `wc2/` | Wing Commander II's session for wc2-re's port, as dosbox3d's WC2 layer has it: the host's campaign record taken over at "Fly mission", the seats of the missions the story flies alone (the gunner in the leader's turrets, the drone that rides as its copilot), the stealth fighters' cloaks, and WC2's tables (`session.c`, `hooks.c`, `replay.c`, `wire.c`, `chat.c`); `wc2.proto`, the WC2 part of `src/wc.proto`. wc2-re's Makefile includes `port.mk` with `WC_MP_GAME=wc2`, which builds these with `net/`'s transport, link, lobby and launcher options; the shared files take WC2's messages and its names on the pages from `NET_MESSAGES_H` and `NET_LOBBY_NAMES_H` (`wc2/lobby_names.h`), and for WC1 compile to what they did before. |
| `wclobby/` | The room library: dosbox3d's wclobby C API (`include/wclobby.h`) in C++, on lobbylink's C++ client and libdatachannel. Rooms (`room.cpp`), the browser pages' public lobby (`hall.cpp`) and its chat rules (`chatfilter.cpp`). A CMake project of its own, with nothing of wc1-re's in it. |
| `web/` | The browser, for wc1-re's port built for it (`make modern-web`): `page/`, the page that runs it, which is dosbox3d's page cut to this game (made by `bin/sync-wcnet.py`, `bin/page.py`); `wclobby.js`, dosbox3d's wclobby C API in JavaScript on the page's lobbylink client (its `src/wclobby_web.js`); `lobby.c`, which only joins the page's room, as the page is the lobby there; `build-innoextract.sh`, innoextract for WebAssembly, which unpacks GOG's installers in the page. |
| `launcher/` | The Multiplayer tab of wc1-re's Slint launcher: its layout and state (`multiplayer.slint`, the `Multiplayer` global) and its C++ (`multiplayer.cpp`). |
| `tests/` | The codec against libprotobuf's bytes (`codec_test.c`, with dosbox3d's encodings in `wc1_vectors.h`, and Wing Commander II's in `wc2_vectors.h` built with `NET_CODEC_WC2`), the chat rules (`chatfilter_test.cpp`), the session's fuzzers (`net_fuzz.c` on wc1-re's flight harness, `wc2_net_fuzz.c` on wc2-re's, both run by `net_fuzz.py`), and a cross-play run with the live browser page (`crossplay.sh`). |
| `bin/sync-wcnet.py` | Copies `wc1.proto` and `wc2/wc2.proto`, `wclobby.h`, the test vectors, `wclobby_web.js` and the page (`bin/page.py`: what is copied and what is changed) from a dosbox3d checkout; `--check` reports differences. |
| `port.mk` | The rules wc1-re's Makefile includes. |

## In wc1-re

```sh
git submodule update --init --recursive
make modern-gui MODERN_NET=1
```

- **The build:** with `MODERN_NET=1`, as its releases build, wc1-re's `Makefile` includes `port.mk`, which compiles `net/` with the game and builds the room libraries with CMake. Without CMake, or with `MODERN_LOBBY=0`, the port has TCP games only. Without `MODERN_NET=1`, wc1-re links its `src/port/net/none.c` instead and needs nothing from here.
- **The launcher:** wc1-re's `launcher.slint` imports `launcher/multiplayer.slint`, and its CMake compiles `launcher/multiplayer.cpp`; without `MODERN_NET=1`, the launcher has no Multiplayer tab. The tab's text is translated in the launcher's catalogs (`translations/*/LC_MESSAGES/launcher.po` in wc1-re), in the context `LauncherWindow`.
- **The browser:** `make modern-web` in wc1-re builds the port with Emscripten, co-op always in it, and puts it in a site with `web/page/` (`out-web/site`). The page takes GOG's installers (the Kilrathi Saga from the 35th Anniversary Edition's, or the DOS release) or a zip of the game's folder, and flies in the rooms and public lobby of dosbox3d's page and the native port. `port.mk` takes `web/lobby.c` for `net/lobby.c` and links `web/wclobby.js`; the page hands the game its room (`Module.lobbyGame`) and lobbylink's client (`Module.P2PGame`).
- **A password:** `WCPASSWORD` (wc1-re's `--password=` and its launcher's field set it; none by default; the spaces around it dropped, 64 characters at most, as the page takes it) is settled in the room before anyone flies (`net/lobby.c`, as dosbox3d's page does): a hello says whether a pilot's game has one, never which; a guest whose game has one says it to a host whose game has one too, and that host turns away a guest with another, or none, which leaves the room and says why. With no password nothing more is said than before. On each link (`Auth` in `net/wc1.proto`, `net/transport.c`) the host's password decides: a host with one takes nothing from a guest until the guest's has come, the same; a host with none takes everyone, and a room's guest whose host has none flies without its own. It is sent as it is, to the host alone: it keeps strangers out of a TCP game or a room's game, and is no secret from whoever carries the link. The console says "You have set password of length N" or "You have no password set".
- **Checks:** `make check-net` in wc1-re runs the codec and chat-rule tests; in wc2-re (`WC_MP_GAME=wc2`) the codec test is Wing Commander II's, against `wc2_vectors.h`. `tests/crossplay.sh port-host|page-host` flies a mission with the live page; it needs the GOG installer and Playwright. `make check-fuzz-net` builds `tests/net_fuzz.c` on wc1-re's flight fuzzer, with AddressSanitizer and UndefinedBehaviorSanitizer: it flies a mission and hands the session messages as a guest or a host would send them, first the seeds in `tests/net_fuzz.py` (fields out of their range among them), then libFuzzer's variations of them. wc2-re's `make check-fuzz-net` does the same for WC2's session (`tests/wc2_net_fuzz.c`, `net_fuzz.py --game wc2`) in its first mission, and hands each host's briefing to the engine as the campaign loop would: a campaign record the session takes over must not stop the game.

## The libraries

| Submodule | Pinned to | License |
| --- | --- | --- |
| `lobbylink` | [danielrh/lobbylink](https://github.com/danielrh/lobbylink) 0d7ad1a, master | BSD 2-Clause; its nlohmann/json MIT |
| `libdatachannel` | [fireflyk64/libdatachannel](https://github.com/fireflyk64/libdatachannel/commits/wc1) 72d44ff: master 9e42762 and a commit that verifies WebSocket certificates on Windows when roots are given | MPL 2.0; usrsctp BSD 3-Clause; plog MIT |
| `mbedtls` | [fireflyk64/mbedtls](https://github.com/fireflyk64/mbedtls/commits/wc1-4.3.0) 471d8a0: the Mbed TLS 4.3.0 release archive, unpacked | Apache 2.0 or GPL 2.0+ |
| `utf8proc` | JuliaStrings/utf8proc v2.12.0 | MIT |
| `certifi` | certifi/python-certifi 2026.11.20, for Mozilla's root certificates | MPL 2.0 |
| `nanopb` | nanopb/nanopb 0.4.9.3 | zlib |

Mbed TLS's git tags lack the files its releases generate, so its fork's branch is the release archive as one commit; `diff -r` against `mbedtls-4.3.0.tar.bz2` (SHA-256 `1c87cba0…`) checks it.

## Elsewhere

`wclobby/` depends on nothing of wc1-re's, so dosbox3d (its `retrovega` branch, which has the same C API in Rust) could take this repository as a submodule too and build the room library from it.
