#pragma once

#include <cstdint>

#include "ButtonInput.h"
#include "UiAnimator.h"
#include "UiSnapshot.h"
#include "UiTypes.h"

namespace rvf {

struct UiViewModel {
    UiScene scene = UiScene::Boot;
    UiOrientation orientation = UiOrientation::Portrait;
    uint32_t nowMs = 0;
    float sceneProgress = 0.0f;
    float focusProgress = 0.0f;
    float resetProgress = 0.0f;
    float resetSplitProgress = 0.0f;
    float overlayProgress = 0.0f;
    float sleepProgress = 0.0f;
    bool focusActive = false;
    bool shutterOverlayActive = false;
    bool shutterFailed = false;
    bool resetSplitActive = false;
    bool bleConnected = false;
    uint8_t pairingGuideSelectedIndex = 0;
    bool wifiProvisioningPreparing = false;
    const char* provisioningSsid = nullptr;
    const char* provisioningPassword = nullptr;
    const char* provisioningUrl = nullptr;
    const char* previewSetupError = nullptr;
    bool shouldRenderLivePreview = false;
    bool hasFrame = false;
    PreviewOverlayMode previewOverlayMode = PreviewOverlayMode::Guides;
    bool previewFocusPointSupported = false;
    uint8_t previewFocusX = 50;
    uint8_t previewFocusY = 50;
    int8_t deviceBatteryPercent = -1;
    bool deviceCharging = false;
    const char* errorTitle = nullptr;
    const char* errorDetail = nullptr;
};

class UiCoordinator {
public:
    void begin(uint32_t nowMs);
    void update(const UiSnapshot& snapshot,
                const ButtonEvents& input,
                UiOrientation sensedOrientation,
                uint32_t nowMs);

    void notifyShutterStarted(uint32_t nowMs);
    void notifyShutterResult(bool success, uint32_t nowMs);
    void notifyResetTriggered(uint32_t nowMs);
    void notifyManualWake(uint32_t nowMs);

    const UiViewModel& viewModel() const { return _view; }
    bool shouldRenderLivePreview() const { return _view.shouldRenderLivePreview; }
    UiSound consumeSound();

    static UiScene selectScene(const UiSnapshot& snapshot,
                               UiOrientation orientation,
                               bool resetVisualActive = false);
    static UiOrientation resolvePreviewOrientation(UiOrientation sensedOrientation,
                                                   bool liveViewLocked);

private:
    static UiOrientation desiredOrientation(UiScene scene, UiOrientation sensed);
    void requestSound(UiSound sound);

    UiViewModel _view;
    UiScene _lastScene = UiScene::Boot;
    uint32_t _sceneChangedAtMs = 0;
    bool _focusTickPlayed = false;
    bool _shutterPreparing = false;
    uint32_t _lastFocusTickAtMs = 0;
    AnimationState _shutterOverlay;
    AnimationState _resetSplit;
    AnimationState _wakePulse;
    UiSound _pendingSound = UiSound::None;
};

}  // namespace rvf
