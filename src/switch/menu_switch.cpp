/*
 * menu_switch.cpp — Bridge between NeoSMK's menu_overlay.h C API and our
 * Switch QoL menu + config.ini persistence + 640x360 RGBA8888 overlay surface.
 */
#include "snesrecomp/menu_overlay.h"
#include "snesrecomp/snesrecomp.h"
#include "gfx/renderer.h"
#include "ui/qol_menu.h"

#include <cstdio>
#include <cstring>

#define UI_OV_W 640
#define UI_OV_H 360

static SmkAppConfig s_cfg;
static QolMenuState s_menu;
static bool s_cfg_inited = false;
static char s_cfg_path[512] = "sdmc:/switch/smk-nx/config.ini";
static char s_savestate_dir[512] = "sdmc:/switch/smk-nx/savestates";

static bool s_quit = false;
static bool s_take_reset = false;
static bool s_take_save = false;
static bool s_take_load = false;
static int  s_pending_slot = 1;

static bool s_no_rom = false;
static char s_expected_dir[512] = "sdmc:/switch/smk-nx/";
static char s_rom_status[256] = "";

static uint32_t s_overlay_buf[UI_OV_W * UI_OV_H];
static bool s_overlay_has_pixels = false;

static void ensure_defaults(void) {
    if (!s_cfg_inited) {
        std::memset(&s_cfg, 0, sizeof(s_cfg));
        qol_config_defaults(&s_cfg);
        qol_menu_init(&s_menu, NULL);
        s_cfg_inited = true;
    }
}

static void sync_neo_minimap_flag(void) {
    for (int i = 0; i < s_cfg.neoOptCount; i++) {
        if (std::strcmp(s_cfg.neoOpts[i].key, "neo_minimap") == 0 && s_cfg.neoOpts[i].value) {
            *s_cfg.neoOpts[i].value = (s_cfg.render.minimapPos == SMK_MINIMAP_OFF) ? 0 : 1;
        }
    }
}

