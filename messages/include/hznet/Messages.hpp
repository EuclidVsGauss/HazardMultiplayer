// Message contracts between the Hazard: Revenge multiplayer server and its clients.
//
// There are no client-to-client messages: everything goes through the server, which relays chat and
// orders all simulation input. See messages/PROTOCOL.md for the flows and the rules each side follows.
//
// Naming: C2S_* messages are sent by clients, S2C_* by the server. Commands (Cmd*) are not messages on
// their own; they travel inside the frames of S2C_SceneEnter and S2C_SceneFrames and are executed by every
// simulation of a scene (server and clients) at the start of the tick they belong to, in list order.
#ifndef HZNET_MESSAGES_HPP
#define HZNET_MESSAGES_HPP

#include <cstdint>
#include <string>
#include <vector>
#include "hznet/Codec.hpp"

namespace hznet {

// Bumped whenever a message layout or a simulation rule changes. Server and client must match exactly.
constexpr uint32_t kProtocolVersion = 3;
constexpr uint16_t kDefaultPort = 27960;

// Simulation ticks per second. The single-player game runs at TimeResolution 45 by default.
constexpr uint32_t kDefaultTickRate = 45;

// Clients report a StateHash after every tick divisible by this; the server keeps its own hashes of those ticks.
constexpr uint32_t kHashIntervalTicks = 45;

// Limits the server enforces on client input.
constexpr size_t kMaxNameBytes = 16;
constexpr size_t kMaxPasswordBytes = 64;
constexpr size_t kMaxChatBytes = 200;
constexpr size_t kMaxQueuedInputs = 64;

// Teams per account (the load screen has seven slots) and party size of a new team.
constexpr size_t kMaxTeams = 7;
constexpr size_t kNewTeamSize = 2;
constexpr uint8_t kCharacterCount = 10;

enum class MsgType : uint16_t {
  // client -> server
  C2S_Hello = 0x0101,
  C2S_Ping = 0x0102,
  C2S_Input = 0x0103,
  C2S_StateHash = 0x0104,
  C2S_Chat = 0x0105,
  C2S_SceneReady = 0x0106,
  C2S_Goodbye = 0x0107,
  C2S_RequestResync = 0x0108,
  C2S_NewTeam = 0x0109,
  C2S_LoadTeam = 0x010a,

  // server -> client
  S2C_Welcome = 0x0201,
  S2C_Reject = 0x0202,
  S2C_Pong = 0x0203,
  S2C_SceneEnter = 0x0204,
  S2C_SceneFrames = 0x0205,
  S2C_SceneLeave = 0x0206,
  S2C_Chat = 0x0207,
  S2C_Presence = 0x0208,
  S2C_Notice = 0x0209,
  S2C_Desync = 0x020a,
  S2C_Kick = 0x020b,
  S2C_TeamList = 0x020c,
};

// ---------------------------------------------------------------------------------------------------------
// Shared value types
// ---------------------------------------------------------------------------------------------------------

// Bit i of InputState::keys is key i of the engine's key table (InputCodes), in this order.
enum InputKeyBit : uint32_t {
  Key_Escape = 1u << 0,
  Key_1 = 1u << 1,
  Key_2 = 1u << 2,
  Key_3 = 1u << 3,
  Key_4 = 1u << 4,
  Key_5 = 1u << 5,
  Key_Space = 1u << 6,
  Key_W = 1u << 7,
  Key_I = 1u << 8,
  Key_C = 1u << 9,
  Key_P = 1u << 10,
  Key_F1 = 1u << 11,
  Key_F2 = 1u << 12,
  Key_F3 = 1u << 13,
  Key_F4 = 1u << 14,
  Key_M = 1u << 15,
  Key_Up = 1u << 16,
  Key_Left = 1u << 17,
  Key_Right = 1u << 18,
  Key_Down = 1u << 19,
  Key_F11 = 1u << 20,
  Key_Control = 1u << 21,
  Key_AllMask = (1u << 22) - 1,
};

enum MouseBit : uint8_t {
  Mouse_Left = 1,
  Mouse_Right = 2,
  Mouse_AllMask = 3,
};

// Raw input of one player for one tick: what GetTickCountsAndAsyncStates samples in single-player.
// Coordinates are game-screen pixels (0..639, 0..479).
struct InputState {
  int16_t cursorX = 0;
  int16_t cursorY = 0;
  uint8_t mouse = 0;
  uint32_t keys = 0;

