#include "Client.hpp"

#include <algorithm>
#include <cctype>
#include <chrono>
#include <cstdio>
#include <functional>
#include <thread>
#include <sdl3/win2sdl.h>
#include "HazardClasses/CoreLoadSavedGames.hpp"
#include "HazardClasses/CoreMovieClass.hpp"
#include "HazardClasses/CoreStartMenu.hpp"
#include "HazardClasses/MusicObject.hpp"
#include "PartySelect.hpp"
#include "HazardFunctions.hpp"
#include "HazardGlobals.hpp"
#include "HazardStructs/IntegerVirtualKeyPair.hpp"

extern void (*g_mpOverlayHook)(SDL_Renderer*, const SDL_FRect&);

namespace hzclient {

using namespace hznet;

static Chat* g_overlayChat = nullptr;
static std::string teamDescription(const TeamSummary& t);

static std::string g_screenshotFile; // set for one frame by the MP_SCREENSHOT debug option

static void overlayHook(SDL_Renderer* r, const SDL_FRect& gameDst) {
  if (g_overlayChat != nullptr) {
    g_overlayChat->render(r, gameDst);
  }
  if (!g_screenshotFile.empty()) {
    if (SDL_Surface* shot = SDL_RenderReadPixels(r, nullptr)) {
      SDL_SaveBMP(shot, g_screenshotFile.c_str());
      SDL_DestroySurface(shot);
    }
    g_screenshotFile.clear();
  }
}

Client::Client(ClientConfig cfg) : cfg_(std::move(cfg)), botRng_((uint32_t)std::hash<std::string>()(cfg_.name)) { chat_.setOwnName(cfg_.name); }

Client::~Client() {
  g_mpOverlayHook = nullptr;
  g_overlayChat = nullptr;
}

void Client::notice(const std::string& text, SDL_Color color) {
  chat_.addLine(text, color);
  if (cfg_.headless || cfg_.verbose) {
    printf("[%s] %s\n", cfg_.name.c_str(), text.c_str());
  }
}

int Client::run() {
  mp::EngineOptions opt;
  opt.dataDir = cfg_.dataDir;
  opt.headless = cfg_.headless;
  opt.fullscreen = cfg_.fullscreen;
  opt.loadSounds = true;
  std::string error;
  std::string savePath = cfg_.importSave;
  if (!savePath.empty() && savePath[0] != '/') {
    char cwd[4096];
    if (getcwd(cwd, sizeof(cwd)) != nullptr) {
      savePath = std::string(cwd) + "/" + savePath;
    }
  }
  if (!mp::initEngine(opt, error)) {
    fprintf(stderr, "hazard_client: %s\n", error.c_str());
    return 1;
  }
  if (!cfg_.headless) {
    g_overlayChat = &chat_;
    g_mpOverlayHook = overlayHook;
  }

  chat_.setStatus("Connecting to " + cfg_.host + "...");
  render();
  if (!net_.connect(cfg_.host, cfg_.port, error)) {
    fprintf(stderr, "hazard_client: cannot connect to %s:%u: %s\n", cfg_.host.c_str(), cfg_.port, error.c_str());
    return 1;
  }
  C2S_Hello hello;
  hello.engineFingerprint = mp::engineFingerprint();
  hello.name = cfg_.name;
  hello.password = cfg_.password;
  if (!savePath.empty()) {
    std::string desc;
    if (!mp::readSaveSlot(savePath, cfg_.importSlot, hello.importSave, desc)) {
      fprintf(stderr, "hazard_client: slot %d of %s is empty or unreadable\n", cfg_.importSlot, savePath.c_str());
      return 1;
    }
    printf("importing save slot %d: %s\n", cfg_.importSlot, desc.c_str());
  }
  net_.send(hello);
  chat_.setStatus("Logging in as " + cfg_.name + "...");

  using Clock = std::chrono::steady_clock;
  const auto period = std::chrono::microseconds(1000000 / kDefaultTickRate);
  auto start = Clock::now();
  auto next = start;
  auto lastPing = start;
  auto lastReport = start;
  while (!quit_) {
    pumpEvents();
    std::vector<FrameDecoder::Frame> frames;
    bool alive = net_.poll(frames);
    for (const auto& f : frames) {
      handleMessage(f);
    }
    if (!alive && !quit_) {
      notice("Connection to the server lost.", SDL_Color{255, 120, 120, 255});
      if (exitCode_ == 0) {
        exitCode_ = 3;
      }
      quit_ = true;
      break;
    }

    for (const Chat::Outgoing& o : chat_.takeOutgoing()) {
      C2S_Chat c;
      c.channel = o.channel;
      c.target = o.target;
      c.text = o.text;
      net_.send(c);
    }

    bool enginePaced = false;
    if (screen_ == Screen::MainMenu || screen_ == Screen::PartySelect || screen_ == Screen::LoadMenu || screen_ == Screen::Movie) {
      runMenu(); // the engine's menus pace themselves (GetTickCountsAndAsyncStates) and draw themselves
      enginePaced = true;
    }
    if (sim_) {
      sendInput();
      stepQueued();
      if (!cfg_.headless && sim_->hasPlayer(playerId_)) {
        sim_->updateLocalMusic(playerId_);
        PtrMusicObject->UpdateSoundBuffer();
      }
      if (!saidHello_ && !cfg_.sayOnJoin.empty() && sim_->hasPlayer(playerId_)) {
        saidHello_ = true;
        C2S_Chat c;
        c.channel = ChatChannel::Local;
        c.text = cfg_.sayOnJoin;
        net_.send(c);
      }
    }
    if (!enginePaced) {
      render();
    }
    // MP_SCREENSHOT=<file prefix>, MP_SCREENSHOT_EVERY=<frames>: save the picture now and then (debugging).
    static const char* shotPrefix = getenv("MP_SCREENSHOT");
    static uint64_t frameNo = 0;
    static int shotIndex = 0;
    uint64_t every = getenv("MP_SCREENSHOT_EVERY") ? (uint64_t)atol(getenv("MP_SCREENSHOT_EVERY")) : 450;
    if (shotPrefix != nullptr && ++frameNo % every == 0) {
      g_screenshotFile = std::string(shotPrefix) + std::to_string(shotIndex++) + ".bmp";
    }

    auto now = Clock::now();
    if (now - lastPing > std::chrono::seconds(5)) {
      lastPing = now;
      C2S_Ping p;
      p.nonce = (uint32_t)ticksRun_;
      p.clientTimeMs = (uint64_t)std::chrono::duration_cast<std::chrono::milliseconds>(now - start).count();
      net_.send(p);
    }
    if ((cfg_.headless || cfg_.verbose) && now - lastReport > std::chrono::seconds(5)) {
      lastReport = now;
      int32_t x = -1, y = -1;
      if (sim_) {
        sim_->playerPosition(playerId_, x, y);
      }
      std::string others;
      if (sim_) {
        for (uint32_t id : sim_->playerIds()) {
          if (id != playerId_) {
            mp::PlayerContext* o = sim_->player(id);
            others += " " + o->name + (sim_->isViewing(id) ? "" : "(waiting members)");
          }
        }
      }
      printf("[%s] scene %s tick %u, queued %zu, party at (%d,%d), desyncs %u, also here:%s\n", cfg_.name.c_str(), sim_ ? sim_->name().c_str() : "-",
             sim_ ? sim_->tick() : 0, queued_.size(), x, y, desyncs_, others.empty() ? " -" : others.c_str());
    }
    if (cfg_.durationSeconds > 0 && now - start > std::chrono::duration<double>(cfg_.durationSeconds)) {
      net_.send(C2S_Goodbye());
      quit_ = true;
    }

    next += period;
    now = Clock::now();
    if (enginePaced) {
      next = now;
    }
    else if (next > now) {
      std::this_thread::sleep_for(next - now);
    }
    else if (now - next > std::chrono::milliseconds(500)) {
      next = now;
    }
  }
  net_.flush();
  printf("[%s] done: %llu ticks simulated, %u scenes entered, %u desyncs\n", cfg_.name.c_str(), (unsigned long long)ticksRun_, scenesEntered_, desyncs_);
  return exitCode_;
}

void Client::handleMessage(const FrameDecoder::Frame& f) {
  switch ((MsgType)f.type) {
  case MsgType::S2C_Welcome: {
    S2C_Welcome m;
    if (decodePayload(f.payload, m)) {
      playerId_ = m.playerId;
      if (m.tickRate != kDefaultTickRate) {
        notice("The server runs at a different tick rate; expect trouble.", SDL_Color{255, 160, 160, 255});
      }
      notice(m.motd, SDL_Color{255, 220, 120, 255});
      chat_.setStatus("");
    }
    break;
  }
  case MsgType::S2C_Reject: {
    S2C_Reject m;
    if (decodePayload(f.payload, m)) {
      fprintf(stderr, "hazard_client: the server refused the login: %s\n", m.reason.c_str());
    }
    exitCode_ = 2;
    quit_ = true;
    break;
  }
  case MsgType::S2C_Kick: {
    S2C_Kick m;
    if (decodePayload(f.payload, m)) {
      printf("[%s] %s\n", cfg_.name.c_str(), m.reason.c_str());
    }
    quit_ = true;
    break;
  }
  case MsgType::S2C_SceneEnter: {
    S2C_SceneEnter m;
    if (decodePayload(f.payload, m)) {
      menu_.reset();
      screen_ = Screen::InGame;
      enterScene(m);
    }
    break;
  }
  case MsgType::S2C_TeamList: {
    S2C_TeamList m;
    if (decodePayload(f.payload, m)) {
      teams_ = m;
      if (automated()) {
        if (!autoStarted_) {
          autoStart();
        }
        else if (screen_ == Screen::Waiting || screen_ == Screen::Connecting) {
          printf("[%s] the server did not start the team; leaving\n", cfg_.name.c_str());
          exitCode_ = 4;
          quit_ = true;
        }
      }
      else if (screen_ == Screen::Connecting || screen_ == Screen::Waiting) {
        showMainMenu();
        // MP_DEBUG_SCREEN=party|load opens that screen at once; MP_DEBUG_PICK=7,6 preselects characters.
        const char* dbg = getenv("MP_DEBUG_SCREEN");
        if (dbg != nullptr && std::string(dbg) == "party") {
          menu_.reset();
          PartySelectScreen* ps = new PartySelectScreen();
          if (const char* pick = getenv("MP_DEBUG_PICK")) {
            std::vector<uint8_t> ids;
            for (const char* q = pick; *q != '\0'; q++) {
              if (isdigit((unsigned char)*q)) {
                ids.push_back((uint8_t)(*q - '0'));
              }
            }
            ps->preselect(ids);
          }
          openMenu(ps);
          screen_ = Screen::PartySelect;
        }
        else if (dbg != nullptr && std::string(dbg) == "load") {
          std::vector<std::pair<std::string, std::string>> slots;
          for (const TeamSummary& t : teams_.teams) {
            slots.emplace_back(teamDescription(t), t.sceneName);
          }
          mp::setLoadScreenSlots(slots);
          menu_.reset();
          openMenu(new CoreLoadSavedGames());
          screen_ = Screen::LoadMenu;
        }
      }
    }
    break;
  }
  case MsgType::S2C_SceneFrames: {
    S2C_SceneFrames m;
    if (decodePayload(f.payload, m)) {
      queueFrames(m);
    }
    break;
  }
  case MsgType::S2C_SceneLeave: {
    S2C_SceneLeave m;
    if (decodePayload(f.payload, m) && m.sceneEpoch == epoch_) {
      leaveScene();
      if (m.reason == LeaveReason::ReturnToMenu) {
        if (automated()) {
          quit_ = true;
        }
        else {
          screen_ = Screen::Connecting; // the team list follows and opens the main menu
          chat_.setStatus("");
        }
      }
      else {
        screen_ = Screen::Waiting;
        chat_.setStatus(m.nextScene.empty() ? "" : "Travelling to " + m.nextScene + "...");
      }
    }
    break;
  }
  case MsgType::S2C_Chat: {
    S2C_Chat m;
    if (decodePayload(f.payload, m)) {
      chat_.addMessage(m);
      if (cfg_.headless || cfg_.verbose) {
        printf("[%s] chat %s: %s\n", cfg_.name.c_str(), m.fromName.c_str(), m.text.c_str());
      }
    }
    break;
  }
  case MsgType::S2C_Presence: {
    S2C_Presence m;
    if (decodePayload(f.payload, m)) {
      chat_.setPresence(m);
    }
    break;
  }
  case MsgType::S2C_Notice: {
    S2C_Notice m;
    if (decodePayload(f.payload, m)) {
      notice(m.text, SDL_Color{255, 200, 120, 255});
    }
    break;
  }
  case MsgType::S2C_Desync: {
    S2C_Desync m;
    if (decodePayload(f.payload, m)) {
      desyncs_++;
      printf("[%s] server reports a desync at tick %u; rebuilding the scene\n", cfg_.name.c_str(), m.tick);
    }
    break;
  }
  case MsgType::S2C_Pong:
    break;
  default:
    break;
  }
}

void Client::enterScene(const S2C_SceneEnter& m) {
  auto t0 = std::chrono::steady_clock::now();
  leaveScene();
  chat_.setStatus("Loading " + m.sceneName + "...");
  render();

  mp::Runtime& rt = mp::Runtime::get();
  int32_t* flags = mp::worldFlags();
  for (int i = 0; i < 2048; i++) {
    flags[i] = 0;
  }
  for (const auto& f : m.initialFlags) {
    if (f.first < 2048) {
      flags[f.first] = f.second;
    }
  }
  epoch_ = m.sceneEpoch;
  sim_.reset(new mp::SceneSim(m.sceneEpoch, m.sceneName, m.rngSeed));

  // Fast-forward to where the server is: the history lists only ticks that had commands. Silently: the
  // sounds of all those ticks would otherwise start at once (and the last one would be heard).
  uint64_t mutedBefore = mp::mutedSoundCount();
  rt.replaying = true;
  size_t h = 0;
  static const std::vector<Cmd> none;
  for (uint32_t t = 1; t <= m.currentTick; t++) {
    if (h < m.history.size() && m.history[h].tick == t) {
      stepOne(m.history[h].cmds);
      h++;
    }
    else {
      stepOne(none);
    }
  }
  rt.replaying = false;
  queued_.clear();
  resyncRequested_ = false;
  sentAny_ = false;
  scenesEntered_++;
  chat_.setStatus("");
  C2S_SceneReady ready;
  ready.sceneEpoch = epoch_;
  net_.send(ready);
  long long ms = (long long)std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - t0).count();
  if (cfg_.headless || cfg_.verbose) {
    printf("[%s] entered %s (epoch %u) at tick %u, replayed in %lld ms, %llu sounds kept silent\n", cfg_.name.c_str(), m.sceneName.c_str(), m.sceneEpoch,
           m.currentTick, ms, (unsigned long long)(mp::mutedSoundCount() - mutedBefore));
  }
}

