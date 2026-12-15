#pragma once

#include <Arduino.h>
#include <BLEDevice.h>
#include <BLEHIDDevice.h>
#include <BLESecurity.h>
#include <algorithm>
#include <atomic>
#include <host/ble_hs.h>
#include <nimble/ble.h>
#include "fa401_gestures.h"
#ifdef FA401_C_BATTERY
#include "fa401_ble_ota.h"
#endif
#ifdef FA401_C_BATTERY
#include "fa401_battery.h"
#ifndef TOUCHPAD_BATTERY_CAL_PERCENT
#define TOUCHPAD_BATTERY_CAL_PERCENT 100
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
#endif
  // Read queuedNotifications from the Arduino loop. It counts reports
  // accepted by NimBLE, including split moves and button changes.
  uint32_t queuedNotifications() const { return queued.load(); }
  uint32_t connectionIntervalUs() const { return unsigned(intervalUnits.load()) * 1250u; }
#ifdef FA401_IRQ_BENCH
  void phyCommand(int command) {
    if (command == 'z') {
      Serial.printf("ble-hid: input_value_handle=0x%04X\n", input->getHandle());
      linkDiag.read(connection.load());
    }
    else linkDiag.request(connection.load(), unsigned(command-'0'));
  }
#ifdef FA401_BLE_HCI_CREDITS
  void reportCredits() const { fa401_credits::report(connection.load()); }
#endif
#endif

  void begin() {
    // One byte of buttons, three signed relative axes (X, Y, Wheel), and AC Pan.
    static uint8_t descriptor[] = {
      0x05, 0x01, 0x09, 0x02, 0xA1, 0x01, 0x85, 0x01, 0x09, 0x01, 0xA1, 0x00,
      0x05, 0x09, 0x19, 0x01, 0x29, 0x02, 0x15, 0x00, 0x25, 0x01,
      0x75, 0x01, 0x95, 0x02, 0x81, 0x02, 0x75, 0x06, 0x95, 0x01, 0x81, 0x03,
      0x05, 0x01, 0x09, 0x30, 0x09, 0x31, 0x09, 0x38, 0x15, 0x81, 0x25, 0x7F,
      0x75, 0x08, 0x95, 0x03, 0x81, 0x06,
      0x05, 0x0C, 0x0A, 0x38, 0x02, 0x95, 0x01, 0x81, 0x06, 0xC0, 0xC0
    };
    BLEDevice::init("FA401 Touchpad");
    BLESecurity security;
    security.setAuthenticationMode(true, false, true);
    BLEDevice::setSecurityCallbacks(this);
    BLEServer *server = BLEDevice::createServer();
    server->setCallbacks(this);
    server->advertiseOnDisconnect(true);
    hid = new BLEHIDDevice(server);
    hid->manufacturer()->setValue("DIY");
    hid->pnp(0x01, 0xFFFF, 0x0100, 0x0001);  // Local test identity.
    hid->hidInfo(0x00, 0x02);
    hid->reportMap(descriptor, sizeof(descriptor));
    input = hid->inputReport(1);
    input->setCallbacks(this);
    uint8_t neutral[5] = {};
    input->setValue(neutral, sizeof(neutral));
#ifdef FA401_C_BATTERY
    pinMode(6, INPUT);  // USB_OK from the carrier comparator.
    analogSetPinAttenuation(1, ADC_6db);
    // BLE setup runs after the carrier rails rise. Allow the divider RC to settle.
    delay(50);
    sampleBattery();
#else
    hid->setBatteryLevel(100);  // Original USB-only bench build.
#endif
#ifdef FA401_C_BATTERY
    BLEDevice::setMTU(247);
    // Preserve the HID attribute order already cached by paired Windows hosts.
    hid->deviceInfo()->start();
    hid->hidService()->start();
    hid->batteryService()->start();
    ota.begin(server);
    server->start();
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
    const uint32_t now = millis();
    if (digitalRead(6)) {
      usbWasPresent = true;
      lastBatterySample = now;
    } else if (now-lastBatterySample >= (usbWasPresent ? 500u : 30000u)) {
      sampleBattery();
    }
#endif
#ifdef FA401_IRQ_BENCH
    linkDiag.poll(connection.load());
#ifdef FA401_FAST_NATIVE_DEFAULT
    linkDiag.pollDefaultPhy(connection.load(), nativeLinkReady());
#endif
#endif
    const bool ready = encrypted.load() && subscribed.load();
    if (linkChanged.exchange(false) || ready != active) {
      active = ready;
      parameterAttempts = 0;
      parameterRequestSent = false;
      parameterRequestAt = millis();
      reset();
    }
    consumeLinkEvents();
    if (!active) return;
    if (needsFastParams.load() && !parameterRequestSent && parameterAttempts < 2 &&
        millis() - parameterRequestAt >= (parameterAttempts ? 2000u : 1500u))
      requestFastConnection();
    if (sendPending) flushReports();
  }

  void reset() {
    gestures.reset();
    pendingX = pendingY = pendingWheel = pendingPan = 0;
    tapButton = 0;
    currentButtons = 0;
    syncButtons = active;
  }

  void frame(const uint8_t *data, size_t length) {
    if (!active) return;
    Fa401MouseReport report;
    if (!gestures.process(data, length, millis(), report)) return;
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
    return encrypted.load() && subscribed.load() && !linkChanged.load();
  }

  // In paced mode the timer worker is the sole report sender. The Arduino
  // loop still owns the gesture, reconnect and parameter-request state.
  bool sendPacedReport(const uint8_t (&bytes)[5]) { return notifyMouse(bytes); }

