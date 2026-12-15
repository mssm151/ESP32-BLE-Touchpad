#pragma once

#include <esp_cpu.h>
#include <esp_rom_sys.h>
#include <soc/gpio_reg.h>
#include <soc/soc.h>

namespace fa401_fast {
constexpr uint32_t scl = 1u << 4;
constexpr uint32_t sda = 1u << 5;

// The caller releases I2C0 and leaves both pads in digital input mode.
// Keep both output latches at zero. Enabling output sinks the line; disabling
// output leaves the pad high impedance with the physical input still active.
inline void sink(uint32_t mask) { REG_WRITE(GPIO_ENABLE_W1TS_REG, mask); }
inline void release(uint32_t mask) { REG_WRITE(GPIO_ENABLE_W1TC_REG, mask); }
inline uint32_t pins() { return REG_READ(GPIO_IN_REG); }
inline uint32_t now() { return esp_cpu_get_cycle_count(); }

inline void hold(uint32_t cycles) {
  const uint32_t start = now();
  while (uint32_t(now() - start) < cycles) {}
}

inline bool waitLevel(uint32_t mask, uint32_t value, uint32_t deadline) {
  while ((pins() & mask) != value) {
    if (int32_t(now() - deadline) >= 0) return false;
  }
  return true;
}

struct Timing {
  unsigned clocks = 0, maxRiseClock = 0, bytesRead = 0;
  unsigned declaredLength = 0;  // Available once the two length bytes arrive.
  uint32_t maxRiseCycles = 0, maxRiseUs = 0;
};

struct Clock {
  uint32_t low, high, deadline;
  Timing *timing;

  // SCL enters and leaves each bit low. Sample near the end of the physical
  // high phase, so the target can stretch SCL and slow SDA edges can settle.
  const char *clockBit(uint32_t &sample) const {
    hold(low);
    const uint32_t riseStart = timing ? now() : 0;
    release(scl);
    const bool rose = waitLevel(scl, scl, deadline);
    if (timing) {
      const uint32_t elapsed = now() - riseStart;
      ++timing->clocks;
      if (elapsed > timing->maxRiseCycles) {
        timing->maxRiseCycles = elapsed;
        timing->maxRiseClock = timing->clocks;
      }
    }
    if (!rose) return "fast-SCL-rise";
    hold(high);
    const uint32_t levels = pins();
    sink(scl);
    if (!(levels & scl)) return "fast-SCL-high";
    sample = !!(levels & sda);
    if (!waitLevel(scl, 0, deadline)) return "fast-SCL-low";
    if (int32_t(now() - deadline) >= 0) return "fast-frame-timeout";
    return nullptr;
  }

  const char *address() const {
    sink(sda);
    hold(high);
    if ((pins() & (sda | scl)) != scl) return "fast-START";
    sink(scl);
    if (!waitLevel(scl, 0, deadline)) return "fast-START-clock";
    uint32_t sample = 0;
    for (uint8_t mask = 0x80; mask; mask >>= 1) {
      const bool one = (0x2b & mask) != 0;  // 7-bit address 0x15, read
      if (one) {
        release(sda);
        if (!waitLevel(sda, sda, deadline)) return "fast-address-SDA-rise";
      } else {
        sink(sda);
      }
      if (const char *fault = clockBit(sample)) return fault;
      if (sample != one) return "fast-address-bit";
    }
    release(sda);
    if (const char *fault = clockBit(sample)) return fault;
    return sample ? "fast-address-NACK" : nullptr;
  }

