/* Blitz3D Input APIs (9 built-ins) backed by SDL2 + exact DirectInput scancode table. */
#include "vog_port.h"
#include <SDL2/SDL.h>
#include <string.h>

/* Blitz3D uses DirectInput (DIK_*) scancodes 0..255! */
static uint8_t g_key_down[256];
static int32_t g_key_hit[256];
static int32_t g_key_queue[64];
static int g_key_q_head = 0, g_key_q_tail = 0;

static int32_t g_mouse_x = 0, g_mouse_y = 0;
static int32_t g_mouse_dx = 0, g_mouse_dy = 0;
static uint8_t g_mouse_down[8];
static int32_t g_mouse_hit[8];
static bool g_freecam_suspend = false;
static int g_select_all_pulse = 0;

static int sdl_scancode_to_dik(int sc) {
    switch (sc) {
        case SDL_SCANCODE_ESCAPE: return 1;
        case SDL_SCANCODE_1: return 2;
        case SDL_SCANCODE_2: return 3;
        case SDL_SCANCODE_3: return 4;
        case SDL_SCANCODE_4: return 5;
        case SDL_SCANCODE_5: return 6;
        case SDL_SCANCODE_6: return 7;
        case SDL_SCANCODE_7: return 8;
        case SDL_SCANCODE_8: return 9;
        case SDL_SCANCODE_9: return 10;
        case SDL_SCANCODE_0: return 11;
        case SDL_SCANCODE_MINUS: return 12;
        case SDL_SCANCODE_EQUALS: return 13;
        case SDL_SCANCODE_BACKSPACE: return 14;
        case SDL_SCANCODE_TAB: return 15;
        case SDL_SCANCODE_Q: return 16;
        case SDL_SCANCODE_W: return 17;
        case SDL_SCANCODE_E: return 18;
        case SDL_SCANCODE_R: return 19;
        case SDL_SCANCODE_T: return 20;
        case SDL_SCANCODE_Y: return 21;
        case SDL_SCANCODE_U: return 22;
        case SDL_SCANCODE_I: return 23;
        case SDL_SCANCODE_O: return 24;
        case SDL_SCANCODE_P: return 25;
        case SDL_SCANCODE_LEFTBRACKET: return 26;
        case SDL_SCANCODE_RIGHTBRACKET: return 27;
        case SDL_SCANCODE_RETURN: return 28;
        case SDL_SCANCODE_LCTRL: return 29;
        case SDL_SCANCODE_A: return 30;
        case SDL_SCANCODE_S: return 31;
        case SDL_SCANCODE_D: return 32;
        case SDL_SCANCODE_F: return 33;
        case SDL_SCANCODE_G: return 34;
        case SDL_SCANCODE_H: return 35;
        case SDL_SCANCODE_J: return 36;
        case SDL_SCANCODE_K: return 37;
        case SDL_SCANCODE_L: return 38;
        case SDL_SCANCODE_SEMICOLON: return 39;
        case SDL_SCANCODE_APOSTROPHE: return 40;
        case SDL_SCANCODE_GRAVE: return 41;
        case SDL_SCANCODE_LSHIFT: return 42;
        case SDL_SCANCODE_BACKSLASH: return 43;
        case SDL_SCANCODE_Z: return 44;
        case SDL_SCANCODE_X: return 45;
        case SDL_SCANCODE_C: return 46;
        case SDL_SCANCODE_V: return 47;
        case SDL_SCANCODE_B: return 48;
        case SDL_SCANCODE_N: return 49;
        case SDL_SCANCODE_M: return 50;
        case SDL_SCANCODE_COMMA: return 51;
        case SDL_SCANCODE_PERIOD: return 52;
        case SDL_SCANCODE_SLASH: return 53;
        case SDL_SCANCODE_RSHIFT: return 54;
        case SDL_SCANCODE_KP_MULTIPLY: return 55;
        case SDL_SCANCODE_LALT: return 56;
        case SDL_SCANCODE_SPACE: return 57;
        case SDL_SCANCODE_CAPSLOCK: return 58;
        case SDL_SCANCODE_F1: return 59;
        case SDL_SCANCODE_F2: return 60;
        case SDL_SCANCODE_F3: return 61;
        case SDL_SCANCODE_F4: return 62;
        case SDL_SCANCODE_F5: return 63;
        case SDL_SCANCODE_F6: return 64;
        case SDL_SCANCODE_F7: return 65;
        case SDL_SCANCODE_F8: return 66;
        case SDL_SCANCODE_F9: return 67;
        case SDL_SCANCODE_F10: return 68;
        case SDL_SCANCODE_NUMLOCKCLEAR: return 69;
        case SDL_SCANCODE_SCROLLLOCK: return 70;
        case SDL_SCANCODE_KP_7: return 71;
        case SDL_SCANCODE_KP_8: return 72;
        case SDL_SCANCODE_KP_9: return 73;
        case SDL_SCANCODE_KP_MINUS: return 74;
        case SDL_SCANCODE_KP_4: return 75;
        case SDL_SCANCODE_KP_5: return 76;
        case SDL_SCANCODE_KP_6: return 77;
        case SDL_SCANCODE_KP_PLUS: return 78;
        case SDL_SCANCODE_KP_1: return 79;
        case SDL_SCANCODE_KP_2: return 80;
        case SDL_SCANCODE_KP_3: return 81;
        case SDL_SCANCODE_KP_0: return 82;
        case SDL_SCANCODE_KP_PERIOD: return 83;
        case SDL_SCANCODE_F11: return 87;
        case SDL_SCANCODE_F12: return 88;
        case SDL_SCANCODE_INTERNATIONAL1: return 115; /* DIK_ABNT_C1: Brazilian ABNT2 '/' key */
        case SDL_SCANCODE_KP_ENTER: return 156;
        case SDL_SCANCODE_RCTRL: return 157;
        case SDL_SCANCODE_KP_DIVIDE: return 181;
        case SDL_SCANCODE_RALT: return 184;
        case SDL_SCANCODE_PAUSE: return 197;
        case SDL_SCANCODE_HOME: return 199;
        case SDL_SCANCODE_UP: return 200;
        case SDL_SCANCODE_PAGEUP: return 201;
        case SDL_SCANCODE_LEFT: return 203;
        case SDL_SCANCODE_RIGHT: return 205;
        case SDL_SCANCODE_END: return 207;
        case SDL_SCANCODE_DOWN: return 208;
        case SDL_SCANCODE_PAGEDOWN: return 209;
        case SDL_SCANCODE_INSERT: return 210;
        case SDL_SCANCODE_DELETE: return 211;
        default: return 0;
    }
}

