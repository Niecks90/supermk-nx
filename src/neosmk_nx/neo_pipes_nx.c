/*
 * neo_pipes.c — Mario Kart 64-style 3D warp pipes instead of SMK's pipe sprites.
 *
 * Pipes are track objects: SMK keeps the ones near the player in its object
 * slots (WRAM $1800 + n * $80, X at +$18, Y at +$1C like the racers), all run
 * by the same handler (+$04 = $E4E7). Each is drawn as a 3D pipe coloured
 * from the track's own pipe sprite (green, or copper on some tracks), and
 * before every frame the pipe's sprites (the palette learnt from sprites on
 * the pipes' projected positions) are hidden from the picture. Presentation only.
 */
#include "neo.h"

#include <snesrecomp/bus.h>
#include <snesrecomp/menu_overlay.h>
#include <snesrecomp/snesrecomp.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>

#define SMK_RAM_OBJECTS     0x1800
#define SMK_OBJ_STRIDE      0x80
#define SMK_OBJ_SLOTS       8
#define SMK_OBJ_HANDLER     0x04
#define SMK_OBJ_X           0x18
#define SMK_OBJ_Y           0x1C
#define SMK_PIPE_HANDLER    0xE4E7

#define PIPE_RADIUS   3.6f      /* world units (a kart is ~7) */
#define PIPE_HEIGHT   8.0f
#define RIM_RADIUS    4.4f
#define RIM_HEIGHT    2.6f
#define PIPE_CAP      48

static int s_pipes3d = 0;

typedef struct { float x, y; } Pipe;
static Pipe s_pipe[SMK_OBJ_SLOTS];
static int  s_npipes = 0;
static Scene3DMesh *s_mesh = NULL;

typedef struct {
    bool  valid;
    float px, py;
    int   w, h;
    float world_w, world_h;
    float dx, z;
    int   age;
} PipeCap;

static PipeCap     s_pcap[SMK_OBJ_SLOTS];
static uint8_t     s_patlas[PIPE_CAP * SMK_OBJ_SLOTS * PIPE_CAP * 4];
static Scene3DTex *s_ptex = NULL;
static bool        s_pdirty = false;

/* Pipe colours (body, rim, opening), sampled from the track's pipe sprite:
 * green on Mario Circuit, other tracks have their own. */
static float s_col[3][3] = { { 0.10f, 0.62f, 0.16f }, { 0.16f, 0.80f, 0.22f }, { 0.01f, 0.12f, 0.03f } };
static bool  s_col_sampled = false;
static bool  s_mesh_dirty = false;

static float lum(const float c[3]) { return 0.299f * c[0] + 0.587f * c[1] + 0.114f * c[2]; }

/* Colours of a pipe sprite: its three most used visible colours, darkest =
 * the opening, middle = body, brightest = rim. */
static void sample_colours(const SnesOamEntry *e) {
    int count[16] = { 0 };
    for (int y = 0; y < e->size; y++)
        for (int x = 0; x < e->size; x++) count[snesrecomp_obj_pixel(e->tile, x, y)]++;
    float c[16][3];
    int idx[3] = { -1, -1, -1 };
    for (int i = 1; i < 16; i++) {
        uint16_t v = snesrecomp_read_cgram((uint8_t)(128 + e->palette * 16 + i));
        c[i][0] = (v & 31) / 31.0f; c[i][1] = ((v >> 5) & 31) / 31.0f; c[i][2] = ((v >> 10) & 31) / 31.0f;
        if (count[i] == 0 || lum(c[i]) < 0.04f) continue;          /* unused / outline */
        for (int k = 0; k < 3; k++) {
            if (idx[k] < 0 || count[i] > count[idx[k]]) {
                for (int m = 2; m > k; m--) idx[m] = idx[m - 1];
                idx[k] = i;
                break;
            }
        }
    }
    if (idx[0] < 0) return;
    if (idx[1] < 0) idx[1] = idx[0];
    if (idx[2] < 0) idx[2] = idx[1];
    /* sort the three by brightness */
    for (int a = 0; a < 3; a++)
        for (int b = a + 1; b < 3; b++)
            if (lum(c[idx[b]]) < lum(c[idx[a]])) { int t = idx[a]; idx[a] = idx[b]; idx[b] = t; }
    float body[3], rim[3], hole[3];
    for (int k = 0; k < 3; k++) {
        body[k] = c[idx[1]][k];
        rim[k] = c[idx[2]][k];
        hole[k] = c[idx[0]][k] * 0.35f;
    }
    bool changed = false;
    for (int k = 0; k < 3; k++)
        changed |= fabsf(body[k] - s_col[0][k]) > 0.02f || fabsf(rim[k] - s_col[1][k]) > 0.02f;
    memcpy(s_col[0], body, sizeof(body));
    memcpy(s_col[1], rim, sizeof(rim));
    memcpy(s_col[2], hole, sizeof(hole));
    if (changed) s_mesh_dirty = true;
    s_col_sampled = true;
}

