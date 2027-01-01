#include <cstring>
#include <algorithm>
#include <deque>
#include <functional>
#include <string>
#include <vector>

#include <unity.h>

void setUp(void) {}
void tearDown(void) {}

#include "../test_native_app_runtime/SimCameraDriver.h"
#include "brands/fujifilm/FujiDriver.h"
#include "brands/fujifilm/FujiModels.h"
#include "brands/fujifilm/FujiProtocol.h"
#include "brands/fujifilm/FujiPtpSession.h"
#include "camera/CameraRegistry.h"
#include "ui/UiCoordinator.h"

// Runs in env:native-fuji-x100vi: the real FujiDriver behind the real
// AppRuntime, wired the way main.cpp wires them, on a scripted Bluetooth link.

namespace {

using rvf::ButtonEvents;
using rvf::FujiCamera;
using rvf::FujiConnectResult;
using rvf::FujiPoll;
using rvf::FujiRead;
using rvf::FujiScanResult;
using rvf::UiOrientation;
using rvf::UiScene;

constexpr const char* kSerial = "1D7B8";

class FakeLink : public rvf::IFujiLink {
public:
  // Consumed one per call; when empty, scans find the camera and connects work.
  std::deque<FujiScanResult> scans;
  std::deque<FujiConnectResult> connects;
  std::vector<std::string> scannedFor;
  std::vector<bool> pairingAllowed;
  bool linked = false;
  bool shotOk = true;
  bool forgetOk = true;
  bool apOk = true;
  int apStarts = 0;
  bool dropOnApStart = false;
  bool apOpen = false;
  bool accessPointOpen() const override { return apOpen; }
  int shots = 0;
  // Advanced by `connectMs` during connect(), like the real blocking call.
  uint32_t* clock = nullptr;
  uint32_t connectMs = 0;
  int forgets = 0;

  FujiScanResult scan(const std::string& serial, FujiCamera& found, const FujiPoll& poll) override {
    scannedFor.push_back(serial);
    if (poll()) return FujiScanResult::Cancelled;
    const FujiScanResult result = next(scans, FujiScanResult::Found);
    if (result == FujiScanResult::Found) found = {kSerial, "aa:bb:cc:dd:ee:ff", 1};
    return result;
  }
  FujiConnectResult connect(const FujiCamera&, bool allowPairing, const FujiPoll& poll) override {
    pairingAllowed.push_back(allowPairing);
    if (clock != nullptr) *clock += connectMs;
    if (poll()) return FujiConnectResult::Cancelled;
    const FujiConnectResult result = next(connects, FujiConnectResult::Connected);
    linked = result == FujiConnectResult::Connected;
    return result;
  }
  bool connected() const override { return linked; }
  bool byCamera = true;
  bool endedByCamera() const override { return byCamera; }
  bool shoot() override { ++shots; return shotOk; }
  bool startAccessPoint(rvf::FujiAccessPoint& ap, const FujiPoll& poll) override {
    ++apStarts;
    if (poll()) return false;
    if (dropOnApStart) linked = false;
    ap = {"ssid", "password"};
    return apOk;
  }
  void disconnect() override { linked = false; }
  bool forgetBonds() override { ++forgets; return forgetOk; }

private:
  template <typename T>
  static T next(std::deque<T>& script, T fallback) {
    if (script.empty()) return fallback;
    const T value = script.front();
    script.pop_front();
    return value;
  }
};

class FakeLiveView : public rvf::IFujiLiveView {
public:
  bool openOk = true;
  bool opened = false;
  int closes = 0;  // of an open or half-open session
  FujiRead next = FujiRead::Ready;
  std::function<void()> onOpen;
  bool open(const rvf::FujiAccessPoint& ap, const FujiPoll& poll) override {
    TEST_ASSERT_EQUAL_STRING("ssid", ap.ssid.c_str());
    if (onOpen) onOpen();
    opened = true;
    return !poll() && openOk;
  }
  FujiRead pollFrame(uint8_t*, size_t, size_t& length) override {
    TEST_ASSERT_TRUE(opened);
    length = 3;
    return next;
  }
  void close() override {
    if (opened) ++closes;
    opened = false;
  }
  int shots = 0;
  rvf::FujiShot shotResult = rvf::FujiShot::None;
  void requestShot() override { ++shots; }
  rvf::FujiShot takeShotResult() override {
    const rvf::FujiShot result = shotResult;
    shotResult = rvf::FujiShot::None;
    return result;
  }
  const char* problem() const override { return "Wi-Fi join failed"; }
};

class FakeStore : public rvf::IFujiCameraStore {
public:
  std::string serial;
  bool saveOk = true;
  std::string loadSerial() override { return serial; }
  bool saveSerial(const std::string& value) override {
    if (saveOk) serial = value;
    return saveOk;
  }
  bool clear() override { serial.clear(); return true; }
};

class FakeHost : public rvf::ICameraHost {
public:
  rvf::AppRuntime* runtime = nullptr;
  std::string title;
  std::string detail;
  bool cancelNextPoll = false;
  int shutterFailures = 0;
  int shutterSuccesses = 0;
  int wakes = 0;
  int resets = 0;

  void showStatus(const char* line1, const char* line2, const char*, const char*, bool) override {
    title = line1;
    detail = line2;
    // DisplayUi::drawCenteredText clips portrait lines to 20 characters.
    TEST_ASSERT_TRUE(title.size() <= 20);
    TEST_ASSERT_TRUE(detail.size() <= 20);
  }
  void refreshUi() override {}
  bool pollInputDuringBlockingOperation() override {
    const bool cancel = cancelNextPoll;
    cancelNextPoll = false;
    return cancel;
  }
  int32_t pollPasskeyEntry(rvf::PasskeyPollAction, bool&) override { return -1; }
  void requestModelSelection(rvf::CameraModelId model) override {
    runtime->requestModelSelection(model);
  }
  void onShutterStarted() override {}
  void onShutterResult(bool success) override { success ? ++shutterSuccesses : ++shutterFailures; }
  void onManualWake() override { ++wakes; }
  void onPairingResetStarted() override { ++resets; }
  void releaseLiveViewLock() override { runtime->releaseLiveViewLock(); }
  size_t frameLength = 0;
  int frames = 0;
  rvf::PreviewRenderResult renderPreviewFrame(const uint8_t*, size_t length) override {
    ++frames;
    frameLength = length;
    return {};
  }
};

struct Fixture {
  std::vector<std::string> calls;
  FakeLink link;
  FakeStore store;
  FakeLiveView liveView;
  rvf::FujiDriver camera{link, liveView, store, [](const char*) {}};
  rvf::FakeAppPlatform platform{calls};
  rvf::AppRuntime runtime{camera, platform};
  FakeHost host;
  uint8_t buffer[4] = {0};
  UiOrientation orientation = UiOrientation::Portrait;

