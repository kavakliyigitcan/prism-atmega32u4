#include "eeprom_ab.h"
#include <string.h>
#include "nn_int4.h"
#include "micro_vm.h"
#include "../hal/native_eeprom.h"
#include "../hal/avr_metal.h"
#include "../hal/runtime.h"

uint8_t eepAutoSaves, eepTotalSaves;
uint16_t chMin[4], chMax[4];
bool chScaleValid;
int8_t activeVmSlot = -1;

namespace {
constexpr uint8_t Magic = 0xBC, Version = 5;
constexpr uint16_t SlotSize = 512, MaxPayload = 496;
// NN(205) + ema/best/steps(8) + hidCap/replayCap(2) + chMin/chMax(16) + chScaleValid/activeVmSlot(2) + VmMods(128) = 361 B
constexpr uint16_t PayloadLen = NnExportBytes + 8 + 2 + 16 + 2 + VmMaxMods * (4 + VmMaxCode);

uint8_t activeSlot;
uint16_t activeGen;
uint16_t lastSavedErr = 0xFFFF;
uint32_t lastAutoSec;

bool validate(uint8_t slot, uint16_t& gen) {
  uint16_t base = static_cast<uint16_t>(slot) * SlotSize;
  if (nativeEepRead(base) != Magic || nativeEepRead(base + 1) != Version) return false;
  uint16_t crc = 0xFFFF, off = base + 1;
  auto get = [&]() -> uint8_t { uint8_t b = nativeEepRead(off++); crc = metalCrc16(crc, b); return b; };
  (void)get();  // Include the checked version in the CRC and advance to the generation.
  uint16_t g = get(); g |= static_cast<uint16_t>(get()) << 8;
  uint16_t len = get(); len |= static_cast<uint16_t>(get()) << 8;
  if (len != PayloadLen || len > MaxPayload) return false;
  for (uint16_t i = 0; i < len; ++i) { get(); if ((i & 31) == 0) runtimeServiceWdt(); }
  if (nativeEepRead(off) != static_cast<uint8_t>(crc) || nativeEepRead(off + 1) != static_cast<uint8_t>(crc >> 8)) return false;
  gen = g;
  return true;
}
}  // namespace

bool eepromSave() {
  uint8_t slot = activeSlot ^ 1;
  uint16_t base = static_cast<uint16_t>(slot) * SlotSize, gen = activeGen + 1;
  nativeEepUpdate(base, 0x00);  // invalidate target slot first
  uint16_t crc = 0xFFFF, off = base + 1;
  auto put = [&](uint8_t b) { nativeEepUpdate(off++, b); crc = metalCrc16(crc, b); if ((off & 31) == 0) runtimeServiceWdt(); };
  put(Version); put(static_cast<uint8_t>(gen)); put(static_cast<uint8_t>(gen >> 8));
  put(static_cast<uint8_t>(PayloadLen)); put(static_cast<uint8_t>(PayloadLen >> 8));
  uint8_t buf[NnExportBytes];
  nnExport(buf);
  for (uint8_t i = 0; i < NnExportBytes; ++i) put(buf[i]);
  put(static_cast<uint8_t>(nn.ema16)); put(static_cast<uint8_t>(nn.ema16 >> 8));
  put(static_cast<uint8_t>(nn.best16)); put(static_cast<uint8_t>(nn.best16 >> 8));
  for (uint8_t i = 0; i < 4; ++i) put(static_cast<uint8_t>(nn.steps >> (8 * i)));
  put(nn.hidCap); put(nn.replayCap);
  for (uint8_t i = 0; i < 4; ++i) {
    put(static_cast<uint8_t>(chMin[i])); put(static_cast<uint8_t>(chMin[i] >> 8));
    put(static_cast<uint8_t>(chMax[i])); put(static_cast<uint8_t>(chMax[i] >> 8));
  }
  put(chScaleValid ? 1 : 0);
  put(static_cast<uint8_t>(activeVmSlot));
  for (uint8_t m = 0; m < VmMaxMods; ++m) {
    put(vmMods[m].used); put(vmMods[m].len); put(vmMods[m].ch0); put(vmMods[m].ch1);
    for (uint8_t k = 0; k < VmMaxCode; ++k) put(vmMods[m].code[k]);
  }
  nativeEepUpdate(off++, static_cast<uint8_t>(crc));
  nativeEepUpdate(off++, static_cast<uint8_t>(crc >> 8));
  nativeEepUpdate(base, Magic);  // commit
  uint16_t g = 0;
  if (!validate(slot, g)) return false;
  activeSlot = slot; activeGen = gen;
  if (eepTotalSaves < 250) ++eepTotalSaves;
  lastSavedErr = nn.ema16;
  return true;
}

