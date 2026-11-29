/*
 * neo_minimap_nx.c — Mario Kart 8-style circuit minimap for Switch (1P & 2P).
 *
 * Supports:
 * - Corner selection: Bottom-Right (0), Top-Right (1), Bottom-Left (2), Off (3)
 * - Opacity selection: 50%, 75%, 100%
 * - 1P Fullscreen races & 2P Split-Screen races (highlighting both P1 & P2)
 */
#include "neo.h"

#include <snesrecomp/bus.h>
#include <snesrecomp/menu_overlay.h>
#include <snesrecomp/snesrecomp.h>
#include <math.h>
#include <string.h>

static Scene3DTex *s_mask_tex = NULL;
static uint8_t     s_mask[128 * 128];
static uint8_t     s_uploaded[128 * 128];
static bool        s_have_upload = false;
static int         s_bx0, s_by0, s_bx1, s_by1;

static bool is_track(uint8_t behaviour) {
    return (behaviour & 0xF0) == 0x40 || (behaviour & 0xF0) == 0x10;
}

static bool build_mask(void) {
    int x0 = 128, y0 = 128, x1 = -1, y1 = -1, n = 0;
    for (int ty = 0; ty < 128; ty++) {
        for (int tx = 0; tx < 128; tx++) {
            uint8_t tile = (uint8_t)snesrecomp_read_vram((uint16_t)(ty * 128 + tx));
            bool t = is_track(bus_wram_read8(SMK_RAM_TILE_BEHAVIOUR + tile));
            s_mask[ty * 128 + tx] = t ? 255 : 0;
            if (!t) continue;
            n++;
            if (tx < x0) x0 = tx;
            if (tx > x1) x1 = tx;
            if (ty < y0) y0 = ty;
            if (ty > y1) y1 = ty;
        }
    }
    if (n < 64) return false;
    s_bx0 = x0 - 2; s_by0 = y0 - 2; s_bx1 = x1 + 3; s_by1 = y1 + 3;
    return true;
}

static bool is_2p_race(const M7View *v) {
    int chase = 0;
    for (int i = 0; i < v->nbands; i++) {
        if (v->band[i].chase) chase++;
    }
    return chase >= 2;
}

