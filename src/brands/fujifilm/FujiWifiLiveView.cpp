#include "FujiWifiLiveView.h"

#include <Arduino.h>
#include <WiFi.h>

#include "../../config.h"
#include "../../core/Logger.h"
#include "FujiProtocol.h"

namespace rvf {

namespace {

constexpr const char* kTag = "FUJI";
const IPAddress kCameraAddress(192, 168, 0, 1);
constexpr int32_t kTcpConnectTimeoutMs = 1500;
constexpr int kTcpConnectAttempts = 5;
// Neither a frame nor an answer for this long: the camera is gone.
constexpr uint32_t kSilenceMs = 10000;

// GrWifi takes a plain function as its cancel check.
const FujiPoll* joinPoll = nullptr;
bool keepJoining() { return joinPoll == nullptr || !(*joinPoll)(); }

}  // namespace

bool FujiTcpSocket::open(uint16_t port, const FujiPoll& poll) {
    for (int attempt = 1; attempt <= kTcpConnectAttempts; ++attempt) {
        if (_client.connect(kCameraAddress, port, kTcpConnectTimeoutMs)) {
            _client.setNoDelay(true);
            LOGI(kTag, "tcp %u open, attempt %d", port, attempt);
            return true;
        }
        if (poll()) return false;
        delay(200);
    }
    LOGW(kTag, "tcp %u refused", port);
    return false;
}

bool FujiTcpSocket::write(const uint8_t* data, size_t length) {
    return _client.connected() && _client.write(data, length) == length;
}

int FujiTcpSocket::readAvailable(uint8_t* data, size_t length) {
    // Checked first: bytes that arrived before the close still count.
    const bool open = _client.connected();
    if (_client.available() <= 0) return open ? 0 : -1;
    return _client.read(data, length);
}

FujiWifiLiveView::FujiWifiLiveView()
    : _session(
          _command, [] { return millis(); },
          [this](uint32_t ms) {
              delay(ms);
              return !(_poll && _poll());
          },
          [](const char* line) { LOGI(kTag, "%s", line); }) {}

bool FujiWifiLiveView::failed(const char* problem) {
    _problem = problem;
    LOGW(kTag, "live view: %s", problem);
    return false;
}

bool FujiWifiLiveView::open(const FujiAccessPoint& ap, const FujiPoll& poll) {
    _poll = poll;
    const bool opened = openStream(ap, poll);
    _poll = nullptr;  // its owner may be gone by the next call
    return opened;
}

bool FujiWifiLiveView::openStream(const FujiAccessPoint& ap, const FujiPoll& poll) {
    _problem = "";
    // Keep the camera's password out of flash.
    WiFi.persistent(false);
    _wifi.begin();
    joinPoll = &poll;
    const bool joined =
        _wifi.connect(ap.ssid.c_str(), ap.password.c_str(), WIFI_CONNECT_TIMEOUT_MS, keepJoining);
    joinPoll = nullptr;
    if (!joined) return failed("Wi-Fi join failed");

    if (!_command.open(fuji::kCommandPort, poll)) return failed("Camera port closed");
    if (!_session.greet(fuji::kClientName) || !_session.openSession()) {
        return failed("Session refused");
    }
    if (!_session.waitForAccess()) return failed("Access not granted");
    if (!_session.startLiveView()) return failed("Live view refused");
    if (!_events.open(fuji::kEventPort, poll) || !_video.open(fuji::kVideoPort, poll)) {
        return failed("Video port closed");
    }
    _frames.reset();
    _lastFrameMs = millis();
    return true;
}

FujiRead FujiWifiLiveView::pollFrame(uint8_t* buffer, size_t capacity, size_t& length) {
    if (!_wifi.isConnected()) {
        failed("Wi-Fi lost");
        return FujiRead::Lost;
    }
    const FujiRead result = fujiPollFrame(_frames, _video, buffer, capacity, length);
    if (result == FujiRead::Lost) {
        const uint8_t* header = _frames.header();
        LOGW(kTag, "video lost open=%d received=%u header=%02X%02X%02X%02X", _video.isOpen() ? 1 : 0,
             static_cast<unsigned>(_frames.received()), header[3], header[2], header[1], header[0]);
        failed("Preview stopped");
        return FujiRead::Lost;
    }
    _session.readEvents(_events);
    if (!_session.service()) {
        failed("Session lost");
        return FujiRead::Lost;
    }
    const uint32_t nowMs = millis();
    if (result == FujiRead::Ready) {
        _lastFrameMs = nowMs;
    } else if (nowMs - _lastFrameMs >= kSilenceMs && nowMs - _session.lastAnswerMs() >= kSilenceMs) {
        failed("Camera not answering");
        return FujiRead::Lost;
    }
    return result;
}

void FujiWifiLiveView::close() {
    if (WiFi.getMode() == WIFI_MODE_NULL) return;
    _video.close();
    _events.close();
    _session.close();
    _command.close();
    _wifi.disconnect();
    WiFi.mode(WIFI_OFF);
}

}  // namespace rvf
