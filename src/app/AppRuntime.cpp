#include "AppRuntime.h"

#include <algorithm>
#include <cstdio>

#include "../ui/UiCoordinator.h"

namespace rvf {
namespace {

PreviewOverlayMode nextPreviewOverlayMode(PreviewOverlayMode mode) {
    switch (mode) {
        case PreviewOverlayMode::Guides: return PreviewOverlayMode::Full;
        case PreviewOverlayMode::Full: return PreviewOverlayMode::Clean;
        case PreviewOverlayMode::Clean: return PreviewOverlayMode::Guides;
    }
    return PreviewOverlayMode::Guides;
}

}  // namespace

void AppRuntime::startCamera() {
    _camera.runStartupFlow(_pairingGuide.active());
    if (_pairingGuide.active()) {
        _camera.onModelSelectionShown();
        _platform.refreshUi();
    }
}

void AppRuntime::tick() {
    if (_camera.provisioningActive()) {
        serviceProvisioning();
        return;
    }
    if (_camera.beginTick(_platform.nowMs())) {
        handleButtons();
    }
    if (_pairingGuide.active()) {
        _platform.serviceDevicePower();
        _platform.refreshUi();
        _platform.idle();
        return;
    }
    if (_camera.autoPowerOffDue()) {
        _platform.logLine("Power: CameraSleep idle timeout reached");
        _platform.shutdown();
        return;
    }
    _camera.serviceFlowTick();
    _platform.superviseSystem();
    _camera.serviceBackgroundTick();
    _platform.serviceDevicePower();
    _platform.refreshUi();
    _platform.idle();
}

UiOrientation AppRuntime::applyPreviewOrientation(UiOrientation sensed) {
    const UiOrientation orientation = _previewControl == PreviewControl::Keyboard
        ? (_keyboardPreviewEnabled ? UiOrientation::Landscape : UiOrientation::Portrait)
        : UiCoordinator::resolvePreviewOrientation(sensed, _liveViewLocked);
    _camera.setUiPreviewIntent(orientation == UiOrientation::Landscape,
                               _pairingGuide.active());
    return orientation;
}

void AppRuntime::requestModelSelection(CameraModelId defaultModel) {
    _pairingGuide.activate(defaultModel);
}

void AppRuntime::handleButtons() {
    const ButtonEvents events = _platform.pollButtons();

    if (events.powerOff || _platform.pollPowerButtonHold()) {
        _platform.shutdown();
        return;
    }

    if (_pairingGuide.active()) {
        const PairingGuideAction action = _pairingGuide.handle(events);
        // Never forward guide A/B input into the global UI command/animation
        // pipeline. This prevents shutter, mirror, LiveView lock and reset actions.
        if (action == PairingGuideAction::Confirmed) {
            (void)_camera.confirmModel(_pairingGuide.selection());
        } else {
            _platform.refreshUi(ButtonEvents{});
        }
        return;
    }

    if (_previewControl == PreviewControl::Keyboard && handleKeyboardNavigation(events.menuCommand)) {
        _platform.refreshUi(events);
        return;
    }

    const UserCommand command = ButtonInput::commandFromEvents(events);

    if (command == UserCommand::ResetPairing) {
        _liveViewLocked = false;
        _camera.resetPairing();
        return;
    }

    if (command == UserCommand::ToggleDisplayMirror) {
        _platform.toggleDisplayMirror();
    }

    if (command == UserCommand::ToggleLiveViewLock) {
        toggleLiveViewLock();
    }

    if (command == UserCommand::Shoot) {
        if (_previewControl == PreviewControl::Keyboard && _previewFocusPointSelected &&
            _keyboardPreviewEnabled && _camera.previewActive() && _camera.supportsPreviewFocusPoint()) {
            PreviewFocusPoint point = _previewFocusPoint;
            if (_platform.displayMirrored()) point.x = 100 - point.x;
            _camera.shootAt(point);
        } else {
            _camera.shoot();
        }
    }
    _platform.refreshUi(events);
}

bool AppRuntime::handleKeyboardNavigation(UserCommand command) {
    switch (command) {
        case UserCommand::Back:
            stopKeyboardPreview();
            return true;
        case UserCommand::CyclePreviewOverlay:
            if (_keyboardPreviewEnabled && _camera.previewActive()) {
                _previewOverlayMode = nextPreviewOverlayMode(_previewOverlayMode);
            }
            return true;
        case UserCommand::Left: movePreviewFocusPoint(-5, 0); return true;
        case UserCommand::Right: movePreviewFocusPoint(5, 0); return true;
        case UserCommand::Up: movePreviewFocusPoint(0, -5); return true;
        case UserCommand::Down: movePreviewFocusPoint(0, 5); return true;
        default: return false;
    }
}

void AppRuntime::movePreviewFocusPoint(int dx, int dy) {
    if (!_keyboardPreviewEnabled || !_camera.previewActive() || !_camera.supportsPreviewFocusPoint()) return;
    _previewFocusPoint.x = static_cast<uint8_t>(std::max(5, std::min(95, _previewFocusPoint.x + dx)));
    _previewFocusPoint.y = static_cast<uint8_t>(std::max(5, std::min(95, _previewFocusPoint.y + dy)));
    _previewFocusPointSelected = true;
}

void AppRuntime::serviceProvisioning() {
    _camera.serviceProvisioningPortal();
    const ButtonEvents events = _platform.pollButtons();

    if (events.powerOff || _platform.pollPowerButtonHold()) {
        _camera.stopProvisioning();
        _platform.shutdown();
        return;
    }

    if (_camera.handleProvisioningInput(events.resetPairing ||
        (_previewControl == PreviewControl::Keyboard && events.menuCommand == UserCommand::Back))) {
        _platform.refreshUi(ButtonEvents{});
        return;
    }

    _platform.serviceDevicePower();
    _platform.refreshUi(events);
    _platform.idle();
}

void AppRuntime::toggleLiveViewLock() {
    if (_previewControl == PreviewControl::Keyboard) {
        toggleKeyboardPreview();
        return;
    }
    // The UI may already have rendered the portrait remote scene one loop before
    // serviceCameraFlowIfNeeded() acts on the orientation change. Keep that
    // one-loop handoff available for a Button B double-click while the underlying
    // LiveView session is still active.
    if (!_liveViewLocked && !_camera.previewActive()) {
        _platform.logLine("LiveView lock: ignored outside LiveView");
        return;
    }
    _liveViewLocked = !_liveViewLocked;
    char line[40];
    std::snprintf(line, sizeof(line), "LiveView lock: enabled=%d\n", _liveViewLocked ? 1 : 0);
    _platform.log(line);
}

void AppRuntime::toggleKeyboardPreview() {
    if (_previewControl != PreviewControl::Keyboard || _pairingGuide.active() ||
        _camera.provisioningActive()) {
        return;
    }
    if (_keyboardPreviewEnabled) stopKeyboardPreview();
    else _keyboardPreviewEnabled = true;
    _platform.logLine(_keyboardPreviewEnabled ? "Keyboard: LiveView on" : "Keyboard: LiveView off");
}

void AppRuntime::stopKeyboardPreview() {
    if (_previewControl != PreviewControl::Keyboard) return;
    _keyboardPreviewEnabled = false;
    _previewOverlayMode = PreviewOverlayMode::Guides;
    _previewFocusPointSelected = false;
    _previewFocusPoint = {};
}

}  // namespace rvf
