
#include <stdio.h>
#include <stdlib.h>
#include <stddef.h>
#include <string.h>
#include <stdint.h>
#include <stdbool.h>

#include "ppu.h"
#include "snes.h"
#include "statehandler.h"
#include "snes_fast_bus.h"

// array for layer definitions per mode:
//   0-7: mode 0-7; 8: mode 1 + l3prio; 9: mode 7 + extbg

//   0-3; layers 1-4; 4: sprites; 5: nonexistent
static const int layersPerMode[10][12] = {
  {4, 0, 1, 4, 0, 1, 4, 2, 3, 4, 2, 3},
  {4, 0, 1, 4, 0, 1, 4, 2, 4, 2, 5, 5},
  {4, 0, 4, 1, 4, 0, 4, 1, 5, 5, 5, 5},
  {4, 0, 4, 1, 4, 0, 4, 1, 5, 5, 5, 5},
  {4, 0, 4, 1, 4, 0, 4, 1, 5, 5, 5, 5},
  {4, 0, 4, 1, 4, 0, 4, 1, 5, 5, 5, 5},
  {4, 0, 4, 4, 0, 4, 5, 5, 5, 5, 5, 5},
  {4, 4, 4, 0, 4, 5, 5, 5, 5, 5, 5, 5},
  {2, 4, 0, 1, 4, 0, 1, 4, 4, 2, 5, 5},
  {4, 4, 1, 4, 0, 4, 1, 5, 5, 5, 5, 5}
};

static const int prioritysPerMode[10][12] = {
  {3, 1, 1, 2, 0, 0, 1, 1, 1, 0, 0, 0},
  {3, 1, 1, 2, 0, 0, 1, 1, 0, 0, 5, 5},
  {3, 1, 2, 1, 1, 0, 0, 0, 5, 5, 5, 5},
  {3, 1, 2, 1, 1, 0, 0, 0, 5, 5, 5, 5},
  {3, 1, 2, 1, 1, 0, 0, 0, 5, 5, 5, 5},
  {3, 1, 2, 1, 1, 0, 0, 0, 5, 5, 5, 5},
  {3, 1, 2, 1, 0, 0, 5, 5, 5, 5, 5, 5},
  {3, 2, 1, 0, 0, 5, 5, 5, 5, 5, 5, 5},
  {1, 3, 1, 1, 2, 0, 0, 1, 0, 0, 5, 5},
  {3, 2, 1, 1, 0, 0, 0, 5, 5, 5, 5, 5}
};

static const int layerCountPerMode[10] = {
  12, 10, 8, 8, 8, 8, 6, 5, 10, 7
};

static const int bitDepthsPerMode[10][4] = {
  {2, 2, 2, 2},
  {4, 4, 2, 5},
  {4, 4, 5, 5},
  {8, 4, 5, 5},
  {8, 2, 5, 5},
  {4, 2, 5, 5},
  {4, 5, 5, 5},
  {8, 5, 5, 5},
  {4, 4, 2, 5},
  {8, 7, 5, 5}
};

static const int spriteSizes[8][2] = {
  {8, 16}, {8, 32}, {8, 64}, {16, 32},
  {16, 64}, {32, 64}, {16, 32}, {16, 32}
};

/* Precomputed (((c << 3) | (c >> 2)) * brightness) / 15 LUT to eliminate per-pixel divisions */
#define BRIGHT_ROW(b) { \
  ((0*b)/15), ((8*b)/15), ((16*b)/15), ((24*b)/15), ((33*b)/15), ((41*b)/15), ((49*b)/15), ((57*b)/15), \
  ((66*b)/15), ((74*b)/15), ((82*b)/15), ((90*b)/15), ((99*b)/15), ((107*b)/15), ((115*b)/15), ((123*b)/15), \
  ((132*b)/15), ((140*b)/15), ((148*b)/15), ((156*b)/15), ((165*b)/15), ((173*b)/15), ((181*b)/15), ((189*b)/15), \
  ((198*b)/15), ((206*b)/15), ((214*b)/15), ((222*b)/15), ((231*b)/15), ((239*b)/15), ((247*b)/15), ((255*b)/15) \
}
static const uint8_t s_bright_lut[16][32] = {
  BRIGHT_ROW(0), BRIGHT_ROW(1), BRIGHT_ROW(2), BRIGHT_ROW(3),
  BRIGHT_ROW(4), BRIGHT_ROW(5), BRIGHT_ROW(6), BRIGHT_ROW(7),
  BRIGHT_ROW(8), BRIGHT_ROW(9), BRIGHT_ROW(10), BRIGHT_ROW(11),
  BRIGHT_ROW(12), BRIGHT_ROW(13), BRIGHT_ROW(14), BRIGHT_ROW(15)
};
#undef BRIGHT_ROW

static inline void ppu_handlePixel(Ppu* ppu, int x, int y);
static inline int ppu_getPixel(Ppu* ppu, int x, int y, bool sub, int* r, int* g, int* b);
static inline uint16_t ppu_getOffsetValue(Ppu* ppu, int col, int row);
static inline int ppu_getPixelForBgLayer(Ppu* ppu, int x, int y, int layer, bool priority);
static inline void ppu_handleOPT(Ppu* ppu, int layer, int* lx, int* ly);
static inline void ppu_calculateMode7Starts(Ppu* ppu, int y);
static inline int ppu_getPixelForMode7(Ppu* ppu, int x, int layer, bool priority);
static inline bool ppu_getWindowState(Ppu* ppu, int layer, int x);
static bool ppu_evaluateSprites(Ppu* ppu, int line, int* outMinX, int* outMaxX);
static uint16_t ppu_getVramRemap(Ppu* ppu);

static const Ppu* s_gpuHintPpu = NULL;
static bool s_gpuFloorHint = false;
static int s_gpuM7Line0 = 0;
static int s_gpuM7Line1 = 0;

void ppu_setGpuHint(Ppu* ppu, bool gpuFloorActive, int m7Line0, int m7Line1) {
  s_gpuHintPpu = ppu;
  s_gpuFloorHint = gpuFloorActive;
  s_gpuM7Line0 = m7Line0;
  s_gpuM7Line1 = m7Line1;
}

static uint64_t s_plane_lut[2][256];
static bool s_lut_ready = false;

static void ppu_initLuts(void) {
  if(s_lut_ready) return;
  for(int b = 0; b < 256; b++) {
    uint64_t v0 = 0, v1 = 0;
    for(int px = 0; px < 8; px++) {
      v0 |= (uint64_t)((b >> (7 - px)) & 1) << (px * 8);
      v1 |= (uint64_t)((b >> px) & 1) << (px * 8);
    }
    s_plane_lut[0][b] = v0;
    s_plane_lut[1][b] = v1;
  }
  s_lut_ready = true;
}

static void ppu_renderAbove_sync(Ppu* ppu, int fromLine);
static void ppu_waitAboveSync(const Ppu* ppu);

typedef struct PpuPalCache {
  uint16_t cgram[256];
  uint64_t pal64[256];
  int      bright;
  int      fmt;
} PpuPalCache;

static PpuPalCache s_mainPalCache  = { .bright = -1, .fmt = -1 };
static PpuPalCache s_abovePalCache = { .bright = -1, .fmt = -1 };

#ifdef __SWITCH__
static Ppu*         s_aboveOwner = NULL;
static Ppu*         s_aboveWorkPpu = NULL;
_Alignas(0x1000) static uint8_t s_aboveStack[0x40000];
static Thread       s_aboveThread;
static Mutex        s_aboveMtx;
static CondVar      s_aboveJobCv;
static CondVar      s_aboveDoneCv;
static bool         s_aboveThreadInit = false;
static bool         s_aboveBusy = false;
static bool         s_aboveHasJob = false;
static bool         s_aboveQuit = false;
static int          s_aboveJobFromLine = 0;

static void ppu_aboveWorkerEntry(void* arg) {
  (void)arg;
  for(;;) {
    mutexLock(&s_aboveMtx);
    while(!s_aboveHasJob && !s_aboveQuit) {
      condvarWait(&s_aboveJobCv, &s_aboveMtx);
    }
    if(s_aboveQuit) {
      mutexUnlock(&s_aboveMtx);
      break;
    }
    int fromLine = s_aboveJobFromLine;
    s_aboveHasJob = false;
    mutexUnlock(&s_aboveMtx);

    ppu_renderAbove_sync(s_aboveWorkPpu, fromLine);

    mutexLock(&s_aboveMtx);
    s_aboveBusy = false;
    condvarWakeOne(&s_aboveDoneCv);
    mutexUnlock(&s_aboveMtx);
  }
}

static void ppu_waitAboveSync(const Ppu* ppu) {
  if(!s_aboveThreadInit || ppu != s_aboveOwner) return;
  mutexLock(&s_aboveMtx);
  while(s_aboveBusy) {
    condvarWait(&s_aboveDoneCv, &s_aboveMtx);
  }
  mutexUnlock(&s_aboveMtx);
}

static void ppu_snapshotAboveState(Ppu* dst, const Ppu* src) {
  memcpy(dst, src, offsetof(Ppu, pixelBuffer));
  dst->pixelOutputFormat = src->pixelOutputFormat;
  dst->wideExt = src->wideExt;
  dst->wideMode = src->wideMode;
  dst->wideFrame = src->wideFrame;
  dst->wideSawMode7 = src->wideSawMode7;
  dst->hudEnabled = src->hudEnabled;
  dst->hudMinLine = src->hudMinLine;
  dst->hudMaxLine = src->hudMaxLine;
  memcpy(dst->hudObjMask, src->hudObjMask, sizeof(src->hudObjMask));
  dst->hudBgMask = src->hudBgMask;
  dst->hudWindowMath = src->hudWindowMath;
  dst->hudWideMath = src->hudWideMath;
  dst->hudDropWideMath = src->hudDropWideMath;
  dst->hudSkip = 0;
  dst->aboveLines = src->aboveLines;
  dst->aboveFromLine = src->aboveFromLine;
  dst->aboveRendered = 0;
  dst->evalAbove = false;
  dst->aboveBgSkip = 0;
  dst->objSepEnabled = src->objSepEnabled;
  dst->objSepMinLine = src->objSepMinLine;
  dst->objSepMaxLine = src->objSepMaxLine;
  memcpy(dst->objSepExclude, src->objSepExclude, sizeof(src->objSepExclude));
  memcpy(dst->objSepFront, src->objSepFront, sizeof(src->objSepFront));
  dst->objSepFrontPal = src->objSepFrontPal;
  dst->objSepFrontMaxLine = src->objSepFrontMaxLine;
  dst->anchorEnabled = src->anchorEnabled;
  dst->anchorLine = src->anchorLine;
  dst->anchorMinLine = src->anchorMinLine;
  dst->anchorMaxLine = src->anchorMaxLine;
  dst->bgAnchorLine = src->bgAnchorLine;
  dst->bgAnchorMinLine = src->bgAnchorMinLine;
  memcpy(dst->objAnchor, src->objAnchor, sizeof(src->objAnchor));
  memcpy(dst->bgAnchor, src->bgAnchor, sizeof(src->bgAnchor));
  dst->colorWindowAnchor = src->colorWindowAnchor;
  memcpy(dst->objHide, src->objHide, sizeof(src->objHide));
}

static bool ppu_startAboveAsync(Ppu* ppu, int fromLine) {
  if(!s_aboveThreadInit || ppu != s_aboveOwner || !s_aboveWorkPpu) return false;
  ppu_waitAboveSync(ppu);
  ppu_snapshotAboveState(s_aboveWorkPpu, ppu);
  ppu->aboveRendered = ppu->aboveLines;
  mutexLock(&s_aboveMtx);
  s_aboveBusy = true;
  s_aboveJobFromLine = fromLine;
  s_aboveHasJob = true;
  condvarWakeOne(&s_aboveJobCv);
  mutexUnlock(&s_aboveMtx);
  return true;
}
#else
static void ppu_waitAboveSync(const Ppu* ppu) { (void)ppu; }
#endif

Ppu* ppu_init(Snes* snes) {
  ppu_initLuts();
  Ppu* ppu = malloc(sizeof(Ppu));
#ifdef __SWITCH__
  if(!s_aboveThreadInit) {
    s_aboveWorkPpu = calloc(1, sizeof(Ppu));
    if(s_aboveWorkPpu) {
      mutexInit(&s_aboveMtx);
      condvarInit(&s_aboveJobCv);
      condvarInit(&s_aboveDoneCv);
      s_aboveBusy = s_aboveHasJob = s_aboveQuit = false;
      Result rc = threadCreate(&s_aboveThread, ppu_aboveWorkerEntry, NULL,
                               s_aboveStack, sizeof(s_aboveStack), 0x2C, 2);
      if(R_FAILED(rc)) {
        /* Fallback to default core (-2) if Core 2 pinning fails on emulator/hardware */
        rc = threadCreate(&s_aboveThread, ppu_aboveWorkerEntry, NULL,
                          s_aboveStack, sizeof(s_aboveStack), 0x2C, -2);
      }
      if(R_SUCCEEDED(rc)) {
        rc = threadStart(&s_aboveThread);
        if(R_SUCCEEDED(rc)) {
          s_aboveOwner = ppu;
          s_aboveThreadInit = true;
        } else {
          threadClose(&s_aboveThread);
          free(s_aboveWorkPpu);
          s_aboveWorkPpu = NULL;
        }
      } else {
        free(s_aboveWorkPpu);
        s_aboveWorkPpu = NULL;
      }
    }
  }
#endif
  ppu->snes = snes;
  ppu_setPixelOutputFormat(ppu, ppu_pixelOutputFormatBGRX);
  ppu->wideExt = 0;
  ppu->wideMode = ppu_wideModeMode7;
  ppu->wideFrame = false;
  ppu->wideSawMode7 = false;
  memset(ppu->widePixelBuffer, 0, sizeof(ppu->widePixelBuffer));
  memset(ppu->m7lines, 0, sizeof(ppu->m7lines));
  ppu->hudEnabled = false;
  ppu->hudMinLine = 0;
  ppu->hudMaxLine = 0;
  memset(ppu->hudObjMask, 0, sizeof(ppu->hudObjMask));
  ppu->hudBgMask = 0;
  ppu->hudWindowMath = false;
  ppu->hudSkip = 0;
  ppu->hudWideMath = false;
  ppu->hudDropWideMath = false;
  memset(ppu->hudBuffer, 0, sizeof(ppu->hudBuffer));
  ppu->aboveLines = 0;
  ppu->aboveFromLine = 0;
  ppu->aboveRendered = 0;
  ppu->evalAbove = false;
  ppu->aboveBgSkip = 0;
  ppu->m7Override = NULL;
  ppu->m7OverrideMaxLine = 0;
  ppu->m7OverrideLine = false;
  ppu->objSepEnabled = false;
  ppu->objSepMinLine = 0;
  ppu->objSepMaxLine = 0;
  memset(ppu->objSepExclude, 0, sizeof(ppu->objSepExclude));
  memset(ppu->objSepBuffer, 0, sizeof(ppu->objSepBuffer));
  memset(ppu->objSepIndex, 0, sizeof(ppu->objSepIndex));
  memset(ppu->objSepFront, 0, sizeof(ppu->objSepFront));
  ppu->objSepFrontPal = 0;
  ppu->objSepFrontMaxLine = 0;
  ppu->anchorEnabled = false;
  ppu->anchorLine = false;
  ppu->anchorMinLine = ppu->anchorMaxLine = 0;
  ppu->bgAnchorLine = false;
  ppu->bgAnchorMinLine = 0;
  memset(ppu->objAnchor, 0, sizeof(ppu->objAnchor));
  memset(ppu->bgAnchor, 0, sizeof(ppu->bgAnchor));
  ppu->colorWindowAnchor = 0;
  memset(ppu->objHide, 0, sizeof(ppu->objHide));
  return ppu;
}

void ppu_free(Ppu* ppu) {
#ifdef __SWITCH__
  if(s_aboveThreadInit && ppu == s_aboveOwner) {
    ppu_waitAboveSync(ppu);
    mutexLock(&s_aboveMtx);
    s_aboveQuit = true;
    condvarWakeOne(&s_aboveJobCv);
    mutexUnlock(&s_aboveMtx);
    threadWaitForExit(&s_aboveThread);
    threadClose(&s_aboveThread);
    free(s_aboveWorkPpu);
    s_aboveWorkPpu = NULL;
    s_aboveOwner = NULL;
    s_aboveThreadInit = false;
  }
#endif
  if(ppu == s_gpuHintPpu) {
    s_gpuHintPpu = NULL;
    s_gpuFloorHint = false;
    s_gpuM7Line0 = 0;
    s_gpuM7Line1 = 0;
  }
  free(ppu);
}

