/*
 * renderer_nx.c — OpenGL ES 3.0 frame compositor for Nintendo Switch.
 *
 * Adds:
 * - GPU RGBA8888 QoL Menu / HUD / Missing-ROM overlay pass on framebuffer 0
 * - 2-Player Vertical Side-by-Side Mode-7 GPU floor & sprite viewport support
 */
#include "gfx/renderer.h"
#include "gfx/gl.h"
#include "gfx/scene3d_internal.h"
#include "snesrecomp/m7view.h"

#include <switch/arm/counter.h>
#include <stdio.h>
#include <string.h>

extern void scene3d_set_split_offsets(int p1_offset, int p2_offset, int lines);

#define SNES_TEX_W 768
#define SNES_TEX_H 480

static const char *kFullscreenVS =
    "uniform vec4 u_rect;\n"
    "uniform float u_flip_y;\n"
    "out vec2 v_uv;\n"
    "void main() {\n"
    "    vec2 p = vec2(float((gl_VertexID << 1) & 2), float(gl_VertexID & 2));\n"
    "    float ty = mix(p.y, 1.0 - p.y, u_flip_y);\n"
    "    v_uv = u_rect.xy + vec2(p.x, ty) * u_rect.zw;\n"
    "    gl_Position = vec4(p * 2.0 - 1.0, 0.0, 1.0);\n"
    "}\n";

#define SHARP_BILINEAR_GLSL \
    "vec2 sharp_uv(vec2 uv, vec2 src, vec2 dst) {\n" \
    "    vec2 texel = uv * src;\n" \
    "    vec2 scale = max(floor(dst / src), vec2(1.0));\n" \
    "    vec2 range = 0.5 - 0.5 / scale;\n" \
    "    vec2 d = fract(texel) - 0.5;\n" \
    "    vec2 f = (d - clamp(d, -range, range)) * scale + 0.5;\n" \
    "    return (floor(texel) + f) / src;\n" \
    "}\n"

static const char *kSnesFS =
    "in vec2 v_uv;\n"
    "out vec4 o_color;\n"
    "uniform sampler2D u_tex;\n"
    "void main() {\n"
    "    o_color = vec4(texture(u_tex, v_uv).wzy, 1.0);\n"
    "}\n";

/* UI overlay uint32_t little-endian 0xAARRGGBB -> bytes [B,G,R,A] -> swizzle .zyxw */
static const char *kUiOverlayFS =
    "in vec2 v_uv;\n"
    "out vec4 o_color;\n"
    "uniform sampler2D u_tex;\n"
    "void main() {\n"
    "    vec4 c = texture(u_tex, v_uv).zyxw;\n"
    "    if (c.a <= 0.004) discard;\n"
    "    o_color = c;\n"
    "}\n";

static const char *kFxaaFS =
    "in vec2 v_uv;\n"
    "out vec4 o_color;\n"
    "uniform sampler2D u_tex;\n"
    "uniform vec2 u_rcp;\n"
    "void main() {\n"
    "    const vec3 L = vec3(0.299, 0.587, 0.114);\n"
    "    vec3 nw = texture(u_tex, v_uv + vec2(-1.0, -1.0) * u_rcp).rgb;\n"
    "    vec3 ne = texture(u_tex, v_uv + vec2( 1.0, -1.0) * u_rcp).rgb;\n"
    "    vec3 sw = texture(u_tex, v_uv + vec2(-1.0,  1.0) * u_rcp).rgb;\n"
    "    vec3 se = texture(u_tex, v_uv + vec2( 1.0,  1.0) * u_rcp).rgb;\n"
    "    vec3 m  = texture(u_tex, v_uv).rgb;\n"
    "    float lnw = dot(nw, L), lne = dot(ne, L), lsw = dot(sw, L), lse = dot(se, L), lm = dot(m, L);\n"
    "    float lmin = min(lm, min(min(lnw, lne), min(lsw, lse)));\n"
    "    float lmax = max(lm, max(max(lnw, lne), max(lsw, lse)));\n"
    "    vec2 dir = vec2(-((lnw + lne) - (lsw + lse)), (lnw + lsw) - (lne + lse));\n"
    "    float reduce = max((lnw + lne + lsw + lse) * (0.25 / 8.0), 1.0 / 128.0);\n"
    "    float rcp_min = 1.0 / (min(abs(dir.x), abs(dir.y)) + reduce);\n"
    "    dir = clamp(dir * rcp_min, vec2(-8.0), vec2(8.0)) * u_rcp;\n"
    "    vec3 a = 0.5 * (texture(u_tex, v_uv + dir * (1.0 / 3.0 - 0.5)).rgb +\n"
    "                    texture(u_tex, v_uv + dir * (2.0 / 3.0 - 0.5)).rgb);\n"
    "    vec3 b = a * 0.5 + 0.25 * (texture(u_tex, v_uv - dir * 0.5).rgb +\n"
    "                               texture(u_tex, v_uv + dir * 0.5).rgb);\n"
    "    float lb = dot(b, L);\n"
    "    o_color = vec4((lb < lmin || lb > lmax) ? a : b, 1.0);\n"
    "}\n";

static const char *kOutputFS =
    "in vec2 v_uv;\n"
    "out vec4 o_color;\n"
    "uniform sampler2D u_tex;\n"
    "uniform vec2 u_src;\n"
    "uniform vec2 u_dst;\n"
    "uniform int u_sharp;\n"
    "uniform float u_scanlines;\n"
    SHARP_BILINEAR_GLSL
    "void main() {\n"
    "    vec2 uv = (u_sharp != 0) ? sharp_uv(v_uv, u_src, u_dst) : v_uv;\n"
    "    vec3 c = texture(u_tex, uv).rgb;\n"
    "    if (u_scanlines > 0.0) {\n"
    "        float l = fract(v_uv.y * 224.0);\n"
    "        c *= mix(1.0, 0.6 + 0.4 * sin(l * 3.14159265), u_scanlines);\n"
    "    }\n"
    "    o_color = vec4(c, 1.0);\n"
    "}\n";

