#pragma once

#include <cstdint>

uint8_t normalizedPeerAddressType(uint8_t type);
bool attErrorMeansInsufficientAuth(int rc);
bool explicitBondSecurityFailure(int rc);

enum class CameraBindingState : uint8_t {
  Unpaired = 0,
  Pairing = 1,
  Locked = 2,
  BondInvalid = 3,
};

enum class PairingRequestDecision : uint8_t {
  Allow = 0,
  RejectAndInvalidate = 1,
};

PairingRequestDecision pairingRequestDecision(CameraBindingState state);
bool bindingStateAllowsCandidate(CameraBindingState state,
                                 const char* storedIdentity,
                                 const char* candidateIdentity);
uint8_t bleClientConnectRetries(bool peerBonded);
uint32_t bleRetryDelayMs(bool firstPairing,
                         uint32_t normalDelayMs,
                         uint32_t firstPairingDelayMs);

class PairingRecoveryPolicy {
public:
  bool onBondedSecurityFailure(int rc);
  bool onInsufficientAuthRead(int rc);
  void onPairingSuccess();
  void onAuthenticatedRead();
  void reset();

private:
  uint8_t _securityFailures = 0;
  uint8_t _rejectedReads = 0;
};

class PasskeyDigitCollector {
public:
  int32_t feed(char c);
  void reset();

private:
  int32_t _value = 0;
  uint8_t _count = 0;
};

enum class PasskeyEntryStatus : uint8_t {
  Idle,
  Editing,
  Complete,
  TimedOut,
};

class PasskeyButtonEntry {
public:
  void start(uint32_t nowMs, uint32_t timeoutMs);
  void reset();
  void shortPress();
  PasskeyEntryStatus confirmDigit();
  PasskeyEntryStatus submit();
  bool typeDigit(uint8_t digit);
  bool eraseDigit();
  PasskeyEntryStatus submitTyped();
  PasskeyEntryStatus status(uint32_t nowMs) const;
  // Time left in the entry window; 0 when inactive, complete or expired.
  uint32_t remainingMs(uint32_t nowMs) const;
  int32_t code() const;
  uint8_t activeIndex() const { return _index; }
  const uint8_t* digits() const { return _digits; }

private:
  uint8_t _digits[6] = {0, 0, 0, 0, 0, 0};
  uint8_t _index = 0;
  uint32_t _startedAtMs = 0;
  uint32_t _timeoutMs = 0;
  bool _active = false;
  bool _submitted = false;
};