void Client::leaveScene() {
  sim_.reset();
  queued_.clear();
  epoch_ = 0;
}

void Client::queueFrames(const S2C_SceneFrames& m) {
  if (!sim_ || m.sceneEpoch != epoch_) {
    return;
  }
  uint32_t expected = sim_->tick() + (uint32_t)queued_.size() + 1;
  uint32_t t = m.firstTick;
  for (const auto& cmds : m.ticks) {
    if (t == expected) {
      queued_.push_back(cmds);
      expected++;
    }
    else if (t > expected && !resyncRequested_) {
      resyncRequested_ = true;
      C2S_RequestResync r;
      r.sceneEpoch = epoch_;
      r.reason = "missing frames " + std::to_string(expected) + ".." + std::to_string(t - 1);
      net_.send(r);
    }
    t++;
  }
}

void Client::stepOne(const std::vector<Cmd>& cmds) {
  // MP_DEBUG_DESYNC=<tick>: corrupt the local simulation once at that tick (tests desync recovery).
  static long debugDesyncTick = getenv("MP_DEBUG_DESYNC") ? atol(getenv("MP_DEBUG_DESYNC")) : -1;
  if (debugDesyncTick >= 0 && sim_->tick() + 1 == (uint32_t)debugDesyncTick && !mp::Runtime::get().replaying) {
    printf("[%s] MP_DEBUG_DESYNC: corrupting the local scene at tick %ld\n", cfg_.name.c_str(), debugDesyncTick);
    sim_->debugPerturb();
    debugDesyncTick = -1;
  }
  sim_->step(cmds);
  ticksRun_++;
  if (mp::PlayerContext* me = sim_->player(playerId_)) {
    me->isLocal = true;
  }
  uint32_t t = sim_->tick();
  if (t % kHashIntervalTicks == 0) {
    C2S_StateHash h;
    h.sceneEpoch = epoch_;
    h.tick = t;
    h.hash = sim_->hash();
    net_.send(h);
  }
}

