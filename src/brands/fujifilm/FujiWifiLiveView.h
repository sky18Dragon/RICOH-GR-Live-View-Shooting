#pragma once

#include <WiFiClient.h>

#include "../../gr_wifi.h"
#include "FujiPtpSession.h"
#include "IFujiLink.h"

namespace rvf {

class FujiTcpSocket : public IFujiSocket {
public:
    bool open(uint16_t port, const FujiPoll& poll);
    void close() { _client.stop(); }
    bool isOpen() { return _client.connected(); }
    bool write(const uint8_t* data, size_t length) override;
    int readAvailable(uint8_t* data, size_t length) override;

private:
    WiFiClient _client;
};

// IFujiLiveView over the camera's own access point.
class FujiWifiLiveView : public IFujiLiveView {
public:
    FujiWifiLiveView();
    bool open(const FujiAccessPoint& ap, const FujiPoll& poll) override;
    FujiRead pollFrame(uint8_t* buffer, size_t capacity, size_t& length) override;
    void requestShot() override { _session.requestShot(); }
    FujiShot takeShotResult() override { return _session.takeShotResult(); }
    void close() override;
    const char* problem() const override { return _problem; }

private:
    bool openStream(const FujiAccessPoint& ap, const FujiPoll& poll);
    bool failed(const char* problem);

    GrWifi _wifi;
    FujiTcpSocket _command;
    FujiTcpSocket _events;
    FujiTcpSocket _video;
    FujiPtpSession _session;
    FujiPacketReader _frames{kFujiFrameHeader};
    uint32_t _lastFrameMs = 0;
    FujiPoll _poll;  // only while open() runs
    const char* _problem = "";
};

}  // namespace rvf