static const char *kFloorFS =
    "out vec4 o_color;\n"
    "uniform sampler2D u_tilemap;\n"
    "uniform sampler2D u_chars;\n"
    "uniform sampler2D u_pal;\n"
    "uniform vec2  u_target;\n"
    "uniform vec2  u_pic;\n"
    "uniform float u_offset;\n"
    "uniform vec2  u_cam;\n"
    "uniform vec2  u_fwd;\n"
    "uniform vec2  u_right;\n"
    "uniform vec3  u_fhy;\n"
    "uniform float u_ext;\n"
    "uniform int   u_outside;\n"
    "uniform float u_vp_x;\n"
    "uniform float u_col_offset;\n"
    "int idx(sampler2D t, ivec2 p) { return int(texelFetch(t, p, 0).r * 255.0 + 0.5); }\n"
    "void main() {\n"
    "    float U = (gl_FragCoord.x - u_vp_x) / u_target.x * u_pic.x + u_col_offset;\n"
    "    float V = (u_target.y - gl_FragCoord.y) / u_target.y * u_pic.y - u_offset;\n"
    "    float dv = V - u_fhy.z + 0.5;\n"
    "    if (dv <= 0.05) discard;\n"
    "    float depth = u_fhy.x * u_fhy.y / dv;\n"
    "    float lat = (U - 128.5 - u_ext) * depth / u_fhy.x;\n"
    "    vec2 w = u_cam + u_fwd * depth + u_right * lat;\n"
    "    ivec2 wi = ivec2(floor(w));\n"
    "    bool outside = wi.x < 0 || wi.y < 0 || wi.x > 1023 || wi.y > 1023;\n"
    "    int tile = 0;\n"
    "    if (outside && u_outside == 1) { o_color = vec4(texelFetch(u_pal, ivec2(0, 0), 0).rgb, 1.0); return; }\n"
    "    if (outside && u_outside == 0) wi = wi & 1023;\n"
    "    if (!outside || u_outside == 0) tile = idx(u_tilemap, wi >> 3);\n"
    "    ivec2 c = ivec2((tile & 15) * 8, (tile >> 4) * 8) + (wi & 7);\n"
    "    o_color = vec4(texelFetch(u_pal, ivec2(idx(u_chars, c), 0), 0).rgb, 1.0);\n"
    "}\n";

static const char *kSpriteFS =
    "out vec4 o_color;\n"
    "uniform highp sampler2D u_spr;\n"
    "uniform vec2 u_target;\n"
    "uniform vec2 u_pic;\n"
    "uniform float u_offset;\n"
    "uniform vec4 u_band[4];\n"
    "uniform int u_nbands;\n"
    "uniform vec2 u_depth;\n"
    "uniform vec4 u_front[4];\n"
    "uniform vec4 u_front_bottom;\n"
    "uniform float u_vp_x;\n"
    "uniform float u_col_offset;\n"
    "uniform int u_only_band;\n"
    "void main() {\n"
    "    vec2 q = vec2((gl_FragCoord.x - u_vp_x) / u_target.x * u_pic.x + u_col_offset,\n"
    "                  (u_target.y - gl_FragCoord.y) / u_target.y * u_pic.y - u_offset) - 0.5;\n"
    "    ivec2 i0 = ivec2(floor(q));\n"
    "    vec2 f = q - floor(q);\n"
    "    ivec2 hi = textureSize(u_spr, 0) - 1;\n"
    "    vec3 rgb = vec3(0.0);\n"
    "    float cov = 0.0, bottom = 0.0;\n"
    "    for (int k = 0; k < 4; k++) {\n"
    "        ivec2 o = ivec2(k & 1, k >> 1);\n"
    "        vec4 t = texelFetch(u_spr, clamp(i0 + o, ivec2(0), hi), 0);\n"
    "        if (t.a == 0.0) continue;\n"
    "        float w = (o.x == 1 ? f.x : 1.0 - f.x) * (o.y == 1 ? f.y : 1.0 - f.y);\n"
    "        rgb += t.rgb * w; cov += w;\n"
    "        bottom = max(bottom, t.a * 255.0);\n"
    "    }\n"
    "    if (cov < 0.02) discard;\n"
    "    float z = -1.0;\n"
    "    bool player = false;\n"
    "    for (int b = 0; b < 4; b++) {\n"
    "        if (b >= u_nbands) break;\n"
    "        if (u_only_band >= 0 && b != u_only_band) continue;\n"
    "        vec4 F = u_front[b];\n"
    "        if (u_front_bottom[b] > 0.0 && q.x >= F.x && q.x <= F.z && q.y >= F.y && q.y <= F.w &&\n"
    "            bottom >= F.y && bottom <= u_front_bottom[b] + 4.0) player = true;\n"
    "    }\n"
    "    for (int b = 0; b < 4; b++) {\n"
    "        if (b >= u_nbands) break;\n"
    "        if (u_only_band >= 0 && b != u_only_band) continue;\n"
    "        vec4 B = u_band[b];\n"
    "        float dv = bottom - B.z;\n"
    "        if (!player && bottom >= B.x && bottom <= B.y + 16.0 && dv > 0.5) {\n"
    "            z = u_depth.x - u_depth.y / (B.w / dv);\n"
    "            break;\n"
    "        }\n"
    "    }\n"
    "    gl_FragDepth = clamp(z * 0.5 + 0.5, 0.0, 1.0);\n"
    "    o_color = vec4(rgb / cov, cov);\n"
    "}\n";

typedef struct {
    GLuint prog;
    GLint  u_rect, u_flip_y, u_tex;
} Pass;

typedef struct {
    GLuint fbo, color, depth;
} Target;

static struct {
    bool   ready;
    GLuint vao;
    GLuint snes_tex;
    float  snes_rect[4];
    Pass   snes, ui_ov, fxaa, out;
    GLint  fxaa_rcp;
    GLint  out_src, out_dst, out_sharp, out_scan;
    Target internal, post;
    int    int_w, int_h;
    Pass   floor;
    GLint  f_tilemap, f_chars, f_pal, f_target, f_pic, f_offset, f_cam, f_fwd, f_right,
           f_fhy, f_ext, f_outside, f_vp_x, f_col_offset;
    GLuint tex_tilemap, tex_chars, tex_pal;
    Pass   spr;
    GLint  s_spr, s_target, s_pic, s_offset, s_band, s_nbands, s_depth, s_front, s_front_bottom,
           s_vp_x, s_col_offset, s_only_band;
    GLuint tex_spr;
    GLuint tex_ui_ov;
    int    ui_tex_w, ui_tex_h;
    uint32_t ui_uploaded_gen;
    const uint8_t *pending_fb;
    int    pending_w, pending_y, pending_h;
    bool   pending_dirty;
    uint64_t last_gl_ns, last_ui_ns;
} R;

