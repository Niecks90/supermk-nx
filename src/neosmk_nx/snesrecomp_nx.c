/*
 * snesrecomp_nx.c — Nintendo Switch core lifecycle + 2P Vertical Side-by-Side
 * Mode-7 split-screen and battery SRAM helpers.
 */
#include "snesrecomp/snesrecomp.h"
#include "snesrecomp/mp_session.h"
#include "snesrecomp/menu_overlay.h"
#include "m7view_internal.h"
#include "gfx/renderer.h"
#include "snes.h"
#include "ppu.h"
#include "dma.h"
#include "apu.h"
#include "dsp.h"
#include "input.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#ifdef __SWITCH__
#include <switch.h>
bool platform_switch_prof_active(void);
void platform_switch_set_last_snes_run_ns(u64 ns);
void platform_switch_record_snes_sub_ns(u64 cpu_ns, u64 ppu_ns, u64 apu_ns, u64 other_ns);
#endif
extern void ppu_setGpuHint(Ppu *ppu, bool gpuFloorActive, int m7Line0, int m7Line1);
extern bool g_snesProfActive;
extern uint64_t g_snesProfPpuNs;
extern uint64_t g_snesProfPpuBgNs;
extern uint64_t g_snesProfPpuObjNs;
extern uint64_t g_snesProfPpuM7Ns;
extern uint64_t g_snesProfApuNs;
extern uint64_t g_snesProfOtherNs;
void platform_switch_record_ppu_sub_ns(u64 bg_ns, u64 obj_ns, u64 m7_ns);

static Snes *s_snes = NULL;
static uint8_t s_pixel_buf[512 * 480 * 4];
static uint32_t s_state_epoch = 0;

uint32_t snesrecomp_state_epoch(void) { return s_state_epoch; }

static M7View s_view;
static uint8_t s_wide_buf[(256 + 2 * PPU_WIDE_MAX) * 8 * 239];

#define SAMPLES_PER_FRAME_NTSC 534
#define SAMPLES_PER_FRAME_PAL  641
#define DSP_RING_SAMPLES       0x400
static int16_t  s_audio_buf[DSP_RING_SAMPLES * 2];
static uint16_t s_dsp_read_pos = 0;
static bool     s_dsp_read_valid = false;

Snes *snesrecomp_get_snes(void) { return s_snes; }

bool snesrecomp_is_pal(void) { return s_snes && s_snes->palTiming; }

static int frame_samples(void) {
    return snesrecomp_is_pal() ? SAMPLES_PER_FRAME_PAL : SAMPLES_PER_FRAME_NTSC;
}

static int drain_audio(void) {
    const Dsp *dsp = s_snes->apu->dsp;
    uint16_t wr = dsp->sampleOffset;
    int expected = frame_samples();
    int n = (uint16_t)(wr - s_dsp_read_pos);
    if (!s_dsp_read_valid || n > 2 * expected || n >= DSP_RING_SAMPLES) n = expected;
    uint16_t rd = (uint16_t)(wr - n);
    for (int i = 0; i < n; i++) {
        int k = (rd + i) & (DSP_RING_SAMPLES - 1);
        s_audio_buf[i * 2 + 0] = dsp->sampleBuffer[k * 2 + 0];
        s_audio_buf[i * 2 + 1] = dsp->sampleBuffer[k * 2 + 1];
    }
    s_dsp_read_pos = wr;
    s_dsp_read_valid = true;
    return n;
}

uint16_t snesrecomp_read_vram(uint16_t word_addr) {
    if (!s_snes || !s_snes->ppu) return 0;
    return s_snes->ppu->vram[word_addr & 0x7FFF];
}

uint16_t snesrecomp_read_cgram(uint8_t index) {
    if (!s_snes || !s_snes->ppu) return 0;
    return s_snes->ppu->cgram[index];
}

void snesrecomp_dump_snapshot(const char *filepath) {
    if (!s_snes || !s_snes->ppu || !filepath) return;
    FILE *f = fopen(filepath, "wb");
    if (!f) return;
    const uint32_t wram_size = 0x20000, vram_size = 0x10000, cgram_size = 0x200;
    fwrite("SMKSNAP2", 1, 8, f);
    fwrite(&wram_size, sizeof(uint32_t), 1, f);
    fwrite(&vram_size, sizeof(uint32_t), 1, f);
    fwrite(&cgram_size, sizeof(uint32_t), 1, f);
    fwrite(s_snes->ram, 1, wram_size, f);
    fwrite(s_snes->ppu->vram, 1, vram_size, f);
    fwrite(s_snes->ppu->cgram, 1, cgram_size, f);
    fclose(f);
}

