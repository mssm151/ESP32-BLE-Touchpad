#pragma once
#include <stdint.h>

namespace fa401_power {
// A suspended USB host can stop sending SOFs while the carrier still sees
// VBUS. A charger alone never starts a data session. Allow for a short gap in
// the two signals while the connector settles, including at millis() wrap.
struct UsbSession {
  bool guarded = false;
  uint32_t lastPresent = 0;

  bool update(uint32_t now, bool host, bool vbus) {
    if (host) guarded = true;
    if (host || vbus) lastPresent = now;
    else if (now - lastPresent >= 1000u) guarded = false;
    return guarded;
  }
};

inline bool deepSleepDue(bool connected, uint32_t idleMs, uint32_t disconnectedMs,
                         uint32_t connectedLimitMs, uint32_t disconnectedLimitMs) {
  if (connected) return idleMs >= connectedLimitMs;
  return idleMs >= disconnectedLimitMs && disconnectedMs >= disconnectedLimitMs;
}
}  // namespace fa401_power
