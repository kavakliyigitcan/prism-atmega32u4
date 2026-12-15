/* PHASE 4: PRISM NATIVE TIME — 16-bit Timer1 (/64 = 4 us/tick, ~3.81 Hz overflow vs Arduino's 976 Hz Timer0!) */
#include "native_timer.h"
#include <avr/io.h>
#include <avr/interrupt.h>

static volatile uint16_t g_t1Ovf = 0;
static uint32_t g_lastSecUs = 0;
static uint32_t g_seconds = 0;

ISR(TIMER1_OVF_vect) {
  ++g_t1Ovf;
}

void nativeTimerInit(void) {
  TCCR1A = 0;
  TCCR1B = (1 << CS11) | (1 << CS10); // prescaler /64 -> 4 us per tick at 16 MHz
  TCNT1 = 0;
  TIFR1 = (1 << TOV1);
  TIMSK1 = (1 << TOIE1);
  g_t1Ovf = 0;
  g_lastSecUs = 0;
  g_seconds = 0;
}

uint32_t nativeMicros(void) {
  uint8_t sreg = SREG;
  cli();
  uint16_t ovf = g_t1Ovf;
  uint16_t cnt = TCNT1;
  if ((TIFR1 & (1 << TOV1)) && cnt < 0x8000) ++ovf;
  SREG = sreg;
  return (((uint32_t)ovf << 16) | cnt) << 2; // * 4 us
}

void nativeTimerPoll(void) {
  uint32_t now = nativeMicros();
  if ((uint32_t)(now - g_lastSecUs) >= 1000000UL) {
    g_lastSecUs += 1000000UL;
    ++g_seconds;
  }
}

uint32_t nativeSeconds(void) { return g_seconds; }
