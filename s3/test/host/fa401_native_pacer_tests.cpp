#include "../../diagnostics/fa401_probe/fa401_native_pacer.h"

#include <cassert>
#include <cstdio>

using Queue = Fa401NativeMotionQueue;
using Slot = Queue::Slot;

static void push(Queue &q, int button, int x, int y = 0, int wheel = 0, int pan = 0) {
  const uint8_t bytes[5] = {uint8_t(button), uint8_t(x), uint8_t(y), uint8_t(wheel), uint8_t(pan)};
  assert(q.push(bytes));
}

static Queue::Offer next(Queue &q, int button, int x, int y = 0, int wheel = 0, int pan = 0) {
  Queue::Offer offer{};
  assert(q.prepare(offer) == Slot::send);
  assert(offer.bytes[0] == button && int8_t(offer.bytes[1]) == x && int8_t(offer.bytes[2]) == y);
  assert(int8_t(offer.bytes[3]) == wheel && int8_t(offer.bytes[4]) == pan);
  return offer;
}

static void expect(Queue &q, Slot slot) {
  Queue::Offer offer{};
  assert(q.prepare(offer) == slot);
}

static void defaultAggregation() {
  Queue q;
  push(q, 0, 100);
  push(q, 0, 100);
  auto offer = next(q, 0, 127);
  assert(!offer.reserved);
  q.finish(offer, true);
  q.finish(next(q, 0, 73), true);
  push(q, 0, 9, -2, 5);
  push(q, 0, -9, 2, -5);
  expect(q, Slot::cancelled);
  expect(q, Slot::empty);
}

static void retainOnlyRealSamples() {
  Queue q;
  q.setReserveLatest(true);
  push(q, 0, 10);
  push(q, 0, 0); // zero cannot become a reserved motion sample
  q.finish(next(q, 0, 10), true);
  expect(q, Slot::empty);
  push(q, 0, 100, -100, 3, -3);
  push(q, 0, 100, -100, 4, -4);
  push(q, 0, 40, -40, 7, -7);
  auto offer = next(q, 0, 127, -127, 7, -7);
  assert(offer.reserved);
  q.finish(offer, true);
  offer = next(q, 0, 113, -113, 7, -7); // residual 73 and sole fresh sample 40
  assert(!offer.reserved);
  q.finish(offer, true);
  expect(q, Slot::empty);
  push(q, 0, 100);
  push(q, 0, 100);
  push(q, 0, -73);
  q.finish(next(q, 0, 127), true);
  expect(q, Slot::cancelled); // pending +73 and -73 cancel
  expect(q, Slot::empty);
}

static void inFlightChangesAndButtons() {
  Queue q;
  q.setReserveLatest(true);
  push(q, 0, 10);
  push(q, 0, 30);
  auto offer = next(q, 0, 10);
  push(q, 0, 20); // while the sender is running
  q.finish(offer, false);
  offer = next(q, 0, 40);
  assert(offer.reserved);
  push(q, 1, 0);
  push(q, 1, 3, 4);
  push(q, 0, 0);
  q.finish(offer, true);
  q.finish(next(q, 0, 20), true);
  q.finish(next(q, 1, 3, 4), true);
  q.finish(next(q, 0, 0), true);
  expect(q, Slot::empty);
  push(q, 0, 1);
  push(q, 0, -1);
  push(q, 0, 2);
  // The two older samples cancel. The latest can use this slot immediately.
  offer = next(q, 0, 2);
  assert(!offer.reserved);
  q.finish(offer, true);
  push(q, 0, 14);
  push(q, 0, 29);
  offer = next(q, 0, 14);
  push(q, 0, -9);
  q.finish(offer, true);
  q.finish(next(q, 0, 29), true);
  q.finish(next(q, 0, -9), true);
  expect(q, Slot::empty);
}

static void capacityAndClear() {
  Queue q;
  q.setReserveLatest(true);
  for (int i = 0; i < 32; ++i) push(q, (i + 1) % 2, 1);
  const uint8_t retry[] = {1, 9, 0, 0, 0};
  assert(!q.push(retry));
  q.finish(next(q, 1, 1), true);
  assert(q.push(retry));
  for (int i = 1; i < 32; ++i) q.finish(next(q, (i + 1) % 2, 1), true);
  q.finish(next(q, 1, 9), true);
  push(q, 0, 0);
  q.clear(); // link lost before release, no stale data on reconnect
  expect(q, Slot::empty);
  push(q, 0, 0);
  expect(q, Slot::empty);
}

int main() {
  defaultAggregation();
  retainOnlyRealSamples();
  inFlightChangesAndButtons();
  capacityAndClear();
  std::puts("FA401 native pacer queue tests passed");
}
