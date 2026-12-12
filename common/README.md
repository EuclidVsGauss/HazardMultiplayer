# common/: the multiplayer simulation

Code shared by `server/` and `client/`: the single-player engine from `HazardRevenge/src/` plus the runtime that runs
it as a deterministic, multi-player, multi-scene simulation. Both programs must run exactly this code (the
engine fingerprint enforces it), which is why it lives in one place instead of being copied into each.

* `HazardEngine.cmake`: builds `HazardRevenge/src/` + this runtime as one static library (`hz_add_engine`).
* `engine_patches.json` + `tools/prepare_engine.py`: the few engine files that need hooks are copied
  at configure time and patched there. **`HazardRevenge/src/` is never modified.** Every patch names the exact text it
  replaces; if a change in `HazardRevenge/src/` makes a patch stop matching, the configure step fails and says which.
* `src/MpRuntime.cpp`: player contexts and the scene simulation (`SceneSim`).
* `src/MpHooks.cpp`: what the patched engine calls, engine set-up, new-game party, save import.
* `src/PlayerSnapshot.hpp`: a party outside of any scene.
* `tests/sim_selftest.cpp`: determinism test (built by `server/` as `hazard_sim_selftest`).

## How several players fit into a single-player engine

The engine keeps one player in globals (`TeamCharacterList`, `ItemInventory`,
`GoldAmount`, mouse and keyboard state, ...) and in one `CoreGameClass` (open windows, sidebar,
cursor, music). `PlayerContext` holds all of that for one player; `Runtime::activate()` swaps a context in
and out. A context is active

* during the player's **UI phase** each tick (what `CoreGameClass::CallsLoadSceneEtc` did: the player's
  windows and its mouse commands on the scene, with the player's replicated input), and
* whenever one of the player's **units** receives a message: `SceneClassUser::primarySwitchSingleParam`
  is wrapped and switches to the unit's owner for the call. So an item a unit picks up lands in its
  owner's inventory, experience goes to the right party, "is this unit the only one selected" asks its
  owner's selection, and so on.

Everything else in a scene (monsters, doors, chests, spell effects) runs in the scene's *neutral* context.
Each player also has its own camera, selection and click-in-progress state in the scene (all swapped with
the context). The last one matters: the scene's `SceneClassCommand` remembers a mouse press until the
release; when it was shared, another player whose cursor was outside the view (any unfocused client
window) reset it between press and release, so move and attack clicks were lost. The self-test checks
this. A player cannot select (and so cannot command) another player's units.

**Parties in several scenes.** A player's context in a scene is either its *view* (windows, inventory,
input, the members standing there, and stand-ins for the others) or a *presence* (`PlayerContext::remote`:
only the members standing there; no UI phase, no dialogues, no game-over window). Stand-ins are units
outside every scene that point at an inert stand-in scene (`parkingScene()`), their place kept in
`PlayerContext::parked`; `PartyUpdate` refreshes their stats. A unit that walks through a gate leaves its
scene and comes back as (part of) a presence in the target scene (`StepEvents::moves`). When the view
moves, `demotePlayer` turns the view into a presence on every machine of the old scene, and the
`PlayerJoin` of the new scene promotes the presence there, keeping its live units.

The `CoreGameClass` wrapper routes what used to be single-player decisions:

| engine call | multiplayer |
|---|---|
| `0x7d08` find/create scene by name (gates, `group` script) | returns a stand-in; units handed to it wait in the target scene; its 0x7d07 moves the player's view there |
| `0x7d0c` on a scene (close the scene when the party left) | ignored; the server resets scenes |
| `0x7d18` open a dialogue | opens for the owner of the unit it is about (else the first player in the scene) |
| `0x7d39` game over, `0x7d1d` leave the game | the player leaves the scene; the server revives or disconnects it |
| `0x7d0a` window sound | only for the local player |
| `0x7d25` reset RNG from the clock | input reset only (a clock seed would split the machines) |

Other patches: the pause key (a busy loop on the real keyboard) is disabled, saving from the menu updates
the server-side profile instead of `hazard.sav`, and the client can draw its chat over the picture. Sounds at a position on the map (a
monster's own sounds, the item it drops) are measured from the local player's camera, not from the camera
of the context that runs (a monster runs in the neutral context, whose camera stays where the scene
started).

## Per-scene state

While a scene runs, `SceneSim::enter()` swaps in its own RNG seed, object id table (`ObjectList`
and its allocation cursor), pathfinding node pool and two AI counters. So the server can run any number of
scenes in one process and still compute, for each, exactly what a client that runs only that scene
computes. The world flags are shared on purpose (see `messages/PROTOCOL.md`).

A scene is loaded synchronously (all of `scene.txt`'s lines at once instead of one per frame). Party
members that a `scene.txt` "user" line creates in the neutral context (the hero of the start scene) are
removed: players bring their own party.

## Determinism measures

* Same code and same compiler flags on both sides: `-ffp-contract=off` (no fused multiply-add),
  `-fwrapv` (the LCG relies on wrapping), `-fno-strict-aliasing`.
* `operator new` returns zeroed memory, so the decompiled code's reads of members it never wrote read the
  same value everywhere.
* Drawing runs with its own RNG and never switches contexts.
* No sound effects while a client fast-forwards a scene it (re-)enters, nor on the server: every sound
  of the replayed history would start within milliseconds and the last one would be heard (all effects
  go through `SfxObject::RunPlay`, patched to ask `MpHook_SfxAllowed`).
* The tick rate is fixed (the menu's speed slider is reset after every tick).

Run the self-test after changes to `HazardRevenge/src/` or `common/`:

    hazard_sim_selftest <data dir> [ticks]

It runs the new-game scene with two scripted players: twice alone (must match), then interleaved with a
second scene the way the server runs them, then alone again replaying the recorded commands the way a
client does (must match tick by tick).

## New teams and the intro

The game's first scene ("macro") is the intro cutscene: its hero cannot be selected and it only works once
per world, so it cannot work in a shared world. New teams start in the first scene of `scene.txt` that
creates a selectable party member (rick-h), with the new-game gold and items of `CoreGameClass`.
`buildStarterKit` makes every character at level 1: `default.txt` holds the stats a character has when it
joins the story (Meil 3, Doviche 20, Snaik 30, ...), and the level-ups of `SceneClassUser` are integer
formulas (+growth*20/100 per stat, +8 % HP and MP, a new outfit and +20 sight at 20 and 40), so they are
undone; Meil and Enlike come out exactly as the executable's own level-1 table. Units get the sprites of
their own outfit, not the story's. A new world starts with the flags the start scene sets on its first
load (so its first-visit cutscene does not run for every player).

The main menu, the load screen (patched to list the account's teams) and the opening movie are the
game's own `RunTickClass`es; the party screen (`client/src/PartySelect.cpp`) is drawn the same way.
