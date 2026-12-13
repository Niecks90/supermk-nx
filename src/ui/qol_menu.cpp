#include "qol_menu.h"
#include "bitmap_font.h"

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <string>

static std::string trim_ws(const std::string &s) {
    size_t a = 0;
    while (a < s.size() && std::isspace((unsigned char)s[a])) a++;
    size_t b = s.size();
    while (b > a && std::isspace((unsigned char)s[b - 1])) b--;
    return s.substr(a, b - a);
}

static bool parse_bool(const std::string &v) {
    return (v == "1" || v == "true" || v == "on");
}

void qol_config_defaults(SmkAppConfig *cfg) {
    cfg->render.viewMode = SMK_VIEW_FULLSCREEN_MINIMAP;
    cfg->render.aspectRatio = SMK_QOL_ASPECT_16_9;
    cfg->render.minimapPos = SMK_MINIMAP_BOTTOM_RIGHT;
    cfg->render.minimapOpacity = 75;
    cfg->render.splitMode = SMK_SPLIT_VERTICAL_16_9;
    cfg->videoFilter = SMK_QOL_FILTER_SHARP_4X;
    cfg->fxaa = false;
    cfg->showFps = false;
    cfg->vsync = true;
    cfg->controlScheme = SMK_CTRL_SWITCH_NATURAL;
}

void qol_config_register_neo_option(SmkAppConfig *cfg, const char *menu, const char *label,
                                    const char *key, int *value, int max) {
    if (!cfg || !key || !value) return;
    for (int i = 0; i < cfg->neoOptCount; i++) {
        if (std::strcmp(cfg->neoOpts[i].key, key) == 0) {
            cfg->neoOpts[i].value = value;
            cfg->neoOpts[i].max = max;
            return;
        }
    }
    if (cfg->neoOptCount >= SMK_MAX_NEO_OPTIONS) return;
    NeoOptEntry *e = &cfg->neoOpts[cfg->neoOptCount++];
    e->menu = menu;
    e->label = label;
    e->key = key;
    e->value = value;
    e->max = max;
}

bool qol_config_load(SmkAppConfig *cfg, const char *primaryPath, const char *fallbackPath) {
    qol_config_defaults(cfg);
    std::ifstream file;
    if (primaryPath) file.open(primaryPath);
    if (!file.is_open() && fallbackPath) {
        file.clear();
        file.open(fallbackPath);
    }
    if (!file.is_open()) return false;

    std::string line;
    while (std::getline(file, line)) {
        size_t hash = line.find('#');
        if (hash != std::string::npos) line.resize(hash);
        line = trim_ws(line);
        if (line.empty()) continue;

        size_t eq = line.find('=');
        if (eq == std::string::npos) continue;
        std::string key = trim_ws(line.substr(0, eq));
        std::string val = trim_ws(line.substr(eq + 1));

        if (key == "view_mode") {
            cfg->render.viewMode = (val == "classic") ? SMK_VIEW_CLASSIC_SPLIT_MAP : SMK_VIEW_FULLSCREEN_MINIMAP;
        } else if (key == "aspect_ratio") {
            if (val == "4:3") cfg->render.aspectRatio = SMK_QOL_ASPECT_4_3;
            else if (val == "16:10") cfg->render.aspectRatio = SMK_QOL_ASPECT_16_10;
            else cfg->render.aspectRatio = SMK_QOL_ASPECT_16_9;
        } else if (key == "minimap_pos") {
            if (val == "top_right") cfg->render.minimapPos = SMK_MINIMAP_TOP_RIGHT;
            else if (val == "bottom_left") cfg->render.minimapPos = SMK_MINIMAP_BOTTOM_LEFT;
            else if (val == "off") cfg->render.minimapPos = SMK_MINIMAP_OFF;
            else cfg->render.minimapPos = SMK_MINIMAP_BOTTOM_RIGHT;
        } else if (key == "minimap_opacity") {
            int op = std::atoi(val.c_str());
            if (op == 50 || op == 75 || op == 100) cfg->render.minimapOpacity = op;
        } else if (key == "split_mode") {
            if (val == "horizontal") cfg->render.splitMode = SMK_SPLIT_HORIZONTAL_FULL;
            else if (val == "classic") cfg->render.splitMode = SMK_SPLIT_CLASSIC;
            else cfg->render.splitMode = SMK_SPLIT_VERTICAL_16_9;
        } else if (key == "video_filter") {
            if (val == "nearest") cfg->videoFilter = SMK_QOL_FILTER_NEAREST;
            else if (val == "bilinear") cfg->videoFilter = SMK_QOL_FILTER_BILINEAR;
            else if (val == "crt") cfg->videoFilter = SMK_QOL_FILTER_CRT_SCANLINES;
            else cfg->videoFilter = SMK_QOL_FILTER_SHARP_4X;
        } else if (key == "fxaa") {
            cfg->fxaa = parse_bool(val);
        } else if (key == "show_fps") {
            cfg->showFps = parse_bool(val);
        } else if (key == "vsync") {
            cfg->vsync = parse_bool(val);
        } else if (key == "control_scheme") {
            cfg->controlScheme = (val == "classic_snes") ? SMK_CTRL_CLASSIC_SNES : SMK_CTRL_SWITCH_NATURAL;
        } else {
            for (int i = 0; i < cfg->neoOptCount; i++) {
                if (key == cfg->neoOpts[i].key && cfg->neoOpts[i].value) {
                    int v = (val == "on" || val == "true") ? 1 :
                            (val == "off" || val == "false") ? 0 : std::atoi(val.c_str());
                    if (v < 0) v = 0;
                    if (v > cfg->neoOpts[i].max) v = cfg->neoOpts[i].max;
                    *cfg->neoOpts[i].value = v;
                    break;
                }
            }
        }
    }
    return true;
}