void Client::stepQueued() {
  // Run one tick per frame; when frames pile up (network hiccup, slow machine) catch up but keep one in
  // reserve so the next gap does not stall the picture at once.
  size_t n = queued_.size();
  size_t steps = n == 0 ? 0 : (n > 3 ? n - 1 : 1);
  steps = std::min<size_t>(steps, 240);
  for (size_t i = 0; i < steps && sim_; i++) {
    std::vector<Cmd> cmds = std::move(queued_.front());
    queued_.pop_front();
    stepOne(cmds);
  }
}

InputState Client::botInput() {
  // Travel bot: every 40 ticks press "1" (select the leader, which centres the camera on it), then click
  // towards a gate of the current scene; on screen, the click lands on the gate and the party walks
  // through it. Scenes without gates get random clicks.
  uint32_t t = sim_ ? sim_->tick() : 0;
  if (botTarget_.empty() || botTargetScene_ != sim_->name()) {
    botTargetScene_ = sim_->name();
    botTarget_ = mp::sceneGates(botTargetScene_);
    if (!botTarget_.empty()) {
      std::uniform_int_distribution<size_t> pick(0, botTarget_.size() - 1);
      size_t i = pick(botRng_);
      botTarget_ = {botTarget_[i]};
      if (cfg_.verbose || cfg_.headless) {
        printf("[%s] bot heads for the gate to %s in %s\n", cfg_.name.c_str(), botTarget_[0].target.c_str(), botTargetScene_.c_str());
      }
    }
  }
  uint32_t phase = t % 40;
  if (phase == 0) {
    // Stuck (an obstacle between the party and the gate): wander randomly for a few rounds.
    int32_t x = -1, y = -1;
    sim_->playerPosition(playerId_, x, y);
    if (x == botLastX_ && y == botLastY_) {
      botStuck_++;
    }
    else {
      botStuck_ = 0;
    }
    botLastX_ = x;
    botLastY_ = y;
    if (botStuck_ >= 3) {
      botWander_ = 4;
      botStuck_ = 0;
    }
    else if (botWander_ > 0) {
      botWander_--;
    }
  }
  InputState in = botState_;
  in.mouse = 0;
  in.keys = 0;
  if (phase < 2) {
    // Mostly "1" (select the leader; the others wait where they are when it walks through a gate);
    // now and then "2", which jumps to the second member if it waits in another scene.
    // After "2", leave the keys alone for a while (pressing "1" would go straight back to the leader).
    uint32_t cycle = t % 1200;
    in.keys = cycle < 40 ? Key_2 : (cycle < 640 ? 0 : Key_1);
  }
  else if (phase == 6 || phase == 7) {
    int32_t camX = 0, camY = 0;
    if (botWander_ == 0 && !botTarget_.empty() && sim_->playerCamera(playerId_, camX, camY)) {
      const mp::GateInfo& g = botTarget_[0];
      int32_t gx = ((g.x1 + g.x2) / 2) * 16 + 8;
      int32_t gy = ((g.y1 + g.y2) / 2) * 16 + 8;
      int32_t sx = gx - camX + 145;
      int32_t sy = gy - camY;
      sx = std::max(150, std::min(630, sx));
      sy = std::max(8, std::min(470, sy));
      in.cursorX = (int16_t)sx;
      in.cursorY = (int16_t)sy;
    }
    else {
      std::uniform_int_distribution<int> dx(170, 620), dy(20, 460);
      in.cursorX = (int16_t)dx(botRng_);
      in.cursorY = (int16_t)dy(botRng_);
    }
    in.mouse = phase == 6 ? Mouse_Left : 0;
    if (phase == 6) {
      botState_.cursorX = in.cursorX;
      botState_.cursorY = in.cursorY;
    }
    else {
      in.cursorX = botState_.cursorX;
      in.cursorY = botState_.cursorY;
    }
  }
  return in;
}