bool snesrecomp_init(const char *window_title, int scale) {
    s_snes = snes_init();
    if (!s_snes) {
        fprintf(stderr, "snesrecomp: failed to create SNES instance\n");
        return false;
    }
    snes_setPixelFormat(s_snes, pixelFormatRGBX);
    snes_setPixels(s_snes, s_pixel_buf);
    recomp_cpu_reset();

    if (!platform_init(window_title, scale)) {
        fprintf(stderr, "snesrecomp: failed to initialize platform\n");
        snes_free(s_snes);
        s_snes = NULL;
        return false;
    }
    printf("snesrecomp: initialized (Switch EGL/GLES3 + LakeSnes)\n");
    return true;
}

bool snesrecomp_load_rom(const char *path) {
    if (!s_snes || !path) return false;
    FILE *f = fopen(path, "rb");
    if (!f) return false;

    fseek(f, 0, SEEK_END);
    long size = ftell(f);
    fseek(f, 0, SEEK_SET);
    if (size <= 0 || size > 16 * 1024 * 1024) {
        fclose(f);
        return false;
    }

    uint8_t *data = (uint8_t *)malloc((size_t)size);
    if (!data) { fclose(f); return false; }

    size_t read = fread(data, 1, (size_t)size, f);
    fclose(f);
    if ((long)read != size) { free(data); return false; }

    bool ok = snes_loadRom(s_snes, data, (int)size);
    free(data);
    if (!ok) return false;

    snes_setPixels(s_snes, s_pixel_buf);
    return true;
}

bool snesrecomp_load_sram(const char *path) {
    if (!s_snes || !path) return false;
    FILE *f = fopen(path, "rb");
    if (!f) return false;
    fseek(f, 0, SEEK_END);
    long sz = ftell(f);
    fseek(f, 0, SEEK_SET);
    bool ok = false;
    if (sz > 0 && sz <= 0x20000) {
        uint8_t *buf = (uint8_t *)malloc((size_t)sz);
        if (buf && fread(buf, 1, (size_t)sz, f) == (size_t)sz) {
            ok = snes_loadBattery(s_snes, buf, (int)sz);
        }
        free(buf);
    }
    fclose(f);
    return ok;
}

bool snesrecomp_save_sram(const char *path) {
    static uint32_t s_last_sram_hash = 0;
    static bool s_have_sram_hash = false;
    if (!s_snes || !path) return false;
    int sz = snes_saveBattery(s_snes, NULL);
    if (sz <= 0) return false;
    uint8_t *buf = (uint8_t *)malloc((size_t)sz);
    if (!buf) return false;
    bool ok = false;
    if (snes_saveBattery(s_snes, buf) == sz) {
        uint32_t h = 2166136261u;
        for (int i = 0; i < sz; i++) { h ^= buf[i]; h *= 16777619u; }
        if (s_have_sram_hash && h == s_last_sram_hash) {
            free(buf);
            return true;
        }
        FILE *f = fopen(path, "wb");
        if (f) {
            ok = (int)fwrite(buf, 1, (size_t)sz, f) == sz;
            fclose(f);
            if (ok) { s_last_sram_hash = h; s_have_sram_hash = true; }
        }
    }
    free(buf);
    return ok;
}

static bool is_in_active_race(const Snes *snes) {
    if (!snes) return false;
    uint16_t state = (uint16_t)snes->ram[0x0036] | ((uint16_t)snes->ram[0x0037] << 8);
    return state == 0x0002;
}

static bool is_2p_chase(const M7View *v) {
    int c = 0;
    for (int i = 0; i < v->nbands; i++) if (v->band[i].chase) c++;
    return c >= 2;
}

static int widescreen_ext(int aspect) {
    switch (aspect) {
        case SNESRECOMP_ASPECT_16_10: return 26;
        case SNESRECOMP_ASPECT_16_9:  return 43;
        default:                      return 0;
    }
}

static void apply_widescreen(void) {
    /* Only widen during active races so title/select 2D layers never wrap into 16:9 margins. */
    if (!is_in_active_race(s_snes)) {
        ppu_setWidescreen(s_snes->ppu, 0, ppu_wideModeMode7);
        return;
    }
    int aspect = menu_overlay_get_aspect();
    if (is_2p_chase(&s_view)) {
        int split = menu_overlay_get_2p_split();
        aspect = (split == 2) ? SNESRECOMP_ASPECT_4_3 : SNESRECOMP_ASPECT_16_9;
    }
    ppu_setWidescreen(s_snes->ppu, widescreen_ext(aspect), ppu_wideModeMode7);
}

static SnesHudConfig s_hud_cfg;
static bool          s_hud_cfg_set = false;
static SnesHudFrame  s_hud;
static uint8_t       s_hud_buf[(256 + 2 * PPU_WIDE_MAX) * 4 * 239];

