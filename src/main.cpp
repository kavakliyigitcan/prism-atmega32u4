/* ATmega32U4 (Arduino Leonardo) bare-metal firmware, no Arduino core.
 *  - on-chip INT4 network (AVR MULS asm) learning online from chip ADC readings (prequential + replay)
 *  - zero-UB bytecode VM with exhaustive program search & NN->VM crystallization
 *  - composite USB CDC console + USB HID keyboard interface
 *  - A/B CRC-protected EEPROM persistence with autonomous, wear-limited saves
 * Licensed under PolyForm Noncommercial 1.0.0 (see LICENSE).
 */
#include "../hal/runtime.h"
#include "../hal/usb_cdc.h"
#include "../hal/native_timer.h"
#include "../hal/native_adc_pwm.h"
#include "../hal/avr_metal.h"
#include "nn_int4.h"
#include "micro_vm.h"
#include "eeprom_ab.h"
#ifdef PRISM_BINARY_CONSOLE
#include "console_binary.h"
#endif
#include <avr/interrupt.h>
#include <avr/pgmspace.h>
#include <avr/wdt.h>
#include <stdint.h>
#include <string.h>

#define PROMPT "leonardo>\r\n"
#define FW_VERSION "PRISM-ATmega32U4 1.0.0 (Zero Arduino)"
#define HID_KEY_F15 0x6A

