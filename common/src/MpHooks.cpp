// Hooks the patched engine files call (see common/engine_patches.json), engine set-up, and helpers that
// turn saved games into player snapshots.
#include <algorithm>
#include <cctype>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <functional>
#include <new>
#include <string>
#include <unistd.h>
#include <SDL3/SDL.h>
#include "MpEngineHeaders.hpp"
#include "PlayerSnapshot.hpp"
#include "mp/MpRuntime.hpp"
#include "mp_fingerprint.h"

// src/main.cpp is not part of the multiplayer builds; win2sdl reads this flag when it creates the window.
bool ARGV_PLAY_IN_FULLSCREEN = false;

void ResetRngAndAsyncKeys_SinglePlayer();

namespace mp {
void setDefaultCursorSprite(ImageVectorWithHeader* sprite);
}

using mp::ContextScope;
using mp::ExitKind;
using mp::PlayerContext;
using mp::Runtime;
using mp::SceneSim;

// ---------------------------------------------------------------------------------------------------------
// Zero-filled heap
// ---------------------------------------------------------------------------------------------------------
// The decompiled code sometimes reads members it never wrote. On the heap that would read leftovers of
// earlier allocations, which differ between machines; zero-filling every allocation makes such reads agree.

void* operator new(size_t size) {
  void* p = calloc(1, size == 0 ? 1 : size);
  if (p == nullptr) {
    throw std::bad_alloc();
  }
  return p;
}
void* operator new[](size_t size) { return operator new(size); }
void* operator new(size_t size, const std::nothrow_t&) noexcept { return calloc(1, size == 0 ? 1 : size); }
void* operator new[](size_t size, const std::nothrow_t&) noexcept { return calloc(1, size == 0 ? 1 : size); }
void operator delete(void* p) noexcept { free(p); }
void operator delete[](void* p) noexcept { free(p); }
void operator delete(void* p, size_t) noexcept { free(p); }
void operator delete[](void* p, size_t) noexcept { free(p); }

// ---------------------------------------------------------------------------------------------------------
// Limbo: where units go when the engine asks for another scene
// ---------------------------------------------------------------------------------------------------------
// Gates (0x7d04 of SceneClassGate/Gate0) and the "group" script command look the target scene up with
// 0x7d08 and move units into it. In multiplayer the server decides where a party goes, so 0x7d08 returns
// this stand-in. Units handed to it (0x7d27) mark their owner as leaving; SceneSim::step removes the
// whole party at the end of the tick and reports the transfer.

namespace {

bool isPlayer(PlayerContext* c) { return c != nullptr && c->id != 0; }

class LimboScene : public SceneHandler {
public:
  std::string target;

  void primarySwitchSingleParam(int32_t code, intptr_t p1, intptr_t p2) override {
    (void)p2;
    Runtime& rt = Runtime::get();
    if (code == 0x7d27 && p1 != 0 && rt.scene != nullptr) {
      rt.scene->addLimbo((GameWindowBase*)p1, target);
    }
    // The gate's (or the "group" script's) "activate the new scene": the view follows the unit.
    if (code == 0x7d07 && rt.scene != nullptr && isPlayer(rt.current) && !rt.current->remote) {
      rt.scene->requestViewSwitch(rt.current, target);
    }
  }
};

LimboScene* limbo() {
  static LimboScene* scene = new LimboScene();
  return scene;
}

} // namespace

// ---------------------------------------------------------------------------------------------------------
// Wrappers around the renamed originals
// ---------------------------------------------------------------------------------------------------------

void SceneClassUser::primarySwitchSingleParam(int32_t code, intptr_t p2, intptr_t p3) {
  Runtime& rt = Runtime::get();
  if (!rt.active || rt.drawing || rt.scene == nullptr) {
    mpInnerSwitch(code, p2, p3);
    return;
  }
  PlayerContext* owner = rt.scene->ownerOf(this);
  // A player can only select (and so command) its own units.
  if (code == 0x7d1a && isPlayer(rt.current) && owner != nullptr && owner != rt.current) {
    return;
  }
  if (mainSceneHandler == mp::parkingScene()) {
    // A party member waiting in another scene. Selecting it (sidebar portrait, keys 1-5) moves the
    // player's view there, as in single-player; nothing else reaches it.
    if (code == 0x7d07 && owner != nullptr && owner == rt.current) {
      ActiveCharacter* me = nullptr;
      for (int i = 0; i < 12 && TeamCharacterList[i] != nullptr; i++) {
        if (TeamCharacterList[i]->sceneClassUser == this) {
          me = TeamCharacterList[i];
        }
      }
      if (me != nullptr) {
        auto it = owner->parked.find(me->characterId);
        if (it != owner->parked.end()) {
          rt.scene->requestViewSwitch(owner, it->second.scene);
        }
      }
      return;
    }
    if (code == 0x7d12) {
      mainSceneHandler = nullptr; // "take off the map": it is on no map
      return;
    }
    if (code != 0x7d13 && code != 0x7d3d) {
      return;
    }
  }
  if (owner == nullptr || owner == rt.current) {
    mpInnerSwitch(code, p2, p3);
    return;
  }
  ContextScope scope(owner);
  mpInnerSwitch(code, p2, p3);
}

