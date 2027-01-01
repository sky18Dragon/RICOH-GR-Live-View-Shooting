#pragma once

#include <cstddef>
#include <cstdint>
#include <functional>
#include <vector>

// Fujifilm PTP/IP as spoken by the camera's own access point: a proprietary
// 82-byte greeting, then USB-style PTP containers over TCP. No Arduino
// dependency, so it runs in native tests.
//
// Ported from libfuji (MIT) and checked against fuji-bridge and fujikit (both
// MIT, X100VI gallery mode). None of them documents live view on the X100VI;
// the sequence here was confirmed on a real one.
namespace rvf {

namespace fuji {
constexpr uint16_t kCommandPort = 55740;
// The camera listens on these two only once live view has started.
constexpr uint16_t kEventPort = 55741;
constexpr uint16_t kVideoPort = 55742;
}  // namespace fuji

using FujiLog = std::function<void(const char*)>;

class IFujiSocket {
public:
    virtual ~IFujiSocket() = default;
    virtual bool write(const uint8_t* data, size_t length) = 0;
    // Takes what has already arrived, without waiting. Returns the byte count,
    // or -1 once the connection is closed and drained.
    virtual int readAvailable(uint8_t* data, size_t length) = 0;
};

enum class FujiRead : uint8_t { Waiting, Ready, Lost };

// Puts together packets without ever waiting for data. All three channels use
// the same framing: a header that starts with the u32 length of the whole
// packet, then the payload.
class FujiPacketReader {
public:
    // A payload larger than the buffer breaks the stream, unless it has at most
    // `maxSkipped` bytes: then it is read and dropped.
    explicit FujiPacketReader(size_t headerLength, size_t maxSkipped = 0)
        : _headerLength(headerLength), _maxSkipped(maxSkipped) {}

    void reset() { _received = 0; }
    // After Ready, header() and `payload` stay valid until the next call; a
    // dropped payload shows as length > capacity.
    FujiRead poll(IFujiSocket& socket, uint8_t* payload, size_t capacity, size_t& length);
    const uint8_t* header() const { return _header; }
    size_t received() const { return _received; }

private:
    static constexpr size_t kMaxHeader = 18;
    const size_t _headerLength;
    const size_t _maxSkipped;
    uint8_t _header[kMaxHeader] = {};
    size_t _received = 0;  // of the current packet, header included
};

enum class FujiShot : uint8_t { None, Taken, Failed };

// Command channel of one session. Every method blocks, except service().
class FujiPtpSession {
public:
    using Clock = std::function<uint32_t()>;
    // Sleeps for the given time; false asks the session to stop waiting.
    using Wait = std::function<bool(uint32_t)>;

    FujiPtpSession(IFujiSocket& socket, Clock nowMs, Wait wait, FujiLog log);

    bool greet(const char* clientName);
    bool openSession();
    // The camera may ask its user to press OK first.
    bool waitForAccess();
    bool startLiveView();
    // Sends requested shots, and asks for pending events from time to time so
    // that the camera keeps the session. Never waits: the camera may not answer
    // before its video has been read. False once the session is beyond repair.
    bool service();
    // While live view runs, the camera confirms the Bluetooth shutter but takes
    // no picture. service() sends this request instead.
    void requestShot() { _shotRequested = true; }
    // Outcome of the last shot, reported once. Accepting the request proves
    // nothing: the camera may fail to focus. Taken means it announced a new
    // picture on the event channel.
    FujiShot takeShotResult();
    // Reads what has arrived on the event channel.
    void readEvents(IFujiSocket& events);
    uint32_t lastAnswerMs() const { return _lastAnswerMs; }
    // Best effort; the camera may already be gone.
    void close();

private:
    static constexpr uint32_t kReplyTimeoutMs = 10000;

    // Returns the PTP response code, or 0 when there is none.
    uint16_t transact(uint16_t operation,
                      const std::vector<uint32_t>& params,
                      const std::vector<uint8_t>* dataOut = nullptr,
                      uint32_t timeoutMs = kReplyTimeoutMs);
    // Returns the transaction ID, or 0 when the connection failed.
    uint32_t send(uint16_t operation,
                  const std::vector<uint32_t>& params,
                  const std::vector<uint8_t>* dataOut = nullptr);
    FujiRead pollReply(uint32_t transaction, uint16_t& code);
    // Waiting means cancelled; a timeout counts as Lost.
    FujiRead await(const std::function<FujiRead()>& poll, uint32_t timeoutMs);
    void logChangedEvents();
    void finishShot(FujiShot result, const char* reason);
    uint16_t getProperty(uint16_t property);  // value ends up in _data
    uint16_t setProperty(uint16_t property,
                         const std::vector<uint8_t>& value,
                         uint32_t timeoutMs = kReplyTimeoutMs);
    bool echoProperty(uint16_t property);

    IFujiSocket& _socket;
    Clock _nowMs;
    Wait _wait;
    FujiLog _log;
    FujiPacketReader _replies;
    FujiPacketReader _eventPackets;
    std::vector<uint8_t> _payload;
    std::vector<uint8_t> _data;  // data phase of the last transaction
    std::vector<uint8_t> _events;  // as last logged
    uint32_t _transaction = 0;
    uint32_t _captureTransaction = 0;  // 0: live view not running
    uint32_t _pendingTransaction = 0;  // 0: no answer pending in service()
    uint16_t _pendingOperation = 0;
    bool _previewOffered = false;  // the video stands still until it is fetched
    bool _shotRequested = false;
    bool _shotRunning = false;  // accepted, outcome not known yet
    uint32_t _shotSentMs = 0;
    FujiShot _shotResult = FujiShot::None;
    uint32_t _eventsSentMs = 0;
    uint32_t _lastAnswerMs = 0;
    bool _sessionOpen = false;
    bool _broken = false;  // an answer is missing or out of step
};

// Value of `property` in an event list (D212), or -1 when it is not listed.
int64_t fujiEventValue(const std::vector<uint8_t>& events, uint16_t property);

// The next JPEG of the video channel. `reader` needs a kFujiFrameHeader header.
constexpr size_t kFujiFrameHeader = 18;  // length, then 14 bytes of unknown meaning
FujiRead fujiPollFrame(FujiPacketReader& reader,
                       IFujiSocket& video,
                       uint8_t* buffer,
                       size_t capacity,
                       size_t& length);

}  // namespace rvf