bool qol_config_save(const SmkAppConfig *cfg, const char *path) {
    if (!path) return false;
    FILE *f = std::fopen(path, "w");
    if (!f) return false;

    const char *viewStr = (cfg->render.viewMode == SMK_VIEW_CLASSIC_SPLIT_MAP) ? "classic" : "fullscreen";
    const char *aspectStr = "16:9";
    if (cfg->render.aspectRatio == SMK_QOL_ASPECT_4_3) aspectStr = "4:3";
    else if (cfg->render.aspectRatio == SMK_QOL_ASPECT_16_10) aspectStr = "16:10";

    const char *mmPosStr = "bottom_right";
    if (cfg->render.minimapPos == SMK_MINIMAP_TOP_RIGHT) mmPosStr = "top_right";
    else if (cfg->render.minimapPos == SMK_MINIMAP_BOTTOM_LEFT) mmPosStr = "bottom_left";
    else if (cfg->render.minimapPos == SMK_MINIMAP_OFF) mmPosStr = "off";

    const char *splitStr = "vertical";
    if (cfg->render.splitMode == SMK_SPLIT_HORIZONTAL_FULL) splitStr = "horizontal";
    else if (cfg->render.splitMode == SMK_SPLIT_CLASSIC) splitStr = "classic";

    const char *filterStr = "sharp4x";
    if (cfg->videoFilter == SMK_QOL_FILTER_NEAREST) filterStr = "nearest";
    else if (cfg->videoFilter == SMK_QOL_FILTER_BILINEAR) filterStr = "bilinear";
    else if (cfg->videoFilter == SMK_QOL_FILTER_CRT_SCANLINES) filterStr = "crt";

    const char *ctrlStr = (cfg->controlScheme == SMK_CTRL_CLASSIC_SNES) ? "classic_snes" : "switch_natural";

    std::fprintf(f, "# Super Mario Kart NX (NeoSMK) Configuration\n");
    std::fprintf(f, "view_mode = %s\n", viewStr);
    std::fprintf(f, "aspect_ratio = %s\n", aspectStr);
    std::fprintf(f, "minimap_pos = %s\n", mmPosStr);
    std::fprintf(f, "minimap_opacity = %d\n", cfg->render.minimapOpacity);
    std::fprintf(f, "split_mode = %s\n", splitStr);
    std::fprintf(f, "video_filter = %s\n", filterStr);
    std::fprintf(f, "fxaa = %s\n", cfg->fxaa ? "on" : "off");
    std::fprintf(f, "show_fps = %s\n", cfg->showFps ? "on" : "off");
    std::fprintf(f, "vsync = %s\n", cfg->vsync ? "on" : "off");
    std::fprintf(f, "control_scheme = %s\n", ctrlStr);
    for (int i = 0; i < cfg->neoOptCount; i++) {
        if (cfg->neoOpts[i].value) {
            std::fprintf(f, "%s = %d\n", cfg->neoOpts[i].key, *cfg->neoOpts[i].value);
        }
    }
    std::fclose(f);
    return true;
}

