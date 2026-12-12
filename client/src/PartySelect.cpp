#include "PartySelect.hpp"

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <string>
#include "HazardClasses/CoreActClass.hpp"
#include "HazardClasses/GameWindow.hpp"
#include "HazardClasses/SfxObject.hpp"
#include "HazardEnums/DrawLayer.hpp"
#include "HazardFunctions.hpp"
#include "HazardGlobals.hpp"
#include "HazardStructs/ImageVectorWithHeader.hpp"
#include "mp/MpRuntime.hpp"

namespace hzclient {

// Layout (640x480): a title, two rows of five character cells, and Back / Start at the bottom.
static const int32_t kCellW = 124;
static const int32_t kCellH = 194;
static const int32_t kGridX = (640 - 5 * kCellW) / 2;
static const int32_t kGridY = 30;
static const int32_t kBodyH = 142;
static const int32_t kButtonY = 428;
static const int32_t kBackX = 60, kBackW = 110;
// The letters are drawn about 5 px above the y they are given and are 8 px high: centre the frame on them.
static const int32_t kButtonFrameY = kButtonY - 14, kButtonFrameH = 26;
static const int32_t kStartX = 470, kStartW = 110;

static const uint16_t kGold = 0xfea0;     // RGB565
static const uint16_t kDimGold = 0x7b20;

// The load screen's letters: winb.act actions str0..str6 (normal) and stra..strg (highlighted), one per
// character range of this table (CoreLoadSavedGames::PrintLoadWindowText).
static const char kRanges[] = "!/09:@AZ[`az{}";

PartySelectScreen::PartySelectScreen() {
  window_ = new GameWindow(0, 0, 640, 480);
  menuAct_ = new CoreActClass((char*)"mainmenu.act");
  cursorAct_ = new CoreActClass((char*)"cursor.act");
  bodyAct_ = new CoreActClass((char*)"win1.act");
  fontAct_ = new CoreActClass((char*)"winb.act");
  menuFrame_ = menuAct_->GetActionIndexByName((char*)"frame");
  cursorNormal_ = cursorAct_->GetActionIndexByName((char*)"normal");
  body_ = bodyAct_->GetActionIndexByName((char*)"body");
  const char* normal[7] = {"str0", "str1", "str2", "str3", "str4", "str5", "str6"};
  const char* high[7] = {"stra", "strb", "strc", "strd", "stre", "strf", "strg"};
  for (int i = 0; i < 7; i++) {
    fontNormal_[i] = fontAct_->GetActionIndexByName((char*)normal[i]);
    fontHighlight_[i] = fontAct_->GetActionIndexByName((char*)high[i]);
  }
}

PartySelectScreen::~PartySelectScreen() {
  delete fontAct_;
  delete bodyAct_;
  delete cursorAct_;
  delete menuAct_;
  delete window_;
  PixelCalculations_DirectDrawSurface(8, 0);
}

int32_t PartySelectScreen::runTick() {
  int32_t draw = GetTickCountsAndAsyncStates(&cursorX_, &cursorY_, &mouse_);
  update();
  if (draw != 0) {
    render();
  }
  return result_;
}

int PartySelectScreen::hoveredCell() const {
  for (int id = 0; id < 10; id++) {
    int32_t x = kGridX + (id % 5) * kCellW;
    int32_t y = kGridY + (id / 5) * kCellH;
    if (cursorX_ >= x && cursorX_ < x + kCellW && cursorY_ >= y && cursorY_ < y + kCellH) {
      return id;
    }
  }
  return -1;
}

int PartySelectScreen::hoveredButton() const {
  if (cursorY_ >= kButtonFrameY && cursorY_ < kButtonFrameY + kButtonFrameH) {
    if (cursorX_ >= kBackX && cursorX_ < kBackX + kBackW) {
      return 1;
    }
    if (cursorX_ >= kStartX && cursorX_ < kStartX + kStartW) {
      return 2;
    }
  }
  return 0;
}

void PartySelectScreen::update() {
  ticks_++;
  int hover = hoveredCell() >= 0 ? 10 + hoveredCell() : hoveredButton();
  if (hover != lastHover_ && hover != 0) {
    PtrSfxObject->RunPlay(ListOfSfxBuffers[66], 255, 128); // the menus' hover sound
  }
  lastHover_ = hover;

  bool clicked = (mouse_ & 0x11) == 1;
  if ((InputStates128[1] & 0x11) == 1) { // Escape
    result_ = Back;
    return;
  }
  if (!clicked) {
    return;
  }
  int cell = hoveredCell();
  if (cell >= 0) {
    auto it = std::find(chosen_.begin(), chosen_.end(), (uint8_t)cell);
    if (it != chosen_.end()) {
      chosen_.erase(it);
    }
    else {
      if (chosen_.size() >= 2) {
        chosen_.erase(chosen_.begin()); // a third pick replaces the first
      }
      chosen_.push_back((uint8_t)cell);
    }
    PtrSfxObject->RunPlay(ListOfSfxBuffers[61], 255, 128);
    return;
  }
  switch (hoveredButton()) {
  case 1:
    result_ = Back;
    break;
  case 2:
    if (chosen_.size() == 2) {
      PtrSfxObject->RunPlay(ListOfSfxBuffers[61], 255, 128);
      result_ = Confirmed;
    }
    break;
  default:
    break;
  }
}

void PartySelectScreen::text(int32_t x, int32_t y, const char* s, bool highlight) {
  const int32_t* font = highlight ? fontHighlight_ : fontNormal_;
  // The glyphs land about 6 px left of the position they are drawn at; compensate so (x, y) is where the
  // text starts.
  x -= 320 - 6;
  y -= 240;
  for (const char* p = s; *p != '\0'; p++) {
    char c = *p;
    if (c == ' ') {
      x += 11;
      continue;
    }
    for (int r = 0; r < 7; r++) {
      if (kRanges[2 * r] <= c && c <= kRanges[2 * r + 1] && font[r] >= 0) {
        ImageVectorWithHeader* glyph = fontAct_->__InlineGetSolidSpriteFrameForAction(font[r], c - kRanges[2 * r]);
        window_->RenderClippedSprite(x, y, glyph, DrawLayer::Layer0xFFF7);
        x += 11;
        break;
      }
    }
  }
}

void PartySelectScreen::textCentered(int32_t centerX, int32_t y, const char* s, bool highlight) {
  text(centerX - (int32_t)strlen(s) * 11 / 2, y, s, highlight);
}

void PartySelectScreen::frameRect(int32_t x, int32_t y, int32_t w, int32_t h, uint16_t color, int32_t t) {
  size_t need = (size_t)(w > h ? w : h) * (size_t)t;
  if (pixels_.size() < need) {
    pixels_.assign(need, 0);
  }
  std::fill(pixels_.begin(), pixels_.begin() + (std::ptrdiff_t)need, (int16_t)color);
  window_->RenderClippedRectangle(x, y, pixels_.data(), (int16_t)w, (int16_t)t, DrawLayer::Layer0xFFF6);
  window_->RenderClippedRectangle(x, y + h - t, pixels_.data(), (int16_t)w, (int16_t)t, DrawLayer::Layer0xFFF6);
  window_->RenderClippedRectangle(x, y, pixels_.data(), (int16_t)t, (int16_t)h, DrawLayer::Layer0xFFF6);
  window_->RenderClippedRectangle(x + w - t, y, pixels_.data(), (int16_t)t, (int16_t)h, DrawLayer::Layer0xFFF6);
}

void PartySelectScreen::render() {
  window_->PrepareRenderArrays();
  // Dark backdrop for the whole screen, the main menu's frame art on top of it.
  {
    std::vector<int16_t> row(640, (int16_t)0x0000);
    for (int32_t y = 0; y < 480; y++) {
      window_->RenderClippedRectangle(0, y, row.data(), 640, 1, DrawLayer::Layer0x0);
    }
  }
  textCentered(320, 12, "Choose two characters for your new team", false);

  int hover = hoveredCell();
  for (int id = 0; id < 10; id++) {
    int32_t cx = kGridX + (id % 5) * kCellW;
    int32_t cy = kGridY + (id / 5) * kCellH;
    auto pick = std::find(chosen_.begin(), chosen_.end(), (uint8_t)id);
    bool selected = pick != chosen_.end();
    if (selected) {
      frameRect(cx + 2, cy, kCellW - 4, kCellH - 10, kGold, 3);
    }
    else if (id == hover) {
      frameRect(cx + 2, cy, kCellW - 4, kCellH - 10, kDimGold, 2);
    }
    ImageVectorWithHeader* body = body_ >= 0 ? bodyAct_->__InlineGetSolidSpriteFrameForAction(body_, id) : nullptr;
    if (body != nullptr) {
      // Bottom-centred in the picture area (top-left = position - sprite offset).
      int32_t left = cx + (kCellW - body->spriteWidth1) / 2;
      int32_t top = cy + 6 + (kBodyH - body->spriteWidth2);
      window_->RenderClippedSprite(left + body->spriteCoordX, top + body->spriteCoordY, body, DrawLayer::Layer0x2);
    }
    textCentered(cx + kCellW / 2, cy + kBodyH + 14, mp::characterDisplayName(id), selected || id == hover);
    // Class, split over two lines when it does not fit ("Warrior/" "Summoner").
    std::string cls = mp::characterClassName(id);
    size_t slash = cls.find('/');
    if (slash != std::string::npos && cls.size() * 11 > (size_t)(kCellW - 8)) {
      textCentered(cx + kCellW / 2, cy + kBodyH + 25, cls.substr(0, slash + 1).c_str(), false);
      textCentered(cx + kCellW / 2, cy + kBodyH + 36, cls.substr(slash + 1).c_str(), false);
    }
    else {
      textCentered(cx + kCellW / 2, cy + kBodyH + 25, cls.c_str(), false);
    }
    if (selected) {
      char n[4];
      snprintf(n, sizeof(n), "%d", (int)(pick - chosen_.begin()) + 1);
      text(cx + 10, cy + 8, n, true);
    }
  }

  // Bottom line: Back, the chosen pair, Start (labels centred in their frames).
  int button = hoveredButton();
  textCentered(kBackX + kBackW / 2, kButtonY, "Back", button == 1);
  if (!chosen_.empty()) {
    std::string status = mp::characterDisplayName(chosen_[0]);
    status += chosen_.size() > 1 ? std::string(" and ") + mp::characterDisplayName(chosen_[1]) : std::string(" and ...");
    textCentered(320, kButtonY, status.c_str(), false);
  }
  bool ready = chosen_.size() == 2;
  textCentered(kStartX + kStartW / 2, kButtonY, "Start", ready && button == 2);
  if (ready) {
    frameRect(kStartX, kButtonFrameY, kStartW, kButtonFrameH, button == 2 ? kGold : kDimGold, 2);
  }
  frameRect(kBackX, kButtonFrameY, kBackW, kButtonFrameH, button == 1 ? kGold : kDimGold, 2);

  ImageVectorWithHeader* cursor = cursorAct_->__InlineGetSolidSpriteFrameForAction(cursorNormal_, ticks_);
  window_->RenderClippedSprite(cursorX_, cursorY_, cursor, DrawLayer::Layer0xFFFD);
  window_->RenderWithDirectDrawSurface();
}

} // namespace hzclient
