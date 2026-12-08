#ifndef NEOSMK_APU_FAST_H
#define NEOSMK_APU_FAST_H

#include "apu.h"
#include "dsp.h"

void spc_runCyclesFast(Spc* spc, Apu* apu, int wantedCycles);

#define APU_UPDATE_TIMER(apu, idx, period) do { \
  Timer* _t = &(apu)->timer[idx]; \
  if (__builtin_expect(_t->cycles == 0, 0)) { \
    _t->cycles = (uint8_t)((period) - 1); \
    if (_t->enabled) { \
      _t->divider++; \
      if (_t->divider == _t->target) { \
        _t->divider = 0; \
        _t->counter = (_t->counter + 1) & 0xf; \
      } \
    } \
  } else { \
    _t->cycles--; \
  } \
} while (0)

static inline void apu_cycleFast(Apu* apu) {
  if (__builtin_expect((apu->cycles & 0x1f) == 0, 0)) {
    dsp_cycle(apu->dsp);
  }
  APU_UPDATE_TIMER(apu, 0, 128);
  APU_UPDATE_TIMER(apu, 1, 128);
  APU_UPDATE_TIMER(apu, 2, 16);
  apu->cycles++;
}

static inline uint8_t apu_spcReadFast(Apu* apu, uint16_t adr) {
  apu_cycleFast(apu);
  if (__builtin_expect(adr < 0xf0 || (adr >= 0x100 && adr < 0xffc0), 1)) {
    return apu->ram[adr];
  }
  return apu_read(apu, adr);
}

static inline void apu_spcWriteFast(Apu* apu, uint16_t adr, uint8_t val) {
  apu_cycleFast(apu);
  if (__builtin_expect(adr < 0xf0 || adr >= 0x100, 1)) {
    apu->ram[adr] = val;
    return;
  }
  apu_write(apu, adr, val);
}

static inline void apu_spcIdleFast(Apu* apu) {
  apu_cycleFast(apu);
}

#endif
