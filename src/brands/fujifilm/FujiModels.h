#pragma once

#include <cstddef>

#include "../../camera/CameraModel.h"

namespace rvf {

inline constexpr CameraModelId kFujiModelX100vi = 1;

// Pairing-guide order.
inline constexpr CameraModelDescriptor kFujiModels[] = {
    {kFujiModelX100vi, "X100VI", "Camera: set PAIRING"},
};
inline constexpr size_t kFujiModelCount = sizeof(kFujiModels) / sizeof(kFujiModels[0]);
inline constexpr size_t kFujiDefaultModelIndex = 0;

}  // namespace rvf