  void turn(UiOrientation to) {
    orientation = to;
    runtime.applyPreviewOrientation(to);
  }

  void boot(const char* storedSerial = "") {
    store.serial = storedSerial;
    host.runtime = &runtime;
    camera.begin(host);
    TEST_ASSERT_TRUE(camera.attachPreviewBuffer(buffer, sizeof(buffer),
                                                rvf::PreviewFrameBufferStorage::Psram));
    runtime.startCamera();
  }

  // Runs `count` loop passes with no input.
  void run(int count = 1) {
    for (int i = 0; i < count; ++i) {
      platform.nextButtons = ButtonEvents{};
      runtime.tick();
    }
  }

  void press(bool ButtonEvents::*button) {
    platform.nextButtons = ButtonEvents{};
    platform.nextButtons.*button = true;
    runtime.tick();
    platform.nextButtons = ButtonEvents{};
  }
  void confirmGuide() { press(&ButtonEvents::buttonADown); }
  void pressA() { press(&ButtonEvents::buttonADown); }

  UiScene scene() const {
    rvf::UiSnapshot snapshot;
    const rvf::CameraStatus status = camera.status();
    snapshot.cameraPhase = status.phase;
    snapshot.bleConnected = status.linkHealthy;
    snapshot.shutterReady = status.shutterReady;
    snapshot.previewRunning = status.previewRunning;
    snapshot.pairingGuideActive = runtime.pairingGuide().active();
    return rvf::UiCoordinator::selectScene(snapshot, orientation, false);
  }
  void expectScene(UiScene expected) const {
    TEST_ASSERT_EQUAL_INT(static_cast<int>(expected), static_cast<int>(scene()));
  }
};

// ---- Protocol ---------------------------------------------------------------

void testAdvertTellsSecureFromOldFirmware() {
  const uint8_t secure[] = {0xD8, 0x04, 0x01, '1', 'D', '7', 'B', '8'};
  rvf::FujiAdvert advert = rvf::parseFujiAdvert(secure, sizeof(secure));
  TEST_ASSERT_TRUE(advert.kind == rvf::FujiAdvertKind::Secure);
  TEST_ASSERT_EQUAL_STRING(kSerial, advert.serial.c_str());

  // Some adverts carry a trailing NUL.
  const uint8_t padded[] = {0xD8, 0x04, 0x01, '1', 'D', '7', 'B', '8', 0x00};
  TEST_ASSERT_EQUAL_STRING(kSerial, rvf::parseFujiAdvert(padded, sizeof(padded)).serial.c_str());

  const uint8_t basic[] = {0xD8, 0x04, 0x02, 1, 2, 3, 4};
  TEST_ASSERT_TRUE(rvf::parseFujiAdvert(basic, sizeof(basic)).kind == rvf::FujiAdvertKind::Basic);
}

void testAdvertRejectsOthersAndTruncatedData() {
  const uint8_t other[] = {0x4C, 0x00, 0x01, '1', 'D', '7', 'B', '8'};
  const uint8_t truncated[] = {0xD8, 0x04, 0x01, '1', 'D'};
  TEST_ASSERT_TRUE(rvf::parseFujiAdvert(other, sizeof(other)).kind == rvf::FujiAdvertKind::NotFuji);
  TEST_ASSERT_TRUE(rvf::parseFujiAdvert(truncated, sizeof(truncated)).kind ==
                   rvf::FujiAdvertKind::NotFuji);
  TEST_ASSERT_TRUE(rvf::parseFujiAdvert(nullptr, 0).kind == rvf::FujiAdvertKind::NotFuji);
}

void testStatusReplyEchoesTheCameraValue() {
  const uint8_t status[] = {0x07, 0x96, 0x00, 0x00};
  const uint8_t expected[] = {0x07, 0x96, 0x00, 0x20};
  rvf::FujiStatus reply{};
  TEST_ASSERT_TRUE(rvf::fujiStatusReply(status, sizeof(status), reply));
  TEST_ASSERT_EQUAL_UINT8_ARRAY(expected, reply.data(), sizeof(expected));
  TEST_ASSERT_FALSE(rvf::fujiStatusReply(status, 3, reply));
}

// Records shutter writes as "XXYY " and fails the write with index `failAt`
// and, if `failRest`, all later ones.
struct ShutterRecorder {
  std::string written;
  int failAt = -1;
  bool failRest = false;
  int count = 0;
  bool operator()(const uint8_t* data, size_t length) {
    TEST_ASSERT_EQUAL_UINT32(2, length);
    char text[8];
    std::snprintf(text, sizeof(text), "%02X%02X ", data[0], data[1]);
    written += text;
    const int index = count++;
    return !(index == failAt || (failRest && failAt >= 0 && index > failAt));
  }
};

void testShotFocusesPressesAndReleases() {
  ShutterRecorder recorder;
  std::vector<uint32_t> waits;
  bool owed = true;
  TEST_ASSERT_TRUE(rvf::fujiTakeShot(std::ref(recorder), [&](uint32_t ms) { waits.push_back(ms); }, owed));
  TEST_ASSERT_EQUAL_STRING("0100 0300 0100 0200 0100 0000 ", recorder.written.c_str());
  TEST_ASSERT_EQUAL_UINT32(2, waits.size());
  TEST_ASSERT_FALSE(owed);
}

void testFailedPressStillReleases() {
  ShutterRecorder recorder;
  recorder.failAt = 3;
  bool owed = true;
  TEST_ASSERT_FALSE(rvf::fujiTakeShot(std::ref(recorder), [](uint32_t) {}, owed));
  TEST_ASSERT_EQUAL_STRING("0100 0300 0100 0200 0100 0000 ", recorder.written.c_str());
  TEST_ASSERT_FALSE(owed);
}

void testLostReleaseIsOwed() {
  ShutterRecorder recorder;
  recorder.failAt = 4;
  recorder.failRest = true;
  bool owed = false;
  TEST_ASSERT_FALSE(rvf::fujiTakeShot(std::ref(recorder), [](uint32_t) {}, owed));
  TEST_ASSERT_TRUE(owed);
}

// ---- Driver -----------------------------------------------------------------

void testRegistryListsOnlyTheX100vi() {
  TEST_ASSERT_EQUAL_UINT32(1, rvf::cameraModelCount());
  TEST_ASSERT_EQUAL_STRING("X100VI", rvf::cameraModelAt(0).label);
  TEST_ASSERT_EQUAL_UINT8(rvf::kFujiModelX100vi, rvf::cameraModelAt(0).id);
  TEST_ASSERT_TRUE(std::strlen(rvf::cameraModelAt(0).setupHint) <= 20);
}

void testFirstBootWaitsInTheModelPicker() {
  Fixture f;
  f.boot();
  f.run(3);
  f.expectScene(UiScene::PairingGuide);
  TEST_ASSERT_TRUE(f.link.scannedFor.empty());
}

void testPairingSavesTheCameraAndBecomesReady() {
  Fixture f;
  f.boot();
  f.confirmGuide();
  f.run(2);
  f.expectScene(UiScene::RemoteReady);
  TEST_ASSERT_EQUAL_STRING("", f.link.scannedFor.front().c_str());
  TEST_ASSERT_TRUE(f.link.pairingAllowed.front());
  TEST_ASSERT_EQUAL_STRING(kSerial, f.store.serial.c_str());
}

void testCameraDroppingTheLinkWhilePairingIsRetriedBySerial() {
  Fixture f;
  f.link.connects = {FujiConnectResult::Failed};
  f.boot();
  f.confirmGuide();
  f.run(5);
  f.expectScene(UiScene::RemoteReady);
  TEST_ASSERT_EQUAL_UINT32(2, f.link.scannedFor.size());
  TEST_ASSERT_EQUAL_STRING(kSerial, f.link.scannedFor.back().c_str());
  // The keys from the first link must survive the retry.
  TEST_ASSERT_EQUAL_INT(1, f.link.forgets);
}

void testDropRightAfterPairingReconnectsByItself() {
  Fixture f;
  // Comparing the code takes long; that must not count as time connected.
  f.link.clock = &f.platform.now;
  f.link.connectMs = 40000;
  f.boot();
  f.confirmGuide();
  f.run(2);
  f.expectScene(UiScene::RemoteReady);
  f.link.linked = false;
  f.run(4);
  f.expectScene(UiScene::RemoteReady);
  TEST_ASSERT_FALSE(f.link.pairingAllowed.back());
}

void testPairingGivesUpWithAMessage() {
  Fixture f;
  f.link.scans.assign(30, FujiScanResult::NotFound);
  f.boot();
  f.confirmGuide();
  f.run(35);
  f.expectScene(UiScene::Error);
  TEST_ASSERT_EQUAL_STRING("Camera not found", f.host.title.c_str());
  f.pressA();
  f.run(2);
  f.expectScene(UiScene::RemoteReady);
}

void testOldFirmwareIsNamedOnlyWhenNothingElseIsFound() {
  Fixture f;
  f.link.scans.assign(30, FujiScanResult::OldFirmware);
  f.boot();
  f.confirmGuide();
  f.run(35);
  TEST_ASSERT_EQUAL_STRING("Camera FW too old", f.host.title.c_str());

  Fixture g;
  g.link.scans = {FujiScanResult::OldFirmware};
  g.boot();
  g.confirmGuide();
  g.run(3);
  g.expectScene(UiScene::RemoteReady);
}

void testUnsavedPairingIsNotReportedAsReady() {
  Fixture f;
  f.store.saveOk = false;
  f.boot();
  f.confirmGuide();
  f.run(2);
  f.expectScene(UiScene::Error);
  TEST_ASSERT_FALSE(f.link.linked);
}

void testRebootReconnectsWithoutPairing() {
  Fixture f;
  f.boot(kSerial);
  f.run(2);
  f.expectScene(UiScene::RemoteReady);
  TEST_ASSERT_EQUAL_STRING(kSerial, f.link.scannedFor.front().c_str());
  TEST_ASSERT_FALSE(f.link.pairingAllowed.front());
  TEST_ASSERT_EQUAL_INT(0, f.link.forgets);
}

void testRejectedBondAsksForRepairingAndKeepsTheRecord() {
  Fixture f;
  f.link.connects.assign(3, FujiConnectResult::BondRejected);
  f.boot(kSerial);
  f.run(8);
  f.expectScene(UiScene::Error);
  TEST_ASSERT_EQUAL_STRING("Pairing lost", f.host.title.c_str());
  TEST_ASSERT_EQUAL_STRING(kSerial, f.store.serial.c_str());
  TEST_ASSERT_EQUAL_INT(0, f.link.forgets);
}

void testLostCameraWaitsForButtonA() {
  Fixture f;
  f.boot(kSerial);
  f.run(3);
  f.link.linked = false;
  f.run(5);
  f.expectScene(UiScene::CameraSleep);
  TEST_ASSERT_EQUAL_UINT32(1, f.link.scannedFor.size());

  f.pressA();
  f.run(2);
  f.expectScene(UiScene::RemoteReady);
  TEST_ASSERT_EQUAL_INT(1, f.host.wakes);
  // Waking up must not take a picture.
  TEST_ASSERT_EQUAL_INT(0, f.link.shots);
}

void testAsleepPowersOffAfterThirtySeconds() {
  Fixture f;
  f.link.scans.assign(5, FujiScanResult::NotFound);
  f.boot(kSerial);
  f.run(6);
  f.expectScene(UiScene::CameraSleep);
  TEST_ASSERT_FALSE(f.camera.autoPowerOffDue());
  f.platform.now += 30000;
  f.camera.beginTick(f.platform.now);
  TEST_ASSERT_TRUE(f.camera.autoPowerOffDue());
}

void testTenPressesSendTenShots() {
  Fixture f;
  f.boot(kSerial);
  f.run(2);
  for (int i = 0; i < 10; ++i) {
    f.pressA();
    f.run();
  }
  TEST_ASSERT_EQUAL_INT(10, f.link.shots);
  TEST_ASSERT_EQUAL_INT(10, f.host.shutterSuccesses);
}

void testFailedShotIsReportedAndNotRepeated() {
  Fixture f;
  f.link.shotOk = false;
  f.boot(kSerial);
  f.run(2);
  f.pressA();
  f.run(5);
  TEST_ASSERT_EQUAL_INT(1, f.link.shots);
  TEST_ASSERT_EQUAL_INT(1, f.host.shutterFailures);
}

void testButtonAIsIgnoredWhileConnecting() {
  Fixture f;
  f.link.scans.assign(3, FujiScanResult::NotFound);
  f.boot(kSerial);
  f.pressA();
  f.pressA();
  TEST_ASSERT_EQUAL_INT(0, f.link.shots);
  TEST_ASSERT_EQUAL_INT(0, f.host.shutterFailures);
}

void testResetWhileSearchingReturnsToThePicker() {
  Fixture f;
  f.boot(kSerial);
  f.host.cancelNextPoll = true;
  f.run();
  f.expectScene(UiScene::PairingGuide);
  TEST_ASSERT_EQUAL_INT(1, f.host.resets);
  TEST_ASSERT_EQUAL_INT(1, f.link.forgets);
  TEST_ASSERT_EQUAL_STRING("", f.store.serial.c_str());
}

void testFailedResetIsReported() {
  Fixture f;
  f.link.forgetOk = false;
  f.boot(kSerial);
  f.run(2);
  f.press(&ButtonEvents::resetPairing);
  f.expectScene(UiScene::Error);
  TEST_ASSERT_EQUAL_STRING("Reset failed", f.host.title.c_str());
}

// ---- Live view --------------------------------------------------------------

void testApStateValues() {
  const uint8_t busy[] = {0x00, 0x80}, up[] = {0x01, 0x80}, starting[] = {0x02, 0x80};
  TEST_ASSERT_TRUE(rvf::parseFujiApState(busy, 2) == rvf::FujiApState::Busy);
  TEST_ASSERT_TRUE(rvf::parseFujiApState(up, 2) == rvf::FujiApState::Launched);
  TEST_ASSERT_TRUE(rvf::parseFujiApState(starting, 2) == rvf::FujiApState::Launching);
  TEST_ASSERT_TRUE(rvf::parseFujiApState(up, 0) == rvf::FujiApState::Unknown);
}

void put(std::vector<uint8_t>& out, uint32_t value, int bytes) {
  for (int i = 0; i < bytes; ++i) out.push_back(static_cast<uint8_t>(value >> (8 * i)));
}
uint32_t get(const uint8_t* p, int bytes) {
  uint32_t value = 0;
  for (int i = 0; i < bytes; ++i) value |= static_cast<uint32_t>(p[i]) << (8 * i);
  return value;
}

// Answers like the camera and records requests as "op(param)=value ".
class FakeCamera : public rvf::IFujiSocket {
public:
  std::string seen;
  std::vector<uint8_t> greeting;
  int refuseGreetings = 0;
  int accessPolls = 0;        // D212 answers "press OK" this many times
  bool refuseLiveView = false;
  bool refuseShot = false;
  uint32_t deviceError = 0;
  int busySets = 0;
  bool wrongTransaction = false;
  bool mute = false;  // takes requests without answering
  uint32_t captureId = 0;
  uint32_t terminated = 0;
  std::deque<uint8_t> out;