void ppu_reset(Ppu* ppu) {
  ppu_waitAboveSync(ppu);
  if(ppu == s_gpuHintPpu) {
    s_gpuFloorHint = false;
    s_gpuM7Line0 = 0;
    s_gpuM7Line1 = 0;
  }
  memset(ppu->vram, 0, sizeof(ppu->vram));
  ppu->vramPointer = 0;
  ppu->vramIncrementOnHigh = false;
  ppu->vramIncrement = 1;
  ppu->vramRemapMode = 0;
  ppu->vramReadBuffer = 0;
  memset(ppu->cgram, 0, sizeof(ppu->cgram));
  ppu->cgramPointer = 0;
  ppu->cgramSecondWrite = false;
  ppu->cgramBuffer = 0;
  memset(ppu->oam, 0, sizeof(ppu->oam));
  memset(ppu->highOam, 0, sizeof(ppu->highOam));
  ppu->oamAdr = 0;
  ppu->oamAdrWritten = 0;
  ppu->oamInHigh = false;
  ppu->oamInHighWritten = false;
  ppu->oamSecondWrite = false;
  ppu->oamBuffer = 0;
  ppu->objPriority = false;
  ppu->objTileAdr1 = 0;
  ppu->objTileAdr2 = 0;
  ppu->objSize = 0;
  memset(ppu->objPixelBuffer, 0, sizeof(ppu->objPixelBuffer));
  memset(ppu->objPriorityBuffer, 0, sizeof(ppu->objPriorityBuffer));
  ppu->timeOver = false;
  ppu->rangeOver = false;
  ppu->objInterlace = false;
  for(int i = 0; i < 4; i++) {
    ppu->bgLayer[i].hScroll = 0;
    ppu->bgLayer[i].vScroll = 0;
    ppu->bgLayer[i].tilemapWider = false;
    ppu->bgLayer[i].tilemapHigher = false;
    ppu->bgLayer[i].tilemapAdr = 0;
    ppu->bgLayer[i].tileAdr = 0;
    ppu->bgLayer[i].bigTiles = false;
    ppu->bgLayer[i].mosaicEnabled = false;
  }
  ppu->scrollPrev = 0;
  ppu->scrollPrev2 = 0;
  ppu->mosaicSize = 1;
  ppu->mosaicStartLine = 1;
  for(int i = 0; i < 5; i++) {
    ppu->layer[i].mainScreenEnabled = false;
    ppu->layer[i].subScreenEnabled = false;
    ppu->layer[i].mainScreenWindowed = false;
    ppu->layer[i].subScreenWindowed = false;
  }
  memset(ppu->m7matrix, 0, sizeof(ppu->m7matrix));
  ppu->m7prev = 0;
  ppu->m7largeField = false;
  ppu->m7charFill = false;
  ppu->m7xFlip = false;
  ppu->m7yFlip = false;
  ppu->m7extBg = false;
  ppu->m7startX = 0;
  ppu->m7startY = 0;
  for(int i = 0; i < 6; i++) {
    ppu->windowLayer[i].window1enabled = false;
    ppu->windowLayer[i].window2enabled = false;
    ppu->windowLayer[i].window1inversed = false;
    ppu->windowLayer[i].window2inversed = false;
    ppu->windowLayer[i].maskLogic = 0;
  }
  ppu->window1left = 0;
  ppu->window1right = 0;
  ppu->window2left = 0;
  ppu->window2right = 0;
  ppu->clipMode = 0;
  ppu->preventMathMode = 0;
  ppu->addSubscreen = false;
  ppu->subtractColor = false;
  ppu->halfColor = false;
  memset(ppu->mathEnabled, 0, sizeof(ppu->mathEnabled));
  ppu->fixedColorR = 0;
  ppu->fixedColorG = 0;
  ppu->fixedColorB = 0;
  ppu->forcedBlank = true;
  ppu->brightness = 0;
  ppu->mode = 0;
  ppu->bg3priority = false;
  ppu->evenFrame = false;
  ppu->pseudoHires = false;
  ppu->overscan = false;
  ppu->frameOverscan = false;
  ppu->interlace = false;
  ppu->frameInterlace = false;
  ppu->directColor = false;
  ppu->hCount = 0;
  ppu->vCount = 0;
  ppu->hCountSecond = false;
  ppu->vCountSecond = false;
  ppu->countersLatched = false;
  ppu->ppu1openBus = 0;
  ppu->ppu2openBus = 0;
  memset(ppu->pixelBuffer, 0, sizeof(ppu->pixelBuffer));
  memset(ppu->widePixelBuffer, 0, sizeof(ppu->widePixelBuffer));
  ppu->wideFrame = false;
  ppu->wideSawMode7 = false;
}

void ppu_handleState(Ppu* ppu, StateHandler* sh) {
  ppu_waitAboveSync(ppu);
  sh_handleBools(sh,
    &ppu->vramIncrementOnHigh, &ppu->cgramSecondWrite, &ppu->oamInHigh, &ppu->oamInHighWritten, &ppu->oamSecondWrite,
    &ppu->objPriority, &ppu->timeOver, &ppu->rangeOver, &ppu->objInterlace, &ppu->m7largeField, &ppu->m7charFill,
    &ppu->m7xFlip, &ppu->m7yFlip, &ppu->m7extBg, &ppu->addSubscreen, &ppu->subtractColor, &ppu->halfColor,
    &ppu->mathEnabled[0], &ppu->mathEnabled[1], &ppu->mathEnabled[2], &ppu->mathEnabled[3], &ppu->mathEnabled[4],
    &ppu->mathEnabled[5], &ppu->forcedBlank, &ppu->bg3priority, &ppu->evenFrame, &ppu->pseudoHires, &ppu->overscan,
    &ppu->frameOverscan, &ppu->interlace, &ppu->frameInterlace, &ppu->directColor, &ppu->hCountSecond, &ppu->vCountSecond,
    &ppu->countersLatched, NULL
  );
  sh_handleBytes(sh,
    &ppu->vramRemapMode, &ppu->cgramPointer, &ppu->cgramBuffer, &ppu->oamAdr, &ppu->oamAdrWritten, &ppu->oamBuffer,
    &ppu->objSize, &ppu->scrollPrev, &ppu->scrollPrev2, &ppu->mosaicSize, &ppu->mosaicStartLine, &ppu->m7prev,
    &ppu->window1left, &ppu->window1right, &ppu->window2left, &ppu->window2right, &ppu->clipMode, &ppu->preventMathMode,
    &ppu->fixedColorR, &ppu->fixedColorG, &ppu->fixedColorB, &ppu->brightness, &ppu->mode,
    &ppu->ppu1openBus, &ppu->ppu2openBus, NULL
  );
  sh_handleWords(sh,
    &ppu->vramPointer, &ppu->vramIncrement, &ppu->vramReadBuffer, &ppu->objTileAdr1, &ppu->objTileAdr2,
    &ppu->hCount, &ppu->vCount, NULL
  );
  sh_handleWordsS(sh,
    &ppu->m7matrix[0], &ppu->m7matrix[1], &ppu->m7matrix[2], &ppu->m7matrix[3], &ppu->m7matrix[4], &ppu->m7matrix[5],
    &ppu->m7matrix[6], &ppu->m7matrix[7], NULL
  );
  sh_handleIntsS(sh, &ppu->m7startX, &ppu->m7startY, NULL);
  for(int i = 0; i < 4; i++) {
    sh_handleBools(sh,
      &ppu->bgLayer[i].tilemapWider, &ppu->bgLayer[i].tilemapHigher, &ppu->bgLayer[i].bigTiles,
      &ppu->bgLayer[i].mosaicEnabled, NULL
    );
    sh_handleWords(sh,
      &ppu->bgLayer[i].hScroll, &ppu->bgLayer[i].vScroll, &ppu->bgLayer[i].tilemapAdr, &ppu->bgLayer[i].tileAdr, NULL
    );
  }
  for(int i = 0; i < 5; i++) {
    sh_handleBools(sh,
      &ppu->layer[i].mainScreenEnabled, &ppu->layer[i].subScreenEnabled, &ppu->layer[i].mainScreenWindowed,
      &ppu->layer[i].subScreenWindowed, NULL
    );
  }
  for(int i = 0; i < 6; i++) {
    sh_handleBools(sh,
      &ppu->windowLayer[i].window1enabled, &ppu->windowLayer[i].window1inversed, &ppu->windowLayer[i].window2enabled,
      &ppu->windowLayer[i].window2inversed, NULL
    );
    sh_handleBytes(sh, &ppu->windowLayer[i].maskLogic, NULL);
  }
  sh_handleWordArray(sh, ppu->vram, 0x8000);
  sh_handleWordArray(sh, ppu->cgram, 0x100);
  sh_handleWordArray(sh, ppu->oam, 0x100);
  sh_handleByteArray(sh, ppu->highOam, 0x20);
  sh_handleByteArray(sh, ppu->objPixelBuffer, 256);
  sh_handleByteArray(sh, ppu->objPriorityBuffer, 256);
}

bool ppu_checkOverscan(Ppu* ppu) {
  // called at (0,225)
  ppu->frameOverscan = ppu->overscan; // set if we have a overscan-frame
  return ppu->frameOverscan;
}

void ppu_handleVblank(Ppu* ppu) {
  // called either right after ppu_checkOverscan at (0,225), or at (0,240)
  if(!ppu->forcedBlank) {
    ppu->oamAdr = ppu->oamAdrWritten;
    ppu->oamInHigh = ppu->oamInHighWritten;
    ppu->oamSecondWrite = false;
  }
  ppu->frameInterlace = ppu->interlace; // set if we have a interlaced frame
}

void ppu_handleFrameStart(Ppu* ppu) {
  ppu_waitAboveSync(ppu);
  // called at (0, 0)
  ppu->mosaicStartLine = 1;
  ppu->rangeOver = false;
  ppu->timeOver = false;
  ppu->evenFrame = !ppu->evenFrame;
  // widescreen: decide from the previous frame whether this one is widened
  ppu->wideFrame = ppu->wideExt > 0 &&
    (ppu->wideMode == ppu_wideModeAlways || ppu->wideSawMode7);
  ppu->wideSawMode7 = false;
  for(int i = 0; i < 240; i++) ppu->m7lines[i].valid = false;
  ppu->aboveRendered = 0;
}

typedef struct PpuPixInfo {
  int mainLayer;        // layer that won the main screen (5 = backdrop)
  int baseR, baseG, baseB;   // its colour before clipping / math
  bool mathByWindow;    // colour math applied here because of the colour window
} PpuPixInfo;

static inline void ppu_composePixel(Ppu* ppu, int x, int y, int* pr, int* pg, int* pb,
                                    int* pr2, int* pg2, int* pb2, PpuPixInfo* info);
static void ppu_renderAbove(Ppu* ppu, int fromLine);
static inline bool ppu_objIsHud(const Ppu* ppu, int x);
static inline bool ppu_objIsSep(const Ppu* ppu, int x);
static inline bool ppu_objIsFront(const Ppu* ppu, int x);
static inline int ppu_objBottomLine(const Ppu* ppu, int n);

static inline uint64_t ppu_packPix64(int pixelOutputFormat, uint8_t b, uint8_t g, uint8_t r,
                                     uint8_t b2, uint8_t g2, uint8_t r2) {
  uint32_t pSub, pMain;
  if(pixelOutputFormat == 1) {
    pSub  = 255U | ((uint32_t)b2 << 8) | ((uint32_t)g2 << 16) | ((uint32_t)r2 << 24);
    pMain = 255U | ((uint32_t)b  << 8) | ((uint32_t)g  << 16) | ((uint32_t)r  << 24);
  } else {
    pSub  = (uint32_t)b2 | ((uint32_t)g2 << 8) | ((uint32_t)r2 << 16) | (255U << 24);
    pMain = (uint32_t)b  | ((uint32_t)g  << 8) | ((uint32_t)r  << 16) | (255U << 24);
  }
  return (uint64_t)pSub | ((uint64_t)pMain << 32);
}

static const uint64_t* ppu_getPal64(const Ppu* ppu, PpuPalCache* cache) {
  int bright = ppu->brightness & 15;
  int fmt = ppu->pixelOutputFormat;
  if(bright != cache->bright || fmt != cache->fmt) {
    const uint8_t* lut = s_bright_lut[bright];
    for(int i = 0; i < 256; i++) {
      uint16_t col = ppu->cgram[i];
      cache->cgram[i] = col;
      uint8_t r = lut[col & 0x1f];
      uint8_t g = lut[(col >> 5) & 0x1f];
      uint8_t b = lut[(col >> 10) & 0x1f];
      cache->pal64[i] = ppu_packPix64(fmt, b, g, r, b, g, r);
    }
    cache->bright = bright;
    cache->fmt = fmt;
  } else if(memcmp(cache->cgram, ppu->cgram, sizeof(cache->cgram)) != 0) {
    const uint8_t* lut = s_bright_lut[bright];
    for(int i = 0; i < 256; i++) {
      uint16_t col = ppu->cgram[i];
      if(cache->cgram[i] != col) {
        cache->cgram[i] = col;
        uint8_t r = lut[col & 0x1f];
        uint8_t g = lut[(col >> 5) & 0x1f];
        uint8_t b = lut[(col >> 10) & 0x1f];
        cache->pal64[i] = ppu_packPix64(fmt, b, g, r, b, g, r);
      }
    }
  }
  return cache->pal64;
}

static void ppu_buildWindowMask(const Ppu* ppu, int layer, int x0, int len, uint8_t* outMask) {
  const WindowLayer* wl = &ppu->windowLayer[layer];
  if(!wl->window1enabled && !wl->window2enabled) {
    memset(outMask, 0, (size_t)len);
    return;
  }
  int shift = (layer == 5 && ppu->wideFrame && ppu->anchorLine) ? ppu->colorWindowAnchor * ppu->wideExt : 0;
  int w1l = ppu->window1left, w1r = ppu->window1right;
  int w2l = ppu->window2left, w2r = ppu->window2right;
  bool w1inv = wl->window1inversed;
  bool w2inv = wl->window2inversed;
  if(wl->window1enabled && !wl->window2enabled) {
    for(int k = 0; k < len; k++) {
      int sx = x0 + k - shift;
      if(sx < 0) sx = 0; else if(sx > 255) sx = 255;
      bool test = (sx >= w1l && sx <= w1r);
      outMask[k] = (uint8_t)(w1inv ? !test : test);
    }
    return;
  }
  if(!wl->window1enabled && wl->window2enabled) {
    for(int k = 0; k < len; k++) {
      int sx = x0 + k - shift;
      if(sx < 0) sx = 0; else if(sx > 255) sx = 255;
      bool test = (sx >= w2l && sx <= w2r);
      outMask[k] = (uint8_t)(w2inv ? !test : test);
    }
    return;
  }
  uint8_t logic = wl->maskLogic;
  for(int k = 0; k < len; k++) {
    int sx = x0 + k - shift;
    if(sx < 0) sx = 0; else if(sx > 255) sx = 255;
    bool t1 = (sx >= w1l && sx <= w1r) ^ w1inv;
    bool t2 = (sx >= w2l && sx <= w2r) ^ w2inv;
    switch(logic) {
      case 0: outMask[k] = (uint8_t)(t1 || t2); break;
      case 1: outMask[k] = (uint8_t)(t1 && t2); break;
      case 2: outMask[k] = (uint8_t)(t1 != t2); break;
      case 3: outMask[k] = (uint8_t)(t1 == t2); break;
      default: outMask[k] = 0; break;
    }
  }
}

// Tile-span BG decoder for Modes 0, 1, 3 (no OPT, no hires, non-directColor, non-mosaic).
// Returns bitmask: bit 0 = any prio0 non-zero pixels written, bit 1 = any prio1 non-zero pixels written.
static uint8_t ppu_decodeBgRow(const Ppu* ppu, int layer, int y, int ext, bool applyHudClip,
                               uint8_t* pri0, uint8_t* pri1) {
  int len = 256 + 2 * ext;
  memset(pri0, 0, (size_t)len);
  memset(pri1, 0, (size_t)len);
  int anchorShift = (ppu->wideFrame && ppu->bgAnchorLine) ? ppu->bgAnchor[layer] * ppu->wideExt : 0;
  int xStart = -ext;
  int xEnd = 256 + ext;
  if(applyHudClip && ppu->mode != 7 && ((ppu->hudBgMask >> layer) & 1)) {
    if(xStart < anchorShift) xStart = anchorShift;
    if(xEnd > anchorShift + 256) xEnd = anchorShift + 256;
    if(xStart >= xEnd) return 0;
  }
  const BgLayer* bg = &ppu->bgLayer[layer];
  int ly = (y + bg->vScroll) & 0x3ff;
  int hScrollEff = (int)bg->hScroll - anchorShift;
  bool bigTiles = bg->bigTiles;
  int tileBits = bigTiles ? 4 : 3;
  int tileHighBit = bigTiles ? 0x200 : 0x100;
  uint16_t widerAdd = bg->tilemapWider ? 0x400 : 0;
  uint16_t rowBase = bg->tilemapAdr + (((ly >> tileBits) & 0x1f) << 5);
  if((ly & tileHighBit) && bg->tilemapHigher) rowBase += bg->tilemapWider ? 0x800 : 0x400;
  int bitDepth = bitDepthsPerMode[ppu->mode][layer];
  int paletteBase = (ppu->mode == 0) ? (8 * layer) : 0;
  int paletteSize = (bitDepth == 2) ? 4 : (bitDepth == 4 ? 16 : 256);
  uint16_t tileAdrBase = bg->tileAdr;
  int ly7 = ly & 7;
  int ly8 = (bool)(ly & 8);
  const uint16_t* vram = ppu->vram;
  uint8_t priMask = 0;

  for(int x = xStart; x < xEnd;) {
    int lx = (x + hScrollEff) & 0x3ff;
    int fineX = lx & 7;
    int span = 8 - fineX;
    if(x + span > xEnd) span = xEnd - x;
    uint16_t tile = vram[(rowBase + ((lx >> tileBits) & 0x1f) + ((lx & tileHighBit) ? widerAdd : 0)) & 0x7fff];
    int paletteNum = (tile & 0x1c00) >> 10;
    int trow = (tile & 0x8000) ? (7 - ly7) : ly7;
    int tileNum = tile & 0x3ff;
    if(bigTiles) {
      if(((bool)(lx & 8)) ^ ((bool)(tile & 0x4000))) tileNum += 1;
      if(ly8 ^ ((bool)(tile & 0x8000))) tileNum += 0x10;
    }
    uint16_t tBase = (tileAdrBase + ((tileNum & 0x3ff) * 4 * bitDepth)) & 0x7fff;
    bool hflip = (tile & 0x4000) != 0;
    const uint64_t* plut = s_plane_lut[hflip];
    uint16_t pl1 = vram[(tBase + trow) & 0x7fff];
    uint64_t p = plut[(uint8_t)pl1] | (plut[(uint8_t)(pl1 >> 8)] << 1);
    if(bitDepth > 2) {
      uint16_t pl2 = vram[(tBase + 8 + trow) & 0x7fff];
      p |= (plut[(uint8_t)pl2] << 2) | (plut[(uint8_t)(pl2 >> 8)] << 3);
      if(bitDepth > 4) {
        uint16_t pl3 = vram[(tBase + 16 + trow) & 0x7fff];
        uint16_t pl4 = vram[(tBase + 24 + trow) & 0x7fff];
        p |= (plut[(uint8_t)pl3] << 4) | (plut[(uint8_t)(pl3 >> 8)] << 5) |
             (plut[(uint8_t)pl4] << 6) | (plut[(uint8_t)(pl4 >> 8)] << 7);
      }
    }
    if(p != 0) {
      bool prio = (tile & 0x2000) != 0;
      uint8_t* dst = prio ? pri1 : pri0;
      priMask |= prio ? 2 : 1;
      uint8_t palAdd = (bitDepth == 8) ? 0 : (uint8_t)(paletteSize * (paletteNum + paletteBase));
      uint8_t* out = &dst[x + ext];
      p >>= fineX * 8;
      if(span == 8) {
        uint64_t res = (palAdd && bitDepth < 8)
          ? (p + ((((p + 0x7f7f7f7f7f7f7f7fULL) & 0x8080808080808080ULL) >> 7) * (uint64_t)palAdd))
          : p;
        memcpy(out, &res, 8);
      } else {
        for(int k = 0; k < span; k++) {
          uint8_t px = (uint8_t)(p >> (k * 8));
          if(px) out[k] = (uint8_t)(px + palAdd);
        }
      }
    }
    x += span;
  }
  return priMask;
}

