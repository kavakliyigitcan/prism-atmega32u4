#include "nn_int4.h"
#include <string.h>
#include "../hal/runtime.h"
#include "../hal/avr_metal.h"

Nn nn;

namespace {
struct Snapshot {
  uint32_t mask;
  uint8_t w1[NnW1Bytes], w2[NnW2Bytes];
  uint8_t r1[NnW1Bytes], r2[NnW2Bytes];  // full learning-state rollback (no residue leak)
  int8_t b1[NnHid], b2[NnOut];
  bool valid;
};
Snapshot snap;

inline int8_t unpackI4(const uint8_t* buf, uint16_t idx) {
  uint8_t b = buf[idx >> 1];
  uint8_t nib = (idx & 1U) ? (b >> 4) : (b & 0x0F);
  return (nib & 0x08) ? static_cast<int8_t>(nib | 0xF0) : static_cast<int8_t>(nib);
}

inline void packI4(uint8_t* buf, uint16_t idx, int8_t val) {
  if (val > 7) val = 7;
  if (val < -7) val = -7;
  uint8_t nib = static_cast<uint8_t>(val) & 0x0F;
  uint8_t& b = buf[idx >> 1];
  if (idx & 1U) b = (b & 0x0F) | static_cast<uint8_t>(nib << 4);
  else          b = (b & 0xF0) | nib;
}

inline int16_t asr(int16_t v, uint8_t sh) {
  if (v < 0) return static_cast<int16_t>(~((static_cast<uint16_t>(~v)) >> sh));
  return static_cast<int16_t>(static_cast<uint16_t>(v) >> sh);
}

inline int16_t absI16(int16_t a) { return (a < 0) ? static_cast<int16_t>(-a) : a; }

inline int8_t clampI8(int16_t v) {
  if (v > 127) return 127;
  if (v < -127) return -127;
  return static_cast<int8_t>(v);
}

uint32_t rnd() {
  uint32_t x = nn.rng ? nn.rng : 0xA53C91E7UL;
  x ^= x << 13; x ^= x >> 17; x ^= x << 5;
  nn.rng = x;
  return x;
}

bool isActive(uint8_t h) { return (nn.activeMask >> h) & 1UL; }

void initNeuron(uint8_t h) {
  for (uint8_t i = 0; i < NnIn; ++i) {
    int8_t v = static_cast<int8_t>((rnd() % 9UL) - 4);
    if (v == 0) v = (rnd() & 1UL) ? 1 : -1;
    uint16_t idx = static_cast<uint16_t>(h) * NnIn + i;
    packI4(nn.w1, idx, v);
    packI4(nn.r1, idx, 0);
  }
  nn.b1[h] = static_cast<int8_t>((rnd() % 5UL) - 2);
  for (uint8_t o = 0; o < NnOut; ++o) {
    int8_t v = (rnd() & 1UL) ? 2 : -2;
    uint16_t idx = static_cast<uint16_t>(h) * NnOut + o;
    packI4(nn.w2, idx, v);
    packI4(nn.r2, idx, 0);
  }
  nn.hUtil[h] = 0;
}

void saveBest() {
  snap.mask = nn.activeMask;
  memcpy(snap.w1, nn.w1, NnW1Bytes); memcpy(snap.w2, nn.w2, NnW2Bytes);
  memcpy(snap.r1, nn.r1, NnW1Bytes); memcpy(snap.r2, nn.r2, NnW2Bytes);
  memcpy(snap.b1, nn.b1, NnHid);     memcpy(snap.b2, nn.b2, NnOut);
  snap.valid = true;
}

void restoreBest() {
  if (!snap.valid) return;
  nn.activeMask = snap.mask;
  memcpy(nn.w1, snap.w1, NnW1Bytes); memcpy(nn.w2, snap.w2, NnW2Bytes);
  memcpy(nn.r1, snap.r1, NnW1Bytes); memcpy(nn.r2, snap.r2, NnW2Bytes);
  memcpy(nn.b1, snap.b1, NnHid);     memcpy(nn.b2, snap.b2, NnOut);
}

// Residue accumulates small updates and carries over overshoot above threshold.
void applyGradRes(uint8_t* wBuf, uint8_t* rBuf, uint16_t idx, int8_t delta) {
  int8_t th = static_cast<int8_t>(nn.lrThresh ? nn.lrThresh : 3);
  int8_t r = static_cast<int8_t>(unpackI4(rBuf, idx) + delta);
  int8_t w = unpackI4(wBuf, idx);
  if (r >= th) {
    if (w < 7) { ++w; r = static_cast<int8_t>(r - th); } else r = th;
  } else if (r <= -th) {
    if (w > -7) { --w; r = static_cast<int8_t>(r + th); } else r = static_cast<int8_t>(-th);
  }
  packI4(wBuf, idx, w);
  packI4(rBuf, idx, r);
}

// Total absolute error over a slice [start, end) of the replay buffer.
uint16_t evalSlice(uint8_t start, uint8_t end, bool trackUtil) {
  int8_t h[NnHid], y[NnOut];
  uint16_t total = 0;
  for (uint8_t s = start; s < end; ++s) {
    nnForward(nn.replay[s].x, h, y, trackUtil);
    for (uint8_t o = 0; o < NnOut; ++o) total += static_cast<uint16_t>(absI16(nn.replay[s].y[o] - y[o]));
  }
  return total;
}

void trainSlice(uint8_t start, uint8_t end, uint8_t epochs) {
  for (uint8_t ep = 0; ep < epochs; ++ep) {
    for (uint8_t s = start; s < end; ++s) nnTrainSample(nn.replay[s]);
    runtimeServiceWdt();
  }
}
}  // namespace

