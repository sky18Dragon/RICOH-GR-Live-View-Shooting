#pragma once

#include <cstdint>

namespace rvf {

struct PreviewRect {
    int x;
    int y;
    int width;
    int height;
};

enum class PreviewOverlayMode : uint8_t {
    Guides,
    Full,
    Clean,
};

inline PreviewRect fitPreviewRect(int areaWidth, int areaHeight, int imageWidth, int imageHeight) {
    int width = areaWidth;
    int height = areaWidth * imageHeight / imageWidth;
    if (height > areaHeight) {
        height = areaHeight;
        width = areaHeight * imageWidth / imageHeight;
    }
    return {(areaWidth - width) / 2, (areaHeight - height) / 2, width, height};
}

enum class UiOrientation : uint8_t {
    Portrait,
    Landscape,
};

enum class UiScene : uint8_t {
    Boot,
    PairingGuide,
    WifiProvisioning,
    Pairing,
    Connecting,
    RemoteReady,
    LivePreview,
    CameraSleep,
    ResetPairing,
    Disconnected,
    Error,
};

enum class UiSound : uint8_t {
    None,
    FocusTick,
    ShutterClick,
    Success,
    Error,
};

inline const char* uiSceneName(UiScene scene) {
    switch (scene) {
        case UiScene::Boot: return "Boot";
        case UiScene::PairingGuide: return "PairingGuide";
        case UiScene::WifiProvisioning: return "WifiProvisioning";
        case UiScene::Pairing: return "Pairing";
        case UiScene::Connecting: return "Connecting";
        case UiScene::RemoteReady: return "RemoteReady";
        case UiScene::LivePreview: return "LivePreview";
        case UiScene::CameraSleep: return "CameraSleep";
        case UiScene::ResetPairing: return "ResetPairing";
        case UiScene::Disconnected: return "Disconnected";
        case UiScene::Error: return "Error";
    }
    return "Unknown";
}

}  // namespace rvf