void Client::sendInput() {
  if (!sim_ || !sim_->hasPlayer(playerId_)) {
    return;
  }
  InputState in;
  if (cfg_.bot) {
    in = botInput();
  }
  else {
    in = mp::sampleLocalInput();
    cursorX_ = in.cursorX;
    cursorY_ = in.cursorY;
    bool focused = g_mainWindow != nullptr && (SDL_GetWindowFlags(g_mainWindow) & SDL_WINDOW_INPUT_FOCUS) != 0;
    if (focused) {
      lastFocused_ = in;
    }
    else {
      // Another window has the mouse. SDL then reports a position clamped to this window's edge, which
      // would scroll the camera and (before the per-player click state) cancelled other players' clicks.
      // Keep the cursor where it was and release everything.
      in = lastFocused_;
      in.mouse = 0;
      in.keys = 0;
      cursorX_ = in.cursorX;
      cursorY_ = in.cursorY;
    }
    if (chat_.typing()) {
      in.keys = 0; // typed letters are chat, not game keys
    }
  }
  if (sentAny_ && in == lastSent_) {
    return;
  }
  C2S_Input m;
  m.sceneEpoch = epoch_;
  m.seq = inputSeq_++;
  m.input = in;
  net_.send(m);
  lastSent_ = in;
  sentAny_ = true;
}