  const char *receive(uint8_t *out, unsigned capacity, bool useHeader,
                      unsigned &declared, unsigned *completed) const {
    unsigned target = useHeader ? 2 : capacity;
    uint32_t sample = 0;
    for (unsigned i = 0; i < target; ++i) {
      uint8_t byte = 0;
      release(sda);
      for (unsigned b = 0; b < 8; ++b) {
        if (const char *fault = clockBit(sample)) return fault;
        byte = uint8_t((byte << 1) | sample);
      }
      bool badLength = false;
      if (useHeader && i == 1) {
        declared = out[0] | (unsigned(byte) << 8);
        if (timing) timing->declaredLength = declared;
        badLength = declared == 1 || declared > capacity;
        if (declared >= 2 && !badLength) target = declared;
        // A reset response (00 00) or invalid length ends here with NACK.
      }
      const bool last = i + 1 == target;
      if (!last) sink(sda);  // ACK; terminal NACK already has SDA released.
      if (const char *fault = clockBit(sample)) return fault;
      if (sample != last) return "fast-master-ACK";
      out[i] = byte;
      if (completed) *completed = i + 1;
      if (timing) timing->bytesRead = i + 1;
      if (badLength) return "fast-report-length";
    }
    return nullptr;
  }
};

inline const char *transfer(uint8_t *out, unsigned capacity, bool useHeader, unsigned &declared,
                            unsigned lowUs, unsigned highUs, unsigned addressUs,
                            unsigned stopWaitUs, unsigned *completed, Timing *timing) {
  declared = 0;
  if (timing) *timing = {};
  if (completed) *completed = 0;
  if (!out || capacity < 2 || capacity > 65535 || lowUs < 1 || lowUs > 32 ||
      highUs < 1 || highUs > 32 || addressUs > 250 || !stopWaitUs || stopWaitUs > 25000)
    return "fast-parameters";
  if ((pins() & (scl | sda)) != (scl | sda)) return "fast-idle";
  const uint32_t mhz = esp_rom_get_cpu_ticks_per_us();
  Clock clock{lowUs * mhz, highUs * mhz, now() + 50000u * mhz, timing};
  Clock addrClock = clock;
  if (addressUs) addrClock.low = addrClock.high = addressUs * mhz;
  REG_WRITE(GPIO_OUT_W1TC_REG, scl | sda);
  hold(clock.high);
  const char *fault = nullptr;
  if ((pins() & (scl | sda)) != (scl | sda)) {
    fault = "fast-idle";
  } else {
    fault = addrClock.address();
    if (!fault) fault = clock.receive(out, capacity, useHeader, declared, completed);
    const uint32_t stopDeadline = now() + stopWaitUs * mhz;
    sink(scl);
    const char *stopFault = nullptr;
    if (!waitLevel(scl, 0, stopDeadline)) stopFault = "fast-STOP-SCL-low";
    if (!stopFault) {
      sink(sda);
      hold(clock.low);
      release(scl);
      if (!waitLevel(scl | sda, scl, stopDeadline)) stopFault = "fast-STOP-SCL-high";
    }
    if (!stopFault) {
      hold(clock.high);
      release(sda);
      if (!waitLevel(scl | sda, scl | sda, stopDeadline)) stopFault = "fast-STOP-release";
    }
    if (!fault) fault = stopFault;
  }
  release(scl | sda);
  REG_WRITE(GPIO_OUT_W1TS_REG, scl | sda);  // Restore released output latches.
  if (timing) timing->maxRiseUs = (timing->maxRiseCycles + mhz - 1) / mhz;
  return fault;
}

// For descriptor calibration set register 0x0002 first, then read raw bytes.
inline const char *read52(uint8_t *out, unsigned lowUs, unsigned highUs,
                          unsigned *completed = nullptr) {
  unsigned unused;
  return transfer(out, 52, false, unused, lowUs, highUs, 0, 2500, completed, nullptr);
}

// Read the little-endian length and payload under a single address phase.
// A valid 00 00 reset reply clocks just the header and reports length zero.
inline const char *readReport(uint8_t *out, unsigned capacity, unsigned &length,
                              unsigned lowUs, unsigned highUs, unsigned addressUs = 16,
                              unsigned stopWaitUs = 4000, Timing *timing = nullptr) {
  unsigned declared;
  const char *fault = transfer(out, capacity, true, declared, lowUs, highUs,
                               addressUs, stopWaitUs, nullptr, timing);
  length = fault ? 0 : declared;
  return fault;
}
}  // namespace fa401_fast