void qol_menu_refresh_slots(QolMenuState *m, const char *savestateDir) {
    for (int i = 0; i < 5; i++) {
        char path[512];
        std::snprintf(path, sizeof(path), "%s/slot_%d.state", savestateDir, i + 1);
        FILE *f = std::fopen(path, "rb");
        m->slotExists[i] = (f != nullptr);
        if (f) std::fclose(f);
    }
}

void qol_menu_init(QolMenuState *m, const char *savestateDir) {
    std::memset(m, 0, sizeof(*m));
    m->stateSlot = 1;
    if (savestateDir) qol_menu_refresh_slots(m, savestateDir);
}

void qol_menu_toast(QolMenuState *m, const char *msg, int frames) {
    std::snprintf(m->toastText, sizeof(m->toastText), "%s", msg ? msg : "");
    m->toastFrames = frames;
}

enum {
    FIXED_RESUME = 0,
    FIXED_VIEW_MODE,
    FIXED_ASPECT_RATIO,
    FIXED_MINIMAP_POS,
    FIXED_MINIMAP_OPACITY,
    FIXED_SPLIT_MODE,
    FIXED_VIDEO_FILTER,
    FIXED_FXAA,
    FIXED_SHOW_FPS,
    FIXED_VSYNC,
    FIXED_CONTROLS,
    FIXED_STATE_SLOT,
    FIXED_SAVE_STATE,
    FIXED_LOAD_STATE,
    FIXED_RESET_GAME,
    FIXED_EXIT_APP,
    FIXED_COUNT
};

static int neo_visible_indices(const SmkAppConfig *cfg, int out_indices[SMK_MAX_NEO_OPTIONS]) {
    int n = 0;
    for (int i = 0; i < cfg->neoOptCount; i++) {
        /* neo_minimap & neo_debug_markers are redundant or debug clutter */
        if (std::strcmp(cfg->neoOpts[i].key, "neo_minimap") == 0) continue;
        if (std::strcmp(cfg->neoOpts[i].key, "neo_debug_markers") == 0) continue;
        out_indices[n++] = i;
    }
    return n;
}

#define NEO_INSERT_AFTER FIXED_SPLIT_MODE
#define VISIBLE_ROWS 14