  bool operator==(const InputState& o) const { return cursorX == o.cursorX && cursorY == o.cursorY && mouse == o.mouse && keys == o.keys; }
  bool operator!=(const InputState& o) const { return !(*this == o); }

  void write(Writer& w) const {
    w.i16(cursorX);
    w.i16(cursorY);
    w.u8(mouse);
    w.u32(keys);
  }
  void read(Reader& r) {
    cursorX = r.i16();
    cursorY = r.i16();
    mouse = r.u8();
    keys = r.u32();
  }
  // Server-side validation: clamps to the screen and drops unknown bits.
  void sanitize() {
    cursorX = cursorX < 0 ? 0 : (cursorX > 639 ? 639 : cursorX);
    cursorY = cursorY < 0 ? 0 : (cursorY > 479 ? 479 : cursorY);
    mouse &= Mouse_AllMask;
    keys &= Key_AllMask;
  }
};

// ---------------------------------------------------------------------------------------------------------
// Scene commands (inside frames)
// ---------------------------------------------------------------------------------------------------------

enum class CmdType : uint8_t {
  // A player's input for this tick. A player keeps its last input until a new one arrives.
  PlayerInput = 1,
  // A player's party appears in the scene: snapshot is a PlayerSnapshot (common/PlayerSnapshot.hpp),
  // placed at tile (x, y) like loading a saved game (members waiting elsewhere stay there).
  // With `presence` set, only the snapshot's characters come (or stay) in this scene, without the
  // player's windows or input: they are the player's members waiting here while it looks elsewhere.
  PlayerJoin = 2,
  // A player's party and windows are removed from the scene.
  PlayerLeave = 3,
  // A world flag (GameFlags) changed in another scene.
  SetWorldFlag = 4,
  // How the player's members in other scenes are doing (stats, alive or not, where): snapshot holds
  // their records. Updates what the player's sidebar and windows show for them.
  PartyUpdate = 5,
};

enum class LeaveReason : uint8_t {
  Disconnect = 1,
  Transfer = 2,  // walked through a gate; the server moves the party to another scene
  Respawn = 3,   // the party was wiped out; the server revives it elsewhere
  Kicked = 4,
  SceneReset = 5,
  ReturnToMenu = 6, // "Exit" in the game menu: the team is saved, the player is back at the main menu
};

struct Cmd {
  CmdType type = CmdType::PlayerInput;
  uint32_t playerId = 0;
  InputState input;                 // PlayerInput
  std::string name;                 // PlayerJoin
  int32_t x = 0, y = 0;             // PlayerJoin: tile coordinates
  std::vector<uint8_t> snapshot;    // PlayerJoin
  LeaveReason reason = LeaveReason::Disconnect; // PlayerLeave
  bool presence = false;            // PlayerJoin
  uint16_t flagIndex = 0;           // SetWorldFlag
  int32_t flagValue = 0;            // SetWorldFlag

  static Cmd makeInput(uint32_t player, const InputState& s) {
    Cmd c;
    c.type = CmdType::PlayerInput;
    c.playerId = player;
    c.input = s;
    return c;
  }
  static Cmd makeJoin(uint32_t player, const std::string& name, int32_t x, int32_t y, std::vector<uint8_t> snapshot) {
    Cmd c;
    c.type = CmdType::PlayerJoin;
    c.playerId = player;
    c.name = name;
    c.x = x;
    c.y = y;
    c.snapshot = std::move(snapshot);
    return c;
  }
  static Cmd makePresence(uint32_t player, const std::string& name, std::vector<uint8_t> snapshot) {
    Cmd c = makeJoin(player, name, 0, 0, std::move(snapshot));
    c.presence = true;
    return c;
  }
  static Cmd makePartyUpdate(uint32_t player, std::vector<uint8_t> snapshot) {
    Cmd c;
    c.type = CmdType::PartyUpdate;
    c.playerId = player;
    c.snapshot = std::move(snapshot);
    return c;
  }
  static Cmd makeLeave(uint32_t player, LeaveReason reason) {
    Cmd c;
    c.type = CmdType::PlayerLeave;
    c.playerId = player;
    c.reason = reason;
    return c;
  }
  static Cmd makeFlag(uint16_t index, int32_t value) {
    Cmd c;
    c.type = CmdType::SetWorldFlag;
    c.flagIndex = index;
    c.flagValue = value;
    return c;
  }

