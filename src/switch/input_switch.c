/*
 * input_switch.c — Nintendo Switch libnx PadState -> SNES input + QoL Menu trigger.
 *
 * - Supports 2 local players (Pro Controllers / Joy-Con Pairs / Handheld).
 * - Analog sticks drive SNES D-Pad directions cleanly with deadzone.
 * - Hold '-' (~450 ms) opens/closes the QoL Menu; a quick tap of '-' pulses
 *   SNES SELECT cleanly.
 * - Control schemes:
 *     Switch Natural (0): A->Gas(B), B->Brake(Y), X/L/ZL->Item(A),
 *                         Y->Rear(X), R/ZR->Hop/Drift, L->unused
 *     Classic SNES   (1): B->Gas(B), Y->Brake(Y), A/L/ZL->Item(A),
 *                         X->Rear(X), R/ZR->Hop/Drift, L->unused
 */
#include "snesrecomp/input.h"
#include "snesrecomp/menu_overlay.h"
#include "snes.h"
#include <switch.h>
#include <string.h>

extern Snes *snesrecomp_get_snes(void);

static PadState s_pad[2];
static bool s_pad_inited = false;
static int s_device_type[2] = { SNES_INPUT_JOYPAD, SNES_INPUT_JOYPAD };
static SnesMouseState s_mouse[2];
static SnesSuperScopeState s_scope;

/* Hold '-' detection & short-tap SELECT pulse for P1 */
static u64 s_minus_press_ns = 0;
static bool s_minus_held_prev = false;
static bool s_minus_triggered_qol = false;
static int  s_select_pulse_frames = 0;

/* Menu auto-repeat state */
static u64 s_prev_nav_buttons = 0;
static u64 s_nav_hold_start_ns = 0;
static u64 s_nav_last_rep_ns = 0;

#define STICK_DEADZONE 9000
#define QOL_HOLD_NS    (450ULL * 1000ULL * 1000ULL)
#define NAV_INIT_NS    (280ULL * 1000ULL * 1000ULL)
#define NAV_REPEAT_NS  (85ULL  * 1000ULL * 1000ULL)

static u64 now_ns(void) {
    return armTicksToNs(armGetSystemTick());
}

static void ensure_pads(void) {
    if (s_pad_inited) return;
    padConfigureInput(2, HidNpadStyleSet_NpadStandard);
    padInitializeDefault(&s_pad[0]);
    padInitialize(&s_pad[1], HidNpadIdType_No2);
    s_pad_inited = true;
}

static u64 combined_nav_buttons(int idx) {
    u64 k = padGetButtons(&s_pad[idx]);
    HidAnalogStickState ls = padGetStickPos(&s_pad[idx], 0);
    if (ls.y >  STICK_DEADZONE) k |= HidNpadButton_Up;
    if (ls.y < -STICK_DEADZONE) k |= HidNpadButton_Down;
    if (ls.x < -STICK_DEADZONE) k |= HidNpadButton_Left;
    if (ls.x >  STICK_DEADZONE) k |= HidNpadButton_Right;
    return k;
}

static uint32_t build_qol_nav_mask(u64 buttons) {
    uint32_t m = 0;
    if (buttons & (HidNpadButton_Up    | HidNpadButton_StickLUp))    m |= (1u << 0);
    if (buttons & (HidNpadButton_Down  | HidNpadButton_StickLDown))  m |= (1u << 1);
    if (buttons & (HidNpadButton_Left  | HidNpadButton_StickLLeft))  m |= (1u << 2);
    if (buttons & (HidNpadButton_Right | HidNpadButton_StickLRight)) m |= (1u << 3);
    if (buttons & HidNpadButton_A) m |= (1u << 4);
    if (buttons & HidNpadButton_B) m |= (1u << 5);
    return m;
}

