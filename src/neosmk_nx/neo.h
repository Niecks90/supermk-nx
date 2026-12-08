/*
 * neo.h — NeoSMK layer with Switch 2P Vertical Split-Screen band filter support.
 */
#ifndef NEOSMK_NEO_H
#define NEOSMK_NEO_H

#include <stdbool.h>
#include <stdint.h>

#include "smk_ram.h"

#include <snesrecomp/m7view.h>
#include <snesrecomp/scene3d.h>

extern int scene3d_get_band_filter(void);

typedef struct {
    float    x, y;
    float    vx, vy;
    float    heading;
    uint16_t heading_raw;
    int      character;
    float    speed;
} NeoRacer;

typedef struct {
    bool     in_race;
    NeoRacer racer[SMK_RACER_COUNT];
} NeoWorld;

extern const float neo_char_color[8][3];

void neo_world_read(NeoWorld *w);
void neo_register_options(void);
void neo_tick(void);
void neo_gameplay_register_options(void);
void neo_gameplay_spark_state(int player, int *stage, int *dir, int *boosting);

static inline bool neo_band_lines(const M7View *v, const M7Band *b, int overhang,
                                  int *l0, int *l1) {
    int idx = (int)(b - v->band);
    int filter = scene3d_get_band_filter();
    if (filter == 99) return false;
    if (filter >= 0 && filter != idx) return false;

    if (v->layout == M7_LAYOUT_SPLIT_VERT) {
        *l0 = 1;
        *l1 = v->lines;
        return *l1 >= *l0;
    }
    if (v->layout == M7_LAYOUT_FULLSCREEN) *l0 = v->top_skip + 1 + v->line_offset;
    else if (idx <= 0) *l0 = 1;
    else {
        *l0 = b->draw_line0 - 40;
        if (*l0 <= v->band[idx - 1].line1) *l0 = v->band[idx - 1].line1 + 1;
    }
    if (*l0 > b->draw_line0) *l0 = b->draw_line0;
    *l1 = b->draw_line1 + (v->layout == M7_LAYOUT_NATIVE ? overhang : 0);
    if (*l1 > v->lines) *l1 = v->lines;
    return *l1 >= *l0;
}

void neo_itembox_draw(const Scene3DFrame *f, const M7View *v, float time_s);
void neo_minimap_draw(const Scene3DFrame *f, const M7View *v, const NeoWorld *w,
                      float right, float bottom, float max_h);

void neo_track_register_options(void);
void neo_track_update(bool in_race);
void neo_track_draw(const Scene3DFrame *f, const M7View *v, const NeoWorld *w, float time_s);
bool neo_track_coins_enabled(void);
bool neo_track_walls_enabled(void);
bool neo_track_hides_panels(void);
void neo_overlay_sync(bool in_race);

void neo_pipes_register_options(void);
void neo_pipes_install(void);
void neo_pipes_draw(const Scene3DFrame *f, const M7View *v, const NeoWorld *w);
bool neo_pipes_is_3d(void);

void neo_karts_draw(const Scene3DFrame *f, const M7View *v, const NeoWorld *w);
bool neo_karts_sprite_box(float col, float line, float px_per_unit, float box[4], float *bottom);

typedef struct {
    const Scene3DTex *tex;
    float uv0[2], uv1[2];
    float x, y, z, world_w, world_h, depth;
    bool  shadow;
    float shadow_r;
} NeoBill2D;

int neo_karts_collect_2d(const M7View *v, const NeoWorld *w, NeoBill2D *out, int max_out);
int neo_pipes_collect_2d(const M7View *v, NeoBill2D *out, int max_out);

void neo_items_tick(bool enabled, int frame);
void neo_items_draw_hud(float x, float y, float px_w, float px_h);

void neo_install(void);

#endif /* NEOSMK_NEO_H */
