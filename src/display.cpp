#include "display.h"

#include <algorithm>
#include <cmath>
#include <cstring>

#include <esp_heap_caps.h>
#ifdef RVF_CARDPUTER_ADV
#include <M5Cardputer.h>
#endif

#include "camera/CameraRegistry.h"
#include "ui/UiTheme.h"

namespace {

const char* safeText(const char* value, const char* fallback = "") {
    return value != nullptr && value[0] != '\0' ? value : fallback;
}

uint16_t gray565(float intensity) {
    const uint8_t five = static_cast<uint8_t>(rvf::uiClamp01(intensity) * 31.0f + 0.5f);
    const uint8_t six = static_cast<uint8_t>(rvf::uiClamp01(intensity) * 63.0f + 0.5f);
    return static_cast<uint16_t>((five << 11) | (six << 5) | five);
}

}  // namespace

bool DisplayUi::begin() {
    auto cfg = M5.config();
    cfg.serial_baudrate = 115200;
    cfg.output_power = false;
    cfg.internal_imu = true;
    cfg.internal_mic = false;
    cfg.internal_rtc = false;
    cfg.internal_spk = rvf::UiTheme::kSoundEnabled;
#ifdef RVF_CARDPUTER_ADV
    cfg.internal_imu = false;
    M5Cardputer.begin(cfg, true);
#else
    M5.begin(cfg);
#endif

    _canvas.setColorDepth(16);
    _canvasUsePsram = psramFound();
    _canvas.setPsram(_canvasUsePsram);
    Serial.printf("UI Canvas: storage=%s free_int=%lu largest_int=%lu free_psram=%lu largest_psram=%lu\n",
                  _canvasUsePsram ? "psram" : "internal",
                  static_cast<unsigned long>(heap_caps_get_free_size(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT)),
                  static_cast<unsigned long>(heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT)),
                  static_cast<unsigned long>(heap_caps_get_free_size(MALLOC_CAP_SPIRAM)),
                  static_cast<unsigned long>(heap_caps_get_largest_free_block(MALLOC_CAP_SPIRAM)));
    _backlight.begin(rvf::UiTheme::kActiveBrightness);
    M5.Display.setBrightness(rvf::UiTheme::kActiveBrightness);
#ifdef RVF_CARDPUTER_ADV
    if (!setOrientation(rvf::UiOrientation::Portrait)) return false;
#else
    if (!createCanvasFor(rvf::UiOrientation::Portrait)) return false;
#endif
    clear(rvf::UiTheme::kBlack);
    pushCanvas();
    return true;
}

bool DisplayUi::createCanvasFor(rvf::UiOrientation orientation) {
    const uint8_t primaryRotation = orientation == rvf::UiOrientation::Portrait ? 0 : 1;
    M5.Display.setRotation(primaryRotation);
    const bool shapeMatches = orientation == rvf::UiOrientation::Portrait
                            ? M5.Display.width() < M5.Display.height()
                            : M5.Display.width() > M5.Display.height();
    if (!shapeMatches) M5.Display.setRotation(primaryRotation ^ 1);

    const int16_t width = M5.Display.width();
    const int16_t height = M5.Display.height();
    // Keep the always-on portrait UI in PSRAM, but use DMA-capable internal RAM
    // for the short-lived landscape preview canvas. A full 240x135 RGB565 frame
    // is 64.8 KiB and fits after Wi-Fi/BLE bring-up on StickS3.
    _canvasUsePsram = orientation != rvf::UiOrientation::Landscape && psramFound();
    _canvas.setPsram(_canvasUsePsram);
    void* sprite = _canvas.createSprite(width, height);
    if (sprite == nullptr && !_canvasUsePsram && psramFound()) {
        Serial.println("UI Canvas: internal allocation failed; retrying in PSRAM");
        _canvasUsePsram = true;
        _canvas.setPsram(true);
        sprite = _canvas.createSprite(width, height);
    }
    if (sprite == nullptr) return false;

    _width = width;
    _height = height;
    _orientation = orientation;
    _canvasReady = true;
    _canvas.setTextSize(1);
    _canvas.setTextWrap(false);
    _sceneDrawn = false;
    return true;
}