uint8_t nnCountActive() {
  uint8_t c = 0;
  for (uint8_t h = 0; h < NnHid; ++h) if (isActive(h)) ++c;
  return c;
}

void nnReset(uint8_t initActive) {
  if (initActive < 2) initActive = 2;
  if (initActive > NnHid) initActive = NnHid;
  memset(&nn, 0, sizeof(nn));
  nn.rng = 0xA53C91E7UL;
  nn.hidCap = (initActive > 24) ? initActive : 24;
  nn.replayCap = BudgetTotal - nn.hidCap;  // starts at 24 neurons + 16 replay = 40
  if (nn.replayCap > ReplayMax) nn.replayCap = ReplayMax;
  nn.activeMask = (initActive >= 32) ? 0xFFFFFFFFUL : ((1UL << initActive) - 1UL);
  for (uint8_t h = 0; h < NnHid; ++h) initNeuron(h);
  nn.lrThresh = 3; nn.sparseTol = 1; nn.best16 = 0xFFFF;
  snap.valid = false;
}

void nnForward(const int8_t* x, int8_t* hAct, int8_t* yOut, bool trackUtil) {
  for (uint8_t h = 0; h < NnHid; ++h) {
    if (!isActive(h)) { hAct[h] = 0; continue; }
    int16_t acc = static_cast<int16_t>(nn.b1[h]) * 4
                + metalDot6I4Asm(&nn.w1[static_cast<uint16_t>(h) * 3U], x);
    int16_t a = asr(acc, 3);
    if (a <= 0) hAct[h] = 0;
    else {
      hAct[h] = (a > 64) ? 64 : static_cast<int8_t>(a);
      if (trackUtil && nn.hUtil[h] < 250) ++nn.hUtil[h];
    }
  }
  for (uint8_t o = 0; o < NnOut; ++o) {
    int16_t acc = static_cast<int16_t>(nn.b2[o]) * 4;
    for (uint8_t h = 0; h < NnHid; ++h) {
      if (!isActive(h) || hAct[h] == 0) continue;
      acc += static_cast<int16_t>(hAct[h]) * unpackI4(nn.w2, static_cast<uint16_t>(h) * NnOut + o);
    }
    yOut[o] = clampI8(asr(acc, 3));
  }
}

