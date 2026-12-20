#include "micro_vm.h"
#include <string.h>
#include "../hal/runtime.h"

VmMod vmMods[VmMaxMods];

namespace {
constexpr uint8_t VmMaxSteps = 48, VmMemWords = 8;

// Wrapping 16-bit arithmetic: no signed-overflow UB.
inline int16_t uAdd(int16_t a, int16_t b) { return static_cast<int16_t>(static_cast<uint16_t>(a) + static_cast<uint16_t>(b)); }
inline int16_t uSub(int16_t a, int16_t b) { return static_cast<int16_t>(static_cast<uint16_t>(a) - static_cast<uint16_t>(b)); }
inline int16_t uMul(int16_t a, int16_t b) { return static_cast<int16_t>(static_cast<uint32_t>(static_cast<uint16_t>(a)) * static_cast<uint32_t>(static_cast<uint16_t>(b))); }
inline int16_t uShl1(int16_t a) { return static_cast<int16_t>(static_cast<uint16_t>(a) << 1); }
inline int16_t uAsr1(int16_t a) { return (a < 0) ? static_cast<int16_t>(~((static_cast<uint16_t>(~a)) >> 1)) : static_cast<int16_t>(static_cast<uint16_t>(a) >> 1); }
inline int16_t uAbs(int16_t a) { return (a == static_cast<int16_t>(-32768)) ? 32767 : (a < 0 ? static_cast<int16_t>(-a) : a); }

VmResult execInner(const uint8_t* code, uint8_t len, int16_t inA, int16_t inB,
                   uint8_t& steps, uint8_t depth, uint8_t callMask) {
  int16_t r0 = inA, r1 = inB, r2 = inA, r3 = inB, mem[VmMemWords];
  memset(mem, 0, sizeof(mem));
  uint8_t ip = 0;
  while (ip < len) {
    uint8_t op = code[ip++];
    uint8_t cost = (op == 0x15) ? 3 : ((op == 0x03 || (op >= 0x11 && op <= 0x13)) ? 2 : 1);
    if (static_cast<uint16_t>(steps) + cost > VmMaxSteps) return {VM_BUDGET, steps, 0};
    steps += cost;
    switch (op) {
      case 0x00: return {VM_OK, steps, r0};
      case 0x01: r0 = uAdd(r0, r1); break;
      case 0x02: r0 = uSub(r0, r1); break;
      case 0x03: r0 = uMul(r0, r1); break;
      case 0x04: r0 = static_cast<int16_t>(static_cast<uint16_t>(r0) ^ static_cast<uint16_t>(r1)); break;
      case 0x05: r0 = static_cast<int16_t>(static_cast<uint16_t>(r0) & static_cast<uint16_t>(r1)); break;
      case 0x06: r0 = static_cast<int16_t>(static_cast<uint16_t>(r0) | static_cast<uint16_t>(r1)); break;
      case 0x07: r0 = uShl1(r0); break;
      case 0x08: r0 = uAsr1(r0); break;
      case 0x09: r0 = uAbs(r0); break;
      case 0x0A: r0 = uAdd(r0, 1); break;
      case 0x0B: r0 = uAdd(r0, 3); break;
      case 0x0C: r0 = uSub(r0, 1); break;
      case 0x0D: r0 = static_cast<int16_t>(static_cast<uint16_t>(r0) & 7U); break;
      case 0x0E: r0 = (r0 > r1) ? 1 : 0; break;
      case 0x0F: r0 = (r2 > r3) ? r0 : r1; break;
      case 0x10: { int16_t t = r0; r0 = r1; r1 = t; break; }
      case 0x11: { if (ip >= len) return {VM_BAD_OP, steps, 0}; uint8_t a = code[ip++]; if (a >= VmMemWords) return {VM_MEM, steps, 0}; r0 = mem[a]; break; }
      case 0x12: { if (ip >= len) return {VM_BAD_OP, steps, 0}; uint8_t a = code[ip++]; if (a >= VmMemWords) return {VM_MEM, steps, 0}; mem[a] = r0; break; }
      case 0x13: { if (r0 > 0 && ip >= 2) ip -= 2; break; }
      case 0x14: r0 = 1; break;
      case 0x15: {
        if (ip >= len) return {VM_BAD_OP, steps, 0};
        uint8_t mid = code[ip++];
        if (mid >= VmMaxMods || !vmMods[mid].used) return {VM_BAD_MOD, steps, 0};
        if (depth >= 2 || (callMask & (1U << mid))) return {VM_CYCLE, steps, 0};
        VmResult sub = execInner(vmMods[mid].code, vmMods[mid].len, r0, r1, steps, depth + 1, callMask | (1U << mid));
        if (sub.fault != VM_OK) return sub;
        r0 = sub.r0; break;
      }
      case 0x16:
        if (ip >= len) return {VM_BAD_OP, steps, 0};
        r0 = uAdd(r0, code[ip++]); break;
      default: return {VM_BAD_OP, steps, 0};
    }
  }
  return {VM_OK, steps, r0};
}

struct Search {
  const VmExample* train; uint8_t nTrain;
  const VmExample* val;   uint8_t nVal;
  uint8_t trainTol;
  uint16_t tried;
};

bool matches(const uint8_t* code, uint8_t len, const VmExample* ex, uint8_t n, uint8_t tol) {
  for (uint8_t i = 0; i < n; ++i) {
    VmResult r = vmExec(code, len, ex[i].a, ex[i].b);
    if (r.fault != VM_OK) return false;
    int32_t d = static_cast<int32_t>(r.r0) - static_cast<int32_t>(ex[i].y);
    if (d < 0) d = -d;
    if (static_cast<uint32_t>(d) > tol) return false;
  }
  return true;
}

bool tryCandidate(Search& s, const uint8_t* code, uint8_t len) {
  ++s.tried;
  return matches(code, len, s.train, s.nTrain, s.trainTol) && matches(code, len, s.val, s.nVal, 0);
}
}  // namespace

