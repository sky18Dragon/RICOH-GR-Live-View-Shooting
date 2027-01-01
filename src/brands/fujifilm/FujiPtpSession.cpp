#include "FujiPtpSession.h"

#include <algorithm>
#include <cstdio>
#include <string>

namespace rvf {

namespace {

constexpr uint32_t kGreetingLength = 82;
constexpr size_t kGreetingHeader = 8;  // u32 length, u32 type
constexpr uint32_t kGreetingRequest = 1;
constexpr uint32_t kGreetingAccepted = 2;
constexpr uint32_t kProtocolVersion = 0x8F53E4F2;
// Same identifier in every known client.
constexpr uint32_t kClientId[] = {0x5D48A5AD, 0x0B7FB287, 0xD0DED5D3};
constexpr size_t kGreetingNameOffset = 28;
// Bodies often refuse the first greeting while they are still starting up.
constexpr int kGreetingAttempts = 6;
constexpr uint32_t kGreetingRetryMs = 500;
// An OpenSession sent sooner is never answered.
constexpr uint32_t kGreetingSettleMs = 50;

constexpr uint16_t kContainerCommand = 1;
constexpr uint16_t kContainerData = 2;
constexpr uint16_t kContainerResponse = 3;
constexpr size_t kContainerHeader = 12;
constexpr size_t kMaxPayload = 4 * 1024;
// Only the preview of a picture just taken is larger than that; nobody uses it.
constexpr size_t kMaxSkipped = 16 * 1024 * 1024;
constexpr size_t kEventEntry = 6;  // u16 property, u32 value

constexpr uint16_t kOpenSession = 0x1002;
constexpr uint16_t kCloseSession = 0x1003;
constexpr uint16_t kInitiateCapture = 0x100E;
constexpr uint16_t kGetProperty = 0x1015;
constexpr uint16_t kSetProperty = 0x1016;
constexpr uint16_t kTerminateOpenCapture = 0x1018;
constexpr uint16_t kInitiateOpenCapture = 0x101C;
constexpr uint16_t kGetCapturePreview = 0x9022;

constexpr uint16_t kOk = 0x2001;
constexpr uint16_t kBusy = 0x2019;
constexpr uint16_t kSessionAlreadyOpen = 0x201E;

constexpr uint16_t kDeviceError = 0xD21B;  // 4 was seen when no picture was taken
constexpr uint16_t kEvents = 0xD212;
constexpr uint16_t kCameraState = 0xDF00;
constexpr uint16_t kClientState = 0xDF01;
constexpr uint16_t kRemoteVersion = 0xDF24;
constexpr uint16_t kLiveVersion = 0xDF2A;

constexpr uint16_t kClientLiveView = 22;

constexpr uint16_t kEventPreviewOffered = 0xC001;
constexpr uint16_t kEventPictureTaken = 0xC004;

constexpr uint32_t kWaitStepMs = 5;
// Changing the client state can open a dialog on the camera.
constexpr uint32_t kDialogTimeoutMs = 30000;
constexpr int kBusyAttempts = 5;
constexpr uint32_t kPollMs = 100;
constexpr int kAccessPolls = 300;
// When closing, the camera may already be gone.
constexpr uint32_t kCloseTimeoutMs = 2000;
constexpr uint32_t kEventsIntervalMs = 3000;
constexpr uint32_t kEventsIntervalShotMs = 500;
// Includes focusing and the exposure.
constexpr uint32_t kShotTimeoutMs = 15000;
constexpr int kMaxLoggedEvents = 5;

uint16_t u16(const uint8_t* p) { return static_cast<uint16_t>(p[0] | (p[1] << 8)); }
uint32_t u32(const uint8_t* p) {
    return static_cast<uint32_t>(u16(p)) | (static_cast<uint32_t>(u16(p + 2)) << 16);
}
void put16(std::vector<uint8_t>& out, uint16_t value) {
    out.push_back(static_cast<uint8_t>(value));
    out.push_back(static_cast<uint8_t>(value >> 8));
}
void put32(std::vector<uint8_t>& out, uint32_t value) {
    put16(out, static_cast<uint16_t>(value));
    put16(out, static_cast<uint16_t>(value >> 16));
}
void putContainer(std::vector<uint8_t>& out,
                  uint16_t type,
                  uint16_t code,
                  uint32_t transaction,
                  size_t payloadLength) {
    put32(out, static_cast<uint32_t>(kContainerHeader + payloadLength));
    put16(out, type);
    put16(out, code);
    put32(out, transaction);
}

template <typename... Args>
void logLine(const FujiLog& log, const char* format, Args... args) {
    char line[96];
    std::snprintf(line, sizeof(line), format, args...);
    log(line);
}

}  // namespace

FujiRead FujiPacketReader::poll(IFujiSocket& socket,
                                uint8_t* payload,
                                size_t capacity,
                                size_t& length) {
    for (;;) {
        const bool inHeader = _received < _headerLength;
        const size_t total = inHeader ? _headerLength : u32(_header);
        if (!inHeader) {
            if (total < _headerLength) return FujiRead::Lost;
            if (total - _headerLength > std::max(capacity, _maxSkipped)) return FujiRead::Lost;
            if (_received == total) {
                _received = 0;
                length = total - _headerLength;
                return FujiRead::Ready;
            }
        }
        uint8_t* target = _header + _received;
        size_t wanted = total - _received;
        if (!inHeader) {
            const bool skip = total - _headerLength > capacity;
            target = skip ? payload : payload + (_received - _headerLength);
            if (skip) wanted = std::min(wanted, capacity);
        }
        const int count = socket.readAvailable(target, wanted);
        if (count < 0) return FujiRead::Lost;
        if (count == 0) return FujiRead::Waiting;
        _received += static_cast<size_t>(count);
    }
}

FujiPtpSession::FujiPtpSession(IFujiSocket& socket, Clock nowMs, Wait wait, FujiLog log)
    : _socket(socket),
      _nowMs(std::move(nowMs)),
      _wait(std::move(wait)),
      _log(std::move(log)),
      _replies(kContainerHeader, kMaxSkipped),
      _eventPackets(kContainerHeader) {}

bool FujiPtpSession::greet(const char* clientName) {
    std::vector<uint8_t> request;
    put32(request, kGreetingLength);
    put32(request, kGreetingRequest);
    put32(request, kProtocolVersion);
    for (const uint32_t part : kClientId) put32(request, part);
    request.resize(kGreetingLength, 0);
    // UTF-16LE with a closing NUL; the name is plain ASCII.
    for (size_t i = 0; clientName[i] != '\0' && kGreetingNameOffset + 2 * i + 4 <= kGreetingLength;
         ++i) {
        request[kGreetingNameOffset + 2 * i] = static_cast<uint8_t>(clientName[i]);
    }

    _payload.resize(kMaxPayload);
    FujiPacketReader reader(kGreetingHeader);
    for (int attempt = 1; attempt <= kGreetingAttempts; ++attempt) {
        size_t length = 0;
        if (!_socket.write(request.data(), request.size()) ||
            await([&] { return reader.poll(_socket, _payload.data(), _payload.size(), length); },
                  kReplyTimeoutMs) != FujiRead::Ready) {
            logLine(_log, "ptp greeting: no answer, attempt %d", attempt);
            return false;
        }
        const uint32_t type = u32(reader.header() + 4);
        if (type == kGreetingAccepted) {
            logLine(_log, "ptp greeting accepted, attempt %d", attempt);
            return _wait(kGreetingSettleMs);
        }
        logLine(_log, "ptp greeting refused type=%u reason=0x%X", static_cast<unsigned>(type),
                length >= 4 ? static_cast<unsigned>(u32(_payload.data())) : 0U);
        if (!_wait(kGreetingRetryMs)) return false;
    }
    return false;
}

bool FujiPtpSession::openSession() {
    // The first transaction ID is 1, unlike standard PTP.
    _transaction = 1;
    _broken = false;
    _previewOffered = _shotRequested = _shotRunning = false;
    _shotResult = FujiShot::None;
    _replies.reset();
    _eventPackets.reset();
    _payload.resize(kMaxPayload);
    const uint16_t code = transact(kOpenSession, {1});
    _sessionOpen = code == kOk || code == kSessionAlreadyOpen;
    logLine(_log, "ptp open session: 0x%04X", code);
    return _sessionOpen;
}

bool FujiPtpSession::waitForAccess() {
    for (int i = 0; i < kAccessPolls; ++i) {
        const uint16_t code = getProperty(kEvents);
        if (code == 0) return false;
        const int64_t state = code == kOk ? fujiEventValue(_data, kCameraState) : -1;
        if (state > 0) {
            logLine(_log, "ptp access granted, camera state %d", static_cast<int>(state));
            return true;
        }
        if (i == 0) logLine(_log, "ptp waiting for access, code=0x%04X", code);
        if (!_wait(kPollMs)) return false;
    }
    return false;
}

bool FujiPtpSession::startLiveView() {
    if (getProperty(kRemoteVersion) == kOk && _data.size() >= 4) {
        logLine(_log, "ptp remote version 0x%X", static_cast<unsigned>(u32(_data.data())));
    }
    // libfuji goes through the gallery state (20) first; the X100VI accepts
    // live view directly.
    std::vector<uint8_t> state;
    put16(state, kClientLiveView);
    if (setProperty(kClientState, state, kDialogTimeoutMs) != kOk) return false;
    if (!echoProperty(kLiveVersion)) return false;

    const uint32_t transaction = _transaction;
    const uint16_t code = transact(kInitiateOpenCapture, {0, 0});
    logLine(_log, "ptp start live view: 0x%04X", code);
    if (code != kOk) return false;
    _captureTransaction = transaction;
    getProperty(kEvents);
    _eventsSentMs = _lastAnswerMs = _nowMs();
    return _wait(kGreetingSettleMs);
}

bool FujiPtpSession::service() {
    if (_broken) return false;
    const uint32_t nowMs = _nowMs();
    if (_pendingTransaction == 0) {
        if (_shotRunning && nowMs - _shotSentMs >= kShotTimeoutMs) {
            finishShot(FujiShot::Failed, "no picture announced");
        }
        const uint32_t intervalMs = _shotRunning ? kEventsIntervalShotMs : kEventsIntervalMs;
        if (_previewOffered) {
            _previewOffered = false;
            _pendingOperation = kGetCapturePreview;
            _pendingTransaction = send(kGetCapturePreview, {});
        } else if (_shotRequested) {
            _shotRequested = false;
            // Set now: the announcement can overtake the answer.
            _shotRunning = true;
            _shotSentMs = nowMs;
            _pendingOperation = kInitiateCapture;
            _pendingTransaction = send(kInitiateCapture, {0, 0});
        } else if (nowMs - _eventsSentMs >= intervalMs) {
            _eventsSentMs = nowMs;
            _pendingOperation = kGetProperty;
            _pendingTransaction = send(kGetProperty, {kEvents});
        } else {
            return true;
        }
        _broken = _pendingTransaction == 0;
        return !_broken;
    }
    uint16_t code = 0;
    switch (pollReply(_pendingTransaction, code)) {
        case FujiRead::Waiting:
            return true;
        case FujiRead::Lost:
            _broken = true;
            return false;
        case FujiRead::Ready:
            break;
    }
    _pendingTransaction = 0;
    _lastAnswerMs = nowMs;
    if (_pendingOperation == kGetCapturePreview) {
        logLine(_log, "ptp picture preview fetched: 0x%04X", code);
    } else if (_pendingOperation == kInitiateCapture) {
        logLine(_log, "ptp shot: 0x%04X", code);
        if (code != kOk) finishShot(FujiShot::Failed, "refused");
    } else {
        const int64_t error = fujiEventValue(_data, kDeviceError);
        // An unchanged error is still the one of an earlier shot.
        if (error > 0 && error != fujiEventValue(_events, kDeviceError)) {
            finishShot(FujiShot::Failed, "camera error");
        }
        logChangedEvents();
    }
    return true;
}

void FujiPtpSession::finishShot(FujiShot result, const char* reason) {
    if (!_shotRunning) return;
    _shotRunning = false;
    _shotResult = result;
    logLine(_log, "ptp shot finished after %u ms: %s", static_cast<unsigned>(_nowMs() - _shotSentMs),
            reason);
}

void FujiPtpSession::readEvents(IFujiSocket& events) {
    uint8_t payload[64];
    size_t length = 0;
    // A packet can arrive in parts, and `payload` does not outlive this call.
    // Only the header matters, so losing the start of a payload is fine.
    while (_eventPackets.poll(events, payload, sizeof(payload), length) == FujiRead::Ready) {
        const uint16_t code = u16(_eventPackets.header() + 6);
        logLine(_log, "ptp event 0x%04X", code);
        if (code == kEventPictureTaken) finishShot(FujiShot::Taken, "picture taken");
        if (code == kEventPreviewOffered) _previewOffered = true;
    }
}

FujiShot FujiPtpSession::takeShotResult() {
    const FujiShot result = _shotResult;
    _shotResult = FujiShot::None;
    return result;
}

void FujiPtpSession::logChangedEvents() {
    std::string line;
    int changes = 0;
    for (size_t at = 2; at + kEventEntry <= _data.size(); at += kEventEntry) {
        const uint16_t property = u16(_data.data() + at);
        const uint32_t value = u32(_data.data() + at + 2);
        if (fujiEventValue(_events, property) == static_cast<int64_t>(value)) continue;
        if (++changes > kMaxLoggedEvents) break;
        char text[16];
        std::snprintf(text, sizeof(text), " %04X=%X", property, static_cast<unsigned>(value));
        line += text;
    }
    _events = _data;
    if (changes > 0) _log(("ptp changed" + line).c_str());
}

void FujiPtpSession::close() {
    if (_captureTransaction != 0) {
        transact(kTerminateOpenCapture, {_captureTransaction}, nullptr, kCloseTimeoutMs);
    }
    if (_sessionOpen) transact(kCloseSession, {}, nullptr, kCloseTimeoutMs);
    static const uint8_t kGoodbye[] = {8, 0, 0, 0, 0xFF, 0xFF, 0xFF, 0xFF};
    _socket.write(kGoodbye, sizeof(kGoodbye));
    _captureTransaction = 0;
    _sessionOpen = false;
}

uint32_t FujiPtpSession::send(uint16_t operation,
                              const std::vector<uint32_t>& params,
                              const std::vector<uint8_t>* dataOut) {
    const uint32_t transaction = _transaction++;
    std::vector<uint8_t> packet;
    putContainer(packet, kContainerCommand, operation, transaction, params.size() * 4);
    for (const uint32_t param : params) put32(packet, param);
    if (dataOut != nullptr) {
        putContainer(packet, kContainerData, operation, transaction, dataOut->size());
        packet.insert(packet.end(), dataOut->begin(), dataOut->end());
    }
    _data.clear();
    return _socket.write(packet.data(), packet.size()) ? transaction : 0;
}

FujiRead FujiPtpSession::pollReply(uint32_t transaction, uint16_t& code) {
    for (;;) {
        size_t length = 0;
        const FujiRead result = _replies.poll(_socket, _payload.data(), _payload.size(), length);
        if (result != FujiRead::Ready) return result;
        const uint16_t type = u16(_replies.header() + 4);
        code = u16(_replies.header() + 6);
        const uint32_t id = u32(_replies.header() + 8);
        // Late answer to a request nobody waits for any more.
        if (id < transaction) continue;
        if (id != transaction || (type != kContainerData && type != kContainerResponse)) {
            logLine(_log, "ptp bad packet type=%u code=0x%04X len=%u", type, code,
                    static_cast<unsigned>(length));
            return FujiRead::Lost;
        }
        if (type == kContainerResponse) return FujiRead::Ready;
        if (length <= _payload.size()) _data.assign(_payload.data(), _payload.data() + length);
    }
}

FujiRead FujiPtpSession::await(const std::function<FujiRead()>& poll, uint32_t timeoutMs) {
    const uint32_t startMs = _nowMs();
    for (;;) {
        const FujiRead result = poll();
        if (result != FujiRead::Waiting) return result;
        if (_nowMs() - startMs >= timeoutMs) return FujiRead::Lost;
        if (!_wait(kWaitStepMs)) return FujiRead::Waiting;
    }
}

uint16_t FujiPtpSession::transact(uint16_t operation,
                                  const std::vector<uint32_t>& params,
                                  const std::vector<uint8_t>* dataOut,
                                  uint32_t timeoutMs) {
    if (_broken) return 0;
    _pendingTransaction = 0;
    uint16_t code = 0;
    FujiRead result = FujiRead::Lost;
    const uint32_t transaction = send(operation, params, dataOut);
    if (transaction != 0) {
        result = await([&] { return pollReply(transaction, code); }, timeoutMs);
    }
    if (result == FujiRead::Ready) return code;
    _broken = result == FujiRead::Lost;
    logLine(_log, "ptp op 0x%04X: %s", operation, _broken ? "no answer" : "cancelled");
    return 0;
}

uint16_t FujiPtpSession::getProperty(uint16_t property) {
    return transact(kGetProperty, {property});
}

uint16_t FujiPtpSession::setProperty(uint16_t property,
                                     const std::vector<uint8_t>& value,
                                     uint32_t timeoutMs) {
    uint16_t code = 0;
    for (int attempt = 0; attempt < kBusyAttempts; ++attempt) {
        if (attempt > 0 && !_wait(kPollMs)) break;
        code = transact(kSetProperty, {property}, &value, timeoutMs);
        if (code != kBusy) break;
    }
    logLine(_log, "ptp set %04X: 0x%04X", property, code);
    return code;
}

bool FujiPtpSession::echoProperty(uint16_t property) {
    const uint16_t code = getProperty(property);
    if (code != kOk || _data.empty()) {
        logLine(_log, "ptp get %04X: 0x%04X", property, code);
        return false;
    }
    const std::vector<uint8_t> value = _data;
    return setProperty(property, value) == kOk;
}

int64_t fujiEventValue(const std::vector<uint8_t>& events, uint16_t property) {
    if (events.size() < 2) return -1;
    const size_t count = u16(events.data());
    for (size_t i = 0; i < count && 2 + (i + 1) * kEventEntry <= events.size(); ++i) {
        const uint8_t* entry = events.data() + 2 + i * kEventEntry;
        if (u16(entry) == property) return u32(entry + 2);
    }
    return -1;
}

FujiRead fujiPollFrame(FujiPacketReader& reader,
                       IFujiSocket& video,
                       uint8_t* buffer,
                       size_t capacity,
                       size_t& length) {
    const FujiRead result = reader.poll(video, buffer, capacity, length);
    const bool jpeg = length > 2 && buffer[0] == 0xFF && buffer[1] == 0xD8;
    return result == FujiRead::Ready && !jpeg ? FujiRead::Waiting : result;
}

}  // namespace rvf