  void write(Writer& w) const {
    w.u8((uint8_t)type);
    switch (type) {
    case CmdType::PlayerInput:
      w.u32(playerId);
      input.write(w);
      break;
    case CmdType::PlayerJoin:
      w.u32(playerId);
      w.str(name);
      w.i32(x);
      w.i32(y);
      w.blob(snapshot);
      w.u8(presence ? 1 : 0);
      break;
    case CmdType::PartyUpdate:
      w.u32(playerId);
      w.blob(snapshot);
      break;
    case CmdType::PlayerLeave:
      w.u32(playerId);
      w.u8((uint8_t)reason);
      break;
    case CmdType::SetWorldFlag:
      w.u16(flagIndex);
      w.i32(flagValue);
      break;
    }
  }
  void read(Reader& r) {
    type = (CmdType)r.u8();
    switch (type) {
    case CmdType::PlayerInput:
      playerId = r.u32();
      input.read(r);
      break;
    case CmdType::PlayerJoin:
      playerId = r.u32();
      name = r.str();
      x = r.i32();
      y = r.i32();
      snapshot = r.blob(1u << 20);
      presence = r.u8() != 0;
      break;
    case CmdType::PartyUpdate:
      playerId = r.u32();
      snapshot = r.blob(1u << 20);
      break;
    case CmdType::PlayerLeave:
      playerId = r.u32();
      reason = (LeaveReason)r.u8();
      break;
    case CmdType::SetWorldFlag:
      flagIndex = r.u16();
      flagValue = r.i32();
      break;
    default:
      r.fail();
    }
  }
};

// The commands executed at the start of one tick.
struct Frame {
  uint32_t tick = 0;
  std::vector<Cmd> cmds;

  void write(Writer& w) const {
    w.u32(tick);
    w.u16((uint16_t)cmds.size());
    for (const Cmd& c : cmds) {
      c.write(w);
    }
  }
  void read(Reader& r) {
    tick = r.u32();
    uint16_t n = r.u16();
    cmds.clear();
    for (uint16_t i = 0; i < n && r.ok(); i++) {
      cmds.emplace_back();
      cmds.back().read(r);
    }
  }
};

// ---------------------------------------------------------------------------------------------------------
// Client -> server
// ---------------------------------------------------------------------------------------------------------

struct C2S_Hello {
  static constexpr MsgType kType = MsgType::C2S_Hello;
  uint32_t protocolVersion = kProtocolVersion;
  uint64_t engineFingerprint = 0; // hash of the simulation build; must equal the server's
  std::string name;
  std::string password;
  // Optional: one slot of a single-player hazard.sav (a GameState); it becomes a new team of the account.
  std::vector<uint8_t> importSave;

