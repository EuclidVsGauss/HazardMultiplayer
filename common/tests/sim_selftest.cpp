// Determinism self-test for the multiplayer runtime.
//
//   hazard_sim_selftest <data dir> [ticks]
//
// Builds the new-game party, then runs the start scene with two players and scripted input three times:
//   A and B: the scene alone, twice (plain repeatability);
//   C: like the server, interleaved with a second copy of the scene sharing the world flags;
//   D: like a client, the scene alone replaying the commands C executed (incl. forwarded flag changes).
// A must equal B and C must equal D tick by tick.
#include <cstdio>
#include <cstdlib>
#include <string>
#include <vector>
#include "mp/MpRuntime.hpp"

using namespace mp;

static std::vector<uint8_t> g_snapshot;
static std::string g_scene;
static int32_t g_x, g_y;

static std::vector<hznet::Cmd> scriptedCmds(uint32_t tick, int variant) {
  std::vector<hznet::Cmd> cmds;
  if (tick == 1) {
    cmds.push_back(hznet::Cmd::makeJoin(1, "alice", g_x, g_y, g_snapshot));
    cmds.push_back(hznet::Cmd::makeJoin(2, "bob", g_x + 2, g_y + 1, g_snapshot));
  }
  // Mouse: click somewhere in the view every 60 ticks, the other player 30 ticks later.
  for (uint32_t pid = 1; pid <= 2; pid++) {
    uint32_t phase = (tick + (pid == 2 ? 30 : 0)) % 60;
    hznet::InputState in;
    int k = (int)((tick / 60 + pid * 7 + variant * 3) % 9);
    in.cursorX = (int16_t)(170 + k * 50);
    in.cursorY = (int16_t)(60 + ((k * 37) % 360));
    if (phase == 0) {
      in.mouse = hznet::Mouse_Left;
    }
    if (phase == 1 || phase == 0) {
      cmds.push_back(hznet::Cmd::makeInput(pid, in));
    }
    if (tick % 400 == 200 + pid) {
      in.keys = hznet::Key_Space;
      cmds.push_back(hznet::Cmd::makeInput(pid, in));
    }
    if (tick % 400 == 202 + pid) {
      in.keys = 0;
      cmds.push_back(hznet::Cmd::makeInput(pid, in));
    }
  }
  if (variant == 1 && tick == 300) {
    cmds.push_back(hznet::Cmd::makeLeave(2, hznet::LeaveReason::Disconnect));
  }
  return cmds;
}

