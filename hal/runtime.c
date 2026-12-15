/* PHASE 1 & 3: PRISM NATIVE RUNTIME + REGISTER ENGINE (Zero Arduino Dependency) */
#include "runtime.h"
#include <avr/io.h>
#include <avr/wdt.h>
#include <avr/interrupt.h>

extern uint8_t __heap_start;
static uint8_t g_mcusr __attribute__((section(".noinit")));

void disableInheritedWatchdog(void) __attribute__((naked, used, section(".init3")));
void disableInheritedWatchdog(void) {
  g_mcusr = MCUSR;
  MCUSR = 0;
  wdt_disable();
}

void runtimeInitHardware(void) {
  // Disable unused peripherals safely (PHASE 3: PRR0 / PRR1)
  ADCSRA = 0; // ADC off
  PRR0 = (1 << PRTWI) | (1 << PRTIM0) | (1 << PRSPI) | (1 << PRADC);
  PRR1 = (1 << PRTIM3) | (1 << PRUSART1);
  // Keep USB (PRUSB=0), Timer1 (PRTIM1=0), EEPROM, PLL, WDT enabled.
  // All GPIO stay safe default inputs (heater/MOSFET/motor physically disconnected).
}

void runtimeMarkStack(void) {
  uint8_t* p = &__heap_start;
  uint8_t* sp = (uint8_t*)SP - 16;
  while (p < sp) *p++ = 0xA5;
}

uint16_t runtimeStackReserve(void) {
  const uint8_t* p = &__heap_start;
  const uint8_t* sp = (const uint8_t*)SP;
  uint16_t freeBytes = 0;
  while (p < sp && *p == 0xA5) { ++p; ++freeBytes; }
  return freeBytes;
}

void runtimeServiceWdt(void) {
  if (*(volatile uint16_t*)0x0800 != 0x7777) wdt_reset();
}

uint8_t runtimeResetCause(void) { return g_mcusr; }