void CoreGameClass::primarySwitchSingleParam(int32_t code, intptr_t p2, intptr_t p3) {
  Runtime& rt = Runtime::get();
  if (!rt.active) {
    mpInnerSwitch(code, p2, p3);
    return;
  }
  SceneSim* scene = rt.scene;
  switch (code) {
  case 0x7d08: {
    // Find or create a scene by name: the server decides (see LimboScene).
    LimboScene* l = limbo();
    l->target = (const char*)p2;
    if (p3 != 0) {
      *(SceneHandler**)p3 = l;
    }
    return;
  }

  case 0x7d0c:
    // Closing a scene (CloseSceneIfEmpty) is the server's decision.
    if (scene != nullptr && scene->isScene((GameWindowBase*)p2)) {
      return;
    }
    if ((GameWindowBase*)p2 == (GameWindowBase*)limbo()) {
      return;
    }
    break;

  case 0x7d18: {
    // Open a dialogue: for the owner of the unit it is about, else for the player in whose context this
    // runs, else for the first player in the scene (a neutral unit's death script, a trigger rectangle).
    if (scene == nullptr) {
      return;
    }
    PlayerContext* target = nullptr;
    if (p3 != 0) {
      target = scene->ownerOf((GameWindowBase*)p3);
    }
    if (target == nullptr && isPlayer(rt.current)) {
      target = rt.current;
    }
    if (target == nullptr) {
      // The first player looking at this scene.
      for (uint32_t id : scene->playerIds()) {
        if (scene->isViewing(id)) {
          target = scene->player(id);
          break;
        }
      }
    }
    if (target == nullptr || target->remote) {
      return; // nobody looks at this scene, or the unit's player looks elsewhere: no dialogue
    }
    ContextScope s(target);
    mpInnerSwitch(code, p2, p3);
    return;
  }

  case 0x7d39: {
    // Game over: the wiped-out party's player sees the window.
    if (scene == nullptr) {
      return;
    }
    PlayerContext* target = isPlayer(rt.current) ? rt.current : nullptr;
    if (target == nullptr || target->remote) {
      return; // a presence's last member fell: the player's view (and party) goes on elsewhere
    }
    target->gameOverShown = true;
    mpInnerSwitch(code, p2, p3);
    return;
  }

  case 0x7d1d:
    // 0: "Exit" in the menu or the game-over window confirmed: the player leaves the scene at the end
    // of this tick and the server disconnects or revives it. Other values are a script starting one of
    // the ending movies, which would end the session in single-player; the shared world goes on.
    if (p2 == 0 && isPlayer(rt.current)) {
      rt.current->exit.kind = rt.current->gameOverShown ? ExitKind::Respawn : ExitKind::Quit;
    }
    return;

  case 0x7d0a:
    // Window sounds only for the local player.
    if (rt.isServer || rt.replaying || rt.current == nullptr || !rt.current->isLocal) {
      return;
    }
    break;

  case 0x7d25:
    ResetRngAndAsyncKeys();
    return;

  default:
    break;
  }
  mpInnerSwitch(code, p2, p3);
}

// The engine reseeds its RNG from the clock here; in multiplayer that would split the machines apart.
void ResetRngAndAsyncKeys() {
  if (!Runtime::get().active) {
    ResetRngAndAsyncKeys_SinglePlayer();
    return;
  }
  memset(InputStates128, 0, sizeof(InputStates128));
}

bool MpHook_CoreGameCtorStop(CoreGameClass*) { return Runtime::get().active; }

// Every sound effect goes through SfxObject::RunPlay. None while a scene is replayed to catch up (or on
// the server); they would all start at once and the last one would play.
static uint64_t g_mutedSounds = 0;
bool MpHook_SfxAllowed() {
  Runtime& rt = Runtime::get();
  if (!rt.active) {
    return true;
  }
  if (rt.isServer || rt.replaying) {
    g_mutedSounds++;
    return false;
  }
  if (getenv("MP_DEBUG_SFX") && rt.scene != nullptr) {
    fprintf(stderr, "[sfx] scene %s tick %u ctx %s\n", rt.scene->name().c_str(), rt.scene->tick(), rt.current ? rt.current->name.c_str() : "-");
  }
  return true;
}

namespace mp {
uint64_t mutedSoundCount() { return g_mutedSounds; }
}

