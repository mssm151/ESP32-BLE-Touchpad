#include "fa401_config.h"
#include "fa401_power.h"
#include <Arduino.h>
#include <driver/gpio.h>
#include <driver/i2c_master.h>
#include <esp_sleep.h>
#ifdef CONFIG_PM_ENABLE
#include <esp_pm.h>
#endif
#if defined(SOC_USB_SERIAL_JTAG_SUPPORTED) && SOC_USB_SERIAL_JTAG_SUPPORTED
#include <driver/usb_serial_jtag.h>
#endif
#ifdef FA401_IRQ_BENCH
#include "fa401_wire_trace.h"
#include "fa401_fast_read.h"
#include "fa401_native_mouse_trial.h"
#include "fa401_native_pacer.h"
#ifdef FA401_ALLOW_MOTION_REPLAY
#include "fa401_motion_replay.h"
#endif
#endif

#ifdef FA401_BLE_MOUSE
#include "Fa401BleMouse.h"
Fa401BleMouse mouse;
#endif

#ifdef FA401_USB_PTP
#include "fa401_usb_ptp.h"
#include "fa401_precision.h"
#include <tusb.h>
Fa401UsbTouchpad usbTouchpad;
uint8_t reportedUsbMode = 0xFF;
#endif

struct WriteBitCheck {
  int number = 0, expected = -1, beforeClock = -1, early = -1, late = -1;
  bool waitForOne = false;
};

constexpr gpio_num_t kClock = GPIO_NUM_4;
constexpr gpio_num_t kData = GPIO_NUM_5;
constexpr gpio_num_t kInterrupt = GPIO_NUM_13;
#ifdef FA401_C_BATTERY
constexpr uint32_t kBootAwakeMs = 15000u;          // Keep USB-Serial awake right after boot for diagnostics.
constexpr uint32_t kIdleLightMs = 1500u;           // 1.5 s idle -> arm Light Sleep (GPIO13 LOW wakes immediately).
constexpr uint32_t kDeepSleepIdleMs = 900000u;     // 15 min connected idle on battery -> Deep Sleep
constexpr uint32_t kDeepSleepUnconnMs = 600000u;   // 10 min disconnected on battery -> Deep Sleep
uint32_t lastActivityMs = 0;
uint32_t disconnectedSinceMs = 0;
uint32_t serialHoldUntilMs = 0;
fa401_power::UsbSession usbSession;
#endif
#ifdef CONFIG_PM_ENABLE
esp_pm_lock_handle_t pmTouchLock = nullptr;
esp_pm_lock_handle_t pmNoSleepLock = nullptr;
bool pmNoSleepHeld = false;
bool lightSleepArmed = false;
bool pmUsbFast = false;
volatile bool irqLevelMode = false;
uint32_t diagLoops = 0;
uint32_t diagIrqWakes = 0;

struct PmCpuBoost {
  bool locked = false;
  PmCpuBoost() {
    if (pmTouchLock && esp_pm_lock_acquire(pmTouchLock) == ESP_OK) locked = true;
  }
  ~PmCpuBoost() {
    if (locked) esp_pm_lock_release(pmTouchLock);
  }
};

static void setLightSleepReady(bool ready) {
  if (ready == lightSleepArmed) return;
  if (ready) {
    // Only arm level-triggered GPIO13 light-sleep wakeup when INT is idle HIGH.
    if (gpio_get_level(kInterrupt) == 0) return;
    irqLevelMode = true;
    gpio_set_intr_type(kInterrupt, GPIO_INTR_LOW_LEVEL);
    gpio_wakeup_enable(kInterrupt, GPIO_INTR_LOW_LEVEL);
    esp_sleep_enable_gpio_wakeup();
    if (gpio_get_level(kInterrupt) == 0) {
      // Touch arrived during transition: revert to edge mode and stay awake.
      irqLevelMode = false;
      gpio_wakeup_disable(kInterrupt);
      esp_sleep_disable_wakeup_source(ESP_SLEEP_WAKEUP_GPIO);
      gpio_set_intr_type(kInterrupt, GPIO_INTR_NEGEDGE);
      gpio_intr_enable(kInterrupt);
      return;
    }
    lightSleepArmed = true;
    if (pmNoSleepLock && pmNoSleepHeld) {
      esp_pm_lock_release(pmNoSleepLock);
      pmNoSleepHeld = false;
    }
  } else {
    if (pmNoSleepLock && !pmNoSleepHeld) {
      esp_pm_lock_acquire(pmNoSleepLock);
      pmNoSleepHeld = true;
    }
    irqLevelMode = false;
    gpio_wakeup_disable(kInterrupt);
    esp_sleep_disable_wakeup_source(ESP_SLEEP_WAKEUP_GPIO);
    gpio_set_intr_type(kInterrupt, GPIO_INTR_NEGEDGE);
    gpio_intr_enable(kInterrupt);
    lightSleepArmed = false;
  }
}

static void configurePm(bool usbFast) {
  esp_pm_config_t pm = {};
#ifdef FA401_USB_PTP
  if (usbFast) {
    // USB host active: run the panel fast-read loop at full CPU speed and
    // suppress automatic Light Sleep. Restored to the battery profile when
    // the USB host suspends or the cable is unplugged.
    pm.max_freq_mhz = 240;
    pm.min_freq_mhz = 240;
    pm.light_sleep_enable = false;
  } else
#endif
  {
    pm.max_freq_mhz = 80;
    pm.min_freq_mhz = 10;
    pm.light_sleep_enable = true;
  }
  esp_pm_configure(&pm);
}
#endif
i2c_master_bus_handle_t bus = nullptr;
#ifdef FA401_BLE_MOUSE
i2c_master_dev_handle_t runtimeDevice = nullptr;
// 400 kHz is tried first for the 240 Hz mode; 100/50 kHz remain fallbacks.
constexpr unsigned kHardwareHz[] = {400000, 100000, 50000};
constexpr unsigned kHardwareModes = sizeof(kHardwareHz) / sizeof(kHardwareHz[0]);
unsigned hardwareIndex = 0;
#ifdef FA401_IRQ_BENCH
// Run the stock settings first. Change one timeout at a time, on an IRQ read.
unsigned irqPolicy = 0, irqTraces = 0;
bool nativeTrial = false;
bool hostSelectsMode = false, traceFrames = false, precisionFast = true;
char nativeReader = 'M';
bool nativePaced = false;
unsigned nativeLowUs = 4, nativeAddressUs = 16;
Fa401NativePacer pacer;
#ifdef FA401_ALLOW_MOTION_REPLAY
Fa401MotionReplay replay;
#endif
uint8_t latestNativeButtons = 0;
bool sendPacedPayload(const uint8_t (&bytes)[5]) { return mouse.sendPacedReport(bytes); }
bool nativePending = false;
uint8_t nativePayload[5] = {};
uint32_t nativeQueuedAt = 0;
uint32_t nativeDrops = 0;
bool deliverNativePayload() {
  return nativePaced ? pacer.submit(nativePayload) : mouse.tryNativeMouseReport(nativePayload);
}
StaticSemaphore_t touchSemStorage;
SemaphoreHandle_t touchSem;
portMUX_TYPE irqLock = portMUX_INITIALIZER_UNLOCKED;
uint32_t irqAtUs = 0, irqEdges = 0, previousIrq = 0;
void ARDUINO_ISR_ATTR touchIrqEdge() {
#ifdef CONFIG_PM_ENABLE
  // Prevent a level-triggered wake from storming before loop() restores edge mode.
  if (irqLevelMode) gpio_intr_disable(kInterrupt);
#endif
  portENTER_CRITICAL_ISR(&irqLock);
  irqAtUs = micros();
  ++irqEdges;
  portEXIT_CRITICAL_ISR(&irqLock);
  BaseType_t wake = pdFALSE;
  xSemaphoreGiveFromISR(touchSem, &wake);
  if (wake) portYIELD_FROM_ISR();
}
#endif
#endif

void status() {
  Serial.printf("FA401 probe | mode=%s | SCL4=%d SDA5=%d INT13=%d | internal pullups OFF\n",
                bus ? "I2C" : "passive", gpio_get_level(kClock),
                gpio_get_level(kData), gpio_get_level(kInterrupt));
}

// The host must explicitly enable the bus after fitting external pullups
// at verified logic levels. At boot there are no bus transactions.
void enableBus() {
  if (bus) return;
  i2c_master_bus_config_t config = {};
  config.i2c_port = I2C_NUM_0;
  config.sda_io_num = kData;
  config.scl_io_num = kClock;
  config.clk_source = I2C_CLK_SRC_DEFAULT;
  config.glitch_ignore_cnt = 7;
  config.flags.enable_internal_pullup = false;
  esp_err_t result = i2c_new_master_bus(&config, &bus);
  Serial.printf("enable: %s\n", esp_err_to_name(result));
}

#ifdef FA401_BLE_MOUSE
void releaseHardwareBus() {
  if (runtimeDevice) i2c_master_bus_rm_device(runtimeDevice);
  runtimeDevice = nullptr;
  if (bus) i2c_del_master_bus(bus);
  bus = nullptr;
  gpio_config_t pins = {};
  pins.pin_bit_mask = (1ULL << kClock) | (1ULL << kData);
  pins.mode = GPIO_MODE_INPUT;
  gpio_config(&pins);
  delay(2);
}

bool useHardwareClock(unsigned hz) {
  enableBus();
  if (!bus) return false;
  i2c_device_config_t config = {};
  config.dev_addr_length = I2C_ADDR_BIT_LEN_7;
  config.device_address = 0x15;
  config.scl_speed_hz = hz;
#ifdef FA401_IRQ_BENCH
  if (hz == 100000 && irqPolicy == 2) config.scl_wait_us = 12000;
#endif
  return i2c_master_bus_add_device(bus, &config, &runtimeDevice) == ESP_OK;
}
#endif

constexpr unsigned kHalfPeriodUs = 50;
constexpr unsigned kRiseTimeoutUs = 25000;

