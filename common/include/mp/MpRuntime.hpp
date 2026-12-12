// Multiplayer runtime shared by the server and the client: runs scenes of the single-player engine in
// deterministic lockstep with several players per scene.
//
// The engine keeps one player's state in globals (TeamCharacterList, ItemInventory,
// GoldAmount, the mouse/keyboard state, ...) and in one CoreGameClass (open windows, sidebar,
// cursor). The runtime keeps one PlayerContext per player and swaps it into those globals and into the
// single host CoreGameClass whenever engine code runs on that player's behalf:
//   - in the player's UI phase (its windows and its mouse commands on the scene), once per tick;
//   - whenever any of the player's units receives a message (SceneClassUser::primarySwitchSingleParam is
//     wrapped, see MpHooks.cpp).
// Everything else in a scene (enemies, doors, items, ...) runs in the scene's neutral context.
//
// Per-scene engine globals (RNG, object id table, pathfinding pools, ...) live in SceneSim and are swapped
// in while that scene runs, so the server can run many scenes in one process while a client runs only the
// scene its party is in, and both compute the same results.
#ifndef MP_RUNTIME_HPP
#define MP_RUNTIME_HPP

#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <string>
#include <vector>
#include "hznet/Messages.hpp"

class CoreGameClass;
class GameWindowBase;
class SceneHandler;
class SceneInstance;
struct ActiveCharacter;
struct InventoryItemStruct;
struct QueueEventContainer;
struct WindowReference;
struct SceneWrapper;
struct ImageVectorWithHeader;
struct ObjectWrapper;
struct PathfindingDirection;
struct PathfindingNodesBlock;

namespace mp {

class SceneSim;

enum class ExitKind : uint8_t {
  None = 0,
  Transfer, // the player's view moves to another scene (its last selected unit went through a gate, a
            // script warp, or it picked a party member waiting elsewhere); the server places it there
  Respawn,  // the party was wiped out (game over window confirmed)
  Quit,     // the player chose to leave the game from the menu
};

struct ExitRequest {
  ExitKind kind = ExitKind::None;
  std::string scene;
  int32_t x = 0;
  int32_t y = 0;
};

// Everything the engine keeps about one player outside of its units. Opaque storage: the layouts are in
// MpRuntime.cpp, which includes the engine headers.
struct PlayerContext {
  PlayerContext();
  ~PlayerContext();
  PlayerContext(const PlayerContext&) = delete;
  PlayerContext& operator=(const PlayerContext&) = delete;

  uint32_t id = 0; // 0 = the scene's neutral context
  std::string name;
  bool isLocal = false; // the client's own player (draws, plays UI sounds)
  // A presence: the player looks at another scene; here it only has its members standing here (no
  // windows, no input, no inventory).
  bool remote = false;

  hznet::InputState raw;     // last input received for this player

  // Party members waiting in other scenes (by character id). Like single-player, where only the scene
  // you look at runs, they are kept out of every simulation until the player's view moves to their scene.
  struct Parked {
    std::string scene;
    int32_t x = 0;
    int32_t y = 0;
  };
  std::map<int32_t, Parked> parked;
  ExitRequest exit;          // set during a tick, handled at the end of it
  bool gameOverShown = false;

  struct Storage;
  std::unique_ptr<Storage> s;
};

// Events a scene step produces for the world around it (server bookkeeping, client UI).
struct StepEvents {
  struct Exit {
    uint32_t playerId;
    ExitRequest request;
    std::vector<uint8_t> snapshot; // the party as it left (PlayerSnapshot)
  };
  std::vector<Exit> exits;
  std::vector<std::pair<uint16_t, int32_t>> flagChanges; // world flags this tick changed (server)
  // A member went through a gate to another scene without the player's view: the server gives the
  // player a presence there with this member (snapshot: its record, located in `scene`).
  struct Move {
    uint32_t playerId;
    std::string scene;
    std::vector<uint8_t> snapshot;
  };
  std::vector<Move> moves;
};

class SceneSim {
public:
  // Creates and fully loads a scene. `flags` must already hold the world flags the scene starts with.
  SceneSim(uint32_t epoch, const std::string& name, int32_t rngSeed, bool keepNeutralParty = false);
  ~SceneSim();

  uint32_t epoch() const { return epoch_; }
  const std::string& name() const { return name_; }
  uint32_t tick() const { return tick_; }
  bool isWorldMap() const;
  SceneHandler* handler() const { return scene_; }

  // Runs tick tick()+1: executes `cmds`, every player's UI phase, then the scene objects.
  StepEvents step(const std::vector<hznet::Cmd>& cmds);