void snesrecomp_set_hud_config(const SnesHudConfig *cfg) {
    s_hud_cfg_set = cfg != NULL;
    if (cfg) s_hud_cfg = *cfg;
}

const SnesHudFrame *snesrecomp_hud(void) { return &s_hud; }

const uint8_t *snesrecomp_hud_pixels(int *cols, int *lines) {
    if (cols) *cols = s_hud.valid ? s_hud.cols : 0;
    if (lines) *lines = s_hud.valid ? s_hud.lines : 0;
    return s_hud.valid ? s_hud_buf : NULL;
}

static void apply_hud(void) {
    bool two_p = is_2p_chase(&s_view);
    bool chase = !two_p && s_view.nbands > 0 && s_view.band[0].chase;
    bool on = s_hud_cfg_set && s_hud_cfg.separate && chase;
    int min = s_view.layout == M7_LAYOUT_FULLSCREEN ? s_view.top_skip + 1 : 1;
    ppu_setHud(s_snes->ppu, on, min, on ? s_view.band[0].line1 : 0, s_hud_cfg.obj_mask,
               s_hud_cfg.bg_mask, s_hud_cfg.window_math);
    s_snes->ppu->hudDropWideMath = (s_view.layout == M7_LAYOUT_FULLSCREEN);
}

static uint8_t s_above_buf[(256 + 2 * PPU_WIDE_MAX) * 8 * PPU_ABOVE_MAX];

static void apply_above(void) {
    int n = 0;
    if (s_view.layout == M7_LAYOUT_FULLSCREEN) {
        n = s_view.line_offset + s_view.top_skip;
        if (n > PPU_ABOVE_MAX) n = PPU_ABOVE_MAX;
        if (n > RENDERER_ABOVE_MAX) n = RENDERER_ABOVE_MAX;
    }
    ppu_setAbove(s_snes->ppu, n, s_view.top_skip + 1);
}

static void collect_above(int cols) {
    int n = s_view.layout == M7_LAYOUT_FULLSCREEN ? ppu_putAbove(s_snes->ppu, s_above_buf) : 0;
    renderer_set_above(n > 0 ? s_above_buf : NULL, cols, n);
}

static const uint16_t *s_m7_override = NULL;
static bool            s_spr_on = false;
static uint8_t         s_spr_exclude[16];
static uint8_t         s_spr_front[16];
static uint8_t         s_spr_front_pal = 0;
static bool            s_anchor_on = false;
static int8_t          s_anchor_obj[128];
static int8_t          s_anchor_bg[4];
static int             s_anchor_cw = 0;
static int             s_anchor_bg_min = 1;
static uint8_t         s_spr_buf[(256 + 2 * PPU_WIDE_MAX) * 4 * 239];
static uint8_t         s_spr_idx[(256 + 2 * PPU_WIDE_MAX) * 239];

void snesrecomp_set_m7_override(const uint16_t *cells) { s_m7_override = cells; }

void snesrecomp_set_sprite_layer(bool enabled, const uint8_t exclude[16], const uint8_t front[16]) {
    s_spr_on = enabled;
    if (exclude) memcpy(s_spr_exclude, exclude, sizeof(s_spr_exclude));
    else memset(s_spr_exclude, 0, sizeof(s_spr_exclude));
    if (front) memcpy(s_spr_front, front, sizeof(s_spr_front));
    else memset(s_spr_front, 0, sizeof(s_spr_front));
}

void snesrecomp_set_sprite_front_palettes(uint8_t mask) { s_spr_front_pal = mask; }

void snesrecomp_set_ui_anchors(const int8_t obj[128], const int8_t bg[4], int bg_min_line,
                               int color_window) {
    s_anchor_bg_min = bg_min_line;
    s_anchor_on = obj != NULL || bg != NULL || color_window != 0;
    if (obj) memcpy(s_anchor_obj, obj, sizeof(s_anchor_obj));
    else memset(s_anchor_obj, 0, sizeof(s_anchor_obj));
    if (bg) memcpy(s_anchor_bg, bg, sizeof(s_anchor_bg));
    else memset(s_anchor_bg, 0, sizeof(s_anchor_bg));
    s_anchor_cw = color_window;
}

static SnesPreFrameHook s_preframe = NULL;
static void            *s_preframe_user = NULL;

void snesrecomp_set_preframe_hook(SnesPreFrameHook hook, void *user) {
    s_preframe = hook;
    s_preframe_user = user;
}

void snesrecomp_set_obj_hide(const uint8_t mask[16]) {
    if (s_snes) ppu_setObjHide(s_snes->ppu, mask);
}