private:
#ifdef FA401_C_BATTERY
  Fa401BleOta ota;
  void onDisconnect(BLEServer *, ble_gap_conn_desc *desc) override { ota.disconnected(desc->conn_handle); }
#endif
  BLEHIDDevice *hid = nullptr;
#ifdef FA401_C_BATTERY
  bool usbWasPresent = false;
  uint32_t lastBatterySample = 0;
  int batteryPercent = -1;

  void sampleBattery() {
    lastBatterySample = millis();
    usbWasPresent = digitalRead(6);
    if (usbWasPresent) return;
    uint32_t sum = 0;
    for (unsigned i = 0; i < 12; ++i) sum += analogReadMilliVolts(1);
    if (digitalRead(6)) {
      usbWasPresent = true;
      return;
    }
    const int mv = (sum*32u*TOUCHPAD_BATTERY_CAL_PERCENT + 6000u)/12000u;
    const int level = fa401BatteryPercent(mv);
    if (level >= 0 && level != batteryPercent) hid->setBatteryLevel(level);
    batteryPercent = level;
    Serial.printf("battery: %d mV, level=%d\n", mv, level);
  }
#endif
#ifdef FA401_IRQ_BENCH
  Fa401BleLinkDiag linkDiag;
#endif
  BLECharacteristic *input = nullptr;
  Fa401Gestures gestures;
  std::atomic<bool> encrypted{false}, subscribed{false}, linkChanged{false};
  std::atomic<uint16_t> connection{BLE_HS_CONN_HANDLE_NONE};
  std::atomic<uint16_t> intervalUnits{0};
  std::atomic<bool> needsFastParams{false};
  std::atomic<uint32_t> connectedParams{0}, updatedParams{0};
  bool active = false, syncButtons = false, parameterRequestSent = false;
  uint8_t currentButtons = 0, tapButton = 0, parameterAttempts = 0;
  std::atomic<uint32_t> queued{0};
  uint32_t parameterRequestAt = 0;
  int pendingX = 0, pendingY = 0, pendingWheel = 0, pendingPan = 0;

  static int accumulate(int total, int delta) {
    return std::clamp(total + delta, -32767, 32767);
  }

  bool notifyMouse(const uint8_t (&bytes)[5]) {
    if (!encrypted.load() || !subscribed.load() || linkChanged.load()) return false;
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

  void requestFastConnection() {
    ++parameterAttempts;
    parameterRequestAt = millis();
    parameterRequestSent = BLEDevice::getServer()->requestConnParams(connection.load(), 6, 6, 0, 400);
    Serial.printf("BLE interval request 7500 us, latency 0: %s attempt=%u/2\n",
                  parameterRequestSent ? "sent" : "failed", unsigned(parameterAttempts));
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
    if (parameterAttempts == 1 && parameterRequestSent &&
        (status == BLE_ERR_DIFF_TRANS_COLL || status == BLE_ERR_LMP_COLLISION)) {
      parameterRequestSent = false;
      parameterRequestAt = millis();  // Let the competing link procedure finish.
    }
  }
  void onConnect(BLEServer *, ble_gap_conn_desc *desc) override {
#ifdef FA401_IRQ_BENCH
    linkDiag.onConnect(desc->conn_handle);
#endif
    connection.store(desc->conn_handle);
    intervalUnits.store(desc->conn_itvl);
    needsFastParams.store(desc->conn_itvl != 6 || desc->conn_latency != 0);
    connectedParams.store(linkParams(desc->conn_itvl, desc->conn_latency));
  }
  void onConnParamsUpdate(uint16_t handle, uint16_t interval, uint16_t latency, uint16_t, uint8_t status) override {
    if (handle != connection.load()) return;
    // The core supplies a fresh ble_gap_conn_find snapshot, including when
    // the central rejects a request and keeps its existing interval.
    intervalUnits.store(interval);
    needsFastParams.store(interval != 6 || latency != 0);
    updatedParams.store(linkParams(interval, latency, status));
  }
  bool onSecurityRequest() override { return true; }
  void onAuthenticationComplete(ble_gap_conn_desc *desc, int status) override {
    encrypted.store(status == 0 && desc->sec_state.encrypted);
  }
  void onSubscribe(BLECharacteristic *, ble_gap_conn_desc *desc, uint16_t value) override {
    encrypted.store(desc->sec_state.encrypted);
    subscribed.store(value & 1);
  }
  void onDisconnect(BLEServer *) override {
#ifdef FA401_IRQ_BENCH
    linkDiag.onConnect();
#endif
    connection.store(BLE_HS_CONN_HANDLE_NONE);
    connectedParams.store(0);
    updatedParams.store(0);
    intervalUnits.store(0);
    needsFastParams.store(false);
    encrypted.store(false);
    subscribed.store(false);
    linkChanged.store(true);
  }
};