  // Hash of everything that must agree between machines after the last step.
  uint64_t hash();

  bool hasPlayer(uint32_t id) const { return players_.count(id) != 0; }
  std::vector<uint32_t> playerIds() const;
  PlayerContext* player(uint32_t id);

  // True if the player looks at this scene (false for a presence or no player).
  bool isViewing(uint32_t id) const {
    auto it = players_.find(id);
    return it != players_.end() && !it->second->remote;
  }

  // Serialises a player's party (PlayerSnapshot). Valid between steps.
  std::vector<uint8_t> snapshotPlayer(uint32_t id);
  // Test hook: corrupts this machine's copy of the scene (RNG state) so the hash check must catch it.
  void debugPerturb();

  // Every unit of the scene: position, flags, HP, action (debugging).
  std::string describeUnits();

  // Human-readable dump of a player's windows, selection and units (debugging).
  std::string describePlayer(uint32_t id);

  // The player's camera (top-left of the view in map pixels), or false.
  bool playerCamera(uint32_t id, int32_t& x, int32_t& y);

  // Tile position of the player's first unit, or false.
  bool playerPosition(uint32_t id, int32_t& x, int32_t& y);

  // Client: draws the scene and the local player's windows; cursorX/Y is the real (unlagged) cursor.
  void drawLocal(uint32_t localPlayerId, int32_t cursorX, int32_t cursorY);
  // Client: music bookkeeping for the local player (what CallsLoadSceneEtc does each frame).
  void updateLocalMusic(uint32_t localPlayerId);

  // Used by the hooks.
  PlayerContext* neutral() { return neutral_.get(); }
  PlayerContext* ownerOf(GameWindowBase* unit);
  void enter();   // swap this scene's globals in
  void leave();   // swap them out again
  bool isScene(GameWindowBase* w) const;
  // The player's view moves to `scene` at the end of this tick.
  void requestViewSwitch(PlayerContext* p, const std::string& scene);
  void addLimbo(GameWindowBase* unit, const std::string& targetScene);

private:
  friend struct Runtime;
  void applyCmd(const hznet::Cmd& c);
  void joinPlayer(uint32_t id, const std::string& name, int32_t x, int32_t y, const std::vector<uint8_t>& snapshot, bool presence);
  void demotePlayer(uint32_t id);
  void applyPartyUpdate(uint32_t id, const std::vector<uint8_t>& snapshot);
  void removePlayer(uint32_t id);
  void uiPhase(PlayerContext* p);
  void sanitizeSelections();
  void deriveInput(PlayerContext* p);

  uint32_t epoch_;
  std::string name_;
  uint32_t tick_ = 0;
  SceneHandler* scene_ = nullptr;
  bool keepNeutralParty_ = false;
  bool entered_ = false;

  // Per-scene engine globals.
  int32_t rng_;
  ObjectWrapper* objectList_ = nullptr;
  int32_t objectCursor_ = 0;
  int32_t orientationRelated_ = 0;
  int32_t frameRelated_ = -1;
  PathfindingDirection* pathLatest_ = nullptr;
  PathfindingNodesBlock* pathPool_ = nullptr;

  // Saved global values while this scene is entered.
  struct Saved;
  std::unique_ptr<Saved> saved_;

  std::unique_ptr<PlayerContext> neutral_;
  std::map<uint32_t, std::unique_ptr<PlayerContext>> players_;

  struct Limbo {
    uint32_t playerId;
    GameWindowBase* unit;
    std::string scene;
  };
  std::vector<Limbo> limbo_;
};

// Process-wide state of the runtime.
struct Runtime {
  static Runtime& get();

  bool active = false;      // multiplayer runtime in use (the hooks fall back to single-player otherwise)
  bool isServer = false;
  bool replaying = false;   // client fast-forward: no sound
  bool drawing = false;     // inside drawLocal: units must not switch contexts
  CoreGameClass* host = nullptr;
  SceneSim* scene = nullptr;      // scene currently entered
  PlayerContext* current = nullptr; // context currently loaded into the globals
  int32_t visualRng = 1;          // RNG used while drawing, so drawing never touches the scene RNG

