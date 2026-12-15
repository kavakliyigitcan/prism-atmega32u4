#pragma once
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

void nativeTimerInit(void);
uint32_t nativeMicros(void);
uint32_t nativeSeconds(void);
void nativeTimerPoll(void);

#ifdef __cplusplus
}
#endif