bool waitHigh(gpio_num_t pin, unsigned &elapsed, unsigned timeoutUs) {
  uint32_t start = micros();
  unsigned highSince = 0;
  bool wasHigh = false;
  const unsigned holdUs = timeoutUs > kRiseTimeoutUs ? 1000 : 0;
  do {
    elapsed = micros() - start;
    if (gpio_get_level(pin)) {
      if (!wasHigh) highSince = elapsed;
      if (elapsed - highSince >= holdUs) return true;
      wasHigh = true;
    } else {
      wasHigh = false;
      if (holdUs && elapsed > 1000) delay(1);
    }
  } while (elapsed < timeoutUs);
  return false;
}

bool idleLines() {
  return gpio_get_level(kClock) && gpio_get_level(kData);
}

void pulseClock(bool releaseAsInput) {
  if (bus) {
    Serial.println("pulse skipped: reset to passive mode first");
    return;
  }
  // SDA remains input-only throughout. Do not pulse an already busy bus.
  gpio_set_level(kClock, 1);
  gpio_set_direction(kClock, GPIO_MODE_INPUT_OUTPUT_OD);
  const uint32_t idleStart = micros();
  while (micros() - idleStart < 500) {
    if (!idleLines()) {
      gpio_set_direction(kClock, GPIO_MODE_INPUT);
      Serial.printf("pulse skipped: idle-low SCL=%d SDA=%d\n",
                    gpio_get_level(kClock), gpio_get_level(kData));
      return;
    }
  }

  gpio_set_level(kClock, 0);
  delayMicroseconds(kHalfPeriodUs);
  const int clockWhileDriven = gpio_get_level(kClock);
  const int dataWhileDriven = gpio_get_level(kData);
  const uint32_t start = micros();
  if (releaseAsInput) gpio_set_direction(kClock, GPIO_MODE_INPUT);
  else gpio_set_level(kClock, 1);

  int32_t firstHigh = -1, stableAt = -1, highSince = -1;
  bool sawDataLow = false, fellAgain = false;
  int level = 0;
  constexpr int32_t windowUs = 250000;
  int32_t elapsed;
  do {
    elapsed = micros() - start;
    level = gpio_get_level(kClock);
    if (level) {
      if (firstHigh < 0) firstHigh = elapsed;
      if (highSince < 0) highSince = elapsed;
      if (stableAt < 0 && elapsed - highSince >= 50) stableAt = elapsed;
    } else {
      if (highSince >= 0) fellAgain = true;
      highSince = -1;
    }
    if (!gpio_get_level(kData)) sawDataLow = true;
  } while (elapsed < windowUs);

  gpio_set_direction(kClock, GPIO_MODE_INPUT);
  gpio_set_level(kClock, 1);
  Serial.printf("pulse %s driven_SCL=%d driven_SDA=%d first_high_us=%ld "
                "held_50us_at_us=%ld fell_again=%d SDA_low_after=%d end_SCL=%d end_SDA=%d\n",
                releaseAsInput ? "input" : "od", clockWhileDriven, dataWhileDriven,
                (long)firstHigh, (long)stableAt, fellAgain, sawDataLow,
                level, gpio_get_level(kData));
}

void traceAddress(unsigned address, unsigned timeoutUs) {
  if (bus) {
    Serial.println("trace unavailable while hardware I2C is enabled; reset to passive mode");
    return;
  }
  if (!idleLines()) {
    Serial.printf("trace 0x%02X idle-low SCL=%d SDA=%d clocks=0 ack=unobserved\n",
                  address, gpio_get_level(kClock), gpio_get_level(kData));
    return;
  }

  // Preload released latches. Both GPIO inputs keep reading the physical lines.
  gpio_set_level(kClock, 1);
  gpio_set_level(kData, 1);
  gpio_set_direction(kClock, GPIO_MODE_INPUT_OUTPUT_OD);
  gpio_set_direction(kData, GPIO_MODE_INPUT_OUTPUT_OD);
  delayMicroseconds(kHalfPeriodUs);
  const uint8_t wireByte = address << 1;
  unsigned rises[9] = {};
  char samples[] = "---------";
  unsigned clocks = 0;
  unsigned lateDataRise = 0;
  int ackEarly = -1, ackLate = -1;
  const char *fault = nullptr;
  bool started = false;

  if (idleLines()) {
    gpio_set_level(kData, 0);  // START, then hold SDA while SCL is high.
    delayMicroseconds(kHalfPeriodUs);
    started = gpio_get_level(kClock) && !gpio_get_level(kData);
  }
  if (!started) fault = "START-not-observed";
  for (unsigned bit = 0; !fault && bit < 9; ++bit) {
    gpio_set_level(kClock, 0);
    delayMicroseconds(kHalfPeriodUs);
    if (gpio_get_level(kClock)) { fault = "SCL-wont-go-low"; break; }
    const bool release = bit == 8 || (wireByte & (0x80u >> bit));
    gpio_set_level(kData, release);
    if (release && bit < 8) {
      unsigned dataRise;
      if (!waitHigh(kData, dataRise, timeoutUs)) { fault = "SDA-wont-rise"; break; }
      if (dataRise > lateDataRise) lateDataRise = dataRise;
    }
    // The R/W bit was low. Give released SDA time to settle before the ACK clock.
    if (bit == 8) {
      if (lateDataRise >= 1000) delay(lateDataRise / 1000);
      delayMicroseconds(lateDataRise % 1000);
    }
    delayMicroseconds(kHalfPeriodUs);
    gpio_set_level(kClock, 1);
    if (!waitHigh(kClock, rises[bit], timeoutUs)) { fault = "SCL-rise-timeout"; break; }
    ++clocks;
    delayMicroseconds(kHalfPeriodUs / 2);
    if (!gpio_get_level(kClock)) { fault = "SCL-high-unstable"; break; }
    int level = gpio_get_level(kData);
    samples[bit] = '0' + level;
    if (bit < 8 && level != release) { fault = "address-bit-mismatch"; break; }
    if (bit == 8) ackEarly = level;
    delayMicroseconds(kHalfPeriodUs / 2);
    if (!gpio_get_level(kClock)) { fault = "SCL-high-unstable"; break; }
    if (bit == 8) ackLate = gpio_get_level(kData);
  }

  bool stopped = false;
  unsigned elapsed;
  if (started) {
    gpio_set_level(kClock, 0);
    delayMicroseconds(kHalfPeriodUs);
    if (!gpio_get_level(kClock)) {
      gpio_set_level(kData, 0);
      delayMicroseconds(kHalfPeriodUs);
      gpio_set_level(kClock, 1);
      if (waitHigh(kClock, elapsed, timeoutUs) && !gpio_get_level(kData)) {
        delayMicroseconds(kHalfPeriodUs);
        gpio_set_level(kData, 1);
        stopped = waitHigh(kData, elapsed, timeoutUs) && idleLines();
      }
    }
  }
  gpio_set_level(kClock, 1);
  gpio_set_level(kData, 1);
  gpio_set_direction(kClock, GPIO_MODE_INPUT);
  gpio_set_direction(kData, GPIO_MODE_INPUT);
  Serial.printf("trace 0x%02X write=0x%02X clocks=%u SDA=%s ack_samples=%d,%d "
                "fault=%s stop=%s idle=%d,%d SCL_rise_us=",
                address, wireByte, clocks, samples, ackEarly, ackLate,
                fault ? fault : "none", stopped ? "seen" : "unverified",
                gpio_get_level(kClock), gpio_get_level(kData));
  for (unsigned i = 0; i < clocks; ++i) Serial.printf("%s%u", i ? "," : "", rises[i]);
  Serial.println();
}

// Single-master software I2C. Clock is low between bits; the input remains
// enabled so the high phase starts only after the physical clock rises.
bool softBit(bool releaseData, int &sample, WriteBitCheck *check = nullptr);
const char *softWriteByte(uint8_t value, WriteBitCheck &check);

bool softBit(bool releaseData, int &sample, WriteBitCheck *check) {
  unsigned elapsed;
  gpio_set_level(kData, releaseData);
  delayMicroseconds(100);
  if (check) {
    if (check->waitForOne && releaseData) {
      waitHigh(kData, elapsed, 2000);
      delayMicroseconds(50);
    }
    check->beforeClock = gpio_get_level(kData);
    if (check->waitForOne && releaseData && !check->beforeClock) return false;
  }
  gpio_set_level(kClock, 1);
  if (!waitHigh(kClock, elapsed, kRiseTimeoutUs)) return false;
  if (check) check->early = gpio_get_level(kData);
  delayMicroseconds(50);
  if (!gpio_get_level(kClock)) return false;
  sample = gpio_get_level(kData);
  if (check) check->late = sample;
  gpio_set_level(kClock, 0);
  delayMicroseconds(50);
  return !gpio_get_level(kClock);
}

const char *softWriteByte(uint8_t value, WriteBitCheck &check) {
  int sample;
  check.number = 0;
  for (uint8_t mask = 0x80; mask; mask >>= 1) {
    bool bit = (value & mask) != 0;
    ++check.number;
    check.expected = bit;
    check.beforeClock = check.early = check.late = -1;
    if (!softBit(bit, sample, &check)) {
      if (check.waitForOne && bit && check.beforeClock == 0) return "SDA-low-before-clock";
      return "clock";
    }
    if (sample != bit) return "data-mismatch";
  }
  if (!softBit(true, sample)) return "clock";
  return sample ? "NACK" : nullptr;
}

