# server/: Hazard: Revenge multiplayer server

The authority of the shared world. It runs every live scene with the engine from `HazardRevenge/src/` (through
`common/`), orders all player input into tick frames (see `messages/PROTOCOL.md`), checks the clients'
state hashes, decides what single-player decided locally (where a party goes through a gate, when an empty
scene is reset, where a wiped-out party is revived), relays chat and stores profiles and the world flags.

## Build

Needs CMake, a C++17 compiler, Python 3 (for the engine patch step) and SDL3 (found via CMake or
pkg-config, else downloaded). The server opens no window and no audio device (SDL's dummy drivers).

    cmake -S server -B build/server -DCMAKE_BUILD_TYPE=Release
    cmake --build build/server

This builds `hazard_server` and `hazard_sim_selftest` (see `common/README.md`). Build the client from the
same checkout: the login checks that both were built from the same game code.

## Run

    build/server/hazard_server --data <dir with hazard.pak, visual.pak, music.pak>

| option | default | |
|---|---|---|
| `--port` | 27960 | TCP port |
| `--saves` | `./saves` | profiles (`<name>.profile`) and `world.flags` |
| `--scene-reset` | 60 | seconds a scene without players is kept before it is reset; 0 resets as soon as the last party leaves (single-player behaviour) |
| `--autosave` | 60 | seconds between profile saves (also saved on logout, scene change and "save" in the menu) |
| `--max-players` | 32 | |
| `--motd` | | shown to players on login |
| `--verbose` | | log connections and scene readiness |

Ctrl-C saves everything and stops.

## What the server keeps

* **Accounts**: name, password (salted hash) and up to seven teams. A team is a party (gold, inventory,
  characters as in a save game, and the scene and tile each character waits in), the scene its player was
  looking at and its respawn point. New teams are made of two characters the player picks, at level 1
  (their `default.txt` stats with the level-ups undone) with their starting equipment and the new-game gold
  and items; a single-player save can also be imported as a team (`--import-save`). Profiles of the first
  version (one party per name) are read as an account with one team.
* **World flags**: shared by everybody (quests, chests, bosses). A new world starts after the intro.
* **Scenes**: in memory only. Each has an epoch (a new one after every reset), its creation parameters and
  the frames of every tick that had commands, so a joining client can rebuild it. A busy scene that is never
  empty keeps growing this history; joining it takes longer the older it is (roughly a second per 5-10
  minutes of scene age on a current machine).

## Validation

* Logins: protocol version, engine fingerprint, name format, password, one session per name.
* Input: only for the scene the player is in, clamped to the screen, unknown keys dropped, at most one
  input per player per tick (the queue holds 64).
* Simulation: the server's copy is the authority. Clients report a hash every 45 ticks; a client that
  disagrees is rebuilt from the server's history (repeated failures get it kicked).
* Teams: two different characters 0..9 for a new team, at most seven teams, only from the main menu.
* Chat: control characters removed, 200 bytes, 8 messages per 10 seconds; nobody but the server writes
  on the Global channel.