static bool pad_pressed_for_snes(int player_idx, int snes_btn, bool select_pulse) {
    u64 k = padGetButtons(&s_pad[player_idx]);
    HidAnalogStickState ls = padGetStickPos(&s_pad[player_idx], 0);
    int scheme = menu_overlay_get_control_scheme();

    switch (snes_btn) {
        case SNES_BTN_IDX_UP:
            return (k & (HidNpadButton_Up | HidNpadButton_StickLUp)) || (ls.y > STICK_DEADZONE);
        case SNES_BTN_IDX_DOWN:
            return (k & (HidNpadButton_Down | HidNpadButton_StickLDown)) || (ls.y < -STICK_DEADZONE);
        case SNES_BTN_IDX_LEFT:
            return (k & (HidNpadButton_Left | HidNpadButton_StickLLeft)) || (ls.x < -STICK_DEADZONE);
        case SNES_BTN_IDX_RIGHT:
            return (k & (HidNpadButton_Right | HidNpadButton_StickLRight)) || (ls.x > STICK_DEADZONE);
        case SNES_BTN_IDX_START:
            return (k & HidNpadButton_Plus) != 0;
        case SNES_BTN_IDX_SELECT:
            if (player_idx == 0) return select_pulse;
            return (k & HidNpadButton_Minus) != 0;
        case SNES_BTN_IDX_L:
            /* L/ZL is the second, face-adjacent Use Item input in both presets. */
            return false;
        case SNES_BTN_IDX_R:
            return (k & (HidNpadButton_R | HidNpadButton_ZR)) != 0;
        case SNES_BTN_IDX_B:
            if (scheme == 0) return (k & HidNpadButton_A) != 0; /* Switch Natural: A = Accelerate/Confirm */
            return (k & HidNpadButton_B) != 0;                  /* Classic SNES: B = Accelerate */
        case SNES_BTN_IDX_Y:
            if (scheme == 0) return (k & HidNpadButton_B) != 0; /* Switch Natural: B = Brake */
            return (k & HidNpadButton_Y) != 0;                  /* Classic SNES: Y = Brake */
        case SNES_BTN_IDX_A:
            if (scheme == 0)
                return (k & (HidNpadButton_X | HidNpadButton_L | HidNpadButton_ZL)) != 0;
            return (k & (HidNpadButton_A | HidNpadButton_L | HidNpadButton_ZL)) != 0;
        case SNES_BTN_IDX_X:
            if (scheme == 0) return (k & HidNpadButton_Y) != 0; /* Switch Natural: Y = Rear View */
            return (k & HidNpadButton_X) != 0;                  /* Classic SNES: X = Rear View */
        default:
            return false;
    }
}

void recomp_input_switch_poll_ui(bool allow_qol_toggle, float fps, float frame_ms, bool no_rom_screen) {
    ensure_pads();
    padUpdate(&s_pad[0]);
    padUpdate(&s_pad[1]);

    u64 p1_k = padGetButtons(&s_pad[0]);
    u64 t = now_ns();

    if (no_rom_screen) {
        if (padGetButtonsDown(&s_pad[0]) & (HidNpadButton_Plus | HidNpadButton_B)) {
            menu_overlay_set_quit();
        }
        return;
    }

    /* Hold '-' (~450ms) toggles QoL Menu cleanly; short tap queues SELECT */
    if (allow_qol_toggle) {
        bool minus_now = (p1_k & HidNpadButton_Minus) != 0;
        if (minus_now && !s_minus_held_prev) {
            s_minus_press_ns = t;
            s_minus_triggered_qol = false;
        } else if (minus_now && !s_minus_triggered_qol && (t - s_minus_press_ns) >= QOL_HOLD_NS) {
            s_minus_triggered_qol = true;
            menu_overlay_switch_toggle();
            s_prev_nav_buttons = combined_nav_buttons(0);
        } else if (!minus_now && s_minus_held_prev) {
            if (!s_minus_triggered_qol && !menu_overlay_is_active()) {
                s_select_pulse_frames = 3;
            }
        }
        s_minus_held_prev = minus_now;
    }

    if (s_select_pulse_frames > 0 && menu_overlay_is_active()) {
        s_select_pulse_frames = 0;
    }

    uint32_t nav_newly = 0;
    if (menu_overlay_is_active()) {
        u64 cur = combined_nav_buttons(0) &
            (HidNpadButton_Up | HidNpadButton_Down | HidNpadButton_Left | HidNpadButton_Right |
             HidNpadButton_A | HidNpadButton_B);
        u64 edge = cur & ~s_prev_nav_buttons;
        if (edge) {
            nav_newly = build_qol_nav_mask(edge);
            s_nav_hold_start_ns = t;
            s_nav_last_rep_ns = t;
        } else {
            u64 dpad_held = cur & (HidNpadButton_Up | HidNpadButton_Down | HidNpadButton_Left | HidNpadButton_Right);
            if (dpad_held && (t - s_nav_hold_start_ns) >= NAV_INIT_NS && (t - s_nav_last_rep_ns) >= NAV_REPEAT_NS) {
                nav_newly = build_qol_nav_mask(dpad_held);
                s_nav_last_rep_ns = t;
            }
        }
        s_prev_nav_buttons = cur;
    } else {
        s_prev_nav_buttons = 0;
    }

    menu_overlay_switch_update(nav_newly, fps, frame_ms);
}