void clearStalledRead() {
  if (bus || !gpio_get_level(kClock) || gpio_get_level(kData)) {
    Serial.println("clear: requires passive SCL=1 SDA=0");
    return;
  }
  gpio_set_level(kClock, 1);
  gpio_set_direction(kClock, GPIO_MODE_INPUT_OUTPUT_OD);
  unsigned elapsed, clocks = 0;
  while (clocks < 9 && !gpio_get_level(kData)) {
    gpio_set_level(kClock, 0);
    delayMicroseconds(100);
    if (gpio_get_level(kClock)) break;
    gpio_set_level(kClock, 1);
    if (!waitHigh(kClock, elapsed, kRiseTimeoutUs)) break;
    ++clocks;
    delayMicroseconds(100);
  }
  bool stopped = false;
  if (idleLines()) {
    gpio_set_level(kClock, 0);
    delayMicroseconds(100);
    gpio_set_level(kData, 0);
    gpio_set_direction(kData, GPIO_MODE_INPUT_OUTPUT_OD);
    delayMicroseconds(100);
    gpio_set_level(kClock, 1);
    if (waitHigh(kClock, elapsed, kRiseTimeoutUs)) {
      delayMicroseconds(100);
      gpio_set_level(kData, 1);
      stopped = waitHigh(kData, elapsed, kRiseTimeoutUs) && idleLines();
    }
    gpio_set_direction(kData, GPIO_MODE_INPUT);
    gpio_set_level(kData, 1);
  }
  gpio_set_direction(kClock, GPIO_MODE_INPUT);
  gpio_set_level(kClock, 1);
  Serial.printf("clear: clocks=%u stop=%d idle=%d,%d\n", clocks, stopped,
                gpio_get_level(kClock), gpio_get_level(kData));
}

void softDescriptor(unsigned address, unsigned reg, const String &mode) {
  if (bus || !idleLines()) {
    Serial.println("softread: need passive idle bus");
    return;
  }
  gpio_set_level(kClock, 1);
  gpio_set_level(kData, 1);
  gpio_set_direction(kClock, GPIO_MODE_INPUT_OUTPUT_OD);
  gpio_set_direction(kData, GPIO_MODE_INPUT_OUTPUT_OD);
  delayMicroseconds(100);
  unsigned elapsed;
  const char *stage = "start";
  const char *fault = idleLines() ? nullptr : "not-idle";
  const char *stages[] = {"addr-W", "reg-low", "reg-high", "addr-R"};
  const uint8_t bytes[] = {uint8_t(address << 1), uint8_t(reg), uint8_t(reg >> 8),
                           uint8_t((address << 1) | 1)};
  // ASUF1208's verified HID descriptor advertises 764 bytes at 0x0002.
  uint8_t descriptor[764] = {};
  const size_t length = reg == 0x0002 ? sizeof(descriptor) : 30;
  unsigned received = 0;
  WriteBitCheck check;
  check.waitForOne = mode.length() != 0;
  for (unsigned i = 0; !fault && i < sizeof(bytes); ++i) {
    if (i == 3) {
      stage = "repeated-start";
      if (mode == "split") {
        // Diagnostic control: end the pointer write, then begin a separate read.
        gpio_set_level(kData, 0);
        delayMicroseconds(100);
        gpio_set_level(kClock, 1);
        if (!waitHigh(kClock, elapsed, kRiseTimeoutUs)) { fault = "SCL-low-at-stop"; break; }
        delayMicroseconds(100);
        gpio_set_level(kData, 1);
        if (!waitHigh(kData, elapsed, kRiseTimeoutUs)) { fault = "SDA-low-at-stop"; break; }
        delay(1);
      }
      gpio_set_level(kData, 1);
      if (!waitHigh(kData, elapsed, kRiseTimeoutUs)) { fault = "SDA-low"; break; }
      if (check.waitForOne) delayMicroseconds(100);
      gpio_set_level(kClock, 1);
      if (!waitHigh(kClock, elapsed, kRiseTimeoutUs)) { fault = "SCL-low"; break; }
      delayMicroseconds(100);
      if (check.waitForOne && !idleLines()) { fault = "not-high-before-start"; break; }
    }
    if (i == 0 || i == 3) {
      gpio_set_level(kData, 0);
      delayMicroseconds(100);
      if (!gpio_get_level(kClock) || gpio_get_level(kData)) { fault = "bad-start"; break; }
      gpio_set_level(kClock, 0);
      delayMicroseconds(100);
    }
    stage = stages[i];
    fault = softWriteByte(bytes[i], check);
  }
  if (!fault) stage = "data";
  while (!fault && received < length) {
    int sample;
    uint8_t value = 0;
    for (unsigned bit = 0; bit < 8; ++bit) {
      if (!softBit(true, sample)) { fault = "clock"; break; }
      value = (value << 1) | sample;
    }
    if (fault) break;
    descriptor[received++] = value;
    bool last = received == length;
    if (!softBit(last, sample) || sample != last) fault = "master-ACK-bit";
  }
  gpio_set_level(kClock, 0);
  delayMicroseconds(100);
  gpio_set_level(kData, 0);
  delayMicroseconds(100);
  gpio_set_level(kClock, 1);
  bool stopped = waitHigh(kClock, elapsed, kRiseTimeoutUs);
  delayMicroseconds(100);
  gpio_set_level(kData, 1);
  stopped = stopped && waitHigh(kData, elapsed, kRiseTimeoutUs) && idleLines();
  gpio_set_direction(kClock, GPIO_MODE_INPUT);
  gpio_set_direction(kData, GPIO_MODE_INPUT);
  Serial.printf("softread: stage=%s result=%s stop=%d bytes=%u", stage,
                fault ? fault : "complete", stopped, received);
  for (unsigned i = 0; i < received; ++i) Serial.printf(" %02X", descriptor[i]);
  if (fault && stage == stages[3] && strcmp(fault, "NACK") != 0) {
    Serial.printf(" tx_bit=%d expected=%d low_phase=%d high_early=%d high_late=%d",
                  check.number, check.expected, check.beforeClock, check.early, check.late);
  }
  Serial.println();
}

void readDescriptor(unsigned address, unsigned reg, unsigned speedHz) {
  i2c_device_config_t config = {};
  config.dev_addr_length = I2C_ADDR_BIT_LEN_7;
  config.device_address = address;
  config.scl_speed_hz = speedHz;
  i2c_master_dev_handle_t device = nullptr;
  esp_err_t result = i2c_master_bus_add_device(bus, &config, &device);
  uint8_t pointer[] = {uint8_t(reg), uint8_t(reg >> 8)};
  uint8_t descriptor[30] = {};
  if (result == ESP_OK) {
    result = i2c_master_transmit_receive(device, pointer, sizeof(pointer),
                                         descriptor, sizeof(descriptor), 500);
    i2c_master_bus_rm_device(device);
  }
  Serial.printf("read: %s", esp_err_to_name(result));
  if (result == ESP_OK) {
    for (uint8_t value : descriptor) Serial.printf(" %02X", value);
    if (descriptor[0] == 30 && descriptor[1] == 0 &&
        descriptor[2] == 0 && descriptor[3] == 1)
      Serial.print(" (HID-I2C v1.00 header)");
  }
  Serial.println();
}

// Runtime transfers for the verified 2808:0218 descriptor. Each call ends
// with STOP, including command writes followed by a separate feature read.
// Shorten only the data and master ACK clocks of a read. Address and command
// timing stay conservative; released SCL must still reach a physical high.
bool padReadBit(bool releaseData, int &sample, unsigned settleUs) {
  if (!settleUs) return softBit(releaseData, sample);
  gpio_set_level(kData, releaseData);
  delayMicroseconds(settleUs);
  gpio_set_level(kClock, 1);
  unsigned elapsed;
  if (!waitHigh(kClock, elapsed, kRiseTimeoutUs)) return false;
  delayMicroseconds(settleUs);
  if (!gpio_get_level(kClock)) return false;
  sample = gpio_get_level(kData);
  gpio_set_level(kClock, 0);
  delayMicroseconds(2);
  return !gpio_get_level(kClock);
}

const char *padTransfer(const uint8_t *payload, uint8_t *reply, size_t length, unsigned settleUs = 0, bool framed = false);
const char *padTransfer(const uint8_t *payload, uint8_t *reply, size_t length, unsigned settleUs, bool framed) {
#ifdef FA401_BLE_MOUSE
  if (runtimeDevice) {
    const esp_err_t result = reply ? i2c_master_receive(runtimeDevice, reply, length, 30)
                                   : i2c_master_transmit(runtimeDevice, payload, length, 30);
    return result == ESP_OK ? nullptr : esp_err_to_name(result);
  }
#endif
  if (bus || !idleLines()) return "bus-busy";
  gpio_set_level(kClock, 1);
  gpio_set_level(kData, 1);
  gpio_set_direction(kClock, GPIO_MODE_INPUT_OUTPUT_OD);
  gpio_set_direction(kData, GPIO_MODE_INPUT_OUTPUT_OD);
  delayMicroseconds(100);
  gpio_set_level(kData, 0);
  delayMicroseconds(100);
  const char *fault = gpio_get_level(kClock) && !gpio_get_level(kData) ? nullptr : "start";
  gpio_set_level(kClock, 0);
  delayMicroseconds(100);
  WriteBitCheck check;
  check.waitForOne = true;
  if (!fault) fault = softWriteByte(reply ? 0x2B : 0x2A, check);
  for (size_t i = 0; !fault && i < length; ++i) {
    if (!reply) {
      fault = softWriteByte(payload[i], check);
      continue;
    }
    uint8_t value = 0;
    int sample;
    for (int bit = 0; bit < 8; ++bit) {
      if (!padReadBit(true, sample, settleUs)) { fault = "data-clock"; break; }
      value = (value << 1) | sample;
    }
    if (fault) break;
    reply[i] = value;
    if (framed && i == 1) {
      const size_t declared = reply[0] | size_t(reply[1]) << 8;
      if (declared <= length) length = declared < 2 ? 2 : declared;
    }
    bool last = i + 1 == length;
    if (!padReadBit(last, sample, settleUs) || sample != last) fault = "master-ACK";
  }
  gpio_set_level(kClock, 0);
  delayMicroseconds(100);
  gpio_set_level(kData, 0);
  delayMicroseconds(100);
  gpio_set_level(kClock, 1);
  unsigned elapsed;
  bool stopped = waitHigh(kClock, elapsed, kRiseTimeoutUs);
  delayMicroseconds(100);
  gpio_set_level(kData, 1);
  stopped = stopped && waitHigh(kData, elapsed, kRiseTimeoutUs) && idleLines();
  gpio_set_direction(kClock, GPIO_MODE_INPUT);
  gpio_set_direction(kData, GPIO_MODE_INPUT);
  return fault ? fault : (stopped ? nullptr : "stop");
}

