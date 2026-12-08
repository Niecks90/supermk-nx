/*
 * main_nx.c — Nintendo Switch entry point for Super Mario Kart NX (NeoSMK).
 *
 * Manages:
 * - Main thread stack size (1 MB)
 * - Auto-creation of sdmc:/switch/smk-nx/ and savestates/
 * - Flushed boot.log diagnostics
 * - Automatic *.sfc / *.smc ROM discovery + Missing-ROM GLES3 UI
 * - Battery SRAM persistence (save.srm) + 5 Save State slots
 * - Fixed-timestep NeoSMK loop (recomp/realframe + neo_tick + GLES3 60 FPS present)
 */
#include "snesrecomp/snesrecomp.h"
#include "snesrecomp/m7view.h"
#include "snesrecomp/menu_overlay.h"
#include "smk/functions.h"
#include "neo.h"

#include <switch.h>
#include <ctype.h>
#include <dirent.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

size_t __nx_main_thread_stack_size = 1024 * 1024;

extern void platform_switch_set_no_rom_mode(bool active);
extern void platform_switch_record_emu_ns(u64 total_ns);
extern void platform_switch_flush_prof_if_due(FILE *log_file);
extern bool snesrecomp_load_sram(const char *path);
extern bool snesrecomp_save_sram(const char *path);

static const char *kBaseDir   = "sdmc:/switch/smk-nx";
static const char *kStateDir  = "sdmc:/switch/smk-nx/savestates";
static const char *kConfigIni = "sdmc:/switch/smk-nx/config.ini";
static const char *kBootLog   = "sdmc:/switch/smk-nx/boot.log";
static const char *kSramPath  = "sdmc:/switch/smk-nx/save.srm";

static FILE *s_log = NULL;

static void boot_log(const char *msg) {
    if (!s_log) return;
    fprintf(s_log, "%s\n", msg);
    fflush(s_log);
}

static bool has_rom_ext(const char *name) {
    if (!name) return false;
    const char *dot = strrchr(name, '.');
    if (!dot) return false;
    char ext[8] = {0};
    for (int i = 0; i < 7 && dot[i]; i++) ext[i] = (char)tolower((unsigned char)dot[i]);
    return strcmp(ext, ".sfc") == 0 || strcmp(ext, ".smc") == 0;
}

static bool scan_rom_in_dir(const char *dir_path, char *out_path, size_t out_sz) {
    DIR *d = opendir(dir_path);
    if (!d) return false;
    char fallback[512] = {0};
    struct dirent *ent;
    while ((ent = readdir(d)) != NULL) {
        if (ent->d_name[0] == '.') continue;
        if (!has_rom_ext(ent->d_name)) continue;

        char full[512];
        snprintf(full, sizeof(full), "%s/%s", dir_path, ent->d_name);
        struct stat st;
        if (stat(full, &st) != 0 || st.st_size < 0x80000) continue;

        /* Prefer filenames matching Mario Kart / smk */
        char low[256] = {0};
        for (int i = 0; i < 255 && ent->d_name[i]; i++)
            low[i] = (char)tolower((unsigned char)ent->d_name[i]);
        if (strstr(low, "mario kart") || strstr(low, "mariokart") || strstr(low, "smk")) {
            snprintf(out_path, out_sz, "%s", full);
            closedir(d);
            return true;
        }
        if (fallback[0] == '\0') snprintf(fallback, sizeof(fallback), "%s", full);
    }
    closedir(d);
    if (fallback[0] != '\0') {
        snprintf(out_path, out_sz, "%s", fallback);
        return true;
    }
    return false;
}

static bool find_smk_rom(char *out_path, size_t out_sz) {
    static const char *kDirs[] = {
        "sdmc:/switch/smk-nx",
        "sdmc:/switch",
        "sdmc:/"
    };
    for (int i = 0; i < 3; i++) {
        if (scan_rom_in_dir(kDirs[i], out_path, out_sz)) return true;
    }
    return false;
}

