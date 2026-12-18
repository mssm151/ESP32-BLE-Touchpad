#pragma once

#include <Arduino.h>
#include <esp_sleep.h>
#include <esp_system.h>
#include <BLEDevice.h>
#ifndef FA401_DISTINCT_HID_REPORTS
#error "Build with fa401/build.ps1 to register each HOGP Report characteristic separately"
#endif
#include <BLEHIDDevice.h>
#include <BLESecurity.h>
#include <algorithm>
#include <atomic>
#ifdef CONFIG_PM_ENABLE
#include <esp_pm.h>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#endif
#include <Preferences.h>
#include <host/ble_hs.h>
#include <host/ble_gap.h>
#include <host/ble_l2cap.h>
#include <host/ble_hs.h>
#include <nimble/ble.h>
#include "fa401_gestures.h"
#include "fa401_precision.h"
#include "fa401_swipe.h"
#include "fa401_report_map.h"
#include <services/gatt/ble_svc_gatt.h>
#ifdef FA401_C_BATTERY
#include "fa401_ble_ota.h"
#endif
#ifdef FA401_C_BATTERY
#include "fa401_battery.h"
// Measured on FA401-C-2L-EDGE: real VBAT = 4150 mV, ADC GPIO1 = 1262 mV
// (uncalibrated 4040 mV -> scale factor 4150 / 4040 = 1.027 -> 1027 permille).
#ifndef TOUCHPAD_BATTERY_CAL_PERMILLE
#define TOUCHPAD_BATTERY_CAL_PERMILLE 1027
#endif
#endif
#ifdef FA401_IRQ_BENCH
#include "fa401_ble_link_diag.h"
#endif

