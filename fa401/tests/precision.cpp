#include "../firmware/fa401_touchpad/fa401_precision.h"
#include "../firmware/fa401_touchpad/fa401_swipe.h"
#include "../firmware/fa401_touchpad/fa401_report_map.h"
#include "../firmware/fa401_touchpad/fa401_gestures.h"
#include <array>
#include <cassert>
#include <cstdio>
#include <initializer_list>
#include <vector>
using namespace fa401_ptp;
using Finger=std::array<uint8_t,5>;
static Finger finger(unsigned id,unsigned x,unsigned flags=3) {
  return {{uint8_t(id*16+flags),uint8_t(x),uint8_t(x>>8),0,4}};
}
static Scan make(std::initializer_list<Finger> points) {
  Scan s; s.time=123;
  for (auto p:points) memcpy(s.contacts[s.count++],p.data(),5);
  return s;
}
static void descriptorLayout() {
  // Parse HID short items including global Push/Pop. Verify all Report References
  // against their wire lengths and the number of physical finger collections.
  struct Global { unsigned page=0,id=0,width=0,count=0; } g;
  std::vector<Global> stack;
  unsigned bits[3][16]{}, depth=0, fingers=0, usage=0, collections=0;
  for (size_t i=0; i<sizeof(descriptor);) {
    unsigned tag=descriptor[i++], len=tag&3, value=0;
    if (len==3) len=4;
    assert(tag!=0xfe && i+len<=sizeof(descriptor));
    for (unsigned j=0;j<len;++j) value|=unsigned(descriptor[i++])<<(8*j);
    switch (tag&0xfc) {
      case 0x04:g.page=value;break;
      case 0x08:usage=value;break;
      case 0x74:g.width=value;break;
      case 0x84:g.id=value;assert(value<16);break;
      case 0x94:g.count=value;break;
      case 0xa4:stack.push_back(g);break;
      case 0xb4:assert(!stack.empty());g=stack.back();stack.pop_back();break;
      case 0xa0:
        if (depth==0) ++collections;
        if (g.id==4 && g.page==13 && usage==0x22) ++fingers;
        ++depth;break;
      case 0xc0:assert(depth>0);--depth;break;
      case 0x80:bits[0][g.id]+=g.width*g.count;break;
      case 0x90:bits[1][g.id]+=g.width*g.count;break;
      case 0xb0:bits[2][g.id]+=g.width*g.count;break;
    }
  }
  assert(depth==0 && stack.empty() && fingers==slots && collections==5);
  assert(bits[0][1]==40 && bits[0][4]==size*8 && bits[0][6]==64 && bits[0][7]==size*8);
  assert(bits[2][2]==8 && bits[2][3]==8 && bits[2][5]==8 && bits[2][8]==2048 && bits[2][9]==8);
}
int main() {
  descriptorLayout();
  for (int direction : {-1,1}) {
    for (unsigned gain : {25u,100u,150u,250u}) {
      uint8_t raw[52]={52,0,4,3}; raw[30]=1;
      Fa401Gestures gestures; Fa401MouseReport out;
      int total=0,base=0;
      Fa401Gestures control; Fa401MouseReport original;
      for (unsigned i=0;i<80;++i) {
        int x=500+int(i)*direction;
        raw[4]=uint8_t(x);raw[5]=uint8_t(x>>8);
        assert(gestures.process(raw,sizeof(raw),10*i,out,gain));
        assert(control.process(raw,sizeof(raw),10*i,original));
        total+=out.x;base+=original.x;
      }
      assert(total==base*int(gain)/100);
    }
  }
  Pinch pinch;
  int wheel=0;
  assert(!pinch.update(make({finger(1,300),finger(2,900)}),wheel));
  assert(!pinch.update(make({finger(1,400),finger(2,1000)}),wheel));
  pinch={};
  assert(!pinch.update(make({finger(1,400),finger(2,1000)}),wheel));
  assert(pinch.update(make({finger(1,300),finger(2,1100)}),wheel) && wheel==2);
  assert(pinch.update(make({finger(1,400),finger(2,1000)}),wheel) && wheel==-2);
  {
    // Two-finger vertical scroll: both contacts move up by 96 counts.
    uint8_t frame[52]={52,0,4};
    auto put=[&](int slot,int id,int x,int y){
      uint8_t *s=frame+3+5*slot;
      s[0]=uint8_t((id<<4)|3); s[1]=uint8_t(x);s[2]=uint8_t(x>>8);
      s[3]=uint8_t(y);s[4]=uint8_t(y>>8);
    };
    frame[30]=2;
    put(0,1,500,1000); put(1,2,900,1000);
    Fa401Gestures gestures; Fa401MouseReport out;
    assert(gestures.process(frame,sizeof(frame),0,out) && !out.wheel);
    put(0,1,500,904); put(1,2,900,904);
    assert(gestures.process(frame,sizeof(frame),10,out) && out.wheel==-1);
  }
  {
    // Slow single-finger motion: one sensor count per frame must still move.
    uint8_t frame[52]={52,0,4}; frame[30]=1;
    auto put=[&](int x,int y){
      uint8_t *s=frame+3;
      s[0]=0x13; s[1]=uint8_t(x);s[2]=uint8_t(x>>8);
      s[3]=uint8_t(y);s[4]=uint8_t(y>>8);
    };
    Fa401Gestures gestures; Fa401MouseReport out;
    put(1000,1000); assert(gestures.process(frame,sizeof(frame),0,out));
    int moved=0;
    for (int i=0;i<10;++i) {
      put(1001+i,1000);
      assert(gestures.process(frame,sizeof(frame),10u*(i+1),out));
      moved+=out.x;
    }
    assert(moved>0);
  }
  for (unsigned fingers:{3u,4u}) {
    Swipe swipe;
    Scan s;
    s.count=fingers;
    for(unsigned i=0;i<fingers;++i) {auto p=finger(i,100+100*i);memcpy(s.contacts[i],p.data(),5);}
    assert(!swipe.update(s).key);
    for(unsigned i=0;i<fingers;++i) s.contacts[i][4]=3;
    auto key=swipe.update(s);assert(key.mods==8 && key.key==0x2b);
    assert(!swipe.update(s).key);
  }
  const auto a=finger(1,300), b=finger(2,800), c=finger(3,1400), d=finger(4,2000), e=finger(5,3000);
  Scan s=make({a,b,c,d,e}), parsed;
  uint8_t raw[52]={52,0,4};
  memcpy(raw+3,s.contacts,25); raw[28]=123;raw[30]=5;raw[31]=1;
  assert(decode(raw,52,parsed));uint8_t p[size];
  parsed.packet(0,p);assert(p[17]==5 && p[18]==1 && p[15]==123 &&
    !memcmp(p+10,c.data(),5));
  parsed.packet(3,p);assert(!p[17] && p[15]==123 &&
    !memcmp(p,d.data(),5) && !memcmp(p+5,e.data(),5) && p[10]==0);
  raw[30]=6;assert(!decode(raw,52,parsed));raw[30]=5;
  raw[8]=raw[3];assert(!decode(raw,52,parsed));assert(!decode(raw,32,parsed));
  AnchorTap chord;
  s=make({a});assert(!chord.filter(s,0));
  s=make({b,a});assert(!chord.filter(s,600) && s.count==1 && s.contacts[0][0]==a[0]);
  s=make({a,finger(2,800,1)});assert(chord.filter(s,700) && s.count==1);
  s=make({a});assert(!chord.filter(s,710));
  s=make({a,b});assert(!chord.filter(s,900) && s.count==1);
  s=make({a});assert(chord.filter(s,950));
  // Suppression ends if the second finger moves (>110 units), a third joins,
  // the anchor lifts, or the 500 ms tap window expires.
  for (int action=0;action<4;++action) {
    chord={};s=make({a});chord.filter(s,0);s=make({a,b});chord.filter(s,500);
    s= action==0 ? make({a,finger(2,950)}) : action==1 ? make({a,b,c}) :
       action==2 ? make({b}) : make({a,b});
    unsigned original=s.count;assert(!chord.filter(s,action==3?1050:550) && s.count==original);
    s=make({a});assert(!chord.filter(s,1100));
  }
  chord={};s=make({a});chord.filter(s,0);s=make({a,b});assert(!chord.filter(s,40) && s.count==2);
  s=make({a,b,c,d});assert(!chord.filter(s,100) && s.count==4);
  std::puts("HID report map, five contacts, hybrid fragments, anchor tap and gesture exclusions passed");
}