bool watching = false;

// USB transport for the virtual Precision Touchpad driver. The host link
// sends 'u' to take over; 'U' returns the panel to the Bluetooth HID path.
// Frames are self-delimiting so the console text on the same CDC port can be
// ignored by the receiver.
bool usbStream = false;
uint32_t usbStreamPing = 0;

uint8_t streamCrc8(const uint8_t *data, size_t length) {
  uint8_t crc = 0;
  for (size_t i = 0; i < length; ++i) {
    crc ^= data[i];
    for (int bit = 0; bit < 8; ++bit)
      crc = (crc & 0x80) ? uint8_t((crc << 1) ^ 0x07) : uint8_t(crc << 1);
  }
  return crc;
}

void sendUsbScan(const fa401_ptp::Scan &scan) {
  // AA 55 | version | count | time(2) | buttons | reserved | 5 * 5 contacts | CRC8
  if (Serial.availableForWrite() < 34) return;
  uint8_t frame[34] = {0xAA, 0x55, 1, scan.count,
                       uint8_t(scan.time), uint8_t(scan.time >> 8),
                       scan.buttons, 0};
  memcpy(frame + 8, scan.contacts, sizeof(scan.contacts));
  frame[33] = streamCrc8(frame, 33);
  Serial.write(frame, sizeof(frame));
}

#ifdef FA401_USB_PTP
// 49-byte PTP input payload (no report ID): five 9-byte contacts, scan time,
// contact count, button. Contact = flags, 32-bit ID, X, Y.
void sendUsbPtp(const fa401_ptp::Scan &scan) {
  if (usbTouchpad.inputMode() != 3) return;
  uint8_t report[49] = {};
  for (unsigned i = 0; i < FA401_PTP_MAX_CONTACTS; ++i) {
    if (i >= scan.count) continue;
    const uint8_t *source = scan.contacts[i];
    uint8_t *slot = report + i * 9;
    slot[0] = source[0] & 0x03;             // confidence, tip
    // Panel IDs start at 0. Always offset by one so every active contact has
    // a distinct non-zero 32-bit Contact ID; reusing i+1 for panel id 0 made
    // contacts 0 and 1 share ID 1, which breaks Windows multi-finger gestures.
    slot[1] = uint8_t((source[0] >> 4) + 1); // contact ID, little endian
    slot[5] = source[1];
    slot[6] = source[2];
    slot[7] = source[3];
    slot[8] = source[4];
  }
  report[45] = uint8_t(scan.time);
  report[46] = uint8_t(scan.time >> 8);
  report[47] = scan.count;
  report[48] = uint8_t(scan.buttons & 1);
  if (!usbTouchpad.send(report, sizeof(report))) {
    static uint32_t lastFail = 0;
    if (millis() - lastFail > 1000) {
      lastFail = millis();
      Serial.println("usb-ptp: send failed");
    }
  }
}
#endif

#ifdef FA401_BLE_MOUSE
// Check exactly as many data bytes as an IRQ read, using known descriptor
// bytes. Reset/feature transactions continue to use the original timing.
#ifdef FA401_IRQ_BENCH
constexpr unsigned kFastLowUs[] = {1, 2, 3, 4};
constexpr unsigned kFastProfiles = sizeof(kFastLowUs) / sizeof(kFastLowUs[0]);
constexpr unsigned kReadSettleUs[] = {2, 3, 5, 8, 2, 8, 20, 0};
#else
constexpr unsigned kReadSettleUs[] = {2, 8, 20, 0};
#endif
constexpr unsigned kSlowProfile = sizeof(kReadSettleUs) / sizeof(kReadSettleUs[0]) - 1;
unsigned readProfile = 0;
bool readTimingSelected = false;
unsigned malformedStreak = 0;
unsigned inputFaultStreak = 0;

const char *readInput52(uint8_t *bytes) {
#ifdef FA401_IRQ_BENCH
  if (!runtimeDevice && readProfile < kFastProfiles)
    return fa401_fast::read52(bytes, kFastLowUs[readProfile], kReadSettleUs[readProfile]);
#endif
  return padTransfer(nullptr, bytes, 52, kReadSettleUs[readProfile]);
}

void selectReadTiming() {
  if (readTimingSelected) return;
  static const uint8_t expected[] = {
    0x05,0x01,0x09,0x02,0xA1,0x01,0x85,0x01,0x09,0x01,0xA1,0x00,0x05,0x09,0x19,0x01,
    0x29,0x02,0x15,0x00,0x25,0x01,0x75,0x01,0x95,0x02,0x81,0x02,0x95,0x06,0x81,0x03,
    0x05,0x01,0x09,0x30,0x09,0x31,0x09,0x38,0x15,0x81,0x25,0x7F,0x75,0x08,0x95,0x03,
    0x81,0x06,0xC0,0xC0
  };
  static_assert(sizeof(expected) == 52, "match a full touch report");
  const uint8_t pointer[] = {2, 0};
  while (hardwareIndex < kHardwareModes || readProfile <= kSlowProfile) {
    const bool hardware = hardwareIndex < kHardwareModes;
    const bool available = !hardware || useHardwareClock(kHardwareHz[hardwareIndex]);
    unsigned matches = 0;
    uint32_t totalUs = 0;
    const char *fault = available ? nullptr : "controller";
    for (; !fault && matches < 3; ++matches) {
      fault = padTransfer(pointer, nullptr, sizeof(pointer));
      if (fault) break;
      delay(1);
      uint8_t data[sizeof(expected)];
#ifdef FA401_IRQ_BENCH
      const bool trace = hardware && hardwareIndex == 0 && matches == 2 && fa401TraceBegin();
#endif
      const uint32_t start = micros();
      fault = readInput52(data);
      totalUs += micros() - start;
#ifdef FA401_IRQ_BENCH
      if (trace) {
        fa401TraceEnd();
        Serial.printf("trace-context descriptor hz=100000 result=%s\n", fault ? fault : "ok");
      }
#endif
      if (!fault && memcmp(data, expected, sizeof(data))) fault = "data-mismatch";
      if (fault) break;
    }
    const char *timingName = hardware ? "hw_hz" : "settle_us";
#ifdef FA401_IRQ_BENCH
    if (!hardware && readProfile < kFastProfiles) timingName = "fast_high_us";
#endif
    Serial.printf("read52: %s=%u verified=%u/3 mean_us=%lu result=%s\n", timingName,
                  hardware ? kHardwareHz[hardwareIndex] : kReadSettleUs[readProfile],
                  matches, matches == 3 ? (unsigned long)(totalUs / 3) : 0UL,
                  fault ? fault : "ok");
    if (matches == 3) {
      // Mode setup uses the proven slow transactions. Attach the controller
      // again only after the last SET_REPORT and use it for IRQ reads.
      if (hardware) releaseHardwareBus();
      break;
    }
#ifdef FA401_IRQ_BENCH
    if (available && hardware && hardwareIndex == 0) {
      releaseHardwareBus();
      Serial.println("bench: descriptor check failed; one bounded 100 kHz input trial");
      break;
    }
#endif
    if (hardware) {
      releaseHardwareBus();
      ++hardwareIndex;
    } else {
      ++readProfile;
    }
    if (gpio_get_level(kClock) && !gpio_get_level(kData)) clearStalledRead();
  }
  if (readProfile > kSlowProfile) readProfile = kSlowProfile;
  readTimingSelected = true;
}

void recoverInput() {
  if (runtimeDevice) {
    releaseHardwareBus();
    ++hardwareIndex;
  } else if (readProfile < kSlowProfile) {
    ++readProfile;
  }
  readTimingSelected = false;
  malformedStreak = 0;
  inputFaultStreak = 0;
#ifdef FA401_C_BATTERY
  lastActivityMs = millis();
#endif
  watching = false;
  mouse.reset();
}
#endif

bool padWrite(const char *name, const uint8_t *payload, size_t length) {
  const char *fault = padTransfer(payload, nullptr, length);
  if (fault) Serial.printf("init error: %s %s\n", name, fault);
  return !fault;
}