QolAction qol_menu_update(QolMenuState *m, SmkAppConfig *cfg, uint32_t newlyPressedMask, int *outSlot) {
    if (outSlot) *outSlot = m->stateSlot;
    int neoIdx[SMK_MAX_NEO_OPTIONS];
    int nNeo = neo_visible_indices(cfg, neoIdx);
    int totalItems = FIXED_COUNT + nNeo;

    if (newlyPressedMask & QOL_NAV_B) {
        m->isOpen = false;
        return QOL_ACTION_RESUME;
    }
    if (newlyPressedMask & QOL_NAV_UP) {
        m->selectedIndex = (m->selectedIndex + totalItems - 1) % totalItems;
    }
    if (newlyPressedMask & QOL_NAV_DOWN) {
        m->selectedIndex = (m->selectedIndex + 1) % totalItems;
    }
    if (m->selectedIndex < m->scrollOffset) {
        m->scrollOffset = m->selectedIndex;
    } else if (m->selectedIndex >= m->scrollOffset + VISIBLE_ROWS) {
        m->scrollOffset = m->selectedIndex - VISIBLE_ROWS + 1;
    }

    int dir = 0;
    if (newlyPressedMask & QOL_NAV_LEFT) dir = -1;
    if (newlyPressedMask & QOL_NAV_RIGHT) dir = +1;
    bool activate = (newlyPressedMask & QOL_NAV_A) != 0;
    if (dir == 0 && !activate) return QOL_ACTION_NONE;
    if (activate && dir == 0) dir = 1;

    int sel = m->selectedIndex;
    if (sel > NEO_INSERT_AFTER && sel <= NEO_INSERT_AFTER + nNeo) {
        int ni = neoIdx[sel - NEO_INSERT_AFTER - 1];
        NeoOptEntry *opt = &cfg->neoOpts[ni];
        if (opt->value) {
            int maxv = opt->max <= 1 ? 1 : opt->max;
            *opt->value = (*opt->value + dir + maxv + 1) % (maxv + 1);
            return QOL_ACTION_CONFIG_CHANGED;
        }
        return QOL_ACTION_NONE;
    }

    int fixedId = (sel <= NEO_INSERT_AFTER) ? sel : (sel - nNeo);
    switch (fixedId) {
        case FIXED_RESUME:
            if (activate) { m->isOpen = false; return QOL_ACTION_RESUME; }
            break;
        case FIXED_VIEW_MODE:
            cfg->render.viewMode = (cfg->render.viewMode == SMK_VIEW_FULLSCREEN_MINIMAP)
                ? SMK_VIEW_CLASSIC_SPLIT_MAP : SMK_VIEW_FULLSCREEN_MINIMAP;
            return QOL_ACTION_CONFIG_CHANGED;
        case FIXED_ASPECT_RATIO: {
            int v = ((int)cfg->render.aspectRatio + dir + 3) % 3;
            cfg->render.aspectRatio = (SmkAspectMode)v;
            return QOL_ACTION_CONFIG_CHANGED;
        }
        case FIXED_MINIMAP_POS: {
            int v = ((int)cfg->render.minimapPos + dir + 4) % 4;
            cfg->render.minimapPos = (SmkMinimapPos)v;
            return QOL_ACTION_CONFIG_CHANGED;
        }
        case FIXED_MINIMAP_OPACITY: {
            static const int ops[3] = {50, 75, 100};
            int idx = (cfg->render.minimapOpacity == 50) ? 0 : (cfg->render.minimapOpacity == 75 ? 1 : 2);
            idx = (idx + dir + 3) % 3;
            cfg->render.minimapOpacity = ops[idx];
            return QOL_ACTION_CONFIG_CHANGED;
        }
        case FIXED_SPLIT_MODE: {
            int v = ((int)cfg->render.splitMode + dir + 3) % 3;
            cfg->render.splitMode = (SmkSplitMode)v;
            return QOL_ACTION_CONFIG_CHANGED;
        }
        case FIXED_VIDEO_FILTER: {
            int v = ((int)cfg->videoFilter + dir + 4) % 4;
            cfg->videoFilter = (SmkVideoFilter)v;
            return QOL_ACTION_CONFIG_CHANGED;
        }
        case FIXED_FXAA:
            cfg->fxaa = !cfg->fxaa;
            return QOL_ACTION_CONFIG_CHANGED;
        case FIXED_SHOW_FPS:
            cfg->showFps = !cfg->showFps;
            return QOL_ACTION_CONFIG_CHANGED;
        case FIXED_VSYNC:
            cfg->vsync = !cfg->vsync;
            return QOL_ACTION_CONFIG_CHANGED;
        case FIXED_CONTROLS:
            cfg->controlScheme = (cfg->controlScheme == SMK_CTRL_SWITCH_NATURAL)
                ? SMK_CTRL_CLASSIC_SNES : SMK_CTRL_SWITCH_NATURAL;
            return QOL_ACTION_CONFIG_CHANGED;
        case FIXED_STATE_SLOT:
            m->stateSlot = ((m->stateSlot - 1 + dir + 5) % 5) + 1;
            if (outSlot) *outSlot = m->stateSlot;
            break;
        case FIXED_SAVE_STATE:
            if (activate) return QOL_ACTION_SAVE_STATE;
            break;
        case FIXED_LOAD_STATE:
            if (activate) return QOL_ACTION_LOAD_STATE;
            break;
        case FIXED_RESET_GAME:
            if (activate) { m->isOpen = false; return QOL_ACTION_RESET_GAME; }
            break;
        case FIXED_EXIT_APP:
            if (activate) return QOL_ACTION_EXIT_APP;
            break;
    }
    return QOL_ACTION_NONE;
}