  void write(Writer& w) const {
    w.u32(protocolVersion);
    w.u64(engineFingerprint);
    w.str(name);
    w.str(password);
    w.blob(importSave);
  }
  void read(Reader& r) {
    protocolVersion = r.u32();
    engineFingerprint = r.u64();
    name = r.str();
    password = r.str();
    importSave = r.blob(1u << 20);
  }
};

struct C2S_Ping {
  static constexpr MsgType kType = MsgType::C2S_Ping;
  uint32_t nonce = 0;
  uint64_t clientTimeMs = 0;
  void write(Writer& w) const {
    w.u32(nonce);
    w.u64(clientTimeMs);
  }
  void read(Reader& r) {
    nonce = r.u32();
    clientTimeMs = r.u64();
  }
};

// The client's input for its next tick. Sent only when it differs from the previous one.
struct C2S_Input {
  static constexpr MsgType kType = MsgType::C2S_Input;
  uint32_t sceneEpoch = 0;
  uint32_t seq = 0;
  InputState input;
  void write(Writer& w) const {
    w.u32(sceneEpoch);
    w.u32(seq);
    input.write(w);
  }
  void read(Reader& r) {
    sceneEpoch = r.u32();
    seq = r.u32();
    input.read(r);
  }
};

// Hash of the client's simulation after executing `tick`. The server compares it with its own.
struct C2S_StateHash {
  static constexpr MsgType kType = MsgType::C2S_StateHash;
  uint32_t sceneEpoch = 0;
  uint32_t tick = 0;
  uint64_t hash = 0;
  void write(Writer& w) const {
    w.u32(sceneEpoch);
    w.u32(tick);
    w.u64(hash);
  }
  void read(Reader& r) {
    sceneEpoch = r.u32();
    tick = r.u32();
    hash = r.u64();
  }
};

enum class ChatChannel : uint8_t {
  Global = 0,  // server announcements to everyone online: who logged in and out. Clients cannot send here.
  Local = 1,   // players in the sender's scene
  Private = 2, // one player by name, wherever they are (in a scene or at the main menu)
};

struct C2S_Chat {
  static constexpr MsgType kType = MsgType::C2S_Chat;
  ChatChannel channel = ChatChannel::Local;
  std::string target; // Private: recipient name
  std::string text;
  void write(Writer& w) const {
    w.u8((uint8_t)channel);
    w.str(target);
    w.str(text);
  }
  void read(Reader& r) {
    channel = (ChatChannel)r.u8();
    target = r.str();
    text = r.str();
  }
};

// The client finished replaying a SceneEnter and runs in step with the server.
struct C2S_SceneReady {
  static constexpr MsgType kType = MsgType::C2S_SceneReady;
  uint32_t sceneEpoch = 0;
  void write(Writer& w) const { w.u32(sceneEpoch); }
  void read(Reader& r) { sceneEpoch = r.u32(); }
};

// Main menu, "New Game": start a new team with these two characters (ids 0..9, different), at level 1.
struct C2S_NewTeam {
  static constexpr MsgType kType = MsgType::C2S_NewTeam;
  std::vector<uint8_t> characters;
  void write(Writer& w) const {
    w.u8((uint8_t)characters.size());
    for (uint8_t c : characters) {
      w.u8(c);
    }
  }
  void read(Reader& r) {
    uint8_t n = r.u8();
    if (n > kCharacterCount) {
      r.fail();
      return;
    }
    characters.clear();
    for (uint8_t i = 0; i < n && r.ok(); i++) {
      characters.push_back(r.u8());
    }
  }
};

// Main menu, "Load Game": continue the team in this slot of S2C_TeamList.
struct C2S_LoadTeam {
  static constexpr MsgType kType = MsgType::C2S_LoadTeam;
  uint8_t slot = 0;
  void write(Writer& w) const { w.u8(slot); }
  void read(Reader& r) { slot = r.u8(); }
};

struct C2S_Goodbye {
  static constexpr MsgType kType = MsgType::C2S_Goodbye;
  void write(Writer&) const {}
  void read(Reader&) {}
};

// The client detected a problem with its simulation (e.g. a missing frame) and wants a fresh SceneEnter.
struct C2S_RequestResync {
  static constexpr MsgType kType = MsgType::C2S_RequestResync;
  uint32_t sceneEpoch = 0;
  std::string reason;
  void write(Writer& w) const {
    w.u32(sceneEpoch);
    w.str(reason);
  }
  void read(Reader& r) {
    sceneEpoch = r.u32();
    reason = r.str();
  }
};

// ---------------------------------------------------------------------------------------------------------
// Server -> client
// ---------------------------------------------------------------------------------------------------------

struct S2C_Welcome {
  static constexpr MsgType kType = MsgType::S2C_Welcome;
  uint32_t playerId = 0;
  uint32_t tickRate = kDefaultTickRate;
  std::string motd;
  void write(Writer& w) const {
    w.u32(playerId);
    w.u32(tickRate);
    w.str(motd);
  }
  void read(Reader& r) {
    playerId = r.u32();
    tickRate = r.u32();
    motd = r.str();
  }
};

enum class RejectCode : uint16_t {
  VersionMismatch = 1,
  EngineMismatch = 2,
  BadName = 3,
  BadPassword = 4,
  AlreadyOnline = 5,
  ServerFull = 6,
  BadSave = 7,
  Protocol = 8,
};

struct S2C_Reject {
  static constexpr MsgType kType = MsgType::S2C_Reject;
  RejectCode code = RejectCode::Protocol;
  std::string reason;
  void write(Writer& w) const {
    w.u16((uint16_t)code);
    w.str(reason);
  }
  void read(Reader& r) {
    code = (RejectCode)r.u16();
    reason = r.str();
  }
};

struct S2C_Pong {
  static constexpr MsgType kType = MsgType::S2C_Pong;
  uint32_t nonce = 0;
  uint64_t clientTimeMs = 0;
  uint64_t serverTimeMs = 0;
  void write(Writer& w) const {
    w.u32(nonce);
    w.u64(clientTimeMs);
    w.u64(serverTimeMs);
  }
  void read(Reader& r) {
    nonce = r.u32();
    clientTimeMs = r.u64();
    serverTimeMs = r.u64();
  }
};

// Everything a client needs to rebuild a scene exactly as the server has it after `currentTick`:
// the scene is created from scene.txt with the given RNG seed and world flags, then ticks 1..currentTick
// are executed with the commands of `history` (ticks without an entry have no commands).
struct S2C_SceneEnter {
  static constexpr MsgType kType = MsgType::S2C_SceneEnter;
  uint32_t sceneEpoch = 0; // unique per scene instance; a reset scene gets a new epoch
  std::string sceneName;
  int32_t rngSeed = 1;
  std::vector<std::pair<uint16_t, int32_t>> initialFlags; // non-zero world flags when the scene was created
  uint32_t currentTick = 0;
  std::vector<Frame> history;

