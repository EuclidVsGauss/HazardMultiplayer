# client/: Hazard: Revenge multiplayer client

The game from `HazardRevenge/src/` with its scene running in lockstep with the server (`messages/PROTOCOL.md`). It plays
like single-player: the same sidebar, windows, orders, shops, dialogues and spells. Other players' parties
walk around in the same scenes; you cannot select or command their units, and parties are on the same side.

## Build

    cmake -S client -B build/client -DCMAKE_BUILD_TYPE=Release
    cmake --build build/client

Build it from the same checkout as the server; the server refuses clients built from other game code.

## Run

    build/client/hazard_client --name <name> --password <pw> --server <host[:port]> --data <game dir>

| option | |
|---|---|
| `--name`, `--password` | the profile; the first login creates it and sets the password |
| `--server host[:port]` | default `127.0.0.1:27960` |
| `--data <dir>` | directory with `hazard.pak`, `visual.pak`, `music.pak` |
| `--import-save <hazard.sav> --slot <n>` | add a team made from a single-player save slot |
| `--new-team <a,b>`, `--load-team <n>` | skip the menus (tests): start a new team (e.g. `doviche,shasha`) or continue team slot n |
| `--fullscreen` | (windowed by default) |
| `--headless`, `--bot`, `--duration <s>`, `--say <text>`, `--verbose` | testing: no window, play by itself, leave after a while, say something |

After login the game's main menu appears:

* **New Game** opens the party screen: click two of the ten characters (Rick and Snaik: warrior/summoner;
  Meil, Balon, Doviche and Varcu: warriors; Armi, Aris and Shasha: witches; Enlike: thief), then Start.
  Both start at level 1, with their usual starting equipment, in Rick's house. An account holds up to
  seven teams.
* **Load Game** is the game's load screen, listing your teams on the server ("Rick 3 Armi 2 K-F01").
* **Replay Intro** and **Exit** as in single-player.

In game:

* Everything as in single-player.
* **Enter** opens the chat line, Enter sends, Esc cancels. Three channels: *Global* shows who logs in and
  out; plain text goes to *Local*, the players in your scene; `/w name text` is *Private*, to one player
  wherever they are (`/r text` answers the last one who wrote to you); `/who` lists who is online.
* Saving at a save point saves your team on the server (the server also saves on its own). "Exit" in
  the game menu takes you back to the main menu.
* The pause key does nothing: the world keeps running for the others. Open windows (inventory, shops,
  dialogues) do not pause your party either.
* Your party can be spread over several scenes: a character that walks through a gate goes alone, and
  the view follows it if it was the last selected one. Select a character elsewhere (portrait or 1-5) to
  go to its scene. Characters you are not looking at are still in their scene for everybody there: they
  defend themselves, can be attacked and fall, and the sidebar shows their HP.

## Differences from single-player

* Every click and key takes effect after a round trip to the server (on a LAN a few hundredths of a second);
  the cursor itself moves at once.
* New teams start in Rick's house after the intro (the intro cutscene is single-player only).
* Chests, quests and bosses are shared: what one party opens or finishes is done for everyone.
* If your party is wiped out, it is revived (healed) at your start point.
* The ending movies are not shown; the world goes on.

Debugging: `MP_DEBUG_DESYNC=<tick>` corrupts the local scene once (the server must notice and rebuild it);
`MP_SCREENSHOT=<prefix>` with `MP_SCREENSHOT_EVERY=<frames>` saves pictures; `MP_DEBUG_SFX=1` logs every
sound effect that plays.
