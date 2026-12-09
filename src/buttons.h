#pragma once

#include <Arduino.h>
#include <M5Unified.h>

#include "ui/ButtonInput.h"

using ButtonEvents = rvf::ButtonEvents;

class Buttons {
public:
  Buttons();
  void begin();
  ButtonEvents poll();
  const m5::Button_Class& buttonA() const;
  const m5::Button_Class& buttonB() const;

private:
#ifdef RVF_CARDPUTER_ADV
  m5::Button_Class _keyA;
  m5::Button_Class _keyB;
#else
  bool key2Pressed() const;
#endif
  rvf::ButtonInput _input;
};
