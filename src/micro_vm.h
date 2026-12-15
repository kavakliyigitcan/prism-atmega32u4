#pragma once
#include <stdint.h>

constexpr uint8_t VmMaxCode = 12, VmMaxMods = 8;

struct VmMod { uint8_t used, len, ch0, ch1; uint8_t code[VmMaxCode]; };
struct VmResult { uint8_t fault; uint8_t steps; int16_t r0; };
struct VmExample { int16_t a, b, y; };

enum VmFault : uint8_t { VM_OK = 0, VM_BUDGET = 1, VM_MEM = 2, VM_BAD_OP = 3, VM_BAD_MOD = 5, VM_CYCLE = 6 };

extern VmMod vmMods[VmMaxMods];

VmResult vmExec(const uint8_t* code, uint8_t len, int16_t a, int16_t b);
bool vmValidate(const uint8_t* code, uint8_t len, uint8_t selfSlot);
// Exhaustive search over programs of up to 3 opcodes (and ADD_IMM forms). A candidate is accepted only if it
// matches all training AND all held-out examples exactly. `tried` counts evaluated candidates.
bool vmForge(const VmExample* train, uint8_t nTrain, const VmExample* val, uint8_t nVal,
             uint8_t* code, uint8_t& len, uint16_t& tried, uint8_t trainTol = 0);
bool vmInstall(const uint8_t* code, uint8_t len, uint8_t& slot, uint8_t ch0 = 0, uint8_t ch1 = 1);
void vmClearMods();
