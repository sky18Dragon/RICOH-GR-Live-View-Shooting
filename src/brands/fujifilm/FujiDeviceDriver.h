#pragma once

#include "../../core/Logger.h"
#include "FujiBleClient.h"
#include "FujiCameraStore.h"
#include "FujiDriver.h"
#include "FujiWifiLiveView.h"

namespace rvf {

struct FujiDeviceParts {
    FujiBleClient bleClient;
    FujiWifiLiveView liveView;
    FujiCameraStore cameraStore;
};

// FujiDriver on the StickS3 radio and flash. The parts are a base class so
// they are constructed before the driver that refers to them.
class FujiDeviceDriver : private FujiDeviceParts, public FujiDriver {
public:
    FujiDeviceDriver()
        : FujiDriver(bleClient, liveView, cameraStore,
                     [](const char* line) { LOGI("FUJI", "%s", line); }) {}
};

}  // namespace rvf
