#include "Chat.hpp"

#include <algorithm>

namespace hzclient {

static constexpr size_t kMaxLines = 40;
static constexpr size_t kVisibleLines = 8;
static constexpr uint64_t kFadeMs = 12000;

void Chat::addLine(const std::string& text, SDL_Color color) {
  // Keep lines short enough for the view (the debug font is 8 px; the view is 495 px wide).
  const size_t width = 58;
  std::string rest = text;
  while (!rest.empty()) {
    size_t n = std::min(width, rest.size());
    lines_.push_back({rest.substr(0, n), color, SDL_GetTicks()});
    rest = rest.substr(n);
    if (!rest.empty()) {
      rest = "  " + rest;
    }
  }
  while (lines_.size() > kMaxLines) {
    lines_.pop_front();
  }
}

void Chat::addMessage(const hznet::S2C_Chat& m) {
  switch (m.channel) {
  case hznet::ChatChannel::Global:
    addLine("[Global] " + m.text, SDL_Color{255, 220, 120, 255});
    break;
  case hznet::ChatChannel::Local:
    addLine("[Local] " + m.fromName + ": " + m.text, SDL_Color{235, 235, 235, 255});
    break;
  case hznet::ChatChannel::Private:
    if (m.fromName == ownName_ && m.toName != ownName_) {
      addLine("[To " + m.toName + "] " + m.text, SDL_Color{230, 160, 255, 255});
    }
    else {
      addLine("[From " + m.fromName + "] " + m.text, SDL_Color{230, 160, 255, 255});
      lastPrivateFrom_ = m.fromName;
    }
    break;
  }
}

bool Chat::handleEvent(const SDL_Event& e, SDL_Window* window) {
  if (e.type == SDL_EVENT_KEY_DOWN) {
    SDL_Keycode k = e.key.key;
    if (!typing_) {
      if (k == SDLK_RETURN || k == SDLK_KP_ENTER) {
        typing_ = true;
        input_.clear();
        if (window != nullptr) {
          SDL_StartTextInput(window);
        }
        return true;
      }
      return false;
    }
    if (k == SDLK_RETURN || k == SDLK_KP_ENTER) {
      submit();
      typing_ = false;
      if (window != nullptr) {
        SDL_StopTextInput(window);
      }
    }
    else if (k == SDLK_ESCAPE) {
      typing_ = false;
      input_.clear();
      if (window != nullptr) {
        SDL_StopTextInput(window);
      }
    }
    else if (k == SDLK_BACKSPACE && !input_.empty()) {
      input_.pop_back();
    }
    return true;
  }
  if (e.type == SDL_EVENT_TEXT_INPUT && typing_) {
    for (const char* p = e.text.text; *p != '\0'; p++) {
      unsigned char c = (unsigned char)*p;
      if (c >= 0x20 && c < 0x7f && input_.size() < hznet::kMaxChatBytes) {
        input_ += (char)c;
      }
    }
    return true;
  }
  return typing_ && (e.type == SDL_EVENT_KEY_UP);
}

void Chat::submit() {
  std::string t = input_;
  input_.clear();
  while (!t.empty() && t.back() == ' ') {
    t.pop_back();
  }
  if (t.empty()) {
    return;
  }
  SDL_Color help{255, 160, 160, 255};
  if (t == "/who") {
    std::string list = "Online:";
    for (const auto& p : presence_.players) {
      list += " " + p.name + " (" + (p.sceneName.empty() ? std::string("menu") : p.sceneName) + ")";
    }
    addLine(list, SDL_Color{255, 220, 120, 255});
    return;
  }
  if (t.rfind("/w ", 0) == 0 || t.rfind("/msg ", 0) == 0) {
    std::string rest = t.substr(t.find(' ') + 1);
    size_t sp = rest.find(' ');
    if (sp == std::string::npos) {
      addLine("usage: /w <name> <message>", help);
      return;
    }
    outgoing_.push_back({hznet::ChatChannel::Private, rest.substr(0, sp), rest.substr(sp + 1)});
    return;
  }
  if (t.rfind("/r ", 0) == 0) {
    if (lastPrivateFrom_.empty()) {
      addLine("Nobody has written to you yet.", help);
      return;
    }
    outgoing_.push_back({hznet::ChatChannel::Private, lastPrivateFrom_, t.substr(3)});
    return;
  }
  if (t[0] == '/') {
    addLine("Text goes to your scene. /w <name> <text>: to one player, /r <text>: reply, /who", help);
    return;
  }
  outgoing_.push_back({hznet::ChatChannel::Local, "", t});
}

std::vector<Chat::Outgoing> Chat::takeOutgoing() {
  std::vector<Outgoing> out;
  out.swap(outgoing_);
  return out;
}

void Chat::render(SDL_Renderer* r, const SDL_FRect& gameDst) {
  float scale = gameDst.h / 480.0f;
  if (scale < 1.0f) {
    scale = 1.0f;
  }
  // Text lives in the scene view (right of the 145 px sidebar), bottom-up.
  float viewX = gameDst.x + 150.0f * (gameDst.w / 640.0f);
  float lineH = 10.0f * scale;
  float bottom = gameDst.y + gameDst.h - 6.0f * scale;
  uint64_t now = SDL_GetTicks();

  std::vector<const Line*> shown;
  for (auto it = lines_.rbegin(); it != lines_.rend() && shown.size() < kVisibleLines; ++it) {
    if (typing_ || now - it->timeMs < kFadeMs) {
      shown.push_back(&*it);
    }
  }
  float y = bottom - lineH;
  SDL_SetRenderDrawBlendMode(r, SDL_BLENDMODE_BLEND);
  SDL_SetRenderScale(r, scale, scale);
  if (typing_) {
    std::string prompt = "Local> " + input_ + ((now / 400) % 2 ? "_" : " ");
    if (input_.rfind("/w ", 0) == 0 || input_.rfind("/r ", 0) == 0) {
      prompt = "Private> " + input_ + ((now / 400) % 2 ? "_" : " ");
    }
    SDL_SetRenderDrawColor(r, 0, 0, 0, 170);
    SDL_FRect bg{viewX / scale - 2, y / scale - 1, (float)(prompt.size() * 8 + 4), 10};
    SDL_RenderFillRect(r, &bg);
    SDL_SetRenderDrawColor(r, 255, 255, 255, 255);
    SDL_RenderDebugText(r, viewX / scale, y / scale, prompt.c_str());
    y -= lineH;
  }
  for (const Line* l : shown) {
    SDL_SetRenderDrawColor(r, 0, 0, 0, 140);
    SDL_FRect bg{viewX / scale - 2, y / scale - 1, (float)(l->text.size() * 8 + 4), 10};
    SDL_RenderFillRect(r, &bg);
    SDL_SetRenderDrawColor(r, l->color.r, l->color.g, l->color.b, 255);
    SDL_RenderDebugText(r, viewX / scale, y / scale, l->text.c_str());
    y -= lineH;
  }
  if (!status_.empty()) {
    SDL_SetRenderDrawColor(r, 0, 0, 0, 170);
    SDL_FRect bg{viewX / scale - 2, (gameDst.y + 4 * scale) / scale - 1, (float)(status_.size() * 8 + 4), 10};
    SDL_RenderFillRect(r, &bg);
    SDL_SetRenderDrawColor(r, 255, 220, 120, 255);
    SDL_RenderDebugText(r, viewX / scale, (gameDst.y + 4 * scale) / scale, status_.c_str());
  }
  SDL_SetRenderScale(r, 1.0f, 1.0f);
}

} // namespace hzclient
