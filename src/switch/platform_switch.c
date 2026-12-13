/*
 * platform_switch.c — Native Nintendo Switch HAL (EGL + GLES 3.0, audout, libnx).
 */
#include "snesrecomp/platform.h"
#include "snesrecomp/menu_overlay.h"
#include "gfx/gl.h"
#include "gfx/renderer.h"
#include <switch.h>
#include <EGL/egl.h>
#include <EGL/eglext.h>
#include <malloc.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

extern bool snesrecomp_is_pal(void);
extern void recomp_input_switch_poll_ui(bool allow_qol_toggle, float fps, float frame_ms, bool no_rom_screen);

/* ---- EGL / GLES 3.0 State ---- */
static NWindow    *s_nwin = NULL;
static EGLDisplay  s_egl_display = EGL_NO_DISPLAY;
static EGLConfig   s_egl_config = NULL;
static EGLContext  s_egl_context = EGL_NO_CONTEXT;
static EGLSurface  s_egl_surface = EGL_NO_SURFACE;
static int         s_out_w = 1280;
static int         s_out_h = 720;
static int         s_last_vsync = -1;
static bool        s_has_frame = false;
static bool        s_no_rom_mode = false;

/* ---- audout State (32040 Hz LakeSnes -> 48000 Hz Switch Stereo S16) ---- */
#define AUDOUT_NUM_BUFS    4
#define AUDOUT_BUF_FRAMES  1024
#define AUDOUT_BUF_BYTES   (AUDOUT_BUF_FRAMES * 2 * sizeof(int16_t))
static bool           s_aud_ready = false;
static AudioOutBuffer s_aud_bufs[AUDOUT_NUM_BUFS];
static int16_t       *s_aud_mem[AUDOUT_NUM_BUFS];
static bool           s_aud_queued[AUDOUT_NUM_BUFS];
static int32_t        s_resamp_pos_fp = 0;
static int16_t        s_prev_l = 0, s_prev_r = 0;

/* ---- Fixed-timestep Scheduler ---- */
static u64    s_start_ns = 0;
static u64    s_next_tick_ns = 0;
static u64    s_stat_last_ns = 0;
static int    s_stat_presents = 0;
static int    s_stat_ticks = 0;
static float  s_fps = 60.0f;
static float  s_tick_rate = 60.0f;
static float  s_frame_ms = 16.67f;

/* ---- Lightweight 5-interval Boot Profiler ---- */
static u64    s_prof_emu_ns = 0;
static u64    s_prof_snes_ns = 0;
static u64    s_prof_cpu_ns = 0;
static u64    s_prof_ppu_ns = 0;
static u64    s_prof_ppu_bg_ns = 0;
static u64    s_prof_ppu_obj_ns = 0;
static u64    s_prof_ppu_m7_ns = 0;
static u64    s_prof_apu_ns = 0;
static u64    s_prof_other_ns = 0;
static u64    s_prof_post_emu_ns = 0;
static u64    s_prof_gl_ns = 0;
static u64    s_prof_ui_ns = 0;
static u64    s_prof_swap_ns = 0;
static u64    s_prof_audio_ns = 0;
static u64    s_prof_sleep_ns = 0;
static u64    s_last_audio_ns = 0;
static u64    s_last_snes_run_ns = 0;
static int    s_prof_steps = 0;
static int    s_prof_frames = 0;
static int    s_prof_intervals = 0;

static u64 now_ns(void) {
    return armTicksToNs(armGetSystemTick());
}

bool platform_switch_prof_active(void) {
    return s_prof_intervals < 5;
}

void platform_switch_set_last_snes_run_ns(u64 ns) {
    s_last_snes_run_ns = ns;
}

void platform_switch_record_snes_sub_ns(u64 cpu_ns, u64 ppu_ns, u64 apu_ns, u64 other_ns) {
    if (s_prof_intervals >= 5) return;
    s_prof_cpu_ns += cpu_ns;
    s_prof_ppu_ns += ppu_ns;
    s_prof_apu_ns += apu_ns;
    s_prof_other_ns += other_ns;
}