void vog_input_init(void) {
    memset(g_key_down, 0, sizeof(g_key_down));
    memset(g_key_hit, 0, sizeof(g_key_hit));
    memset(g_mouse_down, 0, sizeof(g_mouse_down));
    memset(g_mouse_hit, 0, sizeof(g_mouse_hit));
    g_key_q_head = g_key_q_tail = 0;
    g_mouse_x = 0;
    g_mouse_y = 0;
    g_mouse_dx = 0;
    g_mouse_dy = 0;
    g_freecam_suspend = false;
    g_select_all_pulse = 0;
    vog_easter_egg_reset_input();
}

void vog_input_begin_frame(void) {
    /* Events are pumped by vog_gfx_poll_events() */
}

void vog_input_on_key(int sdl_scancode, bool down, int unicode_ch) {
    int dik = sdl_scancode_to_dik(sdl_scancode);
    if (dik > 0 && dik < 256) {
        bool was_down = (g_key_down[dik] != 0);
        if (down && !was_down) {
            g_key_hit[dik]++;
        }
        g_key_down[dik] = down ? 1 : 0;
        /* Track strict Shift -> / -> Ctrl press order on raw hardware key transitions
         * (supports L/R Shift, US '/', Brazilian ABNT2 '/', Numpad '/', and L/R Ctrl) */
        if (down != was_down &&
            (dik == 42 || dik == 54 || dik == 53 || dik == 115 || dik == 181 || dik == 29 || dik == 157)) {
            bool shift_down = (g_key_down[42] != 0 || g_key_down[54] != 0);
            bool slash_down = (g_key_down[53] != 0 || g_key_down[115] != 0 || g_key_down[181] != 0);
            bool ctrl_down  = (g_key_down[29] != 0 || g_key_down[157] != 0);
            vog_easter_egg_on_key_state(shift_down, slash_down, ctrl_down);
        }
        /* ESC (DIK_ESCAPE == 1) always works in FreeCam mode to exit/open pause menu:
         * immediately release FreeCam & relative mouse mode so the pause menu works cleanly! */
        if (g_freecam_suspend && dik == 1 && down) {
            vog_freecam_disable();
        }
    }
    if (down && unicode_ch > 0 && (!g_freecam_suspend || dik == 1)) {
        int next = (g_key_q_tail + 1) & 63;
        if (next != g_key_q_head) {
            g_key_queue[g_key_q_tail] = unicode_ch;
            g_key_q_tail = next;
        }
    }
}

void vog_input_on_mouse_motion(int x, int y) {
    g_mouse_x = x;
    g_mouse_y = y;
}

void vog_input_on_mouse_delta(int dx, int dy) {
    g_mouse_dx += dx;
    g_mouse_dy += dy;
}

void vog_input_consume_mouse_delta(int *dx, int *dy) {
    vog_gfx_poll_events();
    if (dx) *dx = g_mouse_dx;
    if (dy) *dy = g_mouse_dy;
    g_mouse_dx = 0;
    g_mouse_dy = 0;
}

bool vog_input_raw_keydown(int dik) {
    vog_gfx_poll_events();
    if (dik <= 0 || dik >= 256) return false;
    return g_key_down[dik] != 0;
}

void vog_input_on_focus_lost(void) {
    /* Clear modifier/combo key states on Alt-Tab / focus loss so held keys never stick */
    g_key_down[42] = g_key_down[54] = 0;
    g_key_down[53] = g_key_down[115] = g_key_down[181] = 0;
    g_key_down[56] = g_key_down[184] = 0;
    g_key_down[29] = g_key_down[157] = 0;
    vog_easter_egg_reset_input();
}

