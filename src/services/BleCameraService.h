#pragma once

#include <Arduino.h>

#include "../core/AppMessage.h"
#include "../core/Result.h"
#include "../ricoh_ble_client.h"

namespace rvf {

class BleCameraService {
public:
    BleCameraService() = default;
    explicit BleCameraService(RicohBleClient& client) : _client(&client) {}

    void attach(RicohBleClient& client);
    bool attached() const;

    Result begin();
    Result begin(RicohBleClient& client);
    Result setSecurityProfile(RicohSecurityProfileId profile);
    void setBindingState(CameraBindingState state);
    CameraBindingState bindingState() const;
    bool consumeBondInvalidRequest();

    Result scan();
    bool consumeEvent(AppMessage& message);
    RicohBleDeviceInfo scanCamera(const String& preferredAddress,
                                  const String& preferredName,
                                  uint32_t scanSeconds);
    bool isBonded(const RicohBleDeviceInfo& info);

    Result connect();
    Result connectCamera(const RicohBleDeviceInfo& info, uint32_t timeoutMs);
    Result connectCamera(const RicohBleDeviceInfo& info, const RicohBleConnectOptions& options);

    void disconnect();
    Result applyConnParams(const BleConnParams& params, const char* reason);
    bool readConnParams(BleConnParams& params) const;
    uint32_t peerConnParamRequests() const;
    uint32_t connectionSerial() const;
    bool isConnected() const;
    bool shutterReady() const;

    Result shoot(bool autofocus = true);
    Result openWifi(bool startupModeProbe = false);
    Result closeWifi();
    Result readPowerState(RicohCameraPowerState& state);
    Result readOperationMode(RicohCameraOperationMode& mode);
    Result requestCaptureOperationMode();
    Result enablePowerStateNotify();
    bool consumePowerOffNotification();
    Result enableCameraStatusNotify();
    bool statusNotifyAttempted() const;
    uint32_t shotEventSequence() const;
    bool shotNotifyActive() const;
    int batteryLevel() const;
    Result waitForWifiCredentials(RicohBleWifiCredentials& credentials, uint32_t timeoutMs,
                                  RicohBleClient::ServiceCallback shouldCancel = nullptr);

    int consumeDisconnectReason();
    void clearDisconnectReason();
    Result deleteAllBonds();
    Result resetStack(bool clearObjects = false);
    bool lastFailureWasResourceExhausted() const;
    const CameraProtocolProfile& protocolProfile() const;
    RicohBleSecurityState securityState() const;
    String connectedIdentityAddress() const;
    uint8_t connectedIdentityAddressType() const;
    bool connectedIdentityKnown() const;

    String statusText() const;
    String lastError() const;

private:
    Result requireClient(const char* operation) const;
    void publish(AppEventType type, int code = 0, const char* detail = nullptr);
    void publishPowerState(RicohCameraPowerState state);

    RicohBleClient* _client = nullptr;
    AppMessage _pendingEvent;
    bool _hasPendingEvent = false;
};

}  // namespace rvf
