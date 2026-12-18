#pragma once

#include <cstdint>

// The producer can append during a send. prepare/finish have a single
// consumer; the pacer locks each queue operation, never the BLE send itself.
class Fa401NativeMotionQueue {
public:
  enum class Slot { empty, cancelled, send };
  struct Offer {
    uint8_t bytes[5]{};
    bool fresh = false, reserved = false;
  };
  void clear() { head_ = size_ = sentButtons_ = 0; }
  void setReserveLatest(bool enabled) { reserve_ = enabled; }
  bool push(const uint8_t (&bytes)[5]) {
    const unsigned tail = (head_ + size_ + capacity_ - 1) % capacity_;
    const bool same = size_ && segments_[tail].buttons == bytes[0];
    const bool motion = bytes[1] | bytes[2] | bytes[3] | bytes[4];
    if (!size_ && bytes[0] == sentButtons_ && !motion) return true;
    if (!same && size_ == capacity_) return false;
    Segment &s = segments_[same ? tail : (head_ + size_) % capacity_];
    if (!same) { s = {}; s.buttons = bytes[0]; ++size_; }
    if (motion) {
      if (reserve_) {
        s.promoteLatest();
        for (unsigned i = 0; i < 4; ++i) s.latest[i] = int8_t(bytes[i+1]);
        s.hasLatest = true;
      } else {
        for (unsigned i = 0; i < 4; ++i) s.axis[i] += int8_t(bytes[i+1]);
        s.hasFresh = true;
      }
    }
    return true;
  }
  Slot prepare(Offer &offer) {
    bool cancelled = false;
    while (size_) {
      Segment &s = segments_[head_];
      const bool buttonChange = s.buttons != sentButtons_;
      // Only a genuine older sample may justify holding the newest one.
      // Unsent HID range-clipping residuals do not have sample credit.
      if (!s.hasFresh || !s.hasDelta() || size_ > 1 || buttonChange) s.promoteLatest();
      if (buttonChange || s.hasDelta()) {
        offer.bytes[0] = s.buttons;
        for (unsigned i = 0; i < 4; ++i) {
          const auto d = s.axis[i];
          offer.bytes[i+1] = uint8_t(d > 127 ? 127 : (d < -127 ? -127 : d));
        }
        offer.reserved = s.hasLatest;
        offer.fresh = s.hasFresh;
        s.hasFresh = false; // Subsequent pushes can set their own credit.
        return Slot::send;
      }
      cancelled |= s.hasFresh;
      pop();
    }
    return cancelled ? Slot::cancelled : Slot::empty;
  }
  void finish(const Offer &offer, bool sent) {
    auto &s = segments_[head_];
    if (!sent) { s.hasFresh |= offer.fresh; return; }
    for (unsigned i = 0; i < 4; ++i) s.axis[i] -= int8_t(offer.bytes[i+1]);
    sentButtons_ = offer.bytes[0];
    if (!s.hasLatest && !s.hasFresh && !s.hasDelta()) pop();
  }
private:
  static constexpr unsigned capacity_ = 32;
  struct Segment {
    int64_t axis[4]{};
    int8_t latest[4]{};
    uint8_t buttons = 0;
    bool hasLatest = false, hasFresh = false;
    bool hasDelta() const { return axis[0] || axis[1] || axis[2] || axis[3]; }
    void promoteLatest() {
      if (!hasLatest) return;
      for (unsigned i = 0; i < 4; ++i) axis[i] += latest[i];
      hasFresh = true;
      hasLatest = false;
    }
  };
  Segment segments_[capacity_]{};
  unsigned head_ = 0, size_ = 0;
  uint8_t sentButtons_ = 0;
  bool reserve_ = false;
  void pop() { head_ = (head_ + 1) % capacity_; --size_; }
};

#ifdef ARDUINO_ARCH_ESP32
#include <atomic>
#include <esp_timer.h>
#include <freertos/FreeRTOS.h>
#include <freertos/semphr.h>
#include <freertos/task.h>

// The Arduino loop owns mode/link transitions and feeds decoded, relative
// mouse reports. Only the worker submits native notifications to NimBLE.
class Fa401NativePacer {
public:
  using Sender = bool (*)(const uint8_t (&)[5]);
  struct Stats {
    uint32_t source = 0, accepted = 0, skipped = 0, backpressure = 0;
    uint32_t lateSlots = 0, queueFull = 0;
    uint32_t emptySlots = 0, cancelledSlots = 0, reserved = 0;
  };

  bool begin(Sender send, uint32_t periodUs = 7500) {
    if (timer_) return true;
    if (!send || !periodUs) return false;
    sender_ = send;
    period_ = periodUs;
    gate_ = xSemaphoreCreateMutex();
    if (!gate_) return false;
    esp_timer_create_args_t config{};
    config.callback = timerTick;
    config.arg = this;
    config.dispatch_method = ESP_TIMER_TASK;
    config.name = "nativeMouse";
    config.skip_unhandled_events = true;
    if (esp_timer_create(&config, &timer_) != ESP_OK) {
      vSemaphoreDelete(gate_);
      gate_ = nullptr;
      return false;
    }
    if (xTaskCreatePinnedToCore(run, "nativeTx", 4096, this, 3, &worker_,
#if defined(CONFIG_FREERTOS_UNICORE) && CONFIG_FREERTOS_UNICORE
                                0
#else
                                1 - xPortGetCoreID()
#endif
                                ) != pdPASS) {
      esp_timer_delete(timer_);
      timer_ = nullptr;
      vSemaphoreDelete(gate_);
      gate_ = nullptr;
      return false;
    }
    return true;
  }

