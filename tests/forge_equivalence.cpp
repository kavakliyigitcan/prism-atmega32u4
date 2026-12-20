#include "../src/micro_vm.h"
#include <array>
#include <cassert>
#include <cstdio>
#include <cstdint>
#include <cstring>

extern "C" void runtimeServiceWdt() {}

// Reference candidate order from the original exhaustive implementation.
bool vmForgeReference(const VmExample*,uint8_t,const VmExample*,uint8_t,
                      uint8_t*,uint8_t&,uint16_t&,uint8_t);
static uint32_t rng = 0x337cb16aU;
static unsigned next() { rng ^= rng << 13; rng ^= rng >> 17; rng ^= rng << 5; return rng; }

int main() {
  std::array<VmExample,8> train{};
  std::array<VmExample,4> val{};
  unsigned saved=0, plain=0, opt=0, passed=0;
  for (unsigned i=0;i<640;++i) {
    uint8_t rule[]={uint8_t(1+next()%16),uint8_t(1+next()%16),uint8_t(1+next()%16)};
    unsigned len=1+i%3;
    if (i%5==1) { rule[0]=0x16;rule[1]=uint8_t(next());len=2; }
    if (i%5==2) { rule[1]=0x16;rule[2]=uint8_t(next());len=3; }
    if (i%5==3) { rule[0]=0x16;rule[1]=uint8_t(next());len=3; }
    const uint8_t tol=(i%2)?4:0;
    auto fill=[&](auto& set,bool training) {
      for(auto& row:set) {
        row.a=static_cast<int16_t>(next());row.b=static_cast<int16_t>(next());
        row.y=vmExec(rule,len,row.a,row.b).r0;
        if (i%5==4) row.y=static_cast<int16_t>(next()); // no-solution controls
        else if(training&&tol) {
          if(row.y>=-32764 && row.y<=32763)row.y+=static_cast<int16_t>(int(next()%9)-4);
        }
      }
    };
    fill(train,true);fill(val,false);
    uint8_t a[VmMaxCode]{},b[VmMaxCode]{},la=0,lb=0;uint16_t ta=0,tb=0;
    bool fa=vmForgeReference(train.data(),8,val.data(),4,a,la,ta,tol);
    bool fb=vmForge(train.data(),8,val.data(),4,b,lb,tb,tol);
    assert(fa==fb && la==lb && std::memcmp(a,b,la)==0 && tb<=ta);
    if(i%5==4){assert(!fa && ta==12816 && tb<=8481);++saved;}
    if(fa) ++passed;
    plain+=ta;opt+=tb;
  }
  uint8_t out[VmMaxCode]{},len=0;uint16_t trials=9;
  assert(!vmForge(train.data(),8,val.data(),0,out,len,trials)&&!trials);
  assert(!vmForge(train.data(),0,val.data(),4,out,len,trials)&&!trials);
  std::printf("640 paired cases, %u matches, %u known no-solution cases; candidates %u -> %u\n",passed,saved,plain,opt);
}