static void read_pipes(void) {
    s_npipes = 0;
    for (int i = 0; i < SMK_OBJ_SLOTS; i++) {
        uint32_t o = SMK_RAM_OBJECTS + (uint32_t)i * SMK_OBJ_STRIDE;
        if (bus_wram_read16(o + SMK_OBJ_HANDLER) != SMK_PIPE_HANDLER) continue;
        uint16_t x = bus_wram_read16(o + SMK_OBJ_X), y = bus_wram_read16(o + SMK_OBJ_Y);
        if (x >= 1024 || y >= 1024) continue;
        s_pipe[s_npipes].x = x;
        s_pipe[s_npipes].y = y;
        s_npipes++;
    }
}

/* Before a frame: hide the sprites of pipes drawn in 3D. A pipe sprite is a
 * palette-7 sprite standing on (or stacked above) a pipe's projected base. */
/* Sprite palette the track draws its pipes with (-1 = not known yet): the
 * palette most often found on sprites standing on the pipes' positions. */
static int s_pipe_pal = -1;
static int s_pal_votes[8];
/* Tile numbers the pipe sprites use (learnt from sprites on the pipes'
 * positions): hidden wherever they are drawn, so a fast camera turn (a crash
 * spin) can't let a frame of the flat pipe through. */
static uint8_t s_pipe_tile[512];

static void preframe(void *user) {
    (void)user;
    bool in_race = bus_wram_read16(SMK_RAM_GAME_STATE) == 0x0002;
    if (!in_race) {
        s_npipes = 0;
        s_col_sampled = false;           /* the next track samples again */
        s_pipe_pal = -1;
        memset(s_pal_votes, 0, sizeof(s_pal_votes));
        memset(s_pipe_tile, 0, sizeof(s_pipe_tile));
        memset(s_pcap, 0, sizeof(s_pcap));
        snesrecomp_set_obj_hide(NULL);
        return;
    }
    if (!s_pipes3d) {
        read_pipes();
        snesrecomp_set_obj_hide(NULL);
        return;
    }
    read_pipes();
    uint8_t hide[16] = { 0 };
    SnesOamEntry best;
    int best_size = 0;
    const M7View *v = snesrecomp_m7_view();
    int ext = (v->cols - 256) / 2;
    int off = v->layout == M7_LAYOUT_FULLSCREEN ? v->line_offset : 0;
    for (int bi = 0; bi < v->nbands; bi++) {
        const M7Band *b = &v->band[bi];
        if (!b->chase) continue;
        for (int p = 0; p < s_npipes; p++) {
            float col, line;
            if (!m7view_project(v, b, s_pipe[p].x, s_pipe[p].y, 0.0f, &col, &line)) continue;
            float sx = col - ext;           /* screen x as OAM counts it */
            float base = line + 0.5f - off; /* scanline under the pipe's base */
            if (base < b->line0 - 2) continue;   /* close pipes: SMK still draws their top */
            for (int n = 28; n < 120; n++) {     /* track objects (not the HUD / Lakitu) */
                SnesOamEntry e;
                snesrecomp_read_oam(n, &e);
                if (e.y >= 224 || (s_pipe_pal >= 0 && e.palette != s_pipe_pal)) continue;
                float cx = e.x + e.size * 0.5f, bottom = (float)(e.y + e.size);
                /* sprites in the right widescreen extension have 9-bit x
                 * 256.. and read back as x - 512 */
                if (cx < -64.0f) cx += 512.0f;
                if (fabsf(cx - sx) > e.size * 0.5f + 8.0f) continue;
                if (bottom > base + 10.0f || bottom < base - 4.0f * e.size - 10.0f) continue;
                if (s_pipe_pal < 0) {          /* learning: a vote per matching sprite */
                    if (++s_pal_votes[e.palette] >= 24) s_pipe_pal = e.palette;
                    continue;
                }
                hide[n >> 3] |= (uint8_t)(1 << (n & 7));
                s_pipe_tile[e.tile & 511] = 1;
                if (e.size > best_size) { best = e; best_size = e.size; }
            }
        }
    }
    if (s_pipe_pal >= 0 && s_npipes > 0) {
        for (int n = 28; n < 120; n++) {
            SnesOamEntry e;
            snesrecomp_read_oam(n, &e);
            if (e.palette == s_pipe_pal && s_pipe_tile[e.tile & 511])
                hide[n >> 3] |= (uint8_t)(1 << (n & 7));
        }
    }
    snesrecomp_set_obj_hide(hide);
    /* colours from the nearest (largest) pipe sprite, once per track */
    if (!s_col_sampled && best_size >= 16) sample_colours(&best);
}

