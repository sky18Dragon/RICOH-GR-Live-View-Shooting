#pragma once

#include <NimBLEDevice.h>

#include <atomic>

#include "FujiProtocol.h"
#include "IFujiLink.h"

namespace rvf {

// IFujiLink on NimBLE. All methods run on the main loop; the callbacks run on
// the NimBLE host task and only touch the atomics.
class FujiBleClient : public IFujiLink,
                      private NimBLEClientCallbacks,
                      private NimBLEScanCallbacks {
public:
    FujiScanResult scan(const std::string& serial,
                        FujiCamera& found,
                        const FujiPoll& poll) override;
    FujiConnectResult connect(const FujiCamera& camera,
                              bool allowPairing,
                              const FujiPoll& poll) override;
    bool connected() const override;
    bool endedByCamera() const override;
    bool shoot() override;
    bool startAccessPoint(FujiAccessPoint& ap, const FujiPoll& poll) override;
    bool accessPointOpen() const override {
        return _apState == FujiApState::Launched || _apState == FujiApState::Launching;
    }
    void disconnect() override;
    bool forgetBonds() override;

private:
    bool begin();
    FujiConnectResult secure(const FujiPoll& poll);
    bool handshake();
    // The camera keeps this device only after all of this has been sent.
    bool finishRegistration();
    void onState(NimBLERemoteCharacteristic* characteristic, const uint8_t* data, size_t length);
    bool writeShutter(const uint8_t* data, size_t length);

    void onScanEnd(const NimBLEScanResults& results, int reason) override;
    void onDisconnect(NimBLEClient* client, int reason) override;
    void onConfirmPasskey(NimBLEConnInfo& connInfo, uint32_t pin) override;
    void onAuthenticationComplete(NimBLEConnInfo& connInfo) override;

    NimBLEClient* _client = nullptr;
    NimBLERemoteCharacteristic* _shutter = nullptr;
    // The shutter may still be held down from an earlier link.
    bool _releaseOwed = false;

    std::atomic<bool> _scanEnded{false};
    std::atomic<FujiApState> _apState{FujiApState::Unknown};
    std::atomic<bool> _allowPairing{false};
    std::atomic<bool> _pairingRefused{false};
    std::atomic<int> _disconnectReason{0};
};

}  // namespace rvf
