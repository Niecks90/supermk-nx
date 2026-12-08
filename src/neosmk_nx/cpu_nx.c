#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <stdbool.h>

#include "cpu.h"
#include "statehandler.h"
#include "snes_fast_bus.h"

int g_cpuTraceOn = 0;
uint32_t g_cpuTraceLo = 0, g_cpuTraceHi = 0;
bool (*g_cpuRecompHook)(Cpu*) = NULL;

#define CPU_FAST_BUS 0
#define CPU_SUFFIX _generic
#include "cpu_ops_nx.h"
#undef CPU_FAST_BUS
#undef CPU_SUFFIX

#define CPU_FAST_BUS 1
#define CPU_SUFFIX _fast
#include "cpu_ops_nx.h"
#undef CPU_FAST_BUS
#undef CPU_SUFFIX

Cpu* cpu_init(void* mem, CpuReadHandler read, CpuWriteHandler write, CpuIdleHandler idle) {
  Cpu* cpu = malloc(sizeof(Cpu));
  cpu->mem = mem;
  cpu->read = read;
  cpu->write = write;
  cpu->idle = idle;
  return cpu;
}

void cpu_free(Cpu* cpu) {
  free(cpu);
}

void cpu_reset(Cpu* cpu, bool hard) {
  if(hard) {
    cpu->a = 0;
    cpu->x = 0;
    cpu->y = 0;
    cpu->sp = 0;
    cpu->pc = 0;
    cpu->dp = 0;
    cpu->k = 0;
    cpu->db = 0;
    cpu->c = false;
    cpu->z = false;
    cpu->v = false;
    cpu->n = false;
    cpu->i = false;
    cpu->d = false;
    cpu->xf = false;
    cpu->mf = false;
    cpu->e = false;
    cpu->irqWanted = false;
  }
  cpu->waiting = false;
  cpu->stopped = false;
  cpu->nmiWanted = false;
  cpu->intWanted = false;
  cpu->resetWanted = true;
}

void cpu_handleState(Cpu* cpu, StateHandler* sh) {
  sh_handleBools(sh,
    &cpu->c, &cpu->z, &cpu->v, &cpu->n, &cpu->i, &cpu->d, &cpu->xf, &cpu->mf, &cpu->e, &cpu->waiting, &cpu->stopped,
    &cpu->irqWanted, &cpu->nmiWanted, &cpu->intWanted, &cpu->resetWanted, NULL
  );
  sh_handleBytes(sh, &cpu->k, &cpu->db, NULL);
  sh_handleWords(sh, &cpu->a, &cpu->x, &cpu->y, &cpu->sp, &cpu->pc, &cpu->dp, NULL);
}

static inline void cpu_stepFast(Cpu* cpu) {
  if(__builtin_expect(cpu->resetWanted, 0)) {
    cpu->resetWanted = false;
    cpu_read_fast(cpu, (cpu->k << 16) | cpu->pc);
    cpu_idle_fast(cpu);
    cpu_read_fast(cpu, 0x100 | (cpu->sp-- & 0xff));
    cpu_read_fast(cpu, 0x100 | (cpu->sp-- & 0xff));
    cpu_read_fast(cpu, 0x100 | (cpu->sp-- & 0xff));
    cpu->sp = (cpu->sp & 0xff) | 0x100;
    cpu->e = true;
    cpu->i = true;
    cpu->d = false;
    cpu_setFlags_fast(cpu, cpu_getFlags_fast(cpu));
    cpu->k = 0;
    cpu->pc = cpu_readWord_fast(cpu, 0xfffc, 0xfffd, false);
    return;
  }
  if(__builtin_expect(cpu->stopped, 0)) {
    cpu_idleWait_fast(cpu);
    return;
  }
  if(__builtin_expect(cpu->waiting, 0)) {
    if(cpu->irqWanted || cpu->nmiWanted) {
      cpu->waiting = false;
      cpu_idle_fast(cpu);
      cpu_checkInt_fast(cpu);
      cpu_idle_fast(cpu);
      return;
    } else {
      cpu_idleWait_fast(cpu);
      return;
    }
  }
  if(__builtin_expect(cpu->intWanted, 0)) {
    cpu_read_fast(cpu, (cpu->k << 16) | cpu->pc);
    cpu_doInterrupt_fast(cpu);
  } else {
    uint8_t opcode = cpu_readOpcode_fast(cpu);
    cpu_doOpcode_fast(cpu, opcode);
  }
}

void cpu_runFrameFast(Cpu* cpu, Snes* snes) {
  while(snes->inVblank) {
    cpu_stepFast(cpu);
  }
  uint32_t frame = snes->frames;
  while(!snes->inVblank && frame == snes->frames) {
    cpu_stepFast(cpu);
  }
}

void cpu_runOpcode(Cpu* cpu) {
  if(cpu->resetWanted) {
    cpu->resetWanted = false;
    cpu_read_generic(cpu, (cpu->k << 16) | cpu->pc);
    cpu_idle_generic(cpu);
    cpu_read_generic(cpu, 0x100 | (cpu->sp-- & 0xff));
    cpu_read_generic(cpu, 0x100 | (cpu->sp-- & 0xff));
    cpu_read_generic(cpu, 0x100 | (cpu->sp-- & 0xff));
    cpu->sp = (cpu->sp & 0xff) | 0x100;
    cpu->e = true;
    cpu->i = true;
    cpu->d = false;
    cpu_setFlags_generic(cpu, cpu_getFlags_generic(cpu));
    cpu->k = 0;
    cpu->pc = cpu_readWord_generic(cpu, 0xfffc, 0xfffd, false);
    return;
  }
  if(cpu->stopped) {
    cpu_idleWait_generic(cpu);
    return;
  }
  if(cpu->waiting) {
    if(cpu->irqWanted || cpu->nmiWanted) {
      cpu->waiting = false;
      cpu_idle_generic(cpu);
      cpu_checkInt_generic(cpu);
      cpu_idle_generic(cpu);
      return;
    } else {
      cpu_idleWait_generic(cpu);
      return;
    }
  }
  if(cpu->intWanted) {
    cpu_read_generic(cpu, (cpu->k << 16) | cpu->pc);
    cpu_doInterrupt_generic(cpu);
  } else {
    if (g_cpuRecompHook && g_cpuRecompHook(cpu)) return;
    uint8_t opcode = cpu_readOpcode_generic(cpu);
    cpu_doOpcode_generic(cpu, opcode);
  }
}

void cpu_nmi(Cpu* cpu) {
  cpu->nmiWanted = true;
}

void cpu_setIrq(Cpu* cpu, bool state) {
  cpu->irqWanted = state;
}