static inline __attribute__((always_inline)) int ppu_getCachedPixel(
    const Ppu* ppu, int actMode, bool sub, int x, int xi, uint8_t hudSkip,
    const uint8_t bgPri0[4][384], const uint8_t bgPri1[4][384],
    const uint8_t winMask[6][384],
    int* r, int* g, int* b)
{
  int layer = 5;
  int pixel = 0;
  int count = layerCountPerMode[actMode];
  const int* layers = layersPerMode[actMode];
  const int* prios = prioritysPerMode[actMode];
  for(int i = 0; i < count; i++) {
    int curLayer = layers[i];
    int curPriority = prios[i];
    bool layerActive;
    if(!sub) {
      layerActive = ppu->layer[curLayer].mainScreenEnabled &&
                    (!ppu->layer[curLayer].mainScreenWindowed || !winMask[curLayer][xi]);
    } else {
      layerActive = ppu->layer[curLayer].subScreenEnabled &&
                    (!ppu->layer[curLayer].subScreenWindowed || !winMask[curLayer][xi]);
    }
    if(layerActive && curLayer < 4) {
      if((hudSkip & 2) && ppu->mode != 7 && ((ppu->hudBgMask >> curLayer) & 1)) {
        layerActive = false;
      } else if((ppu->aboveBgSkip >> curLayer) & 1) {
        layerActive = false;
      } else {
        pixel = curPriority ? bgPri1[curLayer][xi] : bgPri0[curLayer][xi];
      }
    } else if(layerActive) {
      int widx = x + PPU_WIDE_MAX;
      if(ppu->objWidePriority[widx] == curPriority) {
        pixel = ppu->objWidePixel[widx];
        if(pixel && (hudSkip & 1) && ppu_objIsHud(ppu, x)) pixel = 0;
        if(pixel && (hudSkip & 8) && ppu_objIsSep(ppu, x)) pixel = 0;
      }
    }
    if(pixel > 0) {
      layer = curLayer;
      break;
    }
  }
  uint16_t color = ppu->cgram[pixel & 0xff];
  *r = color & 0x1f;
  *g = (color >> 5) & 0x1f;
  *b = (color >> 10) & 0x1f;
  if(layer == 4 && pixel < 0xc0) layer = 6;
  return layer;
}

static inline __attribute__((always_inline)) void ppu_composeCachedPixel(
    const Ppu* ppu, int actMode, int x, int xi, uint8_t hudSkip,
    const uint8_t bgPri0[4][384], const uint8_t bgPri1[4][384],
    const uint8_t winMask[6][384],
    int* pr, int* pg, int* pb, PpuPixInfo* info)
{
  int r = 0, g = 0, b = 0, r2 = 0, g2 = 0, b2 = 0;
  int mainLayer = ppu_getCachedPixel(ppu, actMode, false, x, xi, hudSkip, bgPri0, bgPri1, winMask, &r, &g, &b);
  info->mainLayer = mainLayer;
  info->baseR = r; info->baseG = g; info->baseB = b;
  bool colorWindowState = winMask[5][xi] != 0;
  if(ppu->clipMode == 3 ||
     (ppu->clipMode == 2 && colorWindowState) ||
     (ppu->clipMode == 1 && !colorWindowState)) {
    r = g = b = 0;
  }
  int secondLayer = 5;
  bool mathEnabled = mainLayer < 6 && ppu->mathEnabled[mainLayer] && !(
    ppu->preventMathMode == 3 ||
    (ppu->preventMathMode == 2 && colorWindowState) ||
    (ppu->preventMathMode == 1 && !colorWindowState)
  );
  info->mathByWindow = mathEnabled && (ppu->preventMathMode == 1 || ppu->preventMathMode == 2);
  if(info->mathByWindow && (hudSkip & 4)) mathEnabled = false;
  if(mathEnabled && ppu->addSubscreen) {
    secondLayer = ppu_getCachedPixel(ppu, actMode, true, x, xi, hudSkip, bgPri0, bgPri1, winMask, &r2, &g2, &b2);
  }
  if(mathEnabled) {
    if(ppu->subtractColor) {
      r -= (ppu->addSubscreen && secondLayer != 5) ? r2 : ppu->fixedColorR;
      g -= (ppu->addSubscreen && secondLayer != 5) ? g2 : ppu->fixedColorG;
      b -= (ppu->addSubscreen && secondLayer != 5) ? b2 : ppu->fixedColorB;
    } else {
      r += (ppu->addSubscreen && secondLayer != 5) ? r2 : ppu->fixedColorR;
      g += (ppu->addSubscreen && secondLayer != 5) ? g2 : ppu->fixedColorG;
      b += (ppu->addSubscreen && secondLayer != 5) ? b2 : ppu->fixedColorB;
    }
    if(ppu->halfColor && (secondLayer != 5 || !ppu->addSubscreen)) {
      r >>= 1; g >>= 1; b >>= 1;
    }
    if(r > 31) r = 31; else if(r < 0) r = 0;
    if(g > 31) g = 31; else if(g < 0) g = 0;
    if(b > 31) b = 31; else if(b < 0) b = 0;
  }
  *pr = r; *pg = g; *pb = b;
}

static void ppu_runFastBgLine(Ppu* ppu, int line, bool hasSprites, int sprMinX, int sprMaxX) {
  int ext = ppu->wideFrame ? ppu->wideExt : 0;
  if(ext < 0) ext = 0;
  if(ext > PPU_WIDE_MAX) ext = PPU_WIDE_MAX;
  int len = 256 + 2 * ext;
  int cols = 256 + 2 * ppu->wideExt;
  int row = (line - 1) + (ppu->evenFrame ? 0 : 239);
  int actMode = (ppu->mode == 1 && ppu->bg3priority) ? 8 : ppu->mode;
  const uint8_t* lut = s_bright_lut[ppu->brightness & 15];
  const uint64_t* pal64 = ppu_getPal64(ppu, &s_mainPalCache);

  bool needMain[4] = {false, false, false, false};
  bool needSub[4]  = {false, false, false, false};
  bool mainWinAny  = false;
  bool needSubScreen = ppu->addSubscreen;
  for(int l = 0; l < 4; l++) {
    if(bitDepthsPerMode[actMode][l] > 4 && ppu->mode != 3) continue;
    if(ppu->mode == 3 && l > 1) continue;
    if(ppu->layer[l].mainScreenEnabled) {
      needMain[l] = true;
      if(ppu->layer[l].mainScreenWindowed) mainWinAny = true;
    }
    if(needSubScreen && ppu->layer[l].subScreenEnabled) {
      needSub[l] = true;
    }
  }
  if(ppu->layer[4].mainScreenEnabled && ppu->layer[4].mainScreenWindowed) mainWinAny = true;

  uint8_t bgPri0[4][384];
  uint8_t bgPri1[4][384];
  uint8_t priMask[4] = {0, 0, 0, 0};
  for(int l = 0; l < 4; l++) {
    if(needMain[l] || needSub[l]) {
      priMask[l] = ppu_decodeBgRow(ppu, l, line, ext, true, bgPri0[l], bgPri1[l]);
    }
  }

  bool mathAny = (ppu->preventMathMode != 3) &&
                 (ppu->mathEnabled[0] || ppu->mathEnabled[1] || ppu->mathEnabled[2] ||
                  ppu->mathEnabled[3] || ppu->mathEnabled[4] || ppu->mathEnabled[5]);
  bool inHudLines = ppu->hudEnabled && line >= ppu->hudMinLine && line <= ppu->hudMaxLine;
  bool noBgEnv = !mainWinAny && ppu->clipMode == 0 && !mathAny && !(inHudLines && ppu->hudBgMask);

  int outXOff = ppu->wideExt - ext;
  uint8_t* outPixRow = (ppu->wideExt == 0)
    ? &ppu->pixelBuffer[row * 2048]
    : &ppu->widePixelBuffer[row * cols * 8 + outXOff * 8];

  if(noBgEnv) {
    // Only non-zero sprite pixels in [sprMinX .. sprMaxX] can differ from flattened BG slots.
    int sepStride = cols * 4;
    if(ppu->objSepEnabled) {
      memset(&ppu->objSepBuffer[row * sepStride], 0, (size_t)sepStride);
      memset(&ppu->objSepIndex[row * cols], 0, (size_t)cols);
    }
    if(ppu->hudEnabled) {
      memset(&ppu->hudBuffer[row * sepStride], 0, (size_t)sepStride);
    }
    const uint8_t* slotPtr[12];
    int nSlots = 0;
    for(int i = 0; i < layerCountPerMode[actMode]; i++) {
      int cl = layersPerMode[actMode][i];
      if(cl < 4 && needMain[cl]) {
        uint8_t bit = prioritysPerMode[actMode][i] ? 2 : 1;
        if(priMask[cl] & bit) {
          slotPtr[nSlots++] = (bit == 2) ? bgPri1[cl] : bgPri0[cl];
        }
      }
    }
    int sprXi0 = len, sprXi1 = -1;
    if(hasSprites && ppu->layer[4].mainScreenEnabled) {
      sprXi0 = sprMinX + ext; if(sprXi0 < 0) sprXi0 = 0;
      sprXi1 = sprMaxX + ext; if(sprXi1 >= len) sprXi1 = len - 1;
    }
    for(int xi = 0; xi < len; xi++) {
      if(xi >= sprXi0 && xi <= sprXi1 && ppu->objWidePixel[xi - ext + PPU_WIDE_MAX] != 0) {
        int x = xi - ext;
        uint8_t spix = ppu->objWidePixel[x + PPU_WIDE_MAX];
        uint8_t spri = ppu->objWidePriority[x + PPU_WIDE_MAX];
        uint8_t bgPix = 0;
        int count = layerCountPerMode[actMode];
        const int* layers = layersPerMode[actMode];
        const int* prios = prioritysPerMode[actMode];
        int winLayer = 5;
        uint8_t winPix = 0;
        for(int i = 0; i < count; i++) {
          int cl = layers[i], cp = prios[i];
          if(cl < 4) {
            if(needMain[cl]) {
              uint8_t p = cp ? bgPri1[cl][xi] : bgPri0[cl][xi];
              if(p) {
                if(winLayer == 5) { winLayer = cl; winPix = p; }
                bgPix = p;
                break;
              }
            }
          } else if(cp == spri && winLayer == 5) {
            winLayer = 4; winPix = spix;
          }
        }
        if(winLayer == 4) {
          bool isSep = ppu->objSepEnabled && ppu_objIsSep(ppu, x) &&
                       ((line >= ppu->objSepMinLine && line <= ppu->objSepMaxLine) ||
                        (line <= ppu->objSepFrontMaxLine && ppu_objIsFront(ppu, x)));
          bool isHud = !isSep && inHudLines && ppu_objIsHud(ppu, x);
          if(isSep) {
            uint8_t n = ppu->objWideIndex[x + PPU_WIDE_MAX];
            uint16_t scol = ppu->cgram[spix];
            uint8_t* o = &ppu->objSepBuffer[row * sepStride + (outXOff + xi) * 4];
            o[0] = lut[scol & 0x1f]; o[1] = lut[(scol >> 5) & 0x1f]; o[2] = lut[(scol >> 10) & 0x1f];
            o[3] = (uint8_t)(ppu_objIsFront(ppu, x) ? 255 : ppu_objBottomLine(ppu, n));
            ppu->objSepIndex[row * cols + outXOff + xi] = n + 1;
            memcpy(&outPixRow[xi * 8], &pal64[bgPix], 8);
          } else if(isHud) {
            uint16_t hcol = ppu->cgram[spix];
            uint8_t* h = &ppu->hudBuffer[row * sepStride + (outXOff + xi) * 4];
            h[0] = lut[hcol & 0x1f]; h[1] = lut[(hcol >> 5) & 0x1f]; h[2] = lut[(hcol >> 10) & 0x1f];
            h[3] = ppu_hudClassObj;
            memcpy(&outPixRow[xi * 8], &pal64[bgPix], 8);
          } else {
            memcpy(&outPixRow[xi * 8], &pal64[winPix], 8);
          }
          continue;
        }
        memcpy(&outPixRow[xi * 8], &pal64[bgPix], 8);
        continue;
      }
      uint8_t pix = 0;
      for(int s = 0; s < nSlots; s++) {
        uint8_t p = slotPtr[s][xi];
        if(p) { pix = p; break; }
      }
      memcpy(&outPixRow[xi * 8], &pal64[pix], 8);
    }
  } else {
    uint8_t winMask[6][384];
    for(int l = 0; l < 5; l++) {
      bool wNeeded = (ppu->layer[l].mainScreenEnabled && ppu->layer[l].mainScreenWindowed) ||
                     (mathAny && ppu->addSubscreen && ppu->layer[l].subScreenEnabled && ppu->layer[l].subScreenWindowed);
      if(wNeeded) ppu_buildWindowMask(ppu, l, -ext, len, winMask[l]);
    }
    if(ppu->clipMode == 1 || ppu->clipMode == 2 || ppu->preventMathMode == 1 || ppu->preventMathMode == 2) {
      ppu_buildWindowMask(ppu, 5, -ext, len, winMask[5]);
    } else {
      memset(winMask[5], 0, (size_t)len);
    }

    int sepStride = cols * 4;
    uint8_t* sepRow    = ppu->objSepEnabled ? &ppu->objSepBuffer[row * sepStride + outXOff * 4] : NULL;
    uint8_t* sepIdxRow = ppu->objSepEnabled ? &ppu->objSepIndex[row * cols + outXOff] : NULL;
    uint8_t* hudRow    = ppu->hudEnabled    ? &ppu->hudBuffer[row * sepStride + outXOff * 4] : NULL;
    if(ppu->objSepEnabled) {
      memset(&ppu->objSepBuffer[row * sepStride], 0, (size_t)sepStride);
      memset(&ppu->objSepIndex[row * cols], 0, (size_t)cols);
    }
    if(ppu->hudEnabled) {
      memset(&ppu->hudBuffer[row * sepStride], 0, (size_t)sepStride);
    }
    const uint8_t* slotPtr[12];
    uint8_t slotLayer[12];
    int nSlots = 0;
    if(!mainWinAny && ppu->clipMode == 0) {
      for(int i = 0; i < layerCountPerMode[actMode]; i++) {
        int cl = layersPerMode[actMode][i];
        if(cl < 4 && needMain[cl]) {
          uint8_t bit = prioritysPerMode[actMode][i] ? 2 : 1;
          if(priMask[cl] & bit) {
            slotPtr[nSlots] = (bit == 2) ? bgPri1[cl] : bgPri0[cl];
            slotLayer[nSlots++] = (uint8_t)cl;
          }
        }
      }
    }
    int sprXi0 = len, sprXi1 = -1;
    if(hasSprites && ppu->layer[4].mainScreenEnabled) {
      sprXi0 = sprMinX + ext; if(sprXi0 < 0) sprXi0 = 0;
      sprXi1 = sprMaxX + ext; if(sprXi1 >= len) sprXi1 = len - 1;
    }
    bool canInlineFast = !mainWinAny && ppu->clipMode == 0;
    uint8_t hudBgM = inHudLines ? ppu->hudBgMask : 0;
    uint8_t prevMath = ppu->preventMathMode;
    bool mathCheckPerPix = mathAny;

    bool doSep = hasSprites && ppu->objSepEnabled;
    int fmt = ppu->pixelOutputFormat;
    for(int xi = 0; xi < len; xi++) {
      int x = xi - ext;
      if(canInlineFast) {
        bool sprHere = (xi >= sprXi0 && xi <= sprXi1 && ppu->objWidePixel[x + PPU_WIDE_MAX] != 0);
        if(!sprHere) {
          bool mathWinAllow = (prevMath == 0) || (prevMath == 1 && winMask[5][xi]) || (prevMath == 2 && !winMask[5][xi]);
          if(!mathCheckPerPix || prevMath == 3 || !mathWinAllow || !ppu->addSubscreen) {
            uint8_t pix = 0;
            uint8_t winLyr = 5;
            int sWin = 0;
            for(int s = 0; s < nSlots; s++) {
              uint8_t p = slotPtr[s][xi];
              if(p) { pix = p; winLyr = slotLayer[s]; sWin = s; break; }
            }
            bool isHudBg = (winLyr < 4 && ((hudBgM >> winLyr) & 1));
            bool doMath = mathCheckPerPix && prevMath != 3 && mathWinAllow && winLyr < 6 && ppu->mathEnabled[winLyr];
            bool mathByWin = doMath && (prevMath == 1 || prevMath == 2);
            if(!isHudBg) {
              if(mathByWin && inHudLines && ppu->hudWindowMath && (!ppu->hudWideMath || ppu->hudDropWideMath)) {
                memcpy(&outPixRow[xi * 8], &pal64[pix], 8);
                if(hudRow && !ppu->hudWideMath) {
                  uint8_t* h = &hudRow[xi * 4];
                  h[0] = lut[ppu->fixedColorR]; h[1] = lut[ppu->fixedColorG]; h[2] = lut[ppu->fixedColorB];
                  h[3] = (uint8_t)(ppu_hudClassMath | (ppu->subtractColor ? 0x10 : 0) | (ppu->halfColor ? 0x20 : 0));
                }
                continue;
              } else if(!doMath) {
                memcpy(&outPixRow[xi * 8], &pal64[pix], 8);
                continue;
              } else if(!ppu->addSubscreen) {
                uint16_t c = ppu->cgram[pix];
                int r = c & 0x1f, g = (c >> 5) & 0x1f, b = (c >> 10) & 0x1f;
                if(ppu->subtractColor) {
                  r -= ppu->fixedColorR; g -= ppu->fixedColorG; b -= ppu->fixedColorB;
                } else {
                  r += ppu->fixedColorR; g += ppu->fixedColorG; b += ppu->fixedColorB;
                }
                if(ppu->halfColor) { r >>= 1; g >>= 1; b >>= 1; }
                if(r > 31) r = 31; else if(r < 0) r = 0;
                if(g > 31) g = 31; else if(g < 0) g = 0;
                if(b > 31) b = 31; else if(b < 0) b = 0;
                uint64_t val64 = ppu_packPix64(fmt, lut[b], lut[g], lut[r], lut[b], lut[g], lut[r]);
                memcpy(&outPixRow[xi * 8], &val64, 8);
                continue;
              }
            } else if(!doMath) {
              uint8_t bgPix = 0;
              for(int s = sWin + 1; s < nSlots; s++) {
                if((hudBgM >> slotLayer[s]) & 1) continue;
                uint8_t p = slotPtr[s][xi];
                if(p) { bgPix = p; break; }
              }
              memcpy(&outPixRow[xi * 8], &pal64[bgPix], 8);
              if(hudRow) {
                uint16_t hc = ppu->cgram[pix];
                uint8_t* h = &hudRow[xi * 4];
                h[0] = lut[hc & 0x1f]; h[1] = lut[(hc >> 5) & 0x1f]; h[2] = lut[(hc >> 10) & 0x1f];
                h[3] = ppu_hudClassBg;
              }
              continue;
            }
          }
        }
      }
      int r = 0, g = 0, b = 0;
      int hudR = 0, hudG = 0, hudB = 0, hudClass = 0;
      int sepR = 0, sepG = 0, sepB = 0, sepBottom = 0, sepIndex = 0;
      PpuPixInfo info;
      ppu_composeCachedPixel(ppu, actMode, x, xi, 0, bgPri0, bgPri1, winMask, &r, &g, &b, &info);
      if(doSep && (info.mainLayer == 4 || info.mainLayer == 6) && ppu_objIsSep(ppu, x) &&
         ((line >= ppu->objSepMinLine && line <= ppu->objSepMaxLine) ||
          (line <= ppu->objSepFrontMaxLine && ppu_objIsFront(ppu, x)))) {
        sepR = info.baseR; sepG = info.baseG; sepB = info.baseB;
        uint8_t n = ppu->objWideIndex[x + PPU_WIDE_MAX];
        sepBottom = ppu_objIsFront(ppu, x) ? 255 : ppu_objBottomLine(ppu, n);
        sepIndex = n + 1;
        ppu_composeCachedPixel(ppu, actMode, x, xi, 8, bgPri0, bgPri1, winMask, &r, &g, &b, &info);
      }
      if(inHudLines) {
        int ml = info.mainLayer;
        int skip = 0;
        if((ml == 4 || ml == 6) && ppu_objIsHud(ppu, x)) {
          hudClass = ppu_hudClassObj; skip = 1;
          hudR = info.baseR; hudG = info.baseG; hudB = info.baseB;
        } else if(ml < 4 && ((ppu->hudBgMask >> ml) & 1)) {
          hudClass = ppu_hudClassBg; skip = 2;
          hudR = info.baseR; hudG = info.baseG; hudB = info.baseB;
        } else if(ppu->hudWindowMath && info.mathByWindow && !ppu->hudWideMath) {
          hudClass = ppu_hudClassMath | (ppu->subtractColor ? 0x10 : 0) | (ppu->halfColor ? 0x20 : 0);
          skip = 4;
          hudR = ppu->fixedColorR; hudG = ppu->fixedColorG; hudB = ppu->fixedColorB;
        } else if(ppu->hudWindowMath && info.mathByWindow && ppu->hudDropWideMath) {
          skip = 4;
        }
        if(skip) {
          uint8_t hskip = (uint8_t)(skip | (sepBottom ? 8 : 0));
          ppu_composeCachedPixel(ppu, actMode, x, xi, hskip, bgPri0, bgPri1, winMask, &r, &g, &b, &info);
          if(skip != 4 && ppu->hudWindowMath && info.mathByWindow &&
             (!ppu->hudWideMath || ppu->hudDropWideMath)) {
            if(!ppu->hudWideMath) hudClass |= 0x40;
            ppu_composeCachedPixel(ppu, actMode, x, xi, (uint8_t)(hskip | 4), bgPri0, bgPri1, winMask, &r, &g, &b, &info);
          }
        }
      }
      uint8_t br = lut[b], gr = lut[g], rr = lut[r];
      uint64_t val64 = ppu_packPix64(fmt, br, gr, rr, br, gr, rr);
      memcpy(&outPixRow[xi * 8], &val64, 8);
      if(sepRow) {
        uint8_t* o = &sepRow[xi * 4];
        o[0] = lut[sepR]; o[1] = lut[sepG]; o[2] = lut[sepB]; o[3] = (uint8_t)sepBottom;
        sepIdxRow[xi] = (uint8_t)sepIndex;
      }
      if(hudRow) {
        uint8_t* h = &hudRow[xi * 4];
        h[0] = lut[hudR]; h[1] = lut[hudG]; h[2] = lut[hudB]; h[3] = (uint8_t)hudClass;
      }
    }
  }

  if(ppu->wideExt > 0 && !ppu->wideFrame) {
    int stride = cols * 8;
    uint8_t* wrow = &ppu->widePixelBuffer[row * stride];
    memset(wrow, 0, (size_t)ppu->wideExt * 8);
    memset(wrow + (256 + ppu->wideExt) * 8, 0, (size_t)ppu->wideExt * 8);
  }
}