int main(int argc, char *argv[]) {
    (void)argc;
    (void)argv;

    mkdir("sdmc:/switch", 0777);
    mkdir(kBaseDir, 0777);
    mkdir(kStateDir, 0777);

    s_log = fopen(kBootLog, "w");
    boot_log("[1/6] Initialized SD paths cleanly");

    /* Register NeoSMK options and load config.ini BEFORE snesrecomp_init */
    neo_register_options();
    menu_overlay_switch_init(kConfigIni, NULL, kStateDir);
    boot_log("[2/6] NeoSMK options registered and config.ini loaded");

    char rom_path[512] = {0};
    bool found_rom = find_smk_rom(rom_path, sizeof(rom_path));
    if (found_rom) {
        char buf[600];
        snprintf(buf, sizeof(buf), "[3/6] ROM detected: %s", rom_path);
        boot_log(buf);
    } else {
        boot_log("[3/6] No SMK ROM found on SD card");
    }

    if (!snesrecomp_init("Super Mario Kart NX (NeoSMK)", 2)) {
        boot_log("[4/6] FATAL: snesrecomp_init (EGL/GLES3) failed");
        if (s_log) fclose(s_log);
        return 1;
    }
    neo_install();
    boot_log("[4/6] EGL/GLES3 renderer + NeoSMK 3D layer initialized");

    if (!found_rom || !snesrecomp_load_rom(rom_path)) {
        const char *msg = found_rom ? "ROM file rejected by LakeSnes (check dump integrity)."
                                    : "Expected path: sdmc:/switch/smk-nx/smk.sfc";
        boot_log("[5/6] Waiting in Missing-ROM instruction screen");
        platform_switch_set_no_rom_mode(true);
        menu_overlay_set_no_rom(true, "sdmc:/switch/smk-nx/", msg);
        while (snesrecomp_poll()) {
            snesrecomp_present();
            svcSleepThread(16000000ULL);
        }
        snesrecomp_shutdown();
        if (s_log) fclose(s_log);
        return 0;
    }

    smk_autogen_link_anchor();
    recomp_interp_set_force(true);
    snesrecomp_load_sram(kSramPath);
    boot_log("[5/6] ROM + save.srm loaded; entering NeoSMK 60 FPS main loop");

    int sram_sync_counter = 0;
    int boot_frames_logged = 0;
    bool logged_m7_trans = false;
    while (snesrecomp_poll()) {
        if (menu_overlay_take_reset()) {
            snesrecomp_save_sram(kSramPath);
            snesrecomp_reset();
            menu_overlay_switch_toast("Game Reset", 90);
        }

        int slot = 1;
        if (menu_overlay_take_save_slot(&slot)) {
            char spath[512], msg[64];
            snprintf(spath, sizeof(spath), "%s/slot_%d.state", kStateDir, slot);
            if (snesrecomp_save_state(spath)) {
                snesrecomp_save_sram(kSramPath);
                menu_overlay_switch_refresh_slots();
                snprintf(msg, sizeof(msg), "Saved State -> Slot %d", slot);
            } else {
                snprintf(msg, sizeof(msg), "Save State Failed (Slot %d)", slot);
            }
            menu_overlay_switch_toast(msg, 110);
        }
        if (menu_overlay_take_load_slot(&slot)) {
            char spath[512], msg[64];
            snprintf(spath, sizeof(spath), "%s/slot_%d.state", kStateDir, slot);
            if (snesrecomp_load_state(spath)) {
                snprintf(msg, sizeof(msg), "Loaded State <- Slot %d", slot);
            } else {
                snprintf(msg, sizeof(msg), "Slot %d Empty / Invalid", slot);
            }
            menu_overlay_switch_toast(msg, 110);
        }

        int due = snesrecomp_ticks_due();
        if (due > 1) due = 1;
        for (int i = 0; i < due; i++) {
            u64 t_emu0 = armTicksToNs(armGetSystemTick());
            snesrecomp_realframe_begin();
            snesrecomp_realframe_end();
            neo_tick();
            if (boot_frames_logged < 5) {
                boot_frames_logged++;
                const M7View *mv = snesrecomp_m7_view();
                char fbuf[128];
                snprintf(fbuf, sizeof(fbuf), "[BOOT-FRAME %d] mode7=%d layout=%d cols=%d",
                         boot_frames_logged, (mv && mv->nbands > 0) ? 1 : 0,
                         mv ? mv->layout : 0, mv ? mv->cols : 0);
                boot_log(fbuf);
            } else if (!logged_m7_trans) {
                const M7View *mv = snesrecomp_m7_view();
                if (mv && mv->nbands > 0) {
                    logged_m7_trans = true;
                    char fbuf[128];
                    snprintf(fbuf, sizeof(fbuf), "[BOOT-M7-TRANSITION] mode7=1 nbands=%d layout=%d cols=%d",
                             mv->nbands, mv->layout, mv->cols);
                    boot_log(fbuf);
                }
            }
            platform_switch_record_emu_ns(armTicksToNs(armGetSystemTick()) - t_emu0);
            if (++sram_sync_counter >= 300) { /* flush SRAM periodically only when changed */
                sram_sync_counter = 0;
                snesrecomp_save_sram(kSramPath);
            }
        }
        if (due > 0 || menu_overlay_is_active()) {
            snesrecomp_present();
            if (due > 0) platform_switch_flush_prof_if_due(s_log);
        }
    }

    snesrecomp_save_sram(kSramPath);
    boot_log("[6/6] Clean exit and SRAM flushed");
    snesrecomp_shutdown();
    if (s_log) fclose(s_log);
    return 0;
}