  bool write(const uint8_t* data, size_t length) override {
    if (length == 82) {
      greeting.assign(data, data + length);
      std::vector<uint8_t> reply;
      const bool refuse = refuseGreetings > 0;
      if (refuse) --refuseGreetings;
      put(reply, refuse ? 12 : 68, 4);
      put(reply, refuse ? 5 : 2, 4);
      reply.resize(refuse ? 12 : 68);
      send(reply);
      return true;
    }
    if (length == 8) {
      seen += "goodbye ";
      return true;
    }
    const uint32_t commandLength = get(data, 4);
    const uint16_t op = static_cast<uint16_t>(get(data + 6, 2));
    const uint32_t id = get(data + 8, 4);
    const uint32_t param = commandLength > 12 ? get(data + 12, 4) : 0;
    char text[48];
    std::snprintf(text, sizeof(text), "%04X(%X)", op, param);
    seen += text;
    uint16_t code = 0x2001;
    std::vector<uint8_t> value;
    if (op == 0x1016) {
      const uint8_t* container = data + commandLength;
      TEST_ASSERT_EQUAL_UINT32(length, commandLength + get(container, 4));
      const uint32_t sent = get(container + 12, static_cast<int>(get(container, 4) - 12));
      std::snprintf(text, sizeof(text), "=%X", sent);
      seen += text;
      if (busySets > 0) {
        --busySets;
        code = 0x2019;
      } else if (param == 0xDF01 && refuseLiveView) {
        code = 0x2002;
      }
    } else if (op == 0x1015 && param == 0xD212) {
      put(value, 2, 2);
      put(value, 0xD21B, 2);
      put(value, deviceError, 4);
      put(value, 0xDF00, 2);
      put(value, accessPolls-- > 0 ? 0 : 6, 4);
    } else if (op == 0x1015) {
      put(value, 0x2000C, 4);
    } else if (op == 0x9022) {
      value.assign(200000, 0xFF);  // far larger than any other answer
    } else if (op == 0x100E && refuseShot) {
      code = 0x2019;
    } else if (op == 0x101C) {
      captureId = id;
    } else if (op == 0x1018) {
      terminated = param;
    }
    seen += " ";
    if (mute) {
      unansweredId = id;
      return true;
    }
    if (!value.empty()) container(2, op, id, value);
    container(3, code, wrongTransaction ? id + 1 : id, {});
    return true;
  }
  int readAvailable(uint8_t* data, size_t length) override {
    if (out.empty()) return closed ? -1 : 0;
    const size_t count = std::min({length, out.size(), chunk});
    std::copy_n(out.begin(), count, data);
    out.erase(out.begin(), out.begin() + static_cast<std::ptrdiff_t>(count));
    return static_cast<int>(count);
  }
  uint32_t unansweredId = 0;
  void answerLast() { container(3, 0x2001, unansweredId, {}); }
  size_t chunk = 1000;  // most bytes handed out at once
  bool closed = false;
  void send(const std::vector<uint8_t>& bytes) { out.insert(out.end(), bytes.begin(), bytes.end()); }

private:
  void container(uint16_t type, uint16_t code, uint32_t id, const std::vector<uint8_t>& payload) {
    std::vector<uint8_t> packet;
    put(packet, static_cast<uint32_t>(12 + payload.size()), 4);
    put(packet, type, 2);
    put(packet, code, 2);
    put(packet, id, 4);
    packet.insert(packet.end(), payload.begin(), payload.end());
    send(packet);
  }
};

struct SessionFixture {
  FakeCamera camera;
  uint32_t now = 1000;
  bool cancel = false;
  rvf::FujiPtpSession session{camera, [this] { return now; },
                              [this](uint32_t ms) {
                                now += ms;
                                return !cancel;
                              },
                              [](const char*) {}};
};

void testGreetingMatchesTheKnownClients() {
  SessionFixture f;
  f.camera.refuseGreetings = 2;
  TEST_ASSERT_TRUE(f.session.greet("AB"));
  const uint8_t head[] = {0x52, 0, 0, 0, 1, 0, 0, 0, 0xF2, 0xE4, 0x53, 0x8F, 0xAD, 0xA5, 0x48, 0x5D,
                          0x87, 0xB2, 0x7F, 0x0B, 0xD3, 0xD5, 0xDE, 0xD0, 0, 0, 0, 0, 'A', 0, 'B', 0, 0, 0};
  TEST_ASSERT_EQUAL_UINT32(82, f.camera.greeting.size());
  TEST_ASSERT_EQUAL_UINT8_ARRAY(head, f.camera.greeting.data(), sizeof(head));

  f.camera.refuseGreetings = 100;
  TEST_ASSERT_FALSE(f.session.greet("AB"));
}

void testLiveViewStartsAndEndsCleanly() {
  SessionFixture f;
  f.camera.accessPolls = 2;
  TEST_ASSERT_TRUE(f.session.openSession());
  TEST_ASSERT_TRUE(f.session.waitForAccess());
  f.camera.seen.clear();
  TEST_ASSERT_TRUE(f.session.startLiveView());
  TEST_ASSERT_EQUAL_STRING(
      "1015(DF24) 1016(DF01)=16 1015(DF2A) 1016(DF2A)=2000C 101C(0) 1015(D212) ",
      f.camera.seen.c_str());
  f.camera.seen.clear();
  f.session.close();
  TEST_ASSERT_EQUAL_UINT32(f.camera.captureId, f.camera.terminated);
  TEST_ASSERT_EQUAL_STRING("1003(0) goodbye ",
                           f.camera.seen.substr(f.camera.seen.find(' ') + 1).c_str());
}

void testRefusedLiveViewIsReported() {
  SessionFixture f;
  f.camera.refuseLiveView = true;
  TEST_ASSERT_TRUE(f.session.openSession());
  TEST_ASSERT_FALSE(f.session.startLiveView());
}

void testBusySettingIsRetried() {
  SessionFixture f;
  f.camera.busySets = 3;
  TEST_ASSERT_TRUE(f.session.openSession());
  TEST_ASSERT_TRUE(f.session.startLiveView());
  TEST_ASSERT_EQUAL_INT(0, f.camera.busySets);
}

void testAnswerToAnotherRequestIsRejected() {
  SessionFixture f;
  f.camera.wrongTransaction = true;
  TEST_ASSERT_FALSE(f.session.openSession());
}

void testEventsAreAskedForWithoutWaiting() {
  SessionFixture f;
  TEST_ASSERT_TRUE(f.session.openSession());
  TEST_ASSERT_TRUE(f.session.startLiveView());
  f.camera.seen.clear();
  f.now += 2000;
  TEST_ASSERT_TRUE(f.session.service());
  TEST_ASSERT_EQUAL_STRING("", f.camera.seen.c_str());

  f.camera.mute = true;
  f.now += 1000;
  const uint32_t before = f.now;
  for (int i = 0; i < 50; ++i) TEST_ASSERT_TRUE(f.session.service());
  TEST_ASSERT_EQUAL_UINT32(before, f.now);
  TEST_ASSERT_EQUAL_STRING("1015(D212) ", f.camera.seen.c_str());  // once

  // Still unanswered when live view ends: the late answer is skipped.
  f.camera.mute = false;
  f.camera.answerLast();
  f.session.close();
  TEST_ASSERT_EQUAL_UINT32(f.camera.captureId, f.camera.terminated);
  TEST_ASSERT_EQUAL_UINT32(0, f.camera.out.size());
}

struct ShotFixture : SessionFixture {
  FakeCamera events;
  ShotFixture() {
    TEST_ASSERT_TRUE(session.openSession());
    TEST_ASSERT_TRUE(session.startLiveView());
    camera.seen.clear();
    session.requestShot();
    service();
  }
  void service() {
    for (int i = 0; i < 5; ++i) {
      session.readEvents(events);
      TEST_ASSERT_TRUE(session.service());
    }
  }
  void expect(rvf::FujiShot result) {
    TEST_ASSERT_TRUE(session.takeShotResult() == result);
    TEST_ASSERT_TRUE(session.takeShotResult() == rvf::FujiShot::None);
  }
};

void testShotCountsOnceThePictureIsAnnounced() {
  ShotFixture f;
  TEST_ASSERT_EQUAL_STRING("100E(0) ", f.camera.seen.c_str());
  f.expect(rvf::FujiShot::None);  // accepted is not taken
  // As captured from an X100VI.
  f.events.send({0x1C, 0, 0, 0, 4, 0, 4, 0xC0, 1, 0, 0, 0, 0x0A, 0, 0, 0, 0x0A, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0});
  f.service();
  f.expect(rvf::FujiShot::Taken);
}

// Until then the camera sends no more video.
void testPreviewOfThePictureIsFetched() {
  ShotFixture f;
  f.camera.seen.clear();
  f.events.send({0x1C, 0, 0, 0, 4, 0, 1, 0xC0, 1, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0});
  f.session.requestShot();
  f.service();
  TEST_ASSERT_EQUAL_STRING("9022(0) 100E(0) ", f.camera.seen.c_str());  // in this order
  f.now += 3000;
  f.service();
  TEST_ASSERT_EQUAL_STRING("9022(0) 100E(0) 1015(D212) ", f.camera.seen.c_str());
}

void testShotFailsOnCameraError() {
  ShotFixture f;
  f.camera.deviceError = 4;
  f.now += 500;
  f.service();
  f.expect(rvf::FujiShot::Failed);
}

void testShotFailsWithoutAnnouncement() {
  ShotFixture f;
  f.now += 14000;
  f.service();
  f.expect(rvf::FujiShot::None);
  f.now += 1000;
  f.service();
  f.expect(rvf::FujiShot::Failed);
}

void testRefusedShotFails() {
  ShotFixture f;
  f.now += 15000;
  f.service();
  f.session.takeShotResult();
  f.camera.refuseShot = true;
  f.session.requestShot();
  f.service();
  f.expect(rvf::FujiShot::Failed);
}

void testAnsweredEventsCountAsASignOfLife() {
  SessionFixture f;
  TEST_ASSERT_TRUE(f.session.openSession());
  TEST_ASSERT_TRUE(f.session.startLiveView());
  f.now += 3000;
  TEST_ASSERT_TRUE(f.session.service());
  TEST_ASSERT_NOT_EQUAL(f.now, f.session.lastAnswerMs());
  TEST_ASSERT_TRUE(f.session.service());
  TEST_ASSERT_EQUAL_UINT32(f.now, f.session.lastAnswerMs());
}

void testLostCameraIsOnlyWaitedForOnce() {
  SessionFixture f;
  TEST_ASSERT_TRUE(f.session.openSession());
  TEST_ASSERT_TRUE(f.session.startLiveView());
  f.camera.mute = true;
  f.camera.seen.clear();
  const uint32_t before = f.now;
  f.session.close();
  TEST_ASSERT_TRUE(f.now - before < 2100);
  TEST_ASSERT_TRUE(f.camera.seen.find("1018") == 0);
  TEST_ASSERT_TRUE(f.camera.seen.find("1003") == std::string::npos);
}

void testCancelledStartStillClosesTheSession() {
  SessionFixture f;
  TEST_ASSERT_TRUE(f.session.openSession());
  f.camera.mute = true;
  f.cancel = true;
  f.camera.seen.clear();
  TEST_ASSERT_FALSE(f.session.startLiveView());
  TEST_ASSERT_TRUE(f.camera.seen.find("101C") == std::string::npos);
  f.cancel = false;
  f.camera.mute = false;
  f.camera.seen.clear();
  f.session.close();
  TEST_ASSERT_EQUAL_STRING("1003(0) goodbye ", f.camera.seen.c_str());
}

void testFrameReaderAssemblesPartialData() {
  FakeCamera video;
  rvf::FujiPacketReader reader(rvf::kFujiFrameHeader);
  uint8_t buffer[8];
  size_t length = 0;
  auto packet = [](const std::vector<uint8_t>& body) {
    std::vector<uint8_t> bytes;
    put(bytes, static_cast<uint32_t>(18 + body.size()), 4);
    bytes.resize(18, 0x55);
    bytes.insert(bytes.end(), body.begin(), body.end());
    return bytes;
  };
  const std::vector<uint8_t> jpeg = {0xFF, 0xD8, 1, 2, 0xFF, 0xD9};
  auto poll = [&] { return rvf::fujiPollFrame(reader, video, buffer, sizeof(buffer), length); };

  video.send(packet({1, 2, 3}));  // not a JPEG: skipped
  TEST_ASSERT_TRUE(poll() == FujiRead::Waiting);

  // One byte per loop pass, then two frames at once in small chunks.
  const std::vector<uint8_t> bytes = packet(jpeg);
  for (size_t i = 0; i < bytes.size(); ++i) {
    TEST_ASSERT_TRUE(poll() == FujiRead::Waiting);
    video.send({bytes[i]});
  }
  TEST_ASSERT_TRUE(poll() == FujiRead::Ready);
  TEST_ASSERT_EQUAL_UINT32(jpeg.size(), length);
  TEST_ASSERT_EQUAL_UINT8_ARRAY(jpeg.data(), buffer, length);
  video.chunk = 5;
  video.send(bytes);
  video.send(bytes);
  TEST_ASSERT_TRUE(poll() == FujiRead::Ready);
  TEST_ASSERT_TRUE(poll() == FujiRead::Ready);

  video.closed = true;
  TEST_ASSERT_TRUE(poll() == FujiRead::Lost);
  reader.reset();
  video.send(packet(std::vector<uint8_t>(9, 0xFF)));  // larger than the buffer
  TEST_ASSERT_TRUE(poll() == FujiRead::Lost);
}

struct PreviewFixture : Fixture {
  PreviewFixture() {
    boot(kSerial);
    run(3);
    expectScene(UiScene::RemoteReady);
    turn(UiOrientation::Landscape);
  }
  void advance(uint32_t ms) { platform.now += ms; }
};

void testLandscapeStreamsAndShoots() {
  PreviewFixture f;
  f.run(5);
  f.expectScene(UiScene::LivePreview);
  const int frames = f.host.frames;
  f.run(10);
  TEST_ASSERT_EQUAL_INT(frames + 10, f.host.frames);
  TEST_ASSERT_EQUAL_UINT32(3, f.host.frameLength);

  f.pressA();
  f.pressA();  // ignored: the first shot is not finished
  TEST_ASSERT_EQUAL_INT(1, f.liveView.shots);
  TEST_ASSERT_EQUAL_INT(0, f.host.shutterSuccesses);
  f.liveView.shotResult = rvf::FujiShot::Taken;
  f.run(5);
  TEST_ASSERT_EQUAL_INT(1, f.host.shutterSuccesses);
  f.pressA();
  f.liveView.shotResult = rvf::FujiShot::Failed;
  f.run();
  TEST_ASSERT_EQUAL_INT(1, f.host.shutterFailures);
  TEST_ASSERT_EQUAL_INT(0, f.link.shots);  // no picture over Bluetooth now
  f.expectScene(UiScene::LivePreview);
  TEST_ASSERT_EQUAL_INT(1, f.link.apStarts);
  TEST_ASSERT_EQUAL_INT(0, f.liveView.closes);
}

void testPortraitClosesTheStreamAfterAMoment() {
  PreviewFixture f;
  f.run(5);
  for (int i = 0; i < 5; ++i) {
    f.turn(UiOrientation::Portrait);
    f.advance(1000);
    f.run();
    f.expectScene(UiScene::RemoteReady);
    f.pressA();
    f.liveView.shotResult = rvf::FujiShot::Taken;
    f.turn(UiOrientation::Landscape);
    f.run();
    f.expectScene(UiScene::LivePreview);
  }
  TEST_ASSERT_EQUAL_INT(5, f.host.shutterSuccesses);
  TEST_ASSERT_EQUAL_INT(0, f.link.shots);
  TEST_ASSERT_EQUAL_INT(1, f.link.apStarts);

  f.turn(UiOrientation::Portrait);
  f.pressA();
  f.advance(1500);
  f.run(3);
  TEST_ASSERT_EQUAL_INT(0, f.liveView.closes);  // waits for the shot
  f.liveView.shotResult = rvf::FujiShot::Taken;
  f.run(3);
  TEST_ASSERT_EQUAL_INT(6, f.host.shutterSuccesses);
  TEST_ASSERT_EQUAL_INT(1, f.liveView.closes);
  TEST_ASSERT_FALSE(f.camera.previewRunning());
  f.expectScene(UiScene::RemoteReady);
  f.pressA();
  TEST_ASSERT_EQUAL_INT(1, f.link.shots);  // Bluetooth again
  f.turn(UiOrientation::Landscape);
  f.run(4);
  f.expectScene(UiScene::LivePreview);
  TEST_ASSERT_EQUAL_INT(2, f.link.apStarts);
}

// The camera would confirm a Bluetooth shot before that, but not take it.
void testShutterWaitsForTheCameraToLeaveRemoteMode() {
  PreviewFixture f;
  f.run(5);
  for (const bool reported : {true, false}) {
    f.link.apOpen = true;
    f.turn(UiOrientation::Portrait);
    f.advance(1500);
    f.run(5);
    f.expectScene(UiScene::Connecting);
    const int shots = f.link.shots;
    f.pressA();
    TEST_ASSERT_EQUAL_INT(shots, f.link.shots);
    if (reported) {
      f.link.apOpen = false;
    } else {
      f.advance(10000);
    }
    f.run(2);
    f.expectScene(UiScene::RemoteReady);
    f.pressA();
    TEST_ASSERT_EQUAL_INT(shots + 1, f.link.shots);
    f.turn(UiOrientation::Landscape);
    f.run(4);
    f.expectScene(UiScene::LivePreview);
  }
}

void testLostStreamIsReopened() {
  PreviewFixture f;
  f.run(5);
  f.pressA();
  f.liveView.next = FujiRead::Lost;
  f.run();
  TEST_ASSERT_EQUAL_INT(1, f.liveView.closes);
  f.expectScene(UiScene::Connecting);
  f.liveView.next = FujiRead::Ready;
  f.run(3);
  TEST_ASSERT_EQUAL_INT(1, f.link.apStarts);  // not before the delay
  f.advance(1000);
  f.run(3);
  f.expectScene(UiScene::LivePreview);
  TEST_ASSERT_EQUAL_INT(2, f.link.apStarts);
  TEST_ASSERT_EQUAL_UINT32(1, f.link.scannedFor.size());  // same Bluetooth link
  TEST_ASSERT_EQUAL_INT(1, f.host.shutterFailures);
  TEST_ASSERT_EQUAL_INT(1, f.liveView.shots);  // not repeated
}

void testMissingFramesAreToleratedForAWhile() {
  PreviewFixture f;
  f.run(5);
  f.liveView.next = FujiRead::Waiting;
  f.advance(14000);
  f.run();
  f.expectScene(UiScene::LivePreview);
  f.advance(1500);
  f.run();
  f.expectScene(UiScene::Connecting);
}

void testBrokenBluetoothIsRestoredWithThePreview() {
  PreviewFixture f;
  f.run(5);
  f.link.byCamera = false;
  f.link.linked = false;
  f.run();
  TEST_ASSERT_EQUAL_INT(1, f.liveView.closes);
  f.expectScene(UiScene::Pairing);
  f.run(6);
  f.expectScene(UiScene::LivePreview);
  TEST_ASSERT_EQUAL_INT(2, f.link.apStarts);
}

void testBrokenLinkIsSearchedForLongerThanTheCameraStaysSilent() {
  PreviewFixture f;
  f.run(5);
  f.link.byCamera = false;
  f.link.linked = false;
  f.link.scans.assign(40, FujiScanResult::NotFound);  // about 80 s
  f.run(50);
  f.expectScene(UiScene::LivePreview);
}

void testCameraSwitchedOffDuringPreviewIsLeftAlone() {
  PreviewFixture f;
  f.run(5);
  f.link.linked = false;
  f.run(3);
  f.expectScene(UiScene::CameraSleep);
  TEST_ASSERT_EQUAL_INT(1, f.liveView.closes);
  TEST_ASSERT_EQUAL_UINT32(1, f.link.scannedFor.size());
  f.pressA();
  f.run(6);
  f.expectScene(UiScene::LivePreview);
}

void testCameraGoneWhileOpeningIsLeftAlone() {
  PreviewFixture f;
  f.link.dropOnApStart = true;
  f.link.apOk = false;
  f.run(5);
  f.expectScene(UiScene::CameraSleep);
  TEST_ASSERT_EQUAL_INT(1, f.link.apStarts);
}

void testShutdownClosesThePreview() {
  PreviewFixture f;
  f.run(5);
  f.camera.shutdown();
  TEST_ASSERT_EQUAL_INT(1, f.liveView.closes);
  TEST_ASSERT_FALSE(f.link.linked);
}

void testFailedPreviewReconnectsOnceThenSaysWhy() {
  PreviewFixture f;
  f.liveView.openOk = false;
  f.run(20);
  f.expectScene(UiScene::Error);
  TEST_ASSERT_EQUAL_STRING("Wi-Fi join failed", f.host.title.c_str());
  TEST_ASSERT_EQUAL_INT(2, f.link.apStarts);
  TEST_ASSERT_EQUAL_UINT32(2, f.link.scannedFor.size());  // second try on a new link
  TEST_ASSERT_EQUAL_INT(2, f.liveView.closes);

  f.liveView.openOk = true;
  f.pressA();
  f.run(3);
  f.expectScene(UiScene::LivePreview);
  TEST_ASSERT_EQUAL_INT(0, f.link.shots);
}

void testStreamWithoutFramesDoesNotLoop() {
  PreviewFixture f;
  f.liveView.next = FujiRead::Lost;
  for (int i = 0; i < 20; ++i) {
    f.run();
    f.advance(1000);
  }
  f.expectScene(UiScene::Error);
  TEST_ASSERT_EQUAL_INT(2, f.link.apStarts);
}

void testTurningUprightWhileOpeningEndsTheSession() {
  PreviewFixture f;
  f.liveView.onOpen = [&f] { f.turn(UiOrientation::Portrait); };
  f.run(2);
  f.advance(1500);
  f.run(3);
  f.expectScene(UiScene::RemoteReady);
  TEST_ASSERT_EQUAL_INT(1, f.liveView.closes);
}

void testResetWhileOpeningPreview() {
  Fixture f;
  f.boot(kSerial);
  f.run(2);
  f.liveView.onOpen = [&f] { f.host.cancelNextPoll = true; };
  f.turn(UiOrientation::Landscape);
  f.run(2);
  f.expectScene(UiScene::PairingGuide);
  TEST_ASSERT_EQUAL_STRING("", f.store.serial.c_str());
  TEST_ASSERT_EQUAL_INT(1, f.liveView.closes);
}

}  // namespace