/* Tube along Z with caps, flat-shaded sides via per-vertex radial normals. */
static void tube(float *v, int *nv, uint16_t *ix, int *ni, float r, float z0, float z1,
                 const float side[3], const float top[3]) {
    enum { SEG = 16 };
    int base = *nv;
    for (int k = 0; k < SEG; k++) {
        float a = 6.2831853f * k / SEG, c = cosf(a), s = sinf(a);
        for (int h = 0; h < 2; h++) {
            float *o = v + (*nv) * 9;
            o[0] = r * c; o[1] = r * s; o[2] = h ? z1 : z0;
            o[3] = c; o[4] = s; o[5] = 0;
            o[6] = side[0]; o[7] = side[1]; o[8] = side[2];
            (*nv)++;
        }
    }
    for (int k = 0; k < SEG; k++) {
        int a0 = base + k * 2, a1 = a0 + 1, b0 = base + ((k + 1) % SEG) * 2, b1 = b0 + 1;
        ix[(*ni)++] = (uint16_t)a0; ix[(*ni)++] = (uint16_t)b0; ix[(*ni)++] = (uint16_t)b1;
        ix[(*ni)++] = (uint16_t)a0; ix[(*ni)++] = (uint16_t)b1; ix[(*ni)++] = (uint16_t)a1;
    }
    int centre = *nv;                   /* top cap */
    float *o = v + (*nv) * 9;
    o[0] = 0; o[1] = 0; o[2] = z1; o[3] = 0; o[4] = 0; o[5] = 1;
    o[6] = top[0]; o[7] = top[1]; o[8] = top[2];
    (*nv)++;
    for (int k = 0; k < SEG; k++) {
        float a = 6.2831853f * k / SEG;
        o = v + (*nv) * 9;
        o[0] = r * cosf(a); o[1] = r * sinf(a); o[2] = z1; o[3] = 0; o[4] = 0; o[5] = 1;
        o[6] = top[0]; o[7] = top[1]; o[8] = top[2];
        (*nv)++;
    }
    for (int k = 0; k < SEG; k++) {
        ix[(*ni)++] = (uint16_t)centre;
        ix[(*ni)++] = (uint16_t)(centre + 1 + k);
        ix[(*ni)++] = (uint16_t)(centre + 1 + (k + 1) % SEG);
    }
}