bool DisplayUi::setOrientation(rvf::UiOrientation orientation) {
#ifdef RVF_CARDPUTER_ADV
    // Portrait still denotes the remote UI mode. Both modes share one
    // landscape sprite on Cardputer Adv.
    if (_frameWriteActive || (!_canvasReady && !createCanvasFor(rvf::UiOrientation::Landscape))) {
        return false;
    }
    if (orientation != _orientation) _sceneDrawn = false;
    _orientation = orientation;
    return true;
#else
    if (_canvasReady && orientation == _orientation) return true;
    if (_frameWriteActive) return false;

    const uint32_t nowMs = millis();
    if (_canvasReady && _orientationFailurePending && orientation == _failedOrientation &&
        static_cast<int32_t>(nowMs - _orientationRetryAfterMs) < 0) {
        return false;
    }

    const rvf::UiOrientation previous = _orientation;
    const bool hadCanvas = _canvasReady;
    Serial.printf("UI Canvas: switch %s -> %s heap=%lu psram=%lu\n",
                  previous == rvf::UiOrientation::Portrait ? "portrait" : "landscape",
                  orientation == rvf::UiOrientation::Portrait ? "portrait" : "landscape",
                  static_cast<unsigned long>(ESP.getFreeHeap()),
                  static_cast<unsigned long>(heap_caps_get_free_size(MALLOC_CAP_SPIRAM)));

    if (_canvasReady) {
        _canvas.deleteSprite();
        _canvasReady = false;
    }
    if (!createCanvasFor(orientation)) {
        _failedOrientation = orientation;
        _orientationRetryAfterMs = nowMs + rvf::UiTheme::kCanvasAllocationRetryMs;
        _orientationFailurePending = true;
        Serial.printf("UI Canvas: create failed; restoring previous orientation; retry_in=%lums "
                      "largest_int=%lu largest_psram=%lu\n",
                      static_cast<unsigned long>(rvf::UiTheme::kCanvasAllocationRetryMs),
                      static_cast<unsigned long>(heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT)),
                      static_cast<unsigned long>(heap_caps_get_largest_free_block(MALLOC_CAP_SPIRAM)));
        _canvas.deleteSprite();
        _canvasReady = false;
        if (hadCanvas && createCanvasFor(previous)) {
            clear(rvf::UiTheme::kBlack);
            pushCanvas();
        }
        return false;
    }

    _orientationFailurePending = false;
    clear(rvf::UiTheme::kBlack);
    pushCanvas();
    Serial.printf("UI Canvas: ready %dx%d storage=%s heap=%lu psram=%lu\n",
                  _width,
                  _height,
                  _canvasUsePsram ? "psram" : "internal",
                  static_cast<unsigned long>(ESP.getFreeHeap()),
                  static_cast<unsigned long>(heap_caps_get_free_size(MALLOC_CAP_SPIRAM)));
    return true;
#endif
}

void DisplayUi::pushCanvas() {
    if (_canvasReady) _canvas.pushSprite(&M5.Display, 0, 0);
}

void DisplayUi::setMirrored(bool mirrored) {
    _mirrored = mirrored;
}

bool DisplayUi::toggleMirror() {
    _mirrored = !_mirrored;
    return _mirrored;
}

void DisplayUi::clear(uint16_t color) {
    if (_canvasReady) _canvas.fillScreen(color);
}

uint32_t DisplayUi::renderIntervalMs(rvf::UiScene scene) const {
    if (scene == rvf::UiScene::CameraSleep) return 1000U / rvf::UiTheme::kSleepAnimationFps;
    if (scene == rvf::UiScene::WifiProvisioning) return 500U;
    if (scene == rvf::UiScene::Error) return 1000U;
    return 1000U / rvf::UiTheme::kRemoteAnimationFps;
}

void DisplayUi::updateBacklight(const rvf::UiViewModel& view) {
    const bool sleeping = view.scene == rvf::UiScene::CameraSleep;
    _backlight.setTarget(sleeping ? rvf::UiTheme::kSleepBrightness : rvf::UiTheme::kActiveBrightness,
                         sleeping ? rvf::UiTheme::kSleepDimDurationMs
                                  : rvf::UiTheme::kWakeBrightenDurationMs,
                         view.nowMs);
    if (_backlight.update(view.nowMs)) M5.Display.setBrightness(_backlight.value());
}

void DisplayUi::render(const rvf::UiViewModel& view) {
    if (!setOrientation(view.orientation) || !_canvasReady) return;
    updateBacklight(view);

    const bool sceneChanged = !_sceneDrawn || view.scene != _lastScene;
    if (view.scene == rvf::UiScene::LivePreview) {
        _lastScene = view.scene;
        _sceneDrawn = true;
        return;
    }
    if (!sceneChanged && rvf::uiElapsedMs(view.nowMs, _lastRenderAtMs) < renderIntervalMs(view.scene)) {
        return;
    }

    _lastRenderAtMs = view.nowMs;
    _lastScene = view.scene;
    _sceneDrawn = true;
    clear(rvf::UiTheme::kBlack);
    switch (view.scene) {
        case rvf::UiScene::Boot:
            drawBoot(view);
            break;
        case rvf::UiScene::PairingGuide:
            drawPairingGuide(view);
            break;
        case rvf::UiScene::WifiProvisioning:
            drawWifiProvisioning(view);
            break;
        case rvf::UiScene::Pairing:
        case rvf::UiScene::Connecting:
            drawConnecting(view);
            break;
        case rvf::UiScene::RemoteReady:
            drawRemote(view);
            break;
        case rvf::UiScene::ResetPairing:
            drawReset(view);
            break;
        case rvf::UiScene::CameraSleep:
            drawSleep(view);
            break;
        case rvf::UiScene::Disconnected:
            drawDisconnected(view);
            break;
        case rvf::UiScene::Error:
            drawError(view);
            break;
        case rvf::UiScene::LivePreview:
            break;
    }
    if (view.scene != rvf::UiScene::LivePreview) drawShutterOverlay(view);
    pushCanvas();
}