  // Swaps the globals to `ctx` (nullptr: save the current one and leave the globals as they are).
  void activate(PlayerContext* ctx);
};

// RAII: runs a block in another player's context and restores the previous one.
class ContextScope {
public:
  explicit ContextScope(PlayerContext* ctx) : prev_(Runtime::get().current) { Runtime::get().activate(ctx); }
  ~ContextScope() { Runtime::get().activate(prev_); }

private:
  PlayerContext* prev_;
};

// ---------------------------------------------------------------------------------------------------------
// Engine set-up
// ---------------------------------------------------------------------------------------------------------

struct EngineOptions {
  std::string dataDir;     // directory with hazard.pak, visual.pak, music.pak (and the hpatch files)
  bool headless = false;   // server: no window, no audio device
  bool fullscreen = false;
  bool loadSounds = true;
};

// Loads the archives, creates the window and DirectDraw/DirectSound emulation and the host CoreGameClass.
bool initEngine(const EngineOptions& opt, std::string& error);

// Stand-in scene of party members waiting elsewhere (their mainSceneHandler); ignores every message.
SceneHandler* parkingScene();

// World flags (GameFlags).
int32_t* worldFlags();
void resetWorldFlags();

// The start scene of a new game (first entry of scene.txt).
std::string startSceneName();

// True if scene.txt defines a scene of this name (creating an unknown scene would hang the loader).
bool sceneExists(const std::string& name);

// The unconditional "gate" lines of a scene in scene.txt (used by test bots to travel).
struct GateInfo {
  int32_t x1, y1, x2, y2;
  std::string target;
  int32_t targetX, targetY;
};
std::vector<GateInfo> sceneGates(const std::string& name);

// Where a new party starts: the first scene of scene.txt that creates a selectable party member (the
// game's own start scene is a one-time intro cutscene).
std::string newGameSceneName();

// What new teams are made of. Built once (server start) from the game data: the start scene and position
// (Rick's house), the world flags of a fresh world (after the one-time introduction of the start scene),
// the gold and items of a new game, and every character at level 1 with its starting equipment.
struct StarterKit {
  std::string scene;
  int32_t x = 0;
  int32_t y = 0;
  std::vector<int32_t> worldFlags;
  std::vector<uint8_t> baseSnapshot;             // gold and items, no characters
  std::vector<std::vector<uint8_t>> characters;  // by character id: one CharacterDetails record
};
bool buildStarterKit(StarterKit& kit);

// A new team of the given characters (ids 0..9) from the kit; empty on bad ids.
std::vector<uint8_t> makeTeamSnapshot(const StarterKit& kit, const std::vector<uint8_t>& characterIds);

// The base snapshot with the records of `partial` (same character id) replacing or adding to its own.
std::vector<uint8_t> mergeSnapshot(const std::vector<uint8_t>& base, const std::vector<uint8_t>& partial);

// Team members of a snapshot that stand in scenes other than `viewScene`, grouped by scene (snapshots
// with only those records): where the player gets presences.
std::map<std::string, std::vector<uint8_t>> membersElsewhere(const std::vector<uint8_t>& snapshot, const std::string& viewScene);

// (character id, level) of every party member of a snapshot, in order.
std::vector<std::pair<uint8_t, uint16_t>> snapshotParty(const std::vector<uint8_t>& snapshot);

// One line per party member (debugging, logs).
std::string describeSnapshot(const std::vector<uint8_t>& snapshot);

// Display name and class of a character id (Rick, Armi, ... Snaik).
const char* characterDisplayName(int id);
const char* characterClassName(int id);

// Client: what the load screen shows in its seven slots: (description, scene name); an empty scene name
// is an empty slot.
void setLoadScreenSlots(const std::vector<std::pair<std::string, std::string>>& slots);

// Rick and Armi from the starter kit (used by the self-test).
bool buildNewGameSnapshot(std::vector<uint8_t>& snapshot, std::string& scene, int32_t& x, int32_t& y, std::vector<int32_t>* worldAfter = nullptr);

// Rebuilds a snapshot with the whole party alive and healed (respawn after a wipe).
std::vector<uint8_t> reviveSnapshot(const std::vector<uint8_t>& snapshot);

// Reads one slot of a single-player hazard.sav (the raw GameState the server's import expects).
bool readSaveSlot(const std::string& path, int slot, std::vector<uint8_t>& out, std::string& description);

// Converts one slot of a single-player save (GameState) into a snapshot.
bool snapshotFromGameState(const std::vector<uint8_t>& gameState, std::vector<uint8_t>& snapshot, std::string& scene, int32_t& x, int32_t& y);

uint64_t engineFingerprint();

// Sound effects suppressed so far (replays, server).
uint64_t mutedSoundCount();

// Server: called when a player confirms "save" in the in-game menu.
void setSaveRequestHandler(std::function<void(uint32_t playerId)> handler);

// Per-tick input for the local player (client), sampled the way GetTickCountsAndAsyncStates does.
hznet::InputState sampleLocalInput();

} // namespace mp

#endif
