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

extern void recomp_input_switch_poll_ui(bool allow_qol_toggle, float fps, float frame_ms, bool no_rom_screen);

/* ---- EGL / GLES 3.0 State ---- */
static NWindow    *s_nwin = NULL;
static EGLDisplay  s_egl_display = EGL_NO_DISPLAY;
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
static double         s_resamp_pos = 0.0;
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

static u64 now_ns(void) {
    return armTicksToNs(armGetSystemTick());
}

static void update_display_mode(void) {
    if (!s_nwin) return;
    AppletOperationMode mode = appletGetOperationMode();
    int target_w = (mode == AppletOperationMode_Console) ? 1920 : 1280;
    int target_h = (mode == AppletOperationMode_Console) ? 1080 : 720;
    if (target_w != s_out_w || target_h != s_out_h) {
        s_out_w = target_w;
        s_out_h = target_h;
        nwindowSetCrop(s_nwin, 0, 0, target_w, target_h);
    }
}

static bool init_egl(void) {
    s_nwin = nwindowGetDefault();
    if (!s_nwin) {
        fprintf(stderr, "platform_switch: nwindowGetDefault failed\n");
        return false;
    }
    nwindowSetDimensions(s_nwin, 1920, 1080);
    s_out_w = 0;
    s_out_h = 0;
    update_display_mode();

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

    s_egl_surface = eglCreateWindowSurface(s_egl_display, config, s_nwin, NULL);
    if (s_egl_surface == EGL_NO_SURFACE) {
        fprintf(stderr, "platform_switch: eglCreateWindowSurface failed\n");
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
        s_aud_bufs[i].data_size = AUDOUT_BUF_BYTES;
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

    const uint32_t *ui_rgba = NULL;
    int ui_w = 0, ui_h = 0;
    if (menu_overlay_get_ui_overlay(&ui_rgba, &ui_w, &ui_h)) {
        renderer_set_ui_overlay(ui_rgba, ui_w, ui_h);
    } else {
        renderer_set_ui_overlay(NULL, 0, 0);
    }

    if (s_has_frame || s_no_rom_mode) {
        RendererSettings rs;
        rs.filter = menu_overlay_get_filter();
        rs.fxaa = menu_overlay_get_fxaa();
        rs.scanlines = menu_overlay_get_scanlines();
        renderer_draw(s_out_w, s_out_h, 0, 0.0f, 0.0f, 0.0f, &rs);
        eglSwapBuffers(s_egl_display, s_egl_surface);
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

    /* Reclaim finished buffers without stalling */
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
    if (slot < 0) return; /* Queue saturated: drop packet instead of stalling video */

    float vol = menu_overlay_is_active() ? 0.0f : menu_overlay_get_volume();
    int16_t *dst = s_aud_mem[slot];
    const double step = 32040.0 / 48000.0;
    int out_frames = 0;

    if (vol <= 0.001f) {
        out_frames = (int)((double)sample_count / step);
        if (out_frames > AUDOUT_BUF_FRAMES) out_frames = AUDOUT_BUF_FRAMES;
        memset(dst, 0, (size_t)out_frames * 4);
        s_resamp_pos = 0.0;
        s_prev_l = 0;
        s_prev_r = 0;
    } else {
        double pos = s_resamp_pos;
        while (pos < (double)sample_count && out_frames < AUDOUT_BUF_FRAMES) {
            int idx = (int)floor(pos);
            double frac = pos - (double)idx;
            int16_t l0 = (idx < 0) ? s_prev_l : samples[idx * 2 + 0];
            int16_t r0 = (idx < 0) ? s_prev_r : samples[idx * 2 + 1];
            int16_t l1 = (idx + 1 < sample_count) ? samples[(idx + 1) * 2 + 0] : samples[(sample_count - 1) * 2 + 0];
            int16_t r1 = (idx + 1 < sample_count) ? samples[(idx + 1) * 2 + 1] : samples[(sample_count - 1) * 2 + 1];
            float fl = ((float)l0 + (float)(l1 - l0) * (float)frac) * vol;
            float fr = ((float)r0 + (float)(r1 - r0) * (float)frac) * vol;
            if (fl > 32767.0f) fl = 32767.0f;
            if (fl < -32768.0f) fl = -32768.0f;
            if (fr > 32767.0f) fr = 32767.0f;
            if (fr < -32768.0f) fr = -32768.0f;
            dst[out_frames * 2 + 0] = (int16_t)fl;
            dst[out_frames * 2 + 1] = (int16_t)fr;
            out_frames++;
            pos += step;
        }
        s_resamp_pos = pos - (double)sample_count;
        s_prev_l = samples[(sample_count - 1) * 2 + 0];
        s_prev_r = samples[(sample_count - 1) * 2 + 1];
    }

    if (out_frames > 0) {
        s_aud_bufs[slot].data_size = (u32)(out_frames * 2 * sizeof(int16_t));
        if (R_SUCCEEDED(audoutAppendAudioOutBuffer(&s_aud_bufs[slot]))) {
            s_aud_queued[slot] = true;
        }
    }
}

bool platform_poll_events(void) {
    if (!appletMainLoop()) return false;
    recomp_input_switch_poll_ui(!s_no_rom_mode, s_fps, s_frame_ms, s_no_rom_mode);
    return !menu_overlay_quit_requested();
}

int platform_ticks_due(void) {
    const u64 period_ns = (u64)(1000000000.0 / SNES_TICK_HZ);
    if (menu_overlay_is_active()) {
        s_next_tick_ns = now_ns() + period_ns;
        svcSleepThread(8000000ULL);
        return 0;
    }

    u64 t = now_ns();
    if (t < s_next_tick_ns) {
        u64 wait = s_next_tick_ns - t;
        if (wait > 1000000ULL) svcSleepThread(wait - 500000ULL);
        while ((t = now_ns()) < s_next_tick_ns) {
            svcSleepThread(0);
        }
    }

    int ticks = 0;
    while (t >= s_next_tick_ns && ticks < 3) {
        s_next_tick_ns += period_ns;
        ticks++;
    }
    if (t >= s_next_tick_ns + 4 * period_ns) {
        s_next_tick_ns = t + period_ns;
    }
    s_stat_ticks += ticks;
    return ticks;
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
