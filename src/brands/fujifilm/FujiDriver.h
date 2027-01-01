#pragma once

#include "../../camera/ICameraDriver.h"
#include "FujiPtpSession.h"
#include "IFujiLink.h"

namespace rvf {

// Fujifilm X100VI: pairing, reconnect and shutter over Bluetooth, live view
// over Wi-Fi in landscape. While live view is open, so is its own shutter.
//
// When the camera ends the link (sleep, power off) the driver does not
// reconnect by itself; Button A does. A link that breaks is restored.
class FujiDriver : public ICameraDriver {
public:
    FujiDriver(IFujiLink& link, IFujiLiveView& liveView, IFujiCameraStore& store, FujiLog log)
        : _link(link), _liveView(liveView), _store(store), _log(std::move(log)) {}

    void begin(ICameraHost& host) override;
    bool attachPreviewBuffer(uint8_t* buffer,
                             size_t capacity,
                             PreviewFrameBufferStorage storage) override;
    void runStartupFlow(bool modelSelectionActive) override;
    void onModelSelectionShown() override;

    bool beginTick(uint32_t nowMs) override;
    bool autoPowerOffDue() const override;
    void serviceFlowTick() override;
    void serviceBackgroundTick() override;

    void setUiPreviewIntent(bool landscape, bool modelSelectionActive) override;
    bool confirmModel(CameraModelId model) override;
    void resetPairing() override;
    void shoot() override;
    void shutdown() override;

    bool provisioningActive() const override;
    void serviceProvisioningPortal() override;
    void stopProvisioning() override;
    bool handleProvisioningInput(bool resetRequested) override;

    bool previewRunning() const override;
    bool previewActive() const override;
    CameraStatus status() const override;

private:
    enum class State : uint8_t {
        Unpaired,
        Searching,
        Connecting,
        Ready,
        OpeningPreview,
        Previewing,
        ClosingPreview,  // until the camera has left its remote screen
        PreviewFailed,  // Button A or turning to portrait leaves it
        Asleep,  // camera gone or not found; waits for Button A
        Failed,  // shown to the user; Button A retries
    };

    void setState(State state);
    void startPairing();
    void startReconnect(uint8_t scanRounds);
    void searchOnce();
    void connectOnce();
    void onConnected();
    void onLinkLost();
    void requestPreview(uint32_t delayMs);
    void openPreview();
    void servicePreview();
    void showFrame(size_t length);
    void closePreview();
    void reportShot();
    void onPreviewLost(const char* problem);
    void failPreview(const char* problem);
    void giveUp(const char* problem, const char* hint);
    void fail(const char* problem, const char* hint);
    bool pollInput() { return _host->pollInputDuringBlockingOperation(); }

    IFujiLink& _link;
    IFujiLiveView& _liveView;
    IFujiCameraStore& _store;
    FujiLog _log;
    ICameraHost* _host = nullptr;
    State _state = State::Unpaired;
    uint32_t _nowMs = 0;
    uint32_t _stateSinceMs = 0;
    bool _stateChanged = false;

    uint8_t* _frameBuffer = nullptr;
    size_t _frameCapacity = 0;
    bool _landscape = false;
    uint32_t _portraitSinceMs = 0;
    uint32_t _openDelayMs = 0;
    uint8_t _openAttemptsLeft = 0;
    uint32_t _lastFrameMs = 0;
    bool _shotPending = false;

    // For the periodic log line only.
    uint32_t _statsSinceMs = 0;
    uint32_t _statsFrames = 0;
    uint32_t _statsBytes = 0;
    uint32_t _statsRenderMs = 0;

    std::string _pairedSerial;  // as stored; empty when not paired
    FujiCamera _camera;         // current target
    bool _pairing = false;
    bool _justPaired = false;
    bool _sawOldFirmware = false;
    uint8_t _scanRounds = 0;  // per search of this reconnect
    uint8_t _scanRoundsLeft = 0;
    uint8_t _connectAttemptsLeft = 0;
};

}  // namespace rvf
