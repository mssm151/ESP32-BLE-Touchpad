#pragma once
// Release configuration for the 4 MB FA401-C SuperMini carrier.
#define FA401_BLE_MOUSE
#define FA401_IRQ_BENCH
// USB-OTG builds (USBMode=default) also expose a native Precision Touchpad.
// Hardware CDC builds keep the old Bluetooth-only behavior.
#if defined(ARDUINO_USB_MODE) && (ARDUINO_USB_MODE == 0)
#define FA401_USB_PTP
#endif
// PTP-only build: do not force the panel into 7-byte mouse mode at boot.
// #define FA401_FAST_NATIVE_DEFAULT
#define FA401_C_BATTERY
