#pragma once
#include "fa401_precision.h"
#include <math.h>

namespace fa401_ptp {
// Keyboard usage plus modifier bits for the Windows laptop defaults.
struct Shortcut { uint8_t mods=0, key=0; };
class Pinch {
  unsigned ids=0;
  int startX=0,startY=0,span=0;
  bool zooming=false;
public:
  bool update(const Scan &s,int &wheel) {
    wheel=0;
    if (s.count!=2 || s.buttons || (s.contacts[0][0]&3)!=3 || (s.contacts[1][0]&3)!=3) {
      *this={};return false;
    }
    const auto *a=s.contacts[0],*b=s.contacts[1];
    int ax=word(a+1),ay=word(a+3),bx=word(b+1),by=word(b+3);
    int x=(ax+bx)/2,y=(ay+by)/2,dx=ax-bx,dy=ay-by;
    int distance=int(sqrtf(float(dx*dx+dy*dy)));
    unsigned mask=(1u<<(a[0]>>4))|(1u<<(b[0]>>4));
    if (ids!=mask) { ids=mask;startX=x;startY=y;span=distance;zooming=false;return false; }
    int delta=distance-span, mx=x-startX,my=y-startY;
    if (!zooming && delta*delta>100*100 && delta*delta>4*(mx*mx+my*my)) zooming=true;
    if (zooming) { wheel=delta/98;span+=98*wheel; }
    return zooming;
  }
};
class Swipe {
  unsigned previous=0, ids=0;
  int originX=0,originY=0;
  bool fired=false;
public:
  Shortcut update(const Scan &s) {
    Shortcut out;
    int x=0,y=0;
    unsigned n=0, mask=0;
    for (unsigned i=0;i<s.count;++i) {
      auto *p=s.contacts[i];
      if (!(p[0]&2)) continue;
      if (!(p[0]&1)) { fired=true;return out; }
      x+=word(p+1); y+=word(p+3); ++n; mask|=1u<<(p[0]>>4);
    }
    if (!n) { *this={};return out; }
    if (s.buttons || n>4) fired=true;
    if (n<3 || fired) { previous=n;return out; }
    x/=int(n); y/=int(n);
    if (previous!=n || ids!=mask) { previous=n;ids=mask;originX=x;originY=y;return out; }
    int dx=x-originX,dy=y-originY;
    int ax=dx<0?-dx:dx, ay=dy<0?-dy:dy;
    if (ay>=185 && ay>ax*3/2) {
      out.mods=8; out.key=dy<0?0x2b:0x07;  // Win+Tab, Win+D
    } else if (ax>=200 && ax>ay*3/2) {
      if (n==4) { out.mods=9;out.key=dx<0?0x4f:0x50; } // Ctrl+Win+Right/Left
      else { out.mods=dx<0?4:6;out.key=0x2b; }          // Alt+[Shift+]Tab
    }
    if (out.key) fired=true;
    return out;
  }
};
}