void platform_switch_record_ppu_sub_ns(u64 bg_ns, u64 obj_ns, u64 m7_ns) {
    if (s_prof_intervals >= 5) return;
    s_prof_ppu_bg_ns += bg_ns;
    s_prof_ppu_obj_ns += obj_ns;
    s_prof_ppu_m7_ns += m7_ns;
}

void platform_switch_record_emu_ns(u64 total_ns) {
    if (s_prof_intervals >= 5) {
        s_last_audio_ns = 0;
        s_last_snes_run_ns = 0;
        return;
    }
    u64 net = (total_ns > s_last_audio_ns) ? (total_ns - s_last_audio_ns) : 0;
    u64 snes_ns = (s_last_snes_run_ns <= net) ? s_last_snes_run_ns : net;
    u64 post_ns = net - snes_ns;
    s_last_audio_ns = 0;
    s_last_snes_run_ns = 0;
    s_prof_emu_ns += net;
    s_prof_snes_ns += snes_ns;
    s_prof_post_emu_ns += post_ns;
    s_prof_steps += 1;
}

void platform_switch_flush_prof_if_due(FILE *log_file) {
    if (s_prof_intervals >= 5) return;
    s_prof_frames++;
    if (s_prof_frames < 120) return;

    s_prof_intervals++;
    if (log_file) {
        double n = (double)s_prof_frames * 1e6;
        double steps = (double)s_prof_steps / (double)s_prof_frames;
        fprintf(log_file,
                "[PROF #%d f=120] steps=%.2f emu_step=%.2fms "
                "(snes_run=%.2fms cpu_ms=%.2fms ppu_ms=%.2fms [ppu_bg_ms=%.2fms ppu_obj_ms=%.2fms ppu_m7_ms=%.2fms] apu_ms=%.2fms other_ms=%.2fms post_emu=%.2fms) "
                "gl_render=%.2fms ui_overlay=%.2fms egl_swap=%.2fms audio=%.2fms sleep=%.2fms (%dx%d)\n",
                s_prof_intervals, steps,
                s_prof_emu_ns / n, s_prof_snes_ns / n,
                s_prof_cpu_ns / n, s_prof_ppu_ns / n,
                s_prof_ppu_bg_ns / n, s_prof_ppu_obj_ns / n, s_prof_ppu_m7_ns / n,
                s_prof_apu_ns / n, s_prof_other_ns / n,
                s_prof_post_emu_ns / n,
                s_prof_gl_ns / n, s_prof_ui_ns / n,
                s_prof_swap_ns / n, s_prof_audio_ns / n, s_prof_sleep_ns / n,
                s_out_w, s_out_h);
        fflush(log_file);
    }
    s_prof_emu_ns = 0;
    s_prof_snes_ns = 0;
    s_prof_cpu_ns = 0;
    s_prof_ppu_ns = 0;
    s_prof_ppu_bg_ns = 0;
    s_prof_ppu_obj_ns = 0;
    s_prof_ppu_m7_ns = 0;
    s_prof_apu_ns = 0;
    s_prof_other_ns = 0;
    s_prof_post_emu_ns = 0;
    s_prof_gl_ns = 0;
    s_prof_ui_ns = 0;
    s_prof_swap_ns = 0;
    s_prof_audio_ns = 0;
    s_prof_sleep_ns = 0;
    s_prof_steps = 0;
    s_prof_frames = 0;
}

static bool create_window_surface(int w, int h) {
    if (!s_nwin || s_egl_display == EGL_NO_DISPLAY || !s_egl_config) return false;
    nwindowSetDimensions(s_nwin, (u32)w, (u32)h);
    nwindowSetCrop(s_nwin, 0, 0, w, h);
    s_egl_surface = eglCreateWindowSurface(s_egl_display, s_egl_config, s_nwin, NULL);
    if (s_egl_surface == EGL_NO_SURFACE) {
        fprintf(stderr, "platform_switch: eglCreateWindowSurface failed (%dx%d)\n", w, h);
        return false;
    }
    return true;
}