void startTouchWatch() {
#ifdef CONFIG_PM_ENABLE
  PmCpuBoost cpuBoost;
#endif
  watching = false;
#ifdef FA401_BLE_MOUSE
  // A prior initialization may have failed after selecting a hardware clock.
  if (runtimeDevice) recoverInput();
#endif
  if (!bus && gpio_get_level(kClock) && !gpio_get_level(kData)) clearStalledRead();
  const uint8_t on[] = {5, 0, 0, 8};
  const uint8_t reset[] = {5, 0, 0, 1};
  uint8_t setMode[] = {5, 0, 0x33, 3, 6, 0, 4, 0, 3, 3};
#ifdef FA401_IRQ_BENCH
  if (nativeTrial) setMode[9] = 0;
#endif
  const uint8_t getMode[] = {5, 0, 0x33, 2, 6, 0};
  if (!padWrite("power", on, sizeof(on))) return;
  delay(60);
  if (!padWrite("reset", reset, sizeof(reset))) return;
  uint32_t start = millis();
  while (gpio_get_level(kInterrupt) && millis() - start < 1200) delay(1);
  const bool resetIrq = gpio_get_level(kInterrupt) == 0;
  uint8_t resetReply[2] = {};
  const char *fault = padTransfer(nullptr, resetReply, sizeof(resetReply));
  Serial.printf("reset: irq=%d reply=%02X %02X %s\n", resetIrq, resetReply[0], resetReply[1],
                fault ? fault : "OK");
  if (fault || resetReply[0] || resetReply[1]) { Serial.println("init error: reset reply"); return; }
  if (!padWrite("power-after-reset", on, sizeof(on))) return;
  delay(60);
#ifdef FA401_BLE_MOUSE
#ifdef FA401_IRQ_BENCH
  if (!nativeTrial && !(hostSelectsMode && precisionFast)) {
    // PTP path: the panel stretches the hardware I2C clock to ~17 us/bit,
    // so 52-byte reads fall to ~80 Hz. Software fast timing reaches ~170 Hz.
    hardwareIndex = kHardwareModes;
    readProfile = 0;
    selectReadTiming();
  }
#else
  selectReadTiming();
#endif
#endif
  if (!padWrite("set-mode", setMode, sizeof(setMode))) return;
  delay(10);
  if (!padWrite("get-mode", getMode, sizeof(getMode))) return;
  uint8_t mode[4] = {};
  delay(1);
  fault = padTransfer(nullptr, mode, sizeof(mode));
  Serial.printf("mode: %02X %02X %02X %02X %s\n", mode[0], mode[1], mode[2], mode[3], fault ? fault : "OK");
  if (!fault && memcmp(mode, setMode+6, 4)) {
    const uint8_t dataRegister[] = {6, 0};
    if (!padWrite("data-register", dataRegister, sizeof(dataRegister))) return;
    delay(1);
    fault = padTransfer(nullptr, mode, sizeof(mode));
    Serial.printf("mode register: %02X %02X %02X %02X %s\n",
                  mode[0], mode[1], mode[2], mode[3], fault ? fault : "OK");
  }
  if (fault || memcmp(mode, setMode+6, 4)) {
    // Some panels do not retain a GET_REPORT result across STOP. Leave the
    // last operation as SET_REPORT; an actual 0x04 input verifies the mode.
    if (!padWrite("set-mode-for-input", setMode, sizeof(setMode))) return;
    Serial.printf("mode unverified: check for input report %02X\n", setMode[9] ? 4 : 1);
  }
#ifdef FA401_BLE_MOUSE
  if (hardwareIndex < kHardwareModes && !useHardwareClock(kHardwareHz[hardwareIndex])) {
    releaseHardwareBus();
    ++hardwareIndex;
    readTimingSelected = false;
    return;
  }
#endif
  watching = true;
  Serial.println("watch ready");
}

void touchFrame() {
#ifdef CONFIG_PM_ENABLE
  PmCpuBoost cpuBoost;
#endif
  uint8_t frame[52] = {};
#ifdef FA401_BLE_MOUSE
#ifdef FA401_IRQ_BENCH
  const bool test100 = !nativeTrial && runtimeDevice && hardwareIndex == 0;
  uint32_t edge, edgeAt;
  portENTER_CRITICAL(&irqLock);
  edge = irqEdges;
  edgeAt = irqAtUs;
  portEXIT_CRITICAL(&irqLock);
  const bool freshEdge = edge && edge != previousIrq;
  previousIrq = edge;
  const bool trace = test100 && irqTraces < 16 && fa401TraceBegin();
  if (trace) ++irqTraces;
  const int timeoutMs = irqPolicy ? 90 : 30;
  const uint32_t started = micros();
  const char *fault = nullptr;
  if (test100) {
    const esp_err_t result = i2c_master_receive(runtimeDevice, frame, sizeof(frame), timeoutMs);
    if (result != ESP_OK) fault = esp_err_to_name(result);
  } else if (nativeTrial && nativeReader == 'H' && runtimeDevice) {
    fault = padTransfer(nullptr, frame, 7);
  } else if (nativeTrial && nativeReader == 'K') {
    // Zero address override reuses the data clock (low 1 us, high 8 us).
    // The open-drain reader still checks physical SCL, address bits and ACKs.
    unsigned received;
    fault = fa401_fast::readReport(frame, 7, received, 1, 8, 0);
    if (!fault && received && !fa401NativeMousePayload(frame, received, nativePayload))
      fault = "fast-native-payload";
  } else if (nativeTrial && nativeReader == 'N') {
    unsigned received;
    fault = fa401_fast::readReport(frame, sizeof(frame), received, nativeLowUs, 8, nativeAddressUs);
  } else if (nativeTrial) fault = padTransfer(nullptr, frame, sizeof(frame), 8, true);
  else if (hostSelectsMode && precisionFast) {
    unsigned received;
    fault = fa401_fast::readReport(frame, sizeof(frame), received, 2, 4, 16);
  }
  else fault = readInput52(frame);
  const uint32_t readUs = micros() - started;
  const bool report = fault || irqTraces == 1;
  if (trace) fa401TraceEnd(report);
  if (test100 && ((trace && report) || fault)) {
    Serial.printf("trace-context irq edge=%lu fresh=%d edge_to_call_us=%ld timeout_ms=%d stretch_us=%s call_us=%lu result=%s header=%02X%02X%02X\n",
                  (unsigned long)edge, freshEdge, freshEdge ? (long)(started-edgeAt) : -1L, timeoutMs,
                  irqPolicy == 2 ? "12000" : "default", (unsigned long)readUs, fault ? fault : "ok",
                  frame[0], frame[1], frame[2]);
  }
  if (test100 && fault && irqPolicy < 2) {
    mouse.reset();
    ++irqPolicy;
    irqTraces = 0;
    if (irqPolicy == 2) {
      releaseHardwareBus();
      if (!useHardwareClock(kHardwareHz[0])) {
        releaseHardwareBus();
        ++hardwareIndex;
        readTimingSelected = watching = false;
      }
    }
    return;
  }
#else
  const uint32_t started = micros();
  const char *fault = padTransfer(nullptr, frame, sizeof(frame), kReadSettleUs[readProfile]);
  const uint32_t readUs = micros() - started;
#endif
#else
  const char *fault = padTransfer(nullptr, frame, sizeof(frame));
#endif
  if (fault) {
#ifdef FA401_BLE_MOUSE
    Serial.printf("watch error: %s streak=%u\n", fault, ++inputFaultStreak);
#ifdef FA401_IRQ_BENCH
    if (!nativeTrial && hostSelectsMode && precisionFast && inputFaultStreak>=3) {
      precisionFast=false;
      recoverInput();
      return;
    }
    if (nativeTrial && nativeReader != 'M' && inputFaultStreak >= 3) {
      if (bus) releaseHardwareBus();
      hardwareIndex = kHardwareModes;
      nativeReader = (nativeReader == 'H' || nativeReader == 'K') ? 'N' : 'M';
      inputFaultStreak = 0;
      Serial.printf("native: transport fallback=%c\n", nativeReader);
      return;
    }
#endif
    if (inputFaultStreak < 3) {
      if (!bus && gpio_get_level(kClock) && !gpio_get_level(kData)) clearStalledRead();
      mouse.reset();
      delay(1);
      return;
    }
    recoverInput();
#else
    Serial.printf("watch error: %s\n", fault);
    watching = false;
#endif
    return;
  }
  unsigned length = frame[0] | (frame[1] << 8);
#ifdef FA401_BLE_MOUSE
  // A single empty input can follow a reset or a pending interrupt.
  if (!length) return;
#ifdef FA401_IRQ_BENCH
  if (nativeTrial) {
    static uint32_t beganUs = 0, lastUs = 0, totalUs = 0, edgesSeen = 0, moving = 0, wakeUs = 0;
    static uint32_t firstEdge = 0, firstEdgeAt = 0;
    static char blockReader = 0;
    static unsigned count = 0, unexpected = 0;
    if (!fa401NativeMousePayload(frame, length, nativePayload)) {
      if (++unexpected <= 4) Serial.printf("native: unexpected len=%u id=%02X\n", length, frame[2]);
      return;
    }
    inputFaultStreak = malformedStreak = 0;
    latestNativeButtons = nativePayload[0];
    nativePending = !deliverNativePayload();
    if (nativePending) nativeQueuedAt = millis();
    const uint32_t now = micros();
    if (!count || now - lastUs > 100000 || blockReader != nativeReader) {
      count = 0;
      beganUs = now;
      firstEdge = edge;
      firstEdgeAt = edgeAt;
      blockReader = nativeReader;
      totalUs = edgesSeen = moving = wakeUs = 0;
    }
    lastUs = now;
    totalUs += readUs;
    edgesSeen += freshEdge;
    if (freshEdge) wakeUs += started-edgeAt;
    moving += !!(frame[4] || frame[5]);
    if (++count == 64) {
      // A nonzero span requires one consecutive physical IRQ per valid report.
      const uint32_t irqSpan = edgesSeen == count && edge - firstEdge == count - 1 ? edgeAt - firstEdgeAt : 0;
      Serial.printf("native: intervals=63 span_us=%lu mean_read_us=%lu fresh_irq=%lu motion=%lu transport=%c dropped_total=%lu mean_wake_us=%lu irq_span_us=%lu\n",
                    (unsigned long)(now-beganUs), (unsigned long)(totalUs/count),
                    (unsigned long)edgesSeen, (unsigned long)moving, nativeReader, (unsigned long)nativeDrops,
                    (unsigned long)(edgesSeen ? wakeUs/edgesSeen : 0), (unsigned long)irqSpan);
      count = 0;
      if (nativePaced) {
        const auto stats = pacer.stats();
        Serial.printf("pace: source=%lu sent=%lu empty=%lu busy=%lu late=%lu full=%lu cancel=%lu reserve=%lu\n",
                      (unsigned long)stats.source, (unsigned long)stats.accepted, (unsigned long)stats.skipped,
                      (unsigned long)stats.backpressure, (unsigned long)stats.lateSlots, (unsigned long)stats.queueFull,
                      (unsigned long)stats.cancelledSlots, (unsigned long)stats.reserved);
#ifdef FA401_BLE_HCI_CREDITS
        static unsigned blocks = 0;
        if (++blocks % 8 == 0) mouse.reportCredits();
#endif
      }
    }
    return;
  }
#endif
  bool valid = length == sizeof(frame) && frame[2] == 4 && frame[30] <= 5;
  uint16_t ids = 0;
  for (unsigned i = 0; valid && i < frame[30]; ++i) {
    const uint8_t *slot = frame + 3 + 5 * i;
    if ((slot[0] & 3) != 3) continue;
    const uint16_t id = 1u << (slot[0] >> 4);
    valid = !(ids & id) && (slot[1] | slot[2] << 8) <= 4010 && (slot[3] | slot[4] << 8) <= 2443;
    ids |= id;
  }
  if (!valid) {
    if (++malformedStreak >= 2) {
      precisionFast=false;
      Serial.printf("input: invalid reports len=%u id=%u; retry slower\n", length, frame[2]);
      recoverInput();
    }
    return;
  }
  malformedStreak = 0;
  inputFaultStreak = 0;
#ifdef FA401_C_BATTERY
  lastActivityMs = millis();
#endif
#ifdef FA401_USB_PTP
  // On ESP32-S3 OTG without VBUS sensing, unplugging the cable triggers USB
  // suspend rather than unmount, so tud_mounted() stays true until reboot.
  // usbTouchpad.ready() checks tud_ready() (mounted && !suspended) && mode == 3.
  static bool wasUsbPtp = false;
  const bool useUsbPtp = usbTouchpad.ready();
  if (useUsbPtp != wasUsbPtp) {
    wasUsbPtp = useUsbPtp;
    mouse.reset();
  }
  if (useUsbPtp) {
    fa401_ptp::Scan scan;
    if (fa401_ptp::decode(frame, length, scan)) {
      scan.time = uint16_t(micros() / 100);
      sendUsbPtp(scan);
    }
  } else
#endif
  if (usbStream) {
    fa401_ptp::Scan scan;
    if (fa401_ptp::decode(frame, length, scan)) {
      // 100 µs units, the unit the Precision Touchpad scan-time field wants.
      scan.time = uint16_t(micros() / 100);
      sendUsbScan(scan);
    }
  } else {
    mouse.frame(frame, length);
  }
  if (traceFrames && Serial.availableForWrite() >= 124) {
    static const char hex[]="0123456789ABCDEF";
    char line[128];
    const unsigned start=snprintf(line,sizeof(line),"frame %lu ",(unsigned long)millis());
    for (unsigned i=0; i<52; ++i) {
      line[start+2*i]=hex[frame[i]>>4];
      line[start+2*i+1]=hex[frame[i]&15];
    }
    line[start+104]='\n';
    Serial.write((const uint8_t*)line,start+105);
  }
  static unsigned intervals = 0;
  static uint32_t lastUs = 0, spanUs = 0, readsUs = 0, maxGapUs = 0, firstQueued = 0;
  const uint32_t now = micros(), gap = now - lastUs;
#ifdef FA401_IRQ_BENCH
  if (trace) {
    // End the measurement window around instrumented reads and serial prints.
    lastUs = 0;
    intervals = spanUs = readsUs = maxGapUs = 0;
    firstQueued = mouse.queuedNotifications();
    return;
  }
#endif
  if (!lastUs || gap >= 100000) intervals = 0;
  else {
    spanUs += gap;
    readsUs += readUs;
    if (gap > maxGapUs) maxGapUs = gap;
    if (++intervals == 32) {
      Serial.printf("input: intervals=32 span_us=%lu max_gap_us=%lu mean_read_us=%lu queued=%lu\n",
                    (unsigned long)spanUs, (unsigned long)maxGapUs, (unsigned long)(readsUs / 32),
                    (unsigned long)(mouse.queuedNotifications() - firstQueued));
      intervals = 0;
    }
  }
  lastUs = now;
  if (!intervals) {
    spanUs = readsUs = maxGapUs = 0;
    firstQueued = mouse.queuedNotifications();
  }
#else
  if (length >= 3 && length <= sizeof(frame)) {
    Serial.print("frame:");
    for (unsigned i=0; i<length; ++i) Serial.printf(" %02X", frame[i]);
    Serial.println();
  }
#endif
}

