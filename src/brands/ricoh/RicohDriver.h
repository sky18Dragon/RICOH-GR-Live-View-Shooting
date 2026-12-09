#pragma once

#include "../../camera/ICameraDriver.h"

namespace rvf {

// RICOH GR II / III / IV driver: BLE wake + camera AP + HTTP MJPEG preview.
// State lives in RicohDriver.cpp; only one instance may exist.
class RicohDriver : public ICameraDriver {
public:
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
    bool supportsPreviewFocusPoint() const override;
    void shootAt(PreviewFocusPoint point) override;
    void shutdown() override;

    bool provisioningActive() const override;
    void serviceProvisioningPortal() override;
    void stopProvisioning() override;
    bool handleProvisioningInput(bool resetRequested) override;
#ifdef RVF_CARDPUTER_ADV
    // Returns a displayable error or nullptr after accepting the credentials.
    const char* submitProvisioningCredentials(const char* ssid, const char* password);
#endif

    bool previewRunning() const override;
    bool previewActive() const override;
    CameraStatus status() const override;
};

}  // namespace rvf
