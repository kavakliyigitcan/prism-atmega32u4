/* PHASE 5: PRISM METAL V5 — AVR MULS Inline Assembly & CRC-16 (Full AVR ABI Compliant) */
#include "avr_metal.h"
#include <util/crc16.h>

__attribute__((noinline))
int16_t metalDot8Cpp(const int8_t* w, const int8_t* x) {
  int16_t sum = 0;
  for (uint8_t i = 0; i < 8; ++i) sum += (int16_t)w[i] * (int16_t)x[i];
  return sum;
}

__attribute__((noinline))
int16_t metalDot8Asm(const int8_t* w, const int8_t* x) {
  int16_t sum = 0;
  uint8_t cnt = 8;
  int8_t a, b;
  asm volatile (
    "1: ld %[a], %a[wp]+\n\t"
    "   ld %[b], %a[xp]+\n\t"
    "   muls %[a], %[b]\n\t"
    "   add %A[sum], r0\n\t"
    "   adc %B[sum], r1\n\t"
    "   dec %[cnt]\n\t"
    "   brne 1b\n\t"
    "   clr __zero_reg__\n\t"
    : [sum] "+r" (sum), [wp] "+e" (w), [xp] "+e" (x), [cnt] "+r" (cnt), [a] "=&d" (a), [b] "=&d" (b)
    :
    : "r0", "r1"
  );
  return sum;
}

__attribute__((noinline))
int16_t metalDot4Asm(const int8_t* w, const int8_t* x) {
  int16_t sum = 0;
  uint8_t cnt = 4;
  int8_t a, b;
  asm volatile (
    "1: ld %[a], %a[wp]+\n\t"
    "   ld %[b], %a[xp]+\n\t"
    "   muls %[a], %[b]\n\t"
    "   add %A[sum], r0\n\t"
    "   adc %B[sum], r1\n\t"
    "   dec %[cnt]\n\t"
    "   brne 1b\n\t"
    "   clr __zero_reg__\n\t"
    : [sum] "+r" (sum), [wp] "+e" (w), [xp] "+e" (x), [cnt] "+r" (cnt), [a] "=&d" (a), [b] "=&d" (b)
    :
    : "r0", "r1"
  );
  return sum;
}

/* Reference C implementation of 6-element packed INT4 dot product (for apples-to-apples bench). */
__attribute__((noinline))
int16_t metalDot6I4Cpp(const uint8_t* wPacked3, const int8_t* x6) {
  int16_t sum = 0;
  for (uint8_t i = 0; i < 6; ++i) {
    uint8_t b = wPacked3[i >> 1];
    uint8_t nib = (i & 1U) ? (b >> 4) : (b & 0x0F);
    int8_t w = (nib & 0x08) ? (int8_t)(nib | 0xF0) : (int8_t)nib;
    sum += (int16_t)w * (int16_t)x6[i];
  }
  return sum;
}

/* 6-element dot product directly from 3 packed INT4 bytes (low nibble first) * int8_t[6]. */
__attribute__((noinline))
int16_t metalDot6I4Asm(const uint8_t* wPacked3, const int8_t* x6) {
  int16_t sum = 0;
  uint8_t cnt = 3;
  int8_t b, lo, xv;
  asm volatile (
    "1: ld %[b], %a[wp]+\n\t"
    "   mov %[lo], %[b]\n\t"
    "   swap %[lo]\n\t"
    "   asr %[lo]\n\t"
    "   asr %[lo]\n\t"
    "   asr %[lo]\n\t"
    "   asr %[lo]\n\t"
    "   ld %[xv], %a[xp]+\n\t"
    "   muls %[lo], %[xv]\n\t"
    "   add %A[sum], r0\n\t"
    "   adc %B[sum], r1\n\t"
    "   asr %[b]\n\t"
    "   asr %[b]\n\t"
    "   asr %[b]\n\t"
    "   asr %[b]\n\t"
    "   ld %[xv], %a[xp]+\n\t"
    "   muls %[b], %[xv]\n\t"
    "   add %A[sum], r0\n\t"
    "   adc %B[sum], r1\n\t"
    "   dec %[cnt]\n\t"
    "   brne 1b\n\t"
    "   clr __zero_reg__\n\t"
    : [sum] "+r" (sum), [wp] "+e" (wPacked3), [xp] "+e" (x6), [cnt] "+r" (cnt),
      [b] "=&d" (b), [lo] "=&d" (lo), [xv] "=&d" (xv)
    :
    : "r0", "r1"
  );
  return sum;
}

uint16_t metalCrc16(uint16_t crc, uint8_t data) {
  return _crc16_update(crc, data);
}