static void format_fixed_row(int fixedId, const QolMenuState *m, const SmkAppConfig *cfg,
                             const char **outLabel, char *outVal, size_t outValSz) {
    static const char *kLabels[FIXED_COUNT] = {
        "Resume Game",
        "View Mode (1P)",
        "Aspect Ratio",
        "Minimap Position",
        "Minimap Opacity",
        "2P Split-Screen",
        "Video Filter",
        "FXAA Anti-Aliasing",
        "FPS / Frame-Time HUD",
        "VSync (60 FPS Lock)",
        "Control Scheme",
        "Save State Slot",
        "Save State",
        "Load State",
        "Reset Game",
        "Exit to Homebrew Menu"
    };
    *outLabel = kLabels[fixedId];
    outVal[0] = '\0';

    switch (fixedId) {
        case FIXED_VIEW_MODE:
            std::snprintf(outVal, outValSz, "%s",
                          cfg->render.viewMode == SMK_VIEW_FULLSCREEN_MINIMAP ? "Fullscreen + Minimap" : "Classic Split-Map");
            break;
        case FIXED_ASPECT_RATIO:
            std::snprintf(outVal, outValSz, "%s",
                          cfg->render.aspectRatio == SMK_QOL_ASPECT_4_3 ? "Classic 4:3" :
                          cfg->render.aspectRatio == SMK_QOL_ASPECT_16_10 ? "16:10 Wide" : "16:9 Widescreen");
            break;
        case FIXED_MINIMAP_POS:
            std::snprintf(outVal, outValSz, "%s",
                          cfg->render.minimapPos == SMK_MINIMAP_TOP_RIGHT ? "Top-Right" :
                          cfg->render.minimapPos == SMK_MINIMAP_BOTTOM_LEFT ? "Bottom-Left" :
                          cfg->render.minimapPos == SMK_MINIMAP_OFF ? "Off" : "Bottom-Right");
            break;
        case FIXED_MINIMAP_OPACITY:
            std::snprintf(outVal, outValSz, "%d%%", cfg->render.minimapOpacity);
            break;
        case FIXED_SPLIT_MODE:
            std::snprintf(outVal, outValSz, "%s",
                          cfg->render.splitMode == SMK_SPLIT_HORIZONTAL_FULL ? "Horizontal Full" :
                          cfg->render.splitMode == SMK_SPLIT_CLASSIC ? "Classic" : "Vertical 16:9");
            break;
        case FIXED_VIDEO_FILTER:
            std::snprintf(outVal, outValSz, "%s",
                          cfg->videoFilter == SMK_QOL_FILTER_NEAREST ? "Nearest" :
                          cfg->videoFilter == SMK_QOL_FILTER_BILINEAR ? "Bilinear" :
                          cfg->videoFilter == SMK_QOL_FILTER_CRT_SCANLINES ? "CRT Scanlines" : "Sharp-Bilinear");
            break;
        case FIXED_FXAA:
            std::snprintf(outVal, outValSz, "%s", cfg->fxaa ? "On" : "Off");
            break;
        case FIXED_SHOW_FPS:
            std::snprintf(outVal, outValSz, "%s", cfg->showFps ? "On" : "Off");
            break;
        case FIXED_VSYNC:
            std::snprintf(outVal, outValSz, "%s", cfg->vsync ? "On" : "Off");
            break;
        case FIXED_CONTROLS:
            std::snprintf(outVal, outValSz, "%s",
                          cfg->controlScheme == SMK_CTRL_SWITCH_NATURAL
                              ? "Switch: A=Accel, X=Item"
                              : "SNES: B=Accel, A=Item");
            break;
        case FIXED_STATE_SLOT:
            std::snprintf(outVal, outValSz, "Slot %d (%s)", m->stateSlot,
                          m->slotExists[m->stateSlot - 1] ? "Saved" : "Empty");
            break;
        case FIXED_SAVE_STATE:
            std::snprintf(outVal, outValSz, "[Press A]");
            break;
        case FIXED_LOAD_STATE:
            std::snprintf(outVal, outValSz, "%s", m->slotExists[m->stateSlot - 1] ? "[Press A]" : "[Empty]");
            break;
        case FIXED_RESET_GAME:
        case FIXED_EXIT_APP:
            std::snprintf(outVal, outValSz, "[Press A]");
            break;
        default:
            break;
    }
}