int main(int argc, char** argv) {
  if (argc < 2) {
    fprintf(stderr, "usage: %s <data dir> [ticks]\n", argv[0]);
    return 2;
  }
  uint32_t ticks = argc > 2 ? (uint32_t)atoi(argv[2]) : 1500;
  EngineOptions opt;
  opt.dataDir = argv[1];
  opt.headless = true;
  opt.loadSounds = true;
  std::string err;
  if (!initEngine(opt, err)) {
    fprintf(stderr, "init failed: %s\n", err.c_str());
    return 1;
  }
  Runtime::get().isServer = true;
  resetWorldFlags();
  std::vector<int32_t> fresh;
  if (!buildNewGameSnapshot(g_snapshot, g_scene, g_x, g_y, &fresh)) {
    fprintf(stderr, "could not build the new-game party\n");
    return 1;
  }
  if (getenv("MP_KIT")) {
    StarterKit kit;
    buildStarterKit(kit);
    printf("%s", describeSnapshot(makeTeamSnapshot(kit, {0, 1, 2, 3, 4, 5, 6, 7, 8, 9})).c_str());
  }
  {
    // Regression test: player 1 clicks on the floor every 40 ticks while player 2 only rests its cursor on
    // the sidebar (what an unfocused client window reports). With one click state per scene, player 2's
    // UI phase cancelled player 1's click between press and release, so player 1 never moved.
    std::copy(fresh.begin(), fresh.end(), worldFlags());
    SceneSim* a = new SceneSim(20, g_scene, 99);
    int32_t x0 = -1, y0 = -1, moves = 0, lx = -1, ly = -1;
    for (uint32_t t = 1; t <= 600; t++) {
      std::vector<hznet::Cmd> cmds;
      if (t == 1) {
        cmds.push_back(hznet::Cmd::makeJoin(1, "alice", g_x, g_y, g_snapshot));
        cmds.push_back(hznet::Cmd::makeJoin(2, "bob", g_x + 2, g_y, g_snapshot));
        hznet::InputState side;
        side.cursorX = getenv("MP_CLICK_P2X") ? (int16_t)atoi(getenv("MP_CLICK_P2X")) : 60;
        side.cursorY = 300;
        cmds.push_back(hznet::Cmd::makeInput(2, side));
      }
      if (t > 20 && t % 40 == 0) {
        hznet::InputState in;
        in.cursorX = (int16_t)((t / 40) % 2 ? 370 : 270);
        in.cursorY = (int16_t)((t / 40) % 2 ? 208 : 134);
        in.mouse = hznet::Mouse_Left;
        cmds.push_back(hznet::Cmd::makeInput(1, in));
      }
      if (t > 20 && t % 40 == 1) {
        hznet::InputState in;
        in.cursorX = (int16_t)((t / 40) % 2 ? 370 : 270);
        in.cursorY = (int16_t)((t / 40) % 2 ? 208 : 134);
        cmds.push_back(hznet::Cmd::makeInput(1, in));
      }
      a->step(cmds);
      int32_t x, y;
      if (a->playerPosition(1, x, y)) {
        if (x0 < 0) {
          x0 = x;
          y0 = y;
        }
        if (x != lx || y != ly) {
          moves++;
        }
        lx = x;
        ly = y;
      }
    }
    printf("click test: alice started at (%d,%d), ended at (%d,%d), moved on %d ticks: %s\n", x0, y0, lx, ly, moves, moves > 1 ? "OK" : "FAILED");
    delete a;
    if (moves <= 1) {
      return 1;
    }
  }
  {
    // A member waiting alone in a scene nobody looks at (a presence) is still there: the en02 monsters
    // of k-f02 at (34,70) and (36,69) attack Armi standing next to them (she fights back, gains
    // experience, and falls like any party member).
    std::copy(fresh.begin(), fresh.end(), worldFlags());
    StarterKit kit;
    buildStarterKit(kit);
    SceneSim* k = new SceneSim(30, getenv("MP_SCENE") ? getenv("MP_SCENE") : "k-f02", 4242);
    hznet::Cmd c = hznet::Cmd::makeJoin(7, "dov", getenv("MP_PX") ? atoi(getenv("MP_PX")) : 34, getenv("MP_PY") ? atoi(getenv("MP_PY")) : 68, makeTeamSnapshot(kit, {(uint8_t)(getenv("MP_CHAR") ? atoi(getenv("MP_CHAR")) : 1)}));
    c.presence = getenv("MP_VIEWING") == nullptr;
    k->step({c});
    std::string before = describeSnapshot(k->snapshotPlayer(7));
    for (int i = 0; i < 900; i++) {
      k->step({});
      if (getenv("MP_TRACE") && i % atoi(getenv("MP_TRACE")) == 0) {
        printf("tick %d\n%s", i, k->describeUnits().c_str());
      }
    }
    std::string after = k->hasPlayer(7) ? describeSnapshot(k->snapshotPlayer(7)) : std::string("(gone)\n");
    printf("waiting member, nobody looking at the scene:\n  before: %s  after:  %s", before.substr(before.find('\n') + 1).c_str(),
           after.find('\n') != std::string::npos ? after.substr(after.find('\n') + 1).c_str() : after.c_str());
    delete k;
    if (after == before) {
      printf("waiting member test FAILED: nothing happened to it\n");
      return 1;
    }
  }
  printf("start scene %s at (%d,%d), snapshot %zu bytes\n", g_scene.c_str(), g_x, g_y, g_snapshot.size());

  std::vector<int32_t> flags0 = fresh;
  auto resetFlags = [&]() { std::copy(flags0.begin(), flags0.end(), worldFlags()); };

  // Server-like run: scene A and another scene O share the world flags and step alternately (A first).
  // Flag changes of one scene become SetWorldFlag commands for the other, exactly as the server forwards
  // them. Returns A's hashes and fills `framesA` with every command A executed.
  auto runServer = [&](bool withOther, std::vector<std::vector<hznet::Cmd>>& framesA) {
    std::vector<uint64_t> hashes;
    resetFlags();
    SceneSim* a = new SceneSim(10, g_scene, 12345);
    SceneSim* o = withOther ? new SceneSim(11, g_scene, 777) : nullptr;
    std::vector<int32_t> last(worldFlags(), worldFlags() + 2048);
    std::vector<hznet::Cmd> pendingA, pendingO;
    auto diffInto = [&](std::vector<hznet::Cmd>& out) {
      for (int i = 0; i < 2048; i++) {
        if (worldFlags()[i] != last[i]) {
          out.push_back(hznet::Cmd::makeFlag((uint16_t)i, worldFlags()[i]));
          last[i] = worldFlags()[i];
        }
      }
    };
    for (uint32_t t = 1; t <= ticks; t++) {
      std::vector<hznet::Cmd> cmds = pendingA;
      pendingA.clear();
      std::vector<hznet::Cmd> own = scriptedCmds(t, 0);
      cmds.insert(cmds.end(), own.begin(), own.end());
      a->step(cmds);
      framesA.push_back(cmds);
      hashes.push_back(a->hash());
      diffInto(pendingO);
      if (o != nullptr) {
        std::vector<hznet::Cmd> ocmds = pendingO;
        pendingO.clear();
        std::vector<hznet::Cmd> oown = scriptedCmds(t, 1);
        ocmds.insert(ocmds.end(), oown.begin(), oown.end());
        o->step(ocmds);
        diffInto(pendingA);
      }
      else {
        pendingO.clear();
      }
    }
    int32_t px = -1, py = -1;
    a->playerPosition(1, px, py);
    if (getenv("MP_DEBUG")) {
      printf("%s", a->describePlayer(1).c_str());
    }
    printf("  players %zu, alice at (%d,%d), final hash %016llx\n", a->playerIds().size(), px, py, (unsigned long long)hashes.back());
    delete a;
    delete o;
    return hashes;
  };

  // Client-like run: scene A alone, fed the recorded frames (including the forwarded flag changes).
  auto runClient = [&](const std::vector<std::vector<hznet::Cmd>>& frames) {
    std::vector<uint64_t> hashes;
    resetFlags();
    SceneSim* a = new SceneSim(10, g_scene, 12345);
    for (const auto& cmds : frames) {
      a->step(cmds);
      hashes.push_back(a->hash());
    }
    delete a;
    return hashes;
  };

  std::vector<std::vector<hznet::Cmd>> framesA, framesB, framesC;
  printf("run A: server, scene alone\n");
  std::vector<uint64_t> A = runServer(false, framesA);
  printf("run B: server, scene alone again\n");
  std::vector<uint64_t> B = runServer(false, framesB);
  printf("run C: server, scene interleaved with another scene\n");
  std::vector<uint64_t> C = runServer(true, framesC);
  printf("run D: client replaying C's frames for the scene alone\n");
  std::vector<uint64_t> D = runClient(framesC);
  size_t flagCmds = 0;
  for (const auto& f : framesC) {
    for (const auto& c : f) {
      flagCmds += c.type == hznet::CmdType::SetWorldFlag;
    }
  }
  printf("  %zu flag changes forwarded from the other scene\n", flagCmds);

  int failures = 0;
  for (uint32_t i = 0; i < ticks; i++) {
    if (A[i] != B[i]) {
      printf("MISMATCH A/B at tick %u\n", i + 1);
      failures++;
      break;
    }
  }
  for (uint32_t i = 0; i < ticks; i++) {
    if (C[i] != D[i]) {
      printf("MISMATCH C/D at tick %u: server %016llx client %016llx\n", i + 1, (unsigned long long)C[i], (unsigned long long)D[i]);
      failures++;
      break;
    }
  }
  int changes = 0;
  for (uint32_t i = 1; i < ticks; i++) {
    changes += A[i] != A[i - 1];
  }
  printf("%u ticks, %d hash changes, %s\n", ticks, changes, failures == 0 ? "DETERMINISTIC" : "NOT DETERMINISTIC");
  return failures == 0 ? 0 : 1;
}