M5Canvas* DisplayUi::beginLiveFrame() {
    if (!_canvasReady || _frameWriteActive || _orientation != rvf::UiOrientation::Landscape) return nullptr;
    _frameWriteActive = true;
    return &_canvas;
}

void DisplayUi::finishLiveFrame(bool push) {
    if (!_frameWriteActive) return;
    if (push) pushCanvas();
    _frameWriteActive = false;
}

void DisplayUi::renderLiveFrameOverlay(const rvf::UiViewModel& view, rvf::PreviewRect preview) {
    if (!_canvasReady || !_frameWriteActive) return;
#ifdef RVF_CARDPUTER_ADV
    if (view.previewOverlayMode == rvf::PreviewOverlayMode::Clean) return;
    for (int i = 1; i <= 2; ++i) {
        _canvas.drawFastVLine(preview.x + preview.width * i / 3, preview.y,
                              preview.height, rvf::UiTheme::kGray);
        _canvas.drawFastHLine(preview.x, preview.y + preview.height * i / 3,
                              preview.width, rvf::UiTheme::kGray);
    }
    if (view.previewOverlayMode == rvf::PreviewOverlayMode::Full) {
        drawBatteryIndicator(view);
        drawShutterHint(preview.x + 7, _height - 20);
    }
    if (view.previewFocusPointSupported) {
        constexpr int half = 5;
        const int x = preview.x + (preview.width - 1) * view.previewFocusX / 100;
        const int y = preview.y + (preview.height - 1) * view.previewFocusY / 100;
        _canvas.drawRect(x - half - 1, y - half - 1, 13, 13, rvf::UiTheme::kBlack);
        _canvas.drawRect(x - half, y - half, 11, 11, rvf::UiTheme::kWhite);
    }
#else
    (void)preview;
    drawBatteryIndicator(view);
#endif
    drawShutterOverlay(view);
}

#ifdef RVF_CARDPUTER_ADV
void DisplayUi::drawShutterHint(int x, int y) {
    constexpr int width = 23;
    constexpr int height = 14;
    constexpr int insets[height] = {5, 3, 2, 1, 1, 0, 0, 0, 0, 1, 1, 2, 3, 5};
    constexpr uint16_t halfCharcoal = (0x2945 & 0xf7de) >> 1;
    // Blend neutral charcoal only inside the capsule on the RGB565 sprite.
    if (auto* pixels = static_cast<uint16_t*>(_canvas.getBuffer())) {
        for (int row = 0; row < height; ++row) {
            uint16_t* line = pixels + (y + row) * _width + x;
            for (int col = insets[row]; col < width - insets[row]; ++col) {
                const uint16_t original = __builtin_bswap16(line[col]);
                line[col] = __builtin_bswap16(((original & 0xf7de) >> 1) + halfCharcoal);
            }
        }
    }
    constexpr uint16_t color = rvf::UiTheme::kWhite;
    _canvas.drawFastVLine(x + 16, y + 3, 6, color);
    _canvas.drawFastHLine(x + 6, y + 8, 11, color);
    _canvas.drawLine(x + 6, y + 8, x + 9, y + 5, color);
    _canvas.drawLine(x + 6, y + 8, x + 9, y + 11, color);
    _canvas.setTextSize(1);
    _canvas.setTextColor(rvf::UiTheme::kBlack);
    _canvas.setCursor(x + width + 6, y + 4);
    _canvas.print("Shutter");
    _canvas.setTextColor(color);
    _canvas.setCursor(x + width + 5, y + 3);
    _canvas.print("Shutter");
}
#endif

void DisplayUi::drawBoot(const rvf::UiViewModel& view) {
    const int16_t radius = static_cast<int16_t>(4 + 2 * view.sceneProgress);
    _canvas.fillCircle(_width / 2, _height / 2, radius, rvf::UiTheme::kWhite);
#ifdef RVF_CARDPUTER_ADV
    drawCenteredText("RICOH GR", 23, rvf::UiTheme::kWhite);
    drawCenteredText("Starting", 101, rvf::UiTheme::kGray);
#endif
}

