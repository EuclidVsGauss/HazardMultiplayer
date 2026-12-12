# Hazard: Revenge multiplayer protocol

The message contracts are defined in [`include/hznet/Messages.hpp`](include/hznet/Messages.hpp) (types and
encoding) and [`include/hznet/Codec.hpp`](include/hznet/Codec.hpp) (primitives and framing). This document
describes what the messages mean and the rules both sides follow. `tests/roundtrip.cpp` encodes and decodes
every message.

Clients only ever talk to the server. There are no client-to-client messages; chat between players is
relayed by the server.

## Model: authoritative lockstep

Every scene of the shared world runs on the server, with the same engine code as single-player (`src/`,
hooked by `common/`). A client runs only the scene its party is in, and runs it **in lockstep** with the
server:

* The client never applies its own input directly. It sends its raw input (cursor, mouse buttons, the 22
  game keys) to the server when it changes.
* The server collects all input for a scene and, once per tick (45 per second), executes the tick with it
  and sends the tick's **frame** (the list of commands executed at its start) to every client in the scene.
* A client runs tick *t* only after it received frame *t*. Since every machine starts the scene from the
  same state and executes the same commands, all copies stay identical.
* Clients report a hash of their scene every 45 ticks. On a mismatch the server sends the whole scene
  history again and the client rebuilds the scene (see *Resync*).

Raw input instead of semantic orders ("move unit 3 to (x,y)") means every part of the game (orders, the
inventory, shops, dialogues, spells, the menu) works exactly as in single-player without being rewritten;
the cost is that a click takes effect one round trip later. The server validates input (ranges, rate,
ownership of the scene) and is the authority on the outcome; a client that computes something else is
detected by its hash and rebuilt.

## Transport

TCP, default port 27960. Each message is one frame:

| bytes | field |
|---|---|
| u32 | length of the rest of the frame (2 .. 16 MiB) |
| u16 | message type (`MsgType`) |
| ... | payload |

All integers are little-endian. Strings are `u16 length + bytes`, blobs `u32 length + bytes`. A frame with a
bad length, an unknown type, a malformed payload or trailing bytes closes the connection.

## Messages

### Client to server

| Type | Name | Payload | Meaning |
|---|---|---|---|
| 0x0101 | `C2S_Hello` | protocol version, engine fingerprint, name, password, import save | Login. The first message on a connection. A non-empty import save (one slot of a single-player `hazard.sav`) becomes a new team. |
| 0x0102 | `C2S_Ping` | nonce, client time | Answered by `S2C_Pong`. Allowed before login. |
| 0x0103 | `C2S_Input` | scene epoch, sequence number, `InputState` | The player's input from now on. Sent only when it changes, at most once per tick. |
| 0x0104 | `C2S_StateHash` | scene epoch, tick, hash | Hash of the client's scene after `tick` (every tick divisible by 45). |
| 0x0105 | `C2S_Chat` | channel, target, text | Chat; see *Chat*. |
| 0x0106 | `C2S_SceneReady` | scene epoch | The client finished rebuilding a scene (informational). |
| 0x0107 | `C2S_Goodbye` | - | Orderly disconnect. |
| 0x0108 | `C2S_RequestResync` | scene epoch, reason | The client wants the scene history again (e.g. it missed frames). |
| 0x0109 | `C2S_NewTeam` | character ids | Main menu, New Game: a new team of two different characters (0..9), at level 1. |
| 0x010a | `C2S_LoadTeam` | slot | Main menu, Load Game: continue the team in that slot. |

### Server to client