static void ppu_runFastM7HintLine(Ppu* ppu, int line, bool hasSprites) {
  int row = (line - 1) + (ppu->evenFrame ? 0 : 239);
  int cols = 256 + 2 * ppu->wideExt;
  int ext = ppu->wideFrame ? ppu->wideExt : 0;
  // lines >= top->line0 + 2 are never drawn from snes_tex when gpuFloorHint is true
  if(ppu->wideExt == 0) {
    memset(&ppu->pixelBuffer[row * 2048], 0, 2048);
  } else {
    memset(&ppu->widePixelBuffer[row * cols * 8], 0, (size_t)cols * 8);
  }
  if(ppu->objSepEnabled) {
    memset(&ppu->objSepBuffer[row * cols * 4], 0, (size_t)cols * 4);
    memset(&ppu->objSepIndex[row * cols], 0, (size_t)cols);
  }
  if(ppu->hudEnabled) {
    memset(&ppu->hudBuffer[row * cols * 4], 0, (size_t)cols * 4);
  }
  bool inHudLines = ppu->hudEnabled && line >= ppu->hudMinLine && line <= ppu->hudMaxLine;
  bool doWinMath = inHudLines && ppu->hudWindowMath && !ppu->hudWideMath &&
                   ppu->mathEnabled[0] && (ppu->preventMathMode == 1 || ppu->preventMathMode == 2);
  if(!hasSprites && !doWinMath) {
    return;
  }

  const uint8_t* lut = s_bright_lut[ppu->brightness & 15];
  uint8_t mathCls = (uint8_t)(ppu_hudClassMath | (ppu->subtractColor ? 0x10 : 0) | (ppu->halfColor ? 0x20 : 0));
  uint8_t* sepRow = &ppu->objSepBuffer[row * cols * 4];
  uint8_t* sepIdxRow = &ppu->objSepIndex[row * cols];
  uint8_t* hudRow = &ppu->hudBuffer[row * cols * 4];
  bool sprOn = ppu->layer[4].mainScreenEnabled;
  bool sprWin = ppu->layer[4].mainScreenWindowed;
  bool bg0VsBackdropDiffMath = (ppu->mathEnabled[0] != ppu->mathEnabled[5]);
  int len = 256 + 2 * ext;
  uint8_t winMask5[384], winMask4[384];
  if(doWinMath) ppu_buildWindowMask(ppu, 5, -ext, len, winMask5);
  if(hasSprites && sprWin) ppu_buildWindowMask(ppu, 4, -ext, len, winMask4);

  for(int xi = 0; xi < len; xi++) {
    int x = xi - ext;
    uint8_t spix = hasSprites ? ppu->objWidePixel[x + PPU_WIDE_MAX] : 0;
    bool sprActive = spix != 0 && sprOn && (!sprWin || !winMask4[xi]);
    if(!sprActive) {
      if(doWinMath) {
        bool cws = winMask5[xi] != 0;
        if(!(ppu->preventMathMode == 2 ? cws : !cws)) {
          if(bg0VsBackdropDiffMath) {
            ppu_handlePixel(ppu, x, line);
            continue;
          }
          uint8_t* h = &hudRow[(x + ppu->wideExt) * 4];
          h[0] = lut[ppu->fixedColorR];
          h[1] = lut[ppu->fixedColorG];
          h[2] = lut[ppu->fixedColorB];
          h[3] = mathCls;
        }
      }
      continue;
    }
    if(ppu->objWidePriority[x + PPU_WIDE_MAX] == 0 || (spix >= 0xc0 && ppu->mathEnabled[4])) {
      ppu_handlePixel(ppu, x, line);
      continue;
    }
    bool isHud = inHudLines && ppu_objIsHud(ppu, x);
    bool isSep = !isHud && ppu->objSepEnabled && ppu_objIsSep(ppu, x) &&
                 ((line >= ppu->objSepMinLine && line <= ppu->objSepMaxLine) ||
                  (line <= ppu->objSepFrontMaxLine && ppu_objIsFront(ppu, x)));
    uint16_t color = ppu->cgram[spix];
    int sr = color & 0x1f;
    int sg = (color >> 5) & 0x1f;
    int sb = (color >> 10) & 0x1f;
    if(isHud) {
      uint8_t* h = &hudRow[(x + ppu->wideExt) * 4];
      h[0] = lut[sr];
      h[1] = lut[sg];
      h[2] = lut[sb];
      uint8_t cls = ppu_hudClassObj;
      if(doWinMath) {
        bool cws = winMask5[xi] != 0;
        if(!(ppu->preventMathMode == 2 ? cws : !cws)) cls |= 0x40;
      }
      h[3] = cls;
    } else if(isSep) {
      uint8_t n = ppu->objWideIndex[x + PPU_WIDE_MAX];
      uint8_t* o = &sepRow[(x + ppu->wideExt) * 4];
      o[0] = lut[sr];
      o[1] = lut[sg];
      o[2] = lut[sb];
      o[3] = (uint8_t)(ppu_objIsFront(ppu, x) ? 255 : ppu_objBottomLine(ppu, n));
      sepIdxRow[x + ppu->wideExt] = n + 1;
      if(doWinMath) {
        bool cws = winMask5[xi] != 0;
        if(!(ppu->preventMathMode == 2 ? cws : !cws)) {
          if(bg0VsBackdropDiffMath) {
            ppu_handlePixel(ppu, x, line);
            continue;
          }
          uint8_t* h = &hudRow[(x + ppu->wideExt) * 4];
          h[0] = lut[ppu->fixedColorR];
          h[1] = lut[ppu->fixedColorG];
          h[2] = lut[ppu->fixedColorB];
          h[3] = mathCls;
        }
      }
    } else {
      if(doWinMath) {
        bool cws = winMask5[xi] != 0;
        if(!(ppu->preventMathMode == 2 ? cws : !cws)) {
          if(bg0VsBackdropDiffMath) {
            ppu_handlePixel(ppu, x, line);
            continue;
          }
          uint8_t* h = &hudRow[(x + ppu->wideExt) * 4];
          h[0] = lut[ppu->fixedColorR];
          h[1] = lut[ppu->fixedColorG];
          h[2] = lut[ppu->fixedColorB];
          h[3] = mathCls;
        }
      }
    }
  }
}

static bool ppu_hasFrontSpriteOnLine(const Ppu* ppu, int line) {
  if(ppu->objSepFrontPal == 0) {
    bool any = false;
    for(int i = 0; i < 16; i++) if(ppu->objSepFront[i]) { any = true; break; }
    if(!any) return false;
  }
  for(int n = 0; n < 128; n++) {
    int index = n * 2;
    int pal = (ppu->oam[index + 1] >> 9) & 7;
    if(!((ppu->objSepFront[n >> 3] >> (n & 7)) & 1) && !((ppu->objSepFrontPal >> pal) & 1)) continue;
    uint8_t y = ppu->oam[index] >> 8;
    uint8_t row = (uint8_t)(line - y);
    int spriteSize = spriteSizes[ppu->objSize][(ppu->highOam[index >> 3] >> ((index & 7) + 1)) & 1];
    int spriteHeight = ppu->objInterlace ? spriteSize / 2 : spriteSize;
    if(row < spriteHeight) return true;
  }
  return false;
}