static void update_display_mode(void) {
    if (!s_nwin) return;
    AppletOperationMode mode = appletGetOperationMode();
    int target_w = (mode == AppletOperationMode_Console) ? 1920 : 1280;
    int target_h = (mode == AppletOperationMode_Console) ? 1080 : 720;
    if (target_w == s_out_w && target_h == s_out_h) return;

    if (s_egl_display != EGL_NO_DISPLAY && s_egl_context != EGL_NO_CONTEXT) {
        eglMakeCurrent(s_egl_display, EGL_NO_SURFACE, EGL_NO_SURFACE, EGL_NO_CONTEXT);
        if (s_egl_surface != EGL_NO_SURFACE) {
            eglDestroySurface(s_egl_display, s_egl_surface);
            s_egl_surface = EGL_NO_SURFACE;
        }
        if (create_window_surface(target_w, target_h) &&
            eglMakeCurrent(s_egl_display, s_egl_surface, s_egl_surface, s_egl_context)) {
            if (s_last_vsync >= 0) {
                eglSwapInterval(s_egl_display, s_last_vsync ? 1 : 0);
            }
        }
    }
    s_out_w = target_w;
    s_out_h = target_h;
}

static bool init_egl(void) {
    setenv("MESA_NO_ERROR", "1", 1);
    s_nwin = nwindowGetDefault();
    if (!s_nwin) {
        fprintf(stderr, "platform_switch: nwindowGetDefault failed\n");
        return false;
    }

    AppletOperationMode mode = appletGetOperationMode();
    s_out_w = (mode == AppletOperationMode_Console) ? 1920 : 1280;
    s_out_h = (mode == AppletOperationMode_Console) ? 1080 : 720;

    s_egl_display = eglGetDisplay(EGL_DEFAULT_DISPLAY);
    if (s_egl_display == EGL_NO_DISPLAY) {
        fprintf(stderr, "platform_switch: eglGetDisplay failed\n");
        return false;
    }
    if (!eglInitialize(s_egl_display, NULL, NULL)) {
        fprintf(stderr, "platform_switch: eglInitialize failed\n");
        return false;
    }
    if (!eglBindAPI(EGL_OPENGL_ES_API)) {
        fprintf(stderr, "platform_switch: eglBindAPI GLES failed\n");
        return false;
    }

    static const EGLint config_attrs[] = {
        EGL_RENDERABLE_TYPE, EGL_OPENGL_ES3_BIT,
        EGL_SURFACE_TYPE, EGL_WINDOW_BIT,
        EGL_RED_SIZE, 8,
        EGL_GREEN_SIZE, 8,
        EGL_BLUE_SIZE, 8,
        EGL_ALPHA_SIZE, 8,
        EGL_DEPTH_SIZE, 0,
        EGL_NONE
    };
    EGLConfig config = NULL;
    EGLint num_configs = 0;
    if (!eglChooseConfig(s_egl_display, config_attrs, &config, 1, &num_configs) || num_configs == 0) {
        static const EGLint fallback_attrs[] = {
            EGL_RENDERABLE_TYPE, EGL_OPENGL_ES2_BIT,
            EGL_SURFACE_TYPE, EGL_WINDOW_BIT,
            EGL_RED_SIZE, 8,
            EGL_GREEN_SIZE, 8,
            EGL_BLUE_SIZE, 8,
            EGL_ALPHA_SIZE, 8,
            EGL_NONE
        };
        if (!eglChooseConfig(s_egl_display, fallback_attrs, &config, 1, &num_configs) || num_configs == 0) {
            fprintf(stderr, "platform_switch: eglChooseConfig failed\n");
            return false;
        }
    }
    s_egl_config = config;

    if (!create_window_surface(s_out_w, s_out_h)) {
        return false;
    }

    static const EGLint ctx_attrs[] = {
        EGL_CONTEXT_CLIENT_VERSION, 3,
        EGL_NONE
    };
    s_egl_context = eglCreateContext(s_egl_display, config, EGL_NO_CONTEXT, ctx_attrs);
    if (s_egl_context == EGL_NO_CONTEXT) {
        fprintf(stderr, "platform_switch: eglCreateContext GLES3 failed\n");
        return false;
    }
    if (!eglMakeCurrent(s_egl_display, s_egl_surface, s_egl_surface, s_egl_context)) {
        fprintf(stderr, "platform_switch: eglMakeCurrent failed\n");
        return false;
    }

    if (!smkgl_load(true)) {
        fprintf(stderr, "platform_switch: smkgl_load failed\n");
        return false;
    }
    return true;
}

