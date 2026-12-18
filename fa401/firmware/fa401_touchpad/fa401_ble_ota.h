#pragma once

#include <BLEDevice.h>
#include <atomic>
#include <Preferences.h>
#include <esp_ota_ops.h>
#include <esp_random.h>
#include <esp_timer.h>

// The NimBLE host task owns the entire transaction. Only provisioning (over
// the physical serial port) reads the immutable device key from another task.
class Fa401BleOta : public BLECharacteristicCallbacks {
public:
  void armTrialBoot() {
    esp_ota_img_states_t state;
    if (esp_ota_get_state_partition(esp_ota_get_running_partition(), &state) != ESP_OK ||
        state != ESP_OTA_IMG_PENDING_VERIFY) return;
    phase = 'T';
    trialPending.store(true);
    esp_timer_create_args_t args{};
    args.name = "ota-trial";
    args.arg = this;
    args.callback = [](void *context) {
      if (static_cast<Fa401BleOta *>(context)->trialPending.exchange(false)) rollBack();
    };
    if (esp_timer_create(&args, &trialTimer) != ESP_OK ||
        esp_timer_start_once(trialTimer, 90000000) != ESP_OK) rollBack();
  }

  void begin(BLEServer *server) {
    Preferences prefs;
    if (!prefs.begin("fa401-ota", false)) return;
    if (!prefs.isKey("owner")) {
      esp_fill_random(key, sizeof(key));
      if (prefs.putBytes("owner", key, sizeof(key)) != sizeof(key)) return;
    }
    if (prefs.getBytes("owner", key, sizeof(key)) != sizeof(key)) return;
    prefs.end();
    esp_timer_create_args_t args{};
    args.callback = [](void *) { esp_restart(); };
    args.name = "ota-reboot";
    if (esp_timer_create(&args, &rebootTimer) != ESP_OK) return;
    if (esp_partition_get_sha256(esp_ota_get_running_partition(), runningDigest) != ESP_OK) return;

    // Windows caches vendor handles separately from the HID collection. Use a
    // new service identity for the larger database; the desktop client reads both.
    auto *service = server->createService("3fac2001-ae7e-4c66-8f23-1d084a015401");
    const auto write = BLECharacteristic::PROPERTY_WRITE | BLECharacteristic::PROPERTY_WRITE_ENC;
    const auto writeStream = write | BLECharacteristic::PROPERTY_WRITE_NR;
    control = service->createCharacteristic("3fac2002-ae7e-4c66-8f23-1d084a015401", write);
    data = service->createCharacteristic("3fac2003-ae7e-4c66-8f23-1d084a015401", writeStream);
    status = service->createCharacteristic("3fac2004-ae7e-4c66-8f23-1d084a015401", BLECharacteristic::PROPERTY_READ);
    diagnostic = service->createCharacteristic("3fac2005-ae7e-4c66-8f23-1d084a015401", BLECharacteristic::PROPERTY_READ | BLECharacteristic::PROPERTY_READ_ENC);
    control->setCallbacks(this);
    data->setCallbacks(this);
    publish();
    enabled = service->start();
  }

  void printWiredCredentials() const {
    if (!enabled) { Serial.println("OTA unavailable"); return; }
    char hex[33];
    for (unsigned i = 0; i < sizeof(key); ++i) snprintf(hex + 2*i, 3, "%02x", key[i]);
    Serial.printf("FA401-OTA %s %s %s trial-v2\n", BLEDevice::getAddress().toString().c_str(),
                  esp_ota_get_running_partition()->label, hex);
  }

  void disconnected(uint16_t conn) {
    if (owner == conn && phase != 'C') { reset(); publish(); }
  }
  bool isBusy() const { return busy.load() || trialPending.load(); }
  bool isTrialBoot() const { return trialPending.load(); }
  bool restartCommitted() const { return committed.load(); }
  BLECharacteristic *diagnostic=nullptr;

private:
  BLECharacteristic *control = nullptr, *data = nullptr, *status = nullptr;
  uint8_t key[16]{}, digest[32]{}, runningDigest[32]{};
  bool enabled = false;
  uint16_t owner = BLE_HS_CONN_HANDLE_NONE;
  char phase = 'I', error = 0;   // Idle, Trial, Writing, Verified, Committed, Error.
  std::atomic<bool> busy{false};
  static constexpr size_t otaBufferSize = 4096;
  uint32_t expected = 0, received = 0;
  uint8_t otaBuffer[otaBufferSize]{};
  size_t otaBuffered = 0;
  esp_ota_handle_t handle = 0;
  const esp_partition_t *target = nullptr;
  esp_timer_handle_t rebootTimer = nullptr, trialTimer = nullptr;
  std::atomic<bool> trialPending{false};
  std::atomic<bool> committed{false};

  static void rollBack() {
    esp_ota_mark_app_invalid_rollback_and_reboot();
    esp_restart();  // A reset also lets the bootloader reject an unconfirmed slot.
  }

