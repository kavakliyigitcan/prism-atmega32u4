#pragma once
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

void runtimeInitHardware(void);
void runtimeMarkStack(void);
uint16_t runtimeStackReserve(void);
void runtimeServiceWdt(void);
uint8_t runtimeResetCause(void);

#ifdef __cplusplus
}
#endif
