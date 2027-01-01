#include "CameraRegistry.h"

#include "../brands/CameraBrandSelection.h"

#if RVF_BRAND_FUJIFILM
#include "../brands/fujifilm/FujiModels.h"
#else
#include "../brands/ricoh/RicohModels.h"
#endif

namespace rvf {

namespace {

#if RVF_BRAND_FUJIFILM
constexpr const auto& kModels = kFujiModels;
constexpr size_t kModelCount = kFujiModelCount;
constexpr size_t kDefaultModelIndex = kFujiDefaultModelIndex;
#else
constexpr const auto& kModels = kRicohModels;
constexpr size_t kModelCount = kRicohModelCount;
constexpr size_t kDefaultModelIndex = kRicohDefaultModelIndex;
#endif

}  // namespace

size_t cameraModelCount() {
    return kModelCount;
}

const CameraModelDescriptor& cameraModelAt(size_t index) {
    return kModels[index < kModelCount ? index : kDefaultModelIndex];
}

size_t defaultCameraModelIndex() {
    return kDefaultModelIndex;
}

size_t cameraModelIndex(CameraModelId id) {
    for (size_t i = 0; i < kModelCount; ++i) {
        if (kModels[i].id == id) {
            return i;
        }
    }
    return kDefaultModelIndex;
}

}  // namespace rvf
