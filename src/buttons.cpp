#include "buttons.h"

#include "config.h"

#ifdef RVF_CARDPUTER_ADV
#include <M5Cardputer.h>
#endif

Buttons::Buttons() : _input(KEY2_PAIRING_RESET_HOLD_MS) {}

void Buttons::begin() {
#ifdef RVF_CARDPUTER_ADV
  M5Cardputer.update();
#else
  M5.update();
  M5.BtnA.setHoldThresh(PASSKEY_DIGIT_CONFIRM_HOLD_MS);
  M5.BtnPWR.setHoldThresh(POWER_BUTTON_HOLD_MS);
  pinMode(KEY2_FALLBACK_GPIO, INPUT_PULLUP);
#endif
  _input.reset();
}

#ifdef RVF_CARDPUTER_ADV
ButtonEvents Buttons::poll(bool textEntry) {
  M5Cardputer.update();
  const uint32_t now = millis();
  auto& keyboard = M5Cardputer.Keyboard;
  const bool shutter = keyboard.keysState().enter;
  const bool resetOrMirror = keyboard.isKeyPressed('b') || keyboard.isKeyPressed('B');
  ButtonEvents events = _input.update(!textEntry && shutter, !textEntry && resetOrMirror, false, now);

  // Track physical keys, so holding one key or changing modifiers cannot
  // generate another press. Decode printable characters with the library.
  uint64_t down = 0;
  size_t typed = 0;
  for (const auto& position : keyboard.keyList()) {
    if (position.x < 0 || position.x >= 14 || position.y < 0 || position.y >= 4) continue;
    const uint64_t bit = uint64_t{1} << (position.y * 14 + position.x);
    if (((down | _keysDown) & bit) != 0) {
      down |= bit;
      continue;
    }
    down |= bit;

    const uint8_t raw = keyboard.getKeyValue(position).value_first;
    if (raw == KEY_ENTER) {
      _typedKeys[typed++] = '\n';
      events.menuCommand = rvf::UserCommand::Confirm;
    } else if (raw == KEY_BACKSPACE) {
      _typedKeys[typed++] = '\b';
      if (!textEntry) events.menuCommand = rvf::UserCommand::Back;
    } else if (raw == KEY_TAB) {
      _typedKeys[typed++] = '\t';
    } else if (raw == '`' && (keyboard.keysState().fn || !textEntry)) {
      _typedKeys[typed++] = '\x1b';
      events.menuCommand = rvf::UserCommand::Back;
    } else if (raw >= ' ' && raw <= '~') {
      _typedKeys[typed++] = static_cast<char>(keyboard.getKey(position));
      if (!textEntry) {
        switch (raw) {
          case ';': events.menuCommand = rvf::UserCommand::Up; break;
          case '.': events.menuCommand = rvf::UserCommand::Down; break;
          case ',': events.menuCommand = rvf::UserCommand::Left; break;
          case '/': events.menuCommand = rvf::UserCommand::Right; break;
          case ' ': events.menuCommand = rvf::UserCommand::CyclePreviewOverlay; break;
          case 'v': events.toggleLiveViewLock = true; break;
          case 'm': events.toggleDisplayMirror = true; break;
        }
      }
    }
  }
  _keysDown = down;
  _typedKeys[typed] = '\0';
  events.any = events.any || typed != 0;
  return events;
}
#else
ButtonEvents Buttons::poll() {
  M5.update();
  return _input.update(M5.BtnA.isPressed(),
                       key2Pressed(),
                       M5.BtnPWR.wasHold(),
                       millis());
}

const m5::Button_Class& Buttons::buttonA() const {
  return M5.BtnA;
}

const m5::Button_Class& Buttons::buttonB() const {
  return M5.BtnB;
}

bool Buttons::key2Pressed() const {
  return M5.BtnB.isPressed() || digitalRead(KEY2_FALLBACK_GPIO) == LOW;
}
#endif
