#include "avr_metal.h"
#include "native_adc_pwm.h"
#include "native_eeprom.h"
#include "native_timer.h"
#include "runtime.h"
#include "usb_cdc.h"
#include <cstdio>
#include <cstdlib>

extern "C" void runtimeInitHardware() {}
extern "C" void runtimeMarkStack() {}
extern "C" uint16_t runtimeStackReserve() { return 900; }
extern "C" void runtimeServiceWdt() {}
extern "C" uint8_t runtimeResetCause() { return 0; }
extern "C" void nativeTimerInit() {}
extern "C" uint32_t nativeMicros() { return 0; }  // Tests feed identical samples explicitly.
extern "C" uint32_t nativeSeconds() { return 0; }
extern "C" void nativeTimerPoll() {}
extern "C" void adcPwmInit() {}
extern "C" uint16_t adcReadTempRaw() { return 0; }
extern "C" uint16_t adcReadBandgapRaw() { return 0; }
extern "C" uint16_t adcReadPinRaw(uint8_t) { return 0; }
extern "C" void pwmSetLed(uint8_t) {}
extern "C" uint8_t nativeEepRead(uint16_t) { return 0xff; }
extern "C" void nativeEepUpdate(uint16_t, uint8_t) { std::abort(); }
extern "C" void usbInit() {}
extern "C" int16_t usbReadByte() { const int c = std::getchar(); if (c == EOF) std::exit(0); return c; }
extern "C" void usbWriteByte(uint8_t b) { std::putchar(b); }
extern "C" void usbWriteP(PGM_P s) { std::fputs(s, stdout); }
extern "C" void usbWriteLnP(PGM_P s) { usbWriteP(s); std::fputs("\r\n", stdout); }
extern "C" void usbWriteInt32(int32_t v) { std::printf("%ld", static_cast<long>(v)); }
extern "C" void usbWriteUint32(uint32_t v) { std::printf("%lu", static_cast<unsigned long>(v)); }
extern "C" void usbFlush() { std::fflush(stdout); }
extern "C" void usbEnterBootloader() { std::abort(); }
extern "C" bool usbHidTapKey(uint8_t, uint8_t) { std::abort(); }
extern "C" int16_t metalDot6I4Cpp(const uint8_t* p, const int8_t* x) {
  int16_t v = 0;
  for (int i = 0; i < 6; ++i) {
    const int n = (p[i / 2] >> ((i & 1) * 4)) & 15;
    v += (n < 8 ? n : n - 16) * x[i];
  }
  return v;
}
extern "C" int16_t metalDot6I4Asm(const uint8_t* p, const int8_t* x) { return metalDot6I4Cpp(p, x); }
extern "C" uint16_t metalCrc16(uint16_t crc, uint8_t b) {
  crc ^= b;
  for (unsigned i = 0; i < 8; ++i) crc = (crc >> 1) ^ ((crc & 1) ? 0xA001 : 0);
  return crc;
}
