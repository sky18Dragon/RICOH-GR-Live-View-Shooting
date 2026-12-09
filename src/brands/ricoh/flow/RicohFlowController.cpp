#include "RicohFlowController.h"

#if !defined(RVF_NATIVE_BUILD)
#include <Arduino.h>
#endif

namespace rvf {

namespace {

uint32_t controllerMillis() {
#if defined(RVF_NATIVE_BUILD)
    return 1;
#else
    return millis();
#endif
}

void stopCameraWifiForPortrait(const RicohFlowActions& actions, bool wifiConnected) {
    // Send the HTTP shutdown while the AP is still reachable. The camera may
    // drop TCP before returning a complete response, so BLE OFF remains the
    // idempotent fallback after the local STA is disconnected.
    if (wifiConnected && actions.finishCameraWifiOverHttp != nullptr) {
        (void)actions.finishCameraWifiOverHttp();
    }
    if (actions.disconnectWifi != nullptr) {
        actions.disconnectWifi();
    }
    if (actions.deactivateCameraWifiOverBle != nullptr) {
        (void)actions.deactivateCameraWifiOverBle();
    }
}

}  // namespace

uint32_t elapsedSince(uint32_t nowMs, uint32_t timestampMs) {
    return (timestampMs - nowMs) < 0x80000000UL ? 0 : nowMs - timestampMs;
}

const char* ricohFlowStateName(RicohFlowState state) {
    switch (state) {
        case RicohFlowState::Booting:
            return "BOOTING";
        case RicohFlowState::Idle:
            return "IDLE";
        case RicohFlowState::BleScan:
            return "BLE_SCAN";
        case RicohFlowState::ScanningCamera:
            return "SCANNING_CAMERA";
        case RicohFlowState::CameraSleepGuard:
            return "CAMERA_SLEEP_GUARD";
        case RicohFlowState::CameraPowerOff:
            return "CAMERA_POWER_OFF";
        case RicohFlowState::BleReady:
            return "BLE_READY";
        case RicohFlowState::WifiConnecting:
            return "WIFI_CONNECTING";
        case RicohFlowState::ConnectingWifi:
            return "CONNECTING_WIFI";
        case RicohFlowState::HttpProbe:
            return "HTTP_PROBE";
        case RicohFlowState::HttpProbing:
            return "HTTP_PROBING";
        case RicohFlowState::LiveViewRunning:
            return "LIVEVIEW_RUNNING";
        case RicohFlowState::PreviewRunning:
            return "PREVIEW_RUNNING";
        case RicohFlowState::ConnectingBle:
            return "CONNECTING_BLE";
        case RicohFlowState::CheckingCameraPower:
            return "CHECKING_CAMERA_POWER";
        case RicohFlowState::ActivatingWifi:
            return "ACTIVATING_WIFI";
        case RicohFlowState::WifiCredentialsReady:
            return "WIFI_CREDENTIALS_READY";
        case RicohFlowState::PreviewStarting:
            return "PREVIEW_STARTING";
        case RicohFlowState::PreviewStopped:
            return "PREVIEW_STOPPED";
        case RicohFlowState::Shooting:
            return "SHOOTING";
        case RicohFlowState::Disconnected:
            return "DISCONNECTED";
        case RicohFlowState::Error:
            return "ERROR";
    }
    return "UNKNOWN";
}

void RicohFlowController::begin(RicohFlowState initialState) {
    _state = initialState;
    _previewRequested = false;
    _previewRequestChanged = false;
}

RicohTickPlan RicohFlowController::planTick(uint32_t nowMs) const {
    (void)nowMs;

    RicohTickPlan plan;
    const bool previewActive = isPreviewActive();
    plan.monitorWifi = previewActive;
    plan.refreshProps = previewActive;
    plan.monitorLiveView = previewActive;
    return plan;
}

bool RicohFlowController::runCameraFlowOnce(const RicohFlowActions& actions, uint32_t nowMs) {
    const uint32_t flowStartMs = nowMs != 0 ? nowMs : controllerMillis();
    if (actions.cameraSleepGuardBlocksFlow != nullptr &&
        actions.cameraSleepGuardBlocksFlow("camera flow")) {
        return false;
    }

    transitionTo(RicohFlowState::BleScan, "enter BLE scan mode", flowStartMs);
    if (actions.runBleDiscovery == nullptr || !actions.runBleDiscovery()) {
        return false;
    }

    for (uint8_t attempt = 0; attempt < actions.wifiOpenAttempts; ++attempt) {
        if (actions.cameraSleepGuardActive != nullptr && actions.cameraSleepGuardActive()) {
            return false;
        }

        if (connectWifiAfterBleReady(actions)) {
            if (!_previewRequested) {
                const bool wifiConnected =
                    actions.isWifiConnected != nullptr && actions.isWifiConnected();
                stopCameraWifiForPortrait(actions, wifiConnected);
                transitionTo(RicohFlowState::WifiCredentialsReady,
                             "portrait requested after WiFi connect",
                             controllerMillis());
                return true;
            }
            if (startLiveView(actions)) {
#if !defined(RVF_NATIVE_BUILD)
                Serial.printf("Flow: camera online total_ms=%lu\n",
                              static_cast<unsigned long>(controllerMillis() - flowStartMs));
#endif
                return true;
            }
            if (_state == RicohFlowState::WifiCredentialsReady) {
                return true;
            }

            if (actions.isBleConnected != nullptr && actions.isBleConnected()) {
                return resumeFromBleReady(actions, "LiveView unavailable");
            }

            if (actions.disconnectAllTransportsToBleScan != nullptr) {
                actions.disconnectAllTransportsToBleScan("LiveView unavailable");
            }
            return false;
        }

        if (_state == RicohFlowState::WifiCredentialsReady) {
            return true;
        }

        if (actions.cameraSleepGuardActive != nullptr && actions.cameraSleepGuardActive()) {
            return false;
        }
        if (actions.delayAndYield != nullptr) {
            actions.delayAndYield(actions.retryDelayMs);
        }
    }

    return false;
}

bool RicohFlowController::resumeFromBleReady(const RicohFlowActions& actions, const char* reason) {
    if (actions.cameraSleepGuardBlocksFlow != nullptr &&
        actions.cameraSleepGuardBlocksFlow("BLE_READY resume")) {
        return false;
    }

    if (actions.isBleConnected == nullptr || !actions.isBleConnected()) {
        if (actions.consumePowerOffDisconnect != nullptr &&
            actions.consumePowerOffDisconnect("BLE lost before BLE_READY resume")) {
            return false;
        }
        transitionTo(RicohFlowState::BleScan, "BLE lost before BLE_READY resume", controllerMillis());
        return false;
    }

    if (actions.disconnectWifiLiveViewToBleReady != nullptr) {
        actions.disconnectWifiLiveViewToBleReady(reason);
    }

    for (uint8_t attempt = 0; attempt < actions.wifiOpenAttempts; ++attempt) {
        if (actions.cameraSleepGuardActive != nullptr && actions.cameraSleepGuardActive()) {
            return false;
        }

        if (actions.isBleConnected == nullptr || !actions.isBleConnected()) {
            if (actions.consumePowerOffDisconnect != nullptr &&
                actions.consumePowerOffDisconnect("BLE lost during WiFi retry")) {
                return false;
            }
            transitionTo(RicohFlowState::BleScan, "BLE lost during WiFi retry", controllerMillis());
            return false;
        }

        if (connectWifiAfterBleReady(actions)) {
            if (!_previewRequested) {
                const bool wifiConnected =
                    actions.isWifiConnected != nullptr && actions.isWifiConnected();
                stopCameraWifiForPortrait(actions, wifiConnected);
                transitionTo(RicohFlowState::WifiCredentialsReady,
                             "portrait requested after WiFi retry",
                             controllerMillis());
                return true;
            }
            if (startLiveView(actions)) {
                return true;
            }
            if (_state == RicohFlowState::WifiCredentialsReady) {
                return true;
            }

            if (actions.disconnectWifiLiveViewToBleReady != nullptr) {
                actions.disconnectWifiLiveViewToBleReady("LiveView retry from BLE_READY");
            }
        } else if (_state == RicohFlowState::WifiCredentialsReady) {
            return true;
        } else if (actions.cameraSleepGuardActive != nullptr && actions.cameraSleepGuardActive()) {
            return false;
        }

        if (actions.delayAndYield != nullptr) {
            actions.delayAndYield(actions.retryDelayMs);
        }
    }

    return false;
}

bool RicohFlowController::resumeFromWifiCredentialsReady(const RicohFlowActions& actions) {
    if (!_previewRequested) {
        return true;
    }
    if (actions.cameraSleepGuardBlocksFlow != nullptr &&
        actions.cameraSleepGuardBlocksFlow("WiFi credentials resume")) {
        return false;
    }
    if (actions.isBleConnected == nullptr || !actions.isBleConnected()) {
        transitionTo(RicohFlowState::BleScan, "BLE lost before cached WiFi resume", controllerMillis());
        return false;
    }
    if (actions.hasUsableCachedWifiCredentials == nullptr ||
        !actions.hasUsableCachedWifiCredentials()) {
        transitionTo(RicohFlowState::BleReady, "cached WiFi params missing", controllerMillis());
        return false;
    }

    if (actions.reactivateCameraWifiForCachedResume == nullptr ||
        !actions.reactivateCameraWifiForCachedResume()) {
        transitionTo(RicohFlowState::BleReady, "camera WiFi reactivation failed", controllerMillis());
        return false;
    }

    transitionTo(RicohFlowState::ConnectingWifi, "landscape resumes cached WiFi params", controllerMillis());
    if (actions.connectFreshWifiFromProfile == nullptr ||
        !actions.connectFreshWifiFromProfile()) {
        if (actions.disconnectWifi != nullptr) {
            actions.disconnectWifi();
        }
        if (actions.deactivateCameraWifiOverBle != nullptr) {
            (void)actions.deactivateCameraWifiOverBle();
        }
        transitionTo(_previewRequested ? RicohFlowState::BleReady : RicohFlowState::WifiCredentialsReady,
                     _previewRequested ? "WiFi resume failed" : "portrait cancelled WiFi resume",
                     controllerMillis());
        return false;
    }
    if (actions.onFreshWifiConnected != nullptr) {
        actions.onFreshWifiConnected();
    }
    if (startLiveView(actions)) {
        return true;
    }
    if (_state == RicohFlowState::WifiCredentialsReady && !_previewRequested) {
        return true;
    }

    if (actions.disconnectWifi != nullptr) {
        actions.disconnectWifi();
    }
    if (actions.deactivateCameraWifiOverBle != nullptr) {
        (void)actions.deactivateCameraWifiOverBle();
    }
    if (actions.isBleConnected != nullptr && actions.isBleConnected()) {
        transitionTo(RicohFlowState::WifiCredentialsReady,
                     "LiveView failed after posture resume",
                     controllerMillis());
    } else {
        transitionTo(RicohFlowState::BleScan,
                     "BLE lost after posture resume",
                     controllerMillis());
    }
    return false;
}

bool RicohFlowController::connectWifiAfterBleReady(const RicohFlowActions& actions) {
    if (actions.cameraSleepGuardBlocksFlow != nullptr &&
        actions.cameraSleepGuardBlocksFlow("connect WiFi")) {
        return false;
    }

    if (actions.isBleConnected == nullptr || !actions.isBleConnected()) {
        if (actions.consumePowerOffDisconnect != nullptr &&
            actions.consumePowerOffDisconnect("BLE lost before WiFi open")) {
            return false;
        }
        transitionTo(RicohFlowState::BleScan, "BLE lost before WiFi open", controllerMillis());
        return false;
    }

    // Confirm the camera is on before entering BLE remote mode. The keyboard
    // remote can run before credentials are cached.
    if (!_previewRequested &&
        (actions.allowBleRemoteWithoutWifiCredentials ||
         (actions.hasUsableCachedWifiCredentials != nullptr &&
          actions.hasUsableCachedWifiCredentials()))) {
        if (actions.ensureCameraPowerReady != nullptr &&
            !actions.ensureCameraPowerReady("portrait BLE shutter")) {
            return false;
        }
        if (actions.deactivateCameraWifiOverBle != nullptr) {
            (void)actions.deactivateCameraWifiOverBle();
        }
        transitionTo(RicohFlowState::WifiCredentialsReady,
                     actions.allowBleRemoteWithoutWifiCredentials
                         ? "BLE remote ready; WLAN kept off"
                         : "portrait reused cached WiFi params; WLAN kept off",
                     controllerMillis());
        return false;
    }

    transitionTo(RicohFlowState::BleReady, "open WiFi via BLE", controllerMillis());
    if (actions.activateCameraWifiOverBle == nullptr || !actions.activateCameraWifiOverBle()) {
        return false;
    }

    if (actions.isBleConnected == nullptr || !actions.isBleConnected()) {
        if (actions.disconnectWifi != nullptr) {
            actions.disconnectWifi();
        }
        if (actions.consumePowerOffDisconnect != nullptr &&
            actions.consumePowerOffDisconnect("BLE lost after WiFi open")) {
            return false;
        }
        if (actions.clearBleDisconnectReason != nullptr) {
            actions.clearBleDisconnectReason();
        }
        transitionTo(RicohFlowState::BleScan, "BLE lost after WiFi open", controllerMillis());
        return false;
    }

    if (!_previewRequested) {
        if (actions.allowBleRemoteWithoutWifiCredentials) {
            stopCameraWifiForPortrait(actions, false);
            transitionTo(RicohFlowState::WifiCredentialsReady,
                         "WiFi setup cancelled; BLE remote ready", controllerMillis());
            return false;
        }
        bool credentialsReady = actions.hasUsableCachedWifiCredentials != nullptr &&
                                actions.hasUsableCachedWifiCredentials();
        if (actions.readFreshWifiCredentials != nullptr && actions.readFreshWifiCredentials()) {
            if (actions.applyFreshWifiCredentials != nullptr) {
                actions.applyFreshWifiCredentials();
            }
            credentialsReady = true;
        }
        if (!credentialsReady) {
            transitionTo(RicohFlowState::BleReady, "WiFi params unavailable while portrait", controllerMillis());
            return false;
        }
        if (actions.deactivateCameraWifiOverBle != nullptr) {
            (void)actions.deactivateCameraWifiOverBle();
        }
        transitionTo(RicohFlowState::WifiCredentialsReady,
                     "portrait cached WiFi params; connection paused",
                     controllerMillis());
        return false;
    }

    if (actions.hasUsableCachedWifiCredentials != nullptr &&
        actions.hasUsableCachedWifiCredentials()) {
        transitionTo(RicohFlowState::ConnectingWifi, "cached WiFi params", controllerMillis());
        if (actions.connectCachedWifiFromProfile != nullptr &&
            actions.connectCachedWifiFromProfile()) {
            if (actions.onCachedWifiConnected != nullptr) {
                actions.onCachedWifiConnected();
            }
            return true;
        }

        if (actions.onCachedWifiConnectFailed != nullptr) {
            actions.onCachedWifiConnectFailed();
        }
        if (actions.disconnectWifi != nullptr) {
            actions.disconnectWifi();
        }
        if (actions.isBleConnected == nullptr || !actions.isBleConnected()) {
            if (actions.consumePowerOffDisconnect != nullptr &&
                actions.consumePowerOffDisconnect("BLE lost during cached WiFi connect")) {
                return false;
            }
            if (actions.clearBleDisconnectReason != nullptr) {
                actions.clearBleDisconnectReason();
            }
            transitionTo(RicohFlowState::BleScan, "BLE lost during cached WiFi connect", controllerMillis());
            return false;
        }
        if (!_previewRequested) {
            if (actions.allowBleRemoteWithoutWifiCredentials && actions.deactivateCameraWifiOverBle != nullptr) {
                (void)actions.deactivateCameraWifiOverBle();
            }
            transitionTo(RicohFlowState::WifiCredentialsReady,
                         "portrait cancelled cached WiFi connect",
                         controllerMillis());
            return false;
        }
    }

    if (actions.readFreshWifiCredentials == nullptr || !actions.readFreshWifiCredentials()) {
        if (actions.disconnectWifi != nullptr) {
            actions.disconnectWifi();
        }
        if (actions.isBleConnected == nullptr || !actions.isBleConnected()) {
            if (actions.consumePowerOffDisconnect != nullptr &&
                actions.consumePowerOffDisconnect("BLE lost waiting WiFi params")) {
                return false;
            }
            if (actions.clearBleDisconnectReason != nullptr) {
                actions.clearBleDisconnectReason();
            }
            transitionTo(RicohFlowState::BleScan, "BLE lost waiting WiFi params", controllerMillis());
            return false;
        }
        if (actions.allowBleRemoteWithoutWifiCredentials && !_previewRequested) {
            if (actions.deactivateCameraWifiOverBle != nullptr) {
                (void)actions.deactivateCameraWifiOverBle();
            }
            transitionTo(RicohFlowState::WifiCredentialsReady,
                         "WiFi setup paused; BLE remote ready",
                         controllerMillis());
        } else {
            transitionTo(RicohFlowState::BleReady, "BLE WiFi params unavailable", controllerMillis());
        }
        return false;
    }

    if (actions.applyFreshWifiCredentials != nullptr) {
        actions.applyFreshWifiCredentials();
    }

    transitionTo(RicohFlowState::ConnectingWifi, "BLE returned WiFi params", controllerMillis());
    if (actions.connectFreshWifiFromProfile == nullptr || !actions.connectFreshWifiFromProfile()) {
        if (actions.onFreshWifiConnectFailed != nullptr &&
            actions.isBleConnected != nullptr && actions.isBleConnected()) {
            actions.onFreshWifiConnectFailed();
        }
        if (actions.disconnectWifi != nullptr) {
            actions.disconnectWifi();
        }
        if (actions.isBleConnected == nullptr || !actions.isBleConnected()) {
            if (actions.consumePowerOffDisconnect != nullptr &&
                actions.consumePowerOffDisconnect("BLE lost during WiFi connect")) {
                return false;
            }
            if (actions.clearBleDisconnectReason != nullptr) {
                actions.clearBleDisconnectReason();
            }
            transitionTo(RicohFlowState::BleScan, "BLE lost during WiFi connect", controllerMillis());
            return false;
        }
        if (actions.allowBleRemoteWithoutWifiCredentials && !_previewRequested &&
            actions.deactivateCameraWifiOverBle != nullptr) {
            (void)actions.deactivateCameraWifiOverBle();
        }
        transitionTo(_previewRequested ? RicohFlowState::BleReady : RicohFlowState::WifiCredentialsReady,
                     _previewRequested ? "WiFi connect failed" : "WiFi setup paused; BLE remote ready",
                     controllerMillis());
        return false;
    }

    if (actions.onFreshWifiConnected != nullptr) {
        actions.onFreshWifiConnected();
    }
    return true;
}

bool RicohFlowController::startLiveView(const RicohFlowActions& actions) {
    if (!actions.liveviewEnabled) {
        return true;
    }
    if (actions.isWifiConnected == nullptr || !actions.isWifiConnected()) {
        return false;
    }

    if (actions.showStartingLiveView != nullptr) {
        actions.showStartingLiveView();
    }
    transitionTo(RicohFlowState::PreviewStarting, "WiFi connected", controllerMillis());
    if (actions.openLiveView == nullptr || !actions.openLiveView()) {
        if (actions.onLiveViewOpenFailed != nullptr) {
            actions.onLiveViewOpenFailed();
        }
        if (actions.allowBleRemoteWithoutWifiCredentials && !_previewRequested &&
            actions.isBleConnected != nullptr && actions.isBleConnected()) {
            stopCameraWifiForPortrait(actions, false);
            transitionTo(RicohFlowState::WifiCredentialsReady,
                         "LiveView setup paused; BLE remote ready",
                         controllerMillis());
        }
        return false;
    }

    if (actions.onLiveViewOpened != nullptr) {
        actions.onLiveViewOpened();
    }
    transitionTo(RicohFlowState::PreviewRunning, "LiveView opened", controllerMillis());
    return true;
}

void RicohFlowController::recoverCameraConnection(const RicohFlowActions& actions, const char* reason) {
    const char* recoveryReason = reason != nullptr ? reason : "camera recovery";
    if (actions.cameraRecoveryInProgress != nullptr && actions.cameraRecoveryInProgress()) {
        return;
    }

    if (actions.setCameraRecoveryInProgress != nullptr) {
        actions.setCameraRecoveryInProgress(true);
    }
#if !defined(RVF_NATIVE_BUILD)
    Serial.printf("Camera recovery: %s\n", reason != nullptr ? reason : "manual");
#endif

    if ((actions.isBleConnected == nullptr || !actions.isBleConnected()) &&
        actions.consumePowerOffDisconnect != nullptr &&
        actions.consumePowerOffDisconnect(recoveryReason)) {
        if (actions.setCameraRecoveryInProgress != nullptr) {
            actions.setCameraRecoveryInProgress(false);
        }
        return;
    }

    if (actions.cameraSleepGuardBlocksFlow != nullptr &&
        actions.cameraSleepGuardBlocksFlow(recoveryReason)) {
        if (actions.setCameraRecoveryInProgress != nullptr) {
            actions.setCameraRecoveryInProgress(false);
        }
        return;
    }

    if (actions.restoreReleasedBle != nullptr) {
        actions.restoreReleasedBle(recoveryReason);
    }

    bool recovered = false;
    const bool needsBleRescan = actions.reasonRequiresBleRescan == nullptr ||
                                actions.reasonRequiresBleRescan(reason);
    if (!needsBleRescan) {
        if (actions.showRecoveryBleReadyRetry != nullptr) {
            actions.showRecoveryBleReadyRetry(reason != nullptr ? reason : "reconnect");
        }
        recovered = resumeFromBleReady(actions, recoveryReason);
    }

    if (!recovered &&
        actions.cameraSleepGuardActive != nullptr &&
        actions.cameraSleepGuardActive()) {
        if (actions.onRecoveryGuardBlocked != nullptr) {
            actions.onRecoveryGuardBlocked();
        } else if (actions.setCameraRecoveryInProgress != nullptr) {
            actions.setCameraRecoveryInProgress(false);
        }
        return;
    }

    if (!recovered) {
        const bool bleLinkAlreadyLost = actions.isBleConnected == nullptr || !actions.isBleConnected();
        if (actions.showRecoveryBleScan != nullptr) {
            actions.showRecoveryBleScan(reason != nullptr ? reason : "reconnect");
        }
        if (actions.disconnectAllTransportsToBleScan != nullptr) {
            actions.disconnectAllTransportsToBleScan(recoveryReason);
        }
        if (bleLinkAlreadyLost) {
            if (actions.resetBleStackBeforeScanAfterLinkLoss == nullptr ||
                !actions.resetBleStackBeforeScanAfterLinkLoss(recoveryReason)) {
                if (actions.onRecoveryFinished != nullptr) {
                    actions.onRecoveryFinished(false);
                } else if (actions.setCameraRecoveryInProgress != nullptr) {
                    actions.setCameraRecoveryInProgress(false);
                }
                return;
            }
        } else if (actions.shortRecoveryDelay != nullptr) {
            actions.shortRecoveryDelay();
        }
        recovered = runCameraFlowOnce(actions, controllerMillis());
    }

    if (actions.onRecoveryFinished != nullptr) {
        actions.onRecoveryFinished(recovered);
    } else if (actions.setCameraRecoveryInProgress != nullptr) {
        actions.setCameraRecoveryInProgress(false);
    }
}

void RicohFlowController::serviceCameraFlowIfNeeded(const RicohFlowActions& actions, uint32_t nowMs) {
    const uint32_t now = nowMs != 0 ? nowMs : controllerMillis();

    if (actions.consumePowerOffNotification != nullptr &&
        actions.consumePowerOffNotification("BLE power notify 0x00")) {
        return;
    }

    if (actions.cameraRecoveryInProgress != nullptr && actions.cameraRecoveryInProgress()) {
        return;
    }

    const bool bleConnected = actions.isBleConnected != nullptr && actions.isBleConnected();
    const bool wifiConnected = actions.isWifiConnected != nullptr && actions.isWifiConnected();
    const bool previewRequestChanged = _previewRequestChanged;
    _previewRequestChanged = false;

    if (!_previewRequested && (isPreviewActive() || wifiConnected)) {
        stopCameraWifiForPortrait(actions, wifiConnected);
        transitionTo(bleConnected ? RicohFlowState::WifiCredentialsReady : RicohFlowState::BleScan,
                     "portrait disconnects camera WiFi",
                     now);
        if (actions.setLastCameraRecoveryAt != nullptr) {
            actions.setLastCameraRecoveryAt(now);
        }
        return;
    }

    if (isPreviewActive()) {
        return;
    }

    if (_state == RicohFlowState::WifiCredentialsReady && bleConnected) {
        if (!_previewRequested) {
            return;
        }
        const bool retryDue = actions.lastCameraRecoveryAt != nullptr &&
                              (now - actions.lastCameraRecoveryAt()) >= actions.bleScanRetryIntervalMs;
        if (!previewRequestChanged && !retryDue) {
            return;
        }
        if (actions.setLastCameraRecoveryAt != nullptr) {
            actions.setLastCameraRecoveryAt(now);
        }
        resumeFromWifiCredentialsReady(actions);
        return;
    }

    if (!bleConnected &&
        actions.consumePowerOffDisconnect != nullptr &&
        actions.consumePowerOffDisconnect("scheduled service")) {
        return;
    }

    if (actions.cameraSleepGuardBlocksFlow != nullptr &&
        actions.cameraSleepGuardBlocksFlow("scheduled service")) {
        return;
    }

    if (actions.lastCameraRecoveryAt == nullptr || actions.setLastCameraRecoveryAt == nullptr) {
        return;
    }
    if ((now - actions.lastCameraRecoveryAt()) < actions.bleScanRetryIntervalMs) {
        return;
    }

    actions.setLastCameraRecoveryAt(now);
    const bool online = (isBleReady() && bleConnected)
                          ? resumeFromBleReady(actions, "BLE_READY scheduled retry")
                          : runCameraFlowOnce(actions, now);
    if (!online) {
        actions.setLastCameraRecoveryAt(0);
    }
}

void RicohFlowController::monitorWifi(const RicohFlowActions& actions) {
    if (isPreviewActive() &&
        (actions.isWifiConnected == nullptr || !actions.isWifiConnected())) {
        recoverCameraConnection(actions, "WiFi disconnected");
    }
}

void RicohFlowController::monitorLiveView(const RicohFlowActions& actions, uint32_t nowMs) {
    (void)nowMs;

    if (actions.consumePowerOffNotification != nullptr &&
        actions.consumePowerOffNotification("BLE power notify 0x00")) {
        return;
    }
    if (!isPreviewActive() || !actions.liveviewEnabled) {
        return;
    }
    if (actions.isBleConnected == nullptr || !actions.isBleConnected()) {
        if (actions.consumePowerOffDisconnect != nullptr &&
            actions.consumePowerOffDisconnect("BLE disconnected")) {
            return;
        }
        recoverCameraConnection(actions, "BLE disconnected");
        return;
    }
    if (actions.isWifiConnected == nullptr || !actions.isWifiConnected()) {
        recoverCameraConnection(actions, "WiFi disconnected");
        return;
    }
    if (actions.cameraSleepGuardActive != nullptr && actions.cameraSleepGuardActive()) {
        if (actions.showCameraSleepGuardStatus != nullptr) {
            actions.showCameraSleepGuardStatus();
        }
        return;
    }

    if (actions.previewStreamRunning == nullptr || !actions.previewStreamRunning()) {
        recoverCameraConnection(actions, "LiveView closed");
        return;
    }

    if (actions.readAndProcessLiveViewFrame != nullptr &&
        !actions.readAndProcessLiveViewFrame()) {
        recoverCameraConnection(actions, "LiveView read failed");
        return;
    }

    if (actions.logPreviewStats != nullptr) {
        actions.logPreviewStats();
    }

    if (actions.lastFrameAt != nullptr) {
        const uint32_t stallCheckAt = controllerMillis();
        const uint32_t lastFrameAt = actions.lastFrameAt();
        const uint32_t frameIdleMs = elapsedSince(stallCheckAt, lastFrameAt);
        uint32_t activityIdleMs = frameIdleMs;
        if (actions.lastLiveViewActivityAt != nullptr) {
            const uint32_t liveViewActivityAt = actions.lastLiveViewActivityAt();
            activityIdleMs = elapsedSince(stallCheckAt, liveViewActivityAt);
        }

        const bool frameStalled = frameIdleMs > actions.liveViewStallTimeoutMs;
        const bool streamStalled = activityIdleMs > actions.liveViewStallTimeoutMs;
        if (frameStalled || streamStalled) {
#if !defined(RVF_NATIVE_BUILD)
            Serial.printf("LiveView stall: frame_idle_ms=%lu stream_idle_ms=%lu timeout_ms=%lu\n",
                          static_cast<unsigned long>(frameIdleMs),
                          static_cast<unsigned long>(activityIdleMs),
                          static_cast<unsigned long>(actions.liveViewStallTimeoutMs));
#endif
            if (actions.recyclePreviewAfterStall != nullptr &&
                actions.recyclePreviewAfterStall()) {
                return;
            }
            recoverCameraConnection(actions,
                                    frameStalled
                                      ? "LiveView frame stall watchdog"
                                      : "LiveView stream stall watchdog");
        }
    }
}

void RicohFlowController::handleUserCommand(const RicohFlowActions& actions, UserCommand command) {
    switch (command) {
        case UserCommand::Shoot:
            triggerShutterFromButtonA(actions);
            break;
        case UserCommand::ManualWake:
            if (actions.requestManualCameraWake != nullptr) {
                actions.requestManualCameraWake("manual wake");
            }
            break;
        default:
            break;
    }
}

void RicohFlowController::triggerShutterFromButtonA(const RicohFlowActions& actions) {
    if (actions.cameraSleepGuardActive != nullptr && actions.cameraSleepGuardActive()) {
        if (actions.requestManualCameraWake != nullptr) {
            actions.requestManualCameraWake("Button A manual wake");
        }
        return;
    }

    const bool overWifi = actions.shutterOverWifi != nullptr && actions.shutterOverWifi();
    if (actions.shutterReady == nullptr || !actions.shutterReady()) {
        if (actions.showShutterBleNotReady != nullptr) {
            actions.showShutterBleNotReady();
        }
        recoverCameraConnection(actions,
                                overWifi ? "Button A shutter WiFi not ready"
                                         : "Button A shutter BLE not ready");
        return;
    }

    if (actions.shootAutofocus != nullptr && actions.shootAutofocus()) {
        if (actions.onShutterOk != nullptr) {
            actions.onShutterOk();
        }
        if (overWifi && actions.reopenPreviewAfterHttpShutter != nullptr &&
            !actions.reopenPreviewAfterHttpShutter()) {
            recoverCameraConnection(actions, "LiveView reopen after HTTP shutter failed");
        }
        return;
    }

    if (actions.onShutterFailed != nullptr) {
        actions.onShutterFailed();
    }

    if (actions.previewKeptAfterShutterFailure != nullptr &&
        actions.previewKeptAfterShutterFailure()) {
        return;
    }

    recoverCameraConnection(actions,
                            overWifi ? "Button A HTTP shutter failed"
                                     : "Button A BLE shutter failed");
}

void RicohFlowController::dispatch(const AppMessage& message) {
    switch (message.type) {
        case AppEventType::BleConnected:
            transitionTo(RicohFlowState::BleReady, "BLE event connected", message.timestampMs);
            break;
        case AppEventType::BleDisconnected:
            transitionTo(RicohFlowState::Disconnected, "BLE event disconnected", message.timestampMs);
            break;
        case AppEventType::CameraPowerOff:
            transitionTo(RicohFlowState::CameraPowerOff, "camera power off event", message.timestampMs);
            break;
        case AppEventType::WifiConnected:
            transitionTo(RicohFlowState::WifiConnecting, "WiFi event connected", message.timestampMs);
            break;
        case AppEventType::PreviewStarted:
            transitionTo(RicohFlowState::PreviewRunning, "preview event started", message.timestampMs);
            break;
        case AppEventType::ErrorRaised:
            transitionTo(RicohFlowState::Error, "error event", message.timestampMs);
            break;
        default:
            break;
    }
}

bool RicohFlowController::transitionTo(RicohFlowState nextState, const char* reason, uint32_t nowMs) {
    if (_state == nextState) {
        return false;
    }

    const uint32_t stamp = nowMs != 0 ? nowMs : controllerMillis();
#if !defined(RVF_NATIVE_BUILD)
    Serial.printf("Flow: %s -> %s (%s) uptime=%lums\n",
                  ricohFlowStateName(_state),
                  ricohFlowStateName(nextState),
                  reason != nullptr ? reason : "",
                  static_cast<unsigned long>(stamp));
#else
    (void)reason;
    (void)stamp;
#endif
    _state = nextState;
    return true;
}

void RicohFlowController::setPreviewRequested(bool requested) {
    if (_previewRequested == requested) {
        return;
    }
    _previewRequested = requested;
    _previewRequestChanged = true;
}

bool RicohFlowController::previewRequested() const {
    return _previewRequested;
}

RicohFlowState RicohFlowController::state() const {
    return _state;
}

bool RicohFlowController::isBleReady() const {
    return _state == RicohFlowState::BleReady || _state == RicohFlowState::WifiCredentialsReady;
}

bool RicohFlowController::isPowerProtectedFlowState() const {
    switch (_state) {
        case RicohFlowState::BleReady:
        case RicohFlowState::CheckingCameraPower:
        case RicohFlowState::ActivatingWifi:
        case RicohFlowState::WifiCredentialsReady:
        case RicohFlowState::WifiConnecting:
        case RicohFlowState::ConnectingWifi:
        case RicohFlowState::HttpProbe:
        case RicohFlowState::HttpProbing:
        case RicohFlowState::PreviewStarting:
        case RicohFlowState::LiveViewRunning:
        case RicohFlowState::PreviewRunning:
            return true;
        default:
            return false;
    }
}

bool RicohFlowController::isPreviewActive() const {
    return _state == RicohFlowState::LiveViewRunning || _state == RicohFlowState::PreviewRunning;
}

}  // namespace rvf
