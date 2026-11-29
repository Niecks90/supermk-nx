#ifndef SMK_QOL_MENU_H
#define SMK_QOL_MENU_H

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
    SMK_VIEW_FULLSCREEN_MINIMAP = 0,
    SMK_VIEW_CLASSIC_SPLIT_MAP  = 1
} SmkViewMode;

typedef enum {
    SMK_QOL_ASPECT_4_3   = 0,
    SMK_QOL_ASPECT_16_10 = 1,
    SMK_QOL_ASPECT_16_9  = 2
} SmkAspectMode;

typedef enum {
    SMK_MINIMAP_BOTTOM_RIGHT = 0,
    SMK_MINIMAP_TOP_RIGHT    = 1,
    SMK_MINIMAP_BOTTOM_LEFT  = 2,
    SMK_MINIMAP_OFF          = 3
} SmkMinimapPos;

typedef enum {
    SMK_SPLIT_VERTICAL_16_9   = 0,
    SMK_SPLIT_HORIZONTAL_FULL = 1,
    SMK_SPLIT_CLASSIC         = 2
} SmkSplitMode;

typedef enum {
    SMK_QOL_FILTER_SHARP_4X     = 0,
    SMK_QOL_FILTER_NEAREST      = 1,
    SMK_QOL_FILTER_BILINEAR     = 2,
    SMK_QOL_FILTER_CRT_SCANLINES = 3
} SmkVideoFilter;

typedef enum {
    SMK_CTRL_SWITCH_NATURAL = 0,
    SMK_CTRL_CLASSIC_SNES   = 1
} SmkControlScheme;

typedef struct {
    SmkViewMode   viewMode;
    SmkAspectMode aspectRatio;
    SmkMinimapPos minimapPos;
    int           minimapOpacity; /* 50, 75, 100 */
    SmkSplitMode  splitMode;
} SmkRenderConfig;

#define SMK_MAX_NEO_OPTIONS 16

typedef struct {
    const char *menu;
    const char *label;
    const char *key;
    int        *value;
    int         max;
} NeoOptEntry;

typedef struct {
    SmkRenderConfig  render;
    SmkVideoFilter   videoFilter;
    bool             fxaa;
    bool             showFps;
    bool             vsync;
    SmkControlScheme controlScheme;
    NeoOptEntry      neoOpts[SMK_MAX_NEO_OPTIONS];
    int              neoOptCount;
} SmkAppConfig;

typedef enum {
    QOL_ACTION_NONE = 0,
    QOL_ACTION_RESUME,
    QOL_ACTION_SAVE_STATE,
    QOL_ACTION_LOAD_STATE,
    QOL_ACTION_RESET_GAME,
    QOL_ACTION_EXIT_APP,
    QOL_ACTION_CONFIG_CHANGED
} QolAction;

typedef struct {
    bool isOpen;
    int  selectedIndex;
    int  scrollOffset;
    int  stateSlot; /* 1..5 */
    bool slotExists[5];
    char toastText[64];
    int  toastFrames;
} QolMenuState;

void qol_config_defaults(SmkAppConfig *cfg);
void qol_config_register_neo_option(SmkAppConfig *cfg, const char *menu, const char *label,
                                    const char *key, int *value, int max);
bool qol_config_load(SmkAppConfig *cfg, const char *primaryPath, const char *fallbackPath);
bool qol_config_save(const SmkAppConfig *cfg, const char *path);

void qol_menu_init(QolMenuState *m, const char *savestateDir);
void qol_menu_refresh_slots(QolMenuState *m, const char *savestateDir);
void qol_menu_toast(QolMenuState *m, const char *msg, int frames);

enum {
    QOL_NAV_UP    = 1 << 0,
    QOL_NAV_DOWN  = 1 << 1,
    QOL_NAV_LEFT  = 1 << 2,
    QOL_NAV_RIGHT = 1 << 3,
    QOL_NAV_A     = 1 << 4,
    QOL_NAV_B     = 1 << 5
};

QolAction qol_menu_update(QolMenuState *m, SmkAppConfig *cfg, uint32_t newlyPressedMask, int *outSlot);

void qol_menu_render(const QolMenuState *m, const SmkAppConfig *cfg, uint32_t *buf, int bufW, int bufH);
void qol_overlay_render_hud(const QolMenuState *m, const SmkAppConfig *cfg, float fps, float frameMs,
                            uint32_t *buf, int bufW, int bufH);
void qol_render_no_rom_screen(uint32_t *buf, int bufW, int bufH,
                              const char *expectedDir, const char *romStatusMsg);

#ifdef __cplusplus
}
#endif

#endif /* SMK_QOL_MENU_H */