static uint8_t s_spr_px[(256 + 2 * 64) * 4 * 239];
static int     s_spr_cols = 0, s_spr_lines = 0, s_spr_offset = 0, s_spr_nbands = 0;
static RendererSpriteBand s_spr_band[4];
static bool    s_spr_dirty = false, s_spr_drawn = false, s_spr_depth_test = true;
static float   s_front_box[4][4];
static float   s_front_bottom[4];

void renderer_set_any3d(bool any3d) {
    s_spr_depth_test = any3d;
}

void renderer_set_sprite_front_box(int band, float x0, float y0, float x1, float y1, float bottom) {
    if (band < 0 || band > 3) return;
    s_front_box[band][0] = x0; s_front_box[band][1] = y0;
    s_front_box[band][2] = x1; s_front_box[band][3] = y1;
    s_front_bottom[band] = bottom;
}

void renderer_set_sprites(const uint8_t *pixels, int cols, int lines, int line_offset,
                          const RendererSpriteBand *bands, int nbands) {
    if (!pixels || cols <= 0 || lines <= 0 || cols > 256 + 2 * 64 || lines > 239) {
        s_spr_cols = s_spr_lines = 0;
        return;
    }
    memcpy(s_spr_px, pixels, (size_t)cols * lines * 4);
    s_spr_cols = cols;
    s_spr_lines = lines;
    s_spr_offset = line_offset;
    s_spr_nbands = nbands < 0 ? 0 : (nbands > 4 ? 4 : nbands);
    if (s_spr_nbands) memcpy(s_spr_band, bands, sizeof(*bands) * (size_t)s_spr_nbands);
    s_spr_dirty = true;
}

static uint8_t s_hud_px[(256 + 2 * 64) * 4 * 239];
static int     s_hud_cols = 0, s_hud_lines = 0;
static bool    s_hud_dirty = false;
static GLuint  s_hud_tex = 0;

void renderer_set_hud(const uint8_t *pixels, int cols, int lines) {
    if (!pixels || cols <= 0 || lines <= 0 || cols > 256 + 2 * 64 || lines > 239) {
        s_hud_cols = s_hud_lines = 0;
        return;
    }
    memcpy(s_hud_px, pixels, (size_t)cols * lines * 4);
    s_hud_cols = cols;
    s_hud_lines = lines;
    s_hud_dirty = true;
}

unsigned renderer_hud_texture(int *cols, int *lines) {
    if (!R.ready || s_hud_cols == 0) return 0;
    if (!s_hud_tex) {
        glGenTextures(1, &s_hud_tex);
        glBindTexture(GL_TEXTURE_2D, s_hud_tex);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
        glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, 256 + 2 * 64, 240, 0, GL_RGBA, GL_UNSIGNED_BYTE, NULL);
        s_hud_dirty = true;
    }
    if (s_hud_dirty) {
        glBindTexture(GL_TEXTURE_2D, s_hud_tex);
        glPixelStorei(GL_UNPACK_ALIGNMENT, 4);
        glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, s_hud_cols, s_hud_lines, GL_RGBA, GL_UNSIGNED_BYTE, s_hud_px);
        s_hud_dirty = false;
    }
    if (cols) *cols = s_hud_cols;
    if (lines) *lines = s_hud_lines;
    return s_hud_tex;
}

static uint8_t s_above_px[(256 + 2 * 64) * 8 * RENDERER_ABOVE_MAX];
static int     s_above_cols = 0, s_above_lines = 0;
static bool    s_above_dirty = false;
static GLuint  s_above_tex = 0;

void renderer_set_above(const uint8_t *pixels, int cols, int lines) {
    if (!pixels || cols <= 0 || lines <= 0 || cols > 256 + 2 * 64 || lines > RENDERER_ABOVE_MAX) {
        s_above_cols = s_above_lines = 0;
        return;
    }
    memcpy(s_above_px, pixels, (size_t)cols * lines * 8);
    s_above_cols = cols;
    s_above_lines = lines;
    s_above_dirty = true;
}

static RendererM7Frame      s_m7;
static RendererM7SplitFrame s_m7_split;
static bool s_m7_valid = false;
static bool s_m7_split_valid = false;
static bool s_m7_dirty = false;

void renderer_set_m7_frame(const RendererM7Frame *f) {
    s_m7_split_valid = false;
    s_m7_valid = f != NULL;
    if (f) { s_m7 = *f; s_m7_dirty = true; }
}

void renderer_set_m7_split_frame(const RendererM7SplitFrame *sf) {
    s_m7_valid = false;
    s_m7_split_valid = sf != NULL;
    if (sf) { s_m7_split = *sf; s_m7 = sf->base; s_m7_dirty = true; }
}

static const uint32_t *s_ui_ov_ptr = NULL;
static int s_ui_ov_w = 0, s_ui_ov_h = 0;
static uint32_t s_ui_ov_gen = 0;

void renderer_set_ui_overlay(const uint32_t *rgba, int w, int h, uint32_t gen) {
    s_ui_ov_ptr = rgba;
    s_ui_ov_w = w;
    s_ui_ov_h = h;
    s_ui_ov_gen = gen;
}

void renderer_get_last_timings_ns(uint64_t *gl_render_ns, uint64_t *ui_overlay_ns) {
    if (gl_render_ns) *gl_render_ns = R.last_gl_ns;
    if (ui_overlay_ns) *ui_overlay_ns = R.last_ui_ns;
}

static bool make_pass(Pass *p, const char *name, const char *fs) {
    p->prog = smkgl_build_program(name, kFullscreenVS, fs, NULL);
    if (!p->prog) return false;
    p->u_rect   = glGetUniformLocation(p->prog, "u_rect");
    p->u_flip_y = glGetUniformLocation(p->prog, "u_flip_y");
    p->u_tex    = glGetUniformLocation(p->prog, "u_tex");
    return true;
}

