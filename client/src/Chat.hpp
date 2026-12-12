// Chat log and input line, drawn over the game picture (SDL debug font, ASCII).
//
// Three channels: Global (the server announces who logs in and out), Local (players in your scene) and
// Private (one player, wherever they are). Enter opens the input line, Enter sends, Escape cancels.
// Plain text goes to Local; "/w name text" to one player, "/r text" answers the last one who wrote to
// you, "/who" lists who is online and where.
#pragma once

#include <cstdint>
#include <deque>
#include <string>
#include <vector>
#include <SDL3/SDL.h>
#include "hznet/Messages.hpp"

namespace hzclient {

class Chat {
public:
  struct Outgoing {
    hznet::ChatChannel channel;
    std::string target;
    std::string text;
  };

  void addLine(const std::string& text, SDL_Color color);
  void addMessage(const hznet::S2C_Chat& m);
  void setPresence(const hznet::S2C_Presence& p) { presence_ = p; }
  void setStatus(const std::string& status) { status_ = status; }
  void setOwnName(const std::string& name) { ownName_ = name; }

  bool typing() const { return typing_; }
  // Handles keyboard/text events; returns true if the event was used by the chat.
  bool handleEvent(const SDL_Event& e, SDL_Window* window);
  // Messages the player finished typing.
  std::vector<Outgoing> takeOutgoing();

  void render(SDL_Renderer* r, const SDL_FRect& gameDst);

private:
  struct Line {
    std::string text;
    SDL_Color color;
    uint64_t timeMs;
  };
  void submit();

  std::deque<Line> lines_;
  bool typing_ = false;
  std::string input_;
  std::vector<Outgoing> outgoing_;
  hznet::S2C_Presence presence_;
  std::string status_;
  std::string ownName_;
  std::string lastPrivateFrom_;
};

} // namespace hzclient
