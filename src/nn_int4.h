#pragma once
#include <stdint.h>

constexpr uint8_t NnIn = 6, NnHid = 32, NnOut = 4;
constexpr uint8_t NnW1Bytes = (NnIn * NnHid) / 2;   // 96 B, 192 packed INT4 weights
constexpr uint8_t NnW2Bytes = (NnHid * NnOut) / 2;  // 64 B, 128 packed INT4 weights
constexpr uint8_t ReplayMax = 20;
constexpr uint8_t BudgetTotal = 40;                 // hidCap + replayCap <= 40 (zero-malloc arena budget)
constexpr uint8_t NnExportBytes = 4 + NnW1Bytes + NnW2Bytes + NnHid + NnOut + 5;  // 205

struct NnSample { int8_t x[NnIn]; int8_t y[NnOut]; };

struct Nn {
  uint8_t  w1[NnW1Bytes], w2[NnW2Bytes];  // packed signed INT4 weights [-7..7]
  uint8_t  r1[NnW1Bytes], r2[NnW2Bytes];  // packed INT4 gradient residue
  int8_t   b1[NnHid], b2[NnOut];
  uint32_t activeMask;                    // hidden neurons currently enabled
  uint8_t  hUtil[NnHid];                  // firing counter used for pruning
  uint8_t  lrThresh, sparseTol, drift, lrProbeIdx;
  uint8_t  hidCap, replayCap, budgetShifts;
  uint16_t growCnt, pruneCnt, rbCnt, sparseCnt, driftCnt, crystCnt;
  uint16_t ema16, best16;                 // 16 x mean absolute prediction error (EMA / best)
  uint32_t ema256;                        // 256 x EMA accumulator (prevents integer dead-zone stall)
  uint32_t steps, rng;
  NnSample replay[ReplayMax];
  uint8_t  replayCnt, recencyIdx;
};

extern Nn nn;

void nnReset(uint8_t initActive);
uint8_t nnCountActive();
void nnForward(const int8_t* x, int8_t* hAct, int8_t* yOut, bool trackUtil);
void nnTrainSample(const NnSample& s);
void nnTrainReplay(uint8_t epochs);
uint16_t nnOnlineStep(const int8_t* x, const int8_t* yTarget, int8_t* yPred, bool updateReplay = true);
void nnAutoTune();
void nnSaveState();   // saves weights, biases, mask, and r1/r2 residues into static snapshot (zero stack)
void nnRestoreState();
void nnExport(uint8_t* out);                       // NnExportBytes bytes
void nnImportByte(uint16_t k, uint8_t v);          // k in [0, NnExportBytes)
uint32_t nnHash();
