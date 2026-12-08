#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <stdbool.h>

#include "spc.h"
#include "statehandler.h"
#include "apu_fast.h"

#define SPC_FAST_APU 0
#define SPC_SUFFIX _generic
#include "spc_ops_nx.h"
#undef SPC_FAST_APU
#undef SPC_SUFFIX

#define SPC_FAST_APU 1
#define SPC_SUFFIX _fast
#include "spc_ops_nx.h"
#undef SPC_FAST_APU
#undef SPC_SUFFIX

Spc* spc_init(void* mem, SpcReadHandler read, SpcWriteHandler write, SpcIdleHandler idle) {
  Spc* spc = malloc(sizeof(Spc));
  spc->mem = mem;
  spc->read = read;
  spc->write = write;
  spc->idle = idle;
  return spc;
}

void spc_free(Spc* spc) {
  free(spc);
}

void spc_reset(Spc* spc, bool hard) {
  if(hard) {
    spc->a = 0;
    spc->x = 0;
    spc->y = 0;
    spc->sp = 0;
    spc->pc = 0;
    spc->c = false;
    spc->z = false;
    spc->v = false;
    spc->n = false;
    spc->i = false;
    spc->h = false;
    spc->p = false;
    spc->b = false;
  }
  spc->stopped = false;
  spc->resetWanted = true;
}

void spc_handleState(Spc* spc, StateHandler* sh) {
  sh_handleBools(sh,
    &spc->c, &spc->z, &spc->v, &spc->n, &spc->i, &spc->h, &spc->p, &spc->b, &spc->stopped,
    &spc->resetWanted, NULL
  );
  sh_handleBytes(sh, &spc->a, &spc->x, &spc->y, &spc->sp, NULL);
  sh_handleWords(sh, &spc->pc, NULL);
}

void spc_runOpcode(Spc* spc) {
  spc_runOpcode_impl_generic(spc);
}

void spc_runCyclesFast(Spc* spc, Apu* apu, int wantedCycles) {
  uint32_t startCycles = apu->cycles;
  while((int)(uint32_t)(apu->cycles - startCycles) < wantedCycles) {
    spc_runOpcode_impl_fast(spc);
  }
}