namespace {
// ---------------------------------------------------------------- sensing / closed loop
bool autoRun = true, havePrev, hidArmed, vmDriving, eepLoadedAtBoot;
uint16_t rawTemp, rawBg, rawA0, rawA1;
uint8_t duty;
int8_t prevX[NnIn], lastPred[NnOut];
uint32_t lastLoopUs;
uint16_t persist16, zero16;  // 16 x MAE of trivial baselines
uint16_t vmShadowHits, vmShadowTotal, hidEvents;

int8_t clampN(int16_t v) { return v > 64 ? 64 : (v < -64 ? -64 : static_cast<int8_t>(v)); }

void readSensors() {
  rawTemp = adcReadTempRaw(); rawBg = adcReadBandgapRaw();
  rawA0 = adcReadPinRaw(7);   rawA1 = adcReadPinRaw(6);
}

// Auto-ranging normalizer: tracks live min/max per channel (persisted in A/B EEPROM via chScaleValid).
int8_t autoScale(uint8_t ch, uint16_t raw) {
  if (!chScaleValid) { chMin[ch] = raw; chMax[ch] = raw; }
  if (raw < chMin[ch]) chMin[ch] = raw;
  else if (chMin[ch] < raw && (nn.steps & 15UL) == 0) ++chMin[ch];
  if (raw > chMax[ch]) chMax[ch] = raw;
  else if (chMax[ch] > raw && (nn.steps & 15UL) == 0) --chMax[ch];
  uint16_t span = chMax[ch] - chMin[ch];
  if (span < 4U) span = 4U;
  int32_t mid = static_cast<int32_t>(chMin[ch]) + static_cast<int32_t>(span >> 1);
  return clampN(static_cast<int16_t>(((static_cast<int32_t>(raw) - mid) * 128L) / static_cast<int32_t>(span)));
}

void pickActiveChannels(uint8_t& c0, uint8_t& c1) {
  uint8_t span[NnIn];
  for (uint8_t c = 0; c < NnIn; ++c) {
    int8_t lo = 127, hi = -127;
    for (uint8_t i = 0; i < nn.replayCnt; ++i) {
      int8_t v = nn.replay[i].x[c];
      if (v < lo) lo = v;
      if (v > hi) hi = v;
    }
    span[c] = static_cast<uint8_t>(hi - lo);
  }
  c0 = 0; c1 = 1;
  for (uint8_t c = 0; c < NnIn; ++c) if (span[c] > span[c0]) c0 = c;
  c1 = (c0 == 0) ? 1 : 0;
  for (uint8_t c = 0; c < NnIn; ++c) if (c != c0 && span[c] > span[c1]) c1 = c;
}

bool crystallizeToVm(uint8_t& outSlot, uint16_t& outTried) {
  outTried = 0;
  if (nn.replayCnt < 6) return false;
  uint8_t c0 = 0, c1 = 1;
  pickActiveChannels(c0, c1);
  VmExample tr[8], va[4];
  uint8_t nTr = 0, nVa = 0;
  int8_t h[NnHid], y[NnOut];
  for (uint8_t i = 0; i < nn.replayCnt; ++i) {
    nnForward(nn.replay[i].x, h, y, false);
    int16_t a = nn.replay[i].x[c0], b = nn.replay[i].x[c1];
    // Train pairs use denoised neural output; held-out validation pairs use REAL observed target y[0] (strict 0-error)!
    bool dup = false;
    for (uint8_t j = 0; j < nTr; ++j) if (tr[j].a == a && tr[j].b == b) dup = true;
    for (uint8_t j = 0; j < nVa; ++j) if (va[j].a == a && va[j].b == b) dup = true;
    if (dup) continue;
    if (nVa < 3 && (i & 3U) == 3U) va[nVa++] = {a, b, nn.replay[i].y[0]};
    else if (nTr < 8) tr[nTr++] = {a, b, y[0]};
    else if (nVa < 4) va[nVa++] = {a, b, nn.replay[i].y[0]};
  }
  if (nTr < 3 || nVa < 2) return false;
  uint8_t code[VmMaxCode], len = 0;
  if (!vmForge(tr, nTr, va, nVa, code, len, outTried, 4)) return false;
  if (!vmInstall(code, len, outSlot, c0, c1)) return false;
  activeVmSlot = static_cast<int8_t>(outSlot);
  vmShadowHits = 0; vmShadowTotal = 0; vmDriving = false;
  ++nn.crystCnt;
  return true;
}

void autoStep() {
  readSensors();
  int8_t cur[NnOut] = {
    autoScale(0, rawTemp), autoScale(1, rawBg),
    autoScale(2, rawA0),   autoScale(3, rawA1)};
  chScaleValid = true;
  if (havePrev) {
    uint16_t ep = 0, ez = 0;
    for (uint8_t i = 0; i < NnOut; ++i) {
      int16_t dp = static_cast<int16_t>(cur[i]) - prevX[i], dz = cur[i];
      ep += static_cast<uint16_t>(dp < 0 ? -dp : dp); ez += static_cast<uint16_t>(dz < 0 ? -dz : dz);
    }
    ep = static_cast<uint16_t>(ep * 4U); ez = static_cast<uint16_t>(ez * 4U);
    if (nn.steps == 0) { persist16 = ep; zero16 = ez; }
    else {
      persist16 = static_cast<uint16_t>(static_cast<int32_t>(persist16) + ((static_cast<int32_t>(ep) - persist16) >> 4));
      zero16 = static_cast<uint16_t>(static_cast<int32_t>(zero16) + ((static_cast<int32_t>(ez) - zero16) >> 4));
    }
    nnOnlineStep(prevX, cur, lastPred);
    int16_t ctrlVal = lastPred[0];
    vmDriving = false;
    if (activeVmSlot >= 0 && vmMods[activeVmSlot].used) {
      const VmMod& am = vmMods[activeVmSlot];
      VmResult r = vmExec(am.code, am.len, prevX[am.ch0], prevX[am.ch1]);
      if (vmShadowTotal < 65000U) ++vmShadowTotal;
      if (r.fault == VM_OK && r.r0 >= lastPred[0] - 4 && r.r0 <= lastPred[0] + 4 && vmShadowHits < 65000U) ++vmShadowHits;
      // Real VM control takeover once shadow agreement >= 75% over >= 16 live steps
      if (r.fault == VM_OK && vmShadowTotal >= 16U && static_cast<uint32_t>(vmShadowHits) * 4UL >= static_cast<uint32_t>(vmShadowTotal) * 3UL) {
        ctrlVal = r.r0;
        vmDriving = true;
      }
    }
    int16_t d = 128 + ctrlVal * 2;
    duty = static_cast<uint8_t>(d < 16 ? 16 : (d > 240 ? 240 : d));
    pwmSetLed(duty);
  }
  int8_t dTemp = clampN((static_cast<int16_t>(cur[0]) - prevX[0]) * 4);
  for (uint8_t i = 0; i < NnOut; ++i) prevX[i] = cur[i];
  prevX[4] = static_cast<int8_t>((static_cast<int16_t>(duty) - 128) >> 1);
  prevX[5] = dTemp;
  havePrev = true;
  if (nn.drift) {
    ++nn.driftCnt; eepromNotifyDrift(nn.ema16); nnAutoTune(); nn.best16 = nn.ema16; nn.drift = 0;
    if (hidArmed && usbHidTapKey(0, HID_KEY_F15) && hidEvents < 65000U) ++hidEvents;
  } else if ((nn.steps & 31UL) == 0) {
    nnAutoTune();
    if ((nn.steps & 63UL) == 0 && activeVmSlot < 0) {
      uint8_t sl = 0; uint16_t tr = 0;
      crystallizeToVm(sl, tr);
    }
  }
  eepromAutoSaveIfBetter(nativeSeconds());
}

#ifndef PRISM_NO_CONSOLE
uint16_t feedSample(const int8_t* x, const int8_t* y) {
  uint16_t ep = 0, ez = 0;
  for (uint8_t i = 0; i < NnOut; ++i) {
    int16_t dp = static_cast<int16_t>(y[i]) - x[i], dz = y[i];
    ep += static_cast<uint16_t>(dp < 0 ? -dp : dp); ez += static_cast<uint16_t>(dz < 0 ? -dz : dz);
  }
  ep = static_cast<uint16_t>(ep * 4U); ez = static_cast<uint16_t>(ez * 4U);
  if (nn.steps == 0) { persist16 = ep; zero16 = ez; }
  else {
    persist16 = static_cast<uint16_t>(static_cast<int32_t>(persist16) + ((static_cast<int32_t>(ep) - persist16) >> 4));
    zero16 = static_cast<uint16_t>(static_cast<int32_t>(zero16) + ((static_cast<int32_t>(ez) - zero16) >> 4));
  }
  int8_t yp[NnOut];
  uint16_t err = nnOnlineStep(x, y, yp);
  if (nn.drift) { ++nn.driftCnt; nnAutoTune(); nn.best16 = nn.ema16; nn.drift = 0; }
  else if ((nn.steps & 31UL) == 0) nnAutoTune();
  return err;
}

#endif

#if !defined(PRISM_BINARY_CONSOLE) && !defined(PRISM_NO_CONSOLE)
// ---------------------------------------------------------------- console helpers
void kv(PGM_P key, int32_t v) { usbWriteP(key); usbWriteInt32(v); }
void nl() { usbWriteByte('\r'); usbWriteByte('\n'); }
void hexByte(uint8_t b) { static const char hx[] PROGMEM = "0123456789ABCDEF"; usbWriteByte(pgm_read_byte(&hx[b >> 4])); usbWriteByte(pgm_read_byte(&hx[b & 15])); }
void hex16(uint16_t v) { hexByte(v >> 8); hexByte(v & 0xFF); }
void hex32(uint32_t v) { hex16(v >> 16); hex16(v & 0xFFFF); }

bool parseInt(const char*& p, int16_t& out) {
  while (*p == ' ') ++p;
  bool neg = false;
  if (*p == '-') { neg = true; ++p; } else if (*p == '+') ++p;
  if (*p < '0' || *p > '9') return false;
  int32_t v = 0;
  while (*p >= '0' && *p <= '9') { v = v * 10 + (*p++ - '0'); if (v > 32768L) v = 32768L; }
  if (neg) v = -v;
  out = static_cast<int16_t>(v > 32767L ? 32767 : v);
  return true;
}

int8_t fromHex(char c) {
  if (c >= '0' && c <= '9') return c - '0';
  if (c >= 'A' && c <= 'F') return c - 'A' + 10;
  if (c >= 'a' && c <= 'f') return c - 'a' + 10;
  return -1;
}

bool parseHexBytes(const char*& p, uint8_t* out, uint8_t n) {
  while (*p == ' ') ++p;
  for (uint8_t i = 0; i < n; ++i) {
    int8_t hi = fromHex(p[0]);
    if (hi < 0) return false;
    int8_t lo = fromHex(p[1]);
    if (lo < 0) return false;
    out[i] = static_cast<uint8_t>((hi << 4) | lo); p += 2;
  }
  return true;
}

uint32_t flashHash() {
  uint32_t h = 2166136261UL;
  for (uint16_t a = 0; a < 28672U; ++a) { h ^= pgm_read_byte(a); h *= 16777619UL; if ((a & 1023) == 0) runtimeServiceWdt(); }
  return h;
}

VmExample vmTrain[8], vmVal[4];
uint8_t nTrain, nVal;

void doBench() {
  nnSaveState();  // saves weights, biases, mask, AND r1/r2 into static snapshot (zero stack)
  uint16_t sEma = nn.ema16, sBest = nn.best16;
  uint32_t sEma256 = nn.ema256, sSteps = nn.steps, sRng = nn.rng;
  const uint8_t sDr = nn.drift;
  uint8_t util[NnHid];
  memcpy(util, nn.hUtil, sizeof(util));
  uint8_t actAtBench = nnCountActive();
  int8_t x[NnIn] = {10, -20, 30, -5, 7, 0}, h[NnHid], y[NnOut], t[NnOut] = {5, -5, 10, 0};

  // 1. Apples-to-apples C vs AVR MULS ASM packed-INT4 dot product on identical untouched weights.
  volatile int16_t sinkC = 0, sinkA = 0;
  uint32_t t0 = nativeMicros();
  for (uint16_t i = 0; i < 256U; ++i) sinkC = metalDot6I4Cpp(&nn.w1[(i & 31U) * 3U], x);
  uint32_t dotC = nativeMicros() - t0;
  t0 = nativeMicros();
  for (uint16_t i = 0; i < 256U; ++i) sinkA = metalDot6I4Asm(&nn.w1[(i & 31U) * 3U], x);
  uint32_t dotA = nativeMicros() - t0;

  // 2. Network forward, online step (without mutating replay), VM exec, and ADC read.
  t0 = nativeMicros();
  for (uint8_t i = 0; i < 64; ++i) nnForward(x, h, y, false);
  uint32_t fwd = nativeMicros() - t0;
  t0 = nativeMicros();
  for (uint8_t i = 0; i < 16; ++i) nnOnlineStep(x, t, y, false);
  uint32_t online = nativeMicros() - t0;
  static const uint8_t prog[5] PROGMEM = {0x01, 0x03, 0x0A, 0x02, 0x10};
  uint8_t code[5];
  memcpy_P(code, prog, 5);
  t0 = nativeMicros();
  for (uint8_t i = 0; i < 64; ++i) vmExec(code, 5, i, 3);
  uint32_t vm = nativeMicros() - t0;
  t0 = nativeMicros();
  (void)adcReadTempRaw(); (void)adcReadBandgapRaw();
  (void)adcReadPinRaw(7); (void)adcReadPinRaw(6);
  uint32_t adc = nativeMicros() - t0;

  // Restore all mutations from nnOnlineStep(..., false). Autotune uses the
  // same snapshot and cannot be timed on live state without changing it.
  nnRestoreState();
  nn.ema16 = sEma; nn.ema256 = sEma256; nn.best16 = sBest; nn.steps = sSteps; nn.rng = sRng;
  nn.drift = sDr;
  memcpy(nn.hUtil, util, sizeof(util));
  usbWriteP(PSTR("BENCH act=")); usbWriteUint32(actAtBench);
  usbWriteP(PSTR(" dot256_c_us=")); usbWriteUint32(dotC);
  usbWriteP(PSTR(" dot256_asm_us=")); usbWriteUint32(dotA);
  usbWriteP(PSTR(" dot_eq=")); usbWriteUint32(sinkC == sinkA ? 1 : 0);
  usbWriteP(PSTR(" fwd64_us=")); usbWriteUint32(fwd);
  usbWriteP(PSTR(" online16_us=")); usbWriteUint32(online);
  usbWriteP(PSTR(" vm64_us=")); usbWriteUint32(vm);
  usbWriteP(PSTR(" adc4_us=")); usbWriteUint32(adc);
  usbWriteP(PSTR(" autotune_us=0 autotune_skipped=1"));
  usbWriteP(PSTR(" stack_free=")); usbWriteUint32(runtimeStackReserve()); nl();
}

void handle(const char* c) {
  if (!strncmp_P(c, PSTR("a "), 2)) c += 2;
  int16_t v[6];
  if (!strcmp_P(c, PSTR("version"))) usbWriteLnP(PSTR(FW_VERSION));
  else if (!strcmp_P(c, PSTR("uptime"))) { usbWriteUint32(nativeSeconds()); usbWriteLnP(PSTR(" s")); }
  else if (!strcmp_P(c, PSTR("fw_id"))) { usbWriteP(PSTR("FW_FNV32 0x")); hex32(flashHash()); nl(); }
  else if (!strcmp_P(c, PSTR("status"))) {
    kv(PSTR("auto="), autoRun); kv(PSTR(" steps="), nn.steps);
    kv(PSTR(" ema16="), nn.ema16); kv(PSTR(" best16="), nn.best16);
    kv(PSTR(" persist16="), persist16); kv(PSTR(" zero16="), zero16); kv(PSTR(" drift="), nn.driftCnt);
    kv(PSTR(" act="), nnCountActive()); kv(PSTR("/"), nn.hidCap);
    kv(PSTR(" rcap="), nn.replayCap); kv(PSTR(" bshift="), nn.budgetShifts);
    kv(PSTR(" grow="), nn.growCnt); kv(PSTR(" prune="), nn.pruneCnt); kv(PSTR(" rb="), nn.rbCnt);
    kv(PSTR(" sparse="), nn.sparseCnt); kv(PSTR(" cryst="), nn.crystCnt);
    kv(PSTR(" saves="), eepTotalSaves); kv(PSTR(" autosaves="), eepAutoSaves); nl();
    kv(PSTR("temp="), rawTemp); kv(PSTR(" bg="), rawBg); kv(PSTR(" a0="), rawA0); kv(PSTR(" a1="), rawA1);
    kv(PSTR(" pwm="), duty); kv(PSTR(" hid="), hidArmed); kv(PSTR(" hid_ev="), hidEvents);
    kv(PSTR(" eep_boot="), eepLoadedAtBoot ? 1 : 0); kv(PSTR(" rst="), runtimeResetCause());
    kv(PSTR(" stack_free="), runtimeStackReserve()); nl();
  }
  else if (!strncmp_P(c, PSTR("auto "), 5)) { autoRun = (c[5] == '1'); havePrev = false; kv(PSTR("OK auto="), autoRun); nl(); }
  else if (!strncmp_P(c, PSTR("hid "), 4)) { hidArmed = (c[4] == '1'); kv(PSTR("OK hid="), hidArmed); nl(); }
  else if (!strncmp_P(c, PSTR("hid_tap"), 7)) {
    int16_t k = HID_KEY_F15; const char* p = c + 7; parseInt(p, k);
    bool ok = usbHidTapKey(0, static_cast<uint8_t>(k));
    if (ok && hidEvents < 65000U) ++hidEvents;
    kv(PSTR("HID_TAP ok="), ok ? 1 : 0); kv(PSTR(" key="), k); kv(PSTR(" ev="), hidEvents); nl();
  }
  else if (!strcmp_P(c, PSTR("bench"))) doBench();
  else if (!strcmp_P(c, PSTR("nn_info"))) {
    kv(PSTR("NN_INFO act="), nnCountActive()); kv(PSTR("/"), NnHid);
    kv(PSTR(" wB="), NnW1Bytes + NnW2Bytes); kv(PSTR(" rB="), NnW1Bytes + NnW2Bytes);
    kv(PSTR(" replay="), nn.replayCnt); kv(PSTR(" grow="), nn.growCnt); kv(PSTR(" prune="), nn.pruneCnt);
    kv(PSTR(" rb="), nn.rbCnt); kv(PSTR(" sparse="), nn.sparseCnt); kv(PSTR(" cryst="), nn.crystCnt);
    usbWriteP(PSTR(" h32=0x")); hex32(nnHash()); nl();
  }
  else if (!strncmp_P(c, PSTR("nn_pred "), 8)) {
    const char* p = c + 8; int8_t x[NnIn], h[NnHid], y[NnOut];
    for (uint8_t i = 0; i < NnIn; ++i) { if (!parseInt(p, v[i])) { usbWriteLnP(PSTR("ERR nn_pred")); return; } x[i] = v[i] > 127 ? 127 : (v[i] < -127 ? -127 : static_cast<int8_t>(v[i])); }
    uint32_t t0 = nativeMicros();
    nnForward(x, h, y, false);
    uint32_t us = nativeMicros() - t0;
    usbWriteP(PSTR("NN_PRED"));
    for (uint8_t o = 0; o < NnOut; ++o) { usbWriteByte(' '); usbWriteInt32(y[o]); }
    kv(PSTR(" us="), us); nl();
  }
  else if (!strncmp_P(c, PSTR("nn_reset"), 8)) {
    int16_t act = 16; const char* p = c + 8; parseInt(p, act);
    if (act < 2) act = 2;
    if (act > NnHid) act = NnHid;
    nnReset(static_cast<uint8_t>(act));
    havePrev = false; chScaleValid = false;
    memset(chMin, 0, sizeof(chMin)); memset(chMax, 0, sizeof(chMax)); memset(prevX, 0, sizeof(prevX));
    persist16 = 0; zero16 = 0;
    vmClearMods(); activeVmSlot = -1; vmShadowHits = 0; vmShadowTotal = 0; vmDriving = false;
    kv(PSTR("OK nn_reset act="), nnCountActive()); nl();
  }
  else if (!strncmp_P(c, PSTR("nn_step"), 7)) {
    int16_t ep = 1; const char* p = c + 7; parseInt(p, ep);
    if (ep < 1) ep = 1;
    if (ep > 50) ep = 50;
    nnTrainReplay(static_cast<uint8_t>(ep)); kv(PSTR("OK nn_step replay="), nn.replayCnt); nl();
  }
  else if (!strncmp_P(c, PSTR("feed "), 5)) {
    if (autoRun) { usbWriteLnP(PSTR("ERR set auto 0 first")); return; }
    const char* p = c + 5; int16_t a[10]; int8_t x[NnIn], y[NnOut];
    for (uint8_t i = 0; i < 10; ++i) if (!parseInt(p, a[i])) { usbWriteLnP(PSTR("ERR feed")); return; }
    for (uint8_t i = 0; i < NnIn; ++i) x[i] = a[i] > 127 ? 127 : (a[i] < -127 ? -127 : static_cast<int8_t>(a[i]));
    for (uint8_t i = 0; i < NnOut; ++i) y[i] = a[NnIn + i] > 127 ? 127 : (a[NnIn + i] < -127 ? -127 : static_cast<int8_t>(a[NnIn + i]));
    uint16_t err = feedSample(x, y);
    kv(PSTR("FEED err="), err); kv(PSTR(" ema16="), nn.ema16); kv(PSTR(" persist16="), persist16); nl();
  }
  else if (!strcmp_P(c, PSTR("nn_tune"))) { nnAutoTune(); usbWriteLnP(PSTR("OK nn_tune")); }
  else if (!strcmp_P(c, PSTR("cryst"))) {
    uint8_t sl = 0; uint16_t tr = 0;
    if (!crystallizeToVm(sl, tr)) { kv(PSTR("CRYST_NONE tried="), tr); nl(); return; }
    kv(PSTR("CRYST slot="), sl); usbWriteP(PSTR(" code="));
    for (uint8_t i = 0; i < vmMods[sl].len; ++i) hexByte(vmMods[sl].code[i]);
    kv(PSTR(" ch0="), vmMods[sl].ch0); kv(PSTR(" ch1="), vmMods[sl].ch1);
    kv(PSTR(" tried="), tr); nl();
  }
  else if (!strcmp_P(c, PSTR("vm_info"))) {
    uint8_t used = 0;
    for (uint8_t m = 0; m < VmMaxMods; ++m) if (vmMods[m].used) ++used;
    kv(PSTR("VM mods="), used); kv(PSTR(" active="), activeVmSlot);
    kv(PSTR(" driving="), vmDriving ? 1 : 0);
    kv(PSTR(" hits="), vmShadowHits); kv(PSTR("/"), vmShadowTotal);
    for (uint8_t m = 0; m < VmMaxMods; ++m) {
      if (!vmMods[m].used) continue;
      kv(PSTR(" s"), m); usbWriteByte('=');
      for (uint8_t i = 0; i < vmMods[m].len; ++i) hexByte(vmMods[m].code[i]);
      kv(PSTR("@"), vmMods[m].ch0); kv(PSTR(","), vmMods[m].ch1);
    }
    nl();
  }
  else if (!strcmp_P(c, PSTR("scale_info"))) {
    kv(PSTR("SCALE valid="), chScaleValid ? 1 : 0);
    for (uint8_t i = 0; i < NnOut; ++i) {
      kv(PSTR(" c"), i); usbWriteByte('='); usbWriteUint32(chMin[i]);
      usbWriteByte('.'); usbWriteByte('.'); usbWriteUint32(chMax[i]);
    }
    nl();
  }
  else if (!strcmp_P(c, PSTR("reboot"))) {
    usbWriteLnP(PSTR("OK rebooting")); usbFlush();
    cli(); wdt_enable(WDTO_120MS); for (;;) {}
  }
  else if (!strcmp_P(c, PSTR("vm_clear"))) {
    vmClearMods(); activeVmSlot = -1; vmShadowHits = 0; vmShadowTotal = 0; vmDriving = false;
    usbWriteLnP(PSTR("OK vm_clear"));
  }
  else if (!strcmp_P(c, PSTR("exp_nn"))) {
    uint8_t buf[NnExportBytes]; uint16_t crc = 0xFFFF;
    nnExport(buf);
    usbWriteP(PSTR("PRISM_NN8 "));
    for (uint8_t i = 0; i < NnExportBytes; ++i) { hexByte(buf[i]); crc = metalCrc16(crc, buf[i]); }
    usbWriteByte(' '); hex16(crc); nl();
  }
  else if (!strncmp_P(c, PSTR("imp_nn "), 7)) {
    const char* p = c + 7; int16_t o0, cnt; uint8_t buf[48]; uint8_t cb[2];
    if (!parseInt(p, o0) || !parseInt(p, cnt) || o0 < 0 || cnt <= 0 || cnt > 48 || o0 + cnt > NnExportBytes ||
        !parseHexBytes(p, buf, static_cast<uint8_t>(cnt)) || !parseHexBytes(p, cb, 2)) { usbWriteLnP(PSTR("ERR imp_nn")); return; }
    uint16_t crc = 0xFFFF;
    for (int16_t i = 0; i < cnt; ++i) crc = metalCrc16(crc, buf[i]);
    if (crc != ((static_cast<uint16_t>(cb[0]) << 8) | cb[1])) { usbWriteLnP(PSTR("ERR imp_nn crc")); return; }
    for (int16_t i = 0; i < cnt; ++i) nnImportByte(static_cast<uint16_t>(o0 + i), buf[i]);
    kv(PSTR("OK imp_nn act="), nnCountActive()); nl();
  }
  else if (!strcmp_P(c, PSTR("save"))) { if (eepromSave()) { kv(PSTR("OK saved total="), eepTotalSaves); nl(); } else usbWriteLnP(PSTR("ERR save")); }
  else if (!strcmp_P(c, PSTR("load"))) { if (eepromLoad()) { kv(PSTR("OK loaded act="), nnCountActive()); nl(); } else usbWriteLnP(PSTR("ERR load")); }
  else if (!strcmp_P(c, PSTR("fclear"))) { nTrain = nVal = 0; usbWriteLnP(PSTR("OK fclear")); }
  else if (!strncmp_P(c, PSTR("fadd "), 5) || !strncmp_P(c, PSTR("fval "), 5)) {
    bool isVal = (c[1] == 'v'); const char* p = c + 5;
    for (uint8_t i = 0; i < 3; ++i) if (!parseInt(p, v[i])) { usbWriteLnP(PSTR("ERR f")); return; }
    if (isVal) { if (nVal >= 4) { usbWriteLnP(PSTR("ERR full")); return; } vmVal[nVal++] = {v[0], v[1], v[2]}; }
    else { if (nTrain >= 8) { usbWriteLnP(PSTR("ERR full")); return; } vmTrain[nTrain++] = {v[0], v[1], v[2]}; }
    kv(PSTR("OK train="), nTrain); kv(PSTR(" val="), nVal); nl();
  }
  else if (!strcmp_P(c, PSTR("forge"))) {
    uint8_t code[VmMaxCode], len = 0, slot = 0; uint16_t tried = 0;
    if (nTrain < 2 || nVal < 1) { usbWriteLnP(PSTR("ERR need >=2 fadd and >=1 fval")); return; }
    if (!vmForge(vmTrain, nTrain, vmVal, nVal, code, len, tried)) { kv(PSTR("NO_PROGRAM tried="), tried); nl(); return; }
    if (!vmInstall(code, len, slot)) { usbWriteLnP(PSTR("ERR bank_full")); return; }
    kv(PSTR("FORGED slot="), slot); usbWriteP(PSTR(" code="));
    for (uint8_t i = 0; i < len; ++i) hexByte(code[i]);
    kv(PSTR(" tried="), tried); nl();
  }
  else if (!strncmp_P(c, PSTR("vmrun "), 6)) {
    const char* p = c + 6;
    if (!parseInt(p, v[0]) || !parseInt(p, v[1]) || !parseInt(p, v[2]) || v[0] < 0 || v[0] >= VmMaxMods || !vmMods[v[0]].used) { usbWriteLnP(PSTR("ERR vmrun")); return; }
    VmResult r = vmExec(vmMods[v[0]].code, vmMods[v[0]].len, v[1], v[2]);
    kv(PSTR("VM r0="), r.r0); kv(PSTR(" fault="), r.fault); kv(PSTR(" steps="), r.steps); nl();
  }
  else usbWriteLnP(PSTR("ERR unknown"));
}
#elif defined(PRISM_BINARY_CONSOLE)
using namespace binaryConsole;

void reply(uint8_t op, uint8_t status, const uint8_t* payload = nullptr, uint8_t n = 0) {
  usbWriteByte(Reply);
  uint16_t crc = 0xFFFF;
  auto send = [&](uint8_t x) { usbWriteByte(x); crc = metalCrc16(crc, x); };
  send(op); send(status); send(n);
  for (uint8_t i = 0; i < n; ++i) send(payload[i]);
  usbWriteByte(static_cast<uint8_t>(crc)); usbWriteByte(static_cast<uint8_t>(crc >> 8));
  usbFlush();
}

void put16(uint8_t* out, uint16_t v) {
  out[0] = static_cast<uint8_t>(v); out[1] = static_cast<uint8_t>(v >> 8);
}

void binaryHandle(uint8_t op, const uint8_t* data, uint8_t len) {
  uint8_t out[10];
  if (op == Version && len == 0) { out[0] = 1; reply(op, Ok, out, 1); return; }
  if (op == Status && len == 0) {
    out[0] = autoRun; out[1] = nnCountActive();
    for (uint8_t i = 0; i < 4; ++i) out[2 + i] = static_cast<uint8_t>(nn.steps >> (8 * i));
    put16(out + 6, nn.ema16); put16(out + 8, persist16);
    reply(op, Ok, out, 10); return;
  }
  if (op == Auto && len == 1 && data[0] <= 1) {
    autoRun = data[0]; havePrev = false; reply(op, Ok); return;
  }
  if ((op == Predict && len == NnIn) || (op == Feed && len == NnIn + NnOut)) {
    int8_t values[NnIn + NnOut];
    for (uint8_t i = 0; i < len; ++i) {
      const int16_t x = data[i] < 128 ? data[i] : static_cast<int16_t>(data[i]) - 256;
      values[i] = x < -127 ? -127 : static_cast<int8_t>(x);
    }
    if (op == Predict) {
      int8_t h[NnHid], y[NnOut];
      nnForward(values, h, y, false);
      for (uint8_t i = 0; i < NnOut; ++i) out[i] = static_cast<uint8_t>(y[i]);
      reply(op, Ok, out, NnOut);
    } else if (autoRun) reply(op, AutoRunning);
    else {
      put16(out, feedSample(values, values + NnIn)); put16(out + 2, nn.ema16);
      put16(out + 4, persist16); reply(op, Ok, out, 6);
    }
    return;
  }
  reply(op, op >= Version && op <= Feed ? BadArguments : UnknownOpcode);
}
#endif
}  // namespace

