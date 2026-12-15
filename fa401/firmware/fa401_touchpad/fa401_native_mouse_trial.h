#pragma once

#include <stddef.h>
#include <stdint.h>

// FA401's input report 01 has two buttons and three signed 8-bit relative
// axes (X/Y/Wheel), each in [-127, 127]. The BLE report adds a Pan byte.
inline bool fa401NativeMousePayload(const uint8_t *frame, size_t length, uint8_t (&ble)[5]) {
  if (!frame || length != 7 || frame[0] != 7 || frame[1] != 0 || frame[2] != 1)
    return false;
  if (frame[4] == 0x80 || frame[5] == 0x80 || frame[6] == 0x80) return false;
  ble[0] = frame[3] & 3;
  ble[1] = frame[4];
  ble[2] = frame[5];
  ble[3] = frame[6];
  ble[4] = 0;
  return true;
}
