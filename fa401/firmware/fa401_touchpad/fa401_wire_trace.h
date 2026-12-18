#pragma once

#include <Arduino.h>
#include <atomic>
#include <esp_cpu.h>
#include <freertos/FreeRTOS.h>
#include <freertos/task.h>
#include <soc/gpio_reg.h>
#include <soc/i2c_reg.h>
#include <soc/soc.h>

// Single caller, synchronous I2C_NUM_0 only. This samples existing input
// buffers, without installing GPIO handlers or changing the pin matrix.
namespace fa401wire {
constexpr uint32_t scl = 1u << 4, sda = 1u << 5, irq = 1u << 13;
struct Edge {
  uint32_t tick, lines, sampleGap;
};
// A 52-byte read needs at most 477 clocks plus START/STOP.
static Edge edges[1600];
static size_t count;
static unsigned dropped, mhz;
static uint32_t duration, tailGap, allRaw, stallTicks, stallAt, stallStatus, peakRx;
static uint32_t finalPins, maxBlind, allRises, allStarts, allStops, bothChanged, irqEdges;
static bool reachedLimit;
static TaskHandle_t worker;
static std::atomic<bool> ready{false}, stop{false}, done{true};

static void IRAM_ATTR sample(void *) {
  for (;;) {
    ulTaskNotifyTake(pdTRUE, portMAX_DELAY);
    uint32_t prev = REG_READ(GPIO_IN_REG) & (scl | sda | irq);
    const uint32_t base = esp_cpu_get_cycle_count();
    edges[0] = {0, prev, 0};
    count = 1;
    dropped = 0;
    uint32_t last = base, gap = 0, t = 0, lastStatus = 0, sameSince = 0;
    allRaw = stallTicks = stallAt = stallStatus = peakRx = 0;
    maxBlind = allRises = allStarts = allStops = bothChanged = irqEdges = 0;
    unsigned iter = 0;
    const uint32_t limit = 200000u * mhz;
    ready.store(true, std::memory_order_release);
    do {
      const uint32_t pins = REG_READ(GPIO_IN_REG) & (scl | sda | irq);
      const uint32_t now = esp_cpu_get_cycle_count();
      t = now - base;
      if (now - last > gap) gap = now - last;
      last = now;
      if (pins != prev) {
        const uint32_t diff = pins ^ prev;
        if (gap > maxBlind) maxBlind = gap;
        if ((diff & scl) && (pins & scl)) ++allRises;
        if ((diff & (scl | sda)) == (scl | sda)) ++bothChanged;
        if (!(diff & scl) && (pins & scl) && (diff & sda)) {
          if (pins & sda) ++allStops; else ++allStarts;
        }
        if (diff & irq) ++irqEdges;
        if (count < sizeof(edges) / sizeof(edges[0])) edges[count++] = {t, pins, gap};
        else ++dropped;
        prev = pins;
        gap = 0;
      }
      if ((++iter & 15u) == 0) {
        // The generated i2c_reg.h references a placeholder DR_REG_I2C_BASE.
        // Select controller 0 explicitly using the S3 peripheral base.
        const uint32_t sr = REG_READ(DR_REG_I2C_EXT_BASE + 0x08);
        allRaw |= REG_READ(DR_REG_I2C_EXT_BASE + 0x20);
        const uint32_t rx = (sr & I2C_RXFIFO_CNT_M) >> I2C_RXFIFO_CNT_S;
        if (rx > peakRx) peakRx = rx;
        const uint32_t state = sr & (I2C_BUS_BUSY | I2C_SCL_STATE_LAST_M |
                                     I2C_SCL_MAIN_STATE_LAST_M | I2C_RXFIFO_CNT_M);
        if (state != lastStatus) { lastStatus = state; sameSince = t; }
        if ((state & I2C_BUS_BUSY) && t - sameSince > stallTicks) {
          stallTicks = t - sameSince;
          stallAt = sameSince;
          stallStatus = sr;
        }
      }
    } while (t < limit && !stop.load(std::memory_order_acquire));
    reachedLimit = t >= limit;
    duration = t;
    tailGap = gap;
    if (gap > maxBlind) maxBlind = gap;
    finalPins = prev;
    done.store(true, std::memory_order_release);
  }
}

struct Read {
  struct Widths {
    uint16_t bins[65] = {}; // floor(microseconds); final bin includes all >=64 us
    uint32_t ticks = 0;
    void add(uint32_t width) {
      const unsigned bin = width / mhz;
      ++bins[bin < 64 ? bin : 64];
      ticks += width;
    }
    int median(unsigned n) const {
      if (!n) return -1;
      unsigned sum = 0;
      for (int i = 0; i <= 64; ++i) {
        sum += bins[i];
        if (sum >= (n + 1) / 2) return i;
      }
      return -1;
    }
  };
  unsigned clocks = 0, words = 0, partial = 0, value = 0, address = 0;
  int addrAck = -1, lastAck = -1, firstNack = -1;
  uint8_t first[3] = {};
  uint32_t began, changed, worstGap = 0, worstGapEnd = 0;
  uint32_t low = 0, high = 0;
  unsigned lowAt = 0, highAt = 0;
  Widths lows{}, highs{};
  uint32_t fallTick = 0, riseTick = 0, startToAddr = 0, addrGap = 0;
  unsigned cleanPairs = 0, blindPairs = 0;
  bool hadFall = false, hadRise = false, blind = false, intAtStart = false;