  bool flushOta() {
    if (!otaBuffered) return true;
    const esp_err_t result = esp_ota_write(handle, otaBuffer, otaBuffered);
    if (result != ESP_OK) return false;
    otaBuffered = 0;
    return true;
  }

  bool authorized(const uint8_t *supplied) const {
    uint8_t diff = 0;
    for (unsigned i = 0; i < sizeof(key); ++i) diff |= key[i] ^ supplied[i];
    return diff == 0;
  }

  void reset(char reason = 0) {
    if (handle) esp_ota_abort(handle);
    handle = 0;
    owner = BLE_HS_CONN_HANDLE_NONE;
    phase = reason ? 'E' : 'I';
    error = reason;
    target = nullptr;
    expected = received = 0;
    otaBuffered = 0;
    memset(digest, 0, sizeof(digest));
    busy.store(false);
  }

  void publish() {
    uint8_t out[40] = {2, uint8_t(phase), uint8_t(error), uint8_t(esp_ota_get_running_partition()->subtype)};
    memcpy(out + 4, &received, 4);
    memcpy(out + 8, (phase == 'I' || phase == 'T') ? runningDigest : digest, 32);
    status->setValue(out, sizeof(out));
  }

  void start(const uint8_t *p, size_t n, uint16_t conn) {
    if (owner != BLE_HS_CONN_HANDLE_NONE && owner != conn) return;
    if (n != 20) { if (owner == BLE_HS_CONN_HANDLE_NONE) reset('L'); return; }
    if (!authorized(p+4)) { if (owner == BLE_HS_CONN_HANDLE_NONE) reset('K'); return; }
    // Windows can retain the HID ACL when the updater process is killed.
    // A fresh authenticated START on that link explicitly restarts at byte 0.
    reset();
    expected = p[1] | (uint32_t(p[2]) << 8) | (uint32_t(p[3]) << 16);
    target = esp_ota_get_next_update_partition(nullptr);
    if (!target || expected < 256 || expected > target->size) { reset('L'); return; }
    if (esp_ota_begin(target, OTA_WITH_SEQUENTIAL_WRITES, &handle) != ESP_OK) { reset('B'); return; }
    owner = conn;
    phase = 'W';
  }

  void onWrite(BLECharacteristic *ch, ble_gap_conn_desc *desc) override {
    if (!desc || !desc->sec_state.encrypted || phase == 'C') return;
    handleWrite(ch, desc);
    busy.store(phase == 'W' || phase == 'V' || phase == 'C');
    publish();
  }

  void handleWrite(BLECharacteristic *ch, ble_gap_conn_desc *desc) {
    const uint8_t *p = ch->getData();
    const size_t n = ch->getLength();
    if (!n) return;
    if (phase == 'T') {
      if (ch != control || n != 17 || *p != 'F' || !authorized(p+1)) return;
      if (!trialPending.exchange(false)) return;
      if (esp_ota_mark_app_valid_cancel_rollback() != ESP_OK) rollBack();
      esp_timer_stop(trialTimer);
      phase = 'I';
      return;
    }
    if (ch == control && p[0] == 'S') { start(p, n, desc->conn_handle); return; }
    if (owner != desc->conn_handle) return;
    if (ch == data) {
      if (phase != 'W' || n <= 4) { reset('D'); return; }
      uint32_t offset;
      memcpy(&offset, p, 4);
      const size_t len = n - 4;
      // Write Without Response can race ahead of the device and be dropped.
      // Ignore duplicates and gaps; the host re-reads progress and resumes from
      // `received`, so a partial batch never aborts the whole transfer.
      if (offset != received) return;
      if (len > expected - received) { reset('D'); return; }
      if (otaBuffered + len > sizeof(otaBuffer) && !flushOta()) { reset('W'); return; }
      memcpy(otaBuffer + otaBuffered, p+4, len);
      otaBuffered += len;
      received += len;
      return;
    }
    if (n != 1) { reset('L'); return; }
    if (*p == 'A') { reset(); return; }
    if (*p == 'V' && phase == 'W' && received == expected) {
      if (!flushOta()) { reset('W'); return; }
      const auto result = esp_ota_end(handle);
      handle = 0;  // esp_ota_end releases it on both success and failure.
      if (result != ESP_OK || esp_partition_get_sha256(target, digest) != ESP_OK) { reset('V'); return; }
      phase = 'V';
      return;
    }
    if (*p == 'C' && phase == 'V') {
      if (esp_ota_set_boot_partition(target) != ESP_OK) { reset('C'); return; }
      phase = 'C';
      // The application loop normally disconnects and resets within 2 s.
      // Retain a timer fallback if the loop stalls during teardown.
      if (esp_timer_start_once(rebootTimer, 3000000) != ESP_OK) esp_restart();
      committed.store(true);
      return;
    }
    reset('P');
  }
};