static GLuint make_texture(int w, int h, GLint filter, const void *pixels) {
    GLuint t;
    glGenTextures(1, &t);
    glBindTexture(GL_TEXTURE_2D, t);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, filter);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, filter);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, w, h, 0, GL_RGBA, GL_UNSIGNED_BYTE, pixels);
    return t;
}

static GLuint make_r8_texture(int w, int h) {
    GLuint t;
    glGenTextures(1, &t);
    glBindTexture(GL_TEXTURE_2D, t);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_R8, w, h, 0, GL_RED, GL_UNSIGNED_BYTE, NULL);
    glPixelStorei(GL_UNPACK_ALIGNMENT, 4);
    return t;
}

static bool make_target(Target *t, int w, int h, bool with_depth) {
    t->color = make_texture(w, h, GL_LINEAR, NULL);
    glGenFramebuffers(1, &t->fbo);
    glBindFramebuffer(GL_FRAMEBUFFER, t->fbo);
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, t->color, 0);
    t->depth = 0;
    if (with_depth) {
        glGenRenderbuffers(1, &t->depth);
        glBindRenderbuffer(GL_RENDERBUFFER, t->depth);
        glRenderbufferStorage(GL_RENDERBUFFER, GL_DEPTH_COMPONENT24, w, h);
        glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, GL_RENDERBUFFER, t->depth);
    }
    GLenum st = glCheckFramebufferStatus(GL_FRAMEBUFFER);
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
    if (st != GL_FRAMEBUFFER_COMPLETE) {
        fprintf(stderr, "renderer: framebuffer incomplete (0x%04X)\n", st);
        return false;
    }
    return true;
}

static void free_target(Target *t) {
    if (t->fbo)   glDeleteFramebuffers(1, &t->fbo);
    if (t->color) glDeleteTextures(1, &t->color);
    if (t->depth) glDeleteRenderbuffers(1, &t->depth);
    memset(t, 0, sizeof(*t));
}

static bool make_targets(int w, int h) {
    free_target(&R.internal);
    free_target(&R.post);
    R.int_w = w;
    R.int_h = h;
    return make_target(&R.internal, w, h, true) && make_target(&R.post, w, h, false);
}

bool renderer_init(void) {
    memset(&R, 0, sizeof(R));
    glGenVertexArrays(1, &R.vao);

    if (!make_pass(&R.snes, "snes", kSnesFS) ||
        !make_pass(&R.ui_ov, "ui_ov", kUiOverlayFS) ||
        !make_pass(&R.fxaa, "fxaa", kFxaaFS) ||
        !make_pass(&R.out,  "output", kOutputFS)) {
        renderer_shutdown();
        return false;
    }
    R.fxaa_rcp  = glGetUniformLocation(R.fxaa.prog, "u_rcp");
    R.out_src   = glGetUniformLocation(R.out.prog, "u_src");
    R.out_dst   = glGetUniformLocation(R.out.prog, "u_dst");
    R.out_sharp = glGetUniformLocation(R.out.prog, "u_sharp");
    R.out_scan  = glGetUniformLocation(R.out.prog, "u_scanlines");

    if (!make_pass(&R.floor, "m7floor", kFloorFS) ||
        !make_pass(&R.spr, "sprites", kSpriteFS)) {
        renderer_shutdown();
        return false;
    }
    R.s_spr          = glGetUniformLocation(R.spr.prog, "u_spr");
    R.s_target       = glGetUniformLocation(R.spr.prog, "u_target");
    R.s_pic          = glGetUniformLocation(R.spr.prog, "u_pic");
    R.s_offset       = glGetUniformLocation(R.spr.prog, "u_offset");
    R.s_band         = glGetUniformLocation(R.spr.prog, "u_band");
    R.s_nbands       = glGetUniformLocation(R.spr.prog, "u_nbands");
    R.s_depth        = glGetUniformLocation(R.spr.prog, "u_depth");
    R.s_front        = glGetUniformLocation(R.spr.prog, "u_front");
    R.s_front_bottom = glGetUniformLocation(R.spr.prog, "u_front_bottom");
    R.s_vp_x         = glGetUniformLocation(R.spr.prog, "u_vp_x");
    R.s_col_offset   = glGetUniformLocation(R.spr.prog, "u_col_offset");
    R.s_only_band    = glGetUniformLocation(R.spr.prog, "u_only_band");
    R.tex_spr        = make_texture(256 + 2 * 64, 240, GL_NEAREST, NULL);
    s_spr_dirty      = true;

    R.f_tilemap    = glGetUniformLocation(R.floor.prog, "u_tilemap");
    R.f_chars      = glGetUniformLocation(R.floor.prog, "u_chars");
    R.f_pal        = glGetUniformLocation(R.floor.prog, "u_pal");
    R.f_target     = glGetUniformLocation(R.floor.prog, "u_target");
    R.f_pic        = glGetUniformLocation(R.floor.prog, "u_pic");
    R.f_offset     = glGetUniformLocation(R.floor.prog, "u_offset");
    R.f_cam        = glGetUniformLocation(R.floor.prog, "u_cam");
    R.f_fwd        = glGetUniformLocation(R.floor.prog, "u_fwd");
    R.f_right      = glGetUniformLocation(R.floor.prog, "u_right");
    R.f_fhy        = glGetUniformLocation(R.floor.prog, "u_fhy");
    R.f_ext        = glGetUniformLocation(R.floor.prog, "u_ext");
    R.f_outside    = glGetUniformLocation(R.floor.prog, "u_outside");
    R.f_vp_x       = glGetUniformLocation(R.floor.prog, "u_vp_x");
    R.f_col_offset = glGetUniformLocation(R.floor.prog, "u_col_offset");
    R.tex_tilemap  = make_r8_texture(128, 128);
    R.tex_chars    = make_r8_texture(128, 128);
    R.tex_pal      = make_texture(256, 1, GL_NEAREST, NULL);
    s_m7_dirty     = true;

    R.snes_tex = make_texture(SNES_TEX_W, SNES_TEX_H, GL_LINEAR, NULL);
    R.snes_rect[0] = 0.0f;
    R.snes_rect[1] = 0.0f;
    R.snes_rect[2] = 512.0f / SNES_TEX_W;
    R.snes_rect[3] = 448.0f / SNES_TEX_H;

    if (!make_targets(SMK_INTERNAL_W, SMK_INTERNAL_H)) {
        renderer_shutdown();
        return false;
    }
    if (!scene3d_init()) {
        renderer_shutdown();
        return false;
    }
    R.ready = true;
    return true;
}