static bool init_audio(void) {
    Result rc = audoutInitialize();
    if (R_FAILED(rc)) {
        fprintf(stderr, "platform_switch: audoutInitialize failed (0x%x)\n", rc);
        return false;
    }
    rc = audoutStartAudioOut();
    if (R_FAILED(rc)) {
        fprintf(stderr, "platform_switch: audoutStartAudioOut failed (0x%x)\n", rc);
        audoutExit();
        return false;
    }
    size_t aligned_size = (AUDOUT_BUF_BYTES + 0xFFFu) & ~0xFFFu;
    for (int i = 0; i < AUDOUT_NUM_BUFS; i++) {
        s_aud_mem[i] = (int16_t *)memalign(0x1000, aligned_size);
        if (!s_aud_mem[i]) return false;
        memset(s_aud_mem[i], 0, aligned_size);
        s_aud_bufs[i].next = NULL;
        s_aud_bufs[i].buffer = s_aud_mem[i];
        s_aud_bufs[i].buffer_size = aligned_size;
        s_aud_bufs[i].data_size = 0;
        s_aud_bufs[i].data_offset = 0;
        s_aud_queued[i] = false;
    }
    s_aud_ready = true;
    return true;
}

void platform_set_launch_options(int resolution, int display_mode) {
    (void)resolution;
    (void)display_mode;
}

void platform_switch_set_no_rom_mode(bool active) {
    s_no_rom_mode = active;
}

bool platform_init(const char *window_title, int scale) {
    (void)window_title;
    (void)scale;

    if (!init_egl()) return false;
    if (!renderer_init()) {
        fprintf(stderr, "platform_switch: renderer_init failed\n");
        return false;
    }
    update_display_mode();
    init_audio();

    s_start_ns = now_ns();
    s_next_tick_ns = s_start_ns;
    s_stat_last_ns = s_start_ns;
    return true;
}

void platform_submit_frame(const uint8_t *pixels, int width, int y, int height) {
    if (!pixels || width <= 0 || height <= 0) return;
    renderer_upload_snes(pixels, width, y, height);
    s_has_frame = true;
}

void platform_request_screenshot(const char *path) {
    (void)path;
}

void platform_present(void) {
    update_display_mode();

    int want_vsync = menu_overlay_get_vsync();
    if (want_vsync != s_last_vsync) {
        eglSwapInterval(s_egl_display, want_vsync ? 1 : 0);
        s_last_vsync = want_vsync;
    }

    u64 t_ui0 = now_ns();
    const uint32_t *ui_rgba = NULL;
    int ui_w = 0, ui_h = 0;
    uint32_t ui_gen = 0;
    if (menu_overlay_get_ui_overlay(&ui_rgba, &ui_w, &ui_h, &ui_gen)) {
        renderer_set_ui_overlay(ui_rgba, ui_w, ui_h, ui_gen);
    } else {
        renderer_set_ui_overlay(NULL, 0, 0, 0);
    }
    u64 ui_cpu_ns = now_ns() - t_ui0;

    if (s_has_frame || s_no_rom_mode) {
        RendererSettings rs;
        rs.filter = menu_overlay_get_filter();
        rs.fxaa = menu_overlay_get_fxaa();
        rs.scanlines = menu_overlay_get_scanlines();
        renderer_draw(s_out_w, s_out_h, 0, 0.0f, 0.0f, 0.0f, &rs);

        u64 t_sw0 = now_ns();
        eglSwapBuffers(s_egl_display, s_egl_surface);
        u64 swap_ns = now_ns() - t_sw0;

        if (s_prof_intervals < 5) {
            uint64_t gl_ns = 0, ui_gl_ns = 0;
            renderer_get_last_timings_ns(&gl_ns, &ui_gl_ns);
            s_prof_gl_ns += gl_ns;
            s_prof_ui_ns += ui_cpu_ns + ui_gl_ns;
            s_prof_swap_ns += swap_ns;
        }
        s_stat_presents++;
    }

    u64 t = now_ns();
    if (t - s_stat_last_ns >= 500000000ULL) {
        double secs = (double)(t - s_stat_last_ns) / 1e9;
        if (secs > 0.0) {
            s_fps = (float)(s_stat_presents / secs);
            s_tick_rate = (float)(s_stat_ticks / secs);
            s_frame_ms = (s_fps > 0.1f) ? (1000.0f / s_fps) : 16.67f;
        }
        s_stat_presents = 0;
        s_stat_ticks = 0;
        s_stat_last_ns = t;
    }
}