  void write(Writer& w) const {
    w.u32(sceneEpoch);
    w.str(sceneName);
    w.i32(rngSeed);
    w.u32((uint32_t)initialFlags.size());
    for (const auto& f : initialFlags) {
      w.u16(f.first);
      w.i32(f.second);
    }
    w.u32(currentTick);
    w.u32((uint32_t)history.size());
    for (const Frame& f : history) {
      f.write(w);
    }
  }
  void read(Reader& r) {
    sceneEpoch = r.u32();
    sceneName = r.str();
    rngSeed = r.i32();
    uint32_t nf = r.u32();
    if (nf > 2048) {
      r.fail();
      return;
    }
    initialFlags.clear();
    for (uint32_t i = 0; i < nf && r.ok(); i++) {
      uint16_t idx = r.u16();
      int32_t val = r.i32();
      initialFlags.emplace_back(idx, val);
    }
    currentTick = r.u32();
    uint32_t nh = r.u32();
    history.clear();
    for (uint32_t i = 0; i < nh && r.ok(); i++) {
      history.emplace_back();
      history.back().read(r);
    }
  }
};

// Consecutive ticks firstTick, firstTick+1, ... of a scene the client is in. Every tick is listed, also those
// without commands, so a client may only run tick t after it received it.
struct S2C_SceneFrames {
  static constexpr MsgType kType = MsgType::S2C_SceneFrames;
  uint32_t sceneEpoch = 0;
  uint32_t firstTick = 0;
  std::vector<std::vector<Cmd>> ticks;

