#pragma once
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

void adcPwmInit(void);
uint16_t adcReadTempRaw(void);      // on-die temperature sensor, 2.56 V reference
uint16_t adcReadBandgapRaw(void);   // internal 1.1 V bandgap measured against AVcc
uint16_t adcReadPinRaw(uint8_t ch); // single-ended channel 0..7 against AVcc (A0 = 7, A1 = 6)
void pwmSetLed(uint8_t duty);       // Timer4 fast PWM on OC4A / PC7 (Leonardo D13 LED)

#ifdef __cplusplus
}
#endif