  void noteGap(uint32_t gap) {
    if (gap > 2u * mhz) blind = true;
    if (addrAck < 0 && gap > addrGap) addrGap = gap;
  }
  // Commit only falling->rising->falling triples. START and the setup
  // rise leading into STOP/repeated START contribute no partial period.
  void pulseEdge(const Edge &e) {
    if (e.lines & scl) {
      riseTick = e.tick;
      hadRise = hadFall;
    } else {
      if (hadRise) {
        if (blind) ++blindPairs;
        else {
          ++cleanPairs;
          lows.add(riseTick - fallTick);
          highs.add(e.tick - riseTick);
        }
      }
      fallTick = e.tick;
      hadFall = true;
      hadRise = false;
      blind = e.sampleGap > 2u * mhz;
    }
  }

  void hold(uint32_t level, uint32_t now) {
    const uint32_t span = now - changed;
    if ((level & scl) && span > high) { high = span; highAt = clocks; }
    if (!(level & scl) && span > low) { low = span; lowAt = clocks; }
    changed = now;
  }
  void rise(bool bit, uint32_t tick) {
    ++clocks;
    if (++partial <= 8) { value = (value << 1) | bit; return; }
    const int ack = !bit;
    if (!words) { address = value; addrAck = ack; startToAddr = tick - began; }
    else if (words <= sizeof(first)) first[words - 1] = value;
    if (!ack && firstNack < 0) firstNack = int(words);
    lastAck = ack;
    ++words;
    partial = value = 0;
  }
  void report(const char *finish, uint32_t end, uint32_t pins) {
    hold(pins, end);
    Serial.printf("wire txn: start_us=%lu end=%s end_us=%lu scl_rises=%u addr_rw=%02X addr_ack=%d data_bytes=%u last_ack=%d first_nack_word=%d partial_clocks=%u first3=%02X%02X%02X\n",
                  (unsigned long)(began/mhz), finish, (unsigned long)(end/mhz), clocks,
                  address, addrAck, words ? words-1 : 0, lastAck, firstNack, partial,
                  first[0], first[1], first[2]);
    Serial.printf("wire hold: low_us=%lu after_rise=%u high_us=%lu after_rise=%u active_sample_gap_ns=%lu gap_end_us=%lu\n",
                  (unsigned long)(low/mhz), lowAt, (unsigned long)(high/mhz), highAt,
                  (unsigned long)(uint64_t(worstGap)*1000/mhz), (unsigned long)(worstGapEnd/mhz));
    Serial.printf("wire widths: clean_pairs=%u excluded_gap_gt2us=%u low_p50_bin_us=%d high_p50_bin_us=%d low_mean_ns=%ld high_mean_ns=%ld low_total_us=%lu high_total_us=%lu\n",
                  cleanPairs, blindPairs, lows.median(cleanPairs), highs.median(cleanPairs),
                  cleanPairs ? long(uint64_t(lows.ticks)*1000/(mhz*cleanPairs)) : -1L,
                  cleanPairs ? long(uint64_t(highs.ticks)*1000/(mhz*cleanPairs)) : -1L,
                  (unsigned long)(lows.ticks/mhz), (unsigned long)(highs.ticks/mhz));
    Serial.printf("wire address: int_at_start=%u start_to_addr9_us=%ld prefix_max_sample_gap_ns=%lu\n",
                  intAtStart, addrAck < 0 ? -1L : long(startToAddr/mhz),
                  (unsigned long)(uint64_t(addrGap)*1000/mhz));
  }
};

static void decode() {
  bool active = false;
  Read msg{};
  uint32_t prev = edges[0].lines, maxGap = tailGap;
  unsigned starts = 0, stops = 0, rises = 0;
  for (size_t i = 1; i < count; ++i) {
    const auto &e = edges[i];
    const auto diff = prev ^ e.lines;
    if (e.sampleGap > maxGap) maxGap = e.sampleGap;
    if (active && e.sampleGap > msg.worstGap) { msg.worstGap = e.sampleGap; msg.worstGapEnd = e.tick; }
    if (active) msg.noteGap(e.sampleGap);
    if (diff & scl) {
      if (active) { msg.hold(prev, e.tick); msg.pulseEdge(e); }
      if (e.lines & scl) {
        ++rises;
        if (active) msg.rise(e.lines & sda, e.tick);
      }
    } else if ((prev & scl) && (diff & sda)) {
      if (!(e.lines & sda)) {
        if (active) msg.report("reSTART", e.tick, prev);
        msg = {};
        msg.began = msg.changed = e.tick;
        msg.intAtStart = e.lines & irq;
        msg.noteGap(e.sampleGap);
        ++starts;
        active = true;
      } else {
        ++stops;
        if (active) msg.report("STOP", e.tick, prev);
        active = false;
      }
    }
    prev = e.lines;
  }
  if (active) {
    if (tailGap > msg.worstGap) { msg.worstGap = tailGap; msg.worstGapEnd = duration; }
    msg.report(dropped ? "overflow" : "end-window", dropped ? edges[count-1].tick : duration, prev);
  }
  const uint32_t first = edges[0].lines;
  Serial.printf("wire summary: begin_scl_sda_int=%u%u%u last_recorded=%u%u%u starts=%u stops=%u rises=%u edges=%u dropped=%u limit=%u window_us=%lu max_sample_gap_ns=%lu\n",
                !!(first&scl), !!(first&sda), !!(first&irq), !!(prev&scl), !!(prev&sda), !!(prev&irq),
                starts, stops, rises, unsigned(count-1), dropped, reachedLimit,
                (unsigned long)(duration/mhz), (unsigned long)(uint64_t(maxGap)*1000/mhz));
  if (dropped) {
    Serial.printf("wire full window: end_scl_sda_int=%u%u%u rises=%lu starts=%lu stops=%lu scl_sda_changed_together=%lu int_edges=%lu max_sample_gap_ns=%lu\n",
                  !!(finalPins&scl), !!(finalPins&sda), !!(finalPins&irq), (unsigned long)allRises,
                  (unsigned long)allStarts, (unsigned long)allStops, (unsigned long)bothChanged,
                  (unsigned long)irqEdges, (unsigned long)(uint64_t(maxBlind)*1000/mhz));
  }
  Serial.printf("wire controller: sampled_raw_or=%08lX rx_peak=%lu longest_busy_state_us=%lu at_us=%lu sr=%08lX main=%lu scl_state=%lu rx=%lu\n",
                (unsigned long)allRaw, (unsigned long)peakRx, (unsigned long)(stallTicks/mhz),
                (unsigned long)(stallAt/mhz), (unsigned long)stallStatus,
                (unsigned long)((stallStatus&I2C_SCL_MAIN_STATE_LAST_M)>>I2C_SCL_MAIN_STATE_LAST_S),
                (unsigned long)((stallStatus&I2C_SCL_STATE_LAST_M)>>I2C_SCL_STATE_LAST_S),
                (unsigned long)((stallStatus&I2C_RXFIFO_CNT_M)>>I2C_RXFIFO_CNT_S));
}
} // namespace fa401wire

static bool fa401TraceBegin() {
  using namespace fa401wire;
  if (!done.load(std::memory_order_acquire)) return false;
  if (!worker && xTaskCreatePinnedToCore(sample, "wireTrace", 3072, nullptr, 8, &worker,
#if defined(CONFIG_FREERTOS_UNICORE) && CONFIG_FREERTOS_UNICORE
                                         0
#else
                                         1 - xPortGetCoreID()
#endif
                                         ) != pdPASS) return false;
  mhz = getCpuFrequencyMhz();
  done.store(false, std::memory_order_relaxed);
  ready.store(false, std::memory_order_relaxed);
  stop.store(false, std::memory_order_relaxed);
  xTaskNotifyGive(worker);
  const uint32_t start = micros();
  while (!ready.load(std::memory_order_acquire)) {
    if (micros() - start >= 20000) { stop.store(true, std::memory_order_release); return false; }
  }
  return true;
}
static void fa401TraceEnd(bool report = true) {
  using namespace fa401wire;
  stop.store(true, std::memory_order_release);
  const uint32_t start = millis();
  while (!done.load(std::memory_order_acquire)) {
    if (millis() - start >= 300) { Serial.println("wire: capture task timeout"); return; }
    delay(1);
  }
  if (report) decode();
}
