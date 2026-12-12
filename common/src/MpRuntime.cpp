#include "mp/MpRuntime.hpp"

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <cstdlib>
#include <typeinfo>
#include "MpEngineHeaders.hpp"
#include "PlayerSnapshot.hpp"
#include "HazardClasses/SceneClassCommand.hpp"

namespace mp {

// ---------------------------------------------------------------------------------------------------------
// Player context storage
// ---------------------------------------------------------------------------------------------------------

struct PlayerContext::Storage {
  // Host (CoreGameClass) fields that belong to one player.
  GameWindowBase** windows = nullptr;
  int32_t windowsCounter = 0;
  QueueEventContainer* queue[5] = {};
  QueueEventContainer* queueExtra[11] = {};
  int32_t eventCounter = 0;
  int32_t toggleableWindows[7];
  WindowReference gw0s[20];
  ImageVectorWithHeader* cursorSprite = nullptr;
  int32_t callSceneCounter = 0;
  int32_t runTickResult = 0;
  int32_t counterDrawObjects = 0;
  int32_t currentMusicIndex = 0;
  float musicTimer = 600000.0f;
  GameWindowBase** hostSelected = nullptr;

  // Party globals.
  ActiveCharacter* team[12] = {};
  ActiveCharacter* bench[12] = {};
  ActiveCharacter* slots[5] = {};
  InventoryItemStruct inventory[32];
  uint32_t gold = 0;

  // Input globals.
  int32_t cursorX = 0;
  int32_t cursorY = 0;
  int32_t mouseButtonClick = 0;
  uint32_t mouseInput = 0;
  char inputStates[128] = {};
  int32_t flagCursorRelated = -1;
  int32_t scCommandRelated = 0;