void ppu_runLine(Ppu* ppu, int line) {
  bool prof = __builtin_expect(g_snesProfActive, 0);
  uint64_t t0;
  // called for lines 1-224/239
  if(ppu->aboveLines > 0 && line == ppu->aboveFromLine && !ppu->forcedBlank && ppu->mode != 7) {
    t0 = prof ? snes_prof_now_ns() : 0;
    ppu_renderAbove(ppu, line);
    if(prof) g_snesProfPpuBgNs += snes_prof_now_ns() - t0;
  }
  ppu->m7OverrideLine = ppu->m7Override != NULL && line <= ppu->m7OverrideMaxLine;
  ppu->anchorLine = ppu->anchorEnabled && line >= ppu->anchorMinLine && line <= ppu->anchorMaxLine;
  ppu->bgAnchorLine = ppu->anchorLine && line >= ppu->bgAnchorMinLine;

  // In 1P fullscreen Mode 7 with GPU floor, bottom-half P2 lines (> l1 && > hudMaxLine)
  // are never drawn from snes_tex/hud; only track Mode 7 m7lines & optional front sprites.
  if(ppu == s_gpuHintPpu && s_gpuFloorHint && line > s_gpuM7Line1 && line > ppu->hudMaxLine) {
    t0 = prof ? snes_prof_now_ns() : 0;
    PpuM7Line* m7 = &ppu->m7lines[(line - 1) % 240];
    m7->valid = false;
    if(ppu->mode == 7) {
      ppu_calculateMode7Starts(ppu, line);
      if(!ppu->forcedBlank) {
        ppu->wideSawMode7 = true;
        m7->valid = true;
        m7->xFlip = ppu->m7xFlip;
        m7->startX = ppu->m7startX;
        m7->startY = ppu->m7startY;
        m7->a = ppu->m7matrix[0];
        m7->c = ppu->m7matrix[2];
        m7->brightness = ppu->brightness;
      }
    }
    int row = (line - 1) + (ppu->evenFrame ? 0 : 239);
    int cols = 256 + 2 * ppu->wideExt;
    if(ppu->objSepEnabled) {
      memset(&ppu->objSepBuffer[row * cols * 4], 0, (size_t)cols * 4);
      memset(&ppu->objSepIndex[row * cols], 0, (size_t)cols);
      if(!ppu->forcedBlank && line <= ppu->objSepFrontMaxLine && ppu->layer[4].mainScreenEnabled &&
         ppu_hasFrontSpriteOnLine(ppu, line - 1)) {
        memset(ppu->objPixelBuffer, 0, sizeof(ppu->objPixelBuffer));
        memset(ppu->objWidePixel, 0, sizeof(ppu->objWidePixel));
        int minX = 0, maxX = -1;
        if(ppu_evaluateSprites(ppu, line - 1, &minX, &maxX)) {
          const uint8_t* lut = s_bright_lut[ppu->brightness & 15];
          uint8_t* sepRow = &ppu->objSepBuffer[row * cols * 4];
          uint8_t* sepIdxRow = &ppu->objSepIndex[row * cols];
          int ext = ppu->wideFrame ? ppu->wideExt : 0;
          if(minX < -ext) minX = -ext;
          if(maxX >= 256 + ext) maxX = 256 + ext - 1;
          for(int x = minX; x <= maxX; x++) {
            uint8_t spix = ppu->objWidePixel[x + PPU_WIDE_MAX];
            if(!spix) continue;
            if(ppu->layer[4].mainScreenWindowed && ppu_getWindowState(ppu, 4, x)) continue;
            if(!ppu_objIsSep(ppu, x) || !ppu_objIsFront(ppu, x)) continue;
            uint16_t color = ppu->cgram[spix];
            uint8_t* o = &sepRow[(x + ppu->wideExt) * 4];
            o[0] = lut[color & 0x1f]; o[1] = lut[(color >> 5) & 0x1f]; o[2] = lut[(color >> 10) & 0x1f];
            o[3] = 255;
            sepIdxRow[x + ppu->wideExt] = ppu->objWideIndex[x + PPU_WIDE_MAX] + 1;
          }
        }
      }
    }
    if(prof) g_snesProfPpuM7Ns += snes_prof_now_ns() - t0;
    return;
  }

  // evaluate sprites
  t0 = prof ? snes_prof_now_ns() : 0;
  memset(ppu->objPixelBuffer, 0, sizeof(ppu->objPixelBuffer));
  memset(ppu->objWidePixel, 0, sizeof(ppu->objWidePixel));
  bool hasSprites = false;
  int sprMinX = 0, sprMaxX = -1;
  if(!ppu->forcedBlank) hasSprites = ppu_evaluateSprites(ppu, line - 1, &sprMinX, &sprMaxX);
  if(prof) g_snesProfPpuObjNs += snes_prof_now_ns() - t0;

  // actual line
  t0 = prof ? snes_prof_now_ns() : 0;
  PpuM7Line* m7 = &ppu->m7lines[(line - 1) % 240];
  m7->valid = false;
  if(ppu->mode == 7) {
    ppu_calculateMode7Starts(ppu, line);
    if(!ppu->forcedBlank) {
      ppu->wideSawMode7 = true;
      m7->valid = true;
      m7->xFlip = ppu->m7xFlip;
      m7->startX = ppu->m7startX;
      m7->startY = ppu->m7startY;
      m7->a = ppu->m7matrix[0];
      m7->c = ppu->m7matrix[2];
      m7->brightness = ppu->brightness;
    }
  }
  // window-shaped colour math covering most of the line is a screen effect
  // (e.g. dimming everything but a cut-out), not a HUD element
  ppu->hudWideMath = false;
  if(ppu->hudEnabled && ppu->hudWindowMath && (ppu->preventMathMode == 1 || ppu->preventMathMode == 2)) {
    int n = 0;
    for(int x = 0; x < 256; x++) {
      bool ws = ppu_getWindowState(ppu, 5, x);
      n += ppu->preventMathMode == 1 ? ws : !ws;
    }
    ppu->hudWideMath = n > 160;
  }

  if(ppu == s_gpuHintPpu && s_gpuFloorHint && line >= s_gpuM7Line0 + 2 &&
     ppu->mode == 7 && !ppu->forcedBlank &&
     !ppu->m7xFlip && !ppu->m7extBg && !ppu->pseudoHires && ppu->clipMode == 0 &&
     !ppu->directColor && !ppu->addSubscreen && ppu->layer[0].mainScreenEnabled &&
     !ppu->layer[0].mainScreenWindowed &&
     (!ppu->mathEnabled[0] || ppu->preventMathMode == 3 ||
      (ppu->hudEnabled && ppu->hudWindowMath && (!ppu->hudWideMath || ppu->hudDropWideMath) &&
       (ppu->preventMathMode == 1 || ppu->preventMathMode == 2)))) {
    ppu_runFastM7HintLine(ppu, line, hasSprites);
    if(prof) g_snesProfPpuM7Ns += snes_prof_now_ns() - t0;
    return;
  }

  if(!ppu->forcedBlank && (ppu->mode == 0 || ppu->mode == 1 || ppu->mode == 3) && !ppu->pseudoHires &&
     !(ppu->directColor && ppu->mode == 3 && (ppu->layer[0].mainScreenEnabled || ppu->layer[0].subScreenEnabled))) {
    bool mosaicActive = false;
    if(ppu->mosaicSize > 1) {
      for(int l = 0; l < 4; l++) {
        if((ppu->layer[l].mainScreenEnabled || ppu->layer[l].subScreenEnabled) && ppu->bgLayer[l].mosaicEnabled) {
          mosaicActive = true;
          break;
        }
      }
    }
    if(!mosaicActive) {
      ppu_runFastBgLine(ppu, line, hasSprites, sprMinX, sprMaxX);
      if(prof) g_snesProfPpuBgNs += snes_prof_now_ns() - t0;
      return;
    }
  }

  int ext = ppu->wideFrame ? ppu->wideExt : 0;
  for(int x = -ext; x < 256 + ext; x++) {
    ppu_handlePixel(ppu, x, line);
  }
  if(ppu->wideExt > 0 && !ppu->wideFrame) {
    // widescreen on but this frame isn't widened: black extension columns
    int stride = (256 + 2 * ppu->wideExt) * 8;
    uint8_t* row = &ppu->widePixelBuffer[((line - 1) + (ppu->evenFrame ? 0 : 239)) * stride];
    memset(row, 0, ppu->wideExt * 8);
    memset(row + (256 + ppu->wideExt) * 8, 0, ppu->wideExt * 8);
  }
  if(prof) {
    uint64_t dt = snes_prof_now_ns() - t0;
    if(ppu->mode == 7) g_snesProfPpuM7Ns += dt;
    else g_snesProfPpuBgNs += dt;
  }
}

void ppu_setAbove(Ppu* ppu, int lines, int fromLine) {
  if(lines < 0) lines = 0;
  if(lines > PPU_ABOVE_MAX) lines = PPU_ABOVE_MAX;
  ppu->aboveLines = lines;
  ppu->aboveFromLine = fromLine;
}

int ppu_putAbove(Ppu* ppu, uint8_t* out) {
  if(ppu->aboveRendered <= 0) return 0;
  int stride = (256 + 2 * ppu->wideExt) * 8;
#ifdef __SWITCH__
  if(s_aboveThreadInit && ppu == s_aboveOwner && s_aboveWorkPpu) {
    ppu_waitAboveSync(ppu);
    memcpy(out, s_aboveWorkPpu->aboveBuffer, (size_t)stride * s_aboveWorkPpu->aboveRendered);
    return s_aboveWorkPpu->aboveRendered;
  }
#endif
  memcpy(out, ppu->aboveBuffer, (size_t)stride * ppu->aboveRendered);
  return ppu->aboveRendered;
}

static bool ppu_bgLayerExtends(Ppu* ppu, int layer) {
  if(ppu->mode != 0 && ppu->mode != 1 && ppu->mode != 3) return false;
  if(bitDepthsPerMode[ppu->mode][layer] > 4 && ppu->mode != 3) return false;   // layer absent in this mode
  if(ppu->mode == 3 && layer > 1) return false;
  return true;
}

// Fast check whether any OAM sprite can appear on virtual lines [vMin .. vMax] with evalAbove semantics.
static bool ppu_hasAnyAboveSprite(const Ppu* ppu, int vMin, int vMax) {
  for(int n = 0; n < 128; n++) {
    int index = n * 2;
    uint8_t y = ppu->oam[index] >> 8;
    int spriteSize = spriteSizes[ppu->objSize][(ppu->highOam[index >> 3] >> ((index & 7) + 1)) & 1];
    int spriteHeight = ppu->objInterlace ? spriteSize / 2 : spriteSize;
    bool frontAbove = y >= 160 && y != 224 && y != 240 &&
                      ((ppu->objSepFront[n >> 3] >> (n & 7)) & 1);
    for(int l = vMin; l <= vMax; l++) {
      uint8_t row = (uint8_t)(l - y);
      if(row < spriteHeight && (l >= 0 || y + spriteHeight > 256 || frontAbove)) {
        return true;
      }
    }
  }
  return false;
}

// Render ppu->aboveLines virtual lines above `fromLine` with the current
// registers, bottom-up. A BG layer is extended only while it continues the
// picture: once a row is fully transparent (its top edge) or uses colours the
// real top lines don't (other tilemap content), it and everything above are
// left out. Sprites are only those that wrap past line 255.
static void ppu_renderAbove_sync(Ppu* ppu, int fromLine) {
  bool rangeOver = ppu->rangeOver, timeOver = ppu->timeOver;
  uint8_t objPix[256], objPri[256];
  memcpy(objPix, ppu->objPixelBuffer, 256);
  memcpy(objPri, ppu->objPriorityBuffer, 256);
  int n = ppu->aboveLines;
  int ext = ppu->wideFrame ? ppu->wideExt : 0;
  int len = 256 + 2 * ext;
  int stride = (256 + 2 * ppu->wideExt) * 8;
  uint8_t stopped = 0;
  uint8_t used[4][256];

  bool canFast = !(ppu->directColor && ppu->mode == 3) && !ppu->pseudoHires;
  if(canFast && ppu->mosaicSize > 1) {
    for(int l = 0; l < 4; l++) {
      if((ppu->layer[l].mainScreenEnabled || ppu->layer[l].subScreenEnabled) && ppu->bgLayer[l].mosaicEnabled) {
        canFast = false;
        break;
      }
    }
  }

  for(int l = 0; l < 4; l++) {
    if(!ppu_bgLayerExtends(ppu, l) ||
       (!ppu->layer[l].mainScreenEnabled && !ppu->layer[l].subScreenEnabled) ||
       ((ppu->hudBgMask >> l) & 1)) {
      stopped |= 1 << l;
    } else {
      memset(used[l], 0, 256);
      uint8_t tmp0[384], tmp1[384];
      for(int y = fromLine; y <= fromLine + 15; y++) {
        ppu_decodeBgRow(ppu, l, y, ext, false, tmp0, tmp1);
        for(int xi = 0; xi < len; xi += 2) {
          used[l][tmp0[xi]] = 1;
          used[l][tmp1[xi]] = 1;
        }
      }
      used[l][0] = 0;
    }
  }

  bool anyAboveSpr = ppu->layer[4].mainScreenEnabled &&
                     ppu_hasAnyAboveSprite(ppu, fromLine - n - 1, fromLine - 2);
  if(!anyAboveSpr) {
    memset(ppu->objPixelBuffer, 0, sizeof(ppu->objPixelBuffer));
    memset(ppu->objWidePixel, 0, sizeof(ppu->objWidePixel));
  }

  int actMode = (ppu->mode == 1 && ppu->bg3priority) ? 8 : ppu->mode;
  bool aboveWinMain = false;
  uint8_t winMask[6][384];
  if(canFast) {
    for(int l = 0; l < 5; l++) {
      if(ppu->layer[l].mainScreenEnabled && ppu->layer[l].mainScreenWindowed) aboveWinMain = true;
      if((ppu->layer[l].mainScreenEnabled && ppu->layer[l].mainScreenWindowed) ||
         (ppu->addSubscreen && ppu->layer[l].subScreenEnabled && ppu->layer[l].subScreenWindowed)) {
        ppu_buildWindowMask(ppu, l, -ext, len, winMask[l]);
      }
    }
    if(ppu->clipMode == 1 || ppu->clipMode == 2 || ppu->preventMathMode == 1 || ppu->preventMathMode == 2) {
      ppu_buildWindowMask(ppu, 5, -ext, len, winMask[5]);
    } else {
      memset(winMask[5], 0, (size_t)len);
    }
  }

  bool aboveMathActive = (ppu->preventMathMode == 0) &&
                         (ppu->mathEnabled[0] || ppu->mathEnabled[1] || ppu->mathEnabled[2] ||
                          ppu->mathEnabled[3] || ppu->mathEnabled[4] || ppu->mathEnabled[5]);
  uint8_t bgPri0[4][384], bgPri1[4][384];
  const uint8_t* lut = s_bright_lut[ppu->brightness & 15];
  const uint64_t* pal64 = ppu_getPal64(ppu, &s_abovePalCache);
  int fmt = ppu->pixelOutputFormat;
  int outXOff = ppu->wideExt - ext;

  for(int i = n - 1; i >= 0; i--) {
    int v = fromLine - n + i;        // virtual line (may be <= 0)
    uint8_t priMask[4] = {0, 0, 0, 0};
    for(int l = 0; l < 4; l++) {
      if(stopped & (1 << l)) continue;
      priMask[l] = ppu_decodeBgRow(ppu, l, v, ext, false, bgPri0[l], bgPri1[l]);
      int opaque = 0, foreign = 0;
      const uint8_t* u = used[l];
      const uint8_t* p0 = bgPri0[l];
      const uint8_t* p1 = bgPri1[l];
      for(int xi = 0; xi < len; xi++) {
        uint8_t p = p0[xi];
        if(!p) p = p1[xi];
        opaque += (p != 0);
        foreign += (p != 0 && !u[p]);
      }
      if(!(opaque > 0 && foreign * 50 <= len)) {
        stopped |= 1 << l;
      }
    }

    bool lineSpr = false;
    if(anyAboveSpr) {
      memset(ppu->objPixelBuffer, 0, sizeof(ppu->objPixelBuffer));
      memset(ppu->objWidePixel, 0, sizeof(ppu->objWidePixel));
      ppu->evalAbove = true;
      lineSpr = ppu_evaluateSprites(ppu, v - 1, NULL, NULL);
      ppu->evalAbove = false;
    }

    uint8_t* row = &ppu->aboveBuffer[i * stride];
    if(ext < ppu->wideExt) memset(row, 0, (size_t)stride);
    ppu->aboveBgSkip = stopped;

    if(canFast) {
      uint8_t* outRow8 = row + outXOff * 8;
      if((stopped & 0x0f) == 0x0f && !lineSpr && ppu->clipMode == 0 && !aboveMathActive) {
        uint64_t val64 = pal64[0];
        for(int xi = 0; xi < len; xi++) memcpy(&outRow8[xi * 8], &val64, 8);
      } else if(!lineSpr && !aboveWinMain && ppu->clipMode == 0 && !aboveMathActive) {
        const uint8_t* slotPtr[12];
        int nSlots = 0;
        for(int s = 0; s < layerCountPerMode[actMode]; s++) {
          int cl = layersPerMode[actMode][s];
          if(cl < 4 && !(stopped & (1 << cl)) && ppu->layer[cl].mainScreenEnabled) {
            uint8_t bit = prioritysPerMode[actMode][s] ? 2 : 1;
            if(priMask[cl] & bit) slotPtr[nSlots++] = (bit == 2) ? bgPri1[cl] : bgPri0[cl];
          }
        }
        for(int xi = 0; xi < len; xi++) {
          uint8_t pix = 0;
          for(int s = 0; s < nSlots; s++) {
            uint8_t p = slotPtr[s][xi];
            if(p) { pix = p; break; }
          }
          memcpy(&outRow8[xi * 8], &pal64[pix], 8);
        }
      } else {
        for(int xi = 0; xi < len; xi++) {
          int x = xi - ext;
          int r = 0, g = 0, b = 0;
          PpuPixInfo info;
          ppu_composeCachedPixel(ppu, actMode, x, xi, 1 | 2 | 4, bgPri0, bgPri1, winMask, &r, &g, &b, &info);
          uint8_t rr = lut[r], gr = lut[g], br = lut[b];
          uint64_t val64 = ppu_packPix64(fmt, br, gr, rr, br, gr, rr);
          memcpy(&outRow8[xi * 8], &val64, 8);
        }
      }
    } else {
      for(int x = -ext; x < 256 + ext; x++) {
        int r, g, b, r2, g2, b2;
        PpuPixInfo info;
        ppu->hudSkip = 1 | 2 | 4;      // HUD sprites / BG and window math left out
        ppu_composePixel(ppu, x, v, &r, &g, &b, &r2, &g2, &b2, &info);
        ppu->hudSkip = 0;
        uint8_t* raw = &row[(x + ppu->wideExt) * 8];
        if(ppu->pixelOutputFormat == 1) {
          raw[0] = 255;
          raw[4] = 255;
        }
        uint8_t* dst = raw + ppu->pixelOutputFormat;
        dst[0] = lut[b2];
        dst[1] = lut[g2];
        dst[2] = lut[r2];
        dst[4] = lut[b];
        dst[5] = lut[g];
        dst[6] = lut[r];
      }
    }
    ppu->aboveBgSkip = 0;
  }
  ppu->aboveRendered = n;
  ppu->rangeOver = rangeOver;
  ppu->timeOver = timeOver;
  memcpy(ppu->objPixelBuffer, objPix, 256);
  memcpy(ppu->objPriorityBuffer, objPri, 256);
}

static void ppu_renderAbove(Ppu* ppu, int fromLine) {
#ifdef __SWITCH__
  if(ppu_startAboveAsync(ppu, fromLine)) return;
#endif
  ppu_renderAbove_sync(ppu, fromLine);
}

void ppu_setHud(Ppu* ppu, bool enabled, int minLine, int maxLine, const uint8_t objMask[16],
                uint8_t bgMask, bool windowMath) {
  ppu->hudEnabled = enabled;
  ppu->hudMinLine = minLine;
  ppu->hudMaxLine = maxLine;
  if(objMask) memcpy(ppu->hudObjMask, objMask, 16);
  ppu->hudBgMask = bgMask;
  ppu->hudWindowMath = windowMath;
}

int ppu_putHud(Ppu* ppu, uint8_t* out) {
  int stride = (256 + 2 * ppu->wideExt) * 4;
  int rows = ppu->frameOverscan ? 239 : 224;
  for(int y = 0; y < rows; y++) {
    memcpy(out + y * stride, &ppu->hudBuffer[(y + (ppu->evenFrame ? 0 : 239)) * stride], stride);
  }
  return rows;
}

void ppu_setM7Override(Ppu* ppu, const uint16_t* cells, int maxLine) {
  ppu->m7Override = cells;
  ppu->m7OverrideMaxLine = maxLine;
}

void ppu_setObjSep(Ppu* ppu, bool enabled, int minLine, int maxLine, const uint8_t exclude[16]) {
  ppu->objSepEnabled = enabled;
  ppu->objSepMinLine = minLine;
  ppu->objSepMaxLine = maxLine;
  if(exclude) memcpy(ppu->objSepExclude, exclude, 16);
}

void ppu_setObjHide(Ppu* ppu, const uint8_t hide[16]) {
  if(hide) memcpy(ppu->objHide, hide, 16);
  else memset(ppu->objHide, 0, 16);
}

void ppu_setObjSepFrontPalettes(Ppu* ppu, uint8_t mask) {
  ppu->objSepFrontPal = mask;
}

void ppu_setObjSepFrontMaxLine(Ppu* ppu, int maxLine) {
  ppu->objSepFrontMaxLine = maxLine;
}

void ppu_setObjSepFront(Ppu* ppu, const uint8_t front[16]) {
  if(front) memcpy(ppu->objSepFront, front, 16);
  else memset(ppu->objSepFront, 0, 16);
}