void recomp_input_set_device(int port, int device_type) {
    if (port < 1 || port > 2) return;
    s_device_type[port - 1] = device_type;
    if (device_type == SNES_INPUT_MOUSE) {
        memset(&s_mouse[port - 1], 0, sizeof(SnesMouseState));
        s_mouse[port - 1].speed = 2;
    }
    if (device_type == SNES_INPUT_SUPERSCOPE && port == 2) {
        memset(&s_scope, 0, sizeof(s_scope));
        s_scope.offscreen = true;
    }
    Snes *snes = snesrecomp_get_snes();
    if (snes) {
        int lk_type = 1;
        if (device_type == SNES_INPUT_MOUSE) lk_type = 2;
        if (device_type == SNES_INPUT_SUPERSCOPE) lk_type = 3;
        snes_setInputDevice(snes, port, lk_type);
    }
}

SnesMouseState *recomp_input_get_mouse(int port) {
    if (port < 1 || port > 2) return NULL;
    if (s_device_type[port - 1] != SNES_INPUT_MOUSE) return NULL;
    return &s_mouse[port - 1];
}

SnesSuperScopeState *recomp_input_get_scope(void) {
    if (s_device_type[1] != SNES_INPUT_SUPERSCOPE) return NULL;
    return &s_scope;
}

void recomp_input_set_scope(uint16_t x, uint16_t y, uint8_t buttons) {
    s_scope.x = x;
    s_scope.y = y;
    s_scope.buttons = buttons;
    s_scope.offscreen = false;
}

void recomp_input_update(void) {
    ensure_pads();
    Snes *snes = snesrecomp_get_snes();
    if (!snes) return;

    bool block = menu_overlay_is_active() != 0;
    bool sel_pulse = false;
    if (s_select_pulse_frames > 0) {
        sel_pulse = true;
        s_select_pulse_frames--;
    }

    if (s_device_type[0] == SNES_INPUT_JOYPAD) {
        for (int btn = 0; btn < 12; btn++) {
            snes_setButtonState(snes, 1, btn, block ? false : pad_pressed_for_snes(0, btn, sel_pulse));
        }
    }
    if (s_device_type[1] == SNES_INPUT_JOYPAD) {
        for (int btn = 0; btn < 12; btn++) {
            snes_setButtonState(snes, 2, btn, block ? false : pad_pressed_for_snes(1, btn, false));
        }
    }
}

uint16_t recomp_input_read_joypad(int port) {
    Snes *snes = snesrecomp_get_snes();
    if (!snes || port < 0 || port > 3) return 0;
    return snes->portAutoRead[port];
}

uint8_t recomp_input_serial_read(int port) {
    if (port < 1 || port > 2) return 0;
    Snes *snes = snesrecomp_get_snes();
    if (!snes) return 0;
    return input_read(port == 1 ? snes->input1 : snes->input2);
}

void recomp_input_latch(bool value) {
    Snes *snes = snesrecomp_get_snes();
    if (!snes) return;
    input_latch(snes->input1, value);
    input_latch(snes->input2, value);
}