int snesrecomp_obj_pixel(int tile, int x, int y) {
    if (!s_snes) return 0;
    Ppu *ppu = s_snes->ppu;
    int t = tile & 0xFF;
    t = ((((t >> 4) + (y >> 3)) & 0xF) << 4) | (((t & 0xF) + (x >> 3)) & 0xF);
    uint16_t base = (tile & 0x100) ? ppu->objTileAdr2 : ppu->objTileAdr1;
    uint16_t p1 = ppu->vram[(base + t * 16 + (y & 7)) & 0x7FFF];
    uint16_t p2 = ppu->vram[(base + t * 16 + 8 + (y & 7)) & 0x7FFF];
    int sh = 7 - (x & 7);
    return ((p1 >> sh) & 1) | (((p1 >> (8 + sh)) & 1) << 1) | (((p2 >> sh) & 1) << 2) |
           (((p2 >> (8 + sh)) & 1) << 3);
}

void snesrecomp_read_oam(int index, SnesOamEntry *out) {
    static const int sizes[8][2] = { {8, 16}, {8, 32}, {8, 64}, {16, 32},
                                     {16, 64}, {32, 64}, {16, 32}, {16, 32} };
    memset(out, 0, sizeof(*out));
    if (!s_snes || index < 0 || index > 127) return;
    Ppu *ppu = s_snes->ppu;
    uint16_t w0 = ppu->oam[index * 2], w1 = ppu->oam[index * 2 + 1];
    int hi = (ppu->highOam[index >> 2] >> ((index & 3) * 2)) & 3;
    int x = (w0 & 0xFF) | ((hi & 1) << 8);
    out->x = x > 255 ? x - 512 : x;
    out->y = w0 >> 8;
    out->tile = w1 & 0x1FF;
    out->palette = (w1 >> 9) & 7;
    out->priority = (w1 >> 12) & 3;
    out->hflip = (w1 >> 14) & 1;
    out->vflip = (w1 >> 15) & 1;
    out->size = sizes[ppu->objSize & 7][(hi >> 1) & 1];
}

static void apply_track_layers(void) {
    int l0 = 0, l1 = 0;
    for (int i = 0; i < s_view.nbands; i++) {
        const M7Band *b = &s_view.band[i];
        if (!b->chase) continue;
        if (l0 == 0 || b->line0 < l0) l0 = b->line0;
        if (b->line1 > l1) l1 = b->line1;
    }
    ppu_setM7Override(s_snes->ppu, l1 > 0 ? s_m7_override : NULL, l1);
    int max = (s_view.layout == M7_LAYOUT_FULLSCREEN) ? l1 : l1 + 8;
    ppu_setObjSep(s_snes->ppu, s_spr_on && l1 > 0, 1, max, s_spr_exclude);
    ppu_setObjSepFront(s_snes->ppu, s_spr_front);
    ppu_setObjSepFrontPalettes(s_snes->ppu, s_spr_front_pal);
    ppu_setObjSepFrontMaxLine(s_snes->ppu,
                              (s_view.layout == M7_LAYOUT_FULLSCREEN || s_view.layout == M7_LAYOUT_SPLIT_VERT) ? 239 : 0);
    int nchase = 0;
    for (int i = 0; i < s_view.nbands; i++) nchase += s_view.band[i].chase ? 1 : 0;
    ppu_setAnchors(s_snes->ppu, s_anchor_on && nchase == 1, 1, 239, s_anchor_obj, s_anchor_bg,
                   s_anchor_bg_min, s_anchor_cw);
    bool gpu_floor = is_in_active_race(s_snes) && s_view.layout == M7_LAYOUT_FULLSCREEN &&
                     l1 > 0 && s_spr_on && s_snes->ppu->hudEnabled;
    int m7l0 = (s_view.nbands > 0) ? s_view.band[0].line0 : 0;
    ppu_setGpuHint(s_snes->ppu, gpu_floor, m7l0, l1);
}

static int s_spr_cols = 0, s_spr_lines = 0;

const uint8_t *snesrecomp_sprite_layer(int *cols, int *lines) {
    if (cols) *cols = s_spr_cols;
    if (lines) *lines = s_spr_lines;
    return s_spr_cols > 0 ? s_spr_buf : NULL;
}

const uint8_t *snesrecomp_sprite_layer_oam(void) {
    return s_spr_cols > 0 ? s_spr_idx : NULL;
}

static void collect_sprites(int cols) {
    s_spr_cols = s_spr_lines = 0;
    if (!s_snes->ppu->objSepEnabled) {
        renderer_set_sprites(NULL, 0, 0, 0, NULL, 0);
        return;
    }
    int lines = ppu_putObjSep(s_snes->ppu, s_spr_buf);
    ppu_putObjSepIndex(s_snes->ppu, s_spr_idx);
    s_spr_cols = cols;
    s_spr_lines = lines;
    RendererSpriteBand bands[4];
    int n = 0;
    for (int i = 0; i < s_view.nbands && n < 4; i++) {
        const M7Band *b = &s_view.band[i];
        if (!b->chase) continue;
        bands[n].line0 = b->line0;
        bands[n].line1 = b->line1;
        bands[n].horizon = b->horizon;
        bands[n].focal_height = b->focal * b->height;
        n++;
    }
    renderer_set_sprites(s_spr_buf, cols, lines,
                         s_view.layout == M7_LAYOUT_FULLSCREEN ? s_view.line_offset : 0, bands, n);
}