void renderer_shutdown(void) {
    scene3d_shutdown();
    if (s_hud_tex)   { glDeleteTextures(1, &s_hud_tex); s_hud_tex = 0; }
    if (s_above_tex) { glDeleteTextures(1, &s_above_tex); s_above_tex = 0; }
    if (R.tex_ui_ov) { glDeleteTextures(1, &R.tex_ui_ov); R.tex_ui_ov = 0; }
    if (R.snes.prog)  glDeleteProgram(R.snes.prog);
    if (R.ui_ov.prog) glDeleteProgram(R.ui_ov.prog);
    if (R.floor.prog) glDeleteProgram(R.floor.prog);
    if (R.tex_spr)    glDeleteTextures(1, &R.tex_spr);
    if (R.spr.prog)   glDeleteProgram(R.spr.prog);
    if (R.tex_tilemap) glDeleteTextures(1, &R.tex_tilemap);
    if (R.tex_chars)   glDeleteTextures(1, &R.tex_chars);
    if (R.tex_pal)     glDeleteTextures(1, &R.tex_pal);
    if (R.fxaa.prog)   glDeleteProgram(R.fxaa.prog);
    if (R.out.prog)    glDeleteProgram(R.out.prog);
    if (R.snes_tex)    glDeleteTextures(1, &R.snes_tex);
    if (R.vao)         glDeleteVertexArrays(1, &R.vao);
    free_target(&R.internal);
    free_target(&R.post);
    memset(&R, 0, sizeof(R));
}

void renderer_upload_snes(const uint8_t *fb, int width, int y, int height) {
    if (!R.ready || !fb || width <= 0 || width > SNES_TEX_W || y < 0 || height <= 0) return;
    if (height > SNES_TEX_H) height = SNES_TEX_H;
    R.pending_fb = fb;
    R.pending_w = width;
    R.pending_y = y;
    R.pending_h = height;
    R.pending_dirty = true;
    R.snes_rect[0] = 0.0f;
    R.snes_rect[1] = 0.0f;
    R.snes_rect[2] = (width > 1 ? (float)width - 0.5f : (float)width) / SNES_TEX_W;
    R.snes_rect[3] = (float)height / SNES_TEX_H;
}

static void flush_pending_snes_upload(void) {
    if (!R.pending_dirty || !R.pending_fb) return;
    R.pending_dirty = false;

    int width = R.pending_w;
    int y = R.pending_y;
    int h = R.pending_h;
    int iw = ((width / 2) * 5 + 2) / 4 * 2;
    if (iw > SMK_INTERNAL_MAX_W) iw = SMK_INTERNAL_MAX_W;
    if (iw != R.int_w && !make_targets(iw, SMK_INTERNAL_H)) {
        fprintf(stderr, "renderer: resizing internal target to %dx%d failed\n", iw, SMK_INTERNAL_H);
        R.ready = false;
        return;
    }

    glBindTexture(GL_TEXTURE_2D, R.snes_tex);
    glPixelStorei(GL_UNPACK_ALIGNMENT, 4);
    glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, width, h, GL_RGBA, GL_UNSIGNED_BYTE,
                    R.pending_fb + (size_t)y * width * 4);
}

void renderer_get_internal_size(int *w, int *h) {
    if (w) *w = R.int_w;
    if (h) *h = R.int_h;
}

static void draw_pass(const Pass *p, GLuint tex, const float rect[4], bool flip_y) {
    glUseProgram(p->prog);
    glUniform4f(p->u_rect, rect[0], rect[1], rect[2], rect[3]);
    glUniform1f(p->u_flip_y, flip_y ? 1.0f : 0.0f);
    glUniform1i(p->u_tex, 0);
    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_2D, tex);
    glDrawArrays(GL_TRIANGLES, 0, 3);
}

static void upload_m7_textures(const RendererM7Frame *m) {
    if (!s_m7_dirty) return;
    glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
    glBindTexture(GL_TEXTURE_2D, R.tex_tilemap);
    glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, 128, 128, GL_RED, GL_UNSIGNED_BYTE, m->tilemap);
    glBindTexture(GL_TEXTURE_2D, R.tex_chars);
    glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, 128, 128, GL_RED, GL_UNSIGNED_BYTE, m->chars);
    glPixelStorei(GL_UNPACK_ALIGNMENT, 4);
    glBindTexture(GL_TEXTURE_2D, R.tex_pal);
    glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, 256, 1, GL_RGBA, GL_UNSIGNED_BYTE, m->palette);
    s_m7_dirty = false;
}

static void draw_floor_viewport(const float cam[2], const float fwd[2], const float right[2],
                                float focal, float height, float horizon, int outside,
                                int full_cols, int pic_cols, int pic_lines, int line_offset,
                                int vp_x, int vp_w, float col_offset) {
    glUseProgram(R.floor.prog);
    glActiveTexture(GL_TEXTURE0); glBindTexture(GL_TEXTURE_2D, R.tex_tilemap);
    glActiveTexture(GL_TEXTURE1); glBindTexture(GL_TEXTURE_2D, R.tex_chars);
    glActiveTexture(GL_TEXTURE2); glBindTexture(GL_TEXTURE_2D, R.tex_pal);
    glActiveTexture(GL_TEXTURE0);
    glUniform1i(R.f_tilemap, 0);
    glUniform1i(R.f_chars, 1);
    glUniform1i(R.f_pal, 2);
    glUniform2f(R.f_target, (float)vp_w, (float)R.int_h);
    glUniform2f(R.f_pic, (float)pic_cols, (float)pic_lines);
    glUniform1f(R.f_offset, (float)line_offset);
    glUniform2f(R.f_cam, cam[0], cam[1]);
    glUniform2f(R.f_fwd, fwd[0], fwd[1]);
    glUniform2f(R.f_right, right[0], right[1]);
    glUniform3f(R.f_fhy, focal, height, horizon);
    glUniform1f(R.f_ext, (float)((full_cols - 256) / 2));
    glUniform1i(R.f_outside, outside);
    glUniform1f(R.f_vp_x, (float)vp_x);
    glUniform1f(R.f_col_offset, col_offset);
    glDrawArrays(GL_TRIANGLES, 0, 3);
}