| Type | Name | Payload | Meaning |
|---|---|---|---|
| 0x0201 | `S2C_Welcome` | player id, tick rate, message of the day | Login accepted. |
| 0x0202 | `S2C_Reject` | code, reason | Login refused; the server closes the connection. |
| 0x0203 | `S2C_Pong` | nonce, client time, server time | Reply to `C2S_Ping`. |
| 0x0204 | `S2C_SceneEnter` | epoch, scene name, RNG seed, initial world flags, current tick, history | Everything needed to rebuild a scene up to the server's current tick. |
| 0x0205 | `S2C_SceneFrames` | epoch, first tick, commands of each tick | Frames of consecutive ticks. |
| 0x0206 | `S2C_SceneLeave` | epoch, reason, next scene | The client's party left the scene; drop it. |
| 0x0207 | `S2C_Chat` | channel, sender id and name, recipient name, text, server time | A chat line. |
| 0x0208 | `S2C_Presence` | list of (player id, name, scene) | Everyone online (an empty scene: at the main menu). Sent on every login, logout and scene change. |
| 0x0209 | `S2C_Notice` | level, text | A message for the player (e.g. rate limit). |
| 0x020a | `S2C_Desync` | epoch, tick | The client's hash at `tick` was wrong; a `S2C_SceneEnter` follows. |
| 0x020b | `S2C_Kick` | reason | The server is closing the connection. |
| 0x020c | `S2C_TeamList` | teams (slot, scene, (character id, level) per member, last played) | The account's teams; after login and whenever the player is back at the main menu. |

### Value types

`InputState` (9 bytes): `i16 cursorX, i16 cursorY` in game-screen pixels (640x480; the sidebar is x < 145),
`u8 mouse` (bit 0 left, bit 1 right), `u32 keys` (bit *i* is key *i* of the engine's key table: Esc, 1-5,
Space, W, I, C, P, F1-F4, M, arrows, F11, Ctrl; see `InputKeyBit`). The server clamps coordinates and
clears unknown bits.

### Commands (inside frames)

A frame is the list of commands executed at the start of one tick, in order, on every machine running the
scene. A tick without commands has an empty list.

| CmdType | Fields | Effect |
|---|---|---|
| 1 `PlayerInput` | player id, `InputState` | The player's input from this tick on (players keep their last input). |
| 2 `PlayerJoin` | player id, name, tile x, y, snapshot, presence | Without `presence`: the player's view comes here, its members standing here appear (at their own tile, or at (x, y)), it gets its sidebar and windows; members elsewhere become stand-ins. With `presence`: only the snapshot's members come here, as the player's units without windows. |
| 3 `PlayerLeave` | player id, reason | The player's party and windows are removed. |
| 4 `SetWorldFlag` | flag index, value | A world flag changed in another scene. |
| 5 `PartyUpdate` | player id, snapshot | How the player's members in other scenes are doing (shown by their stand-ins). |

The snapshot is the party in the engine's own save-game records (gold, 32 inventory slots, up to 10
`CharacterDetails`), see `common/src/PlayerSnapshot.hpp`.

## Flows

### Login and the main menu

1. Client: `C2S_Hello`. The server checks, in order: protocol version, engine fingerprint (a hash of all
   simulation code: client and server must be built from the same `src/` and `common/`), name
   (`[A-Za-z0-9_-]{1,16}`), not already online, server not full, password. A new name creates an account.
2. Server: `S2C_Welcome`, `S2C_TeamList`, `S2C_Presence`; a Global chat line announces the login.
3. The client shows the game's main menu. An account has up to 7 teams.
   * **New Game**: the client's party screen picks two of the ten characters; `C2S_NewTeam`. The server
     builds the team from the game data (each character at level 1 with its starting equipment, the
     new-game gold and items) and places it in Rick's house.
   * **Load Game**: the game's load screen lists the teams of `S2C_TeamList`; `C2S_LoadTeam`.
   * The server answers with `S2C_SceneEnter` (below), or with `S2C_Notice` + `S2C_TeamList` if the
     request cannot be done (all slots used, bad characters).
4. "Exit" in the in-game menu saves the team and sends `S2C_SceneLeave(ReturnToMenu)` + `S2C_TeamList`:
   the client is back at the main menu, still logged in.

### Entering a scene

1. Server: `S2C_SceneEnter` with the scene's creation parameters and all non-empty frames so far.
2. Client: sets the world flags to `initialFlags`, creates the scene from `scene.txt` with `rngSeed`, and
   executes ticks 1..`currentTick` (ticks missing from `history` have no commands). It then has exactly the
   server's state.
3. Server: queues `PlayerJoin` for the next tick and sends that tick and all following ticks to the client
   in `S2C_SceneFrames`.
4. Client: once its own player exists in the scene, it starts sending `C2S_Input`.

### Each tick

