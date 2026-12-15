#pragma once
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

int16_t metalDot8Cpp(const int8_t* w, const int8_t* x);
int16_t metalDot8Asm(const int8_t* w, const int8_t* x);
int16_t metalDot4Asm(const int8_t* w, const int8_t* x);
int16_t metalDot6I4Cpp(const uint8_t* wPacked3, const int8_t* x6);
int16_t metalDot6I4Asm(const uint8_t* wPacked3, const int8_t* x6);
uint16_t metalCrc16(uint16_t crc, uint8_t data);

#ifdef __cplusplus
}
#endif