static void draw_fullscreen_m7(void) {
    const RendererM7Frame *m = &s_m7;
    glClearColor(m->sky[0], m->sky[1], m->sky[2], 1.0f);
    glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
    upload_m7_textures(m);

    draw_floor_viewport(m->cam, m->fwd, m->right, m->focal, m->height, m->horizon,
                        m->outside, m->cols, m->cols, m->lines, m->line_offset, 0, R.int_w, 0.0f);

    if (s_above_lines > 0) {
        if (!s_above_tex) {
            s_above_tex = make_texture(SNES_TEX_W, RENDERER_ABOVE_MAX, GL_LINEAR, NULL);
            s_above_dirty = true;
        }
        if (s_above_dirty) {
            glBindTexture(GL_TEXTURE_2D, s_above_tex);
            glPixelStorei(GL_UNPACK_ALIGNMENT, 4);
            glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, s_above_cols * 2, s_above_lines,
                            GL_RGBA, GL_UNSIGNED_BYTE, s_above_px);
            s_above_dirty = false;
        }
        int first = m->band_first - 1 + m->line_offset - s_above_lines;
        int atop = (int)((float)first / m->lines * R.int_h + 0.5f);
        int abot = (int)((float)(first + s_above_lines) / m->lines * R.int_h + 0.5f);
        if (atop < 0) atop = 0;
        if (abot > atop) {
            float half = 0.5f / RENDERER_ABOVE_MAX;
            float rect[4] = {
                0.0f, half,
                (float)(s_above_cols * 2 - 0.5f) / SNES_TEX_W,
                (float)s_above_lines / RENDERER_ABOVE_MAX - 2.0f * half,
            };
            glViewport(0, R.int_h - abot, R.int_w, abot - atop);
            draw_pass(&R.snes, s_above_tex, rect, true);
            glViewport(0, 0, R.int_w, R.int_h);
        }
    }

    int top = (int)((float)(m->band_first - 1 + m->line_offset) / m->lines * R.int_h + 0.5f);
    int bot = (int)((float)(m->band_last + m->line_offset) / m->lines * R.int_h + 0.5f);
    if (bot > top) {
        float half = 0.5f / SNES_TEX_H;
        float rect[4] = {
            R.snes_rect[0],
            R.snes_rect[1] + R.snes_rect[3] * (float)(m->band_first - 1) / m->lines + half,
            R.snes_rect[2],
            R.snes_rect[3] * (float)(m->band_last - m->band_first + 1) / m->lines - 2.0f * half,
        };
        glViewport(0, R.int_h - bot, R.int_w, bot - top);
        draw_pass(&R.snes, R.snes_tex, rect, true);
        glViewport(0, 0, R.int_w, R.int_h);
    }
}

static void draw_split_vert_half(int half_idx, int vp_x, int vp_w) {
    const RendererM7SplitFrame *sf = &s_m7_split;
    const RendererM7Frame *m = &sf->base;
    int full_cols = m->cols;
    int split_cols = full_cols / 2;
    float col_off = (float)(full_cols - split_cols) * 0.5f;

    const float *sky     = (half_idx == 0) ? m->sky   : sf->p2_sky;
    const float *cam     = (half_idx == 0) ? m->cam   : sf->p2_cam;
    const float *fwd     = (half_idx == 0) ? m->fwd   : sf->p2_fwd;
    const float *right   = (half_idx == 0) ? m->right : sf->p2_right;
    float        focal   = (half_idx == 0) ? m->focal : sf->p2_focal;
    float        height  = (half_idx == 0) ? m->height : sf->p2_height;
    float        horizon = (half_idx == 0) ? m->horizon : sf->p2_horizon;
    int          first   = (half_idx == 0) ? sf->p1_first : sf->p2_first;
    int          last    = (half_idx == 0) ? sf->p1_last  : sf->p2_last;
    int          offset  = (half_idx == 0) ? sf->p1_offset : sf->p2_offset;

    glEnable(GL_SCISSOR_TEST);
    glScissor(vp_x, 0, vp_w, R.int_h);
    glViewport(vp_x, 0, vp_w, R.int_h);
    glClearColor(sky[0], sky[1], sky[2], 1.0f);
    glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);

    draw_floor_viewport(cam, fwd, right, focal, height, horizon, m->outside,
                        full_cols, split_cols, m->lines, offset, vp_x, vp_w, col_off);

    int top = (int)((float)(first - 1 + offset) / m->lines * R.int_h + 0.5f);
    int bot = (int)((float)(last + offset) / m->lines * R.int_h + 0.5f);
    if (top < 0) top = 0;
    if (bot > R.int_h) bot = R.int_h;
    if (bot > top) {
        float half = 0.5f / SNES_TEX_H;
        float u0 = R.snes_rect[0] + R.snes_rect[2] * (col_off / (float)full_cols);
        float uw = R.snes_rect[2] * ((float)split_cols / (float)full_cols);
        float rect[4] = {
            u0,
            R.snes_rect[1] + R.snes_rect[3] * (float)(first - 1) / m->lines + half,
            uw,
            R.snes_rect[3] * (float)(last - first + 1) / m->lines - 2.0f * half,
        };
        glViewport(vp_x, R.int_h - bot, vp_w, bot - top);
        draw_pass(&R.snes, R.snes_tex, rect, true);
    }
    glViewport(0, 0, R.int_w, R.int_h);
    glDisable(GL_SCISSOR_TEST);
}