void platform_queue_audio(const int16_t *samples, int sample_count) {
    if (!s_aud_ready || !samples || sample_count <= 0) return;
    u64 t_aud0 = now_ns();

    /* Reclaim all released buffers immediately without stalling */
    AudioOutBuffer *released = NULL;
    u32 rel_count = 0;
    while (R_SUCCEEDED(audoutGetReleasedAudioOutBuffer(&released, &rel_count)) && released != NULL) {
        for (int i = 0; i < AUDOUT_NUM_BUFS; i++) {
            if (&s_aud_bufs[i] == released) {
                s_aud_queued[i] = false;
                break;
            }
        }
        released = NULL;
    }

    int slot = -1;
    for (int i = 0; i < AUDOUT_NUM_BUFS; i++) {
        if (!s_aud_queued[i]) { slot = i; break; }
    }

    float vol = menu_overlay_is_active() ? 0.0f : menu_overlay_get_volume();
    int16_t *dst = (slot >= 0) ? s_aud_mem[slot] : NULL;
    const int32_t step_fp = (int32_t)(((int64_t)32040 << 16) / 48000);
    /* Interpolate only positions with a next source sample available. Output
     * positions in the last one-sample gap are carried (negative phase) into
     * the next packet, where prev_l/prev_r interpolate across the boundary. */
    const int32_t last_interpolable = (sample_count - 1) << 16;
    const int32_t packet_span = sample_count << 16;
    const int32_t vol_q8 = (vol <= 0.001f) ? 0 : (int32_t)(vol * 256.0f);
    int32_t pos = s_resamp_pos_fp;
    int out_frames = 0;

    while (pos < last_interpolable && out_frames < AUDOUT_BUF_FRAMES) {
        int idx;
        int32_t base_fp;
        if (pos >= 0) {
            idx = pos >> 16;
            base_fp = idx << 16;
        } else {
            idx = -1;
            base_fp = -(1 << 16);
        }
        int32_t frac = (pos - base_fp) >> 8; /* Q8 interpolation fraction */
        int32_t l0 = (idx < 0) ? s_prev_l : samples[idx * 2 + 0];
        int32_t r0 = (idx < 0) ? s_prev_r : samples[idx * 2 + 1];
        int32_t l1 = samples[(idx + 1) * 2 + 0];
        int32_t r1 = samples[(idx + 1) * 2 + 1];
        if (dst) {
            if (vol_q8 == 0) {
                dst[out_frames * 2 + 0] = 0;
                dst[out_frames * 2 + 1] = 0;
            } else {
                int32_t fl = ((l0 + (((l1 - l0) * frac) >> 8)) * vol_q8) >> 8;
                int32_t fr = ((r0 + (((r1 - r0) * frac) >> 8)) * vol_q8) >> 8;
                if (fl > 32767) fl = 32767; else if (fl < -32768) fl = -32768;
                if (fr > 32767) fr = 32767; else if (fr < -32768) fr = -32768;
                dst[out_frames * 2 + 0] = (int16_t)fl;
                dst[out_frames * 2 + 1] = (int16_t)fr;
            }
        }
        out_frames++;
        pos += step_fp;
    }
    s_resamp_pos_fp = pos - packet_span;
    s_prev_l = samples[(sample_count - 1) * 2 + 0];
    s_prev_r = samples[(sample_count - 1) * 2 + 1];

    if (slot < 0) {
        /* All audout slots are busy. Keep resampler phase and previous samples
         * moving so audio does not replay stale samples once a slot frees up. */
        u64 dt = now_ns() - t_aud0;
        s_last_audio_ns = dt;
        if (s_prof_intervals < 5) s_prof_audio_ns += dt;
        return;
    }

    if (out_frames > 0) {
        s_aud_bufs[slot].data_size = (u32)out_frames * 4;
        if (R_SUCCEEDED(audoutAppendAudioOutBuffer(&s_aud_bufs[slot]))) {
            s_aud_queued[slot] = true;
        }
    }
    u64 dt = now_ns() - t_aud0;
    s_last_audio_ns = dt;
    if (s_prof_intervals < 5) s_prof_audio_ns += dt;
}

