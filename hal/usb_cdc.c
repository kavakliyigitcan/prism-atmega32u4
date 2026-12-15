/* Bare-Metal ATmega32U4 Composite USB CDC ACM + HID Keyboard Driver (Zero Arduino Core)
 * Endpoints: EP0 Ctrl (64B), EP1 CDC Int IN (16B), EP2 CDC Bulk OUT (64B),
 *            EP3 CDC Bulk IN (64B), EP4 HID Int IN (8B).
 * VID=0x2341 PID=0x8036 (IAD composite: Windows usbser.sys + hidusb.sys), Caterina 1200-baud touch.
 */
#include "usb_cdc.h"
#include <avr/io.h>
#include <avr/interrupt.h>
#include <avr/wdt.h>
#include <util/delay.h>
#include <string.h>

#define EP0_SIZE   64
#define EP_CDC_INT 1
#define EP_CDC_OUT 2
#define EP_CDC_IN  3
#define EP_HID_IN  4

static volatile uint8_t g_usbConfig = 0;
static volatile uint8_t g_dtr = 0;
static volatile uint8_t g_lineCoding[7] = {0x00, 0xC2, 0x01, 0x00, 0x00, 0x00, 0x08}; // 115200 8N1
static uint8_t g_txPending = 0;

static const uint8_t PROGMEM kDeviceDesc[18] = {
  18, 0x01,             // bLength, DEVICE
  0x00, 0x02,           // bcdUSB 2.00
  0xEF, 0x02, 0x01,     // Misc / Common / IAD (Composite Device)
  EP0_SIZE,             // bMaxPacketSize0
  0x41, 0x23,           // idVendor = 0x2341
  0x36, 0x80,           // idProduct = 0x8036
  0x00, 0x01,           // bcdDevice 1.00
  1, 2, 0,              // iManufacturer, iProduct, iSerialNumber
  1                     // bNumConfigurations
};

// Standard Boot-Keyboard HID Report Descriptor (63 B)
static const uint8_t PROGMEM kHidReportDesc[63] = {
  0x05, 0x01,       // Usage Page (Generic Desktop)
  0x09, 0x06,       // Usage (Keyboard)
  0xA1, 0x01,       // Collection (Application)
  0x05, 0x07,       //   Usage Page (Key Codes)
  0x19, 0xE0,       //   Usage Minimum (224)
  0x29, 0xE7,       //   Usage Maximum (231)
  0x15, 0x00,       //   Logical Minimum (0)
  0x25, 0x01,       //   Logical Maximum (1)
  0x75, 0x01,       //   Report Size (1)
  0x95, 0x08,       //   Report Count (8)
  0x81, 0x02,       //   Input (Data, Variable, Absolute) - Modifier byte
  0x95, 0x01,       //   Report Count (1)
  0x75, 0x08,       //   Report Size (8)
  0x81, 0x01,       //   Input (Constant) - Reserved byte
  0x95, 0x05,       //   Report Count (5)
  0x75, 0x01,       //   Report Size (1)
  0x05, 0x08,       //   Usage Page (LEDs)
  0x19, 0x01,       //   Usage Minimum (1)
  0x29, 0x05,       //   Usage Maximum (5)
  0x91, 0x02,       //   Output (Data, Variable, Absolute) - LED report
  0x95, 0x01,       //   Report Count (1)
  0x75, 0x03,       //   Report Size (3)
  0x91, 0x01,       //   Output (Constant) - LED padding
  0x95, 0x06,       //   Report Count (6)
  0x75, 0x08,       //   Report Size (8)
  0x15, 0x00,       //   Logical Minimum (0)
  0x25, 0x6F,       //   Logical Maximum (111, covers F13..F24)
  0x05, 0x07,       //   Usage Page (Key Codes)
  0x19, 0x00,       //   Usage Minimum (0)
  0x29, 0x6F,       //   Usage Maximum (111)
  0x81, 0x00,       //   Input (Data, Array) - Key array (6 bytes)
  0xC0              // End Collection
};

