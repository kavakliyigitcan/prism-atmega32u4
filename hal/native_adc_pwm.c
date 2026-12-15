/* Register-level ADC + Timer4 PWM driver for ATmega32U4 (no Arduino core). */
#include "native_adc_pwm.h"
#include <avr/io.h>

static uint16_t convert(uint8_t admux, uint8_t mux5) {
  ADMUX = admux;
  ADCSRB = (uint8_t)((ADCSRB & (uint8_t)~(1 << MUX5)) | (mux5 ? (1 << MUX5) : 0));
  /* First conversion after a mux/reference change is discarded. */
  for (uint8_t i = 0; i < 2; ++i) {
    ADCSRA |= (1 << ADSC);
    while (ADCSRA & (1 << ADSC)) {}
  }
  return ADC;
}

void adcPwmInit(void) {
  PRR0 &= (uint8_t)~(1 << PRADC);
  ADCSRA = (1 << ADEN) | (1 << ADPS2) | (1 << ADPS1) | (1 << ADPS0); /* /128 -> 125 kHz */
  DIDR0 |= (1 << ADC7D) | (1 << ADC6D);
  DDRC |= (1 << 7);
  TC4H = 0; OCR4C = 255;
  TCCR4A = (1 << COM4A1) | (1 << PWM4A);
  TCCR4B = (1 << CS42) | (1 << CS41) | (1 << CS40); /* /64 -> ~976 Hz */
  TC4H = 0; OCR4A = 0;
}

uint16_t adcReadTempRaw(void)    { return convert((1 << REFS1) | (1 << REFS0) | 0x07, 1); }
uint16_t adcReadBandgapRaw(void) { return convert((1 << REFS0) | 0x1E, 0); }
uint16_t adcReadPinRaw(uint8_t ch) { return convert((uint8_t)((1 << REFS0) | (ch & 0x07)), 0); }
void pwmSetLed(uint8_t duty) { TC4H = 0; OCR4A = duty; }