extern "C" {

void menu_overlay_init(struct SDL_Window *window, void *gl_context) {
    (void)window;
    (void)gl_context;
    ensure_defaults();
}

void menu_overlay_shutdown(void) {}

int menu_overlay_process_event(const void *sdl_event) {
    (void)sdl_event;
    return 0;
}

void menu_overlay_render(void) {}

int menu_overlay_is_active(void) {
    return (s_menu.isOpen || s_no_rom) ? 1 : 0;
}

int menu_overlay_get_menubar_height(void) { return 0; }
void menu_overlay_get_bar_color(int *r, int *g, int *b) { if (r) *r = 0; if (g) *g = 0; if (b) *b = 0; }
int menu_overlay_quit_requested(void) { return s_quit ? 1 : 0; }

int menu_overlay_take_reset(void) {
    int r = s_take_reset ? 1 : 0;
    s_take_reset = false;
    return r;
}

int menu_overlay_take_save_state(void) {
    int r = s_take_save ? 1 : 0;
    s_take_save = false;
    return r;
}

int menu_overlay_take_load_state(void) {
    int r = s_take_load ? 1 : 0;
    s_take_load = false;
    return r;
}

int menu_overlay_take_save_slot(int *slot_out) {
    if (!s_take_save) return 0;
    if (slot_out) *slot_out = s_pending_slot;
    s_take_save = false;
    return 1;
}

int menu_overlay_take_load_slot(int *slot_out) {
    if (!s_take_load) return 0;
    if (slot_out) *slot_out = s_pending_slot;
    s_take_load = false;
    return 1;
}

int  menu_overlay_get_resolution(void) { return 1; }
int  menu_overlay_get_display_mode(void) { return 1; }
void menu_overlay_set_resolution(int res) { (void)res; }
void menu_overlay_set_display_mode(int mode) { (void)mode; }

int menu_overlay_get_vsync(void) {
    ensure_defaults();
    return s_cfg.vsync ? 1 : 0;
}

int menu_overlay_get_aspect(void) {
    ensure_defaults();
    if (s_cfg.render.aspectRatio == SMK_QOL_ASPECT_4_3) return SNESRECOMP_ASPECT_4_3;
    if (s_cfg.render.aspectRatio == SMK_QOL_ASPECT_16_10) return SNESRECOMP_ASPECT_16_10;
    return SNESRECOMP_ASPECT_16_9;
}

int menu_overlay_get_wide_menus(void) {
    ensure_defaults();
    return s_cfg.render.aspectRatio != SMK_QOL_ASPECT_4_3 ? 1 : 0;
}

int menu_overlay_get_fullscreen_m7(void) {
    ensure_defaults();
    return s_cfg.render.viewMode == SMK_VIEW_FULLSCREEN_MINIMAP ? 1 : 0;
}

int menu_overlay_get_filter(void) {
    ensure_defaults();
    switch (s_cfg.videoFilter) {
        case SMK_QOL_FILTER_NEAREST:  return SMK_FILTER_NEAREST;
        case SMK_QOL_FILTER_BILINEAR: return SMK_FILTER_LINEAR;
        case SMK_QOL_FILTER_SHARP_4X:
        case SMK_QOL_FILTER_CRT_SCANLINES:
        default:                      return SMK_FILTER_SHARP;
    }
}

int menu_overlay_get_fxaa(void) {
    ensure_defaults();
    return s_cfg.fxaa ? 1 : 0;
}

int menu_overlay_get_scanlines(void) {
    ensure_defaults();
    return s_cfg.videoFilter == SMK_QOL_FILTER_CRT_SCANLINES ? 1 : 0;
}

int menu_overlay_get_show_fps(void) {
    ensure_defaults();
    return s_cfg.showFps ? 1 : 0;
}

float menu_overlay_get_volume(void) { return 1.0f; }

int menu_overlay_key_for_button(int player, int snes_btn_idx) { (void)player; (void)snes_btn_idx; return -1; }
int menu_overlay_pad_button_for_button(int player, int snes_btn_idx) { (void)player; (void)snes_btn_idx; return -1; }

void menu_overlay_add_option(const char *menu, const char *label, const char *key,
                             int *value, int max, const char *const *choices,
                             const char *tooltip) {
    (void)choices;
    (void)tooltip;
    ensure_defaults();
    qol_config_register_neo_option(&s_cfg, menu, label, key, value, max);
}

int menu_overlay_get_minimap_pos(void) {
    ensure_defaults();
    return (int)s_cfg.render.minimapPos;
}

float menu_overlay_get_minimap_opacity(void) {
    ensure_defaults();
    return (float)s_cfg.render.minimapOpacity / 100.0f;
}

int menu_overlay_get_2p_split(void) {
    ensure_defaults();
    return (int)s_cfg.render.splitMode;
}

int menu_overlay_get_control_scheme(void) {
    ensure_defaults();
    return (int)s_cfg.controlScheme;
}

void menu_overlay_switch_init(const char *config_path, const char *fallback_config_path,
                              const char *savestate_dir) {
    ensure_defaults();
    if (config_path) std::snprintf(s_cfg_path, sizeof(s_cfg_path), "%s", config_path);
    if (savestate_dir) std::snprintf(s_savestate_dir, sizeof(s_savestate_dir), "%s", savestate_dir);
    qol_config_load(&s_cfg, config_path, fallback_config_path);
    sync_neo_minimap_flag();
    qol_menu_init(&s_menu, s_savestate_dir);
}

void menu_overlay_switch_toggle(void) {
    ensure_defaults();
    s_menu.isOpen = !s_menu.isOpen;
    if (s_menu.isOpen) {
        qol_menu_refresh_slots(&s_menu, s_savestate_dir);
    }
}

void menu_overlay_switch_update(uint32_t newly_pressed_nav_mask, float fps, float frame_ms) {
    ensure_defaults();
    if (s_menu.toastFrames > 0) s_menu.toastFrames--;

    if (s_no_rom) {
        qol_render_no_rom_screen(s_overlay_buf, UI_OV_W, UI_OV_H, s_expected_dir, s_rom_status);
        s_overlay_has_pixels = true;
        return;
    }

    if (s_menu.isOpen) {
        int slot = s_menu.stateSlot;
        QolAction act = qol_menu_update(&s_menu, &s_cfg, newly_pressed_nav_mask, &slot);
        switch (act) {
            case QOL_ACTION_CONFIG_CHANGED:
                sync_neo_minimap_flag();
                qol_config_save(&s_cfg, s_cfg_path);
                break;
            case QOL_ACTION_SAVE_STATE:
                s_pending_slot = slot;
                s_take_save = true;
                break;
            case QOL_ACTION_LOAD_STATE:
                s_pending_slot = slot;
                s_take_load = true;
                break;
            case QOL_ACTION_RESET_GAME:
                s_take_reset = true;
                break;
            case QOL_ACTION_EXIT_APP:
                s_quit = true;
                break;
            default:
                break;
        }
        qol_menu_render(&s_menu, &s_cfg, s_overlay_buf, UI_OV_W, UI_OV_H);
        s_overlay_has_pixels = true;
    } else if (s_cfg.showFps || s_menu.toastFrames > 0) {
        qol_overlay_render_hud(&s_menu, &s_cfg, fps, frame_ms, s_overlay_buf, UI_OV_W, UI_OV_H);
        s_overlay_has_pixels = true;
    } else {
        s_overlay_has_pixels = false;
    }
}

void menu_overlay_switch_toast(const char *msg, int frames) {
    ensure_defaults();
    qol_menu_toast(&s_menu, msg, frames);
}

void menu_overlay_switch_refresh_slots(void) {
    ensure_defaults();
    qol_menu_refresh_slots(&s_menu, s_savestate_dir);
}

bool menu_overlay_get_ui_overlay(const uint32_t **rgba, int *w, int *h) {
    if (!s_overlay_has_pixels) return false;
    if (rgba) *rgba = s_overlay_buf;
    if (w) *w = UI_OV_W;
    if (h) *h = UI_OV_H;
    return true;
}

void menu_overlay_set_no_rom(bool missing, const char *expected_dir, const char *status_msg) {
    ensure_defaults();
    s_no_rom = missing;
    if (expected_dir) std::snprintf(s_expected_dir, sizeof(s_expected_dir), "%s", expected_dir);
    if (status_msg) std::snprintf(s_rom_status, sizeof(s_rom_status), "%s", status_msg);
}

void menu_overlay_set_quit(void) {
    s_quit = true;
}

} /* extern "C" */