// Config (9) + IAD(8) + CDC(58) + HID(25) = 100 bytes
static const uint8_t PROGMEM kConfigDesc[100] = {
  // Configuration Descriptor (9 B)
  9, 0x02, 100, 0, 3, 1, 0, 0x80, 50,
  // IAD for CDC (Interfaces 0..1) (8 B)
  8, 0x0B, 0, 2, 0x02, 0x02, 0x01, 0,
  // Interface 0: CDC Control (9 B)
  9, 0x04, 0, 0, 1, 0x02, 0x02, 0x01, 0,
  // CDC Header Functional Descriptor (5 B)
  5, 0x24, 0x00, 0x10, 0x01,
  // CDC Call Management Functional Descriptor (5 B)
  5, 0x24, 0x01, 0x01, 1,
  // CDC ACM Functional Descriptor (4 B)
  4, 0x24, 0x02, 0x06,
  // CDC Union Functional Descriptor (5 B)
  5, 0x24, 0x06, 0, 1,
  // Endpoint 1: Interrupt IN (7 B)
  7, 0x05, 0x80 | EP_CDC_INT, 0x03, 16, 0, 0x40,
  // Interface 1: CDC Data (9 B)
  9, 0x04, 1, 0, 2, 0x0A, 0x00, 0x00, 0,
  // Endpoint 2: Bulk OUT (7 B)
  7, 0x05, EP_CDC_OUT, 0x02, 64, 0, 0,
  // Endpoint 3: Bulk IN (7 B)
  7, 0x05, 0x80 | EP_CDC_IN, 0x02, 64, 0, 0,
  // Interface 2: HID Keyboard (9 B)
  9, 0x04, 2, 0, 1, 0x03, 0x00, 0x00, 0,
  // HID Descriptor (9 B) — offset 84 in kConfigDesc
  9, 0x21, 0x11, 0x01, 0x00, 1, 0x22, sizeof(kHidReportDesc), 0,
  // Endpoint 4: Interrupt IN (7 B, 8 B packet, 10 ms interval)
  7, 0x05, 0x80 | EP_HID_IN, 0x03, 8, 0, 10
};

static const uint8_t PROGMEM kStr0[] = {4, 0x03, 0x09, 0x04};
static const uint8_t PROGMEM kStr1[] = {12, 0x03, 'P',0,'R',0,'I',0,'S',0,'M',0};
static const uint8_t PROGMEM kStr2[] = {26, 0x03, 'L',0,'E',0,'O',0,'N',0,'-',0,'S',0,'I',0,'L',0,'I',0,'C',0,'O',0,'N',0};

static void ep0SendPgm(const uint8_t* ptr, uint8_t len, uint16_t wLength) {
  if (len > wLength) len = (uint8_t)wLength;
  while (len > 0) {
    uint8_t n = len > EP0_SIZE ? EP0_SIZE : len;
    while (!(UEINTX & (1 << TXINI))) {
      if (UEINTX & (1 << RXOUTI)) return;
    }
    for (uint8_t i = 0; i < n; ++i) UEDATX = pgm_read_byte(ptr++);
    UEINTX = (uint8_t)~(1 << TXINI);
    len -= n;
  }
  while (!(UEINTX & ((1 << RXOUTI) | (1 << TXINI))));
  if (UEINTX & (1 << RXOUTI)) UEINTX = (uint8_t)~(1 << RXOUTI);
}

void usbEnterBootloader(void) {
  cli();
  UDCON = 1;
  USBCON = (1 << FRZCLK);
  UCSR1B = 0;
  *(volatile uint16_t*)0x0800 = 0x7777;
  wdt_enable(WDTO_120MS);
  for (;;) {}
}

ISR(USB_GEN_vect) {
  uint8_t udint = UDINT;
  UDINT = 0;
  if (udint & (1 << EORSTI)) {
    UENUM = 0;
    UECONX = (1 << EPEN);
    UECFG0X = 0x00;
    UECFG1X = 0x32;
    UEIENX = (1 << RXSTPE);
    g_usbConfig = 0;
    g_dtr = 0;
    g_txPending = 0;
  }
}

