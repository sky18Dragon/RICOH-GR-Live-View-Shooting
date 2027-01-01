#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <string>

// Fujifilm secure BLE profile (X100VI firmware 1.30 and later). Pure protocol
// rules without NimBLE, so they run in native tests.
//
// Values come from furble (MIT, Copyright (c) 2020 Guo-Rong Koh) and libfuji
// (MIT), checked against the X100VI 1.31 GATT table of fffw (profile ad14d4).
// None of this has been confirmed on our own camera yet.
namespace rvf {

namespace fuji {

// Advertised while the camera accepts a pairing; also holds status and name.
constexpr const char* kPairServiceUuid = "123d8f06-62a1-4935-9322-833c531ee225";
constexpr const char* kStatusUuid = "f557d96b-8284-4667-8793-b971c1deca2a";
constexpr const char* kClientNameUuid = "85b9163e-62d1-49ff-a6f5-054b4630d4a1";
// Some bodies advertise this one in pairing mode instead.
constexpr const char* kInfoServiceUuid = "a9d2b304-e8d6-4902-8336-352b772d7597";

constexpr const char* kStateServiceUuid = "4c0020fe-f3b6-40de-acc9-77d129067b14";
constexpr const char* kWifiServiceUuid = "4e941240-d01d-46b9-a5ea-67636806830b";
constexpr const char* kReconnectServiceUuid = "804daa8e-ffeb-4ab3-8e75-6edd7303208d";
// How often the camera asks for a location, in seconds (u16 LE). We never send
// one, but furble treats writing it as a required part of every connection.
constexpr const char* kLocationIntervalUuid = "c95d91ae-b247-4d6d-8661-7dd5d6a0f85b";
constexpr uint8_t kLocationInterval[] = {10, 0};

constexpr const char* kControlServiceUuid = "6514eb81-4e8f-458d-aa2a-e691336cdfac";
// Starts a camera function; "remote shooting" opens the access point.
constexpr const char* kLaunchUuid = "600655e6-3637-42f1-8fb2-44efc5c63b13";
constexpr uint8_t kLaunchRemote[] = {4, 0};
constexpr const char* kApStateUuid = "a68e3f66-0fcc-4395-8d4c-aa980b5877fa";
constexpr const char* kApSsidUuid = "bf6dc9cf-3606-4ec9-a4c8-d77576e93ea4";
constexpr const char* kApPasswordUuid = "e809256a-915c-4967-92e8-53b7d4cad213";
constexpr const char* kShutterUuid = "7fcf49c6-4ff0-4777-a03d-1a79166af7a8";

constexpr size_t kSerialLength = 5;
constexpr size_t kMaxClientNameLength = 30;
// Name the camera lists for this device, over Bluetooth and Wi-Fi alike.
constexpr char kClientName[] = "StickS3-Remote";
static_assert(sizeof(kClientName) - 1 <= kMaxClientNameLength, "client name too long");

// Half press, time for autofocus, full press, release. TODO_UNVERIFIED: tune
// on hardware.
constexpr uint32_t kFocusHoldMs = 500;
constexpr uint32_t kPressHoldMs = 200;

}  // namespace fuji

enum class FujiAdvertKind : uint8_t {
    NotFuji,
    Basic,   // firmware before 1.30: other pairing scheme, not supported
    Secure,
};

struct FujiAdvert {
    FujiAdvertKind kind = FujiAdvertKind::NotFuji;
    std::string serial;  // short body serial, Secure only; survives address changes
};

// `data` is the manufacturer data, starting with the little-endian company ID.
FujiAdvert parseFujiAdvert(const uint8_t* data, size_t length);

enum class FujiApState : uint8_t { Busy, Launched, Launching, Unknown };
FujiApState parseFujiApState(const uint8_t* data, size_t length);

using FujiStatus = std::array<uint8_t, 4>;
// The camera expects its status echoed with the last byte replaced, on every
// connection. False when the status does not have the known length.
bool fujiStatusReply(const uint8_t* status, size_t length, FujiStatus& reply);

// Writes one value to the shutter characteristic; true once acknowledged.
using FujiShutterWrite = std::function<bool(const uint8_t* data, size_t length)>;
using FujiWait = std::function<void(uint32_t ms)>;

bool fujiReleaseShutter(const FujiShutterWrite& write);
// Takes one picture. True when the camera acknowledged both press and release;
// it sends no known receipt that a picture was really taken. Always tries to
// release; `releaseOwed` is set when that failed and the button may still be
// held down.
bool fujiTakeShot(const FujiShutterWrite& write, const FujiWait& wait, bool& releaseOwed);

}  // namespace rvf
