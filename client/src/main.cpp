// hazard_client: Hazard: Revenge, multiplayer.
//
//   hazard_client --name <name> [--password <pw>] [--server host[:port]] [--data <dir>]
//                 [--import-save <hazard.sav> [--slot n]] [--fullscreen]
//   test/bot options: --headless --bot --duration <s> --say <text> --verbose
#include <cstdio>
#include <cstdlib>
#include <cctype>
#include <cstring>
#include <csignal>
#include <string>
#include "Client.hpp"

static void usage(const char* argv0) {
  fprintf(stderr,
          "usage: %s --name <name> [options]\n"
          "  --server <host[:port]>   server address (default 127.0.0.1:%u)\n"
          "  --password <pw>          protects the profile; set on first login\n"
          "  --data <dir>             directory with hazard.pak, visual.pak and music.pak (default .)\n"
          "  --import-save <file>     add a team made from a single-player hazard.sav slot\n"
          "  --slot <n>               save slot to import (default 0)\n"
          "  --new-team <a,b>         skip the menus: start a new team (e.g. doviche,shasha)\n"
          "  --load-team <n>          skip the menus: continue team slot n\n"
          "  --fullscreen\n"
          "  --headless               no window and no sound\n"
          "  --bot                    play by clicking around on its own\n"
          "  --duration <s>           leave after this many seconds\n"
          "  --say <text>             chat message to send after joining\n"
          "  --verbose\n"
          "In game: Enter opens chat (scene; /w name to one player, /r reply, /who), everything else as in the game.\n",
          argv0, hznet::kDefaultPort);
}

int main(int argc, char** argv) {
  hzclient::ClientConfig cfg;
  for (int i = 1; i < argc; i++) {
    std::string a = argv[i];
    auto next = [&]() -> const char* {
      if (i + 1 >= argc) {
        usage(argv[0]);
        exit(2);
      }
      return argv[++i];
    };
    if (a == "--name") {
      cfg.name = next();
    }
    else if (a == "--password") {
      cfg.password = next();
    }
    else if (a == "--server") {
      std::string s = next();
      size_t colon = s.rfind(':');
      if (colon != std::string::npos && s.find(':') == colon) {
        cfg.host = s.substr(0, colon);
        cfg.port = (uint16_t)atoi(s.c_str() + colon + 1);
      }
      else {
        cfg.host = s;
      }
    }
    else if (a == "--data") {
      cfg.dataDir = next();
    }
    else if (a == "--import-save") {
      cfg.importSave = next();
    }
    else if (a == "--new-team") {
      // e.g. --new-team doviche,shasha (names or ids 0-9)
      std::string list = next();
      const char* names[10] = {"rick", "armi", "balon", "meil", "enlike", "aris", "shasha", "doviche", "varcu", "snaik"};
      size_t pos = 0;
      while (pos <= list.size()) {
        size_t comma = list.find(',', pos);
        std::string item = list.substr(pos, comma == std::string::npos ? std::string::npos : comma - pos);
        for (char& ch : item) {
          ch = (char)tolower((unsigned char)ch);
        }
        int id = -1;
        for (int k = 0; k < 10; k++) {
          if (item == names[k]) {
            id = k;
          }
        }
        if (id < 0 && !item.empty() && isdigit((unsigned char)item[0])) {
          id = atoi(item.c_str());
        }
        if (id < 0 || id > 9) {
          fprintf(stderr, "unknown character '%s'\n", item.c_str());
          return 2;
        }
        cfg.newTeam.push_back((uint8_t)id);
        if (comma == std::string::npos) {
          break;
        }
        pos = comma + 1;
      }
    }
    else if (a == "--load-team") {
      cfg.loadTeam = atoi(next());
    }
    else if (a == "--slot") {
      cfg.importSlot = atoi(next());
    }
    else if (a == "--fullscreen") {
      cfg.fullscreen = true;
    }
    else if (a == "--windowed" || a == "--window") {
      cfg.fullscreen = false;
    }
    else if (a == "--headless") {
      cfg.headless = true;
    }
    else if (a == "--bot") {
      cfg.bot = true;
    }
    else if (a == "--duration") {
      cfg.durationSeconds = atof(next());
    }
    else if (a == "--say") {
      cfg.sayOnJoin = next();
    }
    else if (a == "--verbose") {
      cfg.verbose = true;
    }
    else {
      usage(argv[0]);
      return 2;
    }
  }
  if (cfg.name.empty()) {
    usage(argv[0]);
    return 2;
  }
  setvbuf(stdout, nullptr, _IOLBF, 0);
  signal(SIGPIPE, SIG_IGN);
  hzclient::Client client(cfg);
  return client.run();
}