void DisplayUi::drawPairingGuide(const rvf::UiViewModel& view) {
#ifdef RVF_CARDPUTER_ADV
    drawCenteredText("Select camera", 15, rvf::UiTheme::kWhite);
    const int16_t cardWidth = 68;
    const int16_t pitch = cardWidth + 6;
    const auto count = static_cast<int16_t>(rvf::cameraModelCount());
    const int16_t startX = (_width - pitch * count + 6) / 2;
    for (int16_t i = 0; i < count; ++i) {
        const int16_t x = startX + i * pitch;
        const bool selected = i == view.pairingGuideSelectedIndex;
        const uint16_t color = selected ? rvf::UiTheme::kGreen : rvf::UiTheme::kDarkGray;
        const char* label = rvf::cameraModelAt(i).label;
        _canvas.drawRoundRect(x, 37, cardWidth, 36, 5, color);
        _canvas.setTextSize(1);
        _canvas.setTextColor(selected ? rvf::UiTheme::kGreen : rvf::UiTheme::kWhite);
        _canvas.setCursor(x + (cardWidth - _canvas.textWidth(label)) / 2, 51);
        _canvas.print(label);
    }
    drawCenteredText(rvf::cameraModelAt(view.pairingGuideSelectedIndex).setupHint,
                     88, rvf::UiTheme::kGray);
    drawCenteredText(", / Select     Enter confirm", 113, rvf::UiTheme::kWhite);
#else
    drawCenteredText("PAIR CAMERA", 24, rvf::UiTheme::kWhite);
    drawCenteredText("B: SELECT", 48, rvf::UiTheme::kGray);

    constexpr int16_t optionX = 12;
    constexpr int16_t optionWidth = 111;
    constexpr int16_t optionHeight = 28;
    // Rows at 70 / 105 / 140 leave room for three models above "A: CONFIRM";
    // a fourth needs a tighter pitch or a scrolling list.
    constexpr int16_t firstOptionY = 70;
    constexpr int16_t optionPitch = 35;

    const auto drawOption = [this, optionX, optionWidth, optionHeight](
                                const char* label, int16_t y, bool selected) {
        const uint16_t color = selected ? rvf::UiTheme::kGreen : rvf::UiTheme::kDarkGray;
        _canvas.drawRect(optionX, y, optionWidth, optionHeight, color);
        if (selected) {
            _canvas.drawRect(optionX + 1, y + 1, optionWidth - 2, optionHeight - 2, color);
        }
        drawCenteredText(label, y + 13, selected ? rvf::UiTheme::kGreen : rvf::UiTheme::kWhite);
    };

    for (size_t i = 0; i < rvf::cameraModelCount(); ++i) {
        drawOption(rvf::cameraModelAt(i).label,
                   static_cast<int16_t>(firstOptionY + optionPitch * i),
                   i == view.pairingGuideSelectedIndex);
    }
    drawCenteredText("A: CONFIRM", 181, rvf::UiTheme::kWhite);
    drawCenteredText(rvf::cameraModelAt(view.pairingGuideSelectedIndex).setupHint,
                     207,
                     rvf::UiTheme::kGray);
#endif
}

void DisplayUi::drawWifiProvisioning(const rvf::UiViewModel& view) {
#ifdef RVF_CARDPUTER_ADV
    drawCenteredText("GR II Wi-Fi setup", 13, rvf::UiTheme::kWhite);
    if (view.wifiProvisioningPreparing) {
        drawCenteredText("Scanning for camera Wi-Fi", 61, rvf::UiTheme::kGreen);
        return;
    }
    drawCenteredText("Enter to type camera Wi-Fi details", 34, rvf::UiTheme::kGreen);
    drawCenteredText("Or join this hotspot from a phone", 54, rvf::UiTheme::kGray);
    drawCenteredText(safeText(view.provisioningSsid, "GR-II-Setup"), 68, rvf::UiTheme::kWhite);
    char passwordLine[40] = {};
    snprintf(passwordLine, sizeof(passwordLine), "Password %s", safeText(view.provisioningPassword));
    drawCenteredText(passwordLine, 82, rvf::UiTheme::kWhite);
    drawCenteredText(safeText(view.provisioningUrl, "http://192.168.4.1"), 96, rvf::UiTheme::kWhite);
    drawCenteredText("Esc / Del back", 116, rvf::UiTheme::kGray);
#else
    drawCenteredText("GR II WIFI SETUP", 28, rvf::UiTheme::kWhite);
    if (view.wifiProvisioningPreparing) {
        drawCenteredText("SCANNING CAMERA WIFI", 88, rvf::UiTheme::kGreen);
        drawCenteredText("PLEASE WAIT...", 122, rvf::UiTheme::kGray);
        drawCenteredText("NO BLUETOOTH", 184, rvf::UiTheme::kDarkGray);
        return;
    }
    drawCenteredText("1. PHONE JOIN", 61, rvf::UiTheme::kGray);
    drawCenteredText(safeText(view.provisioningSsid, "GR-II-Setup"), 83, rvf::UiTheme::kGreen);
    char passwordLine[40] = {0};
    snprintf(passwordLine, sizeof(passwordLine), "PASSWORD: %s",
             safeText(view.provisioningPassword, "SEE SCREEN"));
    drawCenteredText(passwordLine, 112, rvf::UiTheme::kGray);
    drawCenteredText("2. OPEN IN BROWSER", 151, rvf::UiTheme::kGray);
    drawCenteredText(safeText(view.provisioningUrl, "http://192.168.4.1"), 174,
                     rvf::UiTheme::kGreen);
    drawCenteredText("HOLD B: CANCEL", 211, rvf::UiTheme::kDarkGray);
#endif
}

