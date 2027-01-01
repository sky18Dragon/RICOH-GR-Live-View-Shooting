#include "FujiProtocol.h"

namespace rvf {

namespace {

constexpr uint8_t kCompanyIdLow = 0xD8;
constexpr uint8_t kCompanyIdHigh = 0x04;
constexpr uint8_t kAdvertSecure = 0x01;
constexpr uint8_t kAdvertBasic = 0x02;
constexpr size_t kAdvertHeaderLength = 3;

constexpr uint8_t kStatusReplyByte = 0x20;

constexpr uint8_t kShutterCommand[] = {0x01, 0x00};
constexpr uint8_t kShutterRelease[] = {0x00, 0x00};
constexpr uint8_t kShutterPress[] = {0x02, 0x00};
constexpr uint8_t kShutterFocus[] = {0x03, 0x00};

template <size_t N>
bool sendShutter(const FujiShutterWrite& write, const uint8_t (&action)[N]) {
    return write(kShutterCommand, sizeof(kShutterCommand)) && write(action, N);
}

}  // namespace

FujiAdvert parseFujiAdvert(const uint8_t* data, size_t length) {
    FujiAdvert advert;
    if (data == nullptr || length < kAdvertHeaderLength || data[0] != kCompanyIdLow ||
        data[1] != kCompanyIdHigh) {
        return advert;
    }
    if (data[2] == kAdvertBasic) {
        advert.kind = FujiAdvertKind::Basic;
    } else if (data[2] == kAdvertSecure &&
               length >= kAdvertHeaderLength + fuji::kSerialLength) {
        advert.kind = FujiAdvertKind::Secure;
        advert.serial.assign(reinterpret_cast<const char*>(data + kAdvertHeaderLength),
                             fuji::kSerialLength);
    }
    return advert;
}

FujiApState parseFujiApState(const uint8_t* data, size_t length) {
    // u16 0x8000 + state; some firmware sends the low byte alone.
    if (data == nullptr || length == 0) return FujiApState::Unknown;
    switch (data[0]) {
        case 0: return FujiApState::Busy;
        case 1: return FujiApState::Launched;
        case 2: return FujiApState::Launching;
        default: return FujiApState::Unknown;
    }
}

bool fujiStatusReply(const uint8_t* status, size_t length, FujiStatus& reply) {
    if (status == nullptr || length != reply.size()) return false;
    reply = {status[0], status[1], status[2], kStatusReplyByte};
    return true;
}

bool fujiReleaseShutter(const FujiShutterWrite& write) {
    return sendShutter(write, kShutterRelease);
}

bool fujiTakeShot(const FujiShutterWrite& write, const FujiWait& wait, bool& releaseOwed) {
    bool pressed = sendShutter(write, kShutterFocus);
    if (pressed) {
        wait(fuji::kFocusHoldMs);
        pressed = sendShutter(write, kShutterPress);
    }
    if (pressed) wait(fuji::kPressHoldMs);
    releaseOwed = !fujiReleaseShutter(write);
    return pressed && !releaseOwed;
}

}  // namespace rvf
