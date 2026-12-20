#include "../src/nn_int4.h"
#include "../hal/avr_metal.h"
#include <cassert>
#include <cstring>
extern "C" void runtimeServiceWdt() {}
int16_t metalDot6I4Asm(const uint8_t* packed, const int8_t* x) {
  int16_t sum=0;
  for (unsigned i=0;i<NnIn;++i) {
    int w=(packed[i/2]>>(i%2*4))&15;
    sum+=static_cast<int16_t>((w<8?w:w-16)*x[i]);
  }
  return sum;
}
int main() {
  nnReset(16);
  std::memset(nn.r1,0x12,sizeof nn.r1); std::memset(nn.r2,0xe1,sizeof nn.r2);
  const Nn snapshot=nn; nnSaveState();
  nn.activeMask=0;
  std::memset(nn.w1,0,sizeof nn.w1); std::memset(nn.w2,0,sizeof nn.w2);
  std::memset(nn.b1,0,sizeof nn.b1); std::memset(nn.b2,1,sizeof nn.b2);
  std::memset(nn.r1,0,sizeof nn.r1); std::memset(nn.r2,0,sizeof nn.r2);
  nnRestoreState();
  assert(nn.activeMask==snapshot.activeMask);
  assert(!std::memcmp(nn.w1,snapshot.w1,sizeof nn.w1)); assert(!std::memcmp(nn.w2,snapshot.w2,sizeof nn.w2));
  assert(!std::memcmp(nn.b1,snapshot.b1,sizeof nn.b1)); assert(!std::memcmp(nn.b2,snapshot.b2,sizeof nn.b2));
  assert(!std::memcmp(nn.r1,snapshot.r1,sizeof nn.r1)); assert(!std::memcmp(nn.r2,snapshot.r2,sizeof nn.r2));
  nnReset(16);
  std::memset(nn.w1,0,sizeof nn.w1); std::memset(nn.w2,0,sizeof nn.w2);
  std::memset(nn.b1,0,sizeof nn.b1); std::memset(nn.b2,0,sizeof nn.b2);
  nn.replayCnt=6;
  for(unsigned i=0;i<6;++i) for(auto& y:nn.replay[i].y) y=i<4?127:-127;
  const auto rng=nn.rng; nnAutoTune();
  assert(nn.growCnt==0 && nn.rbCnt==2 && nn.rng==rng && nn.lrThresh==3);
  for(auto b:nn.b2) assert(b==0);
}
