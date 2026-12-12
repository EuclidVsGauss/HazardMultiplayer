# Hazard: Revenge — Multiplayer

A multiplayer mode for *Hazard* (해저드) using the reverse engineered engine [Hazard: Revenge](https://github.com/EuclidVsGauss/HazardRevenge). 

![Four clients in the same scene](screenshots/multiplayer.png)

The engine itself is not copied here: it comes from the
[HazardRevenge](https://github.com/EuclidVsGauss/HazardRevenge) repository, included as the git submodule
`HazardRevenge/`. The multiplayer build compiles that source unchanged; the handful of engine files that need
hooks are copied and patched at configure time (`common/engine_patches.json`).

## How it works

The server runs every scene that has players in it, using the same engine code as the clients. Clients
send their mouse and keyboard input; the server orders it into tick frames and sends them to every client
in the scene. Each client then runs its scene in lockstep. Clients report a hash of their scene state, and a
client whose hash disagrees is rebuilt from the server's copy. Details:

* [`common/README.md`](common/README.md): how several players fit into a single-player engine, and the determinism rules
* [`server/README.md`](server/README.md): server options, accounts, validation
* [`client/README.md`](client/README.md): client options and how to play
* [`messages/PROTOCOL.md`](messages/PROTOCOL.md): the network protocol

## Getting the code

Clone with the submodule:

    git clone --recursive https://github.com/EuclidVsGauss/HazardMultiplayer.git

If you already cloned without `--recursive`:

    git submodule update --init

To use another HazardRevenge checkout instead of the submodule, pass `-DHZ_ENGINE_DIR=<path>` to CMake.

## Requirements

* CMake ≥ 3.16, a C++17 compiler (tested with Apple Clang on macOS), Python 3 (for the patch step)
* SDL3. It is found through CMake or pkg-config (e.g. `brew install sdl3`); if neither finds it, CMake
  downloads and builds it.
* The game data: `hazard.pak`, `visual.pak`, `music.pak` from the original game. They are not included.
  (Copied straight from the CD they are named `_hazard.pa_` etc. and need to be renamed.)

## Build

    cmake -S server -B build/server -DCMAKE_BUILD_TYPE=Release
    cmake --build build/server

    cmake -S client -B build/client -DCMAKE_BUILD_TYPE=Release
    cmake --build build/client

This gives `build/server/hazard_server`, `build/server/hazard_sim_selftest` and
`build/client/hazard_client`. Build the server and the clients from the same checkout (same commit of
this repository and of the submodule): lockstep needs every machine to run exactly the same simulation
code, and the server refuses clients whose engine fingerprint differs.

## Run

Start the server:

    build/server/hazard_server --data /path/to/game

Start a client for each player (on the same machine or others):

    build/client/hazard_client --server 127.0.0.1 --name alice --password secret --data /path/to/game

`/path/to/game` is the directory with the three `.pak` files. The first login with a name creates the
account. In the main menu, **New Game** lets you pick two of the ten characters for a new team; **Load Game**
lists your teams on the server. The server listens on TCP port 27960 (`--port`) and keeps accounts and
world progress in `./saves` (`--saves`).

In the game, press **Enter** to chat: plain text goes to everybody in your scene, `/w name text` to one
player, `/who` lists who is online. Everything else plays as in single-player; see
[`client/README.md`](client/README.md) for the differences.

## Testing

Determinism self-test (runs a scene in the several ways the server and clients run it and compares the
state hashes tick by tick):

    build/server/hazard_sim_selftest /path/to/game

It ends with `DETERMINISTIC`. A quick end-to-end check with two headless bot clients:

    build/server/hazard_server --data /path/to/game --saves /tmp/hz-saves &
    build/client/hazard_client --name alice --password pw --data /path/to/game --headless --bot --new-team rick,armi --duration 20 &
    build/client/hazard_client --name bob --password pw --data /path/to/game --headless --bot --new-team doviche,shasha --duration 20
    kill -INT %1

Each client prints `done: ... 0 desyncs`, and the server prints `0 mismatches` when it shuts down.

Network message round-trip test:

    cmake -S messages -B build/messages && cmake --build build/messages && build/messages/hznet_roundtrip

## Updating the engine

    cd HazardRevenge && git pull && cd ..
    git add HazardRevenge && git commit -m "Update HazardRevenge"

If a change in the engine source makes one of the patches in `common/engine_patches.json` stop matching,
the CMake configure step fails and names the patch. After any engine update, rerun `hazard_sim_selftest`.

## Layout

| directory | |
|---|---|
| `HazardRevenge/` | the engine source (git submodule) |
| `common/` | the multiplayer runtime shared by server and client, and the engine build (`HazardEngine.cmake`) |
| `server/` | `hazard_server` and the determinism self-test |
| `client/` | `hazard_client` |
| `messages/` | the network message definitions (header-only) and the protocol description |
