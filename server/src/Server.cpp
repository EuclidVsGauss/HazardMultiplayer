#include "Server.hpp"

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <random>
#include <ctime>
#include <thread>
#include <unistd.h>

namespace hzserver {

using namespace hznet;

static std::string lower(const std::string& s) {
  std::string out;
  for (char c : s) {
    out += (char)tolower((unsigned char)c);
  }
  return out;
}

Server::Server(ServerConfig cfg)
    : cfg_(std::move(cfg)),
      net_(NetServer::Callbacks{[this](int c, const std::string& p) { onConnect(c, p); },
                                [this](int c, uint16_t t, const std::vector<uint8_t>& b) { onFrame(c, t, b); },
                                [this](int c) { onDisconnect(c); }}),
      store_(cfg_.saveDir) {}

Server::~Server() = default;

uint64_t Server::nowMs() const {
  return (uint64_t)std::chrono::duration_cast<std::chrono::milliseconds>(Clock::now() - startTime_).count();
}

bool Server::start(std::string& error) {
  startTime_ = Clock::now();
  // The save directory is relative to where the server was started, the data directory is entered by
  // the engine; resolve the save path first.
  if (!cfg_.saveDir.empty() && cfg_.saveDir[0] != '/') {
    char cwd[4096];
    if (getcwd(cwd, sizeof(cwd)) != nullptr) {
      cfg_.saveDir = std::string(cwd) + "/" + cfg_.saveDir;
      store_ = ProfileStore(cfg_.saveDir);
    }
  }
  if (!store_.init(error)) {
    return false;
  }

  mp::EngineOptions opt;
  opt.dataDir = cfg_.dataDir;
  opt.headless = true;
  opt.loadSounds = true; // the scene code passes the buffers around; the dummy audio driver plays nothing
  if (!mp::initEngine(opt, error)) {
    return false;
  }
  mp::Runtime::get().isServer = true;

  mp::resetWorldFlags();
  if (!mp::buildStarterKit(kit_)) {
    error = "could not build the starting parties from the start scene";
    return false;
  }
  const std::vector<int32_t>& freshWorld = kit_.worldFlags;
  std::vector<int32_t> flags;
  if (store_.loadWorldFlags(flags)) {
    std::copy(flags.begin(), flags.end(), mp::worldFlags());
    printf("[server] world flags loaded from %s/world.flags\n", cfg_.saveDir.c_str());
  }
  else {
    std::copy(freshWorld.begin(), freshWorld.end(), mp::worldFlags());
    store_.saveWorldFlags(freshWorld);
    printf("[server] new world\n");
  }
  lastFlags_.assign(mp::worldFlags(), mp::worldFlags() + 2048);

  mp::setSaveRequestHandler([this](uint32_t playerId) {
    if (Player* p = playerById(playerId)) {
      p->saveRequested = true;
    }
  });

  if (!net_.listen(cfg_.port, error)) {
    error = "cannot listen on port " + std::to_string(cfg_.port) + ": " + error;
    return false;
  }
  printf("[server] listening on port %u, start scene '%s' (%d,%d), tick rate %u Hz, engine %016llx\n", cfg_.port, kit_.scene.c_str(), kit_.x, kit_.y,
         kDefaultTickRate, (unsigned long long)mp::engineFingerprint());
  lastAutosave_ = lastFlagSave_ = Clock::now();
  return true;
}

void Server::run() {
  const auto period = std::chrono::microseconds(1000000 / kDefaultTickRate);
  auto next = Clock::now() + period;
  while (!stop_) {
    auto now = Clock::now();
    int timeout = 0;
    if (next > now) {
      timeout = (int)std::chrono::duration_cast<std::chrono::milliseconds>(next - now).count();
    }
    net_.poll(timeout);
    now = Clock::now();
    if (now >= next) {
      tick();
      next += period;
      if (now - next > std::chrono::seconds(1)) {
        next = now + period; // fell far behind (debugger, suspended machine): do not try to catch up
      }
    }
  }
  printf("[server] shutting down, saving (%llu state hashes compared, %llu mismatches)\n", (unsigned long long)hashChecks_, (unsigned long long)hashMismatches_);
  saveAll();
}

// ---------------------------------------------------------------------------------------------------------
// Connections
// ---------------------------------------------------------------------------------------------------------

void Server::onConnect(int conn, const std::string& peer) {
  if (cfg_.verbose) {
    printf("[server] connection %d from %s\n", conn, peer.c_str());
  }
}

void Server::reject(int conn, RejectCode code, const std::string& reason) {
  S2C_Reject r;
  r.code = code;
  r.reason = reason;
  net_.sendMsg(conn, r);
  net_.close(conn);
}

void Server::onFrame(int conn, uint16_t type, const std::vector<uint8_t>& payload) {
  Player* p = playerByConn(conn);
  auto bad = [&]() {
    printf("[server] connection %d: malformed message 0x%04x\n", conn, type);
    net_.close(conn, false);
  };
  switch ((MsgType)type) {
  case MsgType::C2S_Hello: {
    C2S_Hello m;
    if (!decodePayload(payload, m)) {
      return bad();
    }
    if (p != nullptr) {
      return; // already logged in
    }
    handleHello(conn, m);
    return;
  }
  case MsgType::C2S_Ping: {
    C2S_Ping m;
    if (!decodePayload(payload, m)) {
      return bad();
    }
    S2C_Pong r;
    r.nonce = m.nonce;
    r.clientTimeMs = m.clientTimeMs;
    r.serverTimeMs = nowMs();
    net_.sendMsg(conn, r);
    return;
  }
  default:
    break;
  }
  if (p == nullptr) {
    return bad(); // everything else needs a login
  }
  switch ((MsgType)type) {
  case MsgType::C2S_Input: {
    C2S_Input m;
    if (!decodePayload(payload, m)) {
      return bad();
    }
    handleInput(*p, m);
    break;
  }
  case MsgType::C2S_StateHash: {
    C2S_StateHash m;
    if (!decodePayload(payload, m)) {
      return bad();
    }
    handleHash(*p, m);
    break;
  }
  case MsgType::C2S_Chat: {
    C2S_Chat m;
    if (!decodePayload(payload, m)) {
      return bad();
    }
    handleChat(*p, m);
    break;
  }
  case MsgType::C2S_SceneReady: {
    C2S_SceneReady m;
    if (!decodePayload(payload, m)) {
      return bad();
    }
    if (cfg_.verbose) {
      printf("[server] %s ready in scene epoch %u\n", p->name.c_str(), m.sceneEpoch);
    }
    break;
  }
  case MsgType::C2S_NewTeam: {
    C2S_NewTeam m;
    if (!decodePayload(payload, m)) {
      return bad();
    }
    handleNewTeam(*p, m);
    break;
  }
  case MsgType::C2S_LoadTeam: {
    C2S_LoadTeam m;
    if (!decodePayload(payload, m)) {
      return bad();
    }
    handleLoadTeam(*p, m);
    break;
  }
  case MsgType::C2S_RequestResync: {
    C2S_RequestResync m;
    if (!decodePayload(payload, m)) {
      return bad();
    }
    if (m.sceneEpoch == p->sceneEpoch) {
      resync(*p, 0, m.reason.c_str());
    }
    break;
  }
  case MsgType::C2S_Goodbye:
    net_.close(conn);
    break;
  default:
    return bad();
  }
}

void Server::handleHello(int conn, const C2S_Hello& m) {
  if (m.protocolVersion != kProtocolVersion) {
    return reject(conn, RejectCode::VersionMismatch, "protocol version " + std::to_string(m.protocolVersion) + ", server speaks " + std::to_string(kProtocolVersion));
  }
  if (m.engineFingerprint != mp::engineFingerprint()) {
    return reject(conn, RejectCode::EngineMismatch, "client and server were built from different game code");
  }
  if (!isValidPlayerName(m.name)) {
    return reject(conn, RejectCode::BadName, "names are 1-16 characters of A-Z, a-z, 0-9, _ and -");
  }
  if (m.password.size() > kMaxPasswordBytes) {
    return reject(conn, RejectCode::BadPassword, "password too long");
  }
  if (playerByName(m.name) != nullptr) {
    return reject(conn, RejectCode::AlreadyOnline, m.name + " is already playing");
  }
  if (players_.size() >= cfg_.maxPlayers) {
    return reject(conn, RejectCode::ServerFull, "server is full");
  }

  Profile prof;
  bool isNew = false;
  if (store_.exists(m.name)) {
    if (!store_.load(m.name, prof)) {
      return reject(conn, RejectCode::BadSave, "the account " + m.name + " cannot be read");
    }
    if (!prof.checkPassword(m.password)) {
      return reject(conn, RejectCode::BadPassword, "wrong password");
    }
  }
  else {
    isNew = true;
    prof.name = m.name;
    prof.setPassword(m.password);
  }
  if (!m.importSave.empty()) {
    Team t;
    if (prof.teams.size() >= kMaxTeams) {
      return reject(conn, RejectCode::BadSave, "all " + std::to_string(kMaxTeams) + " team slots are used");
    }
    if (!mp::snapshotFromGameState(m.importSave, t.snapshot, t.scene, t.x, t.y) || !mp::sceneExists(t.scene)) {
      return reject(conn, RejectCode::BadSave, "the imported save could not be used");
    }
    t.respawnScene = kit_.scene;
    t.respawnX = kit_.x;
    t.respawnY = kit_.y;
    t.lastPlayedUnix = (uint64_t)time(nullptr);
    prof.teams.push_back(t);
  }
  store_.save(prof);

  uint32_t id = nextPlayerId_++;
  Player& p = players_[id];
  p.id = id;
  p.name = prof.name;
  p.conn = conn;
  p.profile = prof;
  connToPlayer_[conn] = id;

  S2C_Welcome w;
  w.playerId = id;
  w.tickRate = kDefaultTickRate;
  w.motd = cfg_.motd;
  net_.sendMsg(conn, w);
  printf("[server] %s logged in as player %u (%s account, %zu teams)\n", p.name.c_str(), id, isNew ? "new" : "existing", p.profile.teams.size());
  sendTeamList(p);
  announce(p.name + " logged in.");
  broadcastPresence();
}

void Server::sendTeamList(Player& p) {
  S2C_TeamList list;
  for (size_t i = 0; i < p.profile.teams.size(); i++) {
    const Team& t = p.profile.teams[i];
    TeamSummary ts;
    ts.slot = (uint8_t)i;
    ts.sceneName = t.scene;
    ts.characters = mp::snapshotParty(t.snapshot);
    ts.lastPlayedUnix = t.lastPlayedUnix;
    list.teams.push_back(ts);
  }
  net_.sendMsg(p.conn, list);
}

void Server::handleNewTeam(Player& p, const C2S_NewTeam& m) {
  if (p.activeTeam >= 0) {
    return notice(p, "You are already playing a team.");
  }
  bool ok = m.characters.size() == kNewTeamSize;
  for (size_t i = 0; ok && i < m.characters.size(); i++) {
    ok = m.characters[i] < kCharacterCount;
    for (size_t j = 0; ok && j < i; j++) {
      ok = m.characters[i] != m.characters[j];
    }
  }
  if (!ok) {
    return notice(p, "A new team has two different characters.");
  }
  if (p.profile.teams.size() >= kMaxTeams) {
    sendTeamList(p);
    return notice(p, "All " + std::to_string(kMaxTeams) + " team slots are used; load one of your teams instead.");
  }
  Team t;
  t.snapshot = mp::makeTeamSnapshot(kit_, m.characters);
  if (t.snapshot.empty()) {
    return notice(p, "That team cannot be created.");
  }
  t.scene = t.respawnScene = kit_.scene;
  t.x = t.respawnX = kit_.x;
  t.y = t.respawnY = kit_.y;
  t.lastPlayedUnix = (uint64_t)time(nullptr);
  p.profile.teams.push_back(t);
  store_.save(p.profile);
  printf("[server] %s created team %zu: %s and %s\n", p.name.c_str(), p.profile.teams.size() - 1, mp::characterDisplayName(m.characters[0]),
         mp::characterDisplayName(m.characters[1]));
  playTeam(p, (int)p.profile.teams.size() - 1);
}

void Server::handleLoadTeam(Player& p, const C2S_LoadTeam& m) {
  if (p.activeTeam >= 0) {
    return notice(p, "You are already playing a team.");
  }
  if (m.slot >= p.profile.teams.size()) {
    sendTeamList(p);
    return notice(p, "There is no team in that slot.");
  }
  playTeam(p, m.slot);
}

void Server::playTeam(Player& p, int slot) {
  p.activeTeam = slot;
  Team& t = team(p);
  t.lastPlayedUnix = (uint64_t)time(nullptr);
  placePlayer(p, t.scene, t.x, t.y);
  spawnPresences(p);
}

// Members of the team standing in other scenes than the one the player looks at are there too.
void Server::spawnPresences(Player& p) {
  Team& t = team(p);
  for (const auto& kv : mp::membersElsewhere(t.snapshot, t.scene)) {
    Scene* s = findOrCreateScene(kv.first, p.id);
    if (s->epoch == p.sceneEpoch) {
      continue;
    }
    s->pending.push_back(Cmd::makePresence(p.id, p.name, kv.second));
    s->emptyTimerRunning = false;
    p.presences.insert(s->epoch);
  }
}

void Server::dropPresences(Player& p, LeaveReason why) {
  for (uint32_t epoch : p.presences) {
    if (Scene* s = sceneByEpoch(epoch)) {
      s->pending.push_back(Cmd::makeLeave(p.id, why));
    }
  }
  p.presences.clear();
  p.lastPartyUpdate.clear();
}

// The stand-ins in the player's view show how its members elsewhere are doing.
void Server::sendPartyUpdates() {
  for (auto& kv : players_) {
    Player& p = kv.second;
    Scene* view = sceneByEpoch(p.sceneEpoch);
    if (view == nullptr || p.presences.empty() || !view->sim->hasPlayer(p.id)) {
      continue;
    }
    std::vector<uint8_t> all;
    bool first = true;
    for (uint32_t epoch : p.presences) {
      Scene* s = sceneByEpoch(epoch);
      if (s == nullptr || !s->sim->hasPlayer(p.id)) {
        continue;
      }
      std::vector<uint8_t> part = s->sim->snapshotPlayer(p.id);
      all = first ? part : mp::mergeSnapshot(all, part);
      first = false;
    }
    if (!all.empty() && all != p.lastPartyUpdate) {
      view->pending.push_back(Cmd::makePartyUpdate(p.id, all));
      p.lastPartyUpdate = all;
      if (cfg_.verbose) {
        printf("[server] %s: members elsewhere:\n%s", p.name.c_str(), mp::describeSnapshot(all).c_str());
      }
    }
  }
}

void Server::notice(Player& p, const std::string& text) {
  S2C_Notice n;
  n.level = NoticeLevel::Info;
  n.text = text;
  net_.sendMsg(p.conn, n);
}

void Server::onDisconnect(int conn) {
  auto it = connToPlayer_.find(conn);
  if (it == connToPlayer_.end()) {
    return;
  }
  uint32_t id = it->second;
  connToPlayer_.erase(it);
  Player* p = playerById(id);
  if (p == nullptr) {
    return;
  }
  if (Scene* s = sceneByEpoch(p->sceneEpoch)) {
    refreshTeamFromScene(*p);
    s->pending.push_back(Cmd::makeLeave(id, LeaveReason::Disconnect));
    s->members.erase(id);
  }
  dropPresences(*p, LeaveReason::Disconnect);
  store_.save(p->profile);
  printf("[server] %s disconnected\n", p->name.c_str());
  std::string name = p->name;
  players_.erase(id);
  announce(name + " logged out.");
  broadcastPresence();
}

void Server::handleInput(Player& p, const C2S_Input& m) {
  if (m.sceneEpoch != p.sceneEpoch) {
    return; // input for a scene the player already left
  }
  InputState in = m.input;
  in.sanitize();
  p.inputs.push_back(in);
  while (p.inputs.size() > kMaxQueuedInputs) {
    p.inputs.pop_front();
  }
}

void Server::handleHash(Player& p, const C2S_StateHash& m) {
  Scene* s = sceneByEpoch(m.sceneEpoch);
  if (s == nullptr || m.sceneEpoch != p.sceneEpoch) {
    return;
  }
  auto it = s->hashes.find(m.tick);
  if (it == s->hashes.end()) {
    return; // too old (or from the future): nothing to compare with
  }
  hashChecks_++;
  if (it->second != m.hash) {
    hashMismatches_++;
    printf("[server] DESYNC: %s in %s at tick %u (server %016llx, client %016llx)\n", p.name.c_str(), s->name.c_str(), m.tick, (unsigned long long)it->second,
           (unsigned long long)m.hash);
    resync(p, m.tick, "hash mismatch");
  }
}

void Server::resync(Player& p, uint32_t tick, const char* why) {
  Scene* s = sceneByEpoch(p.sceneEpoch);
  if (s == nullptr) {
    return;
  }
  auto now = Clock::now();
  while (!p.resyncTimes.empty() && now - p.resyncTimes.front() > std::chrono::seconds(60)) {
    p.resyncTimes.pop_front();
  }
  if (!p.resyncTimes.empty() && now - p.resyncTimes.back() < std::chrono::seconds(3)) {
    return; // one rebuild at a time
  }
  p.resyncTimes.push_back(now);
  if (p.resyncTimes.size() > 5) {
    S2C_Kick k;
    k.reason = "your game keeps falling out of sync with the server";
    net_.sendMsg(p.conn, k);
    net_.close(p.conn);
    return;
  }
  printf("[server] resync %s in %s (%s)\n", p.name.c_str(), s->name.c_str(), why);
  S2C_Desync d;
  d.sceneEpoch = s->epoch;
  d.tick = tick;
  net_.sendMsg(p.conn, d);
  sendSceneEnter(p, *s);
}

void Server::handleChat(Player& p, const C2S_Chat& m) {
  auto now = Clock::now();
  while (!p.chatTimes.empty() && now - p.chatTimes.front() > std::chrono::seconds(10)) {
    p.chatTimes.pop_front();
  }
  if (p.chatTimes.size() >= 8) {
    S2C_Notice n;
    n.level = NoticeLevel::Warning;
    n.text = "You are sending messages too fast.";
    net_.sendMsg(p.conn, n);
    return;
  }
  p.chatTimes.push_back(now);

  std::string text;
  for (char c : m.text) {
    if ((unsigned char)c >= 0x20 && c != 0x7f) {
      text += c;
    }
  }
  if (text.size() > kMaxChatBytes) {
    text.resize(kMaxChatBytes);
  }
  if (text.empty()) {
    return;
  }
  S2C_Chat out;
  out.channel = m.channel;
  out.fromPlayerId = p.id;
  out.fromName = p.name;
  out.text = text;
  out.serverTimeMs = nowMs();
  switch (m.channel) {
  case ChatChannel::Local: {
    Scene* s = sceneByEpoch(p.sceneEpoch);
    if (s == nullptr) {
      return notice(p, "You are not in a scene; use /w <name> to write to someone.");
    }
    for (auto& kv : players_) {
      if (kv.second.sceneEpoch == p.sceneEpoch) {
        net_.sendMsg(kv.second.conn, out);
      }
    }
    printf("[chat %s] %s: %s\n", s->name.c_str(), p.name.c_str(), text.c_str());
    break;
  }
  case ChatChannel::Private: {
    Player* target = playerByName(m.target);
    if (target == nullptr) {
      return notice(p, m.target + " is not online.");
    }
    out.toName = target->name;
    net_.sendMsg(target->conn, out);
    if (target != &p) {
      net_.sendMsg(p.conn, out);
    }
    printf("[chat] %s -> %s: %s\n", p.name.c_str(), target->name.c_str(), text.c_str());
    break;
  }
  case ChatChannel::Global:
  default:
    return notice(p, "The global channel only announces who logs in and out.");
  }
}

// Global channel: the server's announcements to everyone online.
void Server::announce(const std::string& text) {
  S2C_Chat out;
  out.channel = ChatChannel::Global;
  out.fromName = "server";
  out.text = text;
  out.serverTimeMs = nowMs();
  for (auto& kv : players_) {
    net_.sendMsg(kv.second.conn, out);
  }
  printf("[global] %s\n", text.c_str());
}

void Server::broadcastPresence() {
  S2C_Presence pr;
  for (auto& kv : players_) {
    PresenceEntry e;
    e.playerId = kv.first;
    e.name = kv.second.name;
    Scene* s = sceneByEpoch(kv.second.sceneEpoch);
    e.sceneName = s != nullptr ? s->name : "";
    pr.players.push_back(e);
  }
  for (auto& kv : players_) {
    net_.sendMsg(kv.second.conn, pr);
  }
}

// ---------------------------------------------------------------------------------------------------------
// World
// ---------------------------------------------------------------------------------------------------------

Server::Scene* Server::findOrCreateScene(const std::string& name, uint32_t forPlayer) {
  std::string key = worldMapNames_.count(name) ? name + "#" + std::to_string(forPlayer) : name;
  for (auto& kv : scenes_) {
    if (kv.second->key == key) {
      return kv.second.get();
    }
  }
  std::unique_ptr<Scene> s(new Scene());
  s->epoch = nextEpoch_++;
  s->name = name;
  s->key = key;
  std::random_device rd;
  s->seed = (int32_t)(rd() & 0x7fffffff);
  for (int i = 0; i < 2048; i++) {
    if (mp::worldFlags()[i] != 0) {
      s->initialFlags.emplace_back((uint16_t)i, mp::worldFlags()[i]);
    }
  }
  auto t0 = Clock::now();
  s->sim.reset(new mp::SceneSim(s->epoch, name, s->seed));
  if (s->sim->isWorldMap() && !worldMapNames_.count(name)) {
    // The world map holds one avatar per party: every player gets a private copy.
    worldMapNames_.insert(name);
    s->key = name + "#" + std::to_string(forPlayer);
  }
  printf("[server] scene '%s' created (epoch %u, %lld ms)\n", s->key.c_str(), s->epoch,
         (long long)std::chrono::duration_cast<std::chrono::milliseconds>(Clock::now() - t0).count());
  Scene* raw = s.get();
  scenes_[s->epoch] = std::move(s);
  return raw;
}

void Server::sendSceneEnter(Player& p, Scene& s) {
  S2C_SceneEnter m;
  m.sceneEpoch = s.epoch;
  m.sceneName = s.name;
  m.rngSeed = s.seed;
  m.initialFlags = s.initialFlags;
  m.currentTick = s.sim->tick();
  m.history = s.history;
  net_.sendMsg(p.conn, m);
}

void Server::placePlayer(Player& p, const std::string& sceneName, int32_t x, int32_t y) {
  Team& t = team(p);
  std::string name = mp::sceneExists(sceneName) ? sceneName : t.respawnScene;
  if (name != sceneName) {
    x = t.respawnX;
    y = t.respawnY;
  }
  Scene* s = findOrCreateScene(name, p.id);
  t.scene = name;
  t.x = x;
  t.y = y;
  p.sceneEpoch = s->epoch;
  p.inputs.clear();
  p.stampedAny = false;
  // The client rebuilds the scene up to the current tick; the join is the first command it then receives.
  sendSceneEnter(p, *s);
  s->pending.push_back(Cmd::makeJoin(p.id, p.name, x, y, t.snapshot));
  s->members.insert(p.id);
  s->emptyTimerRunning = false;
  broadcastPresence();
}

Team& Server::team(Player& p) { return p.profile.teams[(size_t)p.activeTeam]; }

void Server::refreshTeamFromScene(Player& p) {
  Scene* s = sceneByEpoch(p.sceneEpoch);
  if (p.activeTeam < 0 || s == nullptr || !s->sim->hasPlayer(p.id)) {
    return;
  }
  Team& t = team(p);
  t.snapshot = s->sim->snapshotPlayer(p.id);
  for (uint32_t epoch : p.presences) {
    Scene* ps = sceneByEpoch(epoch);
    if (ps != nullptr && ps->sim->hasPlayer(p.id)) {
      t.snapshot = mp::mergeSnapshot(t.snapshot, ps->sim->snapshotPlayer(p.id));
    }
  }
  t.lastPlayedUnix = (uint64_t)time(nullptr);
  int32_t x, y;
  if (s->sim->playerPosition(p.id, x, y)) {
    t.scene = s->name;
    t.x = x;
    t.y = y;
  }
}

void Server::savePlayer(Player& p) {
  refreshTeamFromScene(p);
  if (!store_.save(p.profile)) {
    printf("[server] could not save the profile of %s\n", p.name.c_str());
  }
}

void Server::saveAll() {
  for (auto& kv : players_) {
    savePlayer(kv.second);
  }
  store_.saveWorldFlags(std::vector<int32_t>(mp::worldFlags(), mp::worldFlags() + 2048));
  flagsDirty_ = false;
}

void Server::forwardFlagChanges(uint32_t sourceEpoch) {
  int32_t* flags = mp::worldFlags();
  for (int i = 0; i < 2048; i++) {
    if (flags[i] == lastFlags_[i]) {
      continue;
    }
    lastFlags_[i] = flags[i];
    flagsDirty_ = true;
    Cmd c = Cmd::makeFlag((uint16_t)i, flags[i]);
    for (auto& kv : scenes_) {
      if (kv.first != sourceEpoch) {
        kv.second->pending.push_back(c);
      }
    }
  }
}

void Server::handleExit(Scene& s, const mp::StepEvents::Exit& ex) {
  Player* p = playerById(ex.playerId);
  if (p == nullptr || p->sceneEpoch != s.epoch) {
    return; // disconnected in the meantime; its profile was saved then
  }
  s.members.erase(p->id);
  if (p->activeTeam < 0) {
    return;
  }
  Team& t = team(*p);
  if (!ex.snapshot.empty()) {
    t.snapshot = ex.snapshot;
    // The records of members standing in other scenes are live there.
    for (uint32_t epoch : p->presences) {
      Scene* ps = sceneByEpoch(epoch);
      if (ps != nullptr && ps != &s && ps->sim->hasPlayer(p->id)) {
        t.snapshot = mp::mergeSnapshot(t.snapshot, ps->sim->snapshotPlayer(p->id));
      }
    }
  }
  S2C_SceneLeave leave;
  leave.sceneEpoch = s.epoch;
  switch (ex.request.kind) {
  case mp::ExitKind::Transfer:
    leave.reason = LeaveReason::Transfer;
    leave.nextScene = ex.request.scene;
    net_.sendMsg(p->conn, leave);
    printf("[server] %s: view %s -> %s (%d,%d)\n", p->name.c_str(), s.name.c_str(), ex.request.scene.c_str(), ex.request.x, ex.request.y);
    if (cfg_.verbose) {
      printf("%s", mp::describeSnapshot(t.snapshot).c_str());
    }
    // Its members standing here stay here (the simulation turned the player into a presence).
    if (s.sim->hasPlayer(p->id)) {
      p->presences.insert(s.epoch);
    }
    placePlayer(*p, ex.request.scene, ex.request.x, ex.request.y);
    p->presences.erase(p->sceneEpoch); // its presence there becomes its view
    p->lastPartyUpdate.clear();
    break;
  case mp::ExitKind::Respawn:
    leave.reason = LeaveReason::Respawn;
    leave.nextScene = t.respawnScene;
    net_.sendMsg(p->conn, leave);
    dropPresences(*p, LeaveReason::Respawn); // everybody meets at the respawn point
    t.snapshot = mp::reviveSnapshot(t.snapshot);
    notice(*p, "Your party was revived.");
    placePlayer(*p, t.respawnScene, t.respawnX, t.respawnY);
    break;
  case mp::ExitKind::Quit:
  default: {
    // "Exit" in the game menu: save the team where it stood and go back to the main menu.
    leave.reason = LeaveReason::ReturnToMenu;
    net_.sendMsg(p->conn, leave);
    printf("[server] %s returned to the main menu\n", p->name.c_str());
    dropPresences(*p, LeaveReason::ReturnToMenu);
    p->sceneEpoch = 0;
    p->activeTeam = -1;
    store_.save(p->profile);
    sendTeamList(*p);
    broadcastPresence();
    return;
  }
  }
  store_.save(p->profile);
}

void Server::tick() {
  std::vector<uint32_t> order;
  for (auto& kv : scenes_) {
    order.push_back(kv.first);
  }
  for (uint32_t epoch : order) {
    Scene* s = sceneByEpoch(epoch);
    if (s == nullptr) {
      continue;
    }
    std::vector<Cmd> cmds;
    cmds.swap(s->pending);
    for (uint32_t pid : s->members) {
      Player* p = playerById(pid);
      if (p == nullptr || p->inputs.empty()) {
        continue;
      }
      InputState in = p->inputs.front();
      p->inputs.pop_front();
      if (!p->stampedAny || in != p->lastStamped) {
        cmds.push_back(Cmd::makeInput(pid, in));
        p->lastStamped = in;
        p->stampedAny = true;
      }
    }

    mp::StepEvents ev = s->sim->step(cmds);
    uint32_t t = s->sim->tick();
    if (!cmds.empty()) {
      Frame f;
      f.tick = t;
      f.cmds = cmds;
      s->history.push_back(std::move(f));
    }
    if (!s->members.empty()) {
      S2C_SceneFrames frames;
      frames.sceneEpoch = s->epoch;
      frames.firstTick = t;
      frames.ticks.push_back(cmds);
      std::vector<uint8_t> bytes = encodeFrame(frames);
      for (uint32_t pid : s->members) {
        if (Player* p = playerById(pid)) {
          net_.send(p->conn, bytes);
        }
      }
    }
    if (t % kHashIntervalTicks == 0) {
      s->hashes[t] = s->sim->hash();
      while (s->hashes.size() > 64) {
        s->hashes.erase(s->hashes.begin());
      }
    }
    forwardFlagChanges(s->epoch);
    for (const auto& mv : ev.moves) {
      // A member walked through a gate on its own: it goes on standing in the target scene.
      Player* p = playerById(mv.playerId);
      if (p == nullptr || p->activeTeam < 0) {
        continue;
      }
      Scene* target = findOrCreateScene(mv.scene, p->id);
      target->pending.push_back(Cmd::makePresence(p->id, p->name, mv.snapshot));
      target->emptyTimerRunning = false;
      if (target->epoch != p->sceneEpoch) {
        p->presences.insert(target->epoch);
      }
      if (cfg_.verbose) {
        printf("[server] %s: a member walks from %s to %s\n", p->name.c_str(), s->name.c_str(), mv.scene.c_str());
      }
    }
    for (const auto& ex : ev.exits) {
      handleExit(*s, ex);
    }
  }

  // Presences whose members all left (or fell and were cleared) are gone.
  for (auto& kv : players_) {
    for (auto it = kv.second.presences.begin(); it != kv.second.presences.end();) {
      Scene* ps = sceneByEpoch(*it);
      bool pendingJoin = false;
      if (ps != nullptr) {
        for (const Cmd& c : ps->pending) {
          pendingJoin = pendingJoin || (c.type == CmdType::PlayerJoin && c.playerId == kv.first);
        }
      }
      if (ps == nullptr || (!ps->sim->hasPlayer(kv.first) && !pendingJoin)) {
        it = kv.second.presences.erase(it);
      }
      else {
        ++it;
      }
    }
  }
  if (tickCounter_++ % kHashIntervalTicks == 0) {
    sendPartyUpdates();
  }
  if (cfg_.verbose && tickCounter_ % (kHashIntervalTicks * 5) == 0) {
    for (auto& kv : scenes_) {
      std::string who;
      for (uint32_t id : kv.second->sim->playerIds()) {
        Player* p = playerById(id);
        who += " " + (p != nullptr ? p->name : std::to_string(id)) + (kv.second->sim->isViewing(id) ? "" : "(waiting members)");
      }
      printf("[census] %s:%s\n", kv.second->key.c_str(), who.empty() ? " -" : who.c_str());
    }
  }

  // Save requests from the in-game menu, autosave, world flags.
  auto now = Clock::now();
  for (auto& kv : players_) {
    if (kv.second.saveRequested) {
      kv.second.saveRequested = false;
      savePlayer(kv.second);
      notice(kv.second, "Game saved.");
    }
  }
  if (now - lastAutosave_ > std::chrono::seconds(cfg_.autosaveSeconds)) {
    lastAutosave_ = now;
    for (auto& kv : players_) {
      savePlayer(kv.second);
    }
  }
  if (flagsDirty_ && now - lastFlagSave_ > std::chrono::seconds(10)) {
    lastFlagSave_ = now;
    store_.saveWorldFlags(lastFlags_);
    flagsDirty_ = false;
  }
  reapScenes();
}

void Server::reapScenes() {
  auto now = Clock::now();
  std::vector<uint32_t> dead;
  for (auto& kv : scenes_) {
    Scene& s = *kv.second;
    bool empty = s.members.empty() && s.pending.empty() && s.sim->playerIds().empty();
    if (!empty) {
      s.emptyTimerRunning = false;
      continue;
    }
    if (!s.emptyTimerRunning) {
      s.emptyTimerRunning = true;
      s.emptySince = now;
    }
    if (now - s.emptySince >= std::chrono::seconds(cfg_.sceneResetSeconds)) {
      dead.push_back(kv.first);
    }
  }
  for (uint32_t epoch : dead) {
    printf("[server] scene '%s' (epoch %u) reset after %d s without players\n", scenes_[epoch]->key.c_str(), epoch, cfg_.sceneResetSeconds);
    scenes_.erase(epoch);
  }
}

Server::Player* Server::playerByConn(int conn) {
  auto it = connToPlayer_.find(conn);
  return it == connToPlayer_.end() ? nullptr : playerById(it->second);
}

Server::Player* Server::playerById(uint32_t id) {
  auto it = players_.find(id);
  return it == players_.end() ? nullptr : &it->second;
}

Server::Player* Server::playerByName(const std::string& name) {
  std::string l = lower(name);
  for (auto& kv : players_) {
    if (lower(kv.second.name) == l) {
      return &kv.second;
    }
  }
  return nullptr;
}

Server::Scene* Server::sceneByEpoch(uint32_t epoch) {
  auto it = scenes_.find(epoch);
  return it == scenes_.end() ? nullptr : it->second.get();
}

} // namespace hzserver
