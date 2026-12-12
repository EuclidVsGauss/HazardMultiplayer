// hazard_server: the authoritative Hazard: Revenge multiplayer server.
//
//   hazard_server --data <dir with hazard.pak, visual.pak, music.pak> [--port 27960] [--saves saves]
//                 [--scene-reset 60] [--autosave 60] [--max-players 32] [--motd text] [--verbose]
#include <csignal>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include "Server.hpp"

static hzserver::Server* g_server = nullptr;

static void onSignal(int) {
  if (g_server != nullptr) {
    g_server->requestStop();
  }
}

static void usage(const char* argv0) {
  fprintf(stderr,
          "usage: %s --data <dir> [options]\n"
          "  --data <dir>         directory with hazard.pak, visual.pak and music.pak\n"
          "  --port <n>           TCP port (default %u)\n"
          "  --saves <dir>        profile directory (default ./saves)\n"
          "  --scene-reset <s>    seconds an empty scene is kept before it is reset (default 60, 0 = at once)\n"
          "  --autosave <s>       seconds between profile saves (default 60)\n"
          "  --max-players <n>    (default 32)\n"
          "  --motd <text>        message shown on login\n"
          "  --verbose\n",
          argv0, hznet::kDefaultPort);
}

int main(int argc, char** argv) {
  hzserver::ServerConfig cfg;
  bool haveData = false;
  for (int i = 1; i < argc; i++) {
    std::string a = argv[i];
    auto next = [&]() -> const char* {
      if (i + 1 >= argc) {
        usage(argv[0]);
        exit(2);
      }
      return argv[++i];
    };
    if (a == "--data") {
      cfg.dataDir = next();
      haveData = true;
    }
    else if (a == "--port") {
      cfg.port = (uint16_t)atoi(next());
    }
    else if (a == "--saves") {
      cfg.saveDir = next();
    }
    else if (a == "--scene-reset") {
      cfg.sceneResetSeconds = atoi(next());
    }
    else if (a == "--autosave") {
      cfg.autosaveSeconds = atoi(next());
    }
    else if (a == "--max-players") {
      cfg.maxPlayers = (size_t)atoi(next());
    }
    else if (a == "--motd") {
      cfg.motd = next();
    }
    else if (a == "--verbose") {
      cfg.verbose = true;
    }
    else {
      usage(argv[0]);
      return 2;
    }
  }
  if (!haveData) {
    usage(argv[0]);
    return 2;
  }
  setvbuf(stdout, nullptr, _IOLBF, 0);
  signal(SIGPIPE, SIG_IGN);

  hzserver::Server server(cfg);
  std::string error;
  if (!server.start(error)) {
    fprintf(stderr, "hazard_server: %s\n", error.c_str());
    return 1;
  }
  g_server = &server;
  signal(SIGINT, onSignal);
  signal(SIGTERM, onSignal);
  server.run();
  return 0;
}