void qol_menu_render(const QolMenuState *m, const SmkAppConfig *cfg, uint32_t *buf, int bufW, int bufH) {
    ui_fill_rect(buf, bufW, bufW, bufH, 0, 0, bufW, bufH, 0xB8080A12u);

    const int panelW = 520;
    const int panelH = 318;
    const int px = (bufW - panelW) / 2;
    const int py = (bufH - panelH) / 2;

    ui_fill_rect(buf, bufW, bufW, bufH, px, py, panelW, panelH, 0xEC121624u);
    ui_draw_rect_border(buf, bufW, bufW, bufH, px, py, panelW, panelH, 2, 0xFFF2C830u);

    ui_draw_text(buf, bufW, bufW, bufH, px + 18, py + 12, "SUPER MARIO KART NX - NEOSMK QOL", 1, 0xFFF8D040u, 0xFF000000u);
    ui_fill_rect(buf, bufW, bufW, bufH, px + 14, py + 26, panelW - 28, 1, 0xFF3A4460u);

    int neoIdx[SMK_MAX_NEO_OPTIONS];
    int nNeo = neo_visible_indices(cfg, neoIdx);
    int totalItems = FIXED_COUNT + nNeo;

    char pageTxt[24];
    std::snprintf(pageTxt, sizeof(pageTxt), "%d/%d", m->selectedIndex + 1, totalItems);
    int pw = ui_measure_text(pageTxt, 1);
    ui_draw_text(buf, bufW, bufW, bufH, px + panelW - 18 - pw, py + 12, pageTxt, 1, 0xFF98B0D0u, 0);

    int y = py + 36;
    int end = std::min(totalItems, m->scrollOffset + VISIBLE_ROWS);
    for (int idx = m->scrollOffset; idx < end; idx++) {
        const char *label = "";
        char valBuf[48] = {0};

        if (idx > NEO_INSERT_AFTER && idx <= NEO_INSERT_AFTER + nNeo) {
            const NeoOptEntry *opt = &cfg->neoOpts[neoIdx[idx - NEO_INSERT_AFTER - 1]];
            label = opt->label;
            int v = opt->value ? *opt->value : 0;
            std::snprintf(valBuf, sizeof(valBuf), "%s", v ? "On" : "Off");
        } else {
            int fixedId = (idx <= NEO_INSERT_AFTER) ? idx : (idx - nNeo);
            format_fixed_row(fixedId, m, cfg, &label, valBuf, sizeof(valBuf));
        }

        bool sel = (idx == m->selectedIndex);
        if (sel) {
            ui_fill_rect(buf, bufW, bufW, bufH, px + 14, y - 2, panelW - 28, 15, 0xFF283656u);
            ui_draw_text(buf, bufW, bufW, bufH, px + 18, y + 2, ">", 1, 0xFFF8D040u, 0);
        }
        uint32_t colL = sel ? 0xFFFFFFFFu : 0xFFC8D2E8u;
        uint32_t colV = sel ? 0xFF60F0FFu : 0xFF98B0D0u;
        ui_draw_text(buf, bufW, bufW, bufH, px + 32, y + 2, label, 1, colL, 0xFF000000u);
        if (valBuf[0] != '\0') {
            int vw = ui_measure_text(valBuf, 1);
            ui_draw_text(buf, bufW, bufW, bufH, px + panelW - 24 - vw, y + 2, valBuf, 1, colV, 0xFF000000u);
        }
        y += 17;
    }

    ui_draw_text(buf, bufW, bufW, bufH, px + 18, py + panelH - 18,
                 "Up/Down: Select   Left/Right/A: Change   B / Hold -: Resume", 1, 0xFF8896B0u, 0);
}