static void configureStatusLedOff() {
#if defined(CONFIG_IDF_TARGET_ESP32S3)
  // On NoLogo ESP32-S3 SuperMini, GPIO48 feeds both LED1 (red LED -> 1k -> GND)
  // and WS2812 DIN (LE1). Use hardware RMT for exact (0, 0, 0) WS2812 timing,
  // immediately deinit RMT to release its PM lock, then hold GPIO48 LOW.
  gpio_hold_dis(GPIO_NUM_48);
  gpio_reset_pin(GPIO_NUM_48);
#if defined(SOC_RMT_SUPPORTED) && SOC_RMT_SUPPORTED
  rgbLedWrite(48, 0, 0, 0);
  esp_rom_delay_us(300);
  rmtDeinit(48);
#endif
  gpio_reset_pin(GPIO_NUM_48);
  gpio_set_direction(GPIO_NUM_48, GPIO_MODE_OUTPUT);
  gpio_pullup_dis(GPIO_NUM_48);
  gpio_pulldown_dis(GPIO_NUM_48);
  gpio_set_level(GPIO_NUM_48, 0);
  gpio_sleep_sel_dis(GPIO_NUM_48);
  gpio_sleep_set_direction(GPIO_NUM_48, GPIO_MODE_OUTPUT);
  gpio_sleep_set_pull_mode(GPIO_NUM_48, GPIO_FLOATING);
  gpio_hold_en(GPIO_NUM_48);
#endif
}

void setup() {
  configureStatusLedOff();
#ifdef CONFIG_PM_ENABLE
  // Official ESP-IDF Main-XTAL Power Management: 80 MHz locked during I2C/touch,
  // 10 MHz min when idle, Automatic Light Sleep when idle.
  esp_pm_lock_create(ESP_PM_CPU_FREQ_MAX, 0, "fa401-i2c", &pmTouchLock);
  esp_pm_lock_create(ESP_PM_NO_LIGHT_SLEEP, 0, "fa401-active", &pmNoSleepLock);
  if (pmNoSleepLock && esp_pm_lock_acquire(pmNoSleepLock) == ESP_OK) pmNoSleepHeld = true;
  configurePm(false);
#else
  // Fallback for stock Arduino-ESP32 without CONFIG_PM_ENABLE.
  setCpuFrequencyMhz(80);
#endif
#if defined(FA401_BLE_MOUSE) && defined(FA401_C_BATTERY)
  mouse.armOtaTrial();
  lastActivityMs = millis();
  disconnectedSinceMs = lastActivityMs;
#endif
  gpio_config_t pins = {};
  pins.pin_bit_mask = (1ULL << kClock) | (1ULL << kData);
  pins.mode = GPIO_MODE_INPUT;
  pins.pull_up_en = GPIO_PULLUP_ENABLE;
  gpio_config(&pins);
  gpio_config_t intrPin = {};
  intrPin.pin_bit_mask = (1ULL << kInterrupt);
  intrPin.mode = GPIO_MODE_INPUT;
  gpio_config(&intrPin);
#ifdef CONFIG_PM_ENABLE
  // Keep the panel bus and active-low wake input in their working state
  // when CONFIG_PM_SLP_DISABLE_GPIO disconnects other pins in light sleep.
  gpio_sleep_sel_dis(kClock);
  gpio_sleep_sel_dis(kData);
  gpio_sleep_sel_dis(kInterrupt);
#endif
#if defined(FA401_IRQ_BENCH) && defined(ARDUINO_USB_MODE) && ARDUINO_USB_MODE == 1
  Serial.setTxBufferSize(2048);  // HWCDC only; USBCDC in OTG builds has no TX buffer API.
#endif
  Serial.begin(115200);
#ifdef FA401_BENCH_WAKE
  if (esp_reset_reason() == ESP_RST_SW) Serial.println("pm: bench battery wake test");
#endif
  Serial.printf("ptp sizes: descriptor=%u report=%u\n",
                unsigned(sizeof(fa401_ptp::descriptor)), unsigned(fa401_ptp::size));
#if defined(FA401_C_BATTERY) && ARDUINO_USB_CDC_ON_BOOT
  Serial.setTxTimeoutMs(0);  // Keep diagnostics off the HID critical path when running untethered.
#endif
  Serial.setTimeout(150);
  status();
#ifdef FA401_BLE_MOUSE
#ifdef FA401_IRQ_BENCH
  touchSem = xSemaphoreCreateBinaryStatic(&touchSemStorage);
  attachInterrupt(digitalPinToInterrupt(kInterrupt), touchIrqEdge, FALLING);
#endif
  mouse.begin();
#ifdef FA401_USB_PTP
  const bool usbPtpRegistered = usbTouchpad.begin();
  USB.begin();
  Serial.printf("usb-ptp: registered=%u usb_descriptor=%u\n",
                unsigned(usbPtpRegistered), unsigned(sizeof(fa401_ptp_descriptor)));
#endif
#ifdef FA401_IRQ_BENCH
  const bool pacerReady = pacer.begin(sendPacedPayload);
  if (!pacerReady) Serial.println("native: pace timer init failed");
#ifdef FA401_FAST_NATIVE_DEFAULT
  nativeTrial = true;
  nativeReader = 'N';
  hardwareIndex = kHardwareModes;
  nativePaced = pacerReady;
  if (pacerReady) pacer.setReserveLatest(true);
  Serial.println("native: boot mode=0 reader=N target_period_us=7500 reserve=1");
#endif
#endif
#endif
}

#ifdef FA401_BLE_MOUSE
// "~\n" reads the gain; "~150\n" saves it. Consume a byte at a time so an
// incomplete console line never stalls IRQ handling or the Bluetooth loop.
static bool handleGainCommand(int c) {
  static bool reading=false, invalid=false;
  static unsigned digits=0, value=0;
  static uint32_t began=0;
  if (reading && uint32_t(millis()-began)>1500) reading=false;
  if (c=='~') {
    reading=true; invalid=false; digits=value=0; began=millis(); return true;
  }
  if (!reading) return false;
  if (c=='\n') {
    reading=false;
    if (invalid || (digits && (value>250 || !mouse.setGain(uint8_t(value)))))
      Serial.println("fa401-dev gain-error");
    else Serial.printf("fa401-dev gain=%u\n",unsigned(mouse.gain()));
  } else if (c>='0' && c<='9' && digits<3) {
    value=value*10+unsigned(c-'0'); ++digits;
  } else if (c!='\r') invalid=true;
  return true;
}
#endif