static void collect_hud(int cols) {
    s_hud.valid = false;
    if (!s_snes->ppu->hudEnabled) {
        renderer_set_hud(NULL, 0, 0);
        return;
    }
    int lines = ppu_putHud(s_snes->ppu, s_hud_buf);
    s_hud.math_flags = 0;
    for (int c = 0; c < 4; c++) {
        s_hud.box[c].present = false;
        s_hud.box[c].x0 = s_hud.box[c].y0 = 1 << 20;
        s_hud.box[c].x1 = s_hud.box[c].y1 = -1;
    }
    for (int y = 0; y < lines; y++) {
        const uint8_t *row = s_hud_buf + (size_t)y * cols * 4;
        int count[4] = { 0, 0, 0, 0 };
        for (int x = 0; x < cols; x++) count[row[x * 4 + 3] & 3]++;
        for (int x = 0; x < cols; x++) {
            int c = row[x * 4 + 3] & 0x0F;
            if (c <= 0 || c > 3) continue;
            if (count[c] * 5 > cols * 3) continue;
            if (c == SNES_HUD_MATH) {
                s_hud.math_flags = ((row[x * 4 + 3] >> 4) & 1) | (((row[x * 4 + 3] >> 5) & 1) << 1);
                memcpy(s_hud.math_rgb, &row[x * 4], 3);
            }
            if (row[x * 4 + 3] & 0x40) {
                SnesHudFrame *h = &s_hud;
                if (x < h->box[SNES_HUD_MATH].x0) h->box[SNES_HUD_MATH].x0 = x;
                if (x > h->box[SNES_HUD_MATH].x1) h->box[SNES_HUD_MATH].x1 = x;
                if (y < h->box[SNES_HUD_MATH].y0) h->box[SNES_HUD_MATH].y0 = y;
                if (y > h->box[SNES_HUD_MATH].y1) h->box[SNES_HUD_MATH].y1 = y;
                h->box[SNES_HUD_MATH].present = true;
            }
            if (x < s_hud.box[c].x0) s_hud.box[c].x0 = x;
            if (x > s_hud.box[c].x1) s_hud.box[c].x1 = x;
            if (y < s_hud.box[c].y0) s_hud.box[c].y0 = y;
            if (y > s_hud.box[c].y1) s_hud.box[c].y1 = y;
            s_hud.box[c].present = true;
        }
    }
    s_hud.valid = true;
    s_hud.cols = cols;
    s_hud.lines = lines;
    renderer_set_hud(s_hud_buf, cols, lines);
}

static RendererM7Frame      s_m7frame;
static RendererM7SplitFrame s_m7split;

static void frame_pixel(const uint8_t *pix, int width, int row0, int rows_per_line,
                        int x, int line, float rgb[3]) {
    const uint8_t *p = pix + ((size_t)(row0 + (line - 1) * rows_per_line) * width + (size_t)x * 2 + 1) * 4;
    rgb[0] = p[3] / 255.0f; rgb[1] = p[2] / 255.0f; rgb[2] = p[1] / 255.0f;
}

static bool hud_pixel(int cols, int x, int line, float rgb[3]) {
    Ppu *ppu = s_snes->ppu;
    if (!ppu->hudEnabled || cols != 256 + 2 * ppu->wideExt) return false;
    const uint8_t *h = &ppu->hudBuffer[((line - 1 + (ppu->evenFrame ? 0 : 239)) * cols + x) * 4];
    if ((h[3] & 15) == 0) return false;
    rgb[0] = h[0] / 255.0f; rgb[1] = h[1] / 255.0f; rgb[2] = h[2] / 255.0f;
    return true;
}

static void dominant_sky(const uint8_t *pix, int width, int row0, int rows_per_line,
                         int cols, int line, float out[3]) {
    float best[3] = { 0, 0, 0 };
    int best_n = 0;
    for (int x = 0; x < cols; x += 2) {
        float c[3], d[3];
        frame_pixel(pix, width, row0, rows_per_line, x, line, c);
        int n = 0;
        for (int y = 0; y < cols; y += 4) {
            frame_pixel(pix, width, row0, rows_per_line, y, line, d);
            if (d[0] == c[0] && d[1] == c[1] && d[2] == c[2]) n++;
        }
        if (n > best_n) { best_n = n; best[0] = c[0]; best[1] = c[1]; best[2] = c[2]; }
    }
    out[0] = best[0]; out[1] = best[1]; out[2] = best[2];
}