static void ensure_mesh(void) {
    if (s_mesh && !s_mesh_dirty) return;
    if (s_mesh) { scene3d_mesh_destroy(s_mesh); s_mesh = NULL; }
    s_mesh_dirty = false;
    static float v[200 * 9];
    static uint16_t ix[600];
    int nv = 0, ni = 0;
    const float *body = s_col[0], *rim = s_col[1], *hole = s_col[2];
    float rim_top[3] = { fminf(rim[0] * 1.08f, 1.0f), fminf(rim[1] * 1.08f, 1.0f), fminf(rim[2] * 1.08f, 1.0f) };
    tube(v, &nv, ix, &ni, PIPE_RADIUS, 0.0f, PIPE_HEIGHT, body, body);
    tube(v, &nv, ix, &ni, RIM_RADIUS, PIPE_HEIGHT, PIPE_HEIGHT + RIM_HEIGHT, rim, rim_top);
    tube(v, &nv, ix, &ni, RIM_RADIUS * 0.72f, PIPE_HEIGHT + RIM_HEIGHT, PIPE_HEIGHT + RIM_HEIGHT + 0.02f,
         hole, hole);                    /* the dark opening */
    s_mesh = scene3d_mesh_create(v, nv, ix, ni);
}

static bool capture_pipe(int slot, float px, float py, const uint8_t *spr, const uint8_t *oam,
                         int cols, int lines, float col, float line, float depth, float focal) {
    float px_per_unit = focal / depth;
    int r = (int)(6.0f * px_per_unit) + 6;
    if (r < 8) r = 8;
    if (r > PIPE_CAP / 2) r = PIPE_CAP / 2;
    int base = (int)floorf(line);
    int cx = (int)floorf(col);
    int sx0 = cx - r, sx1 = cx + r;
    int sy0 = base - 3 * r - 6, sy1 = base + 8;
    if (sx0 < 0) sx0 = 0;
    if (sy0 < 0) sy0 = 0;
    if (sx1 >= cols) sx1 = cols - 1;
    if (sy1 >= lines) sy1 = lines - 1;
    if (sx1 < sx0 || sy1 < sy0) return false;

    int ex0[129], ey0[129], ex1[129], ey1[129], ebot[129];
    for (int e = 0; e <= 128; e++) { ex0[e] = ey0[e] = 1 << 20; ex1[e] = ey1[e] = -1; ebot[e] = 0; }
    for (int y = sy0; y <= sy1; y++) {
        for (int x = sx0; x <= sx1; x++) {
            int i = y * cols + x;
            int e = oam[i];
            int bottom = spr[i * 4 + 3];
            if (e == 0 || e > 128 || bottom == 0 || bottom == 255) continue;
            if (x < ex0[e]) ex0[e] = x;
            if (x > ex1[e]) ex1[e] = x;
            if (y < ey0[e]) ey0[e] = y;
            if (y > ey1[e]) ey1[e] = y;
            if (bottom > ebot[e]) ebot[e] = bottom;
        }
    }
    int best = -1;
    float best_score = 1e9f;
    for (int e = 1; e <= 128; e++) {
        if (ex1[e] - ex0[e] < 5 || ey1[e] - ey0[e] < 5) continue;
        float e_cx = (ex0[e] + ex1[e] + 1) * 0.5f;
        float score = fabsf(e_cx - col) + fabsf((float)(ebot[e] - base));
        if (score < best_score && fabsf(e_cx - col) <= r && fabsf((float)(ebot[e] - base)) <= 12.0f) {
            best_score = score;
            best = e;
        }
    }
    if (best < 0) return false;

    float best_cx = (ex0[best] + ex1[best] + 1) * 0.5f;
    bool keep[129];
    memset(keep, 0, sizeof(keep));
    keep[best] = true;
    int bx0 = ex0[best], by0 = ey0[best], bx1 = ex1[best], by1 = ey1[best];
    for (int e = 1; e <= 128; e++) {
        if (e == best || ex1[e] - ex0[e] < 5) continue;
        float e_cx = (ex0[e] + ex1[e] + 1) * 0.5f;
        if (fabsf(e_cx - best_cx) <= 2.5f && ey1[e] <= ey0[best] + 4 && ey0[e] >= sy0) {
            keep[e] = true;
            if (ex0[e] < bx0) bx0 = ex0[e];
            if (ex1[e] > bx1) bx1 = ex1[e];
            if (ey0[e] < by0) by0 = ey0[e];
            if (ey1[e] > by1) by1 = ey1[e];
        }
    }
    int w = bx1 - bx0 + 1, h = by1 - by0 + 1;
    if (w < 6 || h < 6) return false;
    if (w > PIPE_CAP) w = PIPE_CAP;
    if (h > PIPE_CAP) h = PIPE_CAP;
    PipeCap *c = &s_pcap[slot];
    if (c->valid && w < c->w - 2) return true;
    for (int y = 0; y < PIPE_CAP; y++) {
        uint8_t *row = &s_patlas[(y * PIPE_CAP * SMK_OBJ_SLOTS + slot * PIPE_CAP) * 4];
        memset(row, 0, PIPE_CAP * 4);
        if (y >= h) continue;
        for (int x = 0; x < w; x++) {
            int i = (by0 + y) * cols + bx0 + x;
            const uint8_t *p = &spr[i * 4];
            int e = oam[i];
            bool mine = (e > 0 && e <= 128 && keep[e] && p[3] != 0 && p[3] != 255);
            row[x * 4 + 0] = p[0]; row[x * 4 + 1] = p[1]; row[x * 4 + 2] = p[2];
            row[x * 4 + 3] = mine ? 255 : 0;
        }
    }
    c->valid = true;
    c->px = px;
    c->py = py;
    c->w = w;
    c->h = h;
    c->world_w = w / px_per_unit;
    c->world_h = h / px_per_unit;
    c->z = by1 < base ? (base - by1) / px_per_unit : 0.0f;
    c->dx = ((bx0 + bx1 + 1) * 0.5f - col) / px_per_unit;
    c->age = 0;
    s_pdirty = true;
    return true;
}