void nnTrainSample(const NnSample& s) {
  int8_t hAct[NnHid], yOut[NnOut];
  int16_t eO[NnOut];
  nnForward(s.x, hAct, yOut, false);
  bool anyErr = false;
  for (uint8_t o = 0; o < NnOut; ++o) {
    eO[o] = static_cast<int16_t>(s.y[o]) - static_cast<int16_t>(yOut[o]);
    if (absI16(eO[o]) > 1) anyErr = true;
  }
  if (!anyErr) return;
  for (uint8_t o = 0; o < NnOut; ++o) {
    if (eO[o] > 1 && nn.b2[o] < 120) ++nn.b2[o];
    else if (eO[o] < -1 && nn.b2[o] > -120) --nn.b2[o];
  }
  for (uint8_t h = 0; h < NnHid; ++h) {
    if (!isActive(h)) continue;
    int16_t eH = 0;
    uint16_t w2Base = static_cast<uint16_t>(h) * NnOut;
    for (uint8_t o = 0; o < NnOut; ++o) {
      int8_t w = unpackI4(nn.w2, w2Base + o);
      eH += eO[o] * w;
      if (hAct[h] > 0 && absI16(eO[o]) > 1) {
        int8_t st = (eO[o] > 0) ? ((eO[o] > 16) ? 2 : 1) : ((eO[o] < -16) ? -2 : -1);
        applyGradRes(nn.w2, nn.r2, w2Base + o, st);
      }
    }
    if ((hAct[h] > 0 || absI16(eH) >= 24) && eH != 0) {
      if (eH >= 8 && nn.b1[h] < 120) ++nn.b1[h];
      else if (eH <= -8 && nn.b1[h] > -120) --nn.b1[h];
      uint16_t w1Base = static_cast<uint16_t>(h) * NnIn;
      for (uint8_t i = 0; i < NnIn; ++i) {
        if (s.x[i] == 0) continue;
        int8_t d = ((eH > 0) == (s.x[i] > 0)) ? 1 : -1;
        if (absI16(eH) >= 32 && absI16(s.x[i]) >= 16) d = static_cast<int8_t>(d * 2);
        applyGradRes(nn.w1, nn.r1, w1Base + i, d);
      }
    }
  }
}

void nnTrainReplay(uint8_t epochs) {
  for (uint8_t ep = 0; ep < epochs; ++ep) {
    for (uint8_t s = 0; s < nn.replayCnt; ++s) nnTrainSample(nn.replay[s]);
    runtimeServiceWdt();
  }
}

// Prequential step: predict first (genuine held-out error), then learn.
// Uses 256x fixed-point EMA accumulator so small error increases are never swallowed by >>4 truncation.
uint16_t nnOnlineStep(const int8_t* x, const int8_t* yTarget, int8_t* yPred, bool updateReplay) {
  int8_t h[NnHid];
  nnForward(x, h, yPred, true);
  uint16_t err = 0;
  for (uint8_t o = 0; o < NnOut; ++o) err += static_cast<uint16_t>(absI16(yTarget[o] - yPred[o]));
  uint32_t e256 = static_cast<uint32_t>(err) * 64UL;  // (err / 4) * 256
  if (nn.steps == 0) nn.ema256 = e256;
  else {
    int32_t diff = static_cast<int32_t>(e256) - static_cast<int32_t>(nn.ema256);
    int32_t delta = diff / 16;
    if (delta == 0 && diff != 0) delta = (diff > 0) ? 1 : -1;
    nn.ema256 = static_cast<uint32_t>(static_cast<int32_t>(nn.ema256) + delta);
  }
  nn.ema16 = static_cast<uint16_t>(nn.ema256 >> 4);
  ++nn.steps;
  if (nn.steps >= 32 && nn.ema16 < nn.best16) nn.best16 = nn.ema16;
  uint16_t driftMargin = static_cast<uint16_t>(nn.best16 >> 2);
  if (driftMargin < 24U) driftMargin = 24U;
  nn.drift = (nn.steps >= 64 && nn.ema16 > static_cast<uint16_t>(nn.best16 + driftMargin)) ? 1 : 0;

  NnSample cur;
  memcpy(cur.x, x, NnIn); memcpy(cur.y, yTarget, NnOut);
  nnTrainSample(cur);
  for (uint8_t k = 0; k < 2 && nn.replayCnt; ++k) nnTrainSample(nn.replay[rnd() % nn.replayCnt]);

  // Hybrid recency + exponential-decay replay (overflow-free for indefinite uptime):
  // slots [0..3] = 4-sample recency ring; slots [4..cap-1] = stochastic 25% replacement.
  if (updateReplay) {
    uint8_t cap = nn.replayCap ? nn.replayCap : 12;
    if (cap > ReplayMax) cap = ReplayMax;
    if (nn.replayCnt < cap) nn.replay[nn.replayCnt++] = cur;
    else {
      nn.replay[nn.recencyIdx & 3U] = cur;
      nn.recencyIdx = static_cast<uint8_t>((nn.recencyIdx + 1U) & 3U);
      if (cap > 4 && (rnd() & 3UL) == 0) {
        uint8_t slot = static_cast<uint8_t>(4U + (rnd() % static_cast<uint32_t>(cap - 4U)));
        nn.replay[slot] = cur;
      }
    }
  }
  return err;
}