void qol_overlay_render_hud(const QolMenuState *m, const SmkAppConfig *cfg, float fps, float frameMs,
                            uint32_t *buf, int bufW, int bufH) {
    std::memset(buf, 0, (size_t)bufW * (size_t)bufH * sizeof(uint32_t));
    if (cfg->showFps) {
        char txt[48];
        std::snprintf(txt, sizeof(txt), "%.1f FPS (%.2f ms)", fps, frameMs);
        int w = ui_measure_text(txt, 1) + 12;
        ui_fill_rect(buf, bufW, bufW, bufH, 8, 8, w, 16, 0xB8080A12u);
        ui_draw_text(buf, bufW, bufW, bufH, 14, 12, txt, 1, 0xFF58FF88u, 0xFF000000u);
    }
    if (m->toastFrames > 0 && m->toastText[0] != '\0') {
        int w = ui_measure_text(m->toastText, 1) + 16;
        int x = (bufW - w) / 2;
        ui_fill_rect(buf, bufW, bufW, bufH, x, bufH - 36, w, 20, 0xDC141A2Au);
        ui_draw_rect_border(buf, bufW, bufW, bufH, x, bufH - 36, w, 20, 1, 0xFFF2C830u);
        ui_draw_text(buf, bufW, bufW, bufH, x + 8, bufH - 30, m->toastText, 1, 0xFFFFFFFFu, 0xFF000000u);
    }
}

void qol_render_no_rom_screen(uint32_t *buf, int bufW, int bufH,
                              const char *expectedDir, const char *romStatusMsg) {
    ui_fill_rect(buf, bufW, bufW, bufH, 0, 0, bufW, bufH, 0xFF0D111Cu);
    ui_draw_rect_border(buf, bufW, bufW, bufH, 24, 24, bufW - 48, bufH - 48, 2, 0xFFE84848u);

    ui_draw_text(buf, bufW, bufW, bufH, 48, 48, "SUPER MARIO KART NX - ROM NOT FOUND", 1, 0xFFF8D040u, 0xFF000000u);
    ui_fill_rect(buf, bufW, bufW, bufH, 48, 66, bufW - 96, 1, 0xFF3A4460u);

    ui_draw_text(buf, bufW, bufW, bufH, 48, 88, "No valid Super Mario Kart SNES ROM (*.sfc / *.smc) was detected.", 1, 0xFFFFFFFFu, 0);

    char line1[256];
    std::snprintf(line1, sizeof(line1), "Place your legally dumped ROM in: %s", expectedDir);
    ui_draw_text(buf, bufW, bufW, bufH, 48, 120, line1, 1, 0xFF60F0FFu, 0);

    char line2[256];
    std::snprintf(line2, sizeof(line2), "Example: %ssmk.sfc", expectedDir);
    ui_draw_text(buf, bufW, bufW, bufH, 48, 142, line2, 1, 0xFFC8D2E8u, 0);

    if (romStatusMsg && romStatusMsg[0] != '\0') {
        ui_draw_text(buf, bufW, bufW, bufH, 48, 178, romStatusMsg, 1, 0xFFFF9090u, 0);
    }

    ui_draw_text(buf, bufW, bufW, bufH, 48, 224, "Note: DSP-1 firmware is NOT required (native HLE DSP-1 built in).", 1, 0xFF88E898u, 0);
    ui_draw_text(buf, bufW, bufW, bufH, 48, bufH - 56, "Press + (START) or B to exit cleanly to Homebrew Menu.", 1, 0xFFF8D040u, 0);
}
