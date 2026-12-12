// "New Game" screen: pick the two characters of a new team.
//
// Drawn and driven like the game's own start and load screens (a RunTickClass on a 640x480 GameWindow,
// the main-menu background, the load screen's letters, the character window's full-body pictures).
#pragma once

#include <cstdint>
#include <vector>
#include "HazardClasses/RunTickClass.hpp"

class CoreActClass;
class GameWindow;
struct ImageVectorWithHeader;

namespace hzclient {

class PartySelectScreen : public RunTickClass {
public:
  enum Result { Running = 0, Back = 1, Confirmed = 2 };

  PartySelectScreen();
  ~PartySelectScreen() override;
  int32_t runTick() override;

  // The chosen character ids, in the order they were picked (valid after Confirmed).
  const std::vector<uint8_t>& chosen() const { return chosen_; }
  void preselect(const std::vector<uint8_t>& ids) { chosen_ = ids; }

private:
  void update();
  void render();
  void text(int32_t x, int32_t y, const char* s, bool highlight);
  void textCentered(int32_t centerX, int32_t y, const char* s, bool highlight);
  void frameRect(int32_t x, int32_t y, int32_t w, int32_t h, uint16_t color, int32_t thickness);
  int hoveredCell() const;
  int hoveredButton() const; // 0 none, 1 back, 2 start

  GameWindow* window_ = nullptr;
  CoreActClass* menuAct_ = nullptr;   // mainmenu.act: background
  CoreActClass* cursorAct_ = nullptr; // cursor.act
  CoreActClass* bodyAct_ = nullptr;   // win1.act: "body" frame = character id
  CoreActClass* fontAct_ = nullptr;   // winb.act: the load screen's letters
  int32_t menuFrame_ = -1;
  int32_t cursorNormal_ = -1;
  int32_t body_ = -1;
  int32_t fontNormal_[7];
  int32_t fontHighlight_[7];

  int32_t cursorX_ = 0;
  int32_t cursorY_ = 0;
  int32_t mouse_ = 0;
  int32_t ticks_ = 0;
  int lastHover_ = -1;
  int32_t result_ = Running;
  std::vector<uint8_t> chosen_;
  std::vector<int16_t> pixels_; // scratch pixel block for frames
};

} // namespace hzclient