static void populate_m7_shared(RendererM7Frame *m, const M7Band *band, const M7View *v) {
    Ppu *ppu = s_snes->ppu;
    m->cols = v->cols;
    m->lines = v->lines;
    m->cam[0] = band->cam[0];     m->cam[1] = band->cam[1];
    m->fwd[0] = band->fwd[0];     m->fwd[1] = band->fwd[1];
    m->right[0] = band->right[0]; m->right[1] = band->right[1];
    m->focal = band->focal;
    m->height = band->height;
    m->horizon = band->horizon;
    m->outside = !ppu->m7largeField ? 0 : (ppu->m7charFill ? 2 : 1);
    for (int i = 0; i < 128 * 128; i++)
        m->tilemap[i] = (uint8_t)(s_m7_override && s_m7_override[i] != 0xFFFF ? s_m7_override[i]
                                                                               : ppu->vram[i] & 0xFF);
    for (int t = 0; t < 256; t++)
        for (int py = 0; py < 8; py++)
            for (int px = 0; px < 8; px++)
                m->chars[((t >> 4) * 8 + py) * 128 + (t & 15) * 8 + px] =
                    (uint8_t)(ppu->vram[(t * 64 + py * 8 + px) & 0x7FFF] >> 8);
    int bright = ppu_getM7Lines(ppu)[(band->line0 + band->line1) / 2 - 1].brightness;
    for (int i = 0; i < 256; i++) {
        uint16_t c = ppu->cgram[i];
        int r = c & 31, g = (c >> 5) & 31, b = (c >> 10) & 31;
        m->palette[i * 4 + 0] = (uint8_t)(((r << 3) | (r >> 2)) * bright / 15);
        m->palette[i * 4 + 1] = (uint8_t)(((g << 3) | (g >> 2)) * bright / 15);
        m->palette[i * 4 + 2] = (uint8_t)(((b << 3) | (b >> 2)) * bright / 15);
        m->palette[i * 4 + 3] = 255;
    }
}

static void decide_layout(const uint8_t *pix, int width, int row0, int rows_per_line) {
    M7View *v = &s_view;
    v->layout = M7_LAYOUT_NATIVE;
    v->line_offset = 0;
    v->top_skip = 0;
    if (!is_in_active_race(s_snes) || v->nbands == 0) return;

    /* Check 2-player vertical side-by-side layout */
    if (v->nbands >= 2 && v->band[0].chase && v->band[1].chase &&
        v->band[0].rms_line <= 2.5f && v->band[1].rms_line <= 2.5f) {
        if (menu_overlay_get_2p_split() != 0) return;

        const M7Band *b0 = &v->band[0];
        const M7Band *b1 = &v->band[1];
        int p1_first = 1;
        int p2_first = b0->line1 + 4;
        if (p2_first > b1->line0) p2_first = b1->line0;

        int shift0 = (int)(0.30f * v->lines - b0->horizon + 0.5f);
        if (shift0 < 0) shift0 = 0;
        if (shift0 > v->lines - 40 - b0->line1) shift0 = v->lines - 40 - b0->line1;

        int shift1 = (int)(0.30f * v->lines - b1->horizon + 0.5f);
        if (p2_first + shift1 < 0) shift1 = -p2_first;
        if (b1->line1 + shift1 > v->lines - 40) shift1 = (v->lines - 40) - b1->line1;

        v->layout = M7_LAYOUT_SPLIT_VERT;
        v->line_offset = shift0;

        RendererM7SplitFrame *sf = &s_m7split;
        populate_m7_shared(&sf->base, b0, v);
        int cols = width / 2;
        dominant_sky(pix, width, row0, rows_per_line, cols, p1_first + 2, sf->base.sky);
        dominant_sky(pix, width, row0, rows_per_line, cols, p2_first + 2, sf->p2_sky);

        sf->base.line_offset = shift0;
        sf->base.band_first  = p1_first;
        sf->base.band_last   = b0->line1;
        sf->p1_first  = p1_first;
        sf->p1_last   = b0->line1;
        sf->p1_offset = shift0;

        sf->p2_first  = p2_first;
        sf->p2_last   = b1->line1;
        sf->p2_offset = shift1;
        sf->p2_cam[0]   = b1->cam[0];   sf->p2_cam[1]   = b1->cam[1];
        sf->p2_fwd[0]   = b1->fwd[0];   sf->p2_fwd[1]   = b1->fwd[1];
        sf->p2_right[0] = b1->right[0]; sf->p2_right[1] = b1->right[1];
        sf->p2_focal    = b1->focal;
        sf->p2_height   = b1->height;
        sf->p2_horizon  = b1->horizon;
        return;
    }

    if (!menu_overlay_get_fullscreen_m7()) return;
    const M7Band *top = &v->band[0];
    if (!top->chase || top->line0 > 48 || top->rms_line > 2.5f) return;
    for (int i = 1; i < v->nbands; i++) if (v->band[i].chase) return;
    if (top->line1 > v->lines * 2 / 3) return;

    int cols = width / 2;
    int ext = (cols - 256) / 2;
    int skip = 0;
    for (int line = 1; line <= 8; line++) {
        bool black = true;
        for (int x = ext; x < ext + 256 && black; x += 4) {
            float c[3];
            if (!hud_pixel(cols, x, line, c))
                frame_pixel(pix, width, row0, rows_per_line, x, line, c);
            if (c[0] + c[1] + c[2] > 0.03f) black = false;
        }
        if (!black) break;
        skip++;
    }

    int shift = (int)(0.30f * v->lines - top->horizon + 0.5f);
    if (shift > v->lines - 40 - top->line1) shift = v->lines - 40 - top->line1;
    if (shift < 0) shift = 0;

    float best[3] = { 0, 0, 0 };
    dominant_sky(pix, width, row0, rows_per_line, cols, skip + 1, best);

    v->layout = M7_LAYOUT_FULLSCREEN;
    v->line_offset = shift;
    v->top_skip = skip;
    v->sky[0] = best[0]; v->sky[1] = best[1]; v->sky[2] = best[2];
    for (int i = 0; i < v->nbands; i++) {
        v->band[i].draw_line0 = 1;
        v->band[i].draw_line1 = 0;
    }
    v->band[0].draw_line0 = top->line0 + shift;
    v->band[0].draw_line1 = v->lines;

    RendererM7Frame *m = &s_m7frame;
    populate_m7_shared(m, top, v);
    m->line_offset = shift;
    m->band_first = skip + 1;
    m->band_last = (top->line0 > m->band_first) ? (top->line0 - 1) : (m->band_first - 1);
    m->sky[0] = best[0]; m->sky[1] = best[1]; m->sky[2] = best[2];
}

