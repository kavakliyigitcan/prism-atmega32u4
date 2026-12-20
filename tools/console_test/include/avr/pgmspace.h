#pragma once
#include <stdint.h>
#include <cstring>
using PGM_P = const char*;
#define PSTR(s) (s)
#define PROGMEM
#define strcmp_P std::strcmp
#define strncmp_P std::strncmp
#define memcpy_P std::memcpy
inline uint8_t pgm_read_byte(uintptr_t) { return 0xff; }
template<class T> uint8_t pgm_read_byte(const T* p) { return static_cast<uint8_t>(*p); }
