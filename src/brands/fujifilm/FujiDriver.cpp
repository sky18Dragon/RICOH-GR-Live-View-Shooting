#include "FujiDriver.h"

#include <cstdio>

#include "../../camera_sleep_policy.h"
#include "FujiModels.h"

namespace rvf {

namespace {

// One round is about 2 s. Pairing leaves time to open the camera's menu.
constexpr uint8_t kPairingScanRounds = 30;
constexpr uint8_t kReconnectScanRounds = 5;
// After a link that broke, the camera stays silent for up to about 77 s while
// it waits for its old client.
constexpr uint8_t kRestoreScanRounds = 45;
constexpr uint8_t kConnectAttempts = 3;
// The camera may end the first link right after the code is confirmed and
// expects the paired device to come back.
constexpr uint32_t kPairingSettleMs = 10000;
// Same as the Ricoh driver.
constexpr uint32_t kAsleepPowerOffMs = 30000;

// Without any frame in between. The second try starts from a new Bluetooth
// link: the camera may not open its access point twice on the same one.
constexpr uint8_t kOpenAttempts = 2;
constexpr uint32_t kReopenDelayMs = 1000;
// The camera stays in its remote screen while live view is open, so portrait
// closes it. The delay only absorbs an accidental tilt: reopening takes 10 s.
constexpr uint32_t kPortraitKeepMs = 1500;
// The camera takes about 5 s to leave that screen after a clean close. After a
// lost connection it can take over a minute; do not block the shutter so long.
constexpr uint32_t kCameraLeaveMs = 10000;
// A dead connection is noticed sooner by IFujiLiveView. This only covers a
// camera that still answers but sends no frames, as during a long exposure.
constexpr uint32_t kFrameStallMs = 15000;
constexpr uint32_t kStatsIntervalMs = 10000;

}  // namespace

void FujiDriver::begin(ICameraHost& host) {
    _host = &host;
    _pairedSerial = _store.loadSerial();
    if (_pairedSerial.empty()) _host->requestModelSelection(kFujiModelX100vi);
}

bool FujiDriver::attachPreviewBuffer(uint8_t* buffer,
                                     size_t capacity,
                                     PreviewFrameBufferStorage) {
    _frameBuffer = buffer;
    _frameCapacity = capacity;
    return buffer != nullptr && capacity > 0;
}

void FujiDriver::runStartupFlow(bool modelSelectionActive) {
    if (!modelSelectionActive) startReconnect(kReconnectScanRounds);
}

void FujiDriver::onModelSelectionShown() {}

bool FujiDriver::beginTick(uint32_t nowMs) {
    _nowMs = nowMs;
    if (_stateChanged) {
        // Time in a state starts here, not in setState(): connecting can block
        // for long after the tick time was taken.
        _stateSinceMs = nowMs;
        _stateChanged = false;
    }
    return true;
}

bool FujiDriver::autoPowerOffDue() const {
    return cameraSleepAutoPowerOffDue(_state == State::Asleep && !_stateChanged, _stateSinceMs, _nowMs,
                                      kAsleepPowerOffMs);
}

void FujiDriver::serviceFlowTick() {
    switch (_state) {
        case State::Searching:
            searchOnce();
            break;
        case State::Connecting:
            connectOnce();
            break;
        case State::Ready:
            if (!_link.connected()) {
                onLinkLost();
            } else if (_landscape) {
                requestPreview(0);
            } else {
                _openAttemptsLeft = kOpenAttempts;
            }
            break;
        case State::OpeningPreview:
            if (!_link.connected()) {
                onLinkLost();
            } else if (!_landscape) {
                setState(State::ClosingPreview);
            } else if (_nowMs - _stateSinceMs >= _openDelayMs) {
                openPreview();
            }
            break;
        case State::Previewing:
            servicePreview();
            break;
        case State::ClosingPreview:
            if (!_link.connected()) {
                onLinkLost();
            } else if (!_link.accessPointOpen() || _nowMs - _stateSinceMs >= kCameraLeaveMs) {
                setState(State::Ready);
            }
            break;
        case State::PreviewFailed:
            if (!_landscape) setState(State::ClosingPreview);
            break;
        case State::Unpaired:
        case State::Asleep:
        case State::Failed:
            break;
    }
}

void FujiDriver::serviceBackgroundTick() {}
void FujiDriver::setUiPreviewIntent(bool landscape, bool modelSelectionActive) {
    const bool wanted = landscape && !modelSelectionActive;
    if (_landscape && !wanted) _portraitSinceMs = _nowMs;
    _landscape = wanted;
}

bool FujiDriver::confirmModel(CameraModelId) {
    startPairing();
    return true;
}

void FujiDriver::resetPairing() {
    // Leave Failed first: the UI ranks an error above the model picker.
    setState(State::Unpaired);
    _host->onPairingResetStarted();
    _host->releaseLiveViewLock();
    closePreview();
    _link.disconnect();
    const bool cleared = _store.clear();
    const bool forgotten = _link.forgetBonds();
    if (!cleared || !forgotten) {
        fail("Reset failed", "Hold B to retry");
        return;
    }
    _pairedSerial.clear();
    _host->requestModelSelection(kFujiModelX100vi);
}

void FujiDriver::shoot() {
    switch (_state) {
        case State::Previewing:
            if (_shotPending) break;
            _shotPending = true;
            _host->onShutterStarted();
            _liveView.requestShot();
            break;
        case State::Ready:
            _host->onShutterStarted();
            _host->refreshUi();
            // Never repeated on failure: the first try may have taken a picture.
            _host->onShutterResult(_link.shoot());
            break;
        case State::Asleep:
        case State::Failed:
            _openAttemptsLeft = kOpenAttempts;
            if (_pairedSerial.empty()) {
                startPairing();
            } else {
                startReconnect(kReconnectScanRounds);
            }
            _host->onManualWake();
            break;
        case State::Unpaired:
        case State::Searching:
        case State::Connecting:
        case State::OpeningPreview:
        case State::ClosingPreview:
            break;
        case State::PreviewFailed:
            _openAttemptsLeft = kOpenAttempts;
            requestPreview(0);
            break;
    }
}

void FujiDriver::shutdown() {
    closePreview();
    _link.disconnect();
}

bool FujiDriver::provisioningActive() const { return false; }
void FujiDriver::serviceProvisioningPortal() {}
void FujiDriver::stopProvisioning() {}
bool FujiDriver::handleProvisioningInput(bool) { return false; }

bool FujiDriver::previewRunning() const { return _state == State::Previewing; }
bool FujiDriver::previewActive() const { return previewRunning(); }

CameraStatus FujiDriver::status() const {
    CameraStatus status;
    status.cameraModel = kFujiModels[kFujiDefaultModelIndex].label;
    status.linkHealthy = _link.connected();
    status.shutterReady = (_state == State::Ready || _state == State::Previewing) && status.linkHealthy;
    status.previewRunning = previewRunning();
    // servicePreview() watches the stream itself; the supervisor only logs.
    status.liveviewEnabled = false;
    switch (_state) {
        case State::Unpaired:
            status.phase = CameraPhase::Idle;
            status.stateName = "Unpaired";
            break;
        case State::Searching:
            status.phase = CameraPhase::Searching;
            status.stateName = "Searching";
            break;
        case State::Connecting:
            status.phase = CameraPhase::Connecting;
            status.stateName = "Connecting";
            break;
        case State::Ready:
            status.phase = CameraPhase::Ready;
            status.stateName = "Ready";
            break;
        case State::OpeningPreview:
            status.phase = CameraPhase::Connecting;
            status.stateName = "OpeningPreview";
            break;
        case State::Previewing:
            status.phase = CameraPhase::Previewing;
            status.stateName = "Previewing";
            break;
        case State::ClosingPreview:
            status.phase = CameraPhase::Connecting;
            status.stateName = "ClosingPreview";
            break;
        case State::PreviewFailed:
            status.phase = CameraPhase::Error;
            status.stateName = "PreviewFailed";
            break;
        case State::Asleep:
            status.phase = CameraPhase::Sleeping;
            status.stateName = "Asleep";
            break;
        case State::Failed:
            status.phase = CameraPhase::Error;
            status.stateName = "Failed";
            break;
    }
    return status;
}

void FujiDriver::setState(State state) {
    _state = state;
    _stateChanged = true;
}

void FujiDriver::startPairing() {
    // Only an explicit pairing drops old keys.
    if (!_link.forgetBonds()) {
        fail("Bluetooth error", "Press A to retry");
        return;
    }
    _camera = FujiCamera{};
    _pairing = true;
    _sawOldFirmware = false;
    _scanRounds = kReconnectScanRounds;
    _scanRoundsLeft = kPairingScanRounds;
    _connectAttemptsLeft = kConnectAttempts;
    setState(State::Searching);
}

void FujiDriver::startReconnect(uint8_t scanRounds) {
    _camera = FujiCamera{};
    _camera.serial = _pairedSerial;
    _pairing = false;
    _scanRounds = _scanRoundsLeft = scanRounds;
    _connectAttemptsLeft = kConnectAttempts;
    setState(State::Searching);
}

void FujiDriver::searchOnce() {
    FujiCamera found;
    switch (_link.scan(_camera.serial, found, [this] { return pollInput(); })) {
        case FujiScanResult::Found:
            _camera = found;
            setState(State::Connecting);
            return;
        case FujiScanResult::Cancelled:
            resetPairing();
            return;
        case FujiScanResult::OldFirmware:
            // Keep looking: it may be someone else's camera.
            _sawOldFirmware = true;
            break;
        case FujiScanResult::NotFound:
            break;
    }
    if (--_scanRoundsLeft > 0) return;
    if (_sawOldFirmware) {
        giveUp("Camera FW too old", "Needs 1.30 or later");
    } else {
        giveUp("Camera not found", "Press A to retry");
    }
}

void FujiDriver::connectOnce() {
    const FujiConnectResult result =
        _link.connect(_camera, _pairing, [this] { return pollInput(); });
    if (result == FujiConnectResult::Connected) {
        onConnected();
        return;
    }
    if (result == FujiConnectResult::Cancelled) {
        resetPairing();
        return;
    }
    if (--_connectAttemptsLeft > 0) {
        // Search again: the camera may be back under a new address.
        _scanRoundsLeft = _scanRounds;
        setState(State::Searching);
    } else if (result == FujiConnectResult::BondRejected) {
        fail("Pairing lost", "Hold B to re-pair");
    } else {
        giveUp("Connection failed", "Press A to retry");
    }
}

void FujiDriver::onConnected() {
    if (_pairing && !_store.saveSerial(_camera.serial)) {
        _link.disconnect();
        fail("Pairing not saved", "Press A to retry");
        return;
    }
    _pairedSerial = _camera.serial;
    _justPaired = _pairing;
    _pairing = false;
    setState(State::Ready);
}

void FujiDriver::onLinkLost() {
    const bool settling = _justPaired && _nowMs - _stateSinceMs < kPairingSettleMs;
    _justPaired = false;
    if (settling || !_link.endedByCamera()) {
        startReconnect(kRestoreScanRounds);
    } else {
        setState(State::Asleep);
    }
}

void FujiDriver::requestPreview(uint32_t delayMs) {
    _openDelayMs = delayMs;
    setState(State::OpeningPreview);
}

void FujiDriver::openPreview() {
    if (_openAttemptsLeft > 0) --_openAttemptsLeft;
    bool resetRequested = false;
    // Turning to portrait does not stop it: a camera whose access point nobody
    // joins stays in its remote screen for over a minute. servicePreview()
    // closes the session properly instead.
    const FujiPoll poll = [this, &resetRequested] {
        if (pollInput()) resetRequested = true;
        return resetRequested;
    };

    FujiAccessPoint ap;
    const char* problem = "Camera Wi-Fi off";
    bool opened = false;
    if (_link.startAccessPoint(ap, poll)) {
        opened = _liveView.open(ap, poll);
        problem = _liveView.problem();
    }
    if (opened && !resetRequested) {
        _statsSinceMs = 0;
        setState(State::Previewing);
        return;
    }

    _liveView.close();
    if (resetRequested) {
        resetPairing();
    } else if (!_link.connected()) {
        onLinkLost();
    } else if (!_landscape) {
        setState(State::ClosingPreview);
    } else if (_openAttemptsLeft > 0) {
        _link.disconnect();
        startReconnect(kRestoreScanRounds);
    } else {
        failPreview(problem);
    }
}

void FujiDriver::servicePreview() {
    if (!_link.connected()) {
        closePreview();
        onLinkLost();
        return;
    }
    // A shot still running ends first, or its outcome would be lost.
    if (!_landscape && !_shotPending && _nowMs - _portraitSinceMs >= kPortraitKeepMs) {
        closePreview();
        setState(State::ClosingPreview);
        return;
    }
    size_t length = 0;
    const FujiRead result = _liveView.pollFrame(_frameBuffer, _frameCapacity, length);
    reportShot();
    switch (result) {
        case FujiRead::Ready:
            _lastFrameMs = _nowMs;
            _openAttemptsLeft = kOpenAttempts;
            showFrame(length);
            break;
        case FujiRead::Waiting:
            if (_nowMs - _stateSinceMs >= kFrameStallMs && _nowMs - _lastFrameMs >= kFrameStallMs) {
                onPreviewLost("No picture");
            }
            break;
        case FujiRead::Lost:
            onPreviewLost(_liveView.problem());
            break;
    }
}

void FujiDriver::closePreview() {
    _liveView.close();
    // No answer: the picture may or may not have been taken.
    if (_shotPending) _host->onShutterResult(false);
    _shotPending = false;
}

void FujiDriver::reportShot() {
    const FujiShot result = _liveView.takeShotResult();
    if (!_shotPending || result == FujiShot::None) return;
    _shotPending = false;
    _host->onShutterResult(result == FujiShot::Taken);
}

void FujiDriver::showFrame(size_t length) {
    const PreviewRenderResult drawn = _host->renderPreviewFrame(_frameBuffer, length);
    if (_statsSinceMs == 0) {
        _statsSinceMs = _nowMs;
        _statsFrames = _statsBytes = _statsRenderMs = 0;
        return;
    }
    ++_statsFrames;
    _statsBytes += static_cast<uint32_t>(length);
    _statsRenderMs += drawn.renderMs;
    const uint32_t elapsedMs = _nowMs - _statsSinceMs;
    if (elapsedMs < kStatsIntervalMs) return;
    char line[96];
    std::snprintf(line, sizeof(line), "preview fps=%.1f frame=%u B render=%u ms size=%dx%d",
                  _statsFrames * 1000.0 / elapsedMs, static_cast<unsigned>(_statsBytes / _statsFrames),
                  static_cast<unsigned>(_statsRenderMs / _statsFrames), drawn.width, drawn.height);
    _log(line);
    _statsSinceMs = 0;
}

void FujiDriver::onPreviewLost(const char* problem) {
    closePreview();
    if (!_landscape) {
        setState(State::Ready);
    } else if (_openAttemptsLeft > 0) {
        // Leaves time for the Bluetooth link to end too if the camera is going away.
        requestPreview(kReopenDelayMs);
    } else {
        failPreview(problem);
    }
}

void FujiDriver::failPreview(const char* problem) {
    setState(State::PreviewFailed);
    _host->showStatus(problem, "Press A to retry", "", "", true);
}

void FujiDriver::giveUp(const char* problem, const char* hint) {
    if (_pairing) {
        fail(problem, hint);
    } else {
        setState(State::Asleep);
    }
}

void FujiDriver::fail(const char* problem, const char* hint) {
    setState(State::Failed);
    _host->showStatus(problem, hint, "", "", true);
}

}  // namespace rvf