void vog_input_set_freecam_suspend(bool active) {
    g_freecam_suspend = active;
    g_select_all_pulse = 0;
    g_mouse_dx = 0;
    g_mouse_dy = 0;
    if (active) {
        /* Center virtual cursor so game camera edge-panning never fires while in FreeCam */
        g_mouse_x = vog_gfx_width() / 2;
        g_mouse_y = vog_gfx_height() / 2;
    }
    /* Flush queued key/mouse hits so nothing leaks into character controls on toggle,
     * while preserving ESC (1) hit when ESC itself just exited FreeCam! */
    int32_t esc_hit = g_key_hit[1];
    memset(g_key_hit, 0, sizeof(g_key_hit));
    memset(g_mouse_hit, 0, sizeof(g_mouse_hit));
    g_key_q_head = g_key_q_tail = 0;
    if (!active) g_key_hit[1] = esc_hit;
    if (!g_vog_cfg.headless) {
        SDL_SetRelativeMouseMode(active ? SDL_TRUE : SDL_FALSE);
    }
}

void vog_input_on_mouse_button(int button, bool down) {
    /* Blitz3D: 1=Left, 2=Right, 3=Middle; SDL: 1=Left, 2=Middle, 3=Right */
    int bb = 0;
    if (button == SDL_BUTTON_LEFT) bb = 1;
    else if (button == SDL_BUTTON_RIGHT) bb = 2;
    else if (button == SDL_BUTTON_MIDDLE) bb = 3;
    if (bb > 0 && bb < 8) {
        if (down && !g_mouse_down[bb]) g_mouse_hit[bb]++;
        g_mouse_down[bb] = down ? 1 : 0;
    }
}

int32_t _fkeydown(int32_t key) {
    vog_gfx_poll_events();
    if (key <= 0 || key >= 256) return 0;
    /* In FreeCam mode, suspend ALL keys for character & game except ESC (1)! */
    if (g_freecam_suspend && key != 1) return 0;
    /* Key 4 (select-all pulse) forces multi_select=0 on that tick so even Shift+4
     * cleanly selects all 3 heroes instead of toggling/inverting selection. */
    if (g_select_all_pulse == 1 && (key == 42 || key == 54)) {
        if (key == 54) g_select_all_pulse = 0;
        return 0;
    }
    return g_key_down[key] ? 1 : 0;
}

int32_t _fkeyhit(int32_t key) {
    vog_gfx_poll_events();
    if (key <= 0 || key >= 256) return 0;
    if (g_freecam_suspend && key != 1) return 0;
    /* Key 4 (DIK_4 = 5) selects all 3 heroes simultaneously during active 3D gameplay
     * by pulsing select_avatar_1/2/3 = 1 with multi_select = 0 into _fupdatecontrols(). */
    if (key == 2 && g_key_hit[5] > 0 &&
        _vg_game && _vg_game->world && _vg_game->local_player &&
        _vg_game->current_level > 0 &&
        _vg_game->local_player->avatar_count >= 3) {
        g_key_hit[5] = 0;
        g_key_hit[2] = g_key_hit[3] = g_key_hit[4] = 0;
        g_select_all_pulse = 2;
        return 1;
    }
    if (g_select_all_pulse > 0) {
        if (key == 3) return 1;
        if (key == 4) { g_select_all_pulse = 1; return 1; }
    }
    int32_t h = g_key_hit[key];
    g_key_hit[key] = 0;
    return h;
}

int32_t _fgetkey(void) {
    vog_gfx_poll_events();
    if (g_freecam_suspend) return 0;
    if (g_key_q_head == g_key_q_tail) return 0;
    int32_t ch = g_key_queue[g_key_q_head];
    g_key_q_head = (g_key_q_head + 1) & 63;
    return ch;
}

void _fflushkeys(void) {
    memset(g_key_hit, 0, sizeof(g_key_hit));
    g_key_q_head = g_key_q_tail = 0;
    g_select_all_pulse = 0;
}

int32_t _fmousex(void) {
    vog_gfx_poll_events();
    return g_mouse_x;
}

int32_t _fmousey(void) {
    vog_gfx_poll_events();
    return g_mouse_y;
}

int32_t _fmousehit(int32_t button) {
    vog_gfx_poll_events();
    if (g_freecam_suspend) return 0;
    if (button <= 0 || button >= 8) return 0;
    int32_t h = g_mouse_hit[button];
    g_mouse_hit[button] = 0;
    return h;
}

void _fflushmouse(void) {
    memset(g_mouse_hit, 0, sizeof(g_mouse_hit));
}

void _fmovemouse(int32_t x, int32_t y) {
    g_mouse_x = x;
    g_mouse_y = y;
    if (!g_vog_cfg.headless) {
        SDL_Window *win = SDL_GL_GetCurrentWindow();
        if (win) {
            int wx = x, wy = y;
            vog_gfx_gfx_to_win(x, y, &wx, &wy);
            SDL_WarpMouseInWindow(win, wx, wy);
        }
    }
}