int main() {
  UNITY_BEGIN();
  RUN_TEST(testAdvertTellsSecureFromOldFirmware);
  RUN_TEST(testAdvertRejectsOthersAndTruncatedData);
  RUN_TEST(testStatusReplyEchoesTheCameraValue);
  RUN_TEST(testShotFocusesPressesAndReleases);
  RUN_TEST(testFailedPressStillReleases);
  RUN_TEST(testLostReleaseIsOwed);
  RUN_TEST(testRegistryListsOnlyTheX100vi);
  RUN_TEST(testFirstBootWaitsInTheModelPicker);
  RUN_TEST(testPairingSavesTheCameraAndBecomesReady);
  RUN_TEST(testCameraDroppingTheLinkWhilePairingIsRetriedBySerial);
  RUN_TEST(testDropRightAfterPairingReconnectsByItself);
  RUN_TEST(testPairingGivesUpWithAMessage);
  RUN_TEST(testOldFirmwareIsNamedOnlyWhenNothingElseIsFound);
  RUN_TEST(testUnsavedPairingIsNotReportedAsReady);
  RUN_TEST(testRebootReconnectsWithoutPairing);
  RUN_TEST(testRejectedBondAsksForRepairingAndKeepsTheRecord);
  RUN_TEST(testLostCameraWaitsForButtonA);
  RUN_TEST(testAsleepPowersOffAfterThirtySeconds);
  RUN_TEST(testTenPressesSendTenShots);
  RUN_TEST(testFailedShotIsReportedAndNotRepeated);
  RUN_TEST(testButtonAIsIgnoredWhileConnecting);
  RUN_TEST(testResetWhileSearchingReturnsToThePicker);
  RUN_TEST(testFailedResetIsReported);
  RUN_TEST(testApStateValues);
  RUN_TEST(testGreetingMatchesTheKnownClients);
  RUN_TEST(testLiveViewStartsAndEndsCleanly);
  RUN_TEST(testRefusedLiveViewIsReported);
  RUN_TEST(testBusySettingIsRetried);
  RUN_TEST(testAnswerToAnotherRequestIsRejected);
  RUN_TEST(testLostCameraIsOnlyWaitedForOnce);
  RUN_TEST(testEventsAreAskedForWithoutWaiting);
  RUN_TEST(testAnsweredEventsCountAsASignOfLife);
  RUN_TEST(testShotCountsOnceThePictureIsAnnounced);
  RUN_TEST(testPreviewOfThePictureIsFetched);
  RUN_TEST(testShotFailsOnCameraError);
  RUN_TEST(testShotFailsWithoutAnnouncement);
  RUN_TEST(testRefusedShotFails);
  RUN_TEST(testCancelledStartStillClosesTheSession);
  RUN_TEST(testFrameReaderAssemblesPartialData);
  RUN_TEST(testLandscapeStreamsAndShoots);
  RUN_TEST(testPortraitClosesTheStreamAfterAMoment);
  RUN_TEST(testShutterWaitsForTheCameraToLeaveRemoteMode);
  RUN_TEST(testLostStreamIsReopened);
  RUN_TEST(testMissingFramesAreToleratedForAWhile);
  RUN_TEST(testBrokenBluetoothIsRestoredWithThePreview);
  RUN_TEST(testBrokenLinkIsSearchedForLongerThanTheCameraStaysSilent);
  RUN_TEST(testCameraSwitchedOffDuringPreviewIsLeftAlone);
  RUN_TEST(testCameraGoneWhileOpeningIsLeftAlone);
  RUN_TEST(testShutdownClosesThePreview);
  RUN_TEST(testFailedPreviewReconnectsOnceThenSaysWhy);
  RUN_TEST(testStreamWithoutFramesDoesNotLoop);
  RUN_TEST(testTurningUprightWhileOpeningEndsTheSession);
  RUN_TEST(testResetWhileOpeningPreview);
  return UNITY_END();
}
