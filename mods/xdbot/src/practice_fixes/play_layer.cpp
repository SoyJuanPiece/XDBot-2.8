#include "practice_fixes.hpp"

#include <Geode/modify/CheckpointObject.hpp>

class $modify(CheckpointObject) {
  #ifdef GEODE_IS_WINDOWS
  bool init() {
    bool ret = CheckpointObject::init();
    CheckpointObject* cp = this;
  #else
  static CheckpointObject* create() {
    CheckpointObject* ret = CheckpointObject::create();
    CheckpointObject* cp = ret;
  #endif

    if (!cp) return ret;

    auto& g = Global::get();
    PlayLayer* pl = PlayLayer::get();
    if (!pl || !pl->m_player1 || !pl->m_player2) return ret;

    PlayerData p1Data = PlayerPracticeFixes::saveData(pl->m_player1);
    PlayerData p2Data = PlayerPracticeFixes::saveData(pl->m_player2);

    Global::get().checkpoints[cp] = {
      Global::getCurrentFrame(),
      p1Data,
      p2Data,
      #ifdef GEODE_IS_WINDOWS
      static_cast<uintptr_t>(GameToolbox::getfast_srand()),
      #else
      0,
      #endif
      Global::get().previousFrame
    };

    return ret;

  }
};
