#include "FujiCameraStore.h"

#include "FujiProtocol.h"

namespace rvf {

namespace {
constexpr const char* kNamespace = "cam.fuji";
constexpr const char* kSerialKey = "serial";
}  // namespace

bool FujiCameraStore::begin() {
    if (!_begun) _begun = _prefs.begin(kNamespace, false);
    return _begun;
}

std::string FujiCameraStore::loadSerial() {
    if (!begin() || !_prefs.isKey(kSerialKey)) return {};
    const std::string serial = _prefs.getString(kSerialKey, "").c_str();
    return serial.size() == fuji::kSerialLength ? serial : std::string();
}

bool FujiCameraStore::saveSerial(const std::string& serial) {
    return begin() && _prefs.putString(kSerialKey, serial.c_str()) == serial.size();
}

bool FujiCameraStore::clear() {
    return begin() && (!_prefs.isKey(kSerialKey) || _prefs.remove(kSerialKey));
}

}  // namespace rvf