ISR(USB_COM_vect) {
  UENUM = 0;
  uint8_t intx = UEINTX;
  if (!(intx & (1 << RXSTPI))) return;

  uint8_t bmReq = UEDATX;
  uint8_t bReq  = UEDATX;
  uint16_t wVal = UEDATX; wVal |= ((uint16_t)UEDATX << 8);
  uint16_t wIdx = UEDATX; wIdx |= ((uint16_t)UEDATX << 8);
  uint16_t wLen = UEDATX; wLen |= ((uint16_t)UEDATX << 8);
  UEINTX = (uint8_t)~((1 << RXSTPI) | (1 << RXOUTI) | (1 << TXINI));

  if ((bmReq & 0x60) == 0x00) { // Standard request
    if (bReq == 0x06) { // GET_DESCRIPTOR
      uint8_t dtype = (uint8_t)(wVal >> 8);
      uint8_t didx  = (uint8_t)(wVal & 0xFF);
      if (dtype == 0x01)      { ep0SendPgm(kDeviceDesc, sizeof(kDeviceDesc), wLen); return; }
      else if (dtype == 0x02) { ep0SendPgm(kConfigDesc, sizeof(kConfigDesc), wLen); return; }
      else if (dtype == 0x21 && wIdx == 2) { ep0SendPgm(kConfigDesc + 84, 9, wLen); return; }
      else if (dtype == 0x22 && wIdx == 2) { ep0SendPgm(kHidReportDesc, sizeof(kHidReportDesc), wLen); return; }
      else if (dtype == 0x03) {
        if (didx == 0)      { ep0SendPgm(kStr0, sizeof(kStr0), wLen); return; }
        else if (didx == 1) { ep0SendPgm(kStr1, sizeof(kStr1), wLen); return; }
        else if (didx == 2) { ep0SendPgm(kStr2, sizeof(kStr2), wLen); return; }
      }
    } else if (bReq == 0x05) { // SET_ADDRESS
      UEINTX = (uint8_t)~(1 << TXINI);
      while (!(UEINTX & (1 << TXINI)));
      UDADDR = (uint8_t)(wVal & 0x7F) | (1 << ADDEN);
      return;
    } else if (bReq == 0x09) { // SET_CONFIGURATION
      g_usbConfig = (uint8_t)wVal;
      UEINTX = (uint8_t)~(1 << TXINI);
      if (g_usbConfig == 0) {
        for (uint8_t ep = 1; ep <= 4; ++ep) { UENUM = ep; UECONX = 0; }
        g_dtr = 0;
      } else {
        UENUM = EP_CDC_INT; UECONX = (1 << EPEN); UECFG0X = 0xC1; UECFG1X = 0x12; // Int IN 16B 1-bank
        UENUM = EP_CDC_OUT; UECONX = (1 << EPEN); UECFG0X = 0x80; UECFG1X = 0x32; // Bulk OUT 64B 1-bank
        UENUM = EP_CDC_IN;  UECONX = (1 << EPEN); UECFG0X = 0x81; UECFG1X = 0x32; // Bulk IN 64B 1-bank
        UENUM = EP_HID_IN;  UECONX = (1 << EPEN); UECFG0X = 0xC1; UECFG1X = 0x02; // Int IN 8B 1-bank
        UERST = 0x1E; UERST = 0;
      }
      g_txPending = 0;
      return;
    } else if (bReq == 0x08) { // GET_CONFIGURATION
      while (!(UEINTX & (1 << TXINI)));
      UEDATX = g_usbConfig;
      UEINTX = (uint8_t)~(1 << TXINI);
      return;
    } else if (bReq == 0x00) { // GET_STATUS
      while (!(UEINTX & (1 << TXINI)));
      UEDATX = 0; UEDATX = 0;
      UEINTX = (uint8_t)~(1 << TXINI);
      return;
    } else if (bReq == 0x01 || bReq == 0x03) {
      UEINTX = (uint8_t)~(1 << TXINI);
      return;
    }
  } else if ((bmReq & 0x60) == 0x20) { // Class request
    if (wIdx == 2) { // HID Class requests
      if (bReq == 0x0A || bReq == 0x0B) { // SET_IDLE / SET_PROTOCOL
        UEINTX = (uint8_t)~(1 << TXINI);
        return;
      } else if (bReq == 0x01) { // GET_REPORT (8 zero bytes)
        while (!(UEINTX & (1 << TXINI)));
        for (uint8_t i = 0; i < 8; ++i) UEDATX = 0;
        UEINTX = (uint8_t)~(1 << TXINI);
        return;
      } else if (bReq == 0x03) { // GET_PROTOCOL
        while (!(UEINTX & (1 << TXINI)));
        UEDATX = 1;
        UEINTX = (uint8_t)~(1 << TXINI);
        return;
      }
    } else if (bReq == 0x20) { // CDC SET_LINE_CODING
      while (!(UEINTX & (1 << RXOUTI)));
      for (uint8_t i = 0; i < 7; ++i) g_lineCoding[i] = UEDATX;
      UEINTX = (uint8_t)~(1 << RXOUTI);
      UEINTX = (uint8_t)~(1 << TXINI);
      return;
    } else if (bReq == 0x21) { // CDC GET_LINE_CODING
      while (!(UEINTX & (1 << TXINI)));
      for (uint8_t i = 0; i < 7; ++i) UEDATX = g_lineCoding[i];
      UEINTX = (uint8_t)~(1 << TXINI);
      return;
    } else if (bReq == 0x22) { // CDC SET_CONTROL_LINE_STATE
      uint8_t newDtr = (uint8_t)(wVal & 0x01);
      g_dtr = newDtr;
      UEINTX = (uint8_t)~(1 << TXINI);
      uint32_t baud = (uint32_t)g_lineCoding[0] | ((uint32_t)g_lineCoding[1] << 8) |
                      ((uint32_t)g_lineCoding[2] << 16) | ((uint32_t)g_lineCoding[3] << 24);
      if (baud == 1200UL && !newDtr) {
        *(volatile uint16_t*)0x0800 = 0x7777;
        wdt_enable(WDTO_120MS);
        for (;;) {}
      }
      return;
    }
  }
  UECONX = (1 << STALLRQ) | (1 << EPEN);
}

