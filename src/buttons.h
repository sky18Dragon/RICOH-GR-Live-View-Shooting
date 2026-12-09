#pragma once

#include <Arduino.h>
#include <M5Unified.h>

#include "ui/ButtonInput.h"

using ButtonEvents = rvf::ButtonEvents;

class Buttons {
public:
  Buttons();
  void begin();
#ifdef RVF_CARDPUTER_ADV
  ButtonEvents poll(bool textEntry = false);
  const char* typedKeys() const { return _typedKeys; }
#else
  ButtonEvents poll();
  const m5::Button_Class& buttonA() const;
  const m5::Button_Class& buttonB() const;
#endif

private:
#ifdef RVF_CARDPUTER_ADV
  static constexpr size_t kKeyboardKeys = 4 * 14;
  uint64_t _keysDown = 0;
  char _typedKeys[kKeyboardKeys + 1] = {};
#else
  bool key2Pressed() const;
#endif
  rvf::ButtonInput _input;
};
