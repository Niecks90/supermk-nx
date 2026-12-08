#ifndef NEOSMK_SNES_FAST_BUS_H
#define NEOSMK_SNES_FAST_BUS_H

#include "snes.h"
#include "cpu.h"
#include "dma.h"
#include "cart.h"
#include "ppu.h"
#include "input.h"

#ifdef __SWITCH__
#include <switch.h>
static inline uint64_t snes_prof_now_ns(void) {
  return armTicksToNs(armGetSystemTick());
}
#else
static inline uint64_t snes_prof_now_ns(void) {
  return 0;
}
#endif

extern bool     g_snesProfActive;
extern uint64_t g_snesProfPpuNs;
extern uint64_t g_snesProfPpuBgNs;
extern uint64_t g_snesProfPpuObjNs;
extern uint64_t g_snesProfPpuM7Ns;
extern uint64_t g_snesProfApuNs;
extern uint64_t g_snesProfOtherNs;
extern uint32_t g_snesPendingApuMasterCycles;

void snes_runCyclesNoRefresh(Snes* snes, int cycles);
void snes_flushApuPending(Snes* snes);
void cpu_runFrameFast(Cpu* cpu, Snes* snes);

static inline int snes_fastAccessTime(const Snes* snes, uint32_t adr) {
  uint8_t bank = (uint8_t)(adr >> 16);
  uint16_t a16 = (uint16_t)adr;
  if (a16 >= 0x8000 || (bank & 0x40)) {
    return (snes->fastMem && bank >= 0x80) ? 6 : 8;
  }
  if (a16 < 0x2000 || a16 >= 0x6000) return 8;
  if (a16 < 0x4000 || a16 >= 0x4200) return 6;
  return 12;
}

static inline void snes_fastRunCycles(Snes* snes, int cycles) {
  uint16_t h = snes->hPos;
  if (__builtin_expect(h < 536 && h + cycles >= 536, 0)) {
    cycles += 40;
  }
  uint16_t hNext = h + (uint16_t)cycles;
  if (__builtin_expect(
      h > 16 && hNext < 1360 &&
      !(h <= 512 && hNext > 512) &&
      !(h <= 1104 && hNext > 1104) &&
      !snes->hIrqEnabled &&
      snes->autoJoyTimer == 0 &&
      snes->input2->type != inputDeviceSuperScope, 1)) {
    snes->cycles += (uint64_t)cycles;
    snes->hPos = hNext;
    g_snesPendingApuMasterCycles += (uint32_t)cycles;
    return;
  }
  snes_runCyclesNoRefresh(snes, cycles);
}

static inline uint8_t snes_fastReadMem(Snes* snes, uint32_t adr) {
  uint8_t bank = (uint8_t)(adr >> 16);
  uint16_t a16 = (uint16_t)adr;
  uint8_t val;
  if (bank == 0x7e || bank == 0x7f) {
    val = snes->ram[((bank & 1) << 16) | a16];
  } else if (!(bank & 0x40) && a16 < 0x2000) {
    val = snes->ram[a16];
  } else if ((a16 >= 0x8000 || (bank & 0x40)) && snes->cart->type == 5) {
    val = snes->cart->rom[(((bank & 0x3f) << 16) | a16) & (snes->cart->romSize - 1)];
  } else {
    return snes_read(snes, adr);
  }
  snes->openBus = val;
  return val;
}

static inline void snes_fastWriteMem(Snes* snes, uint32_t adr, uint8_t val) {
  uint8_t bank = (uint8_t)(adr >> 16);
  uint16_t a16 = (uint16_t)adr;
  if (bank == 0x7e || bank == 0x7f) {
    snes->openBus = val;
    snes->ram[((bank & 1) << 16) | a16] = val;
    return;
  }
  if (!(bank & 0x40) && a16 < 0x2000) {
    snes->openBus = val;
    snes->ram[a16] = val;
    return;
  }
  snes_write(snes, adr, val);
}

static inline void snes_fastCpuIdle(Snes* snes) {
  Dma* dma = snes->dma;
  if (__builtin_expect(dma->dmaState != 0 || dma->hdmaInitRequested || dma->hdmaRunRequested, 0)) {
    dma_handleDma(dma, 6);
  }
  snes_fastRunCycles(snes, 6);
}

static inline uint8_t snes_fastCpuRead(Snes* snes, uint32_t adr) {
  int cycles = snes_fastAccessTime(snes, adr);
  Dma* dma = snes->dma;
  if (__builtin_expect(dma->dmaState != 0 || dma->hdmaInitRequested || dma->hdmaRunRequested, 0)) {
    dma_handleDma(dma, cycles);
  }
  snes_fastRunCycles(snes, cycles);
  return snes_fastReadMem(snes, adr);
}

static inline void snes_fastCpuWrite(Snes* snes, uint32_t adr, uint8_t val) {
  int cycles = snes_fastAccessTime(snes, adr);
  Dma* dma = snes->dma;
  if (__builtin_expect(dma->dmaState != 0 || dma->hdmaInitRequested || dma->hdmaRunRequested, 0)) {
    dma_handleDma(dma, cycles);
  }
  snes_fastRunCycles(snes, cycles);
  snes_fastWriteMem(snes, adr, val);
}

#endif