bool neo_pipes_is_3d(void) { return s_pipes3d != 0; }

int neo_pipes_collect_2d(const M7View *v, NeoBill2D *out, int max_out) {
    if (s_pipes3d || v->layout != M7_LAYOUT_FULLSCREEN) {
        if (v->layout != M7_LAYOUT_FULLSCREEN) memset(s_pcap, 0, sizeof(s_pcap));
        return 0;
    }
    if (s_npipes == 0) return 0;
    int cols, lines;
    const uint8_t *spr = snesrecomp_sprite_layer(&cols, &lines);
    const uint8_t *oam = snesrecomp_sprite_layer_oam();
    const M7Band *b = &v->band[0];
    if (!spr || !oam || !b->chase) return 0;
    if (!s_ptex) s_ptex = scene3d_tex_rgba(PIPE_CAP * SMK_OBJ_SLOTS, PIPE_CAP);

    int ndraw = 0;
    for (int i = 0; i < s_npipes; i++) {
        PipeCap *c = &s_pcap[i];
        if (c->valid && (fabsf(s_pipe[i].x - c->px) > 1.0f || fabsf(s_pipe[i].y - c->py) > 1.0f)) {
            c->valid = false;
        }
        if (c->valid && ++c->age > 3600) c->valid = false;
        float col, line;
        if (!m7view_project(v, b, s_pipe[i].x, s_pipe[i].y, 0.0f, &col, &line)) continue;
        float depth = (s_pipe[i].x - b->cam[0]) * b->fwd[0] + (s_pipe[i].y - b->cam[1]) * b->fwd[1];
        float pic_line = line + 0.5f - v->line_offset;
        if (pic_line < b->line0 + 4) continue;
        if (pic_line <= b->line1 - 2) {
            if (col >= 0 && col < cols) {
                capture_pipe(i, s_pipe[i].x, s_pipe[i].y, spr, oam, cols, lines, col, pic_line, depth, b->focal);
            }
        } else if (c->valid && depth > M7VIEW_NEAR_Z + 0.25f && col >= -PIPE_CAP && col < cols + PIPE_CAP && ndraw < max_out) {
            NeoBill2D *dst = &out[ndraw++];
            dst->tex = s_ptex;
            dst->uv0[0] = (float)(i * PIPE_CAP) / (PIPE_CAP * SMK_OBJ_SLOTS);
            dst->uv0[1] = 0.0f;
            dst->uv1[0] = (float)(i * PIPE_CAP + c->w) / (PIPE_CAP * SMK_OBJ_SLOTS);
            dst->uv1[1] = (float)c->h / PIPE_CAP;
            dst->x = s_pipe[i].x + b->right[0] * c->dx;
            dst->y = s_pipe[i].y + b->right[1] * c->dx;
            dst->z = c->z;
            dst->world_w = c->world_w;
            dst->world_h = c->world_h;
            dst->depth = depth;
            dst->shadow = false;
            dst->shadow_r = 0.0f;
        }
    }
    if (s_pdirty && ndraw > 0) { scene3d_tex_update_rgba(s_ptex, s_patlas); s_pdirty = false; }
    return ndraw;
}

