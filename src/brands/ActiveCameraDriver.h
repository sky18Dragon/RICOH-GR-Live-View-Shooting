#pragma once

#include "CameraBrandSelection.h"

#if RVF_BRAND_FUJIFILM
#include "fujifilm/FujiDeviceDriver.h"
#else
#include "ricoh/RicohDriver.h"
#endif

namespace rvf {

// Driver of the brand compiled into this firmware.
#if RVF_BRAND_FUJIFILM
using ActiveCameraDriver = FujiDeviceDriver;
#else
using ActiveCameraDriver = RicohDriver;
#endif

}  // namespace rvf