static void submit_video(void) {
    m7view_solve(&s_view, ppu_getM7Lines(s_snes->ppu), 256 + 2 * s_snes->ppu->wideExt,
                 s_snes->ppu->frameOverscan ? 239 : 224);
    const uint8_t *pix;
    int width, row0, rows, rows_per_line;
    if (s_snes->ppu->wideExt > 0) {
        rows = ppu_putPixelsWide(s_snes->ppu, s_wide_buf);
        pix = s_wide_buf;
        width = (256 + 2 * s_snes->ppu->wideExt) * 2;
        row0 = 0;
        rows_per_line = 1;
    } else {
        int rx, ry, rw;
        snesrecomp_active_video_rect(&rx, &ry, &rw, &rows);
        pix = s_pixel_buf;
        width = SNES_RENDER_WIDTH;
        row0 = ry;
        rows_per_line = 2;
    }
    decide_layout(pix, width, row0, rows_per_line);
    if (s_view.layout == M7_LAYOUT_SPLIT_VERT) {
        renderer_set_m7_split_frame(&s_m7split);
    } else if (s_view.layout == M7_LAYOUT_FULLSCREEN) {
        renderer_set_m7_frame(&s_m7frame);
    } else {
        renderer_set_m7_frame(NULL);
    }
    collect_hud(width / 2);
    collect_above(width / 2);
    collect_sprites(width / 2);
    platform_submit_frame(pix, width, row0, rows);
}

const M7View *snesrecomp_m7_view(void) { return &s_view; }
bool snesrecomp_poll(void) { return platform_poll_events(); }
int  snesrecomp_ticks_due(void) { return platform_ticks_due(); }
void snesrecomp_present(void) { platform_present(); }

bool snesrecomp_begin_frame(void) {
    recomp_input_update();
    if (s_snes) snes_doAutoJoypad(s_snes);
    return true;
}

void snesrecomp_end_frame(void) {
    if (!s_snes) return;
    apply_widescreen();
    apply_hud();
    apply_above();
    apply_track_layers();
    if (s_preframe) s_preframe(s_preframe_user);
    ppu_handleFrameStart(s_snes->ppu);
    s_snes->input2->scopeLatched = false;
    if (s_snes->dma) dma_hdmaInitFrame(s_snes->dma);
    for (int line = 1; line <= 224; line++) {
        if (s_snes->dma) dma_hdmaRunLine(s_snes->dma);
        ppu_runLine(s_snes->ppu, line);
    }
    ppu_handleVblank(s_snes->ppu);
    snes_setPixels(s_snes, s_pixel_buf);
    apu_runCycles(s_snes->apu, frame_samples() * 32);
    int audio_n = drain_audio();
    submit_video();
    platform_queue_audio(s_audio_buf, audio_n);
}