bool tryLoadSlot(uint8_t slot, uint16_t gen) {
  uint16_t off = static_cast<uint16_t>(slot) * SlotSize + 6;
  auto rd = [&]() -> uint8_t { return nativeEepRead(off++); };

  uint8_t buf[NnExportBytes];
  for (uint8_t i = 0; i < NnExportBytes; ++i) buf[i] = rd();
  uint16_t ema = rd(); ema |= static_cast<uint16_t>(rd()) << 8;
  uint16_t bst = rd(); bst |= static_cast<uint16_t>(rd()) << 8;
  uint32_t steps = 0;
  for (uint8_t i = 0; i < 4; ++i) steps |= static_cast<uint32_t>(rd()) << (8 * i);
  uint8_t hCap = rd(), rCap = rd();
  if (hCap < 16 || hCap > NnHid || rCap < 8 || rCap > ReplayMax) return false;
  uint16_t cMin[4], cMax[4];
  for (uint8_t i = 0; i < 4; ++i) {
    cMin[i] = rd(); cMin[i] |= static_cast<uint16_t>(rd()) << 8;
    cMax[i] = rd(); cMax[i] |= static_cast<uint16_t>(rd()) << 8;
  }
  uint8_t scValid = rd();
  int8_t actSlot = static_cast<int8_t>(rd());
  if (actSlot < -1 || actSlot >= static_cast<int8_t>(VmMaxMods)) return false;
  VmMod mods[VmMaxMods];
  for (uint8_t m = 0; m < VmMaxMods; ++m) {
    mods[m].used = rd(); mods[m].len = rd(); mods[m].ch0 = rd(); mods[m].ch1 = rd();
    for (uint8_t k = 0; k < VmMaxCode; ++k) mods[m].code[k] = rd();
    if (mods[m].used && (mods[m].len > VmMaxCode || mods[m].ch0 >= NnIn || mods[m].ch1 >= NnIn ||
                         !vmValidate(mods[m].code, mods[m].len, m))) return false;
  }
  if (actSlot >= 0 && !mods[actSlot].used) actSlot = -1;
  uint32_t mask = 0;
  memcpy(&mask, buf, 4);
  if (hCap < 32 && (mask >> hCap) != 0UL) return false;

  for (uint8_t i = 0; i < NnExportBytes; ++i) nnImportByte(i, buf[i]);
  memset(nn.r1, 0, sizeof(nn.r1)); memset(nn.r2, 0, sizeof(nn.r2));
  nn.replayCnt = 0; nn.recencyIdx = 0; nn.rng = 0xA53C91E7UL;  // clean replay & RNG on load
  nn.hidCap = hCap; nn.replayCap = rCap;
  nn.ema16 = ema; nn.ema256 = static_cast<uint32_t>(ema) << 4; nn.best16 = bst; nn.steps = steps;
  memcpy(chMin, cMin, sizeof(chMin)); memcpy(chMax, cMax, sizeof(chMax));
  chScaleValid = (scValid != 0);
  activeVmSlot = actSlot;
  memcpy(vmMods, mods, sizeof(mods));
  activeSlot = slot; activeGen = gen;
  lastSavedErr = ema;
  return true;
}

bool eepromLoad() {
  uint16_t gA = 0, gB = 0;
  bool okA = validate(0, gA), okB = validate(1, gB);
  if (!okA && !okB) return false;
  uint8_t first = (okA && (!okB || static_cast<int16_t>(gA - gB) >= 0)) ? 0 : 1;
  uint8_t second = first ^ 1;
  if (tryLoadSlot(first, first == 0 ? gA : gB)) return true;
  // Fallback to the older valid-CRC slot if the newer slot failed structural validation
  if ((second == 0 && okA) || (second == 1 && okB)) return tryLoadSlot(second, second == 0 ? gA : gB);
  return false;
}

void eepromNotifyDrift(uint16_t driftPeakEma16) {
  // Re-baseline auto-save threshold after a regime shift so adapting to a harder environment can still save.
  if (driftPeakEma16 > lastSavedErr) lastSavedErr = driftPeakEma16;
}

bool eepromAutoSaveIfBetter(uint32_t nowSec) {
  if (nn.steps < 64 || nn.ema16 >= lastSavedErr) return false;
  // First autonomous save after 60 s of uptime, then at most one every 600 s (EEPROM wear guard).
  if (lastAutoSec == 0 ? nowSec < 60 : nowSec - lastAutoSec < 600) return false;
  if (!eepromSave()) return false;
  lastAutoSec = nowSec ? nowSec : 1;
  if (eepAutoSaves < 250) ++eepAutoSaves;
  return true;
}
