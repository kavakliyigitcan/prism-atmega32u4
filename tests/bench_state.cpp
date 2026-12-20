#include "../src/nn_int4.h"
#include "../src/micro_vm.h"
#include "../hal/avr_metal.h"
#include <cassert>
#include <cstring>
#include <string>
#define PROGMEM
#define PSTR(s) s
#define memcpy_P std::memcpy
extern "C" void runtimeServiceWdt() {}
int16_t metalDot6I4Asm(const uint8_t* p,const int8_t* x) {
  int16_t sum=0;
  for (unsigned i=0;i<NnIn;++i) {
    int k=(p[i/2]>>(i%2*4))&15;
    sum+=static_cast<int16_t>((k<8?k:k-16)*x[i]);
  }
  return sum;
}
int16_t metalDot6I4Cpp(const uint8_t* p,const int8_t* x) { return metalDot6I4Asm(p,x); }
static unsigned adcCalls;
uint16_t adcReadTempRaw() { ++adcCalls;return 100; }
uint16_t adcReadBandgapRaw() { ++adcCalls;return 101; }
uint16_t adcReadPinRaw(uint8_t pin) { ++adcCalls;return 102+pin; }
uint32_t nativeMicros() { static uint32_t t;return ++t; }
uint16_t runtimeStackReserve() { return 123; }
static std::string output;
void usbWriteP(const char* s) { output+=s; }
void usbWriteUint32(uint32_t x) { output+=std::to_string(x); }
void nl() { output+='\n'; }

#include "bench_from_firmware.h"

int main() {
  nnReset(16);
  for (unsigned i=0;i<150;++i) {
    int8_t x[6]={int8_t(i%29),4,5,9,-3,0}, y[4]={11,21,-43,-9}, p[4];
    nnOnlineStep(x,y,p);
  }
  for (unsigned i=0;i<NnHid;++i) nn.hUtil[i]=uint8_t(i+100);
  uint8_t snapshot[sizeof(Nn)];
  std::memcpy(snapshot,&nn,sizeof(nn));
  doBench();
  assert(!std::memcmp(snapshot,&nn,sizeof(nn)));
  assert(adcCalls==4);
  assert(output.find("dot_eq=1")!=std::string::npos);
  assert(output.find("autotune_us=0 autotune_skipped=1")!=std::string::npos);
}