void Client::pumpEvents() {
  SDL_Event e;
  while (SDL_PollEvent(&e)) {
    if (e.type == SDL_EVENT_QUIT) {
      net_.send(C2S_Goodbye());
      quit_ = true;
      continue;
    }
    chat_.handleEvent(e, g_mainWindow);
  }
}

void Client::openMenu(RunTickClass* menu) {
  lastDrawnEpoch_ = 0; // the menus draw over (and fade) the whole screen
  menu_.reset();
  menu_.reset(menu);
  menuFresh_ = true;
}

// Buttons and keys that are held when a menu opens are not presses on it. The click that left the game
// ("Quit Game" in the game menu) is often still held when the main menu appears, and the main menu would
// take it as a click on whatever lies under the cursor ("New Game"). The menus read the engine's input
// history (GetTickCountsAndAsyncStates), so mark what is held now as held in the previous tick too.
void Client::primeHeldInput() {
  uint32_t left = GetAsyncKeyState(VK_LBUTTON) != 0 ? 1u : 0u;
  uint32_t right = GetAsyncKeyState(VK_RBUTTON) != 0 ? 1u : 0u;
  MouseInput = (left | (right << 1)) * 0x11;
  MouseButtonClick = (int32_t)MouseInput;
  for (uint32_t i = 0; i < 22; i++) {
    int32_t idx = InputCodes[i].index;
    InputStates128[idx] = GetAsyncKeyState(InputCodes[i].virtualKey) != 0 ? 0x11 : 0;
  }
}