void snesrecomp_netplay_share(void *data, int size) { (void)data; (void)size; }

static SnesInputFilter s_input_filter = NULL;
static void           *s_input_filter_user = NULL;

void snesrecomp_set_input_filter(SnesInputFilter fn, void *user) {
    s_input_filter = fn;
    s_input_filter_user = user;
}

bool snesrecomp_realframe_begin(void) {
    recomp_input_update();
    if (s_input_filter) s_input_filter(s_input_filter_user);
    return true;
}

void snesrecomp_realframe_end(void) {
    if (!s_snes) return;
    apply_widescreen();
    apply_hud();
    apply_above();
    apply_track_layers();
    if (s_preframe) s_preframe(s_preframe_user);
#ifdef __SWITCH__
    bool prof = platform_switch_prof_active();
    g_snesProfActive = prof;
    u64 t_snes0 = prof ? armTicksToNs(armGetSystemTick()) : 0;
#else
    g_snesProfActive = false;
#endif
    snes_runFrame(s_snes);
#ifdef __SWITCH__
    if (prof) {
        u64 snes_ns = armTicksToNs(armGetSystemTick()) - t_snes0;
        u64 sub_sum = g_snesProfPpuNs + g_snesProfApuNs + g_snesProfOtherNs;
        u64 cpu_ns = (snes_ns > sub_sum) ? (snes_ns - sub_sum) : 0;
        platform_switch_set_last_snes_run_ns(snes_ns);
        platform_switch_record_snes_sub_ns(cpu_ns, g_snesProfPpuNs, g_snesProfApuNs, g_snesProfOtherNs);
        platform_switch_record_ppu_sub_ns(g_snesProfPpuBgNs, g_snesProfPpuObjNs, g_snesProfPpuM7Ns);
    }
#endif
    if (s_snes->ppu->wideExt == 0) {
        snes_setPixels(s_snes, s_pixel_buf);
    }
    int audio_n = drain_audio();
    submit_video();
    platform_queue_audio(s_audio_buf, audio_n);
}

void snesrecomp_reset(void) {
    if (s_snes) snes_reset(s_snes, true);
    s_dsp_read_valid = false;
    s_state_epoch++;
}

bool snesrecomp_save_state(const char *path) {
    if (!s_snes || !path) return false;
    uint8_t *buf = (uint8_t *)malloc(1 << 20);
    if (!buf) return false;
    int size = snes_saveState(s_snes, buf);
    bool ok = false;
    if (size > 0) {
        FILE *f = fopen(path, "wb");
        if (f) { ok = (int)fwrite(buf, 1, (size_t)size, f) == size; fclose(f); }
    }
    free(buf);
    return ok;
}

bool snesrecomp_load_state(const char *path) {
    if (!s_snes || !path) return false;
    FILE *f = fopen(path, "rb");
    if (!f) return false;
    fseek(f, 0, SEEK_END); long sz = ftell(f); fseek(f, 0, SEEK_SET);
    bool ok = false;
    if (sz > 0) {
        uint8_t *buf = (uint8_t *)malloc((size_t)sz);
        if (buf && fread(buf, 1, (size_t)sz, f) == (size_t)sz)
            ok = snes_loadState(s_snes, buf, (int)sz);
        free(buf);
    }
    fclose(f);
    if (ok) { s_dsp_read_valid = false; s_state_epoch++; }
    return ok;
}

uint32_t snesrecomp_wram_checksum(void) {
    if (!s_snes) return 0;
    uint32_t h = 2166136261u;
    for (int i = 0; i < 0x20000; i++) { h ^= s_snes->ram[i]; h *= 16777619u; }
    return h;
}

void snesrecomp_active_video_rect(int *x, int *y, int *w, int *h) {
    *x = 0;
    *w = 512;
    if (s_snes && s_snes->ppu && s_snes->ppu->frameOverscan) {
        *y = 4;  *h = 470;
    } else {
        *y = 16; *h = 448;
    }
}

void snesrecomp_dump_m7(const char *filepath) { (void)filepath; }
void snesrecomp_dump_oam(const char *filepath) { (void)filepath; }
void snesrecomp_dump_ppu(const char *filepath) { (void)filepath; }
void snesrecomp_trigger_vblank(void) {
    if (!s_snes) return;
    s_snes->inVblank = true;
    s_snes->inNmi = true;
}
const uint8_t *snesrecomp_get_framebuffer(void) { return s_pixel_buf; }

void snesrecomp_shutdown(void) {
    mp_shutdown();
    platform_shutdown();
    if (s_snes) {
        snes_free(s_snes);
        s_snes = NULL;
    }
}