void neo_minimap_draw(const Scene3DFrame *f, const M7View *v, const NeoWorld *w,
                      float right, float bottom, float max_h) {
    int pos = menu_overlay_get_minimap_pos();
    if (pos == 3) return; /* Off */

    bool two_p = is_2p_race(v);
    if (v->layout != M7_LAYOUT_FULLSCREEN && v->layout != M7_LAYOUT_SPLIT_VERT && !two_p) return;
    if (!build_mask()) return;

    if (!s_mask_tex) s_mask_tex = scene3d_tex_r8(128, 128);
    if (!s_have_upload || memcmp(s_mask, s_uploaded, sizeof(s_mask)) != 0) {
        scene3d_tex_update(s_mask_tex, s_mask);
        memcpy(s_uploaded, s_mask, sizeof(s_mask));
        s_have_upload = true;
    }

    float tw = (float)f->target_w, th = (float)f->target_h;
    float h = max_h;
    if (h < th * 0.10f) return;
    float bw = (float)(s_bx1 - s_bx0), bh = (float)(s_by1 - s_by0);
    float wpx = h * bw / bh;
    float max_w = two_p ? (tw * 0.24f) : (tw * 0.32f);
    if (wpx > max_w) { h *= max_w / wpx; wpx = max_w; }

    float m = th * 0.03f;
    float x, y;
    if (v->layout == M7_LAYOUT_SPLIT_VERT) {
        if (pos == 1) { /* Top-Right or top-center */
            x = tw - m - wpx;
            y = m;
        } else if (pos == 2) {
            x = m;
            y = th - m - h;
        } else { /* Bottom-Right default -> compact center seam bottom */
            x = (tw - wpx) * 0.5f;
            y = th - m - h;
        }
    } else if (two_p) {
        /* 2P Horizontal: right-edge vertically centered on divider by default */
        if (pos == 1) {
            x = tw - m - wpx;
            y = m;
        } else if (pos == 2) {
            x = m;
            y = (th - h) * 0.5f;
        } else {
            x = tw - m - wpx;
            y = (th - h) * 0.5f;
        }
    } else {
        if (pos == 1) { /* Top-Right (below timer) */
            x = tw - m - wpx;
            y = m + th * 0.12f;
        } else if (pos == 2) { /* Bottom-Left (above lives/coins) */
            x = m;
            y = th - m - th * 0.14f - h;
        } else { /* Bottom-Right (above position numeral) */
            x = right - wpx;
            y = bottom - h;
        }
    }

    float opacity = menu_overlay_get_minimap_opacity();
    scene3d_ui_begin(f);
    float fill[4] = { 0.97f, 0.97f, 0.99f, 0.88f * opacity };
    float edge[4] = { 0.10f, 0.11f, 0.16f, 0.80f * opacity };
    float uv0[2] = { s_bx0 / 128.0f, s_by0 / 128.0f };
    float uv1[2] = { s_bx1 / 128.0f, s_by1 / 128.0f };
    scene3d_ui_mask(s_mask_tex, x, y, wpx, h, uv0, uv1, fill, edge);

    static float last_x[SMK_RACER_COUNT], last_y[SMK_RACER_COUNT];
    static bool moved[SMK_RACER_COUNT], any_moved = false;
    static uint32_t epoch = 0xFFFFFFFFu;
    static uint8_t tile_sig = 0;
    uint8_t sig = (uint8_t)(s_bx0 * 7 + s_by0 * 13 + s_bx1 * 3 + s_by1);
    if (epoch != snesrecomp_state_epoch() || sig != tile_sig) {
        epoch = snesrecomp_state_epoch();
        tile_sig = sig;
        memset(moved, 0, sizeof(moved));
        any_moved = false;
        for (int i = 0; i < SMK_RACER_COUNT; i++) { last_x[i] = w->racer[i].x; last_y[i] = w->racer[i].y; }
    }
    for (int i = 0; i < SMK_RACER_COUNT; i++) {
        if (fabsf(w->racer[i].x - last_x[i]) + fabsf(w->racer[i].y - last_y[i]) > 4.0f) {
            moved[i] = true;
            any_moved = true;
        }
    }

    float sx = wpx / (bw * 8.0f), sy = h / (bh * 8.0f);
    for (int pass = 0; pass < 2; pass++) {
        for (int i = SMK_RACER_COUNT - 1; i >= 0; i--) {
            bool is_p1 = (i == 0);
            bool is_p2 = two_p && (i == 1);
            bool player = is_p1 || is_p2;
            if ((pass == 1) != player) continue;
            const NeoRacer *r = &w->racer[i];
            if (!player) {
                const NeoRacer *p0 = &w->racer[0];
                bool on_grid = !any_moved && fabsf(r->x - p0->x) + fabsf(r->y - p0->y) < 220.0f;
                if (!moved[i] && !on_grid) continue;
            }
            float cx = x + (r->x - s_bx0 * 8.0f) * sx;
            float cy = y + (r->y - s_by0 * 8.0f) * sy;
            const float *c = neo_char_color[r->character];
            float alpha = opacity < 0.7f ? 0.85f : 1.0f;
            float col[4] = { c[0], c[1], c[2], alpha };
            float ring_cpu[4] = { 0.08f, 0.08f, 0.10f, 0.95f * alpha };
            float ring_p1[4]  = { 1.0f,  1.0f,  1.0f,  1.0f * alpha };
            float ring_p2[4]  = { 0.25f, 0.92f, 1.0f,  1.0f * alpha };
            const float *ring = is_p1 ? ring_p1 : (is_p2 ? ring_p2 : ring_cpu);
            float rad = th * (player ? 0.024f : 0.016f);
            scene3d_ui_disc(cx, cy, rad, col, ring, player ? 2.5f : 1.5f);
        }
    }
    scene3d_ui_end();
}