static void draw_pipes_2d(const Scene3DFrame *f, const M7View *v) {
    NeoBill2D list[SMK_OBJ_SLOTS];
    int ndraw = neo_pipes_collect_2d(v, list, SMK_OBJ_SLOTS);
    if (ndraw == 0) return;

    const M7Band *b = &v->band[0];
    static const float light[3] = { 0.35f, 0.55f, -1.0f };
    float clip[16];
    m7view_clip_matrix(v, b, M7VIEW_NEAR_Z, M7VIEW_FAR_Z, clip);
    int l0, l1;
    if (!neo_band_lines(v, b, 0, &l0, &l1)) return;
    scene3d_clip_lines(f, l0, l1);
    scene3d_begin(clip, light);
    float br = b->brightness;
    float tint[4] = { br, br, br, 1.0f };
    for (int k = 0; k < ndraw; k++) {
        const NeoBill2D *it = &list[k];
        scene3d_billboard(it->tex, it->uv0, it->uv1, it->x, it->y, it->z,
                          b->right, it->world_w, it->world_h, tint);
    }
    scene3d_end();
}

void neo_pipes_draw(const Scene3DFrame *f, const M7View *v, const NeoWorld *w) {
    (void)w;
    if (!s_pipes3d) {
        draw_pipes_2d(f, v);
        return;
    }
    if (s_npipes == 0 || s_pipe_pal < 0) return;
    ensure_mesh();
    static const float light[3] = { 0.35f, 0.55f, -1.0f };
    int nchase = 0;
    for (int bi = 0; bi < v->nbands; bi++) {
        const M7Band *b = &v->band[bi];
        if (!b->chase) continue;
        nchase++;
        int l0, l1;
        if (!neo_band_lines(v, b, 0, &l0, &l1)) continue;
        float clip[16];
        m7view_clip_matrix(v, b, M7VIEW_NEAR_Z, M7VIEW_FAR_Z, clip);
        scene3d_clip_lines(f, l0, l1);
        scene3d_begin(clip, light);
        float br = b->brightness;
        float tint[4] = { 1.15f * br, 1.15f * br, 1.15f * br, 1.0f };
        for (int i = 0; i < s_npipes; i++) {
            float dx = s_pipe[i].x - b->cam[0], dy = s_pipe[i].y - b->cam[1];
            if (dx * b->fwd[0] + dy * b->fwd[1] < M7VIEW_NEAR_Z + RIM_RADIUS) continue;
            scene3d_blob_shadow(s_pipe[i].x, s_pipe[i].y, RIM_RADIUS * 1.2f, 0.4f * br);
            float model[16];
            scene3d_mat_trs(model, s_pipe[i].x, s_pipe[i].y, 0.0f, 0.0f, 1.0f, 1.0f, 1.0f);
            scene3d_draw(s_mesh, model, tint);
        }
        scene3d_end();
    }
}

void neo_pipes_install(void) {
    snesrecomp_set_preframe_hook(preframe, NULL);
}

void neo_pipes_register_options(void) {
    menu_overlay_add_option("NeoSMK", "3D pipes", "neo_pipes3d", &s_pipes3d, 1, NULL,
                            "Green Mario Kart 64-style 3D pipes instead of the flat pipe\n"
                            "sprites (visual only; collisions are unchanged).");
}