void ppu_setAnchors(Ppu* ppu, bool enabled, int minLine, int maxLine, const int8_t objAnchor[128],
                    const int8_t bgAnchor[4], int bgMinLine, int colorWindowAnchor) {
  ppu->anchorEnabled = enabled;
  ppu->bgAnchorMinLine = bgMinLine;
  ppu->anchorMinLine = minLine;
  ppu->anchorMaxLine = maxLine;
  if(objAnchor) memcpy(ppu->objAnchor, objAnchor, 128);
  if(bgAnchor) memcpy(ppu->bgAnchor, bgAnchor, 4);
  ppu->colorWindowAnchor = colorWindowAnchor;
}

int ppu_putObjSep(Ppu* ppu, uint8_t* out) {
  int stride = (256 + 2 * ppu->wideExt) * 4;
  int rows = ppu->frameOverscan ? 239 : 224;
  for(int y = 0; y < rows; y++) {
    memcpy(out + y * stride, &ppu->objSepBuffer[(y + (ppu->evenFrame ? 0 : 239)) * stride], stride);
  }
  return rows;
}

int ppu_putObjSepIndex(Ppu* ppu, uint8_t* out) {
  int stride = 256 + 2 * ppu->wideExt;
  int rows = ppu->frameOverscan ? 239 : 224;
  for(int y = 0; y < rows; y++) {
    memcpy(out + y * stride, &ppu->objSepIndex[(y + (ppu->evenFrame ? 0 : 239)) * stride], stride);
  }
  return rows;
}

const PpuM7Line* ppu_getM7Lines(Ppu* ppu) {
  return ppu->m7lines;
}

void ppu_setWidescreen(Ppu* ppu, int ext, int mode) {
  ppu_waitAboveSync(ppu);
  if(ext < 0) ext = 0;
  if(ext > PPU_WIDE_MAX) ext = PPU_WIDE_MAX;
  if(ext != ppu->wideExt) {
    memset(ppu->widePixelBuffer, 0, sizeof(ppu->widePixelBuffer));
    ppu->wideFrame = false;
  }
  ppu->wideExt = ext;
  ppu->wideMode = mode;
}

int ppu_putPixelsWide(Ppu* ppu, uint8_t* pixels) {
  int stride = (256 + 2 * ppu->wideExt) * 8;
  int rows = ppu->frameOverscan ? 239 : 224;
  for(int y = 0; y < rows; y++) {
    int src = y + (ppu->evenFrame ? 0 : 239);
    memcpy(pixels + y * stride, &ppu->widePixelBuffer[src * stride], stride);
  }
  return rows;
}

void ppu_setPixelOutputFormat(Ppu* ppu, int pixelOutputFormat) {
  ppu->pixelOutputFormat = pixelOutputFormat;
}

static inline bool ppu_objIsHud(const Ppu* ppu, int x) {
  uint8_t i = ppu->objWideIndex[x + PPU_WIDE_MAX];
  return (ppu->hudObjMask[i >> 3] >> (i & 7)) & 1;
}

// sprite pixel at x goes to the separated sprite layer
static inline bool ppu_objIsSep(const Ppu* ppu, int x) {
  uint8_t i = ppu->objWideIndex[x + PPU_WIDE_MAX];
  if(ppu->hudEnabled && ((ppu->hudObjMask[i >> 3] >> (i & 7)) & 1)) return false;
  return !((ppu->objSepExclude[i >> 3] >> (i & 7)) & 1);
}

// screen-space sprite pixel (drawn in front of all 3D)
static inline bool ppu_objIsFront(const Ppu* ppu, int x) {
  uint8_t n = ppu->objWideIndex[x + PPU_WIDE_MAX];
  int pal = (ppu->objWidePixel[x + PPU_WIDE_MAX] >> 4) & 7;
  return ((ppu->objSepFront[n >> 3] >> (n & 7)) & 1) || ((ppu->objSepFrontPal >> pal) & 1);
}

// bottom screen line (1-based) of OAM entry n, wrapped into 1..255
static inline int ppu_objBottomLine(const Ppu* ppu, int n) {
  int index = n * 2;
  int y = ppu->oam[index] >> 8;
  int size = spriteSizes[ppu->objSize][(ppu->highOam[index >> 3] >> ((index & 7) + 1)) & 1];
  int height = ppu->objInterlace ? size / 2 : size;
  int bottom = (y + height) & 0xff;
  if(bottom == 0) return 1;
  return bottom > 254 ? 254 : bottom;   // 255 marks "in front" sprites
}

static inline void ppu_composePixel(Ppu* ppu, int x, int y, int* pr, int* pg, int* pb,
                             int* pr2, int* pg2, int* pb2, PpuPixInfo* info) {
  int r = 0, r2 = 0;
  int g = 0, g2 = 0;
  int b = 0, b2 = 0;
  {
    int mainLayer = ppu_getPixel(ppu, x, y, false, &r, &g, &b);
    info->mainLayer = mainLayer;
    info->baseR = r; info->baseG = g; info->baseB = b;
    bool colorWindowState = ppu_getWindowState(ppu, 5, x);
    if(
      ppu->clipMode == 3 ||
      (ppu->clipMode == 2 && colorWindowState) ||
      (ppu->clipMode == 1 && !colorWindowState)
    ) {
      r = 0;
      g = 0;
      b = 0;
    }
    int secondLayer = 5; // backdrop
    bool mathEnabled = mainLayer < 6 && ppu->mathEnabled[mainLayer] && !(
      ppu->preventMathMode == 3 ||
      (ppu->preventMathMode == 2 && colorWindowState) ||
      (ppu->preventMathMode == 1 && !colorWindowState)
    );
    info->mathByWindow = mathEnabled && (ppu->preventMathMode == 1 || ppu->preventMathMode == 2);
    if(info->mathByWindow && (ppu->hudSkip & 4)) mathEnabled = false;
    if((mathEnabled && ppu->addSubscreen) || ppu->pseudoHires || ppu->mode == 5 || ppu->mode == 6) {
      secondLayer = ppu_getPixel(ppu, x, y, true, &r2, &g2, &b2);
    }
    // TODO: subscreen pixels can be clipped to black as well
    // TODO: math for subscreen pixels (add/sub sub to main)
    if(mathEnabled) {
      if(ppu->subtractColor) {
        r -= (ppu->addSubscreen && secondLayer != 5) ? r2 : ppu->fixedColorR;
        g -= (ppu->addSubscreen && secondLayer != 5) ? g2 : ppu->fixedColorG;
        b -= (ppu->addSubscreen && secondLayer != 5) ? b2 : ppu->fixedColorB;
      } else {
        r += (ppu->addSubscreen && secondLayer != 5) ? r2 : ppu->fixedColorR;
        g += (ppu->addSubscreen && secondLayer != 5) ? g2 : ppu->fixedColorG;
        b += (ppu->addSubscreen && secondLayer != 5) ? b2 : ppu->fixedColorB;
      }
      if(ppu->halfColor && (secondLayer != 5 || !ppu->addSubscreen)) {
        r >>= 1;
        g >>= 1;
        b >>= 1;
      }
      if(r > 31) r = 31;
      if(g > 31) g = 31;
      if(b > 31) b = 31;
      if(r < 0) r = 0;
      if(g < 0) g = 0;
      if(b < 0) b = 0;
    }
    if(!(ppu->pseudoHires || ppu->mode == 5 || ppu->mode == 6)) {
      r2 = r; g2 = g; b2 = b;
    }
  }
  *pr = r; *pg = g; *pb = b;
  *pr2 = r2; *pg2 = g2; *pb2 = b2;
}

static inline void ppu_handlePixel(Ppu* ppu, int x, int y) {
  int r = 0, r2 = 0;
  int g = 0, g2 = 0;
  int b = 0, b2 = 0;
  int hudR = 0, hudG = 0, hudB = 0, hudClass = 0;
  int sepR = 0, sepG = 0, sepB = 0, sepBottom = 0, sepIndex = 0;
  if(!ppu->forcedBlank) {
    PpuPixInfo info;
    ppu->hudSkip = 0;
    ppu_composePixel(ppu, x, y, &r, &g, &b, &r2, &g2, &b2, &info);
    if(ppu->objSepEnabled && (info.mainLayer == 4 || info.mainLayer == 6) && ppu_objIsSep(ppu, x) &&
       ((y >= ppu->objSepMinLine && y <= ppu->objSepMaxLine) ||
        (y <= ppu->objSepFrontMaxLine && ppu_objIsFront(ppu, x)))) {
      // a track sprite: to the sprite layer, the picture shows what is behind it
      sepR = info.baseR; sepG = info.baseG; sepB = info.baseB;
      {
        uint8_t n = ppu->objWideIndex[x + PPU_WIDE_MAX];
        sepBottom = ppu_objIsFront(ppu, x) ? 255 : ppu_objBottomLine(ppu, n);
        sepIndex = n + 1;
      }
      ppu->hudSkip = 8;
      ppu_composePixel(ppu, x, y, &r, &g, &b, &r2, &g2, &b2, &info);
      ppu->hudSkip = 0;
    }
    if(ppu->hudEnabled && y >= ppu->hudMinLine && y <= ppu->hudMaxLine) {
      int ml = info.mainLayer;
      int skip = 0;
      if((ml == 4 || ml == 6) && ppu_objIsHud(ppu, x)) {
        hudClass = ppu_hudClassObj; skip = 1;
        hudR = info.baseR; hudG = info.baseG; hudB = info.baseB;
      } else if(ml < 4 && ppu->mode != 7 && ((ppu->hudBgMask >> ml) & 1)) {
        hudClass = ppu_hudClassBg; skip = 2;
        hudR = info.baseR; hudG = info.baseG; hudB = info.baseB;
      } else if(ppu->hudWindowMath && info.mathByWindow && !ppu->hudWideMath) {
        hudClass = ppu_hudClassMath | (ppu->subtractColor ? 0x10 : 0) | (ppu->halfColor ? 0x20 : 0);
        skip = 4;
        hudR = ppu->fixedColorR; hudG = ppu->fixedColorG; hudB = ppu->fixedColorB;
      } else if(ppu->hudWindowMath && info.mathByWindow && ppu->hudDropWideMath) {
        skip = 4;   // screen-wide effect the layout can't carry: left out
      }
      if(skip) {   // the picture as it would look without the HUD element
        ppu->hudSkip = (uint8_t)(skip | (sepBottom ? 8 : 0));
        ppu_composePixel(ppu, x, y, &r, &g, &b, &r2, &g2, &b2, &info);
        if(skip != 4 && ppu->hudWindowMath && info.mathByWindow &&
           (!ppu->hudWideMath || ppu->hudDropWideMath)) {
          // window-math HUD (the position numeral) under a HUD sprite / BG:
          // leave it out of the picture too, flagged so it is still drawn;
          // a dropped screen-wide effect goes as well
          if(!ppu->hudWideMath) hudClass |= 0x40;
          ppu->hudSkip |= 4;
          ppu_composePixel(ppu, x, y, &r, &g, &b, &r2, &g2, &b2, &info);
        }
        ppu->hudSkip = 0;
      }
    }
  }
  int row = (y - 1) + (ppu->evenFrame ? 0 : 239);
  const uint8_t* lut = s_bright_lut[ppu->brightness & 15];
  uint8_t px[6] = {
    lut[b2],
    lut[g2],
    lut[r2],
    lut[b],
    lut[g],
    lut[r],
  };
  if(ppu->wideExt == 0) {
    if(x >= 0 && x < 256) {
      uint8_t* dst = &ppu->pixelBuffer[row * 2048 + x * 8 + ppu->pixelOutputFormat];
      dst[0] = px[0]; dst[1] = px[1]; dst[2] = px[2];
      dst[4] = px[3]; dst[5] = px[4]; dst[6] = px[5];
    }
  } else {
    int stride = (256 + 2 * ppu->wideExt) * 8;
    uint8_t* dst = &ppu->widePixelBuffer[row * stride + (x + ppu->wideExt) * 8 + ppu->pixelOutputFormat];
    dst[0] = px[0]; dst[1] = px[1]; dst[2] = px[2];
    dst[4] = px[3]; dst[5] = px[4]; dst[6] = px[5];
  }
  if(ppu->objSepEnabled) {
    int stride = (256 + 2 * ppu->wideExt) * 4;
    uint8_t* o = &ppu->objSepBuffer[row * stride + (x + ppu->wideExt) * 4];
    o[0] = lut[sepR];
    o[1] = lut[sepG];
    o[2] = lut[sepB];
    o[3] = (uint8_t)sepBottom;
    ppu->objSepIndex[row * (256 + 2 * ppu->wideExt) + x + ppu->wideExt] = (uint8_t)sepIndex;
  }
  if(ppu->hudEnabled) {
    int stride = (256 + 2 * ppu->wideExt) * 4;
    uint8_t* h = &ppu->hudBuffer[row * stride + (x + ppu->wideExt) * 4];
    h[0] = lut[hudR];
    h[1] = lut[hudG];
    h[2] = lut[hudB];
    h[3] = (uint8_t)hudClass;
  }
}

static inline int ppu_getPixel(Ppu* ppu, int x, int y, bool sub, int* r, int* g, int* b) {
  // figure out which color is on this location on main- or subscreen, sets it in r, g, b
  // returns which layer it is: 0-3 for bg layer, 4 or 6 for sprites (depending on palette), 5 for backdrop
  int actMode = ppu->mode == 1 && ppu->bg3priority ? 8 : ppu->mode;
  actMode = ppu->mode == 7 && ppu->m7extBg ? 9 : actMode;
  int layer = 5;
  int pixel = 0;
  for(int i = 0; i < layerCountPerMode[actMode]; i++) {
    int curLayer = layersPerMode[actMode][i];
    int curPriority = prioritysPerMode[actMode][i];
    bool layerActive = false;
    if(!sub) {
      layerActive = ppu->layer[curLayer].mainScreenEnabled && (
        !ppu->layer[curLayer].mainScreenWindowed || !ppu_getWindowState(ppu, curLayer, x)
      );
    } else {
      layerActive = ppu->layer[curLayer].subScreenEnabled && (
        !ppu->layer[curLayer].subScreenWindowed || !ppu_getWindowState(ppu, curLayer, x)
      );
    }
    if(layerActive && curLayer < 4 && (ppu->hudSkip & 2) && ppu->mode != 7 &&
       ((ppu->hudBgMask >> curLayer) & 1)) {
      layerActive = false;   // HUD BG layer left out of this compose pass
    }
    if(layerActive && curLayer < 4 && ppu->mode != 7 && ((ppu->hudBgMask >> curLayer) & 1)) {
      // a HUD BG layer only has content in the 256 hardware columns (where
      // the anchoring put them); its tilemap beyond them is unrelated
      int src = x - (ppu->wideFrame && ppu->bgAnchorLine ? ppu->bgAnchor[curLayer] * ppu->wideExt : 0);
      if(src < 0 || src > 255) layerActive = false;
    }
    if(layerActive && curLayer < 4 && ((ppu->aboveBgSkip >> curLayer) & 1)) {
      layerActive = false;   // virtual line above this layer's content
    }
    if(layerActive) {
      if(curLayer < 4) {
        // bg layer
        int lx = x;
        int ly = y;
        if(ppu->bgLayer[curLayer].mosaicEnabled && ppu->mosaicSize > 1) {
          lx -= ((lx % ppu->mosaicSize) + ppu->mosaicSize) % ppu->mosaicSize; // x < 0 in widescreen
          ly -= (ly - ppu->mosaicStartLine) % ppu->mosaicSize;
        }
        if(ppu->mode == 7) {
          pixel = ppu_getPixelForMode7(ppu, lx, curLayer, curPriority);
        } else {
          lx += ppu->bgLayer[curLayer].hScroll;
          if(ppu->wideFrame && ppu->bgAnchorLine) lx -= ppu->bgAnchor[curLayer] * ppu->wideExt;
          if(ppu->mode == 5 || ppu->mode == 6) {
            lx *= 2;
            lx += (sub || ppu->bgLayer[curLayer].mosaicEnabled) ? 0 : 1;
            if(ppu->interlace) {
              ly *= 2;
              ly += (ppu->evenFrame || ppu->bgLayer[curLayer].mosaicEnabled) ? 0 : 1;
            }
          }
          ly += ppu->bgLayer[curLayer].vScroll;
          if(ppu->mode == 2 || ppu->mode == 4 || ppu->mode == 6) {
            ppu_handleOPT(ppu, curLayer, &lx, &ly);
          }
          pixel = ppu_getPixelForBgLayer(
            ppu, lx & 0x3ff, ly & 0x3ff,
            curLayer, curPriority
          );
        }
      } else {
        // get a pixel from the sprite buffer
        pixel = 0;
        if(ppu->objWidePriority[x + PPU_WIDE_MAX] == curPriority) pixel = ppu->objWidePixel[x + PPU_WIDE_MAX];
        if(pixel && (ppu->hudSkip & 1) && ppu_objIsHud(ppu, x)) pixel = 0;
        if(pixel && (ppu->hudSkip & 8) && ppu_objIsSep(ppu, x)) pixel = 0;
      }
    }
    if(pixel > 0) {
      layer = curLayer;
      break;
    }
  }
  if(ppu->directColor && layer < 4 && bitDepthsPerMode[actMode][layer] == 8) {
    *r = ((pixel & 0x7) << 2) | ((pixel & 0x100) >> 7);
    *g = ((pixel & 0x38) >> 1) | ((pixel & 0x200) >> 8);
    *b = ((pixel & 0xc0) >> 3) | ((pixel & 0x400) >> 8);
  } else {
    uint16_t color = ppu->cgram[pixel & 0xff];
    *r = color & 0x1f;
    *g = (color >> 5) & 0x1f;
    *b = (color >> 10) & 0x1f;
  }
  if(layer == 4 && pixel < 0xc0) layer = 6; // sprites with palette color < 0xc0
  return layer;
}