void Client::showMainMenu() {
  menu_.reset();
  openMenu(new CoreStartMenu());
  screen_ = Screen::MainMenu;
  chat_.setStatus("");
}

void Client::requestNewTeam(const std::vector<uint8_t>& ids) {
  C2S_NewTeam m;
  m.characters = ids;
  net_.send(m);
  menu_.reset();
  screen_ = Screen::Waiting;
  chat_.setStatus("Creating your team...");
}

void Client::requestLoadTeam(int slot) {
  C2S_LoadTeam m;
  m.slot = (uint8_t)slot;
  net_.send(m);
  menu_.reset();
  screen_ = Screen::Waiting;
  chat_.setStatus("Loading your team...");
}

void Client::autoStart() {
  autoStarted_ = true;
  if (!cfg_.newTeam.empty()) {
    requestNewTeam(cfg_.newTeam);
  }
  else if (cfg_.loadTeam >= 0) {
    requestLoadTeam(cfg_.loadTeam);
  }
  else if (!teams_.teams.empty()) {
    requestLoadTeam(0);
  }
  else {
    requestNewTeam({0, 1});
  }
}

// The load screen shows a team as "Rick 3 Armi 2 K-F01" (first two members with their level, the scene).
static std::string teamDescription(const TeamSummary& t) {
  std::string d;
  for (size_t i = 0; i < t.characters.size() && i < 2; i++) {
    std::string n = mp::characterDisplayName(t.characters[i].first);
    d += n.substr(0, 4) + " " + std::to_string(t.characters[i].second) + " ";
  }
  if (t.characters.size() > 2) {
    d += "+" + std::to_string(t.characters.size() - 2) + " ";
  }
  for (char ch : t.sceneName) {
    d += (char)toupper((unsigned char)ch);
  }
  if (d.size() > 21) {
    d.resize(21);
  }
  return d;
}

