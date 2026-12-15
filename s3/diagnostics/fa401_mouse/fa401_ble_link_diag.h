#pragma once

#include <Arduino.h>
#include <atomic>
#include <host/ble_hs.h>
#include <host/ble_gap.h>

#ifdef FA401_BLE_HCI_CREDITS
#include <nimble/hci_common.h>

// IDF 5.5.5 diagnostic build only. Add -Wl,--wrap=ble_hs_hci_evt_process
// to compiler.c.elf.extra_flags. Inspect standard Number Of Completed Packets
// events before handing them, unmodified, to the existing NimBLE dispatcher.
namespace fa401_credits {
struct Counts {
  uint16_t handle = BLE_HS_CONN_HANDLE_NONE;
  uint32_t packets = 0, batches = 0, single = 0, doublet = 0, largest = 0, lastUs = 0;
};
inline portMUX_TYPE lock = portMUX_INITIALIZER_UNLOCKED;
inline Counts state;

inline void select(uint16_t handle) {
  portENTER_CRITICAL(&lock);
  state = {};
  state.handle = handle;
  portEXIT_CRITICAL(&lock);
}

inline void observe(const ble_hci_ev *event) {
  if (event->opcode != BLE_HCI_EVCODE_NUM_COMP_PKTS || event->length < 1 ||
      event->length != 1 + 4 * event->data[0]) return;
  for (unsigned i = 0; i < event->data[0]; ++i) {
    const uint8_t *entry = &event->data[1 + 4 * i];
    const uint16_t handle = entry[0] | uint16_t(entry[1]) << 8;
    const uint16_t count = entry[2] | uint16_t(entry[3]) << 8;
    if (!count) continue;
    const uint32_t when = micros();
    portENTER_CRITICAL(&lock);
    if (state.handle == handle) {
      state.packets += count;
      ++state.batches;
      state.single += count == 1;
      state.doublet += count == 2;
      if (count > state.largest) state.largest = count;
      state.lastUs = when;
    }
    portEXIT_CRITICAL(&lock);
  }
}

inline void report(uint16_t handle) {
  portENTER_CRITICAL(&lock);
  const Counts snapshot = state;
  portEXIT_CRITICAL(&lock);
  if (snapshot.handle != handle || handle == BLE_HS_CONN_HANDLE_NONE) return;
  Serial.printf("ble-acl: handle=%u packets=%lu batches=%lu one=%lu two=%lu largest=%lu last_us=%lu\n",
                handle, (unsigned long)snapshot.packets, (unsigned long)snapshot.batches,
                (unsigned long)snapshot.single, (unsigned long)snapshot.doublet,
                (unsigned long)snapshot.largest, (unsigned long)snapshot.lastUs);
}
}
extern "C" int __real_ble_hs_hci_evt_process(ble_hci_ev *);
extern "C" __attribute__((used, noinline)) inline int __wrap_ble_hs_hci_evt_process(ble_hci_ev *event) {
  fa401_credits::observe(event);
  return __real_ble_hs_hci_evt_process(event);
}
#endif

// PHY commands and readback run on the Arduino task. The NimBLE task only
// advances the connection generation and resets credit counters.
class Fa401BleLinkDiag {
public:
  void onConnect(uint16_t handle = BLE_HS_CONN_HANDLE_NONE) {
    generation.fetch_add(1);
#ifdef FA401_BLE_HCI_CREDITS
    fa401_credits::select(handle);
#else
    (void)handle;
#endif
  }

  void read(uint16_t handle) const {
    if (handle == BLE_HS_CONN_HANDLE_NONE) {
      Serial.println("ble-phy: disconnected");
      return;
    }
    uint8_t tx = 0, rx = 0;
    int8_t rssi = 127;  // HCI sentinel: RSSI unavailable.
    const int phyRc = ble_gap_read_le_phy(handle, &tx, &rx);
    const int rssiRc = ble_gap_conn_rssi(handle, &rssi);
    Serial.printf("ble-phy: handle=%u read_rc=%d tx=%u rx=%u rssi_rc=%d rssi=%d valid_rssi=%u\n",
                  handle, phyRc, tx, rx, rssiRc, int(rssi), rssiRc == 0 && rssi != 127);
#ifdef FA401_BLE_HCI_CREDITS
    fa401_credits::report(handle);
#endif
  }