#ifdef RVF_CARDPUTER_ADV
void DisplayUi::showWifiEntry(const String& ssid, size_t passwordLength, bool editingPassword,
                              const char* error) {
    if (!setOrientation(rvf::UiOrientation::Portrait)) return;
    clear(rvf::UiTheme::kBlack);
    drawCenteredText("GR II camera Wi-Fi", 10, rvf::UiTheme::kWhite);

    char passwordLabel[26] = {};
    const size_t maskLength = std::min<size_t>(passwordLength, 22);
    std::fill_n(passwordLabel, maskLength, '*');
    if (passwordLength > maskLength) memcpy(passwordLabel + maskLength, "...", 3);
    const auto field = [&](const char* label, const char* text, int16_t y, bool selected) {
        const uint16_t color = selected ? rvf::UiTheme::kGreen : rvf::UiTheme::kGray;
        _canvas.drawRoundRect(69, y, 160, 23, 4, color);
        _canvas.setTextSize(1);
        _canvas.setTextColor(color, rvf::UiTheme::kBlack);
        _canvas.setCursor(11, y + 8);
        _canvas.print(label);
        _canvas.setTextColor(rvf::UiTheme::kWhite, rvf::UiTheme::kBlack);
        _canvas.setCursor(74, y + 8);
        const size_t length = strlen(text);
        _canvas.print(text + (length > 25 ? length - 25 : 0));
    };
    field("SSID", ssid.c_str(), 33, !editingPassword);
    field("Password", passwordLabel, 63, editingPassword);
    if (error != nullptr) drawCenteredText(error, 94, rvf::UiTheme::kRed);
    drawCenteredText(editingPassword ? "Tab field   Enter join   Esc back"
                                     : "Tab field   Enter next   Esc back",
                     115, rvf::UiTheme::kGray);
    _sceneDrawn = false;
    pushCanvas();
}
#endif

void DisplayUi::drawConnecting(const rvf::UiViewModel& view) {
#ifdef RVF_CARDPUTER_ADV
    const bool pairing = view.scene == rvf::UiScene::Pairing;
    const char* status = safeText(view.errorTitle);
    const bool joiningWifi = strcmp(status, "Connecting WiFi") == 0;
    const bool readingParams = strcmp(status, "Reading WiFi details") == 0;
    const bool openingPreview = strcmp(status, "Starting LiveView") == 0;
    const char* title = pairing ? "Pairing camera" : "Connecting camera";
    if (joiningWifi) title = "Joining camera WiFi";
    if (readingParams) title = "Reading camera WiFi details";
    if (openingPreview) title = "Opening live view";
    drawCenteredText(title, 15, rvf::UiTheme::kWhite);
    if (joiningWifi) drawCenteredText(view.errorDetail, 93, rvf::UiTheme::kWhite);
    drawCenteredText(joiningWifi || readingParams || openingPreview ? "Esc / Del back" :
                     (pairing ? "Camera menu: Execute Pairing" : "Hold B to reset pairing"),
                     113, rvf::UiTheme::kGray);
#endif
    const float progress = rvf::uiSmoothStep(view.sceneProgress);
    const int16_t centerX = _width / 2;
    const int16_t centerY = _height / 2;
    const int16_t leftStart = _width * 24 / 100;
    const int16_t rightStart = _width - leftStart;
    const int16_t leftX = static_cast<int16_t>(leftStart + (centerX - leftStart) * progress);
    const int16_t rightX = static_cast<int16_t>(rightStart + (centerX - rightStart) * progress);
    const int16_t dotRadius = rvf::UiTheme::kConnectDotDiameter / 2;
    if (!view.bleConnected) {
        _canvas.fillCircle(leftX, centerY, dotRadius, rvf::UiTheme::kGreen);
        _canvas.fillCircle(rightX, centerY, dotRadius, rvf::UiTheme::kGreen);
    } else {
        const float merge = (progress - 0.94f) / 0.06f;
        const int16_t mergedRadius = static_cast<int16_t>(dotRadius +
            (rvf::UiTheme::kConnectMergedDiameter / 2 - dotRadius) * rvf::uiClamp01(merge));
        _canvas.fillCircle(centerX, centerY, mergedRadius, rvf::UiTheme::kGreen);
    }
}