void Client::runMenu() {
  if (menuFresh_) {
    primeHeldInput();
    menuFresh_ = false;
  }
  int32_t r = menu_->runTick();
  switch (screen_) {
  case Screen::MainMenu:
    // CoreStartMenu: 1 new game, 2 load game, 3 exit, 4 the opening movie.
    if (r == 1) {
      menu_.reset();
      openMenu(new PartySelectScreen());
      screen_ = Screen::PartySelect;
    }
    else if (r == 2) {
      std::vector<std::pair<std::string, std::string>> slots;
      for (const TeamSummary& t : teams_.teams) {
        slots.emplace_back(teamDescription(t), t.sceneName);
      }
      mp::setLoadScreenSlots(slots);
      menu_.reset();
      openMenu(new CoreLoadSavedGames());
      screen_ = Screen::LoadMenu;
    }
    else if (r == 3) {
      net_.send(C2S_Goodbye());
      quit_ = true;
    }
    else if (r == 4) {
      menu_.reset();
      openMenu(new CoreMovieClass(0));
      screen_ = Screen::Movie;
    }
    break;
  case Screen::PartySelect:
    if (r == PartySelectScreen::Back) {
      showMainMenu();
    }
    else if (r == PartySelectScreen::Confirmed) {
      std::vector<uint8_t> ids = static_cast<PartySelectScreen*>(menu_.get())->chosen();
      requestNewTeam(ids);
    }
    break;
  case Screen::LoadMenu:
    // CoreLoadSavedGames: 2 running, 1 back, 0 a slot was picked.
    if (r == 1) {
      showMainMenu();
    }
    else if (r == 0) {
      int slot = static_cast<CoreLoadSavedGames*>(menu_.get())->initiallyMax;
      if (slot >= 0 && slot < (int)teams_.teams.size()) {
        requestLoadTeam(slot);
      }
      else {
        showMainMenu();
      }
    }
    break;
  case Screen::Movie:
    if (r == 0) {
      showMainMenu();
    }
    break;
  default:
    break;
  }
}

void Client::render() {
  if (cfg_.headless) {
    return;
  }
  if (sim_) {
    // The game windows only copy what changed since their last frame to the screen
    // (GameWindow::RenderWithDirectDrawSurface). They live as long as the client, while the menus in
    // between fade the screen to black and other scenes draw other things; so redraw everything once
    // when the game picture comes back (PauseState > 0 forces a full copy, as after the pause
    // key or a lost surface). Without it the unchanged sidebar stayed black until the cursor passed.
    if (epoch_ != lastDrawnEpoch_) {
      PauseState = 2;
      lastDrawnEpoch_ = epoch_;
    }
    sim_->drawLocal(playerId_, cursorX_, cursorY_);
    return;
  }
  // No scene: a plain screen with the status line and the chat.
  SDL_Renderer* r = g_mainRenderer;
  if (r == nullptr) {
    r = GetSDLRenderer(DirectDrawObject);
  }
  if (r == nullptr || g_mainWindow == nullptr) {
    return;
  }
  int w = 640, h = 480;
  SDL_GetWindowSize(g_mainWindow, &w, &h);
  float scale = std::min((float)w / 640.0f, (float)h / 480.0f);
  SDL_FRect dst{(w - 640 * scale) * 0.5f, (h - 480 * scale) * 0.5f, 640 * scale, 480 * scale};
  SDL_SetRenderDrawColor(r, 0, 0, 0, 255);
  SDL_RenderClear(r);
  chat_.render(r, dst);
  SDL_RenderPresent(r);
}

} // namespace hzclient