static void draw_sprites_internal(int vp_x, int vp_w, int pic_cols, float col_offset,
                                  int line_offset, int only_band) {
    if (!R.ready || s_spr_cols == 0) return;
    if (s_spr_dirty) {
        glBindTexture(GL_TEXTURE_2D, R.tex_spr);
        glPixelStorei(GL_UNPACK_ALIGNMENT, 4);
        glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, s_spr_cols, s_spr_lines, GL_RGBA, GL_UNSIGNED_BYTE, s_spr_px);
        s_spr_dirty = false;
    }
    glBindVertexArray(R.vao);
    glDisable(GL_SCISSOR_TEST);
    if (vp_w > 0 && vp_w < R.int_w) {
        glEnable(GL_SCISSOR_TEST);
        glScissor(vp_x, 0, vp_w, R.int_h);
        glViewport(vp_x, 0, vp_w, R.int_h);
    } else if (s_spr_nbands > 0) {
        int l1 = s_spr_band[0].line1;
        for (int i = 1; i < s_spr_nbands; i++) {
            if (s_spr_band[i].line1 > l1) l1 = s_spr_band[i].line1;
        }
        l1 += 9;
        if (s_m7_valid || line_offset > 0) l1 = s_spr_lines;
        int top = (int)((float)(line_offset) / s_spr_lines * R.int_h);
        int bot = (int)((float)(l1 + line_offset) / s_spr_lines * R.int_h + 1.0f);
        if (top < 0) top = 0;
        if (bot > R.int_h) bot = R.int_h;
        if (bot <= top) return;
        glEnable(GL_SCISSOR_TEST);
        glScissor(0, R.int_h - bot, R.int_w, bot - top);
    }
    glDisable(GL_CULL_FACE);
    if (s_spr_depth_test) {
        glEnable(GL_DEPTH_TEST);
        glDepthFunc(GL_LEQUAL);
        glDepthMask(GL_TRUE);
    } else {
        glDisable(GL_DEPTH_TEST);
        glDepthMask(GL_FALSE);
    }
    glEnable(GL_BLEND);
    glBlendEquation(GL_FUNC_ADD);
    glBlendFuncSeparate(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA, GL_ONE, GL_ONE_MINUS_SRC_ALPHA);
    glUseProgram(R.spr.prog);
    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_2D, R.tex_spr);
    glUniform1i(R.s_spr, 0);
    glUniform2f(R.s_target, (float)vp_w, (float)R.int_h);
    glUniform2f(R.s_pic, (float)pic_cols, (float)s_spr_lines);
    glUniform1f(R.s_offset, (float)line_offset);
    float band[16] = { 0 };
    for (int i = 0; i < s_spr_nbands; i++) {
        band[i * 4 + 0] = (float)s_spr_band[i].line0;
        band[i * 4 + 1] = (float)s_spr_band[i].line1;
        band[i * 4 + 2] = s_spr_band[i].horizon;
        band[i * 4 + 3] = s_spr_band[i].focal_height;
    }
    glUniform4fv(R.s_band, 4, band);
    glUniform4fv(R.s_front, 4, &s_front_box[0][0]);
    glUniform4f(R.s_front_bottom, s_front_bottom[0], s_front_bottom[1], s_front_bottom[2], s_front_bottom[3]);
    glUniform1i(R.s_nbands, s_spr_nbands);
    glUniform1f(R.s_vp_x, (float)vp_x);
    glUniform1f(R.s_col_offset, col_offset);
    glUniform1i(R.s_only_band, only_band);
    const float n = M7VIEW_NEAR_Z, f = M7VIEW_FAR_Z;
    glUniform2f(R.s_depth, (f + n) / (f - n), 2.0f * f * n / (f - n));
    glDrawArrays(GL_TRIANGLES, 0, 3);
    glDisable(GL_BLEND);
    glDisable(GL_DEPTH_TEST);
    glDisable(GL_SCISSOR_TEST);
    glViewport(0, 0, R.int_w, R.int_h);
}

void renderer_draw_sprites(void) {
    if (s_spr_drawn) return;
    s_spr_drawn = true;
    draw_sprites_internal(0, R.int_w, s_spr_cols, 0.0f, s_spr_offset, -1);
    memset(s_front_bottom, 0, sizeof(s_front_bottom));
}

static void draw_ui_overlay_pass(int out_w, int out_h) {
    if (!s_ui_ov_ptr || s_ui_ov_w <= 0 || s_ui_ov_h <= 0) return;
    bool need_upload = false;
    if (!R.tex_ui_ov || R.ui_tex_w != s_ui_ov_w || R.ui_tex_h != s_ui_ov_h) {
        if (R.tex_ui_ov) glDeleteTextures(1, &R.tex_ui_ov);
        R.tex_ui_ov = make_texture(s_ui_ov_w, s_ui_ov_h, GL_LINEAR, NULL);
        R.ui_tex_w = s_ui_ov_w;
        R.ui_tex_h = s_ui_ov_h;
        need_upload = true;
    } else if (R.ui_uploaded_gen != s_ui_ov_gen) {
        need_upload = true;
    }
    if (need_upload) {
        glBindTexture(GL_TEXTURE_2D, R.tex_ui_ov);
        glPixelStorei(GL_UNPACK_ALIGNMENT, 4);
        glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, s_ui_ov_w, s_ui_ov_h,
                        GL_RGBA, GL_UNSIGNED_BYTE, s_ui_ov_ptr);
        R.ui_uploaded_gen = s_ui_ov_gen;
    }

    glEnable(GL_SCISSOR_TEST);
    glScissor(0, 0, out_w, out_h);
    glViewport(0, 0, out_w, out_h);
    glEnable(GL_BLEND);
    glBlendEquation(GL_FUNC_ADD);
    glBlendFuncSeparate(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA, GL_ONE, GL_ONE_MINUS_SRC_ALPHA);
    static const float kFull[4] = { 0.0f, 0.0f, 1.0f, 1.0f };
    draw_pass(&R.ui_ov, R.tex_ui_ov, kFull, true);
    glDisable(GL_BLEND);
    glDisable(GL_SCISSOR_TEST);
}