#if defined(FA401_BLE_MOUSE) && defined(FA401_C_BATTERY)
static bool usbHostOnline() {
#if defined(SOC_USB_SERIAL_JTAG_SUPPORTED) && SOC_USB_SERIAL_JTAG_SUPPORTED && defined(ARDUINO_USB_MODE) && (ARDUINO_USB_MODE == 1)
  return usb_serial_jtag_is_connected();
#elif defined(FA401_USB_PTP)
  return usbTouchpad.hostReady();
#else
  return false;
#endif
}
#endif

void loop() {
#ifdef FA401_BLE_MOUSE
  mouse.ensureAdvertising();
#ifdef FA401_USB_PTP
  const bool usbHostActive = usbTouchpad.hostReady();
#ifdef CONFIG_PM_ENABLE
  if (usbHostActive != pmUsbFast) {
    setLightSleepReady(false);
    pmUsbFast = usbHostActive;
    configurePm(pmUsbFast);
    Serial.printf("pm: usb host=%u cpu=%u MHz\n",
                  unsigned(usbHostActive), usbHostActive ? 240u : 80u);
  }
#endif
#else
  const bool usbHostActive = false;
#endif
  // The host bridge pings every 500 ms. Without it, fall back to Bluetooth so
  // a closed host process cannot leave the pad dead.
  if (usbStream && uint32_t(millis() - usbStreamPing) > 3000) {
    usbStream = false;
    mouse.reset();
    Serial.println("usb-stream: timeout");
  }
#ifdef FA401_USB_PTP
  const uint8_t usbMode = usbTouchpad.inputMode();
  mouse.setUsbDiag(usbTouchpad.ready(), usbMode);
  if (usbMode != reportedUsbMode) {
    reportedUsbMode = usbMode;
    Serial.printf("usb-ptp: input mode=%u\n", usbMode);
  }
#endif
  static uint32_t retryAt = 0;
#if (ARDUINO_USB_CDC_ON_BOOT && ARDUINO_USB_MODE) || defined(FA401_IRQ_BENCH)
  if (Serial.available()) {
    const int command = Serial.read();
#ifdef FA401_C_BATTERY
    if (command == '!') serialHoldUntilMs = 0;
    else if (command != '\r' && command != '\n') serialHoldUntilMs = millis() + 60000u;
    lastActivityMs = millis();
#endif
    if (handleGainCommand(command)) return;
#ifdef FA401_C_BATTERY
    if (command == 'o') mouse.printOtaCredentials();
#endif
#ifdef FA401_IRQ_BENCH
    if (command == 'z' || command == '1' || command == '2') mouse.phyCommand(command);
#ifdef FA401_ALLOW_MOTION_REPLAY
    if ((command == 'R' || command == 'Y') && nativePaced && watching && mouse.nativeLinkReady() &&
        !latestNativeButtons && !nativePending && gpio_get_level(kInterrupt) && !replay.active()) {
      const unsigned rate = command == 'Y' ? 240 : 200;
      replay.start(micros(), rate);
      Serial.printf("replay: starting 10s motion-only calibration source_hz=%u\n", rate);
    }
    if (command == '!' && replay.active()) {
      replay.stop();
      pacer.setActive(false);
      Serial.println("replay: cancelled");
    }
#endif
#endif
    if (command == 'p' || command == 'm') {
      mouse.requestHostMode(command == 'p' ? 3 : 0);
      Serial.printf("host mode=%u\n", command == 'p' ? 3u : 0u);
      return;
    }
    if (command == 's') { mouse.printModeState(); return; }
    if (command == 'u' || command == 'U') {
      usbStream = command == 'u';
      usbStreamPing = millis();
      mouse.reset();
      Serial.printf("usb-stream: %s\n", usbStream ? "on" : "off");
      return;
    }
    if (command == 'k') {
      usbStreamPing = millis();
      return;
    }
    if (command == 't') {
      // Deterministic single-contact sweep for bring-up without touching the pad.
      usbStream = true;
      usbStreamPing = millis();
      Serial.println("usb-stream: synthetic");
      for (unsigned i = 0; i < 250; ++i) {
        fa401_ptp::Scan synthetic;
        synthetic.count = 1;
        synthetic.time = uint16_t(micros() / 100);
        const unsigned x = 800 + (i % 100) * 20;
        const unsigned y = 700 + (i / 100) * 300;
        synthetic.contacts[0][0] = 0x13;
        synthetic.contacts[0][1] = uint8_t(x);
        synthetic.contacts[0][2] = uint8_t(x >> 8);
        synthetic.contacts[0][3] = uint8_t(y);
        synthetic.contacts[0][4] = uint8_t(y >> 8);
        sendUsbScan(synthetic);
        delay(4);
      }
      Serial.println("usb-stream: synthetic done");
      return;
    }
#ifdef FA401_USB_PTP
    if (command == 'j') {
      // Synthetic 5-contact USB PTP sweep at the panel's 240 Hz cadence.
      // Exercises the HID IN endpoint and host-side timing without a touch.
      if (!usbTouchpad.ready()) {
        Serial.println("usb-ptp: synthetic skipped (not ready)");
        return;
      }
      Serial.printf("usb-ptp: synthetic start cpu_mhz=%u\n", getCpuFrequencyMhz());
      uint32_t next = micros();
      for (unsigned i = 0; i < 480; ++i) {
        fa401_ptp::Scan synthetic;
        synthetic.count = 1;
        synthetic.time = uint16_t(micros() / 100);
        const unsigned x = 800 + (i % 100) * 20;
        const unsigned y = 700 + (i / 160) * 300;
        synthetic.contacts[0][0] = 0x13;
        synthetic.contacts[0][1] = uint8_t(x);
        synthetic.contacts[0][2] = uint8_t(x >> 8);
        synthetic.contacts[0][3] = uint8_t(y);
        synthetic.contacts[0][4] = uint8_t(y >> 8);
        sendUsbPtp(synthetic);
        next += 4167u;
        const int32_t wait = int32_t(next - micros());
        if (wait > 0) delayMicroseconds(unsigned(wait));
        else next = micros();
      }
      Serial.printf("usb-ptp: synthetic done cpu_mhz=%u\n", getCpuFrequencyMhz());
      return;
    }
#endif
    if (command == '?') {
      Serial.printf("fa401-dev v1 raw=%u trace=%u ptp=%u auto=%u\n", !nativeTrial,traceFrames,mouse.precisionReady(),hostSelectsMode);
      Serial.printf("ptp sizes: descriptor=%u report=%u\n",
                    unsigned(sizeof(fa401_ptp::descriptor)), unsigned(fa401_ptp::size));
      status();
      Serial.printf("usb-status: watching=%u hw_hz=%u ble_interval_us=%lu cpu_mhz=%u\n", watching,
                    runtimeDevice && hardwareIndex < kHardwareModes ? kHardwareHz[hardwareIndex] : 0,
                    (unsigned long)mouse.connectionIntervalUs(), getCpuFrequencyMhz());
#ifdef FA401_IRQ_BENCH
    } else if (nativePaced && (command == '+' || command == '-')) {
      pacer.setActive(false);
      pacer.setReserveLatest(command == '+');
      Serial.printf("pace: reserve_latest=%d\n", command == '+');
    } else if (nativePaced && command >= 'a' && command <= 'j') {
      pacer.setActive(false);
      static const unsigned periods[] = {7500, 7200, 6950, 7750, 8000, 6750, 7350, 6250, 4167, 4000};
      const unsigned period = periods[command-'a'];
      pacer.setPeriodUs(period);
      Serial.printf("pace: period_us=%u\n", period);
#endif
    } else if (command == '[' || command == ']' || command=='@') {
      traceFrames=command=='[';
      hostSelectsMode=true;
      Serial.printf("fa401-dev trace=%u auto=1\n",traceFrames);
    } else if (command == 'T'
#ifdef FA401_IRQ_BENCH
               || command == 'F' || command == 'M' || command == 'N' || command == 'H' || command == 'L'
               || command == 'P' || command == 'Q' || command == 'V' || command == 'B' || command == 'U' || command == 'K'
               || command == 'W'
#endif
    ) {
#ifdef FA401_IRQ_BENCH
      irqPolicy = irqTraces = 0;
      hostSelectsMode=false;
      traceFrames=false;
#ifdef FA401_ALLOW_MOTION_REPLAY
      replay.stop();
#endif
      pacer.setActive(false);
      pacer.resetStats();
      nativePaced = command == 'P' || command == 'Q' || command == 'V' || command == 'B' || command == 'U' || command == 'K';
      nativeLowUs = command == 'U' ? 2 : 4;
      nativeAddressUs = command == 'U' ? 4 : 16;
      pacer.setPeriodUs(command == 'Q' ? 7750 : command == 'V' ? 4167 : 7500);
      nativeTrial = nativePaced || command == 'M' || command == 'N' || command == 'H';
      // W: 52-byte gesture path with the fastest software read timing, no pacer.
      if (command == 'W') nativeTrial = false;
      nativeReader = nativePaced ? (command == 'B' ? 'H' : 'N') : command;
      if (command == 'K') nativeReader = 'K';
      nativePending = false;
#endif
      mouse.reset();
      if (bus) releaseHardwareBus();
      watching = false;
      hardwareIndex = readProfile = 0;
#ifdef FA401_IRQ_BENCH
      if (command == 'L') {
        traceAddress(0x15, kRiseTimeoutUs);
      }
      if (command != 'T' && command != 'L' && command != 'W' && nativeReader != 'H') hardwareIndex = kHardwareModes;
      Serial.printf("bench: requested=%c mode=%u\n", command, nativeTrial ? 0 : 3);
#endif
      malformedStreak = inputFaultStreak = 0;
      readTimingSelected = false;
      retryAt = millis();
      Serial.println("usb-retest: starting");
    }
  }
#endif
#ifdef FA401_IRQ_BENCH
  mouse.poll(!nativePaced);
  const bool wantRaw=mouse.precisionReady() || mouse.localReady() || traceFrames;
  if (hostSelectsMode && nativeTrial==wantRaw) {
    pacer.setActive(false);
    nativeTrial=!wantRaw;
    nativePaced=nativeTrial;
    nativeReader='N';
    nativePending=false;
    mouse.reset();
    if (bus) releaseHardwareBus();
    hardwareIndex=kHardwareModes;
    readTimingSelected=watching=false;
    inputFaultStreak=malformedStreak=0;
    retryAt=millis();
    Serial.printf("fa401-dev panel=%u ptp=%u trace=%u\n",wantRaw?3:0,mouse.precisionReady(),traceFrames);
  }
  if (!mouse.pumpTouch() || mouse.switchingMode()) { delay(1); return; }
  const bool pacedReady = nativePaced && watching && mouse.nativeLinkReady();
  pacer.setActive(pacedReady);
#ifdef FA401_ALLOW_MOTION_REPLAY
  if (replay.active()) {
    if (!pacedReady || !gpio_get_level(kInterrupt)) {
      replay.stop();
      pacer.setActive(false);
      Serial.println("replay: stopped on link change or live touch");
    } else {
      uint8_t sample[5];
      if (replay.next(micros(), sample)) pacer.submit(sample);
      if (!replay.active()) {
        const auto s = replay.stats();
        const auto p = pacer.stats();
        Serial.printf("replay: done emitted=%lu skipped=%lu total_sent=%lu total_empty=%lu\n",
                      (unsigned long)s.emitted, (unsigned long)s.skipped,
                      (unsigned long)p.accepted, (unsigned long)p.skipped);
      }
      xSemaphoreTake(touchSem, pdMS_TO_TICKS(1));
      return;
    }
  }
#endif
  if (nativePaced && !pacedReady) nativePending = false;
  if (nativePending) {
    if (deliverNativePayload()) nativePending = false;
    else if (millis()-nativeQueuedAt >= 50) { nativePending = false; ++nativeDrops; }
    else delay(1);
    return;
  }
#else
  mouse.poll();
#endif
  if (!watching && int32_t(millis() - retryAt) >= 0) {
    startTouchWatch();
    retryAt = millis() + 2000;
  }
  if (watching && !gpio_get_level(kInterrupt)) {
#ifdef CONFIG_PM_ENABLE
    setLightSleepReady(false);
#endif
    ++diagIrqWakes;
    touchFrame();
  }
#ifdef FA401_IRQ_BENCH
  else {
#ifdef FA401_C_BATTERY
    const uint32_t nowMs = millis();
    const bool bleConn = mouse.isConnected();
    if (bleConn) disconnectedSinceMs = nowMs;
    const bool usbHostConnected = usbHostOnline();
    const bool usbOkPin = digitalRead(6) == HIGH;
    const bool guardUsb = usbSession.update(nowMs, usbHostConnected, usbOkPin);
    const bool usbPresent = usbOkPin || guardUsb;
    const bool serialTerminalOpen =
#if defined(ARDUINO_USB_MODE) && ARDUINO_USB_MODE == 1
                                    bool(Serial) ||
#endif
                                    (serialHoldUntilMs != 0 && int32_t(nowMs - serialHoldUntilMs) < 0);
    const bool idleSlow = watching && (nowMs - lastActivityMs) >= kIdleLightMs;
    uint32_t connectedLimit = kDeepSleepIdleMs;
#ifdef FA401_BENCH_WAKE
    // One shortened cycle after OTA only, never after a touch or power reset.
    if (esp_reset_reason() == ESP_RST_SW) connectedLimit = 30000u;
#endif
    const bool shouldDeepSleep = watching && !usbPresent && !usbHostActive &&
                                 gpio_get_level(kInterrupt) &&
                                 !mouse.otaBusy() && !serialTerminalOpen && !usbStream &&
                                 fa401_power::deepSleepDue(bleConn, nowMs - lastActivityMs,
                                   nowMs - disconnectedSinceMs, connectedLimit, kDeepSleepUnconnMs);
    if (shouldDeepSleep) {
#ifdef CONFIG_PM_ENABLE
      setLightSleepReady(false);
#endif
      Serial.println("pm: entering deep sleep (touch GPIO13 to wake)");
      Serial.flush();
      // Recheck the bus and touch line after waiting for the disconnect.
      // Never sleep without a working wake source or during a new OTA.
      if (mouse.prepareSleep() && !mouse.otaBusy() && !usbHostOnline() &&
          digitalRead(6) == LOW && gpio_get_level(kInterrupt) &&
          // Automatic light sleep left a timer armed. The no-sleep lock
          // stays held here, so idle cannot rearm it before deep sleep.
          esp_sleep_disable_wakeup_source(ESP_SLEEP_WAKEUP_ALL) == ESP_OK &&
          esp_sleep_enable_ext0_wakeup(kInterrupt, 0) == ESP_OK) {
        esp_deep_sleep_start();
      }
      mouse.cancelSleep();
      lastActivityMs = millis();
      return;
    }
#ifdef CONFIG_PM_ENABLE
    // A USB host still polls the CDC device with the terminal closed.
    // VBUS alone (a charger) must not block battery-saving light sleep.
    const bool allowLightSleep = idleSlow && nowMs >= kBootAwakeMs &&
                                 mouse.isConnected() && !mouse.needsPeriodicPoll() &&
                                 !usbHostActive &&
                                 !serialTerminalOpen && !usbStream &&
                                 !mouse.otaBusy() && gpio_get_level(kInterrupt);
    setLightSleepReady(allowLightSleep);
    const uint8_t diagFlags =
      (uint8_t(watching) << 0) |
      (uint8_t(idleSlow) << 1) |
      (uint8_t(allowLightSleep) << 2) |
      (uint8_t(lightSleepArmed) << 3) |
      (uint8_t(serialTerminalOpen) << 4) |
      (uint8_t(usbHostConnected) << 5) |
      (uint8_t(bool(Serial)) << 6) |
      (uint8_t(usbOkPin) << 7);
    mouse.setPmDiag(diagFlags, ++diagLoops, diagIrqWakes);
    const uint32_t waitMs = !idleSlow ? 1u :
      (lightSleepArmed && !mouse.needsPeriodicPoll() && !serialTerminalOpen ?
        ((bleConn && !usbPresent && nowMs - lastActivityMs < connectedLimit) ?
          std::min<uint32_t>(30000u, connectedLimit - (nowMs - lastActivityMs)) : 30000u) : 250u);
    const BaseType_t tookSem = xSemaphoreTake(touchSem, pdMS_TO_TICKS(waitMs));
    if (lightSleepArmed && (tookSem == pdTRUE || gpio_get_level(kInterrupt) == 0)) {
      setLightSleepReady(false);
    }
#else
    xSemaphoreTake(touchSem, pdMS_TO_TICKS(idleSlow ? 250 : 1));
#endif
#else
    xSemaphoreTake(touchSem, pdMS_TO_TICKS(1));
#endif
  }
#else
  else delay(1);
#endif
#else
  if (!Serial.available()) {
    if (watching && !gpio_get_level(kInterrupt)) touchFrame();
    else delay(1);
    return;
  }
  String command = Serial.readStringUntil('\n');
  command.trim();
  unsigned address, reg, timeoutMs, speedHz;
  char trailing;
  if (command == "status") {
    status();
  } else if (command == "touchwatch") {
    startTouchWatch();
  } else if (command == "touchstop") {
    watching = false;
    Serial.println("watch stopped");
  } else if (command == "touchpoll" && watching) {
    touchFrame();
  } else if (command == "clear") {
    clearStalledRead();
  } else if (command == "pulse od" || command == "pulse input") {
    pulseClock(command == "pulse input");
  } else if (command == "enable") {
    enableBus();
  } else if (command.startsWith("softread ")) {
    char mode[8] = {};
    int fields = sscanf(command.c_str(), "softread %x %x %7s %c", &address, &reg, mode, &trailing);
    if ((fields == 2 || fields == 3) && (address == 0x15 || address == 0x38) &&
        (reg == 0x0001 || (reg == 0x0002 && address == 0x15)) &&
        (!mode[0] || !strcmp(mode, "wait") || !strcmp(mode, "split"))) {
      softDescriptor(address, reg, mode);
    } else Serial.println("softread: use softread 15 <0001/0002> [wait/split] or softread 38 0001");
  } else if (sscanf(command.c_str(), "trace %x %c", &address, &trailing) == 1 &&
             (address == 0x15 || address == 0x38)) {
    traceAddress(address, kRiseTimeoutUs);
  } else if (sscanf(command.c_str(), "slowtrace %x %u %c", &address, &timeoutMs, &trailing) == 2 &&
             (address == 0x15 || address == 0x38) && (timeoutMs == 500 || timeoutMs == 1000)) {
    traceAddress(address, timeoutMs * 1000);
  } else if (bus && sscanf(command.c_str(), "probe %x %c", &address, &trailing) == 1 &&
             address >= 0x08 && address <= 0x77) {
    esp_err_t result = i2c_master_probe(bus, address, 100);
    Serial.printf("probe 0x%02X: %s\n", address, esp_err_to_name(result));
  } else if (bus && sscanf(command.c_str(), "read %x %x %c", &address, &reg, &trailing) == 2 &&
             address >= 0x08 && address <= 0x77 && reg <= 0xffff) {
    readDescriptor(address, reg, 100000);
  } else if (bus && sscanf(command.c_str(), "readslow %x %x %u %c", &address, &reg, &speedHz, &trailing) == 3 &&
             address >= 0x08 && address <= 0x77 && reg <= 0xffff &&
             (speedHz == 5000 || speedHz == 10000)) {
    readDescriptor(address, reg, speedHz);
  } else {
    Serial.println("Commands: status | pulse od | pulse input | trace 15 | trace 38 | slowtrace <15/38> <500/1000 ms> | softread <15/38> 0001 | enable | probe <address hex> | read <address hex> <register hex> | readslow <address hex> <register hex> <5000/10000 Hz>");
  }
#endif
}