int main(void) {
  runtimeInitHardware(); runtimeMarkStack(); nativeTimerInit(); adcPwmInit();
  nnReset(16);
  eepLoadedAtBoot = eepromLoad();
  usbInit(); sei(); wdt_enable(WDTO_8S);
#if defined(PRISM_BINARY_CONSOLE)
  binaryConsole::Parser parser;
#elif !defined(PRISM_NO_CONSOLE)
  char line[164]; uint8_t len = 0;
#endif
  for (;;) {
    nativeTimerPoll();
    if (autoRun) {
      uint32_t now = nativeMicros();
      if (now - lastLoopUs >= 100000UL) { lastLoopUs = now; autoStep(); }
    }
#if defined(PRISM_BINARY_CONSOLE)
    int16_t ch = usbReadByte();
    if (ch >= 0) parser.feed(static_cast<uint8_t>(ch), nativeMicros(), metalCrc16, binaryHandle,
        [](uint8_t op, uint8_t status) { reply(op, status); });
#elif !defined(PRISM_NO_CONSOLE)
    int16_t ch = usbReadByte();
    if (ch >= 0) {
      if (ch == '\n') {
        line[len] = '\0';
        if (len == 0) { /* empty line: just reprompt */ }
        else if (!strcmp_P(line, PSTR("kernel bootloader confirm"))) { usbWriteLnP(PSTR("OK bootloader")); usbFlush(); usbEnterBootloader(); }
        else handle(line);
        usbWriteP(PSTR(PROMPT));
        usbFlush(); len = 0;
      } else if (ch != '\r' && len < 160) line[len++] = static_cast<char>(ch);
    }
#endif
    runtimeServiceWdt();
  }
}