void renderer_draw(int out_w, int out_h, int top_inset,
                   float bar_r, float bar_g, float bar_b,
                   const RendererSettings *s) {
    if (!R.ready) return;
    u64 t_gl0 = armTicksToNs(armGetSystemTick());
    static const float kFull[4] = { 0.0f, 0.0f, 1.0f, 1.0f };
    (void)top_inset; (void)bar_r; (void)bar_g; (void)bar_b;

    flush_pending_snes_upload();
    if (!R.ready) return;

    glBindVertexArray(R.vao);
    glDisable(GL_BLEND);
    glDisable(GL_SCISSOR_TEST);
    glDisable(GL_CULL_FACE);
    glDisable(GL_DEPTH_TEST);

    glBindFramebuffer(GL_FRAMEBUFFER, R.internal.fbo);
    glViewport(0, 0, R.int_w, R.int_h);
    glDepthMask(GL_TRUE);

    if (s_m7_split_valid) {
        int hw = R.int_w / 2;
        int rw = R.int_w - hw;
        int full_cols = s_m7_split.base.cols;
        int split_cols = full_cols / 2;
        float col_off = (float)(full_cols - split_cols) * 0.5f;
        float sx = (float)full_cols / (float)split_cols;

        upload_m7_textures(&s_m7_split.base);
        scene3d_set_split_offsets(s_m7_split.p1_offset, s_m7_split.p2_offset, s_m7_split.base.lines);

        /* Left viewport: Player 1 */
        draw_split_vert_half(0, 0, hw);
        if (scene3d_has_hook()) {
            scene3d_set_split_pass(0, hw, sx, 0);
            scene3d_run_hook(R.int_w, R.int_h);
        }
        draw_sprites_internal(0, hw, split_cols, col_off, s_m7_split.p1_offset, 0);

        /* Right viewport: Player 2 */
        draw_split_vert_half(1, hw, rw);
        if (scene3d_has_hook()) {
            scene3d_set_split_pass(hw, rw, sx, 1);
            scene3d_run_hook(R.int_w, R.int_h);
        }
        draw_sprites_internal(hw, rw, split_cols, col_off, s_m7_split.p2_offset, 1);
        memset(s_front_bottom, 0, sizeof(s_front_bottom));

        /* Crisp 2px center divider seam */
        glEnable(GL_SCISSOR_TEST);
        glScissor(hw - 1, 0, 2, R.int_h);
        glClearColor(0.05f, 0.05f, 0.08f, 1.0f);
        glClear(GL_COLOR_BUFFER_BIT);
        glDisable(GL_SCISSOR_TEST);

        /* Shared 2P Minimap pass */
        if (scene3d_has_hook()) {
            scene3d_set_split_pass(0, 0, 1.0f, 99);
            scene3d_run_hook(R.int_w, R.int_h);
        }
        scene3d_set_split_pass(0, 0, 1.0f, -1);
    } else if (s_m7_valid) {
        scene3d_set_split_pass(0, 0, 1.0f, -1);
        draw_fullscreen_m7();
        s_spr_drawn = false;
        if (scene3d_has_hook()) {
            scene3d_run_hook(R.int_w, R.int_h);
            glDisable(GL_DEPTH_TEST);
            glBindVertexArray(R.vao);
        }
        renderer_draw_sprites();
    } else {
        scene3d_set_split_pass(0, 0, 1.0f, -1);
        glClearColor(0.0f, 0.0f, 0.0f, 1.0f);
        glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
        draw_pass(&R.snes, R.snes_tex, R.snes_rect, true);
        s_spr_drawn = false;
        if (scene3d_has_hook()) {
            scene3d_run_hook(R.int_w, R.int_h);
            glDisable(GL_DEPTH_TEST);
            glBindVertexArray(R.vao);
        }
        renderer_draw_sprites();
    }

    glBindVertexArray(R.vao);
    GLuint final_tex = R.internal.color;
    if (s && s->fxaa) {
        glBindFramebuffer(GL_FRAMEBUFFER, R.post.fbo);
        glViewport(0, 0, R.int_w, R.int_h);
        glUseProgram(R.fxaa.prog);
        glUniform2f(R.fxaa_rcp, 1.0f / R.int_w, 1.0f / R.int_h);
        draw_pass(&R.fxaa, R.internal.color, kFull, false);
        final_tex = R.post.color;
    }

    glBindFramebuffer(GL_FRAMEBUFFER, 0);
    glDisable(GL_SCISSOR_TEST);
    glViewport(0, 0, out_w, out_h);
    glClearColor(0.0f, 0.0f, 0.0f, 1.0f);
    glClear(GL_COLOR_BUFFER_BIT);

    int vw = out_w, vh = out_h;
    if ((long)out_w * R.int_h > (long)out_h * R.int_w)
        vw = (int)((long)out_h * R.int_w / R.int_h);
    else
        vh = (int)((long)out_w * R.int_h / R.int_w);
    int vx = (out_w - vw) / 2;
    int vy = (out_h - vh) / 2;

    glEnable(GL_SCISSOR_TEST);
    glScissor(vx, vy, vw, vh);
    glViewport(vx, vy, vw, vh);

    int filter = s ? s->filter : SMK_FILTER_SHARP;
    glBindTexture(GL_TEXTURE_2D, final_tex);
    GLint f = (filter == SMK_FILTER_NEAREST) ? GL_NEAREST : GL_LINEAR;
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, f);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, f);

    glUseProgram(R.out.prog);
    glUniform2f(R.out_src, (float)R.int_w, (float)R.int_h);
    glUniform2f(R.out_dst, (float)vw, (float)vh);
    glUniform1i(R.out_sharp, filter == SMK_FILTER_SHARP ? 1 : 0);
    glUniform1f(R.out_scan, (s && s->scanlines) ? 1.0f : 0.0f);
    draw_pass(&R.out, final_tex, kFull, false);
    glDisable(GL_SCISSOR_TEST);

    u64 t_ui0 = armTicksToNs(armGetSystemTick());
    R.last_gl_ns = t_ui0 - t_gl0;
    draw_ui_overlay_pass(out_w, out_h);
    u64 t_ui1 = armTicksToNs(armGetSystemTick());
    R.last_ui_ns = t_ui1 - t_ui0;
    glViewport(0, 0, out_w, out_h);
}