// A sound at an object's position (SceneHandler 0x7d0a) plays when the object is near the camera and is
// panned by its distance. The camera that is loaded belongs to whatever context runs: a monster's own
// update, and an item it drops, run in the scene's neutral context, whose camera stays where the scene
// started. Measure from the local player's view instead. Only reads the camera, so the simulation is the
// same on every machine. false: the local player does not look at this scene, nothing to hear.
bool MpHook_SoundCamera(SceneHandler* handler, int32_t* camX, int32_t* camY) {
  Runtime& rt = Runtime::get();
  if (!rt.active || rt.isServer || rt.scene == nullptr || rt.scene->handler() != handler) {
    return true;
  }
  for (uint32_t id : rt.scene->playerIds()) {
    PlayerContext* p = rt.scene->player(id);
    if (p != nullptr && p->isLocal) {
      return rt.scene->isViewing(id) && rt.scene->playerCamera(id, *camX, *camY);
    }
  }
  return false;
}

bool MpHook_PauseAllowed() { return !Runtime::get().active; }

// Saving from the in-game menu stores the server-side profile instead (see server/). The save window runs
// on every machine in the scene; only the server acts on it.
static std::function<void(uint32_t)>* g_saveHandler = nullptr;

bool MpHook_SaveGame(GameState*) {
  Runtime& rt = Runtime::get();
  if (!rt.active) {
    return false;
  }
  if (rt.isServer && g_saveHandler != nullptr && isPlayer(rt.current)) {
    (*g_saveHandler)(rt.current->id);
  }
  return true;
}

// The save window's slot list: in multiplayer seven empty slots instead of the machine's hazard.sav.
bool MpHook_SaveSlotsInMemory(GameState* slots) {
  if (!Runtime::get().active) {
    return false;
  }
  memset(slots, 0, sizeof(GameState) * 7);
  for (int i = 0; i < 7; i++) {
    snprintf(slots[i].description, sizeof(slots[i].description), "%s", s_EMPTY);
  }
  return true;
}

namespace mp {
extern std::vector<std::pair<std::string, std::string>> loadScreenSlotsForHook();
}

// The load screen's seven slots: in multiplayer the account's teams on the server instead of hazard.sav.
bool MpHook_LoadSlotsFromServer(GameState* slots) {
  if (!Runtime::get().active) {
    return false;
  }
  std::vector<std::pair<std::string, std::string>> list = mp::loadScreenSlotsForHook();
  memset(slots, 0, sizeof(GameState) * 7);
  for (int i = 0; i < 7; i++) {
    GameState& g = slots[i];
    if (i < (int)list.size() && !list[i].second.empty()) {
      snprintf(g.description, sizeof(g.description), "%s", list[i].first.c_str());
      snprintf(g.sceneLocationName, sizeof(g.sceneLocationName), "%s", list[i].second.c_str());
      // The screen only lets a slot be picked if its checksum (as SaveGameToFile computes it) matches.
      uint32_t checksum = 0;
      const byte* b = (const byte*)&g;
      for (uint32_t k = 0; k < 45136; k++) {
        checksum = (b[k] + checksum) & 0x3ff;
      }
      g.gameFlags[0x7ff] = (int32_t)checksum;
    }
    else {
      snprintf(g.description, sizeof(g.description), "%s", s_EMPTY);
    }
  }
  return true;
}

