// The multiplayer client: the single-player game, whose scene runs in lockstep with the server.
//
// Each tick the client samples the mouse and keyboard like the single-player game and sends them to the
// server when they change. It never applies its own input directly: it runs tick t only after the server
// sent frame t, which holds every player's input for that tick. So all machines in a scene compute the
// same game, and the server's copy is the authoritative one (checked by periodic state hashes).
#pragma once

#include <cstdint>
#include <deque>
#include <memory>
#include <random>
#include <string>
#include <vector>
#include "Chat.hpp"
#include "NetClient.hpp"
#include "hznet/Messages.hpp"
#include "mp/MpRuntime.hpp"
#include "HazardClasses/RunTickClass.hpp"

namespace hzclient {

struct ClientConfig {
  std::string host = "127.0.0.1";
  uint16_t port = hznet::kDefaultPort;
  std::string name;
  std::string password;
  std::string dataDir = ".";
  std::string importSave; // path of a hazard.sav: one of its slots becomes a new team
  int importSlot = 0;
  // Skip the menus (tests, bots; --headless always skips them): start a new team of these characters,
  // or load this team slot. Headless without either: load slot 0, or Rick and Armi if there is none.
  std::vector<uint8_t> newTeam;
  int loadTeam = -1;
  bool fullscreen = false;
  bool headless = false;   // no window, no sound (tests, bots)
  bool bot = false;        // clicks around on its own
  double durationSeconds = 0; // leave after this long (0 = until the window closes)
  std::string sayOnJoin;   // chat message sent once the party is in its first scene
  bool verbose = false;
};

class Client {
public:
  enum class Screen { Connecting, MainMenu, PartySelect, LoadMenu, Movie, Waiting, InGame };

  explicit Client(ClientConfig cfg);
  ~Client();
  int run();

private:
  void handleMessage(const hznet::FrameDecoder::Frame& f);
  void enterScene(const hznet::S2C_SceneEnter& m);
  void leaveScene();
  void queueFrames(const hznet::S2C_SceneFrames& m);
  void stepQueued();
  void stepOne(const std::vector<hznet::Cmd>& cmds);
  void sendInput();
  hznet::InputState botInput();
  void pumpEvents();
  void render();
  void notice(const std::string& text, SDL_Color color);
  void showMainMenu();
  void openMenu(RunTickClass* menu);
  void primeHeldInput();
  void runMenu();
  void autoStart();
  bool automated() const { return cfg_.headless || !cfg_.newTeam.empty() || cfg_.loadTeam >= 0; }
  void requestNewTeam(const std::vector<uint8_t>& ids);
  void requestLoadTeam(int slot);

  ClientConfig cfg_;
  NetClient net_;
  Chat chat_;
  bool quit_ = false;
  int exitCode_ = 0;

  uint32_t playerId_ = 0;
  Screen screen_ = Screen::Connecting;
  std::unique_ptr<RunTickClass> menu_; // the start menu, the party screen, the load screen or a movie
  bool menuFresh_ = false;
  uint32_t lastDrawnEpoch_ = 0; // scene the game windows last drew (0: something else was on screen)
  hznet::S2C_TeamList teams_;
  bool autoStarted_ = false;
  hznet::InputState lastFocused_;
  std::unique_ptr<mp::SceneSim> sim_;
  uint32_t epoch_ = 0;
  std::deque<std::vector<hznet::Cmd>> queued_; // frames for ticks sim_->tick()+1, +2, ...
  bool resyncRequested_ = false;

  hznet::InputState lastSent_;
  bool sentAny_ = false;
  uint32_t inputSeq_ = 0;
  int32_t cursorX_ = 320;
  int32_t cursorY_ = 240;

  // statistics (printed by bots and on exit)
  uint64_t ticksRun_ = 0;
  uint32_t desyncs_ = 0;
  uint32_t scenesEntered_ = 0;
  bool saidHello_ = false;
  std::mt19937 botRng_;
  hznet::InputState botState_;
  std::vector<mp::GateInfo> botTarget_;
  std::string botTargetScene_;
  int32_t botLastX_ = -1;
  int32_t botLastY_ = -1;
  int botStuck_ = 0;
  int botWander_ = 0;
};

} // namespace hzclient
