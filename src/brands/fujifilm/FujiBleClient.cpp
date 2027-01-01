#include "FujiBleClient.h"

#include <Arduino.h>

#include "../../ble_pairing_policy.h"
#include "../../core/Logger.h"

namespace rvf {

namespace {

constexpr const char* kTag = "FUJI";

constexpr uint32_t kScanRoundMs = 2000;
constexpr uint32_t kScanEndWaitMs = 500;
constexpr uint16_t kScanIntervalMs = 80;
constexpr uint16_t kScanWindowMs = 79;
constexpr uint32_t kConnectTimeoutMs = 6000;
// The user compares and confirms a code on the camera; the Bluetooth pairing
// procedure itself expires after 30 s.
constexpr uint32_t kPairingWaitMs = 35000;
constexpr uint32_t kBondedSecurityWaitMs = 5000;
constexpr uint32_t kDisconnectWaitMs = 500;
constexpr uint32_t kPollMs = 20;
constexpr uint32_t kApLaunchTimeoutMs = 20000;
constexpr uint32_t kApBusyRetryMs = 300;
constexpr uint32_t kApReadIntervalMs = 1000;
constexpr int kApLaunchAttempts = 10;
constexpr int kReasonSupervisionTimeout = 0x208;  // camera out of range or off

// State channels a paired phone subscribes to, in the order of furble and
// libfuji. With only some of them (seen on X100VI) the shutter works, but the
// camera stays on its pairing screen and never lists this device.
struct Subscription {
    const char* service;
    const char* uuid;
    bool notify;  // false: indicate
    bool required;
};
constexpr Subscription kSubscriptions[] = {
    {fuji::kStateServiceUuid, fuji::kApStateUuid, false, true},
    {fuji::kStateServiceUuid, "bd17ba04-b76b-4892-a545-b73ba1f74dae", false, true},
    {fuji::kStateServiceUuid, "f9150137-5d40-4801-a8dc-f7fc5b01da50", true, true},
    {fuji::kStateServiceUuid, "ad06c7b7-f41a-46f4-a29a-712055319122", true, true},
    {fuji::kReconnectServiceUuid, "7170fd5a-56d9-4c19-b043-7a7047d8e1a0", true, false},
    {fuji::kWifiServiceUuid, fuji::kApSsidUuid, true, true},
    {fuji::kWifiServiceUuid, "75823784-fbb7-4b71-abae-cd9a34072e3c", true, true},
    {fuji::kStateServiceUuid, "e6692c5c-b7cd-44f4-95fc-eda07ce32560", true, false},
    {fuji::kWifiServiceUuid, "aab609c4-94dd-4d89-bc60-665d5090b828", true, false},
    {fuji::kWifiServiceUuid, "82a9f452-c5ce-4ef5-8203-3fc9a47f8171", true, false},
    {fuji::kWifiServiceUuid, fuji::kLocationIntervalUuid, true, true},
};

bool advertises(const NimBLEAdvertisedDevice* device, const char* uuid) {
    return device->isAdvertisingService(NimBLEUUID(std::string(uuid)));
}

}  // namespace

bool FujiBleClient::begin() {
    if (NimBLEDevice::isInitialized()) return true;
    if (!NimBLEDevice::init(fuji::kClientName)) {
        LOGE(kTag, "NimBLE init failed");
        return false;
    }
    NimBLEDevice::setPowerLevel(ESP_PWR_LVL_P9);
    // Bonding with numeric comparison over LE Secure Connections.
    NimBLEDevice::setSecurityAuth(true, true, true);
    NimBLEDevice::setSecurityIOCap(BLE_HS_IO_DISPLAY_YESNO);
    NimBLEDevice::setSecurityInitKey(BLE_SM_PAIR_KEY_DIST_ENC | BLE_SM_PAIR_KEY_DIST_ID);
    NimBLEDevice::setSecurityRespKey(BLE_SM_PAIR_KEY_DIST_ENC | BLE_SM_PAIR_KEY_DIST_ID);
    NimBLEDevice::setOwnAddrType(BLE_OWN_ADDR_RPA_PUBLIC_DEFAULT);
    return true;
}

FujiScanResult FujiBleClient::scan(const std::string& serial,
                                   FujiCamera& found,
                                   const FujiPoll& poll) {
    if (!begin()) return FujiScanResult::NotFound;

    NimBLEScan* scanner = NimBLEDevice::getScan();
    scanner->setActiveScan(true);
    scanner->setInterval(kScanIntervalMs);
    scanner->setWindow(kScanWindowMs);
    scanner->setScanCallbacks(this, false);
    _scanEnded = false;
    if (!scanner->start(kScanRoundMs, false, true)) {
        LOGW(kTag, "scan start failed");
        delay(kPollMs);
        return FujiScanResult::NotFound;
    }
    // Let the round end by itself and wait for onScanEnd: isScanning() already
    // turns false while the host task may still be changing the results.
    bool cancelled = false;
    const uint32_t startMs = millis();
    while (!_scanEnded && millis() - startMs < kScanRoundMs + kScanEndWaitMs) {
        if (!cancelled) cancelled = poll();
        delay(kPollMs);
    }
    if (!_scanEnded) {
        LOGW(kTag, "scan did not end");
        return cancelled ? FujiScanResult::Cancelled : FujiScanResult::NotFound;
    }

    const NimBLEAdvertisedDevice* best = nullptr;
    std::string bestSerial;
    bool sawOldFirmware = false;
    int fujiCount = 0;
    const NimBLEScanResults results = scanner->getResults();
    for (int i = 0; i < results.getCount(); ++i) {
        const NimBLEAdvertisedDevice* device = results.getDevice(i);
        const std::string data = device->getManufacturerData();
        const FujiAdvert advert =
            parseFujiAdvert(reinterpret_cast<const uint8_t*>(data.data()), data.size());
        if (advert.kind != FujiAdvertKind::NotFuji) ++fujiCount;
        if (advert.kind == FujiAdvertKind::Basic) sawOldFirmware = true;
        if (advert.kind != FujiAdvertKind::Secure || !device->isConnectable()) continue;
        const bool wanted = serial.empty() ? advertises(device, fuji::kPairServiceUuid) ||
                                                 advertises(device, fuji::kInfoServiceUuid)
                                           : advert.serial == serial;
        if (wanted && (best == nullptr || device->getRSSI() > best->getRSSI())) {
            best = device;
            bestSerial = advert.serial;
        }
    }
    if (best != nullptr) {
        found.serial = bestSerial;
        found.address = best->getAddress().toString();
        found.addressType = best->getAddressType();
        LOGI(kTag, "camera found rssi=%d", best->getRSSI());
    } else {
        LOGI(kTag, "camera not in range or not advertising, fuji_seen=%d", fujiCount);
    }
    scanner->clearResults();

    if (cancelled) return FujiScanResult::Cancelled;
    if (best != nullptr) return FujiScanResult::Found;
    return sawOldFirmware ? FujiScanResult::OldFirmware : FujiScanResult::NotFound;
}

FujiConnectResult FujiBleClient::connect(const FujiCamera& camera,
                                         bool allowPairing,
                                         const FujiPoll& poll) {
    if (!begin()) return FujiConnectResult::Failed;
    disconnect();
    _allowPairing = allowPairing;
    _pairingRefused = false;
    _disconnectReason = 0;
    _apState = FujiApState::Unknown;

    _client = NimBLEDevice::createClient();
    if (_client == nullptr) {
        LOGE(kTag, "no free BLE client");
        return FujiConnectResult::Failed;
    }
    _client->setClientCallbacks(this, false);
    _client->setConnectTimeout(kConnectTimeoutMs);

    const uint32_t startMs = millis();
    const NimBLEAddress peer(camera.address, normalizedPeerAddressType(camera.addressType));
    FujiConnectResult result = FujiConnectResult::Failed;
    if (!_client->connect(peer)) {
        LOGW(kTag, "connect failed err=%d", _client->getLastError());
    } else {
        result = secure(poll);
        if (result == FujiConnectResult::Connected && !handshake()) {
            result = FujiConnectResult::Failed;
        }
    }
    if (result != FujiConnectResult::Connected) {
        disconnect();
        return result;
    }
    LOGI(kTag, "connected in %lu ms", static_cast<unsigned long>(millis() - startMs));
    return result;
}

FujiConnectResult FujiBleClient::secure(const FujiPoll& poll) {
    if (!_client->getConnInfo().isEncrypted() && !_client->secureConnection(true) &&
        _client->getLastError() != BLE_HS_EALREADY) {
        LOGW(kTag, "security start failed err=%d", _client->getLastError());
        return FujiConnectResult::Failed;
    }

    const uint32_t timeoutMs = _allowPairing ? kPairingWaitMs : kBondedSecurityWaitMs;
    const uint32_t startMs = millis();
    while (_client->isConnected() && !_pairingRefused && millis() - startMs < timeoutMs) {
        const NimBLEConnInfo info = _client->getConnInfo();
        // Encryption alone is not enough: without a stored bond the next
        // connection would have to pair again.
        if (info.isEncrypted() && info.isBonded()) return FujiConnectResult::Connected;
        if (poll()) return FujiConnectResult::Cancelled;
        delay(kPollMs);
    }

    const int reason = _disconnectReason;
    LOGW(kTag, "security failed connected=%d refused=%d reason=0x%X",
         _client->isConnected() ? 1 : 0, _pairingRefused ? 1 : 0, static_cast<unsigned>(reason));
    // The camera refuses our keys when it ends the link itself, or when NimBLE
    // dropped the stored bond because the camera reported a missing key.
    const bool cameraRefused = (reason != 0 && reason != kReasonSupervisionTimeout) ||
                               NimBLEDevice::getNumBonds() == 0;
    return _pairingRefused || (!_allowPairing && cameraRefused) ? FujiConnectResult::BondRejected
                                                                : FujiConnectResult::Failed;
}

bool FujiBleClient::handshake() {
    const NimBLEUUID pairService{std::string(fuji::kPairServiceUuid)};
    const NimBLEUUID statusUuid{std::string(fuji::kStatusUuid)};

    const NimBLEAttValue status = _client->getValue(pairService, statusUuid);
    FujiStatus reply{};
    if (!fujiStatusReply(status.data(), status.size(), reply)) {
        LOGW(kTag, "handshake: unexpected status length %u", static_cast<unsigned>(status.size()));
        return false;
    }
    if (!_client->setValue(pairService, statusUuid, NimBLEAttValue(reply.data(), reply.size()), true)) {
        LOGW(kTag, "handshake: status reply not accepted");
        return false;
    }
    if (!_client->setValue(pairService, NimBLEUUID(std::string(fuji::kClientNameUuid)),
                           NimBLEAttValue(std::string(fuji::kClientName)), true)) {
        LOGW(kTag, "handshake: client name not accepted");
        return false;
    }

    if (!finishRegistration()) return false;

    NimBLERemoteService* control =
        _client->getService(NimBLEUUID(std::string(fuji::kControlServiceUuid)));
    _shutter = control != nullptr
                   ? control->getCharacteristic(NimBLEUUID(std::string(fuji::kShutterUuid)))
                   : nullptr;
    if (_shutter == nullptr) {
        LOGW(kTag, "handshake: no shutter characteristic");
        return false;
    }
    if (_releaseOwed) {
        _releaseOwed = !fujiReleaseShutter(
            [this](const uint8_t* data, size_t length) { return writeShutter(data, length); });
        LOGI(kTag, "owed shutter release sent ok=%d", _releaseOwed ? 0 : 1);
        if (_releaseOwed) return false;
    }
    return _client->isConnected();
}

bool FujiBleClient::finishRegistration() {
    int subscribed = 0;
    for (const Subscription& item : kSubscriptions) {
        NimBLERemoteService* service = _client->getService(NimBLEUUID(std::string(item.service)));
        NimBLERemoteCharacteristic* characteristic =
            service != nullptr ? service->getCharacteristic(NimBLEUUID(std::string(item.uuid)))
                               : nullptr;
        if (characteristic != nullptr && characteristic->subscribe(
                item.notify,
                [this](NimBLERemoteCharacteristic* source, uint8_t* data, size_t length, bool) {
                    onState(source, data, length);
                },
                true)) {
            ++subscribed;
            continue;
        }
        LOGW(kTag, "not subscribed: %s required=%d", item.uuid, item.required ? 1 : 0);
        if (item.required) return false;
    }
    if (!_client->setValue(NimBLEUUID(std::string(fuji::kWifiServiceUuid)),
                           NimBLEUUID(std::string(fuji::kLocationIntervalUuid)),
                           NimBLEAttValue(fuji::kLocationInterval, sizeof(fuji::kLocationInterval)),
                           true)) {
        LOGW(kTag, "location interval not accepted");
        return false;
    }
    LOGI(kTag, "registration sent, subscribed=%d", subscribed);
    return true;
}

bool FujiBleClient::connected() const {
    return _client != nullptr && _client->isConnected();
}

bool FujiBleClient::endedByCamera() const {
    return _disconnectReason == BLE_HS_HCI_ERR(BLE_ERR_REM_USER_CONN_TERM) ||
           _disconnectReason == BLE_HS_HCI_ERR(BLE_ERR_RD_CONN_TERM_PWROFF);
}

bool FujiBleClient::writeShutter(const uint8_t* data, size_t length) {
    return connected() && _shutter != nullptr && _shutter->writeValue(data, length, true);
}

bool FujiBleClient::shoot() {
    if (!connected() || _shutter == nullptr) return false;
    const uint32_t startMs = millis();
    const bool ok = fujiTakeShot(
        [this](const uint8_t* data, size_t length) { return writeShutter(data, length); },
        [](uint32_t ms) { delay(ms); }, _releaseOwed);
    LOGI(kTag, "shutter acknowledged=%d release_owed=%d elapsed=%lu ms", ok ? 1 : 0,
         _releaseOwed ? 1 : 0, static_cast<unsigned long>(millis() - startMs));
    // Do not stay connected with the button possibly held down.
    if (_releaseOwed) disconnect();
    return ok;
}

bool FujiBleClient::startAccessPoint(FujiAccessPoint& ap, const FujiPoll& poll) {
    if (!connected()) return false;
    const NimBLEUUID control{std::string(fuji::kControlServiceUuid)};
    const NimBLEUUID launch{std::string(fuji::kLaunchUuid)};
    const uint32_t startMs = millis();
    uint32_t lastReadMs = startMs;
    int attempts = 0;
    bool request = true;
    while (_apState != FujiApState::Launched || request) {
        if (request) {
            if (++attempts > kApLaunchAttempts) {
                LOGW(kTag, "access point: camera stays busy");
                return false;
            }
            _apState = FujiApState::Unknown;
            request = false;
            if (!_client->setValue(control, launch,
                                   NimBLEAttValue(fuji::kLaunchRemote, sizeof(fuji::kLaunchRemote)),
                                   true)) {
                LOGW(kTag, "access point: request not accepted err=%d", _client->getLastError());
                return false;
            }
        }
        if (!connected() || millis() - startMs >= kApLaunchTimeoutMs) {
            LOGW(kTag, "access point: not up, connected=%d attempts=%d", connected() ? 1 : 0, attempts);
            return false;
        }
        if (poll()) return false;
        if (_apState == FujiApState::Busy) {
            delay(kApBusyRetryMs);
            request = true;
            continue;
        }
        delay(kPollMs);
        // No indication comes when the access point was already up. "Busy" is
        // also the idle value, so only "launched" counts here.
        if (millis() - lastReadMs >= kApReadIntervalMs) {
            const NimBLEAttValue state =
                _client->getValue(NimBLEUUID(std::string(fuji::kStateServiceUuid)),
                                  NimBLEUUID(std::string(fuji::kApStateUuid)));
            lastReadMs = millis();
            if (parseFujiApState(state.data(), state.size()) == FujiApState::Launched) {
                _apState = FujiApState::Launched;
            }
        }
    }

    const NimBLEUUID wifi{std::string(fuji::kWifiServiceUuid)};
    // Fixed-size fields padded with NULs; c_str() ends at the first one.
    ap.ssid = std::string(_client->getValue(wifi, NimBLEUUID(std::string(fuji::kApSsidUuid)))).c_str();
    ap.password =
        std::string(_client->getValue(wifi, NimBLEUUID(std::string(fuji::kApPasswordUuid)))).c_str();
    LOGI(kTag, "access point up in %lu ms attempts=%d ssid_len=%u password_len=%u",
         static_cast<unsigned long>(millis() - startMs), attempts,
         static_cast<unsigned>(ap.ssid.size()), static_cast<unsigned>(ap.password.size()));
    return !ap.ssid.empty();
}

void FujiBleClient::disconnect() {
    if (_client == nullptr) return;
    _shutter = nullptr;
    if (_client->isConnected()) {
        _client->disconnect();
        const uint32_t startMs = millis();
        while (_client->getConnHandle() != BLE_HS_CONN_HANDLE_NONE &&
               millis() - startMs < kDisconnectWaitMs) {
            delay(kPollMs);
        }
    }
    NimBLEDevice::deleteClient(_client);
    _client = nullptr;
}

bool FujiBleClient::forgetBonds() {
    if (!begin()) return false;
    disconnect();
    return NimBLEDevice::deleteAllBonds();
}

void FujiBleClient::onState(NimBLERemoteCharacteristic* characteristic,
                            const uint8_t* data,
                            size_t length) {
    if (characteristic->getUUID() == NimBLEUUID(std::string(fuji::kApStateUuid))) {
        _apState = parseFujiApState(data, length);
    }
    // Only values of the state service are logged: they are short flags, while
    // the others can carry the network name.
    const bool isFlag = characteristic->getRemoteService()->getUUID() ==
                        NimBLEUUID(std::string(fuji::kStateServiceUuid));
    LOGI(kTag, "state %.8s len=%u %s", characteristic->getUUID().toString().c_str(),
         static_cast<unsigned>(length),
         isFlag ? NimBLEUtils::dataToHexString(data, static_cast<uint8_t>(length)).c_str() : "");
}

void FujiBleClient::onScanEnd(const NimBLEScanResults&, int) { _scanEnded = true; }

void FujiBleClient::onDisconnect(NimBLEClient*, int reason) {
    _disconnectReason = reason;
    LOGI(kTag, "disconnected reason=0x%X", static_cast<unsigned>(reason));
}

void FujiBleClient::onConfirmPasskey(NimBLEConnInfo& connInfo, uint32_t) {
    // The code is confirmed on the camera; never log it.
    const bool accept = _allowPairing;
    if (!accept) _pairingRefused = true;
    LOGI(kTag, "pairing request %s", accept ? "accepted, confirm on the camera" : "refused");
    NimBLEDevice::injectConfirmPasskey(connInfo, accept);
}

void FujiBleClient::onAuthenticationComplete(NimBLEConnInfo& connInfo) {
    LOGI(kTag, "security complete bonded=%d encrypted=%d authenticated=%d",
         connInfo.isBonded() ? 1 : 0, connInfo.isEncrypted() ? 1 : 0,
         connInfo.isAuthenticated() ? 1 : 0);
}

}  // namespace rvf