void nnSaveState() { saveBest(); }
void nnRestoreState() { restoreBest(); }

// Strict disjoint split: train candidates ONLY on [0, trEnd), evaluate ONLY on held-out [trEnd, valEnd).
// Rejected candidates restore model parameters and r1/r2 gradient residue.
// Budget arbitration runs AFTER candidate evaluation so trEnd/valEnd stay identical for base and candidate.
void nnAutoTune() {
  if (nn.replayCnt < 6) return;
  const uint8_t valEnd = nn.replayCnt;
  uint8_t valCnt = static_cast<uint8_t>(valEnd / 3U);
  if (valCnt < 2) valCnt = 2;
  const uint8_t trEnd = static_cast<uint8_t>(valEnd - valCnt);

  memset(nn.hUtil, 0, sizeof(nn.hUtil));
  evalSlice(0, trEnd, true);  // track firing utility on train slice so healthy neurons aren't falsely pruned
  uint16_t base = evalSlice(trEnd, valEnd, false);
  saveBest();

  static const uint8_t lrChoices[3] = {2, 3, 4};
  uint8_t oldLr = nn.lrThresh, oldSt = nn.sparseTol;
  nn.lrProbeIdx = static_cast<uint8_t>((nn.lrProbeIdx + 1U) % 3U);
  nn.lrThresh = lrChoices[nn.lrProbeIdx];
  if (nn.lrThresh == oldLr) { nn.lrProbeIdx = static_cast<uint8_t>((nn.lrProbeIdx + 1U) % 3U); nn.lrThresh = lrChoices[nn.lrProbeIdx]; }
  nn.sparseTol = (oldSt == 1) ? 2 : 1;
  trainSlice(0, trEnd, 4);
  uint16_t cand = evalSlice(trEnd, valEnd, false);
  if (cand < base) { base = cand; saveBest(); }
  else { nn.lrThresh = oldLr; nn.sparseTol = oldSt; restoreBest(); if (nn.rbCnt < 65000U) ++nn.rbCnt; }

  uint16_t growThresh = static_cast<uint16_t>(valCnt) * 6U;
  if (base > growThresh && nnCountActive() <= nn.hidCap - 2) {
    const uint32_t rngBeforeGrow = nn.rng;
    uint8_t added = 0;
    for (uint8_t h = 0; h < nn.hidCap && added < 2; ++h) {
      if (!isActive(h)) { initNeuron(h); nn.activeMask |= (1UL << h); ++added; }
    }
    trainSlice(0, trEnd, 8);
    cand = evalSlice(trEnd, valEnd, false);
    if (cand < base) { base = cand; if (nn.growCnt < 65000U) ++nn.growCnt; saveBest(); }
    else { restoreBest(); nn.rng = rngBeforeGrow; if (nn.rbCnt < 65000U) ++nn.rbCnt; }
  }

  for (uint8_t h = 0; h < NnHid && nnCountActive() > 4; ++h) {
    if (!isActive(h) || nn.hUtil[h] != 0) continue;
    uint32_t oldMask = nn.activeMask;
    nn.activeMask &= ~(1UL << h);
    cand = evalSlice(trEnd, valEnd, false);
    if (cand <= base) { base = cand; if (nn.pruneCnt < 65000U) ++nn.pruneCnt; saveBest(); }
    else { nn.activeMask = oldMask; if (nn.rbCnt < 65000U) ++nn.rbCnt; }
  }

  // Weight sparsification (zeros weak |w| <= sparseTol in-place; regularization, not RAM reduction).
  uint8_t zeroed = 0;
  for (uint8_t h = 0; h < NnHid && zeroed < 8; ++h) {
    if (!isActive(h)) continue;
    uint16_t b = static_cast<uint16_t>(h) * NnIn;
    for (uint8_t i = 0; i < NnIn && zeroed < 8; ++i) {
      int8_t w = unpackI4(nn.w1, b + i);
      if (w != 0 && absI16(w) <= nn.sparseTol) {
        packI4(nn.w1, b + i, 0);
        cand = evalSlice(trEnd, valEnd, false);
        if (cand <= base) { base = cand; ++zeroed; }
        else packI4(nn.w1, b + i, w);
      }
    }
  }
  if (nn.sparseCnt <= 65000U - zeroed) nn.sparseCnt = static_cast<uint16_t>(nn.sparseCnt + zeroed);

  // Runtime quota arbitration (runs AFTER evaluation; checks activeMask so high-index neurons are never stranded).
  uint8_t actNow = nnCountActive();
  if (nn.drift && nn.hidCap > 16 && nn.replayCap < ReplayMax &&
      (nn.activeMask >> (nn.hidCap - 2)) == 0UL) {
    nn.hidCap -= 2;
    nn.replayCap = static_cast<uint8_t>(nn.replayCap + 2);
    if (nn.replayCap > ReplayMax) nn.replayCap = ReplayMax;
    if (nn.budgetShifts < 250) ++nn.budgetShifts;
  } else if (base > growThresh && actNow + 2 > nn.hidCap &&
             nn.hidCap <= NnHid - 2 && nn.replayCap > 8) {
    nn.replayCap -= 2;
    if (nn.replayCnt > nn.replayCap) nn.replayCnt = nn.replayCap;
    nn.hidCap += 2;
    if (nn.budgetShifts < 250) ++nn.budgetShifts;
  }
  runtimeServiceWdt();
}