  void write(Writer& w) const {
    w.u32(sceneEpoch);
    w.u32(firstTick);
    w.u16((uint16_t)ticks.size());
    for (const auto& cmds : ticks) {
      w.u16((uint16_t)cmds.size());
      for (const Cmd& c : cmds) {
        c.write(w);
      }
    }
  }
  void read(Reader& r) {
    sceneEpoch = r.u32();
    firstTick = r.u32();
    uint16_t n = r.u16();
    ticks.clear();
    for (uint16_t i = 0; i < n && r.ok(); i++) {
      ticks.emplace_back();
      uint16_t nc = r.u16();
      for (uint16_t j = 0; j < nc && r.ok(); j++) {
        ticks.back().emplace_back();
        ticks.back().back().read(r);
      }
    }
  }
};

// The client's party left the scene. The client drops the scene; a SceneEnter for the next one follows.
struct S2C_SceneLeave {
  static constexpr MsgType kType = MsgType::S2C_SceneLeave;
  uint32_t sceneEpoch = 0;
  LeaveReason reason = LeaveReason::Transfer;
  std::string nextScene;
  void write(Writer& w) const {
    w.u32(sceneEpoch);
    w.u8((uint8_t)reason);
    w.str(nextScene);
  }
  void read(Reader& r) {
    sceneEpoch = r.u32();
    reason = (LeaveReason)r.u8();
    nextScene = r.str();
  }
};

struct S2C_Chat {
  static constexpr MsgType kType = MsgType::S2C_Chat;
  ChatChannel channel = ChatChannel::Global;
  uint32_t fromPlayerId = 0; // 0 for server announcements (Global)
  std::string fromName;
  std::string toName;        // Private: the recipient (the sender gets a copy of its own message)
  std::string text;
  uint64_t serverTimeMs = 0;
  void write(Writer& w) const {
    w.u8((uint8_t)channel);
    w.u32(fromPlayerId);
    w.str(fromName);
    w.str(toName);
    w.str(text);
    w.u64(serverTimeMs);
  }
  void read(Reader& r) {
    channel = (ChatChannel)r.u8();
    fromPlayerId = r.u32();
    fromName = r.str();
    toName = r.str();
    text = r.str();
    serverTimeMs = r.u64();
  }
};

// One team of the account, as the load screen shows it.
struct TeamSummary {
  uint8_t slot = 0;
  std::string sceneName;
  std::vector<std::pair<uint8_t, uint16_t>> characters; // (character id, level), team order
  uint64_t lastPlayedUnix = 0;
  void write(Writer& w) const {
    w.u8(slot);
    w.str(sceneName);
    w.u8((uint8_t)characters.size());
    for (const auto& c : characters) {
      w.u8(c.first);
      w.u16(c.second);
    }
    w.u64(lastPlayedUnix);
  }
  void read(Reader& r) {
    slot = r.u8();
    sceneName = r.str();
    uint8_t n = r.u8();
    characters.clear();
    for (uint8_t i = 0; i < n && r.ok(); i++) {
      uint8_t id = r.u8();
      uint16_t lv = r.u16();
      characters.emplace_back(id, lv);
    }
    lastPlayedUnix = r.u64();
  }
};

// The account's teams. Sent after login and whenever the player is back at the main menu.
struct S2C_TeamList {
  static constexpr MsgType kType = MsgType::S2C_TeamList;
  std::vector<TeamSummary> teams;
  void write(Writer& w) const {
    w.u8((uint8_t)teams.size());
    for (const auto& t : teams) {
      t.write(w);
    }
  }
  void read(Reader& r) {
    uint8_t n = r.u8();
    if (n > kMaxTeams) {
      r.fail();
      return;
    }
    teams.clear();
    for (uint8_t i = 0; i < n && r.ok(); i++) {
      teams.emplace_back();
      teams.back().read(r);
    }
  }
};

struct PresenceEntry {
  uint32_t playerId = 0;
  std::string name;
  std::string sceneName;
  void write(Writer& w) const {
    w.u32(playerId);
    w.str(name);
    w.str(sceneName);
  }
  void read(Reader& r) {
    playerId = r.u32();
    name = r.str();
    sceneName = r.str();
  }
};

// Full list of online players; sent on login and whenever someone connects, disconnects or changes scene.
struct S2C_Presence {
  static constexpr MsgType kType = MsgType::S2C_Presence;
  std::vector<PresenceEntry> players;
  void write(Writer& w) const {
    w.u16((uint16_t)players.size());
    for (const auto& p : players) {
      p.write(w);
    }
  }
  void read(Reader& r) {
    uint16_t n = r.u16();
    players.clear();
    for (uint16_t i = 0; i < n && r.ok(); i++) {
      players.emplace_back();
      players.back().read(r);
    }
  }
};

enum class NoticeLevel : uint8_t {
  Info = 0,
  Warning = 1,
  Error = 2,
};

struct S2C_Notice {
  static constexpr MsgType kType = MsgType::S2C_Notice;
  NoticeLevel level = NoticeLevel::Info;
  std::string text;
  void write(Writer& w) const {
    w.u8((uint8_t)level);
    w.str(text);
  }
  void read(Reader& r) {
    level = (NoticeLevel)r.u8();
    text = r.str();
  }
};

// The server found a hash mismatch at `tick`. A fresh SceneEnter follows.
struct S2C_Desync {
  static constexpr MsgType kType = MsgType::S2C_Desync;
  uint32_t sceneEpoch = 0;
  uint32_t tick = 0;
  void write(Writer& w) const {
    w.u32(sceneEpoch);
    w.u32(tick);
  }
  void read(Reader& r) {
    sceneEpoch = r.u32();
    tick = r.u32();
  }
};

struct S2C_Kick {
  static constexpr MsgType kType = MsgType::S2C_Kick;
  std::string reason;
  void write(Writer& w) const { w.str(reason); }
  void read(Reader& r) { reason = r.str(); }
};

// Names valid for players: 1..16 characters of [A-Za-z0-9_-].
inline bool isValidPlayerName(const std::string& name) {
  if (name.empty() || name.size() > kMaxNameBytes) {
    return false;
  }
  for (char c : name) {
    bool ok = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_' || c == '-';
    if (!ok) {
      return false;
    }
  }
  return true;
}

} // namespace hznet

#endif
