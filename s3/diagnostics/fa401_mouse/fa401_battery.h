#pragma once
#include <stdint.h>

// Display curve from the SuperMini/TM2334 firmware, s3/src/device.cpp.
inline int fa401BatteryPercent(int mv) {
  static constexpr int voltage[] = {3300, 3550, 3700, 3800, 4000, 4248};
  static constexpr int percent[] = {0, 5, 20, 50, 80, 100};
  if (mv < 2850 || mv > 4350) return -1;
  if (mv <= voltage[0]) return 0;
  for (unsigned i = 1; i < sizeof(voltage)/sizeof(voltage[0]); ++i) {
    if (mv <= voltage[i])
      return percent[i-1] + (mv-voltage[i-1]) * (percent[i]-percent[i-1]) /
                            (voltage[i]-voltage[i-1]);
  }
  return 100;
}
