#pragma once

#include <stdint.h>

// Bench input to measure downstream BLE/Windows delivery. The outbound path
// uses the unscaled X/Y differences between 11 consecutive single-finger
// report-04 coordinates in evidence/bench-2026-12-04.txt (source capture
// fa401-touch-20261204-185002.txt), 18:50:24.103 through 18:50:25.330 +08:00.
// The reverse leg negates those differences in reverse order. The benchmark
// clock is selected independently of current panel interrupts.
class Fa401MotionReplay {
public:
  struct Stats {
    uint32_t emitted = 0; // Payloads returned, irrespective of BLE acceptance.
    uint32_t skipped = 0; // Scheduled slots missed while the caller was busy.
    int32_t netX = 0, netY = 0; // Diagnostic sum before OS pointer acceleration.
  };

  bool start(uint32_t nowUs, unsigned rate = 200) {
    if (running || (rate != 200 && rate != 240)) return false;
    rateHz = rate;
    startUs = nowUs;
    nextSlot = 0;
    counters = {};
    running = true;
    return true;
  }

  bool active() const { return running; }
  void stop() { running = false; }
  const Stats &stats() const { return counters; }

  // Call regularly from the main loop, including when the BLE link is busy.
  // At most one current slot is emitted; stale inputs are never sent in a burst.
  bool next(uint32_t nowUs, uint8_t (&payload)[5]) {
    if (!running) return false;
    const uint32_t slots = rateHz * 10;
    const uint32_t slot = uint64_t(uint32_t(nowUs - startUs)) * rateHz / 1000000u;
    if (slot >= slots) {
      counters.skipped += slots - nextSlot;
      stop();
      return false;
    }
    if (slot < nextSlot) return false;
    counters.skipped += slot - nextSlot;
    nextSlot = slot + 1;

    static constexpr int8_t path[][2] = {
      {3, 0}, {4, 4}, {7, 12}, {4, 11}, {-1, 14}, {-7, 13}, {-13, 7},
      {-15, -5}, {-10, -15}, {2, -11}
    };
    constexpr unsigned outbound = sizeof(path) / sizeof(path[0]);
    static_assert(2000 % (2 * outbound) == 0 && 2400 % (2 * outbound) == 0, "complete the return path");
    const unsigned phase = slot % (2 * outbound);
    const bool returning = phase >= outbound;
    const auto &delta = path[returning ? 2 * outbound - 1 - phase : phase];
    const int dx = returning ? -delta[0] : delta[0];
    const int dy = returning ? -delta[1] : delta[1];
    payload[0] = 0;
    payload[1] = uint8_t(dx);
    payload[2] = uint8_t(dy);
    payload[3] = payload[4] = 0;
    ++counters.emitted;
    counters.netX += dx;
    counters.netY += dy;
    return true;
  }

private:
  bool running = false;
  uint32_t startUs = 0, nextSlot = 0;
  unsigned rateHz = 200;
  Stats counters;
};