void DisplayUi::drawRemote(const rvf::UiViewModel& view) {
    const int16_t centerX = _width / 2;
    const int16_t centerY = _height / 2;
    const float scale = 1.0f - (1.0f - rvf::UiTheme::kRemoteFocusScalePct / 100.0f) *
                                     view.focusProgress;
    const int16_t radius = static_cast<int16_t>(rvf::UiTheme::kRemoteApertureDiameter * scale / 2.0f);
    const uint16_t ringColor = view.focusProgress > 0.0f ? rvf::UiTheme::kGreen : rvf::UiTheme::kWhite;
    if (view.focusActive && view.focusProgress <= 0.0f) {
        _canvas.drawCircle(centerX, centerY, radius + 3, rvf::UiTheme::kDarkGray);
    }
    _canvas.drawCircle(centerX, centerY, radius, ringColor);
    _canvas.drawCircle(centerX, centerY, radius - 1, ringColor);
    _canvas.fillCircle(centerX,
                       centerY,
                       rvf::UiTheme::kRemoteCoreDiameter / 2,
                       rvf::UiTheme::kWhite);
    drawBatteryIndicator(view);
#ifdef RVF_CARDPUTER_ADV
    drawCenteredText("Remote shutter", 14, rvf::UiTheme::kWhite);
    if (view.previewSetupError != nullptr && view.previewSetupError[0] != '\0') {
        drawCenteredText(view.previewSetupError, 100, rvf::UiTheme::kRed);
        drawCenteredText("Enter shoot    V retry view", 117, rvf::UiTheme::kWhite);
    } else {
        drawCenteredText("Enter shoot     V live view", 112, rvf::UiTheme::kGray);
    }
#endif
}

void DisplayUi::drawReset(const rvf::UiViewModel& view) {
#ifdef RVF_CARDPUTER_ADV
    drawCenteredText("Reset pairing", 15, rvf::UiTheme::kWhite);
#endif
    const int16_t centerX = _width / 2;
    const int16_t centerY = _height / 2;
    if (view.resetSplitActive) {
        const float progress = rvf::uiEaseOut(view.resetSplitProgress);
        const int16_t offset = static_cast<int16_t>(rvf::UiTheme::kResetSplitDistance * progress);
        _canvas.fillCircle(centerX - offset, centerY, 10, rvf::UiTheme::kRed);
        _canvas.fillCircle(centerX + offset, centerY, 10, rvf::UiTheme::kRed);
    } else {
        _canvas.fillCircle(centerX,
                           centerY,
                           rvf::UiTheme::kResetCircleDiameter / 2,
                           rvf::UiTheme::kGreen);
    }

    const int16_t barWidth = _width * rvf::UiTheme::kResetProgressWidthPct / 100;
    const int16_t barX = (_width - barWidth) / 2;
    const int16_t barY = _height - rvf::UiTheme::kResetProgressBottom -
                         rvf::UiTheme::kResetProgressHeight;
    _canvas.fillRect(barX, barY, barWidth, rvf::UiTheme::kResetProgressHeight,
                     rvf::UiTheme::kDarkGray);
    _canvas.fillRect(barX,
                     barY,
                     static_cast<int16_t>(barWidth * rvf::uiClamp01(view.resetProgress)),
                     rvf::UiTheme::kResetProgressHeight,
                     rvf::UiTheme::kRed);
}

void DisplayUi::drawSleep(const rvf::UiViewModel& view) {
#ifdef RVF_CARDPUTER_ADV
    drawCenteredText("Camera asleep", 15, rvf::UiTheme::kWhite);
    drawCenteredText("Enter reconnect", 112, rvf::UiTheme::kGray);
#endif
    const int16_t drift = static_cast<int16_t>(12.0f * view.sleepProgress);
    _canvas.setTextSize(2);
    _canvas.setTextColor(rvf::UiTheme::kSleepGray, rvf::UiTheme::kBlack);
    _canvas.setCursor(_width / 2 - 12, _height / 2 - 12 + drift);
    _canvas.print("Z");
    _canvas.setTextSize(1);
    _canvas.setCursor(_width / 2 + 5, _height / 2 + drift);
    _canvas.print("z");
}

