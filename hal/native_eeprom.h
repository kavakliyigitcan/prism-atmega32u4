#pragma once
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

uint8_t nativeEepRead(uint16_t addr);
void nativeEepUpdate(uint16_t addr, uint8_t val); // wear-aware register-level write

#ifdef __cplusplus
}
#endif