// Arduino-ESP32 3.3.12 uses NimBLE on the S3. The original S3 firmware
// uses Bluedroid on IDF 4.4 and has different pairing callbacks.
class Fa401BleMouse : public BLEServerCallbacks, public BLESecurityCallbacks,
                      public BLECharacteristicCallbacks {
public:
#ifdef FA401_C_BATTERY
  void printOtaCredentials() const { ota.printWiredCredentials(); }
  void armOtaTrial() { ota.armTrialBoot(); }
  bool otaBusy() const { return ota.isBusy(); }
#endif
  // Read queuedNotifications from the Arduino loop. It counts reports
  // accepted by NimBLE, including split moves and button changes.
  uint32_t queuedNotifications() const { return queued.load(); }
  uint32_t connectionIntervalUs() const { return unsigned(intervalUnits.load()) * 1250u; }
  bool isConnected() const { return connection.load() != BLE_HS_CONN_HANDLE_NONE; }
  // BLEDevice::startAdvertising() silently fails if the controller cannot
  // start advertising (for example right after an EXT0 wake). Retry while
  // disconnected so the device cannot get stranded until the next reset.
  void ensureAdvertising() {
    if (isConnected() || ble_gap_adv_active()) return;
    const uint32_t now = millis();
    if (lastAdvertisingCheck && now - lastAdvertisingCheck < 2000u) return;
    lastAdvertisingCheck = now;
    const bool started = BLEDevice::getAdvertising()->start();
    if (!started || ++advertisingRetries > 1) {
      Serial.printf("BLE advertising retry=%lu started=%u\n",
                    (unsigned long)advertisingRetries, unsigned(started));
    }
  }
  bool prepareSleep() {
    // An ordinary disconnect starts advertising again. Do not offer Windows
    // a new connection while entering deep sleep.
    BLEDevice::getServer()->advertiseOnDisconnect(false);
    BLEDevice::getAdvertising()->stop();
    const uint16_t conn = connection.load();
    if (conn != BLE_HS_CONN_HANDLE_NONE) {
      ble_gap_terminate(conn, BLE_ERR_REM_USER_CONN_TERM);
      // With latency 65 the next connection event may be ~495 ms away.
      const uint32_t start = millis();
      while (isConnected() && millis() - start < 1200u) delay(5);
    }
    return !isConnected();
  }
  void cancelSleep() {
    BLEDevice::getServer()->advertiseOnDisconnect(true);
    if (!isConnected()) BLEDevice::startAdvertising();
  }
#ifdef FA401_IRQ_BENCH
  void phyCommand(int command) {
    if (command == 'z') {
      Serial.printf("ble-hid: input_value_handle=0x%04X\n", input ? input->getHandle() : 0u);
      linkDiag.read(connection.load());
    }
    else linkDiag.request(connection.load(), unsigned(command-'0'));
  }
#ifdef FA401_BLE_HCI_CREDITS
  void reportCredits() const { fa401_credits::report(connection.load()); }
#endif
#endif

  void begin() {
    // Deep sleep resumes the same image and the same report map. A full Service
    // Changed indication on every wake would invalidate the host's GATT cache
    // and can prevent Windows from reattaching the HID collection. Cold boots
    // and OTA restarts retain the existing rediscovery behavior.
    bootWake = esp_sleep_get_wakeup_cause();
    announcedMap.store(esp_reset_reason() == ESP_RST_DEEPSLEEP);
#ifdef FA401_C_BATTERY
    // E: leave the controller uninitialized after the OTA reset. Only the
    // pending slot takes this path. The rollback timer continues to run.
    if (ota.isTrialBoot()) {
      trialQuietMs = 10000u;
      delay(trialQuietMs);
    }
#endif
    BLEDevice::init("FA401 Touchpad");
    // +12 dB transmit power relative to the earlier -9 dBm setting.
    BLEDevice::setPower(ESP_PWR_LVL_P3, ESP_BLE_PWR_TYPE_DEFAULT);
    BLEDevice::setPower(ESP_PWR_LVL_P3, ESP_BLE_PWR_TYPE_ADV);
    BLESecurity security;
    security.setAuthenticationMode(true, false, true);
    BLEDevice::setSecurityCallbacks(this);
    BLEServer *server = BLEDevice::createServer();
    server->setCallbacks(this);
    server->advertiseOnDisconnect(true);
    hid = new BLEHIDDevice(server);
    hid->manufacturer()->setValue("DIY");
    // Bump the product ID whenever the report layout changes: Windows caches
    // the HID report map per device instance, and a stale map makes it parse
    // the new report with the old byte layout.
    hid->pnp(0x01, 0xFFFF, 0x0104, 0x0001);
    hid->hidInfo(0x00, 0x02);
    hid->reportMap(fa401_ptp::descriptor, sizeof(fa401_ptp::descriptor));
    // Exact USB-PTP-equivalent BLE HOGP layout: Input 5 (49B, 5 contacts),
    // Feature 7 (Caps 2B), Feature 8 (PTPHQA 256B), Feature 4 (Input Mode 1B),
    // Feature 6 (Function Switch 1B).
    input = nullptr;
    keys = nullptr;
    debugTouch = nullptr;
    captureLease = nullptr;
    touch = hid->inputReport(5);
    touch->setCallbacks(this);
    uint8_t idle[fa401_ptp::blePtpReportSize]{};
    touch->setValue(idle, sizeof(idle));
    const uint8_t capsVal[2] = {5, 0};  // Contact Count Max = 5, Pad Type = 0 (ClickPad)
    caps = hid->featureReport(7);
    caps->setValue(capsVal, sizeof(capsVal));
    caps->setCallbacks(this);
    uint8_t initialMode = input ? 0 : 3;
    mode = hid->featureReport(4);
    mode->setValue(&initialMode, 1);
    mode->setCallbacks(this);
    selective = hid->featureReport(6);
    selective->setCallbacks(this);
    uint8_t both = 3;
    selective->setValue(&both, 1);
    // PTPHQA certification blob from imbushuo/mac-precision-touchpad (Hid.h).
    // Windows validates this during PTP enumeration; an all-zero blob may be
    // treated as "no certification" and the touchpad is ignored.
    static uint8_t ptpHqa[256] = {
      0xfc,0x28,0xfe,0x84,0x40,0xcb,0x9a,0x87,0x0d,0xbe,0x57,0x3c,0xb6,0x70,0x09,0x88,
      0x07,0x97,0x2d,0x2b,0xe3,0x38,0x34,0xb6,0x6c,0xed,0xb0,0xf7,0xe5,0x9c,0xf6,0xc2,
      0x2e,0x84,0x1b,0xe8,0xb4,0x51,0x78,0x43,0x1f,0x28,0x4b,0x7c,0x2d,0x53,0xaf,0xfc,
      0x47,0x70,0x1b,0x59,0x6f,0x74,0x43,0xc4,0xf3,0x47,0x18,0x53,0x1a,0xa2,0xa1,0x71,
      0xc7,0x95,0x0e,0x31,0x55,0x21,0xd3,0xb5,0x1e,0xe9,0x0c,0xba,0xec,0xb8,0x89,0x19,
      0x3e,0xb3,0xaf,0x75,0x81,0x9d,0x53,0xb9,0x41,0x57,0xf4,0x6d,0x39,0x25,0x29,0x7c,
      0x87,0xd9,0xb4,0x98,0x45,0x7d,0xa7,0x26,0x9c,0x65,0x3b,0x85,0x68,0x89,0xd7,0x3b,
      0xbd,0xff,0x14,0x67,0xf2,0x2b,0xf0,0x2a,0x41,0x54,0xf0,0xfd,0x2c,0x66,0x7c,0xf8,
      0xc0,0x8f,0x33,0x13,0x03,0xf1,0xd3,0xc1,0x0b,0x89,0xd9,0x1b,0x62,0xcd,0x51,0xb7,
      0x80,0xb8,0xaf,0x3a,0x10,0xc1,0x8a,0x5b,0xe8,0x8a,0x56,0xf0,0x8c,0xaa,0xfa,0x35,
      0xe9,0x42,0xc4,0xd8,0x55,0xc3,0x38,0xcc,0x2b,0x53,0x5c,0x69,0x52,0xd5,0xc8,0x73,
      0x02,0x38,0x7c,0x73,0xb6,0x41,0xe7,0xff,0x05,0xd8,0x2b,0x79,0x9a,0xe2,0x34,0x60,
      0x8f,0xa3,0x32,0x1f,0x09,0x78,0x62,0xbc,0x80,0xe3,0x0f,0xbd,0x65,0x20,0x08,0x13,
      0xc1,0xe2,0xee,0x53,0x2d,0x86,0x7e,0xa7,0x5a,0xc5,0xd3,0x7d,0x98,0xbe,0x31,0x48,
      0x1f,0xfb,0xda,0xaf,0xa2,0xa8,0x6a,0x89,0xd6,0xbf,0xf2,0xd3,0x32,0x2a,0x9a,0xe4,
      0xcf,0x17,0xb7,0xb8,0xf4,0xe1,0x33,0x08,0x24,0x8b,0xc4,0x43,0xa5,0xe5,0x24,0xc2
    };
    cert = hid->featureReport(8);
    cert->setValue(ptpHqa, sizeof(ptpHqa));
    cert->setCallbacks(this);
    if (settings.begin("fa401-input",false)) {
      uint8_t saved=settings.getUChar("gain",100);
      if (validGain(saved)) pointerGain.store(saved);
    }
    publishGain();
#ifdef FA401_C_BATTERY
    pinMode(6, INPUT);  // USB_OK from the carrier comparator.
    // Warm up ADC1 channel on GPIO1 with default 11 dB attenuation (matches calibration).
    (void)analogReadMilliVolts(1);
    // BLE setup runs after the carrier rails rise. Allow the divider RC to settle.
    delay(50);
#else
    hid->setBatteryLevel(100);  // Original USB-only bench build.
#endif
#ifdef FA401_C_BATTERY
    BLEDevice::setMTU(247);
    // Register OTA before the variable-length HID service so later report-map
    // revisions do not renumber the update and confirmation characteristics.
    ota.begin(server);
    if (ota.diagnostic) ota.diagnostic->setCallbacks(this);
    hid->deviceInfo()->start();
    hid->hidService()->start();
    hid->batteryService()->start();
    server->start();
    sampleBattery();
#else
    hid->startServices();
#endif
    BLEAdvertising *advertising = BLEDevice::getAdvertising();
    advertising->setAppearance(HID_MOUSE);
    advertising->addServiceUUID(hid->hidService()->getUUID());
    advertising->setScanResponse(true);
    advertising->setName("FA401 Touchpad");
    BLEDevice::startAdvertising();
    Serial.println("BLE advertising: FA401 Touchpad");
  }

  // All gesture state and outgoing reports belong to the Arduino loop task.
  // BLE callbacks only publish the state of the single host connection.
  void poll(bool sendPending = true) {
#ifdef FA401_C_BATTERY
    if (ota.restartCommitted()) {
      // Keep the host callback free to send the ATT commit response.
      // Reuse only the bounded link teardown, never enter deep sleep here.
      delay(750);
      prepareSleep();
      esp_restart();
    }
    const uint32_t now = millis();
    const bool usbNow = digitalRead(6);
    if (usbNow != usbWasPresent) {
      usbWasPresent = usbNow;
      lastBatterySample = now - 59500u;  // Re-sample 0.5 s after USB plug/unplug.
    } else if (now - lastBatterySample >= 60000u) {
      sampleBattery();
    }
#endif
#ifdef FA401_IRQ_BENCH
    linkDiag.poll(connection.load());
#ifdef FA401_FAST_NATIVE_DEFAULT
    linkDiag.pollDefaultPhy(connection.load(), nativeLinkReady());
#endif
#endif
    const bool ready = encrypted.load() && (subscribed.load() || touchSubscribed.load());
    const bool newLink=linkChanged.exchange(false);
    if (newLink || ready != active) {
      if (newLink || !ready) {
        operatingTouch=false; waitForLift=false; scan={};
        keyHeld=false; nextKey={}; zoomWheel=0;
      }
      active = ready;
      parameterAttempts = 0;
      parameterRequestSent = false;
      parameterRequestAt = millis();
      reset();
    }
    consumeLinkEvents();
    if (!active) return;
    pumpKeys();
    const bool targetTouch=touchSubscribed.load() && hostMode()==3;
    if (targetTouch!=operatingTouch) {
      if (operatingTouch && touchSubscribed.load()) {
        if (!pumpTouch()) return;
        if (scan.count || scan.buttons) {
          bool hadTips=false;
          for (unsigned i=0; i<scan.count; ++i) {
            hadTips |= bool(scan.contacts[i][0]&2);
            scan.contacts[i][0]&=~2u;
          }
          waitForLift=hadTips || scan.buttons;
          scan.buttons=0;
          firstContact=0;
          packetPending=true;
          // Count tip-off records in the final scan. Retry before changing mode.
          if (!pumpTouch()) { retiringTouch=true; return; }
        }
      } else if (targetTouch && subscribed.load()) {
        const uint8_t up[5]{};
        if (!notifyMouse(up)) return;
      }
      operatingTouch=targetTouch;
      retiringTouch=false;
      scan={};
      reset();
    }
    // C experiment: give Windows HID-over-GATT initialization time to finish
    // before the first connection parameter update request.
    // Use L2CAP directly: with NimBLE MEM_OPTIMIZATION ble_gap_update_params
    // can go through HCI_LE_CONNECTION_UPDATE and return HCI status 0x2A.
    if (const uint32_t cb = l2capCbCount.exchange(0)) {
      const int status = l2capCbStatus.load();
      parameterRequestSent = false;
      linkUpdateAccepted = (status == 0);
      lastParamStatus.store(uint8_t(status));
      parameterRequestAt = millis();
      Serial.printf("BLE l2cap response status=%d count=%lu\n", status, (unsigned long)cb);
    }
    if (parameterRequestSent && millis() - parameterRequestAt >= 8000u) {
      parameterRequestSent = false;
      lastParamStatus.store(0xfd);  // local timeout marker
      parameterRequestAt = millis();
      Serial.println("BLE interval request timeout");
    }
    if (linkUpdateAccepted && millis() - parameterRequestAt >= 30000u) {
      linkUpdateAccepted = false;
      parameterRequestAt = millis();
      Serial.println("BLE link update timeout");
    }
    static constexpr uint32_t retryDelayMs[] = {5000u, 3000u, 5000u, 10000u, 30000u, 30000u, 30000u, 30000u};
    if (needsFastParams.load() && !parameterRequestSent && !linkUpdateAccepted &&
        parameterAttempts < sizeof(retryDelayMs) / sizeof(retryDelayMs[0]) &&
        millis() - parameterRequestAt >= retryDelayMs[parameterAttempts])
      requestFastConnection();
    if (sendPending && !precisionReady()) flushReports();
  }

  void printModeState() {
    Serial.printf("ptp-state mode=%u touch_sub=%u operating=%u mouse_sub=%u key_sub=%u\n",
                  (unsigned)hostMode(), (unsigned)touchSubscribed.load(),
                  (unsigned)operatingTouch, (unsigned)subscribed.load(),
                  (unsigned)keysSubscribed.load());
    Serial.printf("ptp-init quiet_ms=%u link_ms=%u read7=%u read8=%u write4=%u write6=%u first4_ms=%u first6_ms=%u\n",
                  unsigned(trialQuietMs), unsigned(linkStartMs.load()),
                  unsigned(capsReads.load()), unsigned(certReads.load()),
                  unsigned(modeWrites.load()), unsigned(selectWrites.load()),
                  unsigned(firstModeMs.load()), unsigned(firstSelectMs.load()));
  }

  // Serial-side override for PTP diagnostics; the host normally writes feature 3.
  void requestHostMode(uint8_t value) {
    const uint8_t v = value == 3 ? 3 : 0;
    requestedMode.store(v);
    if (mode) mode->setValue(&v, 1);
  }

  void reset() {
    anchor = {};
    packetPending = secondaryRelease = retiringTouch = waitRelease = false;
    gestures.reset();
    swipe={};
    pinch={};
    if (!keyHeld) { nextKey={}; zoomWheel=0; }
    pendingX = pendingY = pendingWheel = pendingPan = 0;
    tapButton = 0;
    currentButtons = 0;
    syncButtons = active;
  }

  uint8_t gain() const { return pointerGain.load(); }
  void setUsbDiag(bool ready, uint8_t modeValue) {
    usbPtpReady.store(ready);
    usbPtpMode.store(modeValue);
  }
  void setPmDiag(uint8_t flags, uint32_t loops, uint32_t irqWakes) {
    pmFlags.store(flags);
    pmLoops.store(loops);
    pmIrqWakes.store(irqWakes);
  }
  bool needsPeriodicPoll() const {
    return active && needsFastParams.load() && parameterAttempts < 8;
  }
  bool setGain(uint8_t value) {
    if (!validGain(value)) return false;
    if (value==gain()) return true;
    if (settings.putUChar("gain",value)!=1) return false;
    pointerGain.store(value);
    return true;
  }

  void frame(const uint8_t *data, size_t length) {
    if (!active) return;
    if (!fa401_ptp::decode(data,length,scan)) return;
    // PTP Scan Time is defined in 100 µs units.
    scan.time = uint16_t(micros() / 100);
    ++validScans;
    unsigned n=0;
    for (unsigned i=0; i<scan.count; ++i) n+=(scan.contacts[i][0]&3)==3;
    seenCounts.fetch_or(1u<<n);
    if (!precisionReady() && debugSubscribed.load() && int32_t(traceUntil.load()-millis())>0) {
      for (unsigned first=0;; first+=fa401_ptp::slots) {
        uint8_t bytes[fa401_ptp::size];
        scan.packet(first,bytes);
        auto *mbuf=ble_hs_mbuf_from_flat(bytes,sizeof(bytes));
        if (!mbuf || !debugTouch || ble_gatts_notify_custom(connection.load(),debugTouch->getHandle(),mbuf) ||
            first+fa401_ptp::slots>=scan.count) break;
      }
    }
    if (precisionReady()) {
        const uint8_t enabled=surfaceButtons.load();
        if (!enabled) { anchor={}; scan={}; return; }
        if (waitForLift) {
          bool down=scan.buttons;
          for (unsigned i=0; i<scan.count; ++i) down |= bool(scan.contacts[i][0]&2);
          if (down) return;
          waitForLift=false;
        }
        if (!(enabled&1)) scan.count=0;
        if (!(enabled&2)) scan.buttons=0;
        firstContact=0;
        packetPending=true;
        pumpTouch();
      return;
    }
    if (hostMode()==3) return;
    Fa401MouseReport report;
    if (!gestures.process(data, length, millis(), report,pointerGain.load())) return;
    const bool secondary=anchor.filter(scan,millis());
    if (secondary) { report.rightTap=true; ++rightClicks; }
    if (secondary || scan.count<2) {
      // A hidden stationary second contact cannot start a scroll.
      report.horizontalWheel=report.wheel=0;
    }
    const auto shortcut=swipe.update(scan);
    int zoomDelta=0;
    if (pinch.update(scan,zoomDelta)) {
      report.horizontalWheel=report.wheel=0;
      if (zoomDelta && !keyHeld && !nextKey.mods) {
        nextKey.mods=1; // Ctrl + wheel for apps with standard zoom controls.
        zoomWheel=std::clamp(zoomDelta,-8,8);
      }
    }
    if (shortcut.key && !keyHeld && !nextKey.mods) nextKey=shortcut;
    if (report.buttonChanged) {
      // Never replay unsent pointer motion as a drag under a different button.
      pendingX = pendingY = pendingWheel = pendingPan = 0;
      tapButton = 0;
      currentButtons = report.leftDown;
      syncButtons = true;
    }
    pendingX = accumulate(pendingX, report.x);
    pendingY = accumulate(pendingY, report.y);
    pendingWheel = accumulate(pendingWheel, report.wheel);
    pendingPan = accumulate(pendingPan, report.horizontalWheel);
    if (report.tap || report.rightTap) tapButton = report.rightTap ? 2 : 1;
    flushReports();
  }

  // Use only in native mouse mode. On backpressure the caller can retry the
  // same validated report; success accounts for exactly one submitted packet.
  bool tryNativeMouseReport(const uint8_t (&bytes)[5]) {
    if (!active || !notifyMouse(bytes)) return false;
    currentButtons = bytes[0];
    syncButtons = false;
    return true;
  }

  bool nativeLinkReady() const {
    return encrypted.load() && subscribed.load() && hostMode()!=3 && !linkChanged.load();
  }

  bool precisionReady() const {
    return encrypted.load() && touchSubscribed.load() && operatingTouch;
  }
  bool localReady() const { return nativeLinkReady(); }
  bool switchingMode() const {
    return encrypted.load() && operatingTouch!=(touchSubscribed.load() && hostMode()==3);
  }

  // Send a single 49-byte 5-contact PTP report matching the verified USB PTP layout.
  bool pumpTouch() {
    if (!precisionReady()) { packetPending=secondaryRelease=false; return true; }
    if (!packetPending) return true;
    uint8_t report[fa401_ptp::blePtpReportSize]{};
    for (unsigned i = 0; i < 5 && i < scan.count; ++i) {
      const uint8_t *source = scan.contacts[i];
      uint8_t *slot = report + i * 9;
      slot[0] = source[0] & 0x03;              // confidence, tip
      slot[1] = uint8_t((source[0] >> 4) + 1); // 32-bit Contact ID, little endian
      slot[5] = source[1];
      slot[6] = source[2];
      slot[7] = source[3];
      slot[8] = source[4];
    }
    report[45] = uint8_t(scan.time);
    report[46] = uint8_t(scan.time >> 8);
    report[47] = scan.count;
    report[48] = uint8_t(scan.buttons & 1);
    auto *mbuf=ble_hs_mbuf_from_flat(report,sizeof(report));
    if (!mbuf || ble_gatts_notify_custom(connection.load(),touch->getHandle(),mbuf)) return false;
    lastTouchSend=millis();
    lastTouchButtons=scan.buttons;
    ++ptpPackets;
    ++queued;
    packetPending=false;
    if (retiringTouch) { scan={}; retiringTouch=false; }
    return true;
  }

  // In paced mode the timer worker is the sole report sender. The Arduino
  // loop still owns the gesture, reconnect and parameter-request state.
  bool sendPacedReport(const uint8_t (&bytes)[5]) { return notifyMouse(bytes); }

private:
  Preferences settings;
  std::atomic<uint8_t> pointerGain{100};
  static bool validGain(uint8_t percent) { return percent>=25 && percent<=250 && percent%5==0; }
  void publishGain() {
    const uint8_t percent=gain();
    if (captureLease) captureLease->setValue(&percent,1);
  }
  BLECharacteristic *debugTouch=nullptr, *captureLease=nullptr;
  std::atomic<bool> debugSubscribed{false};
  std::atomic<uint32_t> traceUntil{0};
  BLECharacteristic *keys=nullptr;
  fa401_ptp::Swipe swipe;
  fa401_ptp::Pinch pinch;
  int zoomWheel=0;
  fa401_ptp::Shortcut nextKey;
  std::atomic<uint32_t> shortcutCount{0};
  std::atomic<bool> keysSubscribed{false};
  bool keyHeld=false;
  unsigned long keySentAt=0;
  void pumpKeys() {
    if (!keys || !keysSubscribed.load() || !encrypted.load()) { keyHeld=false;nextKey={};zoomWheel=0;return; }
    if (!nextKey.mods || (keyHeld && uint32_t(millis()-keySentAt)<15)) return;
    if (keyHeld && zoomWheel) {
      const uint8_t wheel[5]={currentButtons,0,0,uint8_t(zoomWheel),0};
      if (!notifyMouse(wheel)) return;
      zoomWheel=0;keySentAt=millis();return;
    }
    uint8_t bytes[8]{};
    if (!keyHeld) { bytes[0]=nextKey.mods; bytes[2]=nextKey.key; }
    auto *packet=ble_hs_mbuf_from_flat(bytes,sizeof(bytes));
    if (!packet || ble_gatts_notify_custom(connection.load(),keys->getHandle(),packet)) return;
    if (keyHeld) nextKey={};
    else if (nextKey.key) ++shortcutCount;
    keyHeld=!keyHeld;
    keySentAt=millis();
  }
  std::atomic<uint32_t> validScans{0}, seenCounts{0}, rightClicks{0}, ptpPackets{0};
  std::atomic<uint32_t> capsReads{0}, certReads{0};
  uint32_t trialQuietMs = 0;
  std::atomic<uint32_t> linkStartMs{0}, modeWrites{0}, selectWrites{0};
  std::atomic<uint32_t> firstModeMs{0}, firstSelectMs{0};
  std::atomic<bool> usbPtpReady{false};
  std::atomic<uint8_t> usbPtpMode{0};
  std::atomic<uint8_t> pmFlags{0};
  std::atomic<uint32_t> pmLoops{0}, pmIrqWakes{0};
  static int txPowerLevelToDbm(esp_power_level_t lvl) {
    switch (lvl) {
      case ESP_PWR_LVL_N24: return -24;
      case ESP_PWR_LVL_N21: return -21;
      case ESP_PWR_LVL_N18: return -18;
      case ESP_PWR_LVL_N15: return -15;
      case ESP_PWR_LVL_N12: return -12;
      case ESP_PWR_LVL_N9:  return -9;
      case ESP_PWR_LVL_N6:  return -6;
      case ESP_PWR_LVL_N3:  return -3;
      case ESP_PWR_LVL_N0:  return 0;
      case ESP_PWR_LVL_P3:  return 3;
      case ESP_PWR_LVL_P6:  return 6;
      case ESP_PWR_LVL_P9:  return 9;
      case ESP_PWR_LVL_P12: return 12;
      case ESP_PWR_LVL_P15: return 15;
      case ESP_PWR_LVL_P18: return 18;
      case ESP_PWR_LVL_P20: return 20;
      default:              return -128;
    }
  }
  static int appendPmDiag(char *buf, size_t cap, int pos) {
    if (pos < 0 || size_t(pos) >= cap) return pos;
#if defined(CONFIG_PM_ENABLE) && defined(CONFIG_PM_PROFILING)
    char *dump = static_cast<char *>(calloc(1, 2048));
    if (!dump) return pos;
    FILE *stream = fmemopen(dump, 2047, "w");
    if (stream) {
      esp_pm_dump_locks(stream);
      fclose(stream);
    }
    int sleepPct = -1;
    unsigned long lsCnt = 0, lsRej = 0;
    char locks[96]{};
    size_t lpos = 0;
    bool inLocks = false, inModes = false;
    char *ctx = nullptr;
    for (char *ln = strtok_r(dump, "\r\n", &ctx); ln; ln = strtok_r(nullptr, "\r\n", &ctx)) {
      if (strstr(ln, "Total_count")) { inLocks = true; continue; }
      if (strstr(ln, "Mode stats:")) { inLocks = false; continue; }
      if (strstr(ln, "Time(%)") && !inLocks) { inModes = true; continue; }
      if (strstr(ln, "Sleep stats:")) { inModes = false; continue; }
      if (inLocks) {
        char *c = nullptr;
        char *name = strtok_r(ln, " \t", &c);
        char *type = strtok_r(nullptr, " \t", &c);
        char *arg = strtok_r(nullptr, " \t", &c);
        char *act = strtok_r(nullptr, " \t", &c);
        char *tot = strtok_r(nullptr, " \t", &c);
        char *tus = strtok_r(nullptr, " \t", &c);
        char *pct = strtok_r(nullptr, " \t", &c);
        (void)type; (void)arg; (void)tus;
        if (name && act && tot && pct) {
          const int a = atoi(act);
          const int p = atoi(pct);
          if (a > 0 || p > 0) {
            const int n = strcmp(name, "bt") == 0
              ? snprintf(locks + lpos, sizeof(locks) - lpos, "%s%s:%d%s(%s)",
                         lpos ? "," : "", name, p, a ? "*" : "", tot)
              : snprintf(locks + lpos, sizeof(locks) - lpos, "%s%s:%d%s",
                         lpos ? "," : "", name, p, a ? "*" : "");
            if (n > 0 && size_t(n) < sizeof(locks) - lpos) lpos += size_t(n);
          }
        }
      } else if (inModes && strncmp(ln, "SLEEP", 5) == 0) {
        const char *p = strrchr(ln, ' ');
        if (p) sleepPct = atoi(p + 1);
      } else if (strncmp(ln, "light_sleep_counts:", 19) == 0) {
        sscanf(ln, "light_sleep_counts:%lu light_sleep_reject_counts:%lu", &lsCnt, &lsRej);
      }
    }
    free(dump);
    const int n = snprintf(buf + pos, cap - size_t(pos), " ls=%d/%lu/%lu lk=%s",
                           sleepPct, lsCnt, lsRej, lpos ? locks : "-");
    if (n > 0) pos += n;
#endif
    return pos;
  }
  void onRead(BLECharacteristic *which, ble_gap_conn_desc *) override {
    if (which==captureLease) { publishGain(); traceUntil.store(millis()+6000u); return; }
    if (which==caps) { ++capsReads; return; }
    if (which==cert) { ++certReads; return; }
    if (which!=ota.diagnostic) return;
    char buf[300];
    const uint16_t connHandle = connection.load();
#if defined(ESP_IDF_VERSION_MAJOR) && (ESP_IDF_VERSION_MAJOR >= 5) && SOC_BLE_SUPPORTED
    const esp_power_level_t txLvl = connHandle == BLE_HS_CONN_HANDLE_NONE
      ? esp_ble_tx_power_get(ESP_BLE_PWR_TYPE_DEFAULT)
      : esp_ble_tx_power_get_enhanced(ESP_BLE_ENHANCED_PWR_TYPE_CONN, connHandle);
    const int txDbm = txPowerLevelToDbm(txLvl);
#else
    const int txDbm = BLEDevice::getPower(ESP_BLE_PWR_TYPE_DEFAULT);
#endif
    const int pos = snprintf(
      buf, sizeof(buf),
      "mode=%u sub=%u select=%u scans=%lu pkts=%lu mask=%lu itvl=%lu lat=%u/%u/%u txp=%d msub=%u ksub=%u usb=%u/%u bat=%d/%d/%d uok=%u pm=%02x/%lu/%lu wake=%u rst=%u up=%lu links=%lu",
      (unsigned)hostMode(),(unsigned)touchSubscribed.load(),(unsigned)surfaceButtons.load(),
      (unsigned long)validScans.load(),(unsigned long)ptpPackets.load(),(unsigned long)seenCounts.load(),
      (unsigned long)connectionIntervalUs(),
      (unsigned)latencyUnits.load(),(unsigned)parameterAttempts,(unsigned)lastParamStatus.load(),
      txDbm,
      (unsigned)subscribed.load(),(unsigned)keysSubscribed.load(),
      (unsigned)usbPtpReady.load(),(unsigned)usbPtpMode.load(),
      lastBatMv.load(),lastAdcMv.load(),lastBatPct.load(),(unsigned)digitalRead(6),
      (unsigned)pmFlags.load(),(unsigned long)pmLoops.load(),(unsigned long)pmIrqWakes.load(),
      (unsigned)bootWake, (unsigned)esp_reset_reason(), (unsigned long)(millis()/1000u), (unsigned long)linkCount.load());
    appendPmDiag(buf, sizeof(buf), pos);
    buf[sizeof(buf) - 1] = '\0';
    which->setValue(buf);
  }
  BLECharacteristic *touch=nullptr, *mode=nullptr, *selective=nullptr, *caps=nullptr, *cert=nullptr;
  std::atomic<bool> touchSubscribed{false}, announcedMap{false};
  // Default PTP-only builds to Precision mode when a host re-subscribes on
  // reconnect without rewriting Feature 4, while still honoring explicit 0/3 writes.
  static constexpr uint8_t unspecified=0xff;
  std::atomic<uint8_t> requestedMode{unspecified};  // Host selects PTP with feature 3.
  std::atomic<uint32_t> lastModeWrite{0};
  uint8_t hostMode() const {
    uint8_t requested=requestedMode.load();
    return requested==unspecified ? (input ? 0 : 3) : requested;
  }
  std::atomic<uint8_t> surfaceButtons{3};
  fa401_ptp::AnchorTap anchor;
  fa401_ptp::Scan scan;
  unsigned firstContact=0;
  bool packetPending=false, secondaryRelease=false, retiringTouch=false;
  bool operatingTouch=false, waitForLift=false;
  uint32_t lastTouchSend=0;
  uint8_t lastTouchButtons=0;
  bool waitRelease=false;
  uint32_t pressSentAt=0;
  void onWrite(BLECharacteristic *which, ble_gap_conn_desc *desc) override {
    const size_t n=which->getLength();
    const uint8_t *p=which->getData();
    if (which==mode) lastModeWrite.store((uint32_t(desc->sec_state.encrypted)<<24)|(uint32_t(n)<<16)|(n?p[0]<<8:0)|(n>1?p[1]:0));
    Serial.printf("gatt-write n=%u enc=%u mode_char=%u\n",
                  (unsigned)n, (unsigned)desc->sec_state.encrypted,
                  (unsigned)(which==mode));
    if (which==captureLease) {
      if (desc->sec_state.encrypted && (n==1 || (n==2 && p[0]==9))) setGain(p[n-1]);
      publishGain();
      return;
    }
    if (!desc->sec_state.encrypted || (which!=mode && which!=selective)) return;
    const uint8_t id=which==mode?4:6;
    if (n!=1 && !(n==2 && p[0]==id)) return;
    const uint8_t v=p[n-1];
    if (which==selective) {
      if (selectWrites.fetch_add(1)==0) firstSelectMs.store(millis()-linkStartMs.load());
      uint8_t selection=v&3;
      surfaceButtons.store(selection);
      selective->setValue(&selection,1);
      return;
    }
    if (which!=mode) return;
    if (modeWrites.fetch_add(1)==0) firstModeMs.store(millis()-linkStartMs.load());
    uint8_t value=v==3 ? 3 : 0;
    requestedMode.store(value);
    mode->setValue(&value,1);
  }
#ifdef FA401_C_BATTERY
  Fa401BleOta ota;
  void onDisconnect(BLEServer *, ble_gap_conn_desc *desc) override { ota.disconnected(desc->conn_handle); }
#endif
  BLEHIDDevice *hid = nullptr;
#ifdef FA401_C_BATTERY
  bool usbWasPresent = false;
  uint32_t lastBatterySample = 0;
  int batteryPercent = -1;
  int filteredBatMv = 0;
  std::atomic<int> lastAdcMv{0}, lastBatMv{0}, lastBatPct{-1};

  void sampleBattery() {
    lastBatterySample = millis();
    usbWasPresent = digitalRead(6);
    uint32_t sum = 0;
    for (unsigned i = 0; i < 12; ++i) sum += analogReadMilliVolts(1);
    const int adcMv = int((sum + 6u) / 12u);
    const int rawMv = int((uint64_t(sum) * 32u * TOUCHPAD_BATTERY_CAL_PERMILLE + 60000u) / 120000u);
    if (rawMv < 2850 || rawMv > 4350) {
      lastAdcMv.store(adcMv);
      lastBatMv.store(rawMv);
      return;
    }
    filteredBatMv = filteredBatMv ? (filteredBatMv * 3 + rawMv + 2) / 4 : rawMv;
    const int level = fa401BatteryPercent(filteredBatMv);
    lastAdcMv.store(adcMv);
    lastBatMv.store(filteredBatMv);
    lastBatPct.store(level);
    if (level >= 0 && level != batteryPercent) hid->setBatteryLevel(level);
    batteryPercent = level;
#if defined(ARDUINO_USB_MODE) && ARDUINO_USB_MODE == 1
    if (bool(Serial))
#endif
      Serial.printf("battery: adc=%d mV, raw=%d mV, bat=%d mV, level=%d\n", adcMv, rawMv, filteredBatMv, level);
  }
#endif
#ifdef FA401_IRQ_BENCH
  Fa401BleLinkDiag linkDiag;
#endif
  BLECharacteristic *input = nullptr;
  Fa401Gestures gestures;
  std::atomic<bool> encrypted{false}, subscribed{false}, linkChanged{false};
  std::atomic<uint16_t> connection{BLE_HS_CONN_HANDLE_NONE};
  std::atomic<uint16_t> intervalUnits{0}, latencyUnits{0};
  std::atomic<uint32_t> linkCount{0};
  esp_sleep_wakeup_cause_t bootWake = ESP_SLEEP_WAKEUP_UNDEFINED;
  std::atomic<uint8_t> lastParamStatus{0};
  std::atomic<bool> needsFastParams{false};
  std::atomic<uint32_t> connectedParams{0}, updatedParams{0};
  bool active = false, syncButtons = false, parameterRequestSent = false;
  bool linkUpdateAccepted = false;
  uint8_t currentButtons = 0, tapButton = 0, parameterAttempts = 0;
  std::atomic<uint32_t> queued{0}, l2capCbCount{0};
  std::atomic<int8_t> l2capCbStatus{0};
  uint32_t parameterRequestAt = 0;
  uint32_t lastAdvertisingCheck = 0, advertisingRetries = 0;
  int pendingX = 0, pendingY = 0, pendingWheel = 0, pendingPan = 0;

  static int accumulate(int total, int delta) {
    return std::clamp(total + delta, -32767, 32767);
  }

  bool notifyMouse(const uint8_t (&bytes)[5]) {
    if (!input || !encrypted.load() || !subscribed.load() || linkChanged.load()) return false;
    auto *packet = ble_hs_mbuf_from_flat(bytes, sizeof(bytes));
    if (!packet || ble_gatts_notify_custom(connection.load(), input->getHandle(), packet)) return false;
    input->setValue(bytes, sizeof(bytes));
    ++queued;
    return true;
  }

  void flushReports() {
    // Coalesce movement in four integer counters. Each visit tries at most
    // four notifications and immediately yields to the sensor if NimBLE is full.
    for (int i = 0; i < 4; ++i) {
      const int span = std::max(abs(pendingX), abs(pendingY));
      const int parts = std::max(1, (span + 126) / 127);
      const int x = pendingX / parts, y = pendingY / parts;
      const int wheel = std::clamp(pendingWheel, -127, 127), pan = std::clamp(pendingPan, -127, 127);
      const bool tapPress = tapButton && !syncButtons && !span && !wheel && !pan;
      if (!tapPress && !syncButtons && !span && !wheel && !pan) return;
      uint8_t bytes[] = {tapPress ? tapButton : currentButtons, uint8_t(x), uint8_t(y), uint8_t(wheel), uint8_t(pan)};
      // NimBLE consumes the mbuf even on error. Retain the counters until
      // submission succeeds so a busy interval does not truncate a swipe.
      if (!notifyMouse(bytes)) return;
      pendingX -= x;
      pendingY -= y;
      pendingWheel -= wheel;
      pendingPan -= pan;
      syncButtons = tapPress;
      if (tapPress) {
        tapButton = 0;
      }
    }
  }

  static void linkUpdateL2capCb(uint16_t, int status, void *arg) {
    auto *self = static_cast<Fa401BleMouse *>(arg);
    self->l2capCbStatus.store(int8_t(status));
    self->l2capCbCount.fetch_add(1);
  }

  void requestFastConnection() {
    ++parameterAttempts;
    parameterRequestAt = millis();
    linkUpdateAccepted = false;
    // 7.5 ms interval (6 units) + Slave Latency 100:
    // full active report rate and uniform per-event pacing.
    const uint16_t targetInterval = 6;
    const uint16_t targetLatency = 100;
    const uint16_t targetTimeout = 500;
    struct ble_l2cap_sig_update_params lp = {};
    lp.itvl_min = targetInterval;
    lp.itvl_max = targetInterval;
    lp.slave_latency = targetLatency;
    lp.timeout_multiplier = targetTimeout;
    const int rc = ble_l2cap_sig_update(connection.load(), &lp, linkUpdateL2capCb, this);
    parameterRequestSent = (rc == 0);
    if (rc != 0) lastParamStatus.store(0xfe);
    Serial.printf("BLE l2cap request 7500 us lat=%u rc=%d attempt=%u\n",
                  unsigned(targetLatency), rc, unsigned(parameterAttempts));
  }

  // Interval (6..3200) and peripheral latency (0..499) fit in 12 bits each.
  // Pass complete snapshots from the NimBLE task without calling Serial there.
  static uint32_t linkParams(uint16_t interval, uint16_t latency, uint8_t status = 0) {
    return interval | (uint32_t(latency) << 12) | (uint32_t(status) << 24);
  }
  void consumeLinkEvents() {
    const uint32_t connected = connectedParams.exchange(0);
    if (connected)
      Serial.printf("BLE connected interval_us=%u latency=%u\n",
                    unsigned(connected & 0xfff) * 1250, unsigned((connected >> 12) & 0xfff));
    const uint32_t updated = updatedParams.exchange(0);
    if (!updated) return;
    const uint8_t status = updated >> 24;
    Serial.printf("BLE interval_us=%u latency=%u update_status=%u\n",
                  unsigned(updated & 0xfff) * 1250, unsigned((updated >> 12) & 0xfff), unsigned(status));
    // An LL update complete (or rejection) resolves the pending attempt.
    parameterRequestSent = false;
    linkUpdateAccepted = false;
    parameterRequestAt = millis();
  }
  void onConnect(BLEServer *, ble_gap_conn_desc *desc) override {
    linkStartMs.store(millis());
    capsReads.store(0);
    certReads.store(0);
    modeWrites.store(0);
    selectWrites.store(0);
    firstModeMs.store(0);
    firstSelectMs.store(0);
    ++linkCount;
#ifdef FA401_IRQ_BENCH
    linkDiag.onConnect(desc->conn_handle);
#endif
    connection.store(desc->conn_handle);
#if defined(ESP_IDF_VERSION_MAJOR) && (ESP_IDF_VERSION_MAJOR >= 5) && SOC_BLE_SUPPORTED
    esp_ble_tx_power_set_enhanced(ESP_BLE_ENHANCED_PWR_TYPE_CONN, desc->conn_handle, ESP_PWR_LVL_P3);
#endif
    intervalUnits.store(desc->conn_itvl);
    latencyUnits.store(desc->conn_latency);
    lastParamStatus.store(0);
    parameterRequestSent = false;
    linkUpdateAccepted = false;
    l2capCbCount.store(0);
    needsFastParams.store(desc->conn_itvl != 6 || desc->conn_latency != 100);
    connectedParams.store(linkParams(desc->conn_itvl, desc->conn_latency));
  }
#if defined(ESP_ARDUINO_VERSION) && ESP_ARDUINO_VERSION >= ESP_ARDUINO_VERSION_VAL(3, 3, 12)
  void onConnParamsUpdate(uint16_t handle, uint16_t interval, uint16_t latency, uint16_t, uint8_t status) override {
    if (handle != connection.load()) return;
    // The core supplies a fresh ble_gap_conn_find snapshot, including when
    // the central rejects a request and keeps its existing interval.
    intervalUnits.store(interval);
    latencyUnits.store(latency);
    lastParamStatus.store(status);
    needsFastParams.store(interval != 6 || latency != 100);
    updatedParams.store(linkParams(interval, latency, status));
  }
  bool onSecurityRequest() override { return true; }
  void onAuthenticationComplete(ble_gap_conn_desc *desc, int status) override {
    encrypted.store(status == 0 && desc->sec_state.encrypted);
    if (encrypted.load() && !announcedMap.exchange(true)) ble_svc_gatt_changed(1,0xffff);
  }
#else
  bool onSecurityRequest() override { return true; }
  void onAuthenticationComplete(ble_gap_conn_desc *desc) override {
    encrypted.store(desc && desc->sec_state.encrypted);
    if (encrypted.load() && !announcedMap.exchange(true)) ble_svc_gatt_changed(1,0xffff);
  }
#endif
  void onSubscribe(BLECharacteristic *which, ble_gap_conn_desc *desc, uint16_t value) override {
    encrypted.store(desc->sec_state.encrypted);
    if (which==input) subscribed.store(value & 1);
    if (which==keys) keysSubscribed.store(value & 1);
    if (which==debugTouch) debugSubscribed.store(value & 1);
    if (which==touch) {
      touchSubscribed.store(value & 1);
      if (requestedMode.load()==unspecified) {
        uint8_t negotiated=hostMode();
        mode->setValue(&negotiated,1);
      }
    }
  }
  void onDisconnect(BLEServer *) override {
#ifdef FA401_IRQ_BENCH
    linkDiag.onConnect();
#endif
    connection.store(BLE_HS_CONN_HANDLE_NONE);
    connectedParams.store(0);
    updatedParams.store(0);
    intervalUnits.store(0);
    latencyUnits.store(0);
    lastParamStatus.store(0);
    parameterRequestSent = false;
    linkUpdateAccepted = false;
    l2capCbCount.store(0);
    needsFastParams.store(false);
    encrypted.store(false);
    subscribed.store(false);
    keysSubscribed.store(false);
    debugSubscribed.store(false);
    traceUntil.store(0);
    touchSubscribed.store(false);
    requestedMode.store(unspecified);
    uint8_t initial = input ? 0 : 3;
    mode->setValue(&initial,1);
    uint8_t both=3;
    surfaceButtons.store(both);
    selective->setValue(&both,1);
    linkChanged.store(true);
  }
};