void DisplayUi::drawDisconnected(const rvf::UiViewModel& view) {
#ifdef RVF_CARDPUTER_ADV
    drawCenteredText("Camera disconnected", 15, rvf::UiTheme::kWhite);
    drawCenteredText("Hold B to reset pairing", 112, rvf::UiTheme::kGray);
#endif
    const int16_t centerX = _width / 2;
    const int16_t centerY = _height / 2;
    const int16_t offset = static_cast<int16_t>(rvf::UiTheme::kResetSplitDistance * view.sceneProgress);
    _canvas.fillCircle(centerX - offset, centerY, 8, rvf::UiTheme::kGray);
    _canvas.fillCircle(centerX + offset, centerY, 8, rvf::UiTheme::kGray);
}

void DisplayUi::drawCenteredText(const char* text, int16_t y, uint16_t color) {
    char clipped[41];
    const size_t maxChars = _width < _height ? 20 : 36;
    snprintf(clipped, sizeof(clipped), "%.*s", static_cast<int>(maxChars), safeText(text));
    _canvas.setTextSize(1);
    _canvas.setTextColor(color, rvf::UiTheme::kBlack);
    const int16_t x = std::max<int16_t>(0, (_width - static_cast<int16_t>(strlen(clipped) * 6)) / 2);
    _canvas.setCursor(x, y);
    _canvas.print(clipped);
}

void DisplayUi::drawError(const rvf::UiViewModel& view) {
    _canvas.fillCircle(_width / 2, _height / 2 - 24, 8, rvf::UiTheme::kRed);
    drawCenteredText(safeText(view.errorTitle, "Camera unavailable"), _height / 2, rvf::UiTheme::kWhite);
    drawCenteredText(safeText(view.errorDetail, "Press A to retry"), _height / 2 + 14, rvf::UiTheme::kGray);
}

void DisplayUi::drawBatteryIndicator(const rvf::UiViewModel& view) {
    const int percent = view.deviceBatteryPercent;
    const int16_t x = _width - 22;
    const int16_t y = 7;
    if (view.deviceCharging) {
        // Primitive lightning glyph avoids depending on Unicode font support.
        const int16_t boltX = x - 8;
        _canvas.drawLine(boltX + 5, y, boltX + 1, y + 4, rvf::UiTheme::kGreen);
        _canvas.drawLine(boltX + 1, y + 4, boltX + 4, y + 4, rvf::UiTheme::kGreen);
        _canvas.drawLine(boltX + 4, y + 4, boltX, y + 8, rvf::UiTheme::kGreen);
    }
    _canvas.drawRect(x, y, 14, 8, rvf::UiTheme::kWhite);
    _canvas.fillRect(x + 14, y + 2, 2, 4, rvf::UiTheme::kWhite);
    if (percent >= 0) {
        const int16_t fill = std::max<int16_t>(1, std::min<int16_t>(10, percent / 10));
        const uint16_t color = percent < 20 ? rvf::UiTheme::kRed : rvf::UiTheme::kWhite;
        _canvas.fillRect(x + 2, y + 2, fill, 4, color);
    }
}

void DisplayUi::drawShutterOverlay(const rvf::UiViewModel& view) {
    if (!view.shutterOverlayActive) return;
    if (_orientation == rvf::UiOrientation::Portrait) {
        const float intensity = 1.0f - rvf::uiEaseOut(view.overlayProgress);
        _canvas.fillScreen(view.shutterFailed ?
                               static_cast<uint16_t>((static_cast<uint16_t>(31 * intensity) << 11)) :
                               gray565(intensity));
        return;
    }

    const float triangular = view.overlayProgress <= 0.5f
                                 ? view.overlayProgress * 2.0f
                                 : (1.0f - view.overlayProgress) * 2.0f;
    const int16_t thickness = std::max<int16_t>(1,
        static_cast<int16_t>(rvf::UiTheme::kShutterFrameWidth * rvf::uiEaseOut(triangular)));
    const uint16_t color = view.shutterFailed ? rvf::UiTheme::kRed : rvf::UiTheme::kWhite;
    _canvas.fillRect(0, 0, _width, thickness, color);
    _canvas.fillRect(0, _height - thickness, _width, thickness, color);
    _canvas.fillRect(0, 0, thickness, _height, color);
    _canvas.fillRect(_width - thickness, 0, thickness, _height, color);
}

void DisplayUi::showBoot(const char*) {
    rvf::UiViewModel view;
    view.scene = rvf::UiScene::Boot;
    view.orientation = rvf::UiOrientation::Portrait;
    view.nowMs = millis();
    view.sceneProgress = 0.5f;
    _sceneDrawn = false;
    render(view);
}

