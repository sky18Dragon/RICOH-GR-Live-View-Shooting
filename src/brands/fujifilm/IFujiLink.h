#pragma once

#include <cstddef>
#include <cstdint>
#include <functional>
#include <string>

#include "FujiPtpSession.h"

namespace rvf {

struct FujiCamera {
    std::string serial;
    std::string address;
    uint8_t addressType = 0;
};

// Keeps input and UI alive while the link blocks; true asks it to stop.
using FujiPoll = std::function<bool()>;

enum class FujiScanResult : uint8_t { NotFound, Found, OldFirmware, Cancelled };

enum class FujiConnectResult : uint8_t {
    Failed,
    Connected,     // encrypted, bonded, handshake done, shutter usable
    BondRejected,  // the camera no longer accepts our stored keys
    Cancelled,
};

struct FujiAccessPoint {
    std::string ssid;
    std::string password;  // never log
};

// Bluetooth link to one Fujifilm camera.
class IFujiLink {
public:
    virtual ~IFujiLink() = default;

    // One short scan round. An empty serial looks for a camera in pairing mode.
    virtual FujiScanResult scan(const std::string& serial,
                                FujiCamera& found,
                                const FujiPoll& poll) = 0;
    // Without `allowPairing`, a camera asking for a new pairing is refused.
    virtual FujiConnectResult connect(const FujiCamera& camera,
                                      bool allowPairing,
                                      const FujiPoll& poll) = 0;
    virtual bool connected() const = 0;
    // Whether the camera closed the last link itself, as it does when it is
    // switched off or goes to sleep, rather than getting out of reach.
    virtual bool endedByCamera() const = 0;
    virtual bool shoot() = 0;
    // Has the camera open its access point for remote shooting.
    virtual bool startAccessPoint(FujiAccessPoint& ap, const FujiPoll& poll) = 0;
    // Until the camera reports it closed, it stays in its remote screen, where
    // it confirms shoot() but takes no picture.
    virtual bool accessPointOpen() const = 0;
    virtual void disconnect() = 0;
    virtual bool forgetBonds() = 0;
};

// Live view over the camera's access point.
class IFujiLiveView {
public:
    virtual ~IFujiLiveView() = default;
    // On failure problem() says why, and close() is still needed.
    virtual bool open(const FujiAccessPoint& ap, const FujiPoll& poll) = 0;
    // Never waits for a frame. After Lost only close() is useful.
    virtual FujiRead pollFrame(uint8_t* buffer, size_t capacity, size_t& length) = 0;
    // Takes a picture; pollFrame() carries it out. The Bluetooth shutter does
    // nothing while live view is open.
    virtual void requestShot() = 0;
    virtual FujiShot takeShotResult() = 0;
    virtual void close() = 0;  // also fine when not open
    virtual const char* problem() const = 0;  // fits one portrait line
};

// Remembers which camera this device is paired with.
class IFujiCameraStore {
public:
    virtual ~IFujiCameraStore() = default;
    virtual std::string loadSerial() = 0;  // empty: not paired
    virtual bool saveSerial(const std::string& serial) = 0;
    virtual bool clear() = 0;
};

}  // namespace rvf
