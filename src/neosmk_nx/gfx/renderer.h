#ifndef SNESRECOMP_GFX_RENDERER_H
#define SNESRECOMP_GFX_RENDERER_H

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define SMK_INTERNAL_W 640
#define SMK_INTERNAL_H 480
#define SMK_INTERNAL_MAX_W 960

enum {
    SMK_FILTER_NEAREST = 0,
    SMK_FILTER_LINEAR  = 1,
    SMK_FILTER_SHARP   = 2,
};

typedef struct {
    int filter;
    int fxaa;
    int scanlines;
} RendererSettings;

bool renderer_init(void);
void renderer_shutdown(void);

void renderer_upload_snes(const uint8_t *fb, int width, int y, int h);
void renderer_get_internal_size(int *w, int *h);

typedef struct {
    int     cols, lines;
    int     line_offset;
    int     band_first, band_last;
    float   sky[3];
    float   cam[2], fwd[2], right[2], focal, height, horizon;
    int     outside;
    uint8_t tilemap[128 * 128];
    uint8_t chars[128 * 128];
    uint8_t palette[256 * 4];
} RendererM7Frame;

/* Extended descriptor for 2-player vertical side-by-side split screen */
typedef struct {
    RendererM7Frame base;          /* shared VRAM/chars/palette/outside + P1 cam */
    int             p1_first, p1_last, p1_offset;
    int             p2_first, p2_last, p2_offset;
    float           p2_sky[3];
    float           p2_cam[2], p2_fwd[2], p2_right[2], p2_focal, p2_height, p2_horizon;
} RendererM7SplitFrame;

void renderer_set_m7_frame(const RendererM7Frame *f);
void renderer_set_m7_split_frame(const RendererM7SplitFrame *sf);

#define RENDERER_ABOVE_MAX 64
void renderer_set_above(const uint8_t *pixels, int cols, int lines);

typedef struct {
    int   line0, line1;
    float horizon;
    float focal_height;
} RendererSpriteBand;

void renderer_set_sprites(const uint8_t *pixels, int cols, int lines, int line_offset,
                          const RendererSpriteBand *bands, int nbands);
void renderer_draw_sprites(void);
void renderer_set_sprite_front_box(int band, float x0, float y0, float x1, float y1, float bottom);

void renderer_set_hud(const uint8_t *pixels, int cols, int lines);
unsigned renderer_hud_texture(int *cols, int *lines);

/* Upload optional Switch RGBA8888 UI overlay (QoL menu / FPS HUD / missing-ROM screen). */
void renderer_set_ui_overlay(const uint32_t *rgba, int w, int h, uint32_t gen);

/* Query nanoseconds spent in GL scene/output passes vs UI overlay during last draw. */
void renderer_get_last_timings_ns(uint64_t *gl_render_ns, uint64_t *ui_overlay_ns);

void renderer_draw(int out_w, int out_h, int top_inset,
                   float bar_r, float bar_g, float bar_b,
                   const RendererSettings *s);

#ifdef __cplusplus
}
#endif

#endif /* SNESRECOMP_GFX_RENDERER_H */