void nnExport(uint8_t* out) {
  memcpy(out, &nn.activeMask, 4); out += 4;
  memcpy(out, nn.w1, NnW1Bytes); out += NnW1Bytes;
  memcpy(out, nn.w2, NnW2Bytes); out += NnW2Bytes;
  memcpy(out, nn.b1, NnHid); out += NnHid;
  memcpy(out, nn.b2, NnOut); out += NnOut;
  out[0] = static_cast<uint8_t>(nn.growCnt > 255U ? 255U : nn.growCnt);
  out[1] = static_cast<uint8_t>(nn.pruneCnt > 255U ? 255U : nn.pruneCnt);
  out[2] = static_cast<uint8_t>(nn.rbCnt > 255U ? 255U : nn.rbCnt);
  out[3] = static_cast<uint8_t>(nn.sparseCnt > 255U ? 255U : nn.sparseCnt);
  out[4] = static_cast<uint8_t>(nn.driftCnt > 255U ? 255U : nn.driftCnt);
}

void nnImportByte(uint16_t k, uint8_t v) {
  if (k < 4) { reinterpret_cast<uint8_t*>(&nn.activeMask)[k] = v; return; }
  k -= 4;
  if (k < NnW1Bytes) { nn.w1[k] = v; return; }
  k -= NnW1Bytes;
  if (k < NnW2Bytes) { nn.w2[k] = v; return; }
  k -= NnW2Bytes;
  if (k < NnHid) { nn.b1[k] = static_cast<int8_t>(v); return; }
  k -= NnHid;
  if (k < NnOut) { nn.b2[k] = static_cast<int8_t>(v); return; }
  k -= NnOut;
  if (k == 0) nn.growCnt = v; else if (k == 1) nn.pruneCnt = v;
  else if (k == 2) nn.rbCnt = v; else if (k == 3) nn.sparseCnt = v; else if (k == 4) nn.driftCnt = v;
}

uint32_t nnHash() {
  uint8_t buf[NnExportBytes];
  nnExport(buf);
  uint32_t h = 2166136261UL;
  for (uint8_t i = 0; i < NnExportBytes; ++i) { h ^= buf[i]; h *= 16777619UL; }
  return h;
}
