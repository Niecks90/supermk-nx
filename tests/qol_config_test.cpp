#include "ui/qol_menu.h"
#include <cassert>
#include <cstdio>
#include <cstring>

int main() {
    SmkAppConfig cfg;
    std::memset(&cfg, 0, sizeof(cfg));
    qol_config_defaults(&cfg);

    int neo_itemboxes = 1;
    int neo_miniturbo = 1;
    qol_config_register_neo_option(&cfg, "NeoSMK", "3D item boxes", "neo_itemboxes", &neo_itemboxes, 1);
    qol_config_register_neo_option(&cfg, "NeoSMK", "MK64 mini-turbo", "neo_miniturbo", &neo_miniturbo, 1);

    cfg.render.aspectRatio = SMK_QOL_ASPECT_16_9;
    cfg.render.minimapPos = SMK_MINIMAP_TOP_RIGHT;
    cfg.render.minimapOpacity = 50;
    cfg.render.splitMode = SMK_SPLIT_VERTICAL_16_9;
    cfg.fxaa = true;
    neo_itemboxes = 0;

    const char *tmp = "/tmp/smk_nx_test_config.ini";
    assert(qol_config_save(&cfg, tmp));

    SmkAppConfig loaded;
    std::memset(&loaded, 0, sizeof(loaded));
    int loaded_itemboxes = 1;
    int loaded_miniturbo = 0;
    qol_config_register_neo_option(&loaded, "NeoSMK", "3D item boxes", "neo_itemboxes", &loaded_itemboxes, 1);
    qol_config_register_neo_option(&loaded, "NeoSMK", "MK64 mini-turbo", "neo_miniturbo", &loaded_miniturbo, 1);
    assert(qol_config_load(&loaded, tmp, nullptr));

    assert(loaded.render.aspectRatio == SMK_QOL_ASPECT_16_9);
    assert(loaded.render.minimapPos == SMK_MINIMAP_TOP_RIGHT);
    assert(loaded.render.minimapOpacity == 50);
    assert(loaded.render.splitMode == SMK_SPLIT_VERTICAL_16_9);
    assert(loaded.fxaa == true);
    assert(loaded_itemboxes == 0);
    assert(loaded_miniturbo == 1);

    uint32_t buf[640 * 360];
    QolMenuState m;
    qol_menu_init(&m, nullptr);
    m.isOpen = true;
    qol_menu_render(&m, &loaded, buf, 640, 360);
    qol_render_no_rom_screen(buf, 640, 360, "sdmc:/switch/smk-nx/", "Test check");
    std::remove(tmp);
    std::printf("qol_config_test: ALL PASSED\n");
    return 0;
}