bool platform_poll_events(void) {
    if (!appletMainLoop()) return false;
    recomp_input_switch_poll_ui(!s_no_rom_mode, s_fps, s_frame_ms, s_no_rom_mode);
    return !menu_overlay_quit_requested();
}

int platform_ticks_due(void) {
    /* Hardware-tick limiter: NTSC 60.0988 Hz (16.639 ms), PAL 50.0070 Hz
     * (19.997 ms). Always active, even with VSync, so a swap that does not
     * block (mode switches, VSync off) can never run the game above 100%. */
    const double hz = snesrecomp_is_pal() ? 50.0070 : SNES_TICK_HZ;
    const u64 period_ns = (u64)(1000000000.0 / hz);
    if (menu_overlay_is_active()) {
        s_next_tick_ns = now_ns() + period_ns;
        u64 t0 = now_ns();
        svcSleepThread(8000000ULL);
        if (s_prof_intervals < 5) s_prof_sleep_ns += now_ns() - t0;
        return 0;
    }

    u64 t = now_ns();
    if (t < s_next_tick_ns) {
        u64 t0 = t;
        u64 wait = s_next_tick_ns - t;
        if (wait > 1500000ULL) svcSleepThread(wait - 750000ULL);
        while ((t = now_ns()) < s_next_tick_ns) {
            svcSleepThread(0);
        }
        if (s_prof_intervals < 5) s_prof_sleep_ns += now_ns() - t0;
    }

    /* Exactly one step per call; if we fell more than a frame behind, drop the
     * debt instead of catching up. */
    s_next_tick_ns += period_ns;
    if (t > s_next_tick_ns) {
        s_next_tick_ns = t + period_ns;
    }
    s_stat_ticks += 1;
    return 1;
}

void platform_get_stats(float *present_fps, float *tick_rate, float *frame_ms) {
    if (present_fps) *present_fps = s_fps;
    if (tick_rate) *tick_rate = s_tick_rate;
    if (frame_ms) *frame_ms = s_frame_ms;
}

void platform_shutdown(void) {
    renderer_shutdown();

    if (s_aud_ready) {
        audoutStopAudioOut();
        audoutExit();
        for (int i = 0; i < AUDOUT_NUM_BUFS; i++) {
            free(s_aud_mem[i]);
            s_aud_mem[i] = NULL;
        }
        s_aud_ready = false;
    }

    if (s_egl_display != EGL_NO_DISPLAY) {
        eglMakeCurrent(s_egl_display, EGL_NO_SURFACE, EGL_NO_SURFACE, EGL_NO_CONTEXT);
        if (s_egl_context != EGL_NO_CONTEXT) {
            eglDestroyContext(s_egl_display, s_egl_context);
            s_egl_context = EGL_NO_CONTEXT;
        }
        if (s_egl_surface != EGL_NO_SURFACE) {
            eglDestroySurface(s_egl_display, s_egl_surface);
            s_egl_surface = EGL_NO_SURFACE;
        }
        eglTerminate(s_egl_display);
        s_egl_display = EGL_NO_DISPLAY;
    }
}
