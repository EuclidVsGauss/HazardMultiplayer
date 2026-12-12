// The authoritative multiplayer server.
//
// It runs every live scene of the shared world with the same engine code as the clients (common/), orders
// all player input into per-scene tick frames, and decides what the single-player game decided locally:
// where a party goes when it walks through a gate, when an empty scene is reset, where a wiped-out party
// is revived. It also relays chat and keeps the player profiles and the world flags on disk.
#pragma once

#include <chrono>
#include <cstdint>
#include <deque>
#include <map>
#include <memory>
#include <set>
#include <string>
#include <vector>
#include "Net.hpp"
#include "Profiles.hpp"
#include "hznet/Messages.hpp"
#include "mp/MpRuntime.hpp"

namespace hzserver {

struct ServerConfig {
  uint16_t port = hznet::kDefaultPort;
  std::string dataDir = ".";
  std::string saveDir = "saves";
  // A scene nobody is in is discarded after this many seconds; the next visitor gets a fresh copy
  // (monsters and items back). 0 resets as soon as the last party leaves, like single-player.
  int sceneResetSeconds = 60;
  int autosaveSeconds = 60;
  size_t maxPlayers = 32;
  std::string motd = "Welcome to Hazard: Revenge multiplayer.";
  bool verbose = false;
};

class Server {
public:
  explicit Server(ServerConfig cfg);
  ~Server();
  bool start(std::string& error);
  void run();
  void requestStop() { stop_ = true; }

private:
  using Clock = std::chrono::steady_clock;

  struct Player {
    uint32_t id = 0;
    std::string name;
    int conn = 0;
    Profile profile;
    uint32_t sceneEpoch = 0;
    std::deque<hznet::InputState> inputs;
    hznet::InputState lastStamped;
    bool stampedAny = false;
    std::deque<Clock::time_point> chatTimes;
    std::deque<Clock::time_point> resyncTimes;
    bool saveRequested = false;
    int activeTeam = -1; // index into profile.teams; -1 while at the main menu
    // Scenes (epochs) where the player has members standing while it looks at sceneEpoch.
    std::set<uint32_t> presences;
    std::vector<uint8_t> lastPartyUpdate;
  };

  struct Scene {
    uint32_t epoch = 0;
    std::string name;
    std::string key; // name, or name#playerId for private (world map) instances
    int32_t seed = 1;
    std::unique_ptr<mp::SceneSim> sim;
    std::vector<std::pair<uint16_t, int32_t>> initialFlags;
    std::vector<hznet::Frame> history;
    std::vector<hznet::Cmd> pending;
    std::set<uint32_t> members; // players whose clients receive this scene's frames
    std::map<uint32_t, uint64_t> hashes;
    bool emptyTimerRunning = false;
    Clock::time_point emptySince;
  };

  // network
  void onConnect(int conn, const std::string& peer);
  void onFrame(int conn, uint16_t type, const std::vector<uint8_t>& payload);
  void onDisconnect(int conn);
  void handleHello(int conn, const hznet::C2S_Hello& m);
  void handleInput(Player& p, const hznet::C2S_Input& m);
  void handleHash(Player& p, const hznet::C2S_StateHash& m);
  void handleChat(Player& p, const hznet::C2S_Chat& m);
  void handleNewTeam(Player& p, const hznet::C2S_NewTeam& m);
  void handleLoadTeam(Player& p, const hznet::C2S_LoadTeam& m);
  void sendTeamList(Player& p);
  void playTeam(Player& p, int slot);
  void spawnPresences(Player& p);
  void dropPresences(Player& p, hznet::LeaveReason why);
  void sendPartyUpdates();
  Team& team(Player& p);
  void reject(int conn, hznet::RejectCode code, const std::string& reason);

  // world
  void tick();
  Scene* findOrCreateScene(const std::string& name, uint32_t forPlayer);
  void placePlayer(Player& p, const std::string& scene, int32_t x, int32_t y);
  void sendSceneEnter(Player& p, Scene& s);
  void resync(Player& p, uint32_t tick, const char* why);
  void handleExit(Scene& s, const mp::StepEvents::Exit& ex);
  void forwardFlagChanges(uint32_t sourceEpoch);
  void reapScenes();
  void refreshTeamFromScene(Player& p);
  void savePlayer(Player& p);
  void saveAll();

  // chat & presence
  void announce(const std::string& text);             // global channel
  void notice(Player& p, const std::string& text);    // to one player
  void broadcastPresence();

  Player* playerByConn(int conn);
  Player* playerById(uint32_t id);
  Player* playerByName(const std::string& name);
  Scene* sceneByEpoch(uint32_t epoch);
  uint64_t nowMs() const;

  ServerConfig cfg_;
  NetServer net_;
  ProfileStore store_;
  bool stop_ = false;
  Clock::time_point startTime_;

  std::map<uint32_t, Player> players_;
  std::map<int, uint32_t> connToPlayer_;
  uint32_t nextPlayerId_ = 1;

  std::map<uint32_t, std::unique_ptr<Scene>> scenes_; // by epoch
  uint32_t nextEpoch_ = 1;
  std::set<std::string> worldMapNames_;
  std::vector<int32_t> lastFlags_;
  bool flagsDirty_ = false;

  mp::StarterKit kit_;

  uint64_t tickCounter_ = 0;
  uint64_t hashChecks_ = 0;
  uint64_t hashMismatches_ = 0;
  Clock::time_point lastAutosave_;
  Clock::time_point lastFlagSave_;
};

} // namespace hzserver
