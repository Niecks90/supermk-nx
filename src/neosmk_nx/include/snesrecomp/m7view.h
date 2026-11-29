#ifndef SNESRECOMP_M7VIEW_H
#define SNESRECOMP_M7VIEW_H

#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

#define M7VIEW_MAX_BANDS 4

#define M7VIEW_NEAR_Z 1.0f
#define M7VIEW_FAR_Z  2048.0f

typedef struct {
    int   line0, line1;     /* first / last scanline of the band (1-based) */
    bool  perspective;      /* false = flat (scale constant down the band) */
    bool  chase;            /* perspective with the horizon at the top of the band */
    float cam[2];           /* camera ground position */
    float height;           /* H: camera height above the ground */
    float fwd[2];           /* F: unit forward on the ground plane */
    float right[2];         /* R: unit screen-right on the ground plane */
    float focal;            /* f: pixels */
    float horizon;          /* y_h: scanline of the horizon */
    float rms_line;         /* fit quality, pixels */
    float rms_col;
    int   draw_line0, draw_line1;
    float brightness;       /* screen brightness the band was drawn with, 0..1 */
} M7Band;

/* How the frame is presented. */
enum {
    M7_LAYOUT_NATIVE = 0,      /* the SNES picture as-is */
    M7_LAYOUT_FULLSCREEN = 1,  /* 1-player race: full-screen GPU floor + sky */
    M7_LAYOUT_SPLIT_VERT = 2,  /* 2-player race: left/right side-by-side GPU floor + sky */
};

typedef struct {
    int    cols;            /* picture width in SNES columns (256 + 2*ext) */
    int    lines;           /* picture height (224, or 239 with overscan) */
    int    nbands;
    M7Band band[M7VIEW_MAX_BANDS];
    int    layout;          /* M7_LAYOUT_* */
    int    line_offset;     /* full-screen: SNES line y is presented at y + line_offset */
    int    top_skip;        /* full-screen: blank lines dropped from the top of the band */
    float  sky[3];          /* full-screen: sky colour above the band (0..1) */
} M7View;

const M7View *snesrecomp_m7_view(void);

void m7view_clip_matrix(const M7View *v, const M7Band *b, float near_z, float far_z,
                        float out[16]);

bool m7view_project(const M7View *v, const M7Band *b, float x, float y, float z,
                    float *col, float *line);

const M7Band *m7view_band_at(const M7View *v, int line);

#ifdef __cplusplus
}
#endif

#endif /* SNESRECOMP_M7VIEW_H */
