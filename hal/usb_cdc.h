#pragma once
#include <stdint.h>
#include <stdbool.h>
#include <avr/pgmspace.h>

#ifdef __cplusplus
extern "C" {
#endif

void usbInit(void);
bool usbConfigured(void);
bool usbDtr(void);
int16_t usbReadByte(void);       // returns -1 if none available
void usbWriteByte(uint8_t b);
void usbWriteStr(const char* s);
void usbWriteP(PGM_P s);
void usbWriteLnP(PGM_P s);
void usbWriteInt32(int32_t v);
void usbWriteUint32(uint32_t v);
void usbFlush(void);
void usbEnterBootloader(void);   // Caterina 0x7777 + WDTO_120MS contract

// USB HID Keyboard (Interface 2, EP4 Interrupt IN)
bool usbHidSendReport(uint8_t mod, uint8_t key);
bool usbHidTapKey(uint8_t mod, uint8_t key);

#ifdef __cplusplus
}
#endif
