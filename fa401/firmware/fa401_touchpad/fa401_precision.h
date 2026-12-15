#pragma once
#include <stdint.h>
#include <string.h>

namespace fa401_ptp {
// Three physical contact records fit a 19-byte ATT notification even at MTU 23.
// A fourth or fifth contact uses another packet with the same scan time and count zero.
constexpr unsigned slots = 3, size = 19;
struct Scan {
  uint8_t contacts[5][5]{};
  uint16_t time = 0;
  uint8_t count = 0, buttons = 0;
  void packet(unsigned first, uint8_t (&out)[size]) const {
    memset(out, 0, size);
    for (unsigned i = 0; i < slots && first+i < count; ++i) {
      // Five bytes per contact: panel flags+Contact ID byte, X, Y.
      const uint8_t *p = contacts[first+i];
      memcpy(out+i*5, p, 5);
    }
    out[15] = uint8_t(time);
    out[16] = uint8_t(time >> 8);
    out[17] = first ? 0 : count;
    out[18] = buttons;
  }
};

inline unsigned word(const uint8_t *p) { return p[0] | (unsigned(p[1]) << 8); }
inline bool decode(const uint8_t *frame, unsigned len, Scan &scan) {
  if (len != 52 || word(frame) != len || frame[2] != 4 || frame[30] > 5) return false;
  Scan next;
  next.time = uint16_t(word(frame+28));
  next.count = frame[30];
  next.buttons = frame[31] & 1;
  unsigned ids = 0;
  for (unsigned i=0; i<next.count; ++i) {
    const uint8_t *p = frame+3+5*i;
    const unsigned mask = 1u << (p[0] >> 4);
    if ((ids & mask) || word(p+1)>4010 || word(p+3)>2443) return false;
    ids |= mask;
    memcpy(next.contacts[i], p, 5);
  }
  scan = next;
  return true;
}

// Once a single contact has rested, delay exposing a new stationary finger
// while it can still become a secondary tap. Scrolling and pinching pass through
// as soon as either finger moves. Ordinary two-finger landings go straight to Windows.
class AnchorTap {
  uint8_t anchor[5]{}, second[5]{};
  bool tracking=false, pending=false, disarmed=false;
  uint32_t restedAt=0, secondAt=0;
  static bool near(const uint8_t *a, const uint8_t *b) {
    const int dx=int(word(a+1))-int(word(b+1)), dy=int(word(a+3))-int(word(b+3));
    // One panel unit is about 33 µm (4010 units over 13.38 cm). Keep this in
    // step with the USB helper: 110 units ≈ 3.7 mm of anchor jitter.
    return dx*dx+dy*dy <= 110*110;
  }
  static bool same(const uint8_t *a, const uint8_t *b) { return (a[0]>>4)==(b[0]>>4); }
  static void hide(Scan &s, unsigned index) {
    if (index >= s.count) return;
    for (unsigned i=index+1; i<s.count; ++i) memcpy(s.contacts[i-1], s.contacts[i], 5);
    --s.count;
  }
public:
  bool filter(Scan &s, uint32_t now) {
    unsigned active=0, a=5, b=5, other=5;
    bool palm=false;
    for (unsigned i=0; i<s.count; ++i) {
      auto *p=s.contacts[i];
      if (same(anchor,p)) a=i;
      if (pending && same(second,p)) b=i;
      if (!(p[0]&2)) continue;
      palm |= !(p[0]&1);
      ++active;
      if (!same(anchor,p)) other=i;
    }
    if (!active || palm || s.buttons || active>2) {
      if (!active && pending) hide(s,b);
      tracking=pending=false;
      disarmed=active!=0;
      return false;
    }
    if (disarmed) return false;
    if (pending) {
      const bool stillAnchor=a<5 && (s.contacts[a][0]&2) && near(anchor,s.contacts[a]);
      const bool valid=stillAnchor && now-secondAt<=500 &&
                       (b==5 || near(second,s.contacts[b])) && (other==5 || other==b);
      if (!valid) {
        if (b<5 && !(s.contacts[b][0]&2)) hide(s,b);
        pending=tracking=false;
        disarmed=true;
        return false;
      }
      const bool released=b==5 || !(s.contacts[b][0]&2);
      hide(s,b);
      if (released) { pending=false; return true; }
      return false;
    }
    if (active==1) {
      unsigned sole=0;
      while (!(s.contacts[sole][0]&2)) ++sole;
      if (!tracking || !same(anchor,s.contacts[sole]) || !near(anchor,s.contacts[sole])) {
        memcpy(anchor,s.contacts[sole],5);
        tracking=true;
        restedAt=now;
      }
      return false;
    }
    if (tracking && now-restedAt>=180 && a<5 && (s.contacts[a][0]&2) &&
        near(anchor,s.contacts[a]) && other<5) {
      memcpy(second,s.contacts[other],5);
      pending=true;
      secondAt=now;
      hide(s,other);
    } else disarmed=true;
    return false;
  }
};
}