namespace mp {

void setSaveRequestHandler(std::function<void(uint32_t)> handler) {
  static std::function<void(uint32_t)> stored;
  stored = std::move(handler);
  g_saveHandler = &stored;
}

// ---------------------------------------------------------------------------------------------------------
// Engine set-up
// ---------------------------------------------------------------------------------------------------------

uint64_t engineFingerprint() { return HZ_ENGINE_FINGERPRINT; }

int32_t* worldFlags() { return GameFlags; }

void resetWorldFlags() {
  for (int i = 0; i < 2048; i++) {
    GameFlags[i] = 0;
  }
  GameFlags[0] = 1;
}

std::string startSceneName() { return std::string(CurrentSceneName); }

// scene.txt as text, and the scene names it defines.
static const std::string& sceneTxt() {
  static std::string text;
  static bool loaded = false;
  if (!loaded) {
    loaded = true;
    UnpackedFileBase* f = UnpackedFileBase::LoadFileFromArchive(s_scene_txt, 0x20000);
    if (f != nullptr) {
      char buf[4096];
      int32_t n;
      while ((n = f->readFile(buf, sizeof(buf))) > 0) {
        text.append(buf, (size_t)n);
        if (n < (int32_t)sizeof(buf)) {
          break;
        }
      }
      delete f;
    }
  }
  return text;
}

// Splits scene.txt into (scene name, lines of that scene).
static std::vector<std::pair<std::string, std::vector<std::string>>> sceneSections() {
  std::vector<std::pair<std::string, std::vector<std::string>>> out;
  const std::string& text = sceneTxt();
  size_t pos = 0;
  while (pos < text.size()) {
    size_t eol = text.find('\n', pos);
    if (eol == std::string::npos) {
      eol = text.size();
    }
    std::string line = text.substr(pos, eol - pos);
    pos = eol + 1;
    while (!line.empty() && (line.back() == '\r' || isspace((unsigned char)line.back()))) {
      line.pop_back();
    }
    size_t b = 0;
    while (b < line.size() && isspace((unsigned char)line[b])) {
      b++;
    }
    line = line.substr(b);
    if (line.empty()) {
      continue;
    }
    if (line[0] == '#') {
      size_t e = 1;
      while (e < line.size() && !isspace((unsigned char)line[e])) {
        e++;
      }
      out.emplace_back(line.substr(1, e - 1), std::vector<std::string>());
    }
    else if (!out.empty()) {
      out.back().second.push_back(line);
    }
  }
  return out;
}

bool sceneExists(const std::string& name) {
  static std::vector<std::string> names;
  static bool loaded = false;
  if (!loaded) {
    loaded = true;
    for (const auto& sec : sceneSections()) {
      names.push_back(sec.first);
    }
  }
  return std::find(names.begin(), names.end(), name) != names.end();
}

std::vector<GateInfo> sceneGates(const std::string& name) {
  std::vector<GateInfo> out;
  for (const auto& sec : sceneSections()) {
    if (sec.first != name) {
      continue;
    }
    int depth = 0;
    for (const std::string& line : sec.second) {
      char cmd[32] = {0};
      char target[64] = {0};
      GateInfo g;
      if (sscanf(line.c_str(), "%31s", cmd) != 1) {
        continue;
      }
      if (strcmp(cmd, "if") == 0) {
        depth++;
      }
      else if (strcmp(cmd, "endif") == 0) {
        depth--;
      }
      else if (strcmp(cmd, "gate") == 0 && depth == 0 &&
               sscanf(line.c_str(), "%31s %d %d %d %d %63s %d %d", cmd, &g.x1, &g.y1, &g.x2, &g.y2, target, &g.targetX, &g.targetY) == 8) {
        g.target = target;
        out.push_back(g);
      }
    }
  }
  return out;
}

// The scene a new party starts in: the first scene (in scene.txt order) that creates a selectable party
// member. In Hazard: Revenge the very first scene is the intro cutscene, whose hero cannot be selected;
// the playable party is created afterwards (rick and armi in "rick-h"). The intro is a one-time
// cutscene guarded by world flags, which cannot work in a shared world, so multiplayer starts after it.
std::string newGameSceneName() {
  for (const auto& sec : sceneSections()) {
    for (const std::string& line : sec.second) {
      char cmd[32] = {0};
      char act[64] = {0};
      int x = 0, y = 0;
      unsigned flags = 0;
      if (sscanf(line.c_str(), "%31s %63s %d %d %x", cmd, act, &x, &y, &flags) != 5 || strcmp(cmd, "user") != 0) {
        continue;
      }
      bool partyMember = false;
      for (int i = 0; i < 10; i++) {
        if (CharacterNames[i] != nullptr && strcmp(CharacterNames[i], act) == 0) {
          partyMember = true;
        }
      }
      if (partyMember && (flags & 0x80) != 0 && (flags & 0x3) == 0x2) {
        return sec.first;
      }
    }
  }
  return startSceneName();
}

bool initEngine(const EngineOptions& opt, std::string& error) {
  Runtime& rt = Runtime::get();
  if (!opt.dataDir.empty() && chdir(opt.dataDir.c_str()) != 0) {
    error = "cannot enter data directory " + opt.dataDir;
    return false;
  }
  for (const char* f : {"hazard.pak", "visual.pak", "music.pak"}) {
    FILE* t = fopen(f, "rb");
    if (t == nullptr) {
      error = std::string("missing ") + f + " in the data directory";
      return false;
    }
    fclose(t);
  }
  if (opt.headless) {
    SDL_SetHint(SDL_HINT_VIDEO_DRIVER, "dummy");
    SDL_SetHint(SDL_HINT_AUDIO_DRIVER, "dummy");
  }
  ARGV_PLAY_IN_FULLSCREEN = opt.fullscreen;

  ProcessPakFile(s_visual_pak);
  ProcessPakFile(s_hazard_pak);
  ProcessPakFile(s_music_pak);
  ProcessPakFile(s_hpatch_001);
  ProcessPakFile(s_hpatch_002);

  GameFullscreenWindow = CreateWindowExA(0, s_PumpkinSoft, "Hazard: Revenge - Multiplayer", 0x80880000, 0, 0,
                                         GetSystemMetrics(0), GetSystemMetrics(1), nullptr, nullptr, nullptr, nullptr);
  if (GameFullscreenWindow == nullptr) {
    error = "cannot create the game window";
    return false;
  }
  ValidateDirectXInstallation();
  InitializeSfxObject();
  InitializeMusicObject();
  FlagRelatedToLoadingSfx = 1;
  TimeResolution_45or15 = (int32_t)hznet::kDefaultTickRate;

  if (opt.loadSounds) {
    UnpackedFileBase* sfxTxt = UnpackedFileBase::LoadFileFromArchive(s_sfx_txt, 0x20000);
    int32_t sfxId;
    int32_t sfxIndex;
    char sfxName[20];
    while (ReadInterpolatableString(sfxTxt, s__d__s__d, &sfxId, sfxName, &sfxIndex), 0 < sfxId) {
      ListOfSfxBuffers[sfxId] = RunMenuSound(sfxName, sfxIndex);
    }
    UnpackedFileBase::CloseUnpackedFile(sfxTxt);
  }

  rt.active = true;
  rt.host = new CoreGameClass(nullptr);
  CurrentRunTickClass = rt.host;
  setDefaultCursorSprite(rt.host->cursorSprite);
  // The host was built with an empty player state; give it the neutral one of no scene for now.
  return true;
}

// ---------------------------------------------------------------------------------------------------------
// Snapshots
// ---------------------------------------------------------------------------------------------------------

// The character catalogue of the new-team screen. Ids are the engine's character ids (CharacterNames).
static const char* const kCharacterNames[10] = {"Rick", "Armi", "Balon", "Meil", "Enlike", "Aris", "Shasha", "Doviche", "Varcu", "Snaik"};
static const char* const kCharacterClasses[10] = {"Warrior/Summoner", "Witch", "Warrior", "Warrior", "Thief", "Witch", "Witch", "Warrior", "Warrior", "Warrior/Summoner"};

const char* characterDisplayName(int id) { return id >= 0 && id < 10 ? kCharacterNames[id] : "?"; }
const char* characterClassName(int id) { return id >= 0 && id < 10 ? kCharacterClasses[id] : "?"; }

// Starting equipment of new multiplayer teams where it differs from the game's
// (CreateCharacterAndInitialiseEquipment): weapon item, special item (ActiveSlots[0]; -1 keeps the
// game's), and no armour for anybody. Rick, Armi and Balon keep theirs.
struct StartingGear {
  int32_t weapon;
  int32_t special;
};
static const StartingGear kStartingGear[10] = {
    {-1, -1},  // Rick: Father's Sword #44, special #244 (as in the game)
    {-1, -1},  // Armi: Staff of Sky #82, special #223
    {-1, -1},  // Balon: #54, special #250
    {44, -1},  // Meil: Father's Sword (game: #45), special #247
    {34, -1},  // Enlike: Sword of Sky (game: #36)
    {87, -1},  // Aris: Lion's Staff (game: #88), special #208
    {82, -1},  // Shasha: Staff of Sky (game: #83), special #223
    {76, 247}, // Doviche: Lion's Axe (game: #77), level-1 special #247 (game: #248), no armour (game: #127)
    {98, 253}, // Varcu: Gauntlet of God (game: #100), level-1 special #253 (game: #254), no armour (#118)
    {44, 241}, // Snaik: Father's Sword (game: #53), Fire Ball #241 (game: #242), no armour (#121)
};

// Equipment slots as CharacterEquipment lays them out (the second argument of SceneClassUser 0x7d2b).
static const int32_t kSlotWeapon = 0;
static const int32_t kSlotArmor = 1;
static const int32_t kSlotSpecial = 40;

// True if character `id` may wear every item it has equipped (ItemFlag::NOT_EQUIPPABLE_SHIFT bits). The
// starting gear is put into the slots directly, past the equip windows' check, so check it here.
static bool gearAllowed(ActiveCharacter* c, int32_t id) {
  const InventoryItemStruct* slots = (const InventoryItemStruct*)&c->charEquip.equipmentWeapon;
  for (int32_t slot : {kSlotWeapon, kSlotArmor, kSlotSpecial}) {
    const InventoryItemStruct& it = slots[slot];
    if (it.quantity > 0 && ((ItemStruct12k->itemArray[it.typeId].equipFlags >> (ItemFlag::NOT_EQUIPPABLE_SHIFT + id)) & 1) != 0) {
      fprintf(stderr, "[mp] starting gear: %s cannot wear item #%d (slot %d)\n", characterDisplayName(id), it.typeId, slot);
      return false;
    }
  }
  return true;
}

static void applyStartingGear(SceneClassUser* u, ActiveCharacter* c, int32_t id) {
  InventoryItemStruct* slots = (InventoryItemStruct*)&c->charEquip.equipmentWeapon;
  memset(&slots[kSlotArmor], 0, sizeof(InventoryItemStruct)); // nobody starts with an armour
  const StartingGear& g = kStartingGear[id];
  if (g.weapon > 0) {
    memset(&slots[kSlotWeapon], 0, sizeof(InventoryItemStruct));
    u->primarySwitchSingleParam(0x7d2b, g.weapon, kSlotWeapon);
  }
  if (g.special > 0) {
    memset(&slots[kSlotSpecial], 0, sizeof(InventoryItemStruct));
    u->primarySwitchSingleParam(0x7d2b, g.special, kSlotSpecial);
  }
}

// default.txt gives every character the stats it has when it joins the story (Meil at level 3, Snaik at
// level 30, ...). Undo the level-ups (SceneClassUser 0x7d13 of ProcessSceneClassUser: +growth*20/100 to
// power, to-hit, guard and speed, +8% max HP/MP, next outfit and +20 sight at levels 20 and 40) to get the
// same character at level 1.
static NumericalCharacterStats levelOneStats(const NumericalCharacterStats& story) {
  NumericalCharacterStats s = story;
  for (int32_t lv = s.Level; lv > 1; lv--) {
    if (lv == 20 || lv == 40) {
      s.SpriteOutfitLevel = s.SpriteOutfitLevel > 0 ? s.SpriteOutfitLevel - 1 : 0;
      s.Eye -= 20;
    }
    s.Power -= (s.PowerGrowth * 20) / 100;
    s.ToHit -= (s.ToHitGrowth * 20) / 100;
    s.Guard -= (s.GuardGrowth * 20) / 100;
    s.Speed -= (s.SpeedGrowth * 20) / 100;
    s.MaxHp = (s.MaxHp * 100 + 107) / 108;
    s.MaxMp = (s.MaxMp * 100 + 107) / 108;
  }
  s.Power = s.Power < 1 ? 1 : s.Power;
  s.ToHit = s.ToHit < 1 ? 1 : s.ToHit;
  s.Guard = s.Guard < 1 ? 1 : s.Guard;
  s.Speed = s.Speed < 1 ? 1 : s.Speed;
  s.MaxHp = s.MaxHp < 1 ? 1 : s.MaxHp;
  s.Eye = s.Eye < 10 ? 10 : s.Eye;
  s.CurrentHp = s.MaxHp;
  s.CurrentMp = s.MaxMp;
  s.Experience = 0;
  s.Level = 1;
  return s;
}

bool buildStarterKit(StarterKit& kit) {
  Runtime& rt = Runtime::get();
  kit = StarterKit();
  kit.scene = newGameSceneName();
  std::vector<int32_t> flags(GameFlags, GameFlags + 2048);
  // A probe of the start scene on a fresh world, keeping the party its scene.txt creates (for the start
  // position; it also loads default.txt).
  resetWorldFlags();
  SceneSim* probe = new SceneSim(0, kit.scene, 1, true);
  probe->enter();
  rt.activate(probe->neutral());
  bool havePos = false;
  if (TeamCharacterList[0] != nullptr) {
    SceneClassUser* u = dynamic_cast<SceneClassUser*>(TeamCharacterList[0]->sceneClassUser);
    if (u != nullptr) {
      kit.x = u->floatMultiplier1_pos1;
      kit.y = u->floatMultiplier2_pos2;
      havePos = true;
    }
  }
  for (ActiveCharacter** list : {TeamCharacterList, BenchedCharacterList}) {
    int guard = 0;
    while (list[0] != nullptr && guard++ < 16) {
      GameWindowBase* unit = list[0]->sceneClassUser;
      unit->primarySwitchSingleParam(0x7d12, 0, 0);
      delete unit;
    }
  }

  // Gold and items of a new game (CoreGameClass constructor, new-game branch).
  memset(ItemInventory, 0, sizeof(InventoryItemStruct) * 32);
  GoldAmount = 500;
  SceneHandler* sh = probe->handler();
  for (int i = 0; i < 2; i++) {
    sh->primarySwitchSingleParam(0x7d2b, 7, 0);
  }
  for (int i = 0; i < 5; i++) {
    sh->primarySwitchSingleParam(0x7d2b, 11, 0);
  }
  sh->primarySwitchSingleParam(0x7d2b, 0x11, 0);
  ItemInventory[19].typeId = 15;
  ItemInventory[19].quantity = 1;
  ItemInventory[19].equipFlags = ItemStruct12k->itemArray[15].equipFlags;
  ItemInventory[19].actOffset = ItemStruct12k->itemArray[15].actOffset;
  PlayerSnapshot base;
  base.gold = GoldAmount;
  memcpy(base.inventory, ItemInventory, sizeof(base.inventory));
  kit.baseSnapshot = base.encode();

  // Every character at level 1 with the equipment it starts with (CreateCharacterAndInitialiseEquipment).
  bool gearOk = true;
  for (int32_t id = 0; id < 10; id++) {
    int32_t flags = ((id + 1) << 12) | 0x996; // a party member's flags, as in every save game
    SceneClassUser* u = new SceneClassUser(kit.x, kit.y, CharacterNames[id], flags, 0, 0);
    ActiveCharacter* ac = nullptr;
    for (int i = 0; i < 12 && TeamCharacterList[i] != nullptr; i++) {
      if (TeamCharacterList[i]->sceneClassUser == u) {
        ac = TeamCharacterList[i];
      }
    }
    CharacterDetails cd;
    memset(&cd, 0, sizeof(cd));
    cd.partyFlag = id + 1;
    cd.largeNumber = flags;
    cd.stats = levelOneStats(ListOfDefaultCharacterStats[id].Stats);
    if (ac != nullptr) {
      applyStartingGear(u, ac, id);
      gearOk = gearAllowed(ac, id) && gearOk;
      memcpy(&cd.equipment, &ac->charEquip, sizeof(CharacterEquipment));
    }
    const uint8_t* raw = (const uint8_t*)&cd;
    kit.characters.emplace_back(raw, raw + sizeof(cd));
    u->primarySwitchSingleParam(0x7d12, 0, 0);
    delete u;
  }
  memset(ItemInventory, 0, sizeof(InventoryItemStruct) * 32);
  rt.activate(nullptr);
  probe->leave();
  delete probe;

  kit.worldFlags.assign(GameFlags, GameFlags + 2048);
  memcpy(GameFlags, flags.data(), sizeof(int32_t) * 2048);
  return havePos && gearOk && kit.characters.size() == 10;
}

std::vector<uint8_t> makeTeamSnapshot(const StarterKit& kit, const std::vector<uint8_t>& characterIds) {
  PlayerSnapshot snap;
  if (!PlayerSnapshot::decode(kit.baseSnapshot, snap)) {
    return {};
  }
  for (uint8_t id : characterIds) {
    if (id >= kit.characters.size() || kit.characters[id].size() != sizeof(CharacterDetails)) {
      return {};
    }
    PlayerSnapshot::Character c;
    memcpy(&c.d, kit.characters[id].data(), sizeof(CharacterDetails));
    snap.characters.push_back(c);
  }
  return snap.encode();
}

std::vector<uint8_t> mergeSnapshot(const std::vector<uint8_t>& base, const std::vector<uint8_t>& partial) {
  PlayerSnapshot b, part;
  if (!PlayerSnapshot::decode(base, b) || !PlayerSnapshot::decode(partial, part)) {
    return base;
  }
  for (const PlayerSnapshot::Character& r : part.characters) {
    bool found = false;
    for (PlayerSnapshot::Character& c : b.characters) {
      if (c.characterId() == r.characterId()) {
        c = r;
        found = true;
      }
    }
    if (!found && b.characters.size() < 10) {
      b.characters.push_back(r);
    }
  }
  return b.encode();
}

std::map<std::string, std::vector<uint8_t>> membersElsewhere(const std::vector<uint8_t>& snapshot, const std::string& viewScene) {
  std::map<std::string, std::vector<uint8_t>> out;
  PlayerSnapshot snap;
  if (!PlayerSnapshot::decode(snapshot, snap)) {
    return out;
  }
  std::map<std::string, PlayerSnapshot> byScene;
  for (const PlayerSnapshot::Character& c : snap.characters) {
    std::string where = c.sceneName();
    if (c.d.partyFlag < 11 && !where.empty() && where != viewScene && sceneExists(where)) {
      byScene[where].characters.push_back(c);
    }
  }
  for (auto& kv : byScene) {
    out[kv.first] = kv.second.encode();
  }
  return out;
}

std::vector<std::pair<uint8_t, uint16_t>> snapshotParty(const std::vector<uint8_t>& bytes) {
  std::vector<std::pair<uint8_t, uint16_t>> out;
  PlayerSnapshot snap;
  if (!PlayerSnapshot::decode(bytes, snap)) {
    return out;
  }
  for (const auto& c : snap.characters) {
    out.emplace_back((uint8_t)c.characterId(), (uint16_t)c.d.stats.Level);
  }
  return out;
}

std::string describeSnapshot(const std::vector<uint8_t>& bytes) {
  PlayerSnapshot snap;
  if (!PlayerSnapshot::decode(bytes, snap)) {
    return "(bad snapshot)";
  }
  std::string out;
  char buf[256];
  snprintf(buf, sizeof(buf), "gold %u\n", snap.gold);
  out += buf;
  for (const auto& c : snap.characters) {
    const NumericalCharacterStats& t = c.d.stats;
    std::string where = c.sceneName().empty() ? "" : "  waits in " + c.sceneName() + " (" + std::to_string(c.x) + "," + std::to_string(c.y) + ")";
    const InventoryItemStruct* eq = (const InventoryItemStruct*)&c.d.equipment.equipmentWeapon;
    char gear[96];
    snprintf(gear, sizeof(gear), " armour %d special %d", eq[kSlotArmor].quantity > 0 ? eq[kSlotArmor].typeId : 0,
             eq[kSlotSpecial].quantity > 0 ? eq[kSlotSpecial].typeId : 0);
    where = gear + where;
    snprintf(buf, sizeof(buf), "%-8s lv %d exp %d  hp %d/%d mp %d/%d  pow %d hit %d grd %d spd %d  eye %d barrage %d outfit %d  weapon item %d%s\n",
             characterDisplayName(c.characterId()), t.Level, t.Experience, t.CurrentHp, t.MaxHp, t.CurrentMp, t.MaxMp, t.Power, t.ToHit, t.Guard, t.Speed, t.Eye, t.Barrage,
             t.SpriteOutfitLevel, c.d.equipment.equipmentWeapon.typeId, where.c_str());
    out += buf;
  }
  return out;
}

bool buildNewGameSnapshot(std::vector<uint8_t>& snapshot, std::string& scene, int32_t& x, int32_t& y, std::vector<int32_t>* worldAfter) {
  StarterKit kit;
  if (!buildStarterKit(kit)) {
    return false;
  }
  snapshot = makeTeamSnapshot(kit, {0, 1});
  scene = kit.scene;
  x = kit.x;
  y = kit.y;
  if (worldAfter != nullptr) {
    *worldAfter = kit.worldFlags;
  }
  return !snapshot.empty();
}

// Load screen slots (CoreLoadSavedGames) filled by the client from the server's team list.
static std::vector<std::pair<std::string, std::string>> g_loadSlots;

void setLoadScreenSlots(const std::vector<std::pair<std::string, std::string>>& slots) { g_loadSlots = slots; }

std::vector<std::pair<std::string, std::string>> loadScreenSlotsForHook() { return g_loadSlots; }

std::vector<uint8_t> reviveSnapshot(const std::vector<uint8_t>& bytes) {
  PlayerSnapshot snap;
  if (!PlayerSnapshot::decode(bytes, snap)) {
    return bytes;
  }
  int active = 0;
  for (PlayerSnapshot::Character& c : snap.characters) {
    if (c.d.partyFlag >= 11 && active < 5) {
      c.d.partyFlag -= 10; // back into the team
    }
    if (c.d.partyFlag < 11) {
      active++;
    }
    c.d.stats.CurrentHp = c.d.stats.MaxHp;
    c.d.stats.CurrentMp = c.d.stats.MaxMp;
    c.setScene(""); // everybody meets again at the respawn point
  }
  // Team members first, like a save game lists them.
  std::stable_sort(snap.characters.begin(), snap.characters.end(), [](const PlayerSnapshot::Character& a, const PlayerSnapshot::Character& b) {
    return (a.d.partyFlag < 11) > (b.d.partyFlag < 11);
  });
  return snap.encode();
}

bool readSaveSlot(const std::string& path, int slot, std::vector<uint8_t>& out, std::string& description) {
  FILE* f = fopen(path.c_str(), "rb");
  if (f == nullptr || slot < 0) {
    if (f != nullptr) {
      fclose(f);
    }
    return false;
  }
  out.assign(sizeof(GameState), 0);
  bool ok = fseek(f, (long)(slot * (long)sizeof(GameState)), SEEK_SET) == 0 && fread(out.data(), 1, out.size(), f) == out.size();
  fclose(f);
  if (!ok) {
    return false;
  }
  GameState* gs = (GameState*)out.data();
  gs->description[sizeof(gs->description) - 1] = '\0';
  description = gs->description;
  return gs->characterDetails[0].partyFlag != 0;
}

bool snapshotFromGameState(const std::vector<uint8_t>& bytes, std::vector<uint8_t>& snapshot, std::string& scene, int32_t& x, int32_t& y) {
  if (bytes.size() != sizeof(GameState)) {
    return false;
  }
  GameState gs;
  memcpy(&gs, bytes.data(), sizeof(GameState));
  PlayerSnapshot snap;
  snap.gold = gs.goldAmount;
  memcpy(snap.inventory, gs.inventoryItems, sizeof(snap.inventory));
  for (int i = 0; i < 10; i++) {
    int32_t flag = gs.characterDetails[i].partyFlag;
    if (flag == 0) {
      break;
    }
    if (!((flag >= 1 && flag <= 10) || (flag >= 11 && flag <= 20))) {
      return false;
    }
    PlayerSnapshot::Character c;
    c.d = gs.characterDetails[i];
    snap.characters.push_back(c);
  }
  if (snap.characters.empty()) {
    return false;
  }
  gs.sceneLocationName[sizeof(gs.sceneLocationName) - 1] = '\0';
  scene = gs.sceneLocationName;
  x = gs.coordX;
  y = gs.coordY;
  snapshot = snap.encode();
  return true;
}

// ---------------------------------------------------------------------------------------------------------
// Local input
// ---------------------------------------------------------------------------------------------------------

hznet::InputState sampleLocalInput() {
  hznet::InputState in;
  tagPOINT pt;
  GetCursorPos(&pt);
  in.cursorX = (int16_t)pt.x;
  in.cursorY = (int16_t)pt.y;
  in.mouse = (uint8_t)((GetAsyncKeyState(VK_LBUTTON) != 0 ? hznet::Mouse_Left : 0) | (GetAsyncKeyState(VK_RBUTTON) != 0 ? hznet::Mouse_Right : 0));
  for (uint32_t i = 0; i < 22; i++) {
    if (GetAsyncKeyState(InputCodes[i].virtualKey) != 0) {
      in.keys |= 1u << i;
    }
  }
  in.sanitize();
  return in;
}

} // namespace mp
