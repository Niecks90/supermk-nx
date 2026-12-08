#ifndef SNESRECOMP_MENU_OVERLAY_H
#define SNESRECOMP_MENU_OVERLAY_H

#include <stdint.h>
#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

struct SDL_Window;

void menu_overlay_init(struct SDL_Window *window, void *gl_context);
void menu_overlay_shutdown(void);
int  menu_overlay_process_event(const void *sdl_event);
void menu_overlay_render(void);
int  menu_overlay_is_active(void);
int  menu_overlay_get_menubar_height(void);
void menu_overlay_get_bar_color(int *r, int *g, int *b);
int  menu_overlay_quit_requested(void);

int  menu_overlay_take_reset(void);
int  menu_overlay_take_save_state(void);
int  menu_overlay_take_load_state(void);

int   menu_overlay_get_resolution(void);
int   menu_overlay_get_display_mode(void);
void  menu_overlay_set_resolution(int res);
void  menu_overlay_set_display_mode(int mode);
int   menu_overlay_get_vsync(void);
int   menu_overlay_get_aspect(void);
int   menu_overlay_get_wide_menus(void);
int   menu_overlay_get_fullscreen_m7(void);
int   menu_overlay_get_filter(void);
int   menu_overlay_get_fxaa(void);
int   menu_overlay_get_scanlines(void);
int   menu_overlay_get_show_fps(void);
float menu_overlay_get_volume(void);

int menu_overlay_key_for_button(int player, int snes_btn_idx);
int menu_overlay_pad_button_for_button(int player, int snes_btn_idx);

void menu_overlay_add_option(const char *menu, const char *label, const char *key,
                             int *value, int max, const char *const *choices,
                             const char *tooltip);

/* ---- Switch QoL Extensions ---- */
int   menu_overlay_get_minimap_pos(void);     /* 0=Bottom-Right, 1=Top-Right, 2=Bottom-Left, 3=Off */
float menu_overlay_get_minimap_opacity(void); /* 0.50f, 0.75f, 1.00f */
int   menu_overlay_get_2p_split(void);        /* 0=Vertical 16:9, 1=Horizontal Full, 2=Classic */
int   menu_overlay_get_control_scheme(void);  /* 0=Switch Natural, 1=Classic SNES */

/* Called by Switch platform / input layer */
void  menu_overlay_switch_init(const char *config_path, const char *fallback_config_path,
                               const char *savestate_dir);
void  menu_overlay_switch_toggle(void);
void  menu_overlay_switch_update(uint32_t newly_pressed_nav_mask, float fps, float frame_ms);
void  menu_overlay_switch_toast(const char *msg, int frames);
void  menu_overlay_switch_refresh_slots(void);
int   menu_overlay_take_save_slot(int *slot_out);
int   menu_overlay_take_load_slot(int *slot_out);
bool  menu_overlay_get_ui_overlay(const uint32_t **rgba, int *w, int *h, uint32_t *gen_out);

/* Missing ROM overlay control (used before ROM loads cleanly) */
void  menu_overlay_set_no_rom(bool missing, const char *expected_dir, const char *status_msg);
void  menu_overlay_set_quit(void);

#ifdef __cplusplus
}
#endif

#endif /* SNESRECOMP_MENU_OVERLAY_H */