void DisplayUi::showStatus(const char*, const char*, const char*, const char*) {
    rvf::UiViewModel view;
    view.scene = rvf::UiScene::Pairing;
    view.orientation = rvf::UiOrientation::Portrait;
    view.nowMs = millis();
    view.sceneProgress = 0.25f;
    _sceneDrawn = false;
    render(view);
}

void DisplayUi::showStatus(const String& line1, const String& line2, const String& line3, const String& line4) {
    showStatus(line1.c_str(), line2.c_str(), line3.c_str(), line4.c_str());
}

void DisplayUi::showError(const char* message, const char* detail) {
    rvf::UiViewModel view;
    view.scene = rvf::UiScene::Error;
    view.orientation = rvf::UiOrientation::Portrait;
    view.nowMs = millis();
    view.errorTitle = message;
    view.errorDetail = detail;
    _sceneDrawn = false;
    render(view);
}

void DisplayUi::showError(const String& message, const String& detail) {
    showError(message.c_str(), detail.c_str());
}

void DisplayUi::showPasskeyEntry(const uint8_t digits[6], uint8_t activeIndex, uint8_t remainingSec) {
    if (!setOrientation(rvf::UiOrientation::Portrait) || !_canvasReady) return;
    clear(rvf::UiTheme::kBlack);

#ifdef RVF_CARDPUTER_ADV
    drawCenteredText("Enter the six-digit camera code", 16, rvf::UiTheme::kWhite);
    const int16_t cellW = 28;
    const int16_t cellH = 32;
    const int16_t gap = 5;
#else
    drawCenteredText("PAIRING PASSKEY", 26, rvf::UiTheme::kGreen);
    drawCenteredText("Match camera code", 44, rvf::UiTheme::kGray);

    // Keep all six cells inside the StickS3's 135-pixel portrait width.
    const int16_t cellW = 16;
    const int16_t cellH = 30;
    const int16_t gap = 3;
#endif
    const int16_t totalW = 6 * cellW + 5 * gap;
    const int16_t startX = (_width - totalW) / 2;
#ifdef RVF_CARDPUTER_ADV
    const int16_t y = 39;
#else
    const int16_t y = _height / 2 - cellH / 2;
#endif

    _canvas.setTextSize(2);
    for (uint8_t i = 0; i < 6; ++i) {
        const int16_t x = startX + i * (cellW + gap);
        const bool active = i == activeIndex;
        const bool confirmed = i < activeIndex;
        const uint16_t frame = active ? rvf::UiTheme::kGreen : rvf::UiTheme::kDarkGray;
        const uint16_t text = active ? rvf::UiTheme::kGreen :
                              (confirmed ? rvf::UiTheme::kWhite : rvf::UiTheme::kGray);
        _canvas.drawRoundRect(x, y, cellW, cellH, 4, frame);
        _canvas.setTextColor(text, rvf::UiTheme::kBlack);
#ifdef RVF_CARDPUTER_ADV
        _canvas.setCursor(x + (cellW - 12) / 2, y + 8);
        _canvas.print(confirmed ? static_cast<char>('0' + digits[i]) : '-');
#else
        _canvas.setCursor(x + 2, y + 7);
        _canvas.print(static_cast<char>('0' + (digits[i] % 10)));
#endif
    }

    _canvas.setTextSize(1);
#ifdef RVF_CARDPUTER_ADV
    if (remainingSec > 0) {
#else
    if (activeIndex < 6 && remainingSec > 0) {
#endif
        // The camera abandons the pairing at its own deadline; show what is
        // left so a slow entry is restarted rather than typed into the void.
        char countdown[16] = {0};
        snprintf(countdown, sizeof(countdown), "%us left", static_cast<unsigned>(remainingSec));
        drawCenteredText(countdown, y + cellH + 14,
                         remainingSec <= 10 ? rvf::UiTheme::kRed : rvf::UiTheme::kGray);
    }
#ifdef RVF_CARDPUTER_ADV
    if (activeIndex >= 6 && remainingSec == 0) {
        drawCenteredText("Pairing...", 109, rvf::UiTheme::kGreen);
    } else {
        drawCenteredText("Del edit  Enter pair  Esc cancel", 110, rvf::UiTheme::kWhite);
    }
#else
    if (activeIndex >= 6) {
        drawCenteredText("Submitting...", _height - 28, rvf::UiTheme::kGreen);
    } else {
        drawCenteredText("A:+1  B:next", _height - 38, rvf::UiTheme::kWhite);
        drawCenteredText("Hold A:submit", _height - 24, rvf::UiTheme::kWhite);
    }
#endif
    pushCanvas();
}