Server, for every scene: take the queued system commands (joins, leaves, flag changes), then for each
player in the scene take at most one queued input and add it if it differs from the previous one. Execute
the tick, record the frame (if not empty) in the scene's history, send it to the scene's clients. Every 45
ticks, remember the scene's hash.

Client: run queued frames in order (one per frame; when several are queued it catches up and keeps one in
reserve), send `C2S_StateHash` after every 45th tick.

### Characters in several scenes

A party can be spread over several scenes, as in single-player, and every member is really there: it
stands in its scene, fights back, can be attacked and fall, gains experience, for every player who looks
at that scene. A player has

* its **view**: the one scene it looks at. There it has its whole state (windows, inventory, gold,
  input) and its members standing there; members elsewhere are stand-ins (sidebar portraits).
* a **presence** in every other scene where members of its party stand: only those units, without
  windows, input or inventory (`PlayerJoin` with `presence` set). The server and the clients in that
  scene run them like any other unit.

Moving between scenes:

* A unit that walks through a gate goes alone: it leaves its scene, and the server adds it to the
  player's presence in the target scene (creating the presence, and the scene, if needed). The view
  follows when the gate says so: the unit was selected and no other selected unit is left behind
  (single-player's rule). A script warp ("group") moves the members in the scene and the view.
* Selecting a member elsewhere (sidebar portrait, keys 1-5) moves the view to its scene; so does losing
  the last member in the viewed scene.
* When the view moves, every machine in the old scene turns the player into a presence there (its
  members stay where they stand), and the server sends `PlayerJoin` to the new scene, where the presence
  becomes the view: its members keep their live state.
* Every second the server sends `PartyUpdate` to the viewed scene with the records of the members
  elsewhere (HP, level, fallen or not, where they stand), so the sidebar shows how they are doing.

The team the server stores merges the records of the view and of every presence. On logout, "Exit" and a
wipe-out, the presences are removed too (`PlayerLeave`).

### Leaving a scene

View changes, a wiped-out party and "Exit" in the menu are all handled inside the simulation, so every
machine removes the player at the end of the same tick. The server then:

* **View change**: sends `S2C_SceneLeave(Transfer, next)` and places the player in the target scene
  (`S2C_SceneEnter` + `PlayerJoin`); the old scene keeps the player's members as a presence.
* **Party wiped out** (game-over window confirmed): `S2C_SceneLeave(Respawn)`, the party is healed and
  everybody is placed at the team's respawn point.
* **Exit**: `S2C_SceneLeave(ReturnToMenu)`, see above.
* **Disconnect**: the server queues `PlayerLeave(Disconnect)` for the other machines.

### Scene lifetime

The server decides when a scene is reset (single-player discarded a scene when the last party member left
it). A scene without players is kept for `--scene-reset` seconds (default 60) so a returning party finds it
as it left it; then it is discarded and the next visitor gets a fresh copy with a new epoch. World-map
scenes (map type World) are private: each player gets its own instance.

### World flags

The game's 2048 flags (`GameFlags`: quests, opened chests, bosses, ...) belong to the shared world.
When a tick of one scene changes flags, the server queues `SetWorldFlag` commands for every other live
scene; scenes created later start with the current flags. The server stores them in `world.flags`.

### Resync

When a client's hash differs from the server's for the same tick, the server sends `S2C_Desync` followed by
a fresh `S2C_SceneEnter`; the client rebuilds the scene. At most one rebuild per 3 seconds; more than 5 in a
minute gets the client kicked.

### Chat

Three channels:

* **Global**: the server announces to everyone online who logs in and who logs out. Clients cannot send
  on it (the server answers with a notice).
* **Local**: `C2S_Chat(Local, text)` goes to every player in the sender's scene.
* **Private**: `C2S_Chat(Private, target, text)` goes to one player by name, wherever that player is (in
  any scene or at the main menu). The sender gets a copy (`toName` set).

The server strips control characters, cuts the text to 200 bytes and allows 8 messages per 10 seconds.
Personal messages of the server ("Game saved.", "Your party was revived.") are `S2C_Notice`s.

## Versioning

`kProtocolVersion` changes with any change to a message or a simulation rule. The engine fingerprint is
computed at build time over `src/`, `common/` and the engine patches, so a client built from a different
decompilation state than the server is refused instead of desynchronising.