static inline void ppu_handleOPT(Ppu* ppu, int layer, int* lx, int* ly) {
  int x = *lx;
  int y = *ly;
  int column = 0;
  if(ppu->mode == 6) {
    column = ((x - (x & 0xf)) - ((ppu->bgLayer[layer].hScroll * 2) & 0xfff0)) >> 4;
  } else {
    column = ((x - (x & 0x7)) - (ppu->bgLayer[layer].hScroll & 0xfff8)) >> 3;
  }
  if(column > 0) {
    // fetch offset values from layer 3 tilemap
    int valid = layer == 0 ? 0x2000 : 0x4000;
    uint16_t hOffset = ppu_getOffsetValue(ppu, column - 1, 0);
    uint16_t vOffset = 0;
    if(ppu->mode == 4) {
      if(hOffset & 0x8000) {
        vOffset = hOffset;
        hOffset = 0;
      }
    } else {
      vOffset = ppu_getOffsetValue(ppu, column - 1, 1);
    }
    if(ppu->mode == 6) {
      // TODO: not sure if correct
      if(hOffset & valid) *lx = (((hOffset & 0x3f8) + (column * 8)) * 2) | (x & 0xf);
    } else {
      if(hOffset & valid) *lx = ((hOffset & 0x3f8) + (column * 8)) | (x & 0x7);
    }
    // TODO: not sure if correct for interlace
    if(vOffset & valid) *ly = (vOffset & 0x3ff) + (y - ppu->bgLayer[layer].vScroll);
  }
}

static inline uint16_t ppu_getOffsetValue(Ppu* ppu, int col, int row) {
  int x = col * 8 + ppu->bgLayer[2].hScroll;
  int y = row * 8 + ppu->bgLayer[2].vScroll;
  int tileBits = ppu->bgLayer[2].bigTiles ? 4 : 3;
  int tileHighBit = ppu->bgLayer[2].bigTiles ? 0x200 : 0x100;
  uint16_t tilemapAdr = ppu->bgLayer[2].tilemapAdr + (((y >> tileBits) & 0x1f) << 5 | ((x >> tileBits) & 0x1f));
  if((x & tileHighBit) && ppu->bgLayer[2].tilemapWider) tilemapAdr += 0x400;
  if((y & tileHighBit) && ppu->bgLayer[2].tilemapHigher) tilemapAdr += ppu->bgLayer[2].tilemapWider ? 0x800 : 0x400;
  return ppu->vram[tilemapAdr & 0x7fff];
}

static inline int ppu_getPixelForBgLayer(Ppu* ppu, int x, int y, int layer, bool priority) {
  // figure out address of tilemap word and read it
  bool wideTiles = ppu->bgLayer[layer].bigTiles || ppu->mode == 5 || ppu->mode == 6;
  int tileBitsX = wideTiles ? 4 : 3;
  int tileHighBitX = wideTiles ? 0x200 : 0x100;
  int tileBitsY = ppu->bgLayer[layer].bigTiles ? 4 : 3;
  int tileHighBitY = ppu->bgLayer[layer].bigTiles ? 0x200 : 0x100;
  uint16_t tilemapAdr = ppu->bgLayer[layer].tilemapAdr + (((y >> tileBitsY) & 0x1f) << 5 | ((x >> tileBitsX) & 0x1f));
  if((x & tileHighBitX) && ppu->bgLayer[layer].tilemapWider) tilemapAdr += 0x400;
  if((y & tileHighBitY) && ppu->bgLayer[layer].tilemapHigher) tilemapAdr += ppu->bgLayer[layer].tilemapWider ? 0x800 : 0x400;
  uint16_t tile = ppu->vram[tilemapAdr & 0x7fff];
  // check priority, get palette
  if(((bool) (tile & 0x2000)) != priority) return 0; // wrong priority
  int paletteNum = (tile & 0x1c00) >> 10;
  // figure out position within tile
  int row = (tile & 0x8000) ? 7 - (y & 0x7) : (y & 0x7);
  int col = (tile & 0x4000) ? (x & 0x7) : 7 - (x & 0x7);
  int tileNum = tile & 0x3ff;
  if(wideTiles) {
    // if unflipped right half of tile, or flipped left half of tile
    if(((bool) (x & 8)) ^ ((bool) (tile & 0x4000))) tileNum += 1;
  }
  if(ppu->bgLayer[layer].bigTiles) {
    // if unflipped bottom half of tile, or flipped upper half of tile
    if(((bool) (y & 8)) ^ ((bool) (tile & 0x8000))) tileNum += 0x10;
  }
  // read tiledata, ajust palette for mode 0
  int bitDepth = bitDepthsPerMode[ppu->mode][layer];
  if(ppu->mode == 0) paletteNum += 8 * layer;
  // plane 1 (always)
  int paletteSize = 4;
  uint16_t plane1 = ppu->vram[(ppu->bgLayer[layer].tileAdr + ((tileNum & 0x3ff) * 4 * bitDepth) + row) & 0x7fff];
  int pixel = (plane1 >> col) & 1;
  pixel |= ((plane1 >> (8 + col)) & 1) << 1;
  // plane 2 (for 4bpp, 8bpp)
  if(bitDepth > 2) {
    paletteSize = 16;
    uint16_t plane2 = ppu->vram[(ppu->bgLayer[layer].tileAdr + ((tileNum & 0x3ff) * 4 * bitDepth) + 8 + row) & 0x7fff];
    pixel |= ((plane2 >> col) & 1) << 2;
    pixel |= ((plane2 >> (8 + col)) & 1) << 3;
  }
  // plane 3 & 4 (for 8bpp)
  if(bitDepth > 4) {
    paletteSize = 256;
    uint16_t plane3 = ppu->vram[(ppu->bgLayer[layer].tileAdr + ((tileNum & 0x3ff) * 4 * bitDepth) + 16 + row) & 0x7fff];
    pixel |= ((plane3 >> col) & 1) << 4;
    pixel |= ((plane3 >> (8 + col)) & 1) << 5;
    uint16_t plane4 = ppu->vram[(ppu->bgLayer[layer].tileAdr + ((tileNum & 0x3ff) * 4 * bitDepth) + 24 + row) & 0x7fff];
    pixel |= ((plane4 >> col) & 1) << 6;
    pixel |= ((plane4 >> (8 + col)) & 1) << 7;
  }
  // return cgram index, or 0 if transparent, palette number in bits 10-8 for 8-color layers
  return pixel == 0 ? 0 : paletteSize * paletteNum + pixel;
}

static inline void ppu_calculateMode7Starts(Ppu* ppu, int y) {
  // expand 13-bit values to signed values
  int hScroll = ((int16_t) (ppu->m7matrix[6] << 3)) >> 3;
  int vScroll = ((int16_t) (ppu->m7matrix[7] << 3)) >> 3;
  int xCenter = ((int16_t) (ppu->m7matrix[4] << 3)) >> 3;
  int yCenter = ((int16_t) (ppu->m7matrix[5] << 3)) >> 3;
  // do calculation
  int clippedH = hScroll - xCenter;
  int clippedV = vScroll - yCenter;
  clippedH = (clippedH & 0x2000) ? (clippedH | ~1023) : (clippedH & 1023);
  clippedV = (clippedV & 0x2000) ? (clippedV | ~1023) : (clippedV & 1023);
  if(ppu->bgLayer[0].mosaicEnabled && ppu->mosaicSize > 1) {
    y -= (y - ppu->mosaicStartLine) % ppu->mosaicSize;
  }
  uint8_t ry = ppu->m7yFlip ? 255 - y : y;
  ppu->m7startX = (
    ((ppu->m7matrix[0] * clippedH) & ~63) +
    ((ppu->m7matrix[1] * ry) & ~63) +
    ((ppu->m7matrix[1] * clippedV) & ~63) +
    (xCenter << 8)
  );
  ppu->m7startY = (
    ((ppu->m7matrix[2] * clippedH) & ~63) +
    ((ppu->m7matrix[3] * ry) & ~63) +
    ((ppu->m7matrix[3] * clippedV) & ~63) +
    (yCenter << 8)
  );
}

static inline int ppu_getPixelForMode7(Ppu* ppu, int x, int layer, bool priority) {
  int rx = ppu->m7xFlip ? 255 - x : x; // int: x runs past 0..255 in widescreen
  int xPos = (ppu->m7startX + ppu->m7matrix[0] * rx) >> 8;
  int yPos = (ppu->m7startY + ppu->m7matrix[2] * rx) >> 8;
  bool outsideMap = xPos < 0 || xPos >= 1024 || yPos < 0 || yPos >= 1024;
  xPos &= 0x3ff;
  yPos &= 0x3ff;
  if(!ppu->m7largeField) outsideMap = false;
  int cell = (yPos >> 3) * 128 + (xPos >> 3);
  uint8_t tile = outsideMap ? 0 : ppu->vram[cell] & 0xff;
  if(ppu->m7OverrideLine && !outsideMap && ppu->m7Override[cell] != 0xffff) tile = (uint8_t)ppu->m7Override[cell];
  uint8_t pixel = outsideMap && !ppu->m7charFill ? 0 : ppu->vram[tile * 64 + (yPos & 7) * 8 + (xPos & 7)] >> 8;
  if(layer == 1) {
    if(((bool) (pixel & 0x80)) != priority) return 0;
    return pixel & 0x7f;
  }
  return pixel;
}

static inline bool ppu_getWindowState(Ppu* ppu, int layer, int x) {
  if(!ppu->windowLayer[layer].window1enabled && !ppu->windowLayer[layer].window2enabled) {
    return false;
  }
  // widescreen UI anchoring of the colour window (window-shaped colour math)
  if(layer == 5 && ppu->wideFrame && ppu->anchorLine) x -= ppu->colorWindowAnchor * ppu->wideExt;
  // widescreen extension columns take the window state of the nearest edge
  if(x < 0) x = 0;
  if(x > 255) x = 255;
  if(ppu->windowLayer[layer].window1enabled && !ppu->windowLayer[layer].window2enabled) {
    bool test = x >= ppu->window1left && x <= ppu->window1right;
    return ppu->windowLayer[layer].window1inversed ? !test : test;
  }
  if(!ppu->windowLayer[layer].window1enabled && ppu->windowLayer[layer].window2enabled) {
    bool test = x >= ppu->window2left && x <= ppu->window2right;
    return ppu->windowLayer[layer].window2inversed ? !test : test;
  }
  bool test1 = x >= ppu->window1left && x <= ppu->window1right;
  bool test2 = x >= ppu->window2left && x <= ppu->window2right;
  if(ppu->windowLayer[layer].window1inversed) test1 = !test1;
  if(ppu->windowLayer[layer].window2inversed) test2 = !test2;
  switch(ppu->windowLayer[layer].maskLogic) {
    case 0: return test1 || test2;
    case 1: return test1 && test2;
    case 2: return test1 != test2;
    case 3: return test1 == test2;
  }
  return false;
}

static bool ppu_evaluateSprites(Ppu* ppu, int line, int* outMinX, int* outMaxX) {
  // TODO: rectangular sprites, wierdness with sprites at -256
  // Widescreen: sprites/slivers visible only in the extension columns are
  // drawn too, but never count toward the 32-sprite / 34-sliver hardware
  // limits, so rangeOver/timeOver (CPU-visible) match the 256-wide hardware.
  int ext = ppu->wideFrame ? ppu->wideExt : 0;
  uint8_t index = ppu->objPriority ? (ppu->oamAdr & 0xfe) : 0;
  int spritesFound = 0; // hardware in-range sprites
  int wideOnly = 0;     // sprites visible only in the left extension
  int listed = 0;
  int tilesFound = 0;
  uint8_t foundSprites[64] = {};
  // iterate over oam to find sprites in range
  for(int i = 0; i < 128; i++) {
    uint8_t y = ppu->oam[index] >> 8;
    // check if the sprite is on this line and get the sprite size
    uint8_t row = line - y;
    int spriteSize = spriteSizes[ppu->objSize][(ppu->highOam[index >> 3] >> ((index & 7) + 1)) & 1];
    int spriteHeight = ppu->objInterlace ? spriteSize / 2 : spriteSize;
    // virtual lines above the screen (line < 0): only sprites that wrap past
    // line 255 (others are parked off the bottom or belong to the lower
    // screen), and screen-space ones (Lakitu) flying up out of the picture
    // (y 224 / 240: the usual parking lines for unused sprites, not "above")
    bool frontAbove = ppu->evalAbove && y >= 160 && y != 224 && y != 240 &&
                      ((ppu->objSepFront[index >> 4] >> ((index >> 1) & 7)) & 1);
    if(row < spriteHeight && (!ppu->evalAbove || line >= 0 || y + spriteHeight > 256 || frontAbove)) {
      // in y-range, get the x location, using the high bit as well
      int x = ppu->oam[index] & 0xff;
      x |= ((ppu->highOam[index >> 3] >> (index & 7)) & 1) << 8;
      if(x > 255) x -= 512;
      // if in x-range, record
      if(x > -spriteSize) {
        // break if we found 32 sprites already
        spritesFound++;
        if(spritesFound > 32) {
          ppu->rangeOver = true;
          spritesFound = 32;
          break;
        }
        foundSprites[listed++] = index;
      } else if(x > -spriteSize - ext && wideOnly < 32) {
        wideOnly++;
        foundSprites[listed++] = index;
      }
    }
    index += 2;
  }
  if(listed == 0) {
    if(outMinX) *outMinX = 0;
    if(outMaxX) *outMaxX = -1;
    return false;
  }
  bool wroteAny = false;
  int minX = 1000, maxX = -1000;
  // iterate over found sprites backwards to fetch max 34 tile slivers
  for(int i = listed; i > 0; i--) {
    index = foundSprites[i - 1];
    uint8_t y = ppu->oam[index] >> 8;
    uint8_t row = line - y;
    int spriteSize = spriteSizes[ppu->objSize][(ppu->highOam[index >> 3] >> ((index & 7) + 1)) & 1];
    int x = ppu->oam[index] & 0xff;
    x |= ((ppu->highOam[index >> 3] >> (index & 7)) & 1) << 8;
    if(x > 255) x -= 512;
    bool hwSprite = x > -spriteSize;
    // widescreen UI anchoring: drawn shifted, counted where the hardware has it
    int drawX = x + (ppu->wideFrame && ppu->anchorLine ? ppu->objAnchor[index >> 1] * ext : 0);
    bool hidden = (ppu->objHide[index >> 4] >> ((index >> 1) & 7)) & 1;
    // update row according to obj-interlace
    if(ppu->objInterlace) row = row * 2 + (ppu->evenFrame ? 0 : 1);
    // get some data for the sprite and y-flip row if needed
    uint16_t oam1 = ppu->oam[index + 1];
    int tile = oam1 & 0xff;
    int palette = (oam1 & 0xe00) >> 9;
    uint8_t pri = (uint8_t)((oam1 & 0x3000) >> 12);
    uint8_t oamId = (uint8_t)(index >> 1);
    uint8_t baseCol = (uint8_t)(0x80 + 16 * palette);
    int hFlip = (oam1 & 0x4000) ? 1 : 0;
    if(oam1 & 0x8000) row = spriteSize - 1 - row;
    uint16_t objAdr = (oam1 & 0x100) ? ppu->objTileAdr2 : ppu->objTileAdr1;
    int tileRowBase = ((tile >> 4) + (row >> 3)) << 4;
    int tileColBase = tile & 0xf;
    int row7 = row & 0x7;
    // fetch all tiles in x-range
    for(int col = 0; col < spriteSize; col += 8) {
      if(hwSprite && col + x > -8 && col + x < 256) {
        // break if we found > 34 8*1 slivers already
        tilesFound++;
        if(tilesFound > 34) {
          ppu->timeOver = true;
          break;
        }
      }
      if(hidden) continue;   // drawn in 3D instead (counted above like hardware)
      int sliverX = col + drawX;
      if(sliverX > -8 - ext && sliverX < 256 + ext) {
        int usedCol = hFlip ? spriteSize - 1 - col : col;
        uint8_t usedTile = (uint8_t)(tileRowBase | ((tileColBase + (usedCol >> 3)) & 0xf));
        uint16_t plane1 = ppu->vram[(objAdr + usedTile * 16 + row7) & 0x7fff];
        uint16_t plane2 = ppu->vram[(objAdr + usedTile * 16 + 8 + row7) & 0x7fff];
        if((plane1 | plane2) == 0) continue;
        uint64_t p8 = s_plane_lut[hFlip][plane1 & 0xff]
                    | (s_plane_lut[hFlip][plane1 >> 8] << 1)
                    | (s_plane_lut[hFlip][plane2 & 0xff] << 2)
                    | (s_plane_lut[hFlip][plane2 >> 8] << 3);
        int startPx = (sliverX < -ext) ? (-ext - sliverX) : 0;
        int endPx = (sliverX + 8 > 256 + ext) ? (256 + ext - sliverX) : 8;
        int dstBase = sliverX + PPU_WIDE_MAX;
        if(sliverX + startPx < minX) minX = sliverX + startPx;
        if(sliverX + endPx - 1 > maxX) maxX = sliverX + endPx - 1;
        for(int px = startPx; px < endPx; px++) {
          uint8_t pixel = (uint8_t)(p8 >> (px * 8));
          if(pixel > 0) {
            int pos = dstBase + px;
            ppu->objWidePixel[pos] = (uint8_t)(baseCol + pixel);
            ppu->objWidePriority[pos] = pri;
            ppu->objWideIndex[pos] = oamId;
            wroteAny = true;
          }
        }
      }
    }
    if(tilesFound > 34) break; // break out of sprite-loop if max tiles found
  }
  if(wroteAny) {
    // keep the (serialized) 256-wide line buffers identical to upstream
    memcpy(ppu->objPixelBuffer, &ppu->objWidePixel[PPU_WIDE_MAX], 256);
    memcpy(ppu->objPriorityBuffer, &ppu->objWidePriority[PPU_WIDE_MAX], 256);
    if(outMinX) *outMinX = minX;
    if(outMaxX) *outMaxX = maxX;
  } else {
    if(outMinX) *outMinX = 0;
    if(outMaxX) *outMaxX = -1;
  }
  return wroteAny;
}

