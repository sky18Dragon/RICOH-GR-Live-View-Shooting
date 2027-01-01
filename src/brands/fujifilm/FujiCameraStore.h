#pragma once

#include <Preferences.h>

#include "IFujiLink.h"

namespace rvf {

// NVS namespace "cam.fuji". The Bluetooth keys are kept by NimBLE itself.
class FujiCameraStore : public IFujiCameraStore {
public:
    std::string loadSerial() override;
    bool saveSerial(const std::string& serial) override;
    bool clear() override;

private:
    bool begin();

    Preferences _prefs;
    bool _begun = false;
};

}  // namespace rvf