  // The player's view of its scene.
  int32_t cam[4] = {16, 16, 16, 16};
  uint8_t camStatus = 0;
  GameWindowBase** selected = nullptr;
  // The scene's SceneClassCommand keeps a click in progress (press position, drag state) between ticks;
  // every player has its own, or one player's tick would cancel another player's click.
  int32_t cmd[6] = {-1, 0, 0, 0, 0, 2};
  bool ownsSelected = true;
};

static ImageVectorWithHeader* g_defaultCursorSprite = nullptr;

PlayerContext::PlayerContext() : s(new Storage) {
  s->windows = new GameWindowBase*[512];
  memset(s->windows, 0, sizeof(GameWindowBase*) * 512);
  for (int i = 0; i < 7; i++) {
    s->toggleableWindows[i] = -1;
  }
  for (int i = 0; i < 20; i++) {
    s->gw0s[i].coords[0] = s->gw0s[i].coords[1] = s->gw0s[i].coords[2] = s->gw0s[i].coords[3] = 0;
    s->gw0s[i].windowAddress = -1;
  }
  s->gw0s[0].coords[0] = 145;
  s->gw0s[0].coords[1] = 0;
  s->gw0s[0].coords[2] = 640;
  s->gw0s[0].coords[3] = 480;
  memset(s->inventory, 0, sizeof(s->inventory));
  s->cursorSprite = g_defaultCursorSprite;
  s->selected = new GameWindowBase*[32];
  memset(s->selected, 0, sizeof(GameWindowBase*) * 32);
  s->hostSelected = s->selected;
}

PlayerContext::~PlayerContext() {
  if (s) {
    for (QueueEventContainer* c : s->queue) {
      delete c;
    }
    for (QueueEventContainer* c : s->queueExtra) {
      delete c;
    }
    delete[] s->windows;
    if (s->ownsSelected) {
      delete[] s->selected;
    }
  }
}

// ---------------------------------------------------------------------------------------------------------
// Runtime: context switching
// ---------------------------------------------------------------------------------------------------------

Runtime& Runtime::get() {
  static Runtime rt;
  return rt;
}

static SceneClassCameraBase* sceneCamera(SceneSim* sim) {
  if (sim == nullptr || sim->handler() == nullptr) {
    return nullptr;
  }
  return sim->handler()->sceneCamera;
}

static void storeContext(Runtime& rt, PlayerContext* c) {
  PlayerContext::Storage& s = *c->s;
  CoreGameClass* h = rt.host;
  s.windows = h->gameWindowsArray;
  s.windowsCounter = h->gameWindowsCounter;
  memcpy(s.queue, h->queuedEventsArray, sizeof(s.queue));
  memcpy(s.queueExtra, h->unusedQueueEventContainer, sizeof(s.queueExtra));
  s.eventCounter = h->eventCounter;
  memcpy(s.toggleableWindows, h->toggleableWindows, sizeof(s.toggleableWindows));
  memcpy(s.gw0s, h->initializedGW0s, sizeof(s.gw0s));
  s.cursorSprite = h->cursorSprite;
  s.callSceneCounter = h->callSceneCounter;
  s.runTickResult = h->RunTickSwitchIntegerResult;
  s.counterDrawObjects = h->counterDrawObjects;
  s.currentMusicIndex = h->currentMusicIndex;
  s.musicTimer = h->float_600000;
  s.hostSelected = h->selectedUnits32;

  memcpy(s.team, TeamCharacterList, sizeof(s.team));
  memcpy(s.bench, BenchedCharacterList, sizeof(s.bench));
  memcpy(s.slots, ActiveTeamCharacterSlots, sizeof(s.slots));
  memcpy(s.inventory, ItemInventory, sizeof(s.inventory));
  s.gold = GoldAmount;

  s.cursorX = CursorXCoord;
  s.cursorY = CursorYCoord;
  s.mouseButtonClick = MouseButtonClick;
  s.mouseInput = MouseInput;
  memcpy(s.inputStates, InputStates128, sizeof(s.inputStates));
  s.flagCursorRelated = FlagCursorRelated;
  s.scCommandRelated = SCCommandRelated;

  if (SceneClassCameraBase* cam = sceneCamera(rt.scene)) {
    s.cam[0] = cam->cameraCoordX;
    s.cam[1] = cam->cameraCoordY;
    s.cam[2] = cam->cameraOffsetX;
    s.cam[3] = cam->cameraOffsetY;
    s.camStatus = cam->status;
  }
  if (rt.scene != nullptr && rt.scene->handler() != nullptr) {
    s.selected = rt.scene->handler()->selectedUnits32;
    if (SceneClassCommand* c = rt.scene->handler()->sceneClassCommand) {
      s.cmd[0] = c->initMinus1;
      s.cmd[1] = c->initialDragCoordX;
      s.cmd[2] = c->initialDragCoordY;
      s.cmd[3] = c->currentDragCoordX;
      s.cmd[4] = c->currentDragCoordY;
      s.cmd[5] = c->flag;
    }
  }
}

static void loadContext(Runtime& rt, PlayerContext* c) {
  PlayerContext::Storage& s = *c->s;
  CoreGameClass* h = rt.host;
  h->gameWindowsArray = s.windows;
  h->gameWindowsCounter = s.windowsCounter;
  memcpy(h->queuedEventsArray, s.queue, sizeof(s.queue));
  memcpy(h->unusedQueueEventContainer, s.queueExtra, sizeof(s.queueExtra));
  h->eventCounter = s.eventCounter;
  memcpy(h->toggleableWindows, s.toggleableWindows, sizeof(s.toggleableWindows));
  memcpy(h->initializedGW0s, s.gw0s, sizeof(s.gw0s));
  h->cursorSprite = s.cursorSprite;
  h->callSceneCounter = s.callSceneCounter;
  h->RunTickSwitchIntegerResult = s.runTickResult;
  h->counterDrawObjects = s.counterDrawObjects;
  h->currentMusicIndex = s.currentMusicIndex;
  h->float_600000 = s.musicTimer;
  h->selectedUnits32 = s.hostSelected;

  memcpy(TeamCharacterList, s.team, sizeof(s.team));
  memcpy(BenchedCharacterList, s.bench, sizeof(s.bench));
  memcpy(ActiveTeamCharacterSlots, s.slots, sizeof(s.slots));
  memcpy(ItemInventory, s.inventory, sizeof(s.inventory));
  GoldAmount = s.gold;

  CursorXCoord = s.cursorX;
  CursorYCoord = s.cursorY;
  MouseButtonClick = s.mouseButtonClick;
  MouseInput = s.mouseInput;
  memcpy(InputStates128, s.inputStates, sizeof(s.inputStates));
  FlagCursorRelated = s.flagCursorRelated;
  SCCommandRelated = s.scCommandRelated;

  if (SceneClassCameraBase* cam = sceneCamera(rt.scene)) {
    cam->cameraCoordX = s.cam[0];
    cam->cameraCoordY = s.cam[1];
    cam->cameraOffsetX = s.cam[2];
    cam->cameraOffsetY = s.cam[3];
    cam->status = s.camStatus;
  }
  if (rt.scene != nullptr && rt.scene->handler() != nullptr) {
    rt.scene->handler()->selectedUnits32 = s.selected;
    if (SceneClassCommand* c = rt.scene->handler()->sceneClassCommand) {
      c->initMinus1 = s.cmd[0];
      c->initialDragCoordX = s.cmd[1];
      c->initialDragCoordY = s.cmd[2];
      c->currentDragCoordX = s.cmd[3];
      c->currentDragCoordY = s.cmd[4];
      c->flag = s.cmd[5];
    }
  }
}

namespace {
// Party members waiting in another scene point here instead of at a scene (some engine code dereferences
// a party member's scene, so it must not be null). Nothing runs in it.
class ParkingScene : public SceneHandler {
public:
  void primarySwitchSingleParam(int32_t, intptr_t, intptr_t) override {}
};
} // namespace

SceneHandler* parkingScene() {
  static SceneHandler* parking = new ParkingScene();
  return parking;
}

void Runtime::activate(PlayerContext* ctx) {
  if (ctx == current) {
    return;
  }
  if (current != nullptr) {
    storeContext(*this, current);
  }
  current = ctx;
  if (ctx != nullptr) {
    loadContext(*this, ctx);
  }
}

// ---------------------------------------------------------------------------------------------------------
// SceneSim
// ---------------------------------------------------------------------------------------------------------

struct SceneSim::Saved {
  int32_t rng;
  ObjectWrapper* objectList;
  int32_t objectCursor;
  int32_t orientationRelated;
  int32_t frameRelated;
  PathfindingDirection* pathLatest;
  PathfindingNodesBlock* pathPool;
  SceneSim* prevScene;
};

void SceneSim::enter() {
  Runtime& rt = Runtime::get();
  if (entered_) {
    return;
  }
  // Leave the context of whatever ran before; this scene's contexts bind to this scene's camera.
  rt.activate(nullptr);
  saved_->rng = RngSeed;
  saved_->objectList = ObjectList;
  saved_->objectCursor = IncrementGradually;
  saved_->orientationRelated = OrientationRelated;
  saved_->frameRelated = FrameRelated;
  saved_->pathLatest = PathfindingLatestDirection;
  saved_->pathPool = WrapperRelated;
  saved_->prevScene = rt.scene;

  RngSeed = rng_;
  ObjectList = objectList_;
  IncrementGradually = objectCursor_;
  OrientationRelated = orientationRelated_;
  FrameRelated = frameRelated_;
  PathfindingLatestDirection = pathLatest_;
  WrapperRelated = pathPool_;
  rt.scene = this;
  entered_ = true;
}

void SceneSim::leave() {
  Runtime& rt = Runtime::get();
  if (!entered_) {
    return;
  }
  rt.activate(nullptr);
  rng_ = RngSeed;
  objectList_ = ObjectList;
  objectCursor_ = IncrementGradually;
  orientationRelated_ = OrientationRelated;
  frameRelated_ = FrameRelated;
  pathLatest_ = PathfindingLatestDirection;
  pathPool_ = WrapperRelated;

  RngSeed = saved_->rng;
  ObjectList = saved_->objectList;
  IncrementGradually = saved_->objectCursor;
  OrientationRelated = saved_->orientationRelated;
  FrameRelated = saved_->frameRelated;
  PathfindingLatestDirection = saved_->pathLatest;
  WrapperRelated = saved_->pathPool;
  rt.scene = saved_->prevScene;
  entered_ = false;
}

// Deletes every party unit of the context that is currently active (its team and bench lists).
static void deleteActiveParty() {
  for (ActiveCharacter** list : {TeamCharacterList, BenchedCharacterList}) {
    int guard = 0;
    while (list[0] != nullptr && guard++ < 16) {
      ActiveCharacter* first = list[0];
      GameWindowBase* unit = first->sceneClassUser;
      if (unit == nullptr) {
        // Should not happen; drop the record so the loop ends.
        int i = 0;
        while (list[i] != nullptr) {
          list[i] = list[i + 1];
          i++;
        }
        delete first;
        continue;
      }
      unit->primarySwitchSingleParam(0x7d12, 0, 0); // off the map, out of the scene
      delete unit;                                   // also removes the record from the list
      if (list[0] == first) {
        break; // destructor did not find it; avoid looping forever
      }
    }
  }
  memset(ActiveTeamCharacterSlots, 0, sizeof(ActiveCharacter*) * 5);
}

SceneSim::SceneSim(uint32_t epoch, const std::string& name, int32_t rngSeed, bool keepNeutralParty)
    : epoch_(epoch), name_(name), keepNeutralParty_(keepNeutralParty), rng_(rngSeed), saved_(new Saved) {
  Runtime& rt = Runtime::get();
  objectList_ = (ObjectWrapper*)new byte[32768 * sizeof(ObjectWrapper)];
  memset(objectList_, 0, 32768 * sizeof(ObjectWrapper));
  neutral_.reset(new PlayerContext());
  neutral_->id = 0;
  neutral_->name = "<neutral>";

  GameWindowBase** ownNeutralSelection = neutral_->s->selected;
  enter();
  rt.activate(neutral_.get());

  char sceneName[24];
  memset(sceneName, 0, sizeof(sceneName));
  strncpy(sceneName, name.c_str(), sizeof(sceneName) - 1);
  SceneInstance* loader = new SceneInstance(sceneName);
  rt.host->StoreAndInitializeObject(loader);
  GlobalSceneInstanceIndex = 0;
  int guard = 0;
  do {
    loader->ParseSceneTxt();
  } while (GlobalSceneInstanceIndex != 0 && ++guard < 200000);
  scene_ = loader->large65736;

  // The loader queued its own removal in the host; do it here instead.
  rt.host->eventCounter = 0;
  for (int i = 0; i < rt.host->gameWindowsCounter; i++) {
    if (rt.host->gameWindowsArray[i] == loader) {
      rt.host->gameWindowsArray[i] = nullptr;
    }
  }
  for (int i = 0; i < 20; i++) {
    if (rt.host->initializedGW0s[i].windowAddress != -1 && rt.host->gameWindowsArray[rt.host->initializedGW0s[i].windowAddress] == nullptr) {
      rt.host->initializedGW0s[i].windowAddress = -1;
    }
  }
  delete loader;
  rt.host->eventCounter = 0;

  // Bind the neutral context to this scene: its selection is the scene's own array, its camera the
  // scene's initial camera.
  rt.activate(nullptr);
  neutral_->s->ownsSelected = false;
  delete[] ownNeutralSelection;
  neutral_->s->selected = scene_->selectedUnits32;
  neutral_->s->hostSelected = scene_->selectedUnits32;
  if (SceneClassCameraBase* cam = scene_->sceneCamera) {
    neutral_->s->cam[0] = cam->cameraCoordX;
    neutral_->s->cam[1] = cam->cameraCoordY;
    neutral_->s->cam[2] = cam->cameraOffsetX;
    neutral_->s->cam[3] = cam->cameraOffsetY;
    neutral_->s->camStatus = cam->status;
  }
  rt.activate(neutral_.get());
  if (!keepNeutralParty_) {
    // scene.txt "user" lines with a party character's name (the hero in the start scene) made these
    // units members of the neutral party. Players bring their own party; remove them.
    deleteActiveParty();
    memset(ItemInventory, 0, sizeof(InventoryItemStruct) * 32);
  }
  leave();
}

SceneSim::~SceneSim() {
  Runtime& rt = Runtime::get();
  enter();
  std::vector<uint32_t> ids = playerIds();
  for (uint32_t id : ids) {
    removePlayer(id);
  }
  rt.activate(neutral_.get());
  deleteActiveParty();
  if (scene_ != nullptr) {
    delete scene_;
    scene_ = nullptr;
  }
  rt.activate(nullptr);
  // Free this scene's pathfinding node pool.
  PathfindingNodesBlock* block = WrapperRelated;
  while (block != nullptr) {
    PathfindingNodesBlock* next = block->next;
    delete block;
    block = next;
  }
  WrapperRelated = nullptr;
  leave();
  pathPool_ = nullptr;
  delete[] (byte*)objectList_;
}

bool SceneSim::isScene(GameWindowBase* w) const { return scene_ != nullptr && w == static_cast<GameWindowBase*>(scene_); }

bool SceneSim::isWorldMap() const { return scene_ != nullptr && scene_->mapType == MapType::World; }

std::vector<uint32_t> SceneSim::playerIds() const {
  std::vector<uint32_t> ids;
  for (const auto& kv : players_) {
    ids.push_back(kv.first);
  }
  return ids;
}

PlayerContext* SceneSim::player(uint32_t id) {
  auto it = players_.find(id);
  return it == players_.end() ? nullptr : it->second.get();
}

PlayerContext* SceneSim::ownerOf(GameWindowBase* unit) {
  Runtime& rt = Runtime::get();
  for (auto& kv : players_) {
    PlayerContext* p = kv.second.get();
    ActiveCharacter** team = (p == rt.current) ? TeamCharacterList : p->s->team;
    ActiveCharacter** bench = (p == rt.current) ? BenchedCharacterList : p->s->bench;
    for (int i = 0; i < 12 && team[i] != nullptr; i++) {
      if (team[i]->sceneClassUser == unit) {
        return p;
      }
    }
    for (int i = 0; i < 12 && bench[i] != nullptr; i++) {
      if (bench[i]->sceneClassUser == unit) {
        return p;
      }
    }
  }
  return nullptr;
}

// Characters id of a party member of the active context, or -1.
static int32_t characterIdOf(GameWindowBase* unit) {
  for (ActiveCharacter** list : {TeamCharacterList, BenchedCharacterList}) {
    for (int i = 0; i < 12 && list[i] != nullptr; i++) {
      if (list[i]->sceneClassUser == unit) {
        return list[i]->characterId;
      }
    }
  }
  return -1;
}

void SceneSim::addLimbo(GameWindowBase* unit, const std::string& targetScene) {
  // A unit went through a gate (or a script warped it): like single-player it goes alone. It waits in
  // the target scene; the player's view follows when the gate says so (LimboScene 0x7d07).
  Runtime& rt = Runtime::get();
  PlayerContext* owner = ownerOf(unit);
  if (owner == nullptr) {
    return; // a neutral unit walked through a gate: it just leaves the map (0x7d12 already ran)
  }
  ContextScope scope(owner);
  int32_t charId = characterIdOf(unit);
  SceneClassUser* u = dynamic_cast<SceneClassUser*>(unit);
  if (charId < 0 || u == nullptr) {
    return;
  }
  PlayerContext::Parked& place = owner->parked[charId];
  place.scene = targetScene;
  place.x = u->floatMultiplier1_pos1;
  place.y = u->floatMultiplier2_pos2;
  unit->mainSceneHandler = parkingScene();
  (void)rt;
  limbo_.push_back({owner->id, unit, targetScene});
}

void SceneSim::requestViewSwitch(PlayerContext* p, const std::string& scene) {
  if (p == nullptr || p->id == 0 || p->remote || scene.empty() || scene == name_) {
    return;
  }
  if (p->exit.kind == ExitKind::None) { // the first request of the tick wins
    p->exit.kind = ExitKind::Transfer;
    p->exit.scene = scene;
    p->exit.x = p->exit.y = 0;
    for (const auto& kv : p->parked) {
      if (kv.second.scene == scene) {
        p->exit.x = kv.second.x;
        p->exit.y = kv.second.y;
        break;
      }
    }
  }
}

void SceneSim::deriveInput(PlayerContext* p) {
  // Same derivation as GetTickCountsAndAsyncStates, from the replicated raw input.
  CursorXCoord = p->raw.cursorX;
  CursorYCoord = p->raw.cursorY;
  uint32_t left = (p->raw.mouse & hznet::Mouse_Left) ? 1u : 0u;
  uint32_t right = (p->raw.mouse & hznet::Mouse_Right) ? 1u : 0u;
  MouseInput = left + ((right + (MouseInput * 8)) * 2);
  MouseButtonClick = (int32_t)MouseInput;
  for (uint32_t i = 0; i < 22; i++) {
    int32_t idx = InputCodes[i].index;
    char pressed = (p->raw.keys >> i) & 1u ? 1 : 0;
    InputStates128[idx] = (char)(pressed + ((InputStates128[idx] & 1U) * 16));
  }
}

// CoreGameClass::CallsLoadSceneEtc without the music and without ticking the scene (the scene ticks once
// per step, after every player's UI phase).
void SceneSim::uiPhase(PlayerContext* p) {
  (void)p;
  CoreGameClass* h = Runtime::get().host;
  h->callSceneCounter = h->callSceneCounter + 1;
  if ((MouseButtonClick & 0x33) == 0) {
    FlagCursorRelated = -1;
  }

  while (true) {
    int32_t ev = (int32_t)h->__InlinePopEvent();
    if (ev == 0) {
      break;
    }
    if (ev == 0x7d00) {
      int32_t idx = (int32_t)h->__InlinePopEvent();
      if (h->initializedGW0s[0].windowAddress == idx) {
        h->initializedGW0s[0].windowAddress = -1;
      }
      GameWindowBase* w = h->gameWindowsArray[idx];
      if (w != nullptr && !isScene(w)) {
        delete w;
      }
    }
    else if (ev == 0x7d01) {
      int32_t idx = (int32_t)h->__InlinePopEvent();
      GameWindowBase** arr = h->gameWindowsArray;
      if (arr[idx] != nullptr) {
        int32_t old = h->initializedGW0s[0].windowAddress;
        if (old != -1 && old != idx && arr[old] != nullptr) {
          arr[old]->primarySwitchSingleParam(0x7d0d, 0, 0);
        }
        int32_t sidebar = h->initializedGW0s[1].windowAddress;
        h->initializedGW0s[0].windowAddress = idx;
        if (sidebar != -1) {
          SceneHandler* sh = static_cast<SceneHandler*>(arr[idx]);
          arr[sidebar]->primarySwitchSingleParam(0x7d07, (intptr_t)sh, 0);
        }
      }
    }
  }

  h->primarySwitchSingleParam(0x7d35, 0, 0x1);
  h->primarySwitchSingleParam(0x7d35, 0, 0x2);
  int32_t cursorWindow = FlagCursorRelated;
  for (int32_t wi = 9; wi >= 0; wi--) {
    WindowReference* ref = &h->initializedGW0s[wi];
    GameWindowBase* w;
    if (ref->windowAddress == -1 || (w = h->gameWindowsArray[ref->windowAddress]) == nullptr) {
      continue;
    }
    bool inside = cursorWindow == -1 && ref->coords[0] <= CursorXCoord && CursorXCoord < ref->coords[2] &&
                  ref->coords[1] <= CursorYCoord && CursorYCoord < ref->coords[3];
    if (inside || cursorWindow == wi) {
      w->primarySwitchSingleParam(0x7d0e, 0x1, 0x0);
      cursorWindow = wi;
      FlagCursorRelated = wi;
    }
    else {
      w->primarySwitchSingleParam(0x7d0e, 0x0, 0x0);
      cursorWindow = FlagCursorRelated;
    }
  }
  for (int32_t wi = 1; wi < 20; wi++) {
    intptr_t addr = h->initializedGW0s[wi].windowAddress;
    if (addr != -1 && h->gameWindowsArray[addr] != nullptr) {
      h->gameWindowsArray[addr]->primarySwitchSingleParam(0x7d3c, 0x0, 0x0);
    }
  }
  // The player's camera eases towards its target like the scene's camera object does each tick.
  if (scene_->sceneCamera != nullptr) {
    scene_->sceneCamera->primarySwitchSingleParam(0x7d3c, 0, 0);
  }
}

void SceneSim::sanitizeSelections() {
  // A selectable unit that was deleted during the tick may still be in another player's selection.
  Runtime& rt = Runtime::get();
  auto live = [this](GameWindowBase* w) {
    for (int i = 0; i < scene_->gameWindowsCounter; i++) {
      if (scene_->gameWindowsArray[i] == w) {
        return true;
      }
    }
    return false;
  };
  auto clean = [&](GameWindowBase** sel) {
    if (sel == nullptr) {
      return;
    }
    int out = 0;
    for (int i = 0; i < 32 && sel[i] != nullptr; i++) {
      if (live(sel[i])) {
        sel[out++] = sel[i];
      }
    }
    for (int i = out; i < 32; i++) {
      sel[i] = nullptr;
    }
  };
  rt.activate(nullptr);
  for (auto& kv : players_) {
    clean(kv.second->s->selected);
  }
  clean(neutral_->s->selected);
}

// --- party members (all in the active context) ----------------------------------------------------------

static ActiveCharacter* findMember(int32_t charId) {
  for (ActiveCharacter** list : {TeamCharacterList, BenchedCharacterList}) {
    for (int i = 0; i < 12 && list[i] != nullptr; i++) {
      if (list[i]->characterId == charId) {
        return list[i];
      }
    }
  }
  return nullptr;
}

static bool removeFromList(ActiveCharacter** list, ActiveCharacter* c) {
  for (int i = 0; i < 12 && list[i] != nullptr; i++) {
    if (list[i] == c) {
      for (int j = i; j < 11; j++) {
        list[j] = list[j + 1];
      }
      list[11] = nullptr;
      return true;
    }
  }
  return false;
}

static void appendToList(ActiveCharacter** list, ActiveCharacter* c) {
  int i = 0;
  while (i < 11 && list[i] != nullptr) {
    i++;
  }
  list[i] = c;
}

static void setBenched(ActiveCharacter* c, bool benched) {
  ActiveCharacter** from = benched ? TeamCharacterList : BenchedCharacterList;
  ActiveCharacter** to = benched ? BenchedCharacterList : TeamCharacterList;
  if (removeFromList(from, c)) {
    appendToList(to, c);
  }
}

static void deleteMember(ActiveCharacter* c) {
  GameWindowBase* unit = c->sceneClassUser;
  unit->primarySwitchSingleParam(0x7d12, 0, 0); // off the map
  delete unit;                                   // also removes the record from its list
}

// Copies a snapshot record's stats and equipment onto an existing member.
static void applyRecord(ActiveCharacter* c, const CharacterDetails& cd) {
  memcpy(&c->charEquip, &cd.equipment, sizeof(CharacterEquipment));
  memcpy(c->characterBaseStats, &cd.stats, sizeof(NumericalCharacterStats));
}

// Creates a party member from its record, standing at tile (x, y), not yet in any scene.
static ActiveCharacter* createMember(const CharacterDetails& cd, int32_t charId, int32_t x, int32_t y) {
  new SceneClassUser(x, y, CharacterNames[charId], cd.largeNumber, 0, 0);
  ActiveCharacter* c = findMember(charId);
  if (c == nullptr) {
    return nullptr;
  }
  memcpy(&c->charEquip, &cd.equipment, sizeof(CharacterEquipment));
  c->sceneClassUser->primarySwitchSingleParam(0x7d3d, (intptr_t)&cd.stats, 0);
  // The constructor picks the sprites of the outfit the story table has; use the member's own outfit (a
  // level-1 Doviche wears his first outfit, not the one he has when he joins the story).
  if (SceneClassUser* u = dynamic_cast<SceneClassUser*>(c->sceneClassUser)) {
    int32_t outfit = cd.stats.SpriteOutfitLevel;
    outfit = outfit < 0 ? 0 : (outfit > 3 ? 3 : outfit);
    const char* battle = (&ListOfDefaultCharacterStats[charId].Battle1)[outfit * 2];
    const char* town = (&ListOfDefaultCharacterStats[charId].Town1)[outfit * 2];
    if (battle != nullptr && town != nullptr) {
      snprintf(u->names, sizeof(u->names), "%s", battle);
      snprintf(u->townSpriteRelated, sizeof(u->townSpriteRelated), "%s", town);
    }
  }
  return c;
}

// Puts the active context's members in snapshot order (the sidebar shows the team in list order).
static void orderLikeSnapshot(const PlayerSnapshot& snap) {
  for (ActiveCharacter** list : {TeamCharacterList, BenchedCharacterList}) {
    ActiveCharacter* ordered[12] = {};
    int n = 0;
    for (const PlayerSnapshot::Character& r : snap.characters) {
      for (int i = 0; i < 12 && list[i] != nullptr; i++) {
        if (list[i]->characterId == r.characterId()) {
          ordered[n++] = list[i];
        }
      }
    }
    for (int i = 0; i < 12 && list[i] != nullptr; i++) {
      bool seen = false;
      for (int k = 0; k < n; k++) {
        seen = seen || ordered[k] == list[i];
      }
      if (!seen && n < 12) {
        ordered[n++] = list[i];
      }
    }
    memcpy(list, ordered, sizeof(ordered));
  }
}

// A PlayerJoin. Without `presence`: the player's view comes to this scene (its windows, inventory, input);
// members standing here appear here (or, if the player already has a presence here, stay as they are),
// the others wait elsewhere as stand-ins. With `presence`: only the snapshot's members come to this
// scene, as units without windows: the player looks at another scene.
void SceneSim::joinPlayer(uint32_t id, const std::string& name, int32_t x, int32_t y, const std::vector<uint8_t>& snapshotBytes, bool presence) {
  Runtime& rt = Runtime::get();
  PlayerSnapshot snap;
  if (!PlayerSnapshot::decode(snapshotBytes, snap)) {
    fprintf(stderr, "[mp] scene %s: bad snapshot for player %u\n", name_.c_str(), id);
    return;
  }
  PlayerContext* p = player(id);
  if (!presence && p != nullptr && !p->remote) {
    removePlayer(id); // a fresh start of the same player
    p = nullptr;
  }
  if (p == nullptr) {
    std::unique_ptr<PlayerContext> ctx(new PlayerContext());
    ctx->id = id;
    ctx->name = name;
    ctx->remote = true;
    // New players start with the scene's initial camera; the first unit centres it.
    memcpy(ctx->s->cam, neutral_->s->cam, sizeof(ctx->s->cam));
    ctx->s->camStatus = 0;
    memcpy(ctx->s->cmd, neutral_->s->cmd, sizeof(ctx->s->cmd));
    p = ctx.get();
    players_[id] = std::move(ctx);
  }

  ContextScope scope(p);
  CoreGameClass* h = rt.host;
  if (!presence) {
    p->remote = false;
    p->name = name;
    GameWindowSidebar* sidebar = new GameWindowSidebar();
    h->StoreAndInitializeObject(sidebar);
    h->StoreAndInitializeObject(scene_);
    scene_->primarySwitchSingleParam(0x7d07, 0, 0);
    GoldAmount = snap.gold;
    memcpy(ItemInventory, snap.inventory, sizeof(InventoryItemStruct) * 32);
  }

  for (const PlayerSnapshot::Character& loc : snap.characters) {
    const CharacterDetails& cd = loc.d;
    int32_t partyFlag = cd.partyFlag;
    int32_t charId = loc.characterId();
    if (charId < 0 || charId >= 10) {
      continue;
    }
    bool benched = partyFlag >= 11;
    std::string where = loc.sceneName();
    bool here = presence || where.empty() || where == name_;
    ActiveCharacter* existing = findMember(charId);
    if (existing != nullptr) {
      if (existing->sceneClassUser->mainSceneHandler == scene_) {
        continue; // standing here already (a presence that becomes the view): its live state wins
      }
      if (!here) {
        // A stand-in for a member elsewhere: refresh what it shows.
        applyRecord(existing, cd);
        PlayerContext::Parked& place = p->parked[charId];
        place.scene = where;
        place.x = loc.x;
        place.y = loc.y;
        continue;
      }
      p->parked.erase(charId);
      deleteMember(existing); // the stand-in makes way for the member itself
    }
    if (benched && presence) {
      continue;
    }
    bool atOwnPlace = here && !where.empty();
    ActiveCharacter* c = createMember(cd, charId, atOwnPlace ? loc.x : x, atOwnPlace ? loc.y : y);
    if (c == nullptr) {
      continue;
    }
    if (benched) {
      setBenched(c, true);
    }
    else if (!here) {
      // Waits in another scene (where the server keeps its presence): a stand-in.
      c->sceneClassUser->mainSceneHandler = parkingScene();
      PlayerContext::Parked& place = p->parked[charId];
      place.scene = where;
      place.x = loc.x;
      place.y = loc.y;
    }
    else {
      scene_->primarySwitchSingleParam(0x7d27, (intptr_t)c->sceneClassUser, 0);
      if (!presence) {
        scene_->primarySwitchSingleParam(0x7d1a, (intptr_t)c->sceneClassUser, 0);
      }
    }
  }

  if (!presence) {
    orderLikeSnapshot(snap);
    // Select the members standing here and centre the view on the first.
    scene_->primarySwitchSingleParam(0x7d1a, 0, 0);
    GameWindowBase* first = nullptr;
    for (int i = 0; i < 12 && TeamCharacterList[i] != nullptr; i++) {
      GameWindowBase* u = TeamCharacterList[i]->sceneClassUser;
      if (u->mainSceneHandler == scene_) {
        scene_->primarySwitchSingleParam(0x7d1a, (intptr_t)u, 0);
        first = first != nullptr ? first : u;
      }
    }
    if (first != nullptr) {
      scene_->primarySwitchSingleParam(0x7d07, (intptr_t)first, 0);
    }
  }
}

// The player's view leaves this scene: its windows and stand-ins go, its members standing here stay as a
// presence (they keep fighting, can be attacked, gain experience).
void SceneSim::demotePlayer(uint32_t id) {
  Runtime& rt = Runtime::get();
  PlayerContext* p = player(id);
  if (p == nullptr) {
    return;
  }
  bool empty = false;
  {
    ContextScope scope(p);
    CoreGameClass* h = rt.host;
    for (int i = 0; i < h->gameWindowsCounter; i++) {
      GameWindowBase* w = h->gameWindowsArray[i];
      if (w != nullptr && !isScene(w)) {
        h->gameWindowsArray[i] = nullptr;
        delete w;
      }
    }
    for (int i = 0; i < h->gameWindowsCounter; i++) {
      h->gameWindowsArray[i] = nullptr;
    }
    h->gameWindowsCounter = 0;
    h->eventCounter = 0;
    for (int i = 0; i < 7; i++) {
      h->toggleableWindows[i] = -1;
    }
    for (int i = 0; i < 20; i++) {
      h->initializedGW0s[i].windowAddress = -1;
    }
    for (ActiveCharacter** list : {TeamCharacterList, BenchedCharacterList}) {
      int guard = 0;
      for (int i = 0; i < 12 && list[i] != nullptr && guard++ < 24;) {
        if (list[i]->sceneClassUser->mainSceneHandler != scene_) {
          deleteMember(list[i]); // shifts the list
        }
        else {
          i++;
        }
      }
    }
    memset(ItemInventory, 0, sizeof(InventoryItemStruct) * 32);
    GoldAmount = 0;
    memset(scene_->selectedUnits32, 0, sizeof(GameWindowBase*) * 32);
    empty = TeamCharacterList[0] == nullptr && BenchedCharacterList[0] == nullptr;
  }
  p->remote = true;
  p->parked.clear();
  p->exit = ExitRequest();
  p->gameOverShown = false;
  p->raw = hznet::InputState();
  if (empty) {
    removePlayer(id);
  }
}

void SceneSim::applyPartyUpdate(uint32_t id, const std::vector<uint8_t>& bytes) {
  PlayerContext* p = player(id);
  PlayerSnapshot snap;
  if (p == nullptr || p->remote || !PlayerSnapshot::decode(bytes, snap)) {
    return;
  }
  ContextScope scope(p);
  for (const PlayerSnapshot::Character& r : snap.characters) {
    ActiveCharacter* c = findMember(r.characterId());
    if (c == nullptr || c->sceneClassUser->mainSceneHandler == scene_) {
      continue; // only stand-ins of members elsewhere
    }
    applyRecord(c, r.d);
    setBenched(c, r.d.partyFlag >= 11);
    if (!r.sceneName().empty() && r.sceneName() != name_) {
      PlayerContext::Parked& place = p->parked[r.characterId()];
      place.scene = r.sceneName();
      place.x = r.x;
      place.y = r.y;
    }
  }
}

static PlayerSnapshot::Character memberRecord(PlayerContext* p, ActiveCharacter* c, bool benched, SceneHandler* scene_, const std::string& name_) {
  PlayerSnapshot::Character cd;
  cd.d.partyFlag = c->characterId + (benched ? 11 : 1);
  cd.d.largeNumber = 0;
  for (int i = 0; i < 0x8000; i++) {
    if (ObjectList[i].sceneClassObjectPointer == c->sceneClassUser) {
      cd.d.largeNumber = (int32_t)ObjectList[i].scriptUserFlags;
    }
  }
  SceneClassUser* unit = dynamic_cast<SceneClassUser*>(c->sceneClassUser);
  if (cd.d.largeNumber == 0 && unit != nullptr) {
    cd.d.largeNumber = (int32_t)unit->userFlags;
  }
  memcpy(&cd.d.equipment, &c->charEquip, sizeof(CharacterEquipment));
  memcpy(&cd.d.stats, c->characterBaseStats, sizeof(NumericalCharacterStats));
  auto it = p->parked.find(c->characterId);
  if (it != p->parked.end() && unit != nullptr && unit->mainSceneHandler != scene_) {
    cd.setScene(it->second.scene);
    cd.x = it->second.x;
    cd.y = it->second.y;
  }
  else if (unit != nullptr && unit->mainSceneHandler == scene_) {
    cd.setScene(name_);
    cd.x = unit->floatMultiplier1_pos1;
    cd.y = unit->floatMultiplier2_pos2;
  }
  return cd;
}

void SceneSim::removePlayer(uint32_t id) {
  Runtime& rt = Runtime::get();
  auto it = players_.find(id);
  if (it == players_.end()) {
    return;
  }
  PlayerContext* p = it->second.get();
  {
    ContextScope scope(p);
    CoreGameClass* h = rt.host;
    // Windows first (they may point at units), never the shared scene.
    for (int i = 0; i < h->gameWindowsCounter; i++) {
      GameWindowBase* w = h->gameWindowsArray[i];
      if (w != nullptr && !isScene(w)) {
        if (getenv("MP_DEBUG")) fprintf(stderr, "[mp] remove player %u: window %d %p %s\n", id, i, (void*)w, typeid(*w).name());
        h->gameWindowsArray[i] = nullptr;
        delete w;
      }
    }
    for (int i = 0; i < h->gameWindowsCounter; i++) {
      h->gameWindowsArray[i] = nullptr;
    }
    deleteActiveParty();
    memset(scene_->selectedUnits32, 0, sizeof(GameWindowBase*) * 32);
  }
  limbo_.erase(std::remove_if(limbo_.begin(), limbo_.end(), [id](const Limbo& l) { return l.playerId == id; }), limbo_.end());
  if (rt.current == p) {
    rt.current = nullptr;
  }
  players_.erase(it);
}

void SceneSim::applyCmd(const hznet::Cmd& c) {
  switch (c.type) {
  case hznet::CmdType::PlayerInput: {
    PlayerContext* p = player(c.playerId);
    if (p != nullptr) {
      p->raw = c.input;
    }
    break;
  }
  case hznet::CmdType::PlayerJoin:
    joinPlayer(c.playerId, c.name, c.x, c.y, c.snapshot, c.presence);
    break;
  case hznet::CmdType::PartyUpdate:
    applyPartyUpdate(c.playerId, c.snapshot);
    break;
  case hznet::CmdType::PlayerLeave:
    removePlayer(c.playerId);
    break;
  case hznet::CmdType::SetWorldFlag:
    if (c.flagIndex < 2048) {
      GameFlags[c.flagIndex] = c.flagValue;
    }
    break;
  }
}

StepEvents SceneSim::step(const std::vector<hznet::Cmd>& cmds) {
  Runtime& rt = Runtime::get();
  StepEvents events;
  enter();
  rt.activate(neutral_.get());

  for (const hznet::Cmd& c : cmds) {
    rt.activate(neutral_.get());
    applyCmd(c);
  }

  for (auto& kv : players_) {
    PlayerContext* p = kv.second.get();
    if (p->remote) {
      continue; // a presence has no windows and no input
    }
    rt.activate(p);
    deriveInput(p);
    uiPhase(p);
  }

  rt.activate(neutral_.get());
  scene_->primarySwitchSingleParam(0x7d3c, 0, 0);
  sanitizeSelections();

  // A player whose party members all left this scene without its view following (they went through a
  // gate unselected) follows the first of them that waits elsewhere.
  rt.activate(nullptr);
  for (auto& kv : players_) {
    PlayerContext* p = kv.second.get();
    if (p->remote || p->exit.kind != ExitKind::None || p->parked.empty()) {
      continue;
    }
    bool anyHere = false;
    const std::string* firstAway = nullptr;
    for (int i = 0; i < 12 && p->s->team[i] != nullptr; i++) {
      if (p->s->team[i]->sceneClassUser->mainSceneHandler == scene_) {
        anyHere = true;
      }
      else if (firstAway == nullptr) {
        auto it = p->parked.find(p->s->team[i]->characterId);
        if (it != p->parked.end()) {
          firstAway = &it->second.scene;
        }
      }
    }
    if (!anyHere && firstAway != nullptr) {
      requestViewSwitch(p, *firstAway);
    }
  }

  // Units that went through a gate go to their target scene (where the server gives the player a
  // presence), unless the player's view goes there with them (then they are part of its join).
  for (const Limbo& l : limbo_) {
    PlayerContext* p = player(l.playerId);
    if (p == nullptr || (!p->remote && p->exit.kind == ExitKind::Transfer && p->exit.scene == l.scene)) {
      continue;
    }
    ContextScope scope(p);
    ActiveCharacter* c = nullptr;
    for (ActiveCharacter** list : {TeamCharacterList, BenchedCharacterList}) {
      for (int i = 0; i < 12 && list[i] != nullptr; i++) {
        if (list[i]->sceneClassUser == l.unit) {
          c = list[i];
        }
      }
    }
    if (c == nullptr) {
      continue;
    }
    PlayerSnapshot one;
    one.characters.push_back(memberRecord(p, c, false, scene_, name_));
    StepEvents::Move mv;
    mv.playerId = l.playerId;
    mv.scene = l.scene;
    mv.snapshot = one.encode();
    events.moves.push_back(std::move(mv));
    if (p->remote) {
      // A presence keeps no stand-ins: the member now lives in the other scene.
      p->parked.erase(c->characterId);
      deleteMember(c);
    }
  }

  // Players whose view leaves this scene (or who leave the game) leave at the end of the tick on every
  // machine alike; the server then decides where they go. On a view change their members standing here
  // stay here.
  std::vector<uint32_t> leaving;
  for (auto& kv : players_) {
    if (!kv.second->remote && kv.second->exit.kind != ExitKind::None) {
      leaving.push_back(kv.first);
    }
  }
  for (uint32_t id : leaving) {
    PlayerContext* p = player(id);
    StepEvents::Exit ex;
    ex.playerId = id;
    ex.request = p->exit;
    ex.snapshot = snapshotPlayer(id);
    events.exits.push_back(std::move(ex));
    if (p->exit.kind == ExitKind::Transfer) {
      demotePlayer(id);
    }
    else {
      removePlayer(id);
    }
  }
  // A presence whose members all left.
  std::vector<uint32_t> gone;
  rt.activate(nullptr);
  for (auto& kv : players_) {
    if (kv.second->remote && kv.second->s->team[0] == nullptr && kv.second->s->bench[0] == nullptr) {
      gone.push_back(kv.first);
    }
  }
  for (uint32_t id : gone) {
    removePlayer(id);
  }
  limbo_.clear();

  tick_++;
  // The menu's speed slider writes the global tick rate; the server sets the pace in multiplayer.
  TimeResolution_45or15 = (int32_t)hznet::kDefaultTickRate;
  rt.activate(nullptr);
  leave();
  return events;
}

std::vector<uint8_t> SceneSim::snapshotPlayer(uint32_t id) {
  Runtime& rt = Runtime::get();
  PlayerContext* p = player(id);
  if (p == nullptr) {
    return {};
  }
  bool wasEntered = entered_;
  enter();
  PlayerSnapshot snap;
  {
    ContextScope scope(p);
    snap.gold = GoldAmount;
    memcpy(snap.inventory, ItemInventory, sizeof(snap.inventory));
    auto add = [&](ActiveCharacter* c, int32_t flagBase) { snap.characters.push_back(memberRecord(p, c, flagBase == 11, scene_, name_)); };
    for (int i = 0; TeamCharacterList[i] != nullptr && i < 12; i++) {
      add(TeamCharacterList[i], 1);
    }
    for (int i = 0; BenchedCharacterList[i] != nullptr && i < 12; i++) {
      add(BenchedCharacterList[i], 11);
    }
  }
  (void)rt;
  if (!wasEntered) {
    leave();
  }
  return snap.encode();
}

bool SceneSim::playerCamera(uint32_t id, int32_t& x, int32_t& y) {
  PlayerContext* p = player(id);
  if (p == nullptr || scene_->sceneCamera == nullptr) {
    return false;
  }
  if (Runtime::get().current == p) {
    x = scene_->sceneCamera->cameraCoordX;
    y = scene_->sceneCamera->cameraCoordY;
  }
  else {
    x = p->s->cam[0];
    y = p->s->cam[1];
  }
  return true;
}

bool SceneSim::playerPosition(uint32_t id, int32_t& x, int32_t& y) {
  PlayerContext* p = player(id);
  if (p == nullptr) {
    return false;
  }
  Runtime& rt = Runtime::get();
  ActiveCharacter** team = (p == rt.current) ? TeamCharacterList : p->s->team;
  for (int i = 0; i < 12 && team[i] != nullptr; i++) {
    SceneClassUser* u = dynamic_cast<SceneClassUser*>(team[i]->sceneClassUser);
    if (u != nullptr && u->mainSceneHandler == scene_) {
      x = u->floatMultiplier1_pos1;
      y = u->floatMultiplier2_pos2;
      return true;
    }
  }
  return false;
}

std::string SceneSim::describeUnits() {
  std::string out;
  char buf[200];
  for (int i = 0; i < scene_->gameWindowsCounter; i++) {
    SceneClassUser* u = dynamic_cast<SceneClassUser*>(scene_->gameWindowsArray[i]);
    if (u != nullptr) {
      snprintf(buf, sizeof(buf), "  %-10s (%d,%d) flags %06x hp %d/%d action %x owner %s\n", u->names, u->floatMultiplier1_pos1, u->floatMultiplier2_pos2,
               u->userFlags, u->numericalCharacterStats.CurrentHp, u->numericalCharacterStats.MaxHp, u->voluntaryActionSwitchFlag,
               ownerOf(u) ? ownerOf(u)->name.c_str() : "-");
      out += buf;
    }
  }
  return out;
}

void SceneSim::debugPerturb() { rng_ ^= 0x5a5a5a5a; }

std::string SceneSim::describePlayer(uint32_t id) {
  PlayerContext* p = player(id);
  if (p == nullptr) {
    return "no such player";
  }
  bool wasEntered = entered_;
  enter();
  std::string out;
  char buf[256];
  {
    ContextScope scope(p);
    CoreGameClass* h = Runtime::get().host;
    for (int i = 0; i < 20; i++) {
      intptr_t a = h->initializedGW0s[i].windowAddress;
      if (a != -1) {
        GameWindowBase* w = h->gameWindowsArray[a];
        snprintf(buf, sizeof(buf), "gw0s[%d]=#%ld %s (%d,%d,%d,%d)\n", i, (long)a, w ? typeid(*w).name() : "null", h->initializedGW0s[i].coords[0],
                 h->initializedGW0s[i].coords[1], h->initializedGW0s[i].coords[2], h->initializedGW0s[i].coords[3]);
        out += buf;
      }
    }
    int sel = 0;
    while (sel < 32 && scene_->selectedUnits32[sel] != nullptr) {
      sel++;
    }
    snprintf(buf, sizeof(buf), "selected %d, cursor (%d,%d) click %x flagCursor %d\n", sel, CursorXCoord, CursorYCoord, MouseButtonClick,
             FlagCursorRelated);
    out += buf;
    if (scene_->sceneCamera) {
      snprintf(buf, sizeof(buf), "camera (%d,%d) -> (%d,%d)\n", scene_->sceneCamera->cameraCoordX, scene_->sceneCamera->cameraCoordY,
               scene_->sceneCamera->cameraOffsetX, scene_->sceneCamera->cameraOffsetY);
      out += buf;
    }
    for (int i = 0; i < 12 && TeamCharacterList[i] != nullptr; i++) {
      SceneClassUser* u = dynamic_cast<SceneClassUser*>(TeamCharacterList[i]->sceneClassUser);
      if (u != nullptr) {
        snprintf(buf, sizeof(buf), "unit %d: id %d at (%d,%d) flags %x action %x hp %d/%d in scene %d\n", i, TeamCharacterList[i]->characterId,
                 u->floatMultiplier1_pos1, u->floatMultiplier2_pos2, u->userFlags, u->voluntaryActionSwitchFlag, u->numericalCharacterStats.CurrentHp,
                 u->numericalCharacterStats.MaxHp, u->mainSceneHandler == scene_);
        out += buf;
      }
    }
  }
  if (!wasEntered) {
    leave();
  }
  return out;
}

// FNV-1a 64.
struct Hasher {
  uint64_t h = 0xcbf29ce484222325ull;
  void bytes(const void* p, size_t n) {
    const uint8_t* b = (const uint8_t*)p;
    for (size_t i = 0; i < n; i++) {
      h ^= b[i];
      h *= 0x100000001b3ull;
    }
  }
  template <typename T>
  void val(const T& v) {
    bytes(&v, sizeof(v));
  }
};

uint64_t SceneSim::hash() {
  Hasher hs;
  bool wasEntered = entered_;
  enter();
  Runtime::get().activate(nullptr);
  hs.val(tick_);
  hs.val(RngSeed);
  hs.val(IncrementGradually);
  hs.bytes(GameFlags, sizeof(int32_t) * 2048);
  for (int i = 0; i < scene_->gameWindowsCounter; i++) {
    GameWindowBase* w = scene_->gameWindowsArray[i];
    if (w == nullptr) {
      hs.val((int32_t)-1);
      continue;
    }
    SceneClassUser* u = dynamic_cast<SceneClassUser*>(w);
    if (u == nullptr) {
      hs.val(w->matrixIndexXTimes16);
      hs.val(w->matrixIndexYTimes16);
      continue;
    }
    hs.val(u->floatMultiplier1_pos1);
    hs.val(u->floatMultiplier2_pos2);
    hs.val(u->floatTimesMultiplier1);
    hs.val(u->floatTimesMultiplier2);
    hs.val(u->numericalCharacterStats);
    hs.val(u->statusCondition);
    hs.val(u->orientation);
    hs.val(u->voluntaryActionSwitchFlag);
    hs.val(u->statusInternalTimer);
    hs.val(u->userFlags);
    hs.val(u->objectListId);
  }
  for (auto& kv : players_) {
    PlayerContext::Storage& s = *kv.second->s;
    hs.val(kv.first);
    hs.val(s.gold);
    hs.bytes(s.inventory, sizeof(s.inventory));
    hs.val(kv.second->remote);
    for (const auto& pk : kv.second->parked) {
      hs.val(pk.first);
      hs.bytes(pk.second.scene.data(), pk.second.scene.size());
      hs.val(pk.second.x);
      hs.val(pk.second.y);
    }
    for (int i = 0; i < 12 && s.team[i] != nullptr; i++) {
      hs.val(s.team[i]->characterId);
      hs.bytes(&s.team[i]->charEquip, sizeof(CharacterEquipment));
    }
  }
  if (!wasEntered) {
    leave();
  }
  return hs.h;
}

void SceneSim::drawLocal(uint32_t localPlayerId, int32_t cursorX, int32_t cursorY) {
  Runtime& rt = Runtime::get();
  PlayerContext* p = player(localPlayerId);
  enter();
  rt.activate(p != nullptr ? p : neutral_.get());
  int32_t sceneRng = RngSeed;
  RngSeed = rt.visualRng;
  rt.drawing = true;

  CoreGameClass* h = rt.host;
  GameWindowRightSide->PrepareRenderArrays();
  GameWindowLeftSidebar->PrepareRenderArrays();
  if (p != nullptr) {
    for (int32_t wi = 9; wi > -1; wi--) {
      intptr_t addr = h->initializedGW0s[wi].windowAddress;
      if (addr != -1 && h->gameWindowsArray[addr] != nullptr) {
        h->gameWindowsArray[addr]->primarySwitchSingleParam(0x7d3b, 0, 0);
      }
    }
  }
  else {
    scene_->primarySwitchSingleParam(0x7d3b, 0, 0);
  }
  GameWindowLeftSidebar->RenderClippedSprite(cursorX, cursorY, h->cursorSprite, DrawLayer::Layer0xFFFD);
  GameWindowRightSide->RenderClippedSprite(cursorX - 145, cursorY, h->cursorSprite, DrawLayer::Layer0xFFFD);
  GameWindowRightSide->RenderWithDirectDrawSurface();
  GameWindowLeftSidebar->RenderWithDirectDrawSurface();

  rt.drawing = false;
  rt.visualRng = RngSeed;
  RngSeed = sceneRng;
  rt.activate(nullptr);
  leave();
}

void SceneSim::updateLocalMusic(uint32_t localPlayerId) {
  Runtime& rt = Runtime::get();
  PlayerContext* p = player(localPlayerId);
  if (p == nullptr) {
    return;
  }
  enter();
  rt.activate(p);
  CoreGameClass* h = rt.host;
  float t = h->float_600000 - (Fixed1000 / (float)TimeResolution_45or15);
  h->float_600000 = t;
  if (t <= Fixed0) {
    int32_t idx = h->currentMusicIndex;
    if (idx == 0) {
      PtrMusicObject->ReleaseMusicBuffer();
      h->float_600000 = 600000.0f;
    }
    else {
      PtrMusicObject->LoadAndPlayNewTrack(idx + 1);
      int32_t samples = PtrMusicObject->CalculateTotalSamples(idx + 1);
      h->float_600000 = (float)(samples + 0x14) * Fixed1000;
    }
  }
  rt.activate(nullptr);
  leave();
}

void setDefaultCursorSprite(ImageVectorWithHeader* sprite) { g_defaultCursorSprite = sprite; }

} // namespace mp