  bool setPeriodUs(uint32_t periodUs) {
    if (!timer_ || !periodUs) return false;
    xSemaphoreTake(gate_, portMAX_DELAY);
    const bool idle = !active_.load();
    if (idle) period_ = periodUs;
    xSemaphoreGive(gate_);
    return idle;
  }

  bool setReserveLatest(bool enabled) {
    if (!timer_) return false;
    xSemaphoreTake(gate_, portMAX_DELAY);
    const bool idle = !active_.load();
    if (idle) queue_.setReserveLatest(enabled);
    xSemaphoreGive(gate_);
    return idle;
  }

  // Call on the foreground task. Disable waits for an in-flight notify to
  // finish. On an explicit stop while connected, let the foreground HID
  // reset path synchronize the host's buttons after this barrier.
  void setActive(bool want) {
    if (!timer_ || active_.load() == want) return;
    xSemaphoreTake(gate_, portMAX_DELAY);
    if (!want) {
      active_.store(false);
      esp_timer_stop(timer_);
    }
    portENTER_CRITICAL(&lock_);
    queue_.clear();
    portEXIT_CRITICAL(&lock_);
    if (want) {
      epoch_ = esp_timer_get_time();
      lastSlot_ = 0;
      if (esp_timer_start_periodic(timer_, period_) == ESP_OK) active_.store(true);
    }
    xSemaphoreGive(gate_);
  }

  // A false result during an active connection means retry the same frame.
  // Button edges delimit motion segments, even when two edges arrive in one
  // slot. A segment's signed residual is kept until its notifications succeed.
  bool submit(const uint8_t (&bytes)[5]) {
    portENTER_CRITICAL(&lock_);
    if (!active_.load()) { portEXIT_CRITICAL(&lock_); return false; }
    const bool ok = queue_.push(bytes);
    if (ok) ++stats_.source;
    else ++stats_.queueFull;
    portEXIT_CRITICAL(&lock_);
    return ok;
  }
  Stats stats() {
    portENTER_CRITICAL(&lock_);
    const Stats current = stats_;
    portEXIT_CRITICAL(&lock_);
    return current;
  }
  void resetStats() {
    portENTER_CRITICAL(&lock_);
    stats_ = {};
    portEXIT_CRITICAL(&lock_);
  }

private:
  uint32_t period_ = 7500;
  Fa401NativeMotionQueue queue_;
  Stats stats_{};
  portMUX_TYPE lock_ = portMUX_INITIALIZER_UNLOCKED;
  SemaphoreHandle_t gate_ = nullptr;
  esp_timer_handle_t timer_ = nullptr;
  TaskHandle_t worker_ = nullptr;
  Sender sender_ = nullptr;
  std::atomic<bool> active_{false};
  int64_t epoch_ = 0, lastSlot_ = 0;

  static void timerTick(void *context) {
    // ESP_TIMER_TASK dispatch. Never call the BLE stack from this callback.
    xTaskNotifyGive(static_cast<Fa401NativePacer *>(context)->worker_);
  }
  static void run(void *context) {
    auto &self = *static_cast<Fa401NativePacer *>(context);
    for (;;) {
      ulTaskNotifyTake(pdTRUE, portMAX_DELAY);
      xSemaphoreTake(self.gate_, portMAX_DELAY);
      if (self.active_.load()) self.processSlot();
      xSemaphoreGive(self.gate_);
    }
  }
  void processSlot() {
    const int64_t elapsed = esp_timer_get_time() - epoch_, slot = elapsed / period_;
    if (slot <= lastSlot_) return; // notifications accumulated during preemption
    const uint32_t missed = uint32_t(slot - lastSlot_ - 1);
    lastSlot_ = slot;
    Fa401NativeMotionQueue::Offer offer;
    portENTER_CRITICAL(&lock_);
    // Count missed slots plus a current slot dispatched more than 2 ms late.
    stats_.lateSlots += missed + unsigned(elapsed % period_ > 2000);
    const auto result = queue_.prepare(offer);
    if (result != Fa401NativeMotionQueue::Slot::send) {
      ++stats_.skipped;
      if (result == Fa401NativeMotionQueue::Slot::cancelled) ++stats_.cancelledSlots;
      else ++stats_.emptySlots;
      portEXIT_CRITICAL(&lock_);
      return;
    }
    portEXIT_CRITICAL(&lock_);
    const bool sent = sender_(offer.bytes);
    portENTER_CRITICAL(&lock_);
    queue_.finish(offer, sent);
    if (sent) {
      ++stats_.accepted;
      if (offer.reserved) ++stats_.reserved;
    } else ++stats_.backpressure;
    portEXIT_CRITICAL(&lock_);
  }
};
#endif
