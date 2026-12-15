/* PHASE 8: Pure Register-Level ATmega32U4 EEPROM Driver (Wear-Aware, Interrupt-Safe) */
#include "native_eeprom.h"
#include <avr/io.h>
#include <avr/interrupt.h>

uint8_t nativeEepRead(uint16_t addr) {
  while (EECR & (1 << EEPE));
  EEAR = addr;
  EECR |= (1 << EERE);
  return EEDR;
}

void nativeEepUpdate(uint16_t addr, uint8_t val) {
  if (nativeEepRead(addr) == val) return; // wear-aware: skip identical byte!
  while (EECR & (1 << EEPE));
  uint8_t sreg = SREG;
  cli();
  EEAR = addr;
  EEDR = val;
  EECR |= (1 << EEMPE);
  EECR |= (1 << EEPE);
  SREG = sreg;
}
