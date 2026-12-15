#pragma once
#include <stdint.h>

// Two EEPROM slots (A/B). Persists NN, VM modules (including ch0/ch1), activeVmSlot, and sensor scaling.
bool eepromSave();
bool eepromLoad();
// Autonomous save: saves on improvement (including after regime drift) with >=600 s wear-leveling guard.
bool eepromAutoSaveIfBetter(uint32_t nowSec);
void eepromNotifyDrift(uint16_t driftPeakEma16);
extern uint8_t eepAutoSaves;
extern uint8_t eepTotalSaves;
extern uint16_t chMin[4], chMax[4];
extern bool chScaleValid;
extern int8_t activeVmSlot;
