#include "../firmware/fa401_touchpad/fa401_power.h"
#include <cassert>
#include <cstdio>

int main() {
  fa401_power::UsbSession usb;
  assert(!usb.update(0, false, false));
  assert(!usb.update(5000, false, true));          // charger only
  assert(usb.update(6000, true, true));            // PC, no open terminal
  assert(usb.update(906000, false, true));         // host suspend with VBUS
  assert(usb.update(906999, false, false));        // connector bounce
  assert(!usb.update(907000, false, false));
  assert(!usb.update(908000, false, true));        // back to charger
  assert(usb.update(0xffffff00u, true, false));    // direct USB, no comparator
  assert(usb.update(0x10, false, false));
  assert(!usb.update(0x300, false, false));

  using fa401_power::deepSleepDue;
  assert(!deepSleepDue(true, 899999, 0, 900000, 600000));
  assert(deepSleepDue(true, 900000, 0, 900000, 600000));
  assert(!deepSleepDue(false, 600000, 599999, 900000, 600000));
  assert(!deepSleepDue(false, 1, 610000, 900000, 600000));
  assert(deepSleepDue(false, 600000, 600000, 900000, 600000));
  std::puts("USB data, suspend, charger, unplug, rollover and idle thresholds passed");
}