VmResult vmExec(const uint8_t* code, uint8_t len, int16_t a, int16_t b) {
  uint8_t steps = 0;
  return execInner(code, len, a, b, steps, 0, 0);
}

bool vmValidate(const uint8_t* code, uint8_t len, uint8_t selfSlot) {
  if (len == 0 || len > VmMaxCode) return false;
  for (uint8_t ip = 0; ip < len;) {
    uint8_t op = code[ip++];
    if (op > 0x16) return false;
    if (op == 0x16) { if (ip >= len) return false; ++ip; continue; }
    if (op == 0x11 || op == 0x12) { if (ip >= len || code[ip] >= VmMemWords) return false; ++ip; }
    else if (op == 0x15) { if (ip >= len) return false; uint8_t mid = code[ip++]; if (mid >= VmMaxMods || mid == selfSlot) return false; }
  }
  return true;
}

bool vmForge(const VmExample* train, uint8_t nTrain, const VmExample* val, uint8_t nVal,
             uint8_t* code, uint8_t& len, uint16_t& tried, uint8_t trainTol) {
  Search s = {train, nTrain, val, nVal, trainTol, 0};
  tried = 0;
  if (!nTrain || !nVal) return false;
  uint8_t c[3];
  bool found = false;
  // 1..3 plain opcodes (0x01..0x10), shortest first.
  for (uint8_t a = 1; a <= 0x10 && !found; ++a) {
    c[0] = a;
    if (tryCandidate(s, c, 1)) { len = 1; found = true; }
  }
  for (uint8_t a = 1; a <= 0x10 && !found; ++a)
    for (uint8_t b = 1; b <= 0x10 && !found; ++b) {
      c[0] = a; c[1] = b;
      if (tryCandidate(s, c, 2)) { len = 2; found = true; }
    }
  // The first exact validation example determines ADD_IMM's unsigned byte
  // when it is the last instruction, including wraparound. Keep candidate
  // order for ties and verify every remaining candidate on the full split.
  uint8_t d[3];
  const VmExample& anchor = val[0];
  auto offsetFrom = [&](int16_t start) -> uint16_t {
    return static_cast<uint16_t>(static_cast<uint16_t>(anchor.y) - static_cast<uint16_t>(start));
  };
  const uint16_t lone = offsetFrom(anchor.a);
  if (!found && lone <= 255U) {
    d[0] = 0x16; d[1] = static_cast<uint8_t>(lone);
    if (tryCandidate(s, d, 2)) { memcpy(c, d, 2); len = 2; found = true; }
  }
  if (!found) {
    uint8_t suffixOffset[16];
    uint16_t suffixMask = 0;
    for (uint8_t a = 1; a <= 0x10; ++a) {
      const VmResult r = vmExec(&a, 1, anchor.a, anchor.b);
      const uint16_t k = offsetFrom(r.r0);
      if (r.fault == VM_OK && k <= 255U) {
        suffixOffset[a - 1] = static_cast<uint8_t>(k);
        suffixMask |= static_cast<uint16_t>(1U << (a - 1));
      }
    }
    for (uint16_t k = 0; k < 256 && !found; ++k) {
      for (uint8_t a = 1; a <= 0x10 && !found; ++a) {
        d[0] = 0x16; d[1] = static_cast<uint8_t>(k); d[2] = a;
        if (tryCandidate(s, d, 3)) { memcpy(c, d, 3); len = 3; found = true; break; }
        if (!(suffixMask & static_cast<uint16_t>(1U << (a - 1))) || suffixOffset[a - 1] != k) continue;
        d[0] = a; d[1] = 0x16; d[2] = static_cast<uint8_t>(k);
        if (tryCandidate(s, d, 3)) { memcpy(c, d, 3); len = 3; found = true; }
      }
      runtimeServiceWdt();
    }
  }
  for (uint8_t a = 1; a <= 0x10 && !found; ++a) {
    for (uint8_t b = 1; b <= 0x10 && !found; ++b)
      for (uint8_t e = 1; e <= 0x10 && !found; ++e) {
        c[0] = a; c[1] = b; c[2] = e;
        if (tryCandidate(s, c, 3)) { len = 3; found = true; }
      }
    runtimeServiceWdt();
  }
  tried = s.tried;
  if (found) memcpy(code, c, len);
  return found;
}

bool vmInstall(const uint8_t* code, uint8_t len, uint8_t& slot, uint8_t ch0, uint8_t ch1) {
  for (uint8_t m = 0; m < VmMaxMods; ++m) {
    if (vmMods[m].used && vmMods[m].len == len && vmMods[m].ch0 == ch0 && vmMods[m].ch1 == ch1 &&
        !memcmp(vmMods[m].code, code, len)) { slot = m; return true; }
  }
  for (uint8_t m = 0; m < VmMaxMods; ++m) {
    if (!vmMods[m].used) {
      vmMods[m].used = 1; vmMods[m].len = len; vmMods[m].ch0 = ch0; vmMods[m].ch1 = ch1;
      memset(vmMods[m].code, 0, VmMaxCode); memcpy(vmMods[m].code, code, len);
      slot = m; return true;
    }
  }
  return false;
}

void vmClearMods() { memset(vmMods, 0, sizeof(vmMods)); }
