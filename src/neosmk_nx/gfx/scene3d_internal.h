/* scene3d_internal.h — renderer-side entry points of the 3D layer. */
#ifndef SNESRECOMP_SCENE3D_INTERNAL_H
#define SNESRECOMP_SCENE3D_INTERNAL_H

#include <stdbool.h>

bool scene3d_init(void);
void scene3d_shutdown(void);
bool scene3d_has_hook(void);
void scene3d_run_hook(int target_w, int target_h);

/* Restrict scene3d output + scissor horizontally & filter chase bands (-1 = all). */
void scene3d_set_split_pass(int vp_x, int vp_w, float scale_x, int band_filter);
int  scene3d_get_band_filter(void);

#endif /* SNESRECOMP_SCENE3D_INTERNAL_H */