static uint16_t ppu_getVramRemap(Ppu* ppu) {
  uint16_t adr = ppu->vramPointer;
  switch(ppu->vramRemapMode) {
    case 0: return adr;
    case 1: return (adr & 0xff00) | ((adr & 0xe0) >> 5) | ((adr & 0x1f) << 3);
    case 2: return (adr & 0xfe00) | ((adr & 0x1c0) >> 6) | ((adr & 0x3f) << 3);
    case 3: return (adr & 0xfc00) | ((adr & 0x380) >> 7) | ((adr & 0x7f) << 3);
  }
  return adr;
}

uint8_t ppu_read(Ppu* ppu, uint8_t adr) {
  switch(adr) {
    case 0x04: case 0x14: case 0x24:
    case 0x05: case 0x15: case 0x25:
    case 0x06: case 0x16: case 0x26:
    case 0x08: case 0x18: case 0x28:
    case 0x09: case 0x19: case 0x29:
    case 0x0a: case 0x1a: case 0x2a: {
      return ppu->ppu1openBus;
    }
    case 0x34:
    case 0x35:
    case 0x36: {
      int result = ppu->m7matrix[0] * (ppu->m7matrix[1] >> 8);
      ppu->ppu1openBus = (result >> (8 * (adr - 0x34))) & 0xff;
      return ppu->ppu1openBus;
    }
    case 0x37: {
      // TODO: only when ppulatch is set
      ppu->hCount = ppu->snes->hPos / 4;
      ppu->vCount = ppu->snes->vPos;
      ppu->countersLatched = true;
      return ppu->snes->openBus;
    }
    case 0x38: {
      uint8_t ret = 0;
      if(ppu->oamInHigh) {
        ret = ppu->highOam[((ppu->oamAdr & 0xf) << 1) | ppu->oamSecondWrite];
        if(ppu->oamSecondWrite) {
          ppu->oamAdr++;
          if(ppu->oamAdr == 0) ppu->oamInHigh = false;
        }
      } else {
        if(!ppu->oamSecondWrite) {
          ret = ppu->oam[ppu->oamAdr] & 0xff;
        } else {
          ret = ppu->oam[ppu->oamAdr++] >> 8;
          if(ppu->oamAdr == 0) ppu->oamInHigh = true;
        }
      }
      ppu->oamSecondWrite = !ppu->oamSecondWrite;
      ppu->ppu1openBus = ret;
      return ret;
    }
    case 0x39: {
      uint16_t val = ppu->vramReadBuffer;
      if(!ppu->vramIncrementOnHigh) {
        ppu->vramReadBuffer = ppu->vram[ppu_getVramRemap(ppu) & 0x7fff];
        ppu->vramPointer += ppu->vramIncrement;
      }
      ppu->ppu1openBus = val & 0xff;
      return val & 0xff;
    }
    case 0x3a: {
      uint16_t val = ppu->vramReadBuffer;
      if(ppu->vramIncrementOnHigh) {
        ppu->vramReadBuffer = ppu->vram[ppu_getVramRemap(ppu) & 0x7fff];
        ppu->vramPointer += ppu->vramIncrement;
      }
      ppu->ppu1openBus = val >> 8;
      return val >> 8;
    }
    case 0x3b: {
      uint8_t ret = 0;
      if(!ppu->cgramSecondWrite) {
        ret = ppu->cgram[ppu->cgramPointer] & 0xff;
      } else {
        ret = ((ppu->cgram[ppu->cgramPointer++] >> 8) & 0x7f) | (ppu->ppu2openBus & 0x80);
      }
      ppu->cgramSecondWrite = !ppu->cgramSecondWrite;
      ppu->ppu2openBus = ret;
      return ret;
    }
    case 0x3c: {
      uint8_t val = 0;
      if(ppu->hCountSecond) {
        val = ((ppu->hCount >> 8) & 1) | (ppu->ppu2openBus & 0xfe);
      } else {
        val = ppu->hCount & 0xff;
      }
      ppu->hCountSecond = !ppu->hCountSecond;
      ppu->ppu2openBus = val;
      return val;
    }
    case 0x3d: {
      uint8_t val = 0;
      if(ppu->vCountSecond) {
        val = ((ppu->vCount >> 8) & 1) | (ppu->ppu2openBus & 0xfe);
      } else {
        val = ppu->vCount & 0xff;
      }
      ppu->vCountSecond = !ppu->vCountSecond;
      ppu->ppu2openBus = val;
      return val;
    }
    case 0x3e: {
      uint8_t val = 0x1; // ppu1 version (4 bit)
      val |= ppu->ppu1openBus & 0x10;
      val |= ppu->rangeOver << 6;
      val |= ppu->timeOver << 7;
      ppu->ppu1openBus = val;
      return val;
    }
    case 0x3f: {
      uint8_t val = 0x3; // ppu2 version (4 bit)
      val |= ppu->snes->palTiming << 4; // ntsc/pal
      val |= ppu->ppu2openBus & 0x20;
      val |= ppu->countersLatched << 6;
      val |= ppu->evenFrame << 7;
      ppu->countersLatched = false; // TODO: only when ppulatch is set
      ppu->hCountSecond = false;
      ppu->vCountSecond = false;
      ppu->ppu2openBus = val;
      return val;
    }
    default: {
      return ppu->snes->openBus;
    }
  }
}

void ppu_write(Ppu* ppu, uint8_t adr, uint8_t val) {
  switch(adr) {
    case 0x00: {
      // TODO: oam address reset when written on first line of vblank, (and when forced blank is disabled?)
      ppu->brightness = val & 0xf;
      ppu->forcedBlank = val & 0x80;
      break;
    }
    case 0x01: {
      ppu->objSize = val >> 5;
      ppu->objTileAdr1 = (val & 7) << 13;
      ppu->objTileAdr2 = ppu->objTileAdr1 + (((val & 0x18) + 8) << 9);
      break;
    }
    case 0x02: {
      ppu->oamAdr = val;
      ppu->oamAdrWritten = ppu->oamAdr;
      ppu->oamInHigh = ppu->oamInHighWritten;
      ppu->oamSecondWrite = false;
      break;
    }
    case 0x03: {
      ppu->objPriority = val & 0x80;
      ppu->oamInHigh = val & 1;
      ppu->oamInHighWritten = ppu->oamInHigh;
      ppu->oamAdr = ppu->oamAdrWritten;
      ppu->oamSecondWrite = false;
      break;
    }
    case 0x04: {
      if(ppu->oamInHigh) {
        ppu->highOam[((ppu->oamAdr & 0xf) << 1) | ppu->oamSecondWrite] = val;
        if(ppu->oamSecondWrite) {
          ppu->oamAdr++;
          if(ppu->oamAdr == 0) ppu->oamInHigh = false;
        }
      } else {
        if(!ppu->oamSecondWrite) {
          ppu->oamBuffer = val;
        } else {
          ppu->oam[ppu->oamAdr++] = (val << 8) | ppu->oamBuffer;
          if(ppu->oamAdr == 0) ppu->oamInHigh = true;
        }
      }
      ppu->oamSecondWrite = !ppu->oamSecondWrite;
      break;
    }
    case 0x05: {
      ppu->mode = val & 0x7;
      ppu->bg3priority = val & 0x8;
      ppu->bgLayer[0].bigTiles = val & 0x10;
      ppu->bgLayer[1].bigTiles = val & 0x20;
      ppu->bgLayer[2].bigTiles = val & 0x40;
      ppu->bgLayer[3].bigTiles = val & 0x80;
      break;
    }
    case 0x06: {
      // TODO: mosaic line reset specifics
      ppu->bgLayer[0].mosaicEnabled = val & 0x1;
      ppu->bgLayer[1].mosaicEnabled = val & 0x2;
      ppu->bgLayer[2].mosaicEnabled = val & 0x4;
      ppu->bgLayer[3].mosaicEnabled = val & 0x8;
      ppu->mosaicSize = (val >> 4) + 1;
      ppu->mosaicStartLine = ppu->snes->vPos;
      break;
    }
    case 0x07:
    case 0x08:
    case 0x09:
    case 0x0a: {
      ppu->bgLayer[adr - 7].tilemapWider = val & 0x1;
      ppu->bgLayer[adr - 7].tilemapHigher = val & 0x2;
      ppu->bgLayer[adr - 7].tilemapAdr = (val & 0xfc) << 8;
      break;
    }
    case 0x0b: {
      ppu->bgLayer[0].tileAdr = (val & 0xf) << 12;
      ppu->bgLayer[1].tileAdr = (val & 0xf0) << 8;
      break;
    }
    case 0x0c: {
      ppu->bgLayer[2].tileAdr = (val & 0xf) << 12;
      ppu->bgLayer[3].tileAdr = (val & 0xf0) << 8;
      break;
    }
    case 0x0d: {
      ppu->m7matrix[6] = ((val << 8) | ppu->m7prev) & 0x1fff;
      ppu->m7prev = val;
      // fallthrough to normal layer BG-HOFS
    }
    case 0x0f:
    case 0x11:
    case 0x13: {
      ppu->bgLayer[(adr - 0xd) / 2].hScroll = ((val << 8) | (ppu->scrollPrev & 0xf8) | (ppu->scrollPrev2 & 0x7)) & 0x3ff;
      ppu->scrollPrev = val;
      ppu->scrollPrev2 = val;
      break;
    }
    case 0x0e: {
      ppu->m7matrix[7] = ((val << 8) | ppu->m7prev) & 0x1fff;
      ppu->m7prev = val;
      // fallthrough to normal layer BG-VOFS
    }
    case 0x10:
    case 0x12:
    case 0x14: {
      ppu->bgLayer[(adr - 0xe) / 2].vScroll = ((val << 8) | ppu->scrollPrev) & 0x3ff;
      ppu->scrollPrev = val;
      break;
    }
    case 0x15: {
      if((val & 3) == 0) {
        ppu->vramIncrement = 1;
      } else if((val & 3) == 1) {
        ppu->vramIncrement = 32;
      } else {
        ppu->vramIncrement = 128;
      }
      ppu->vramRemapMode = (val & 0xc) >> 2;
      ppu->vramIncrementOnHigh = val & 0x80;
      break;
    }
    case 0x16: {
      ppu->vramPointer = (ppu->vramPointer & 0xff00) | val;
      ppu->vramReadBuffer = ppu->vram[ppu_getVramRemap(ppu) & 0x7fff];
      break;
    }
    case 0x17: {
      ppu->vramPointer = (ppu->vramPointer & 0x00ff) | (val << 8);
      ppu->vramReadBuffer = ppu->vram[ppu_getVramRemap(ppu) & 0x7fff];
      break;
    }
    case 0x18: {
      // TODO: vram access during rendering (also cgram and oam)
      uint16_t vramAdr = ppu_getVramRemap(ppu);
      ppu->vram[vramAdr & 0x7fff] = (ppu->vram[vramAdr & 0x7fff] & 0xff00) | val;
      if(!ppu->vramIncrementOnHigh) ppu->vramPointer += ppu->vramIncrement;
      break;
    }
    case 0x19: {
      uint16_t vramAdr = ppu_getVramRemap(ppu);
      ppu->vram[vramAdr & 0x7fff] = (ppu->vram[vramAdr & 0x7fff] & 0x00ff) | (val << 8);
      if(ppu->vramIncrementOnHigh) ppu->vramPointer += ppu->vramIncrement;
      break;
    }
    case 0x1a: {
      ppu->m7largeField = val & 0x80;
      ppu->m7charFill = val & 0x40;
      ppu->m7yFlip = val & 0x2;
      ppu->m7xFlip = val & 0x1;
      break;
    }
    case 0x1b:
    case 0x1c:
    case 0x1d:
    case 0x1e: {
      ppu->m7matrix[adr - 0x1b] = (val << 8) | ppu->m7prev;
      ppu->m7prev = val;
      break;
    }
    case 0x1f:
    case 0x20: {
      ppu->m7matrix[adr - 0x1b] = ((val << 8) | ppu->m7prev) & 0x1fff;
      ppu->m7prev = val;
      break;
    }
    case 0x21: {
      ppu->cgramPointer = val;
      ppu->cgramSecondWrite = false;
      break;
    }
    case 0x22: {
      if(!ppu->cgramSecondWrite) {
        ppu->cgramBuffer = val;
      } else {
        ppu->cgram[ppu->cgramPointer++] = (val << 8) | ppu->cgramBuffer;
      }
      ppu->cgramSecondWrite = !ppu->cgramSecondWrite;
      break;
    }
    case 0x23:
    case 0x24:
    case 0x25: {
      ppu->windowLayer[(adr - 0x23) * 2].window1inversed = val & 0x1;
      ppu->windowLayer[(adr - 0x23) * 2].window1enabled = val & 0x2;
      ppu->windowLayer[(adr - 0x23) * 2].window2inversed = val & 0x4;
      ppu->windowLayer[(adr - 0x23) * 2].window2enabled = val & 0x8;
      ppu->windowLayer[(adr - 0x23) * 2 + 1].window1inversed = val & 0x10;
      ppu->windowLayer[(adr - 0x23) * 2 + 1].window1enabled = val & 0x20;
      ppu->windowLayer[(adr - 0x23) * 2 + 1].window2inversed = val & 0x40;
      ppu->windowLayer[(adr - 0x23) * 2 + 1].window2enabled = val & 0x80;
      break;
    }
    case 0x26: {
      ppu->window1left = val;
      break;
    }
    case 0x27: {
      ppu->window1right = val;
      break;
    }
    case 0x28: {
      ppu->window2left = val;
      break;
    }
    case 0x29: {
      ppu->window2right = val;
      break;
    }
    case 0x2a: {
      ppu->windowLayer[0].maskLogic = val & 0x3;
      ppu->windowLayer[1].maskLogic = (val >> 2) & 0x3;
      ppu->windowLayer[2].maskLogic = (val >> 4) & 0x3;
      ppu->windowLayer[3].maskLogic = (val >> 6) & 0x3;
      break;
    }
    case 0x2b: {
      ppu->windowLayer[4].maskLogic = val & 0x3;
      ppu->windowLayer[5].maskLogic = (val >> 2) & 0x3;
      break;
    }
    case 0x2c: {
      ppu->layer[0].mainScreenEnabled = val & 0x1;
      ppu->layer[1].mainScreenEnabled = val & 0x2;
      ppu->layer[2].mainScreenEnabled = val & 0x4;
      ppu->layer[3].mainScreenEnabled = val & 0x8;
      ppu->layer[4].mainScreenEnabled = val & 0x10;
      break;
    }
    case 0x2d: {
      ppu->layer[0].subScreenEnabled = val & 0x1;
      ppu->layer[1].subScreenEnabled = val & 0x2;
      ppu->layer[2].subScreenEnabled = val & 0x4;
      ppu->layer[3].subScreenEnabled = val & 0x8;
      ppu->layer[4].subScreenEnabled = val & 0x10;
      break;
    }
    case 0x2e: {
      ppu->layer[0].mainScreenWindowed = val & 0x1;
      ppu->layer[1].mainScreenWindowed = val & 0x2;
      ppu->layer[2].mainScreenWindowed = val & 0x4;
      ppu->layer[3].mainScreenWindowed = val & 0x8;
      ppu->layer[4].mainScreenWindowed = val & 0x10;
      break;
    }
    case 0x2f: {
      ppu->layer[0].subScreenWindowed = val & 0x1;
      ppu->layer[1].subScreenWindowed = val & 0x2;
      ppu->layer[2].subScreenWindowed = val & 0x4;
      ppu->layer[3].subScreenWindowed = val & 0x8;
      ppu->layer[4].subScreenWindowed = val & 0x10;
      break;
    }
    case 0x30: {
      ppu->directColor = val & 0x1;
      ppu->addSubscreen = val & 0x2;
      ppu->preventMathMode = (val & 0x30) >> 4;
      ppu->clipMode = (val & 0xc0) >> 6;
      break;
    }
    case 0x31: {
      ppu->subtractColor = val & 0x80;
      ppu->halfColor = val & 0x40;
      for(int i = 0; i < 6; i++) {
        ppu->mathEnabled[i] = val & (1 << i);
      }
      break;
    }
    case 0x32: {
      if(val & 0x80) ppu->fixedColorB = val & 0x1f;
      if(val & 0x40) ppu->fixedColorG = val & 0x1f;
      if(val & 0x20) ppu->fixedColorR = val & 0x1f;
      break;
    }
    case 0x33: {
      ppu->interlace = val & 0x1;
      ppu->objInterlace = val & 0x2;
      ppu->overscan = val & 0x4;
      ppu->pseudoHires = val & 0x8;
      ppu->m7extBg = val & 0x40;
      break;
    }
    default: {
      break;
    }
  }
}

void ppu_putPixels(Ppu* ppu, uint8_t* pixels) {
  for(int y = 0; y < (ppu->frameOverscan ? 239 : 224); y++) {
    int dest = y * 2 + (ppu->frameOverscan ? 2 : 16);
    int y1 = y, y2 = y + 239;
    if(!ppu->frameInterlace) {
      y1 = y + (ppu->evenFrame ? 0 : 239);
      y2 = y1;
    }
    memcpy(pixels + (dest * 2048), &ppu->pixelBuffer[y1 * 2048], 2048);
    memcpy(pixels + ((dest + 1) * 2048), &ppu->pixelBuffer[y2 * 2048], 2048);
  }
  // clear top 2 lines, and following 14 and last 16 lines if not overscanning
  memset(pixels, 0, 2048 * 2);
  if(!ppu->frameOverscan) {
    memset(pixels + (2 * 2048), 0, 2048 * 14);
    memset(pixels + (464 * 2048), 0, 2048 * 16);
  }
}