void usbInit(void) {
  UHWCON = (1 << UVREGE);
  USBCON = (1 << USBE) | (1 << FRZCLK);
  PLLCSR = (1 << PINDIV) | (1 << PLLE);
  for (uint16_t t = 0; t < 60000U && !(PLLCSR & (1 << PLOCK)); ++t) {}
  if (!(PLLCSR & (1 << PLOCK))) return;  // don't wedge boot if USB PLL fails to lock
  USBCON = (1 << USBE) | (1 << OTGPADE);
  UDCON = 0;
  UDIEN = (1 << EORSTE);
  g_usbConfig = 0;
  g_dtr = 0;
  g_txPending = 0;
}

bool usbConfigured(void) { return g_usbConfig != 0; }
bool usbDtr(void) { return g_dtr != 0; }

bool usbHidSendReport(uint8_t mod, uint8_t key) {
  if (!g_usbConfig) return false;
  uint16_t timeout = 10000;
  while (timeout--) {
    uint8_t sreg = SREG; cli();
    UENUM = EP_HID_IN;
    if (UEINTX & (1 << TXINI)) {
      UEDATX = mod;
      UEDATX = 0;
      UEDATX = key;
      for (uint8_t i = 0; i < 5; ++i) UEDATX = 0;
      UEINTX = (uint8_t)~((1 << TXINI) | (1 << FIFOCON));
      SREG = sreg;
      return true;
    }
    SREG = sreg;
  }
  return false;
}

bool usbHidTapKey(uint8_t mod, uint8_t key) {
  if (!usbHidSendReport(mod, key)) return false;
  _delay_ms(12);
  for (uint8_t tries = 0; tries < 3; ++tries) {
    if (usbHidSendReport(0, 0)) return true;
    _delay_ms(4);
  }
  return false;
}

int16_t usbReadByte(void) {
  if (!g_usbConfig) return -1;
  uint8_t sreg = SREG; cli();
  UENUM = EP_CDC_OUT;
  if (!(UEINTX & (1 << RXOUTI))) { SREG = sreg; return -1; }
  if (UEBCLX == 0) {
    UEINTX = (uint8_t)~((1 << RXOUTI) | (1 << FIFOCON));
    SREG = sreg;
    return -1;
  }
  uint8_t b = UEDATX;
  if (UEBCLX == 0) UEINTX = (uint8_t)~((1 << RXOUTI) | (1 << FIFOCON));
  SREG = sreg;
  return (int16_t)b;
}

void usbFlush(void) {
  if (!g_usbConfig || !g_txPending) return;
  uint8_t sreg = SREG; cli();
  UENUM = EP_CDC_IN;
  UEINTX = (uint8_t)~((1 << TXINI) | (1 << FIFOCON));
  g_txPending = 0;
  SREG = sreg;
}

void usbWriteByte(uint8_t b) {
  if (!g_usbConfig) return;
  uint16_t timeout = 40000;
  while (timeout--) {
    uint8_t sreg = SREG; cli();
    UENUM = EP_CDC_IN;
    if (UEINTX & (1 << TXINI)) {
      UEDATX = b;
      g_txPending = 1;
      if (UEBCLX >= 63) {
        UEINTX = (uint8_t)~((1 << TXINI) | (1 << FIFOCON));
        g_txPending = 0;
      }
      SREG = sreg;
      return;
    }
    SREG = sreg;
  }
}

void usbWriteStr(const char* s) { while (*s) usbWriteByte((uint8_t)*s++); }
void usbWriteP(PGM_P s) {
  uint8_t c;
  while ((c = pgm_read_byte(s++)) != 0) usbWriteByte(c);
}
void usbWriteLnP(PGM_P s) { usbWriteP(s); usbWriteByte('\r'); usbWriteByte('\n'); }

void usbWriteUint32(uint32_t v) {
  char buf[11];
  uint8_t i = 0;
  do { buf[i++] = (char)('0' + (v % 10)); v /= 10; } while (v);
  while (i) usbWriteByte((uint8_t)buf[--i]);
}

void usbWriteInt32(int32_t v) {
  if (v < 0) { usbWriteByte('-'); usbWriteUint32((uint32_t)(-v)); }
  else usbWriteUint32((uint32_t)v);
}
