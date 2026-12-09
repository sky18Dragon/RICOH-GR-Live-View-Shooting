#include "buttons.h"

#include "config.h"

#ifdef RVF_CARDPUTER_ADV
#include <M5Cardputer.h>
#endif

Buttons::Buttons() : _input(KEY2_PAIRING_RESET_HOLD_MS) {}

void Buttons::begin() {
#ifdef RVF_CARDPUTER_ADV
  M5Cardputer.update();
  _keyA.setHoldThresh(PASSKEY_DIGIT_CONFIRM_HOLD_MS);
  _keyB.setHoldThresh(KEY2_PAIRING_RESET_HOLD_MS);
#else
  M5.update();
  M5.BtnA.setHoldThresh(PASSKEY_DIGIT_CONFIRM_HOLD_MS);
  M5.BtnPWR.setHoldThresh(POWER_BUTTON_HOLD_MS);
  pinMode(KEY2_FALLBACK_GPIO, INPUT_PULLUP);
#endif
  _input.reset();
}

ButtonEvents Buttons::poll() {
#ifdef RVF_CARDPUTER_ADV
  M5Cardputer.update();
  const uint32_t now = millis();
  auto& keyboard = M5Cardputer.Keyboard;
  _keyA.setRawState(now, keyboard.isKeyPressed('a') || keyboard.isKeyPressed('A'));
  _keyB.setRawState(now, keyboard.isKeyPressed('b') || keyboard.isKeyPressed('B'));
  return _input.update(_keyA.isPressed(), _keyB.isPressed(), false, now);
#else
  M5.update();
  return _input.update(M5.BtnA.isPressed(),
                       key2Pressed(),
                       M5.BtnPWR.wasHold(),
                       millis());
#endif
}

const m5::Button_Class& Buttons::buttonA() const {
#ifdef RVF_CARDPUTER_ADV
  return _keyA;
#else
  return M5.BtnA;
#endif
}

const m5::Button_Class& Buttons::buttonB() const {
#ifdef RVF_CARDPUTER_ADV
  return _keyB;
#else
  return M5.BtnB;
#endif
}

#ifndef RVF_CARDPUTER_ADV
bool Buttons::key2Pressed() const {
  return M5.BtnB.isPressed() || digitalRead(KEY2_FALLBACK_GPIO) == LOW;
}
#endif