  void request(uint16_t handle, unsigned mbps) {
    if (handle == BLE_HS_CONN_HANDLE_NONE || (mbps != 1 && mbps != 2)) {
      Serial.println("ble-phy: requires current connection and 1 or 2 Mbps");
      return;
    }
    const uint32_t epoch = generation.load();
#ifdef FA401_FAST_NATIVE_DEFAULT
    // A manual 1M/2M selection owns this connection, including commands
    // received before the first regular auto poll. A status query is read-only.
    resetPreferenceOnReconnect(epoch);
    preference.finished = true;
#endif
    if (!setPhy(handle, mbps)) {
      pendingHandle = handle;
      pendingGeneration = epoch;
      requestedAt = millis();
      remaining = 2;
    }
  }

#ifdef FA401_FAST_NATIVE_DEFAULT
  void pollDefaultPhy(uint16_t handle, bool ready) {
    const uint32_t epoch = generation.load();
    resetPreferenceOnReconnect(epoch);
    if (preference.finished) return;
    if (!ready || handle == BLE_HS_CONN_HANDLE_NONE) {
      preference.armed = false;
      preference.matches = 0;
      return;
    }
    const uint32_t now = millis();
    if (!preference.armed) {
      preference.armed = true;
      // Windows can select 2M during initial link procedures. Wait until
      // after encryption/subscription before reading the negotiated PHY.
      preference.nextAt = now + 2500;
      return;
    }
    if (int32_t(now - preference.nextAt) < 0) return;
    preference.nextAt = now + 2000;
    uint8_t tx = 0, rx = 0;
    const int rc = ble_gap_read_le_phy(handle, &tx, &rx);
    if (generation.load() != epoch) return;  // Disconnected during the HCI command.
    ++preference.reads;
    const bool matched = !rc && tx == 1 && rx == 1;
    preference.matches = matched ? preference.matches + 1 : 0;
    Serial.printf("ble-phy: auto read_rc=%d tx=%u rx=%u read=%u requests=%u\n",
                  rc, tx, rx, preference.reads, preference.requests);
    if (preference.matches >= 2) {
      preference.finished = true;
      Serial.println("ble-phy: auto 1M confirmed");
    } else if (preference.reads >= 8 || (!rc && !matched && preference.requests >= 3)) {
      preference.finished = true;
      Serial.println("ble-phy: auto 1M unconfirmed; retries exhausted");
    } else if (!rc && !matched) {
      ++preference.requests;
      setPhy(handle, 1);
    }
  }
#endif

  void poll(uint16_t handle) {
    if (!remaining) return;
    if (pendingHandle != handle || pendingGeneration != generation.load()) {
      remaining = 0;
      return;
    }
    if (millis() - requestedAt < (remaining == 2 ? 400u : 2000u)) return;
    --remaining;
    read(handle);  // A successful Set PHY command alone does not confirm 2M.
  }

private:
  static int setPhy(uint16_t handle, unsigned mbps) {
    const uint8_t mask = mbps == 2 ? BLE_GAP_LE_PHY_2M_MASK : BLE_GAP_LE_PHY_1M_MASK;
    const int rc = ble_gap_set_prefered_le_phy(handle, mask, mask, 0);
    Serial.printf("ble-phy: handle=%u requested=%u command_rc=%d\n", handle, mbps, rc);
    return rc;
  }

#ifdef FA401_FAST_NATIVE_DEFAULT
  struct Preference {
    uint32_t epoch = 0, nextAt = 0;
    uint8_t reads = 0, requests = 0, matches = 0;
    bool armed = false, finished = false;
  } preference;

  void resetPreferenceOnReconnect(uint32_t epoch) {
    if (preference.epoch == epoch) return;
    preference = {};
    preference.epoch = epoch;
  }
#endif
  std::atomic<uint32_t> generation{0};
  uint32_t requestedAt = 0, pendingGeneration = 0;
  uint16_t pendingHandle = BLE_HS_CONN_HANDLE_NONE;
  unsigned remaining = 0;
};
