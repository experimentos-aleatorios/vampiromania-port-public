/* Testing Cheats Runtime (--cheats).
 *
 * Implements TFE-style testing cheats cleanly inside the native port without
 * modifying any auto-lifted game code in src/game/:
 *   - All cheats require --cheats and start OFF until toggled/triggered:
 *       F3: Toggle Infinite Health (God mode + zero fatigue; lethal pits still kill & respawn)
 *       F4: Toggle Infinite Mana (Ecaterina stays at 100 mana)
 *       F5: Give Petru's crossbow, Teodor's shield, and all puzzle items
 *       F6: Revive any dead avatar and refill health/mana
 *       F7: Toggle instant click-to-teleport
 *       F8: Toggle Crazy Taxi 3D objective arrow & stage guide
 *       F9: Skip to next level
 *       C:  Toggle Free-Flying Camera (WASD + Mouse; suspends game keys except ESC; leaves F11 for FPS debug)
 *       F12: Toggle HD vs Classic (original retail) textures live for side-by-side comparison
 *       L:  Toggle tips/HUD language between PT-BR (default) and English
 */
#include "vog_scene_int.h"
#include <SDL2/SDL.h>
#include <math.h>
#include <stdio.h>

extern void vog_entity_world_pos(int32_t ent, float *ox, float *oy, float *oz);
extern bool vog_ray_test_entity(int32_t h, float ox, float oy, float oz,
                                float dx, float dy, float dz, float radius,
                                float best_t, float *out_t,
                                float *out_nx, float *out_ny, float *out_nz);

static bool g_f3_prev = false;
static bool g_f4_prev = false;
static bool g_f5_prev = false;
static bool g_f6_prev = false;
static bool g_f7_prev = false;
static bool g_f9_prev = false;
static bool g_fc_key_prev = false;
static bool g_lang_prev = false;
static bool g_f12_prev = false;
static uint32_t g_hd_toast_until_ms = 0;

/* Free-Flying Camera state (C under --cheats; preserves F11 for original Show FPS debug info!) */
static bool     g_fc_active  = false;
static float    g_fc_x       = 0.0f;
static float    g_fc_y       = 0.0f;
static float    g_fc_z       = 0.0f;
static float    g_fc_pitch   = 0.0f;
static float    g_fc_yaw     = 0.0f;
static uint32_t g_fc_last_ms = 0;

void vog_hd_toggle_tick(void) {
    if (!g_vog_cfg.cheats) {
        g_f12_prev = false;
        return;
    }
    /* DIK_F12 = 88: works in menus, story book, 3D gameplay, and FreeCam */
    bool f12 = vog_input_raw_keydown(88);
    if (f12 && !g_f12_prev) {
        if (g_vog_cfg.no_hd) {
            fprintf(stderr, "[Cheats] HD textures disabled via --no-hd (F12).\n");
        } else {
            g_vog_cfg.hd_classic = !g_vog_cfg.hd_classic;
            vog_gfx_on_hd_toggle();
            g_hd_toast_until_ms = g_vog_cfg.headless ? 0u : (SDL_GetTicks() + 2000u);
            fprintf(stderr, "[Cheats] Textures switched to %s (F12).\n",
                    g_vog_cfg.hd_classic ? "CLASSIC (original)" : "HD");
        }
    }
    g_f12_prev = f12;
}

void vog_hd_toggle_draw_hud(void) {
    if (!g_vog_cfg.cheats || g_vog_cfg.no_hd || g_vog_cfg.headless || g_hd_toast_until_ms == 0u) return;
    uint32_t now = SDL_GetTicks();
    if (now >= g_hd_toast_until_ms) {
        g_hd_toast_until_ms = 0u;
        return;
    }
    const char *msg_utf8;
    if (g_vog_cfg.hd_classic) {
        msg_utf8 = g_vog_cfg.tips_en ? "CLASSIC TEXTURES (F12: Swap)" : "TEXTURAS ORIGINAIS (F12: Trocar)";
    } else {
        msg_utf8 = g_vog_cfg.tips_en ? "HD TEXTURES (F12: Swap)" : "TEXTURAS HD (F12: Trocar)";
    }
    char msg[128];
    vog_utf8_to_latin1(msg_utf8, msg, sizeof(msg));

    int gw = vog_gfx_width(), gh = vog_gfx_height();
    if (gw <= 0) gw = 800;
    if (gh <= 0) gh = 600;
    int fh = _ffontheight();
    if (fh < 12) fh = 16;
    int tw = _fstringwidth(__bbStrConst(msg));
    int pad_x = 12, pad_y = 5;
    int bw = tw + pad_x * 2, bh = fh + pad_y * 2;
    /* Place cleanly below top cheat bar when in 3D gameplay, or top-left in menus */
    bool in_world = (_vg_game && _vg_game->world);
    int bx0 = 10;
    int by0 = in_world ? 26 : 10;
    int vx = 0, vy = 0, vw = gw, vh = gh;
    vog_gfx_get_2d_viewport(&vx, &vy, &vw, &vh);

    glPushAttrib(GL_ALL_ATTRIB_BITS);
    glMatrixMode(GL_PROJECTION); glPushMatrix(); glLoadIdentity();
    glOrtho(0.0, (double)gw, (double)gh, 0.0, -1.0, 1.0);
    glMatrixMode(GL_MODELVIEW); glPushMatrix(); glLoadIdentity();
    glViewport(vx, vy, vw, vh);
    glDisable(GL_DEPTH_TEST); glDisable(GL_LIGHTING);
    glDisable(GL_TEXTURE_2D); glDisable(GL_FOG);
    glEnable(GL_BLEND); glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
    glColor4f(0.04f, 0.04f, 0.06f, 0.80f);
    glBegin(GL_QUADS);
    glVertex2i(bx0, by0); glVertex2i(bx0 + bw, by0);
    glVertex2i(bx0 + bw, by0 + bh); glVertex2i(bx0, by0 + bh);
    glEnd();
    if (g_vog_cfg.hd_classic) glColor4f(1.00f, 0.72f, 0.25f, 0.90f);
    else                      glColor4f(0.30f, 0.95f, 0.65f, 0.90f);
    glBegin(GL_LINE_LOOP);
    glVertex2i(bx0, by0); glVertex2i(bx0 + bw, by0);
    glVertex2i(bx0 + bw, by0 + bh); glVertex2i(bx0, by0 + bh);
    glEnd();
    glPopMatrix();
    glMatrixMode(GL_PROJECTION); glPopMatrix();
    glPopAttrib();

    _fcolor(0, 0, 0);
    _ftext(bx0 + pad_x + 1, by0 + pad_y + 1, __bbStrConst(msg), 0, 0);
    if (g_vog_cfg.hd_classic) _fcolor(255, 195, 75);
    else                      _fcolor(95, 255, 175);
    _ftext(bx0 + pad_x, by0 + pad_y, __bbStrConst(msg), 0, 0);
}

void vog_lang_tick(void) {
    if (!_vg_game || !_vg_game->world || vog_debug_is_bbox_active()) {
        g_lang_prev = false;
        return;
    }
    /* DIK_L = 38: toggle tips/HUD language between PT-BR (default) and EN */
    bool l_down = vog_input_raw_keydown(38);
    if (l_down && !g_lang_prev) {
        g_vog_cfg.tips_en = !g_vog_cfg.tips_en;
        fprintf(stderr, "[HUD] Tips language switched to %s (L).\n",
                g_vog_cfg.tips_en ? "English (EN)" : "Portugues (PT-BR)");
    }
    g_lang_prev = l_down;
}

bool vog_freecam_is_active(void) {
    return g_fc_active;
}

void vog_freecam_disable(void) {
    if (!g_fc_active && !g_vog_cfg.freecam) return;
    g_fc_active = false;
    g_vog_cfg.freecam = false;
    vog_input_set_freecam_suspend(false);
    fprintf(stderr, "[Cheats] Free-Flying Camera OFF.\n");
}

void vog_freecam_get_pose(float *x, float *y, float *z, float *pitch, float *yaw) {
    if (x) *x = g_fc_x;
    if (y) *y = g_fc_y;
    if (z) *z = g_fc_z;
    if (pitch) *pitch = g_fc_pitch;
    if (yaw) *yaw = g_fc_yaw;
}

void vog_freecam_tick(bool from_render) {
    if (!g_vog_cfg.cheats || !_vg_game || !_vg_game->world || _vg_game->world->camera <= 0) {
        if (g_fc_active) vog_freecam_disable();
        g_fc_key_prev = false;
        return;
    }

    /* DIK_C = 46: edge-triggered toggle using raw keyboard state so it works even while suspended
     * (preserves F11 = 87 for the original game's Show FPS / debug info overlay!) */
    if (!from_render) {
        bool c_key = vog_input_raw_keydown(46);
        if (c_key && !g_fc_key_prev) {
            if (!g_fc_active) {
                int32_t cam = _vg_game->world->camera;
                vog_entity_world_pos(cam, &g_fc_x, &g_fc_y, &g_fc_z);
                g_fc_pitch = _fentitypitch(cam, 1);
                g_fc_yaw   = _fentityyaw(cam, 1);
                if (g_fc_pitch >  89.0f) g_fc_pitch =  89.0f;
                if (g_fc_pitch < -89.0f) g_fc_pitch = -89.0f;
                g_fc_active = true;
                g_vog_cfg.freecam = true;
                g_fc_last_ms = g_vog_cfg.headless ? 0u : SDL_GetTicks();
                vog_input_set_freecam_suspend(true);
                fprintf(stderr, "[Cheats] Free-Flying Camera ON (C) at (%.1f, %.1f, %.1f) pitch=%.1f yaw=%.1f.\n",
                        g_fc_x, g_fc_y, g_fc_z, g_fc_pitch, g_fc_yaw);
            } else {
                vog_freecam_disable();
            }
        }
        g_fc_key_prev = c_key;
    }

    if (!g_fc_active) return;

    /* ESC (DIK_ESCAPE = 1) exits FreeCam immediately so the game pause/exit menu opens cleanly */
    if (vog_input_raw_keydown(1)) {
        vog_freecam_disable();
        return;
    }

    /* Apply mouse look delta (Blitz3D LH: +yaw turns left, +pitch looks down) */
    int mdx = 0, mdy = 0;
    vog_input_consume_mouse_delta(&mdx, &mdy);
    if (mdx != 0 || mdy != 0) {
        const float sens = 0.18f;
        g_fc_yaw   -= (float)mdx * sens;
        g_fc_pitch += (float)mdy * sens;
        while (g_fc_yaw >  180.0f) g_fc_yaw -= 360.0f;
        while (g_fc_yaw < -180.0f) g_fc_yaw += 360.0f;
        if (g_fc_pitch >  89.0f) g_fc_pitch =  89.0f;
        if (g_fc_pitch < -89.0f) g_fc_pitch = -89.0f;
    }

    float dt = 0.0f;
    if (g_vog_cfg.headless || g_vog_cfg.det_clock) {
        if (from_render) return; /* deterministic single step per simulation tick */
        dt = (_vg_fdeltatime > 0.001f && _vg_fdeltatime < 0.2f) ? _vg_fdeltatime : (1.0f / 30.0f);
    } else {
        uint32_t now = SDL_GetTicks();
        if (g_fc_last_ms == 0u) g_fc_last_ms = now;
        dt = (now >= g_fc_last_ms) ? ((float)(now - g_fc_last_ms) * 0.001f) : 0.0f;
        g_fc_last_ms = now;
        if (dt > 0.1f) dt = 0.1f;
    }
    if (dt <= 0.0f) return;

    /* Blitz3D LH camera basis from (pitch, yaw, roll=0):
     *   fwd   = (-sin(yaw)*cos(pitch), -sin(pitch), cos(yaw)*cos(pitch))
     *   right = ( cos(yaw),             0,          sin(yaw)) */
    float pr = g_fc_pitch * (3.14159265358979323846f / 180.0f);
    float yr = g_fc_yaw   * (3.14159265358979323846f / 180.0f);
    float cp = cosf(pr), sp = sinf(pr);
    float cy = cosf(yr), sy = sinf(yr);
    float fx = -sy * cp, fy = -sp, fz = cy * cp;
    float rx =  cy,                rz = sy;

    float move_f = 0.0f, move_r = 0.0f, move_u = 0.0f;
    if (vog_input_raw_keydown(17)) move_f += 1.0f; /* W */
    if (vog_input_raw_keydown(31)) move_f -= 1.0f; /* S */
    if (vog_input_raw_keydown(32)) move_r += 1.0f; /* D */
    if (vog_input_raw_keydown(30)) move_r -= 1.0f; /* A */
    if (vog_input_raw_keydown(57) || vog_input_raw_keydown(18)) move_u += 1.0f; /* Space / E */
    if (vog_input_raw_keydown(29) || vog_input_raw_keydown(157) || vog_input_raw_keydown(16)) move_u -= 1.0f; /* Ctrl / Q */

    float speed = (vog_input_raw_keydown(42) || vog_input_raw_keydown(54)) ? 72.0f : 24.0f;
    float step = speed * dt;
    g_fc_x += (fx * move_f + rx * move_r) * step;
    g_fc_y += (fy * move_f + move_u) * step;
    g_fc_z += (fz * move_f + rz * move_r) * step;
}

static inline bool bb_alive(void *obj) {
    return __bbObjCompare((BBObj *)obj, NULL) != 0;
}

/* Lightweight, auto-freed (auto_free=1) teleport/cheat sparkle puff.
 * Unlike the game's _fspawneffect() (40/s for 0.5s with auto_free=0, which
 * leaks 20+ sprites per call until level unload), this spawns ~4 small sparks
 * and frees its emitter and sprites automatically once they fade (~0.5s). */
static void cheats_spawn_poof(float x, float y, float z) {
    if (!_vg_res || _vg_res->mana_sprite <= 0) return;
    struct _ttemitter *e = _fcreateemitter(0, 0);
    if (!bb_alive(e)) return;
    _fpositionentity(e->parent, x, y, z, 0);
    struct _ttparticle_def *pd = _femittergetparticledef(e);
    if (bb_alive(pd)) {
        (void)_fparticledefentity(pd, _vg_res->mana_sprite);
        (void)_fparticledefsizes(pd, 0.45f, 0.65f, 0.10f, 0.20f);
        (void)_fparticledefcolors(pd, 220.0f, 240.0f, 255.0f, 40.0f, 120.0f, 255.0f);
        (void)_fparticledeflifes(pd, 0.25f, 0.40f);
        (void)_fparticledefalphas(pd, 0.75f, 0.0f);
        (void)_fparticledefdamping(pd, 0.2f);
        (void)_fparticledefchaos(pd, 0.15f);
    }
    (void)_femittersetrate(e, 25.0f);
    (void)_femittersetposoffset(e, 0.0f, 0.1f, 0.0f, 0.2f, 0.35f, 0.2f);
    (void)_femittersetspeedoffset(e, 0.0f, 0.8f, 0.0f, 0.4f, 0.3f, 0.4f);
    (void)_femittersetglobalspeed(e, 0.0f, 1.8f, 0.0f);
    (void)_femittersetvelocity(e, 0.0f, 0.0f, 0.0f);
    (void)_femitterplay(e, 0.14f, 1); /* auto_free = 1: ~3-4 sparks, auto-freed! */
}

static void cheats_give_gear(void) {
    if (!_vg_game || !_vg_game->local_player) return;
    for (int i = 0; i <= 2; i++) {
        struct _tavatar *av = _vg_game->local_player->avatars[i];
        if (!av) continue;
        if (av->avatar_class == 1) (void)_favatarpetrugetcrossbow(av);
        if (av->avatar_class == 3) (void)_favatarteodorgetshield(av);
        (void)_ffunc_item_pick(av, 3);
        (void)_ffunc_item_pick(av, 4);
        (void)_ffunc_item_pick(av, 5);
        (void)_ffunc_item_pick(av, 6);
        if (av->entity) {
            float ax, ay, az;
            vog_entity_world_pos(av->entity, &ax, &ay, &az);
            cheats_spawn_poof(ax, ay, az);
            if (_vg_res && _vg_res->ecaterina_charge_life_sound) {
                (void)_fplaygsound(_vg_res->ecaterina_charge_life_sound, av->entity, 0.0f, 1.0f, 0.0f, 0);
            }
        }
    }
    fprintf(stderr, "[Cheats] Granted Crossbow, Shield, and puzzle items (F5).\n");
}

static void cheats_refill_all(void) {
    if (!_vg_game || !_vg_game->local_player) return;
    for (int i = 0; i <= 2; i++) {
        struct _tavatar *av = _vg_game->local_player->avatars[i];
        if (!av) continue;
        if (av->is_dead) {
            av->is_dead = 0;
            (void)_favatarcancelactions(av, 0, 0);
            __bbObjStore(&av->cur_action, NULL);
            if (av->entity) (void)_fentityalphaut(av->entity, 1.0f, 1);
        }
        av->health = 100.0f;
        av->fatigue = 0.0f;
        if (av->avatar_class == 2) av->mana = 100.0f;
        if (av->entity) {
            float ax, ay, az;
            vog_entity_world_pos(av->entity, &ax, &ay, &az);
            cheats_spawn_poof(ax, ay, az);
        }
    }
    fprintf(stderr, "[Cheats] Revived and refilled all avatars (F6).\n");
}

void vog_cheats_tick(void) {
    if (!g_vog_cfg.cheats) return;
    if (!_vg_game || !_vg_game->local_player) return;

    /* 1. Testing hotkeys (edge-triggered using _fkeydown so we don't steal _fkeyhit):
     *    DIK_F3 = 61 (Inf HP), DIK_F4 = 62 (Inf MP, ignore Alt+F4),
     *    DIK_F5 = 63, DIK_F6 = 64, DIK_F9 = 67 */
    bool alt_held = (_fkeydown(56) != 0 || _fkeydown(184) != 0);
    bool f3 = (_fkeydown(61) != 0);
    bool f4 = (!alt_held && _fkeydown(62) != 0);
    bool f5 = (_fkeydown(63) != 0);
    bool f6 = (_fkeydown(64) != 0);
    bool f9 = (_fkeydown(67) != 0);
    if (f3 && !g_f3_prev) {
        g_vog_cfg.inf_hp = !g_vog_cfg.inf_hp;
        if (!g_vog_cfg.inf_hp) {
            /* Immediately restore normal vulnerability when toggled OFF */
            for (int i = 0; i <= 2; i++) {
                struct _tavatar *av = _vg_game->local_player->avatars[i];
                if (av) av->invulnerable = 0;
            }
        }
        fprintf(stderr, "[Cheats] Infinite Health %s (F3).\n", g_vog_cfg.inf_hp ? "ON" : "OFF");
    }
    if (f4 && !g_f4_prev) {
        g_vog_cfg.inf_mp = !g_vog_cfg.inf_mp;
        fprintf(stderr, "[Cheats] Infinite Mana %s (F4).\n", g_vog_cfg.inf_mp ? "ON" : "OFF");
    }
    if (f5 && !g_f5_prev) cheats_give_gear();
    if (f6 && !g_f6_prev) cheats_refill_all();
    if (f9 && !g_f9_prev) {
        if (_vg_game->current_level > 0 && _vg_game->current_level < 10 && _vg_game->queued_level == 0) {
            fprintf(stderr, "[Cheats] Skipping to level %d (F9).\n", _vg_game->current_level + 1);
            (void)_fgamequeuelevelchange(_vg_game->current_level + 1, 1);
        }
    }
    g_f3_prev = f3;
    g_f4_prev = f4;
    g_f5_prev = f5;
    g_f6_prev = f6;
    g_f9_prev = f9;

    /* 2. Infinite Mana (F4): keep Ecaterina at 100 mana */
    if (g_vog_cfg.inf_mp) {
        for (int i = 0; i <= 2; i++) {
            struct _tavatar *av = _vg_game->local_player->avatars[i];
            if (av && av->is_dead == 0 && av->avatar_class == 2) {
                av->mana = 100.0f;
            }
        }
    }

    if (!g_vog_cfg.inf_hp) return;

    /* 3. Infinite Health / God Mode (F3): full health & zero fatigue on living player avatars */
    for (int i = 0; i <= 2; i++) {
        struct _tavatar *av = _vg_game->local_player->avatars[i];
        if (!av) continue;
        if (av->is_dead == 0) {
            av->invulnerable = 1;
            av->health = 100.0f;
            av->fatigue = 0.0f;
        }
    }

    /* 4. Lethal pit exception: allow trigger_hurt zones with damage >= 100
     *    (magma/mine/snow/endgame pits) to kill & respawn the avatar normally! */
    if (_vg_game->world) {
        struct _tgentity *ent = _vg_game->world->entities;
        while (ent != NULL) {
            if (ent->user_data && ent->user_data->class_id == 14 &&
                ent->user_data->trigger_hurt &&
                ent->user_data->trigger_hurt->damage >= 100.0f) {
                struct _tttrigger_hurt *tr = ent->user_data->trigger_hurt;
                for (int i = 0; i <= 2; i++) {
                    struct _tavatar *av = _vg_game->local_player->avatars[i];
                    if (!av || av->is_dead != 0 || av->entity <= 0) continue;
                    float ax = _fentityx(av->entity, 1);
                    float ay = _fentityy(av->entity, 1);
                    float az = _fentityz(av->entity, 1);
                    if (_fgentityspheretest(ent, ax, ay, az, av->radius) != 0) {
                        av->invulnerable = 0;
                        (void)_favatarhurt(av, tr->damage, 0);
                        tr->wait_timer = tr->wait_time;
                    }
                }
            }
            ent = ent->next_entity;
        }
    }
}

void vog_cheats_draw_hud(void) {
    if (!g_vog_cfg.cheats || !_vg_game || !_vg_game->world) return;
    char utf8_bar[256], bar[256];
    const char *hd_tag = (g_vog_cfg.no_hd || g_vog_cfg.hd_classic) ? "Orig" : "HD";
    if (g_vog_cfg.tips_en) {
        snprintf(utf8_bar, sizeof(utf8_bar),
                 "CHEATS [F3:HP:%s F4:MP:%s F5:Gear F6:Heal F7:TP:%s F8:Arrow:%s F9:Next C:Cam:%s F12:%s L:EN]",
                 g_vog_cfg.inf_hp ? "ON" : "OFF",
                 g_vog_cfg.inf_mp ? "ON" : "OFF",
                 g_vog_cfg.teleport ? "ON" : "OFF",
                 g_vog_cfg.arrow ? "ON" : "OFF",
                 g_fc_active ? "ON" : "OFF",
                 hd_tag);
    } else {
        snprintf(utf8_bar, sizeof(utf8_bar),
                 "CHEATS [F3:HP:%s F4:MP:%s F5:Itens F6:Curar F7:TP:%s F8:Seta:%s F9:Próx C:Câm:%s F12:%s L:PT-BR]",
                 g_vog_cfg.inf_hp ? "ON" : "OFF",
                 g_vog_cfg.inf_mp ? "ON" : "OFF",
                 g_vog_cfg.teleport ? "ON" : "OFF",
                 g_vog_cfg.arrow ? "ON" : "OFF",
                 g_fc_active ? "ON" : "OFF",
                 hd_tag);
    }
    vog_utf8_to_latin1(utf8_bar, bar, sizeof(bar));
    _fcolor(0, 0, 0);
    _ftext(9, 7, __bbStrConst(bar), 0, 0);
    _fcolor(255, 220, 60);
    _ftext(8, 6, __bbStrConst(bar), 0, 0);

    if (g_fc_active) {
        char fc_utf8[224], fc_lat[224];
        if (g_vog_cfg.tips_en) {
            snprintf(fc_utf8, sizeof(fc_utf8),
                     "FREE CAM [WASD: Fly | Mouse: Look | Space/Ctrl: Up/Down | Shift: Fast | C: Exit Cam | ESC: Pause] (%.0f, %.0f, %.0f)",
                     g_fc_x, g_fc_y, g_fc_z);
        } else {
            snprintf(fc_utf8, sizeof(fc_utf8),
                     "CÂMERA LIVRE [WASD: Voar | Mouse: Olhar | Espaço/Ctrl: Subir/Descer | Shift: Rápido | C: Sair | ESC: Menu] (%.0f, %.0f, %.0f)",
                     g_fc_x, g_fc_y, g_fc_z);
        }
        vog_utf8_to_latin1(fc_utf8, fc_lat, sizeof(fc_lat));
        int gw = vog_gfx_width(), gh = vog_gfx_height();
        int cx = gw / 2;
        int ty = gh - 26;
        int fh = _ffontheight();
        if (fh < 14) fh = 18;
        int tw = _fstringwidth(__bbStrConst(fc_lat));
        int bw = tw + 24, bh = fh + 10;
        int bx0 = cx - bw / 2, by0 = ty - 5;
        int vx = 0, vy = 0, vw = gw, vh = gh;
        vog_gfx_get_viewport(&vx, &vy, &vw, &vh);

        glPushAttrib(GL_ALL_ATTRIB_BITS);
        glMatrixMode(GL_PROJECTION); glPushMatrix(); glLoadIdentity();
        glOrtho(0.0, (double)gw, (double)gh, 0.0, -1.0, 1.0);
        glMatrixMode(GL_MODELVIEW); glPushMatrix(); glLoadIdentity();
        glViewport(vx, vy, vw, vh);
        glDisable(GL_DEPTH_TEST); glDisable(GL_LIGHTING);
        glDisable(GL_TEXTURE_2D); glDisable(GL_FOG);
        glEnable(GL_BLEND); glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
        glColor4f(0.02f, 0.05f, 0.08f, 0.76f);
        glBegin(GL_QUADS);
        glVertex2i(bx0, by0); glVertex2i(bx0 + bw, by0);
        glVertex2i(bx0 + bw, by0 + bh); glVertex2i(bx0, by0 + bh);
        glEnd();
        glColor4f(0.25f, 0.90f, 1.00f, 0.85f);
        glBegin(GL_LINE_LOOP);
        glVertex2i(bx0, by0); glVertex2i(bx0 + bw, by0);
        glVertex2i(bx0 + bw, by0 + bh); glVertex2i(bx0, by0 + bh);
        glEnd();
        glPopMatrix();
        glMatrixMode(GL_PROJECTION); glPopMatrix();
        glPopAttrib();

        _fcolor(0, 0, 0);
        _ftext(cx + 1, ty + 1, __bbStrConst(fc_lat), 1, 0);
        _fcolor(120, 240, 255);
        _ftext(cx, ty, __bbStrConst(fc_lat), 1, 0);
    }
}

/* ==========================================================================
 * Instant Teleport Mode (--tp, toggle in-game with F7)
 * Teleports selected player avatars directly to clicked walk destinations!
 * ========================================================================== */

static bool tp_find_floor_y(float wx, float start_y, float wz, float *out_floor_y) {
    float best_t = 1.0f;
    bool hit = false;
    float dy = -4.5f;
    for (int32_t i = 1; i <= g_max_ent; i++) {
        BBEntity *e = &g_entities[i];
        if (!e->used || e->col_type != 2 || e->pick_mode <= 0) continue;
        if (!vog_ent_effectively_visible(i)) continue;
        float ht, nx, ny, nz;
        if (vog_ray_test_entity(i, wx, start_y, wz, 0.0f, dy, 0.0f, 0.0f, best_t, &ht, &nx, &ny, &nz)) {
            if (ny > 0.35f) {
                best_t = ht;
                hit = true;
            }
        }
    }
    if (hit && out_floor_y) {
        *out_floor_y = start_y + dy * best_t;
    }
    return hit;
}

void vog_tp_tick(void) {
    if (!g_vog_cfg.cheats) return;
    /* DIK_F7 = 65: toggle click-to-teleport under --cheats */
    bool f7 = (_fkeydown(65) != 0);
    if (f7 && !g_f7_prev) {
        g_vog_cfg.teleport = !g_vog_cfg.teleport;
        fprintf(stderr, "[Cheats] Instant click-to-teleport %s (F7).\n", g_vog_cfg.teleport ? "ON" : "OFF");
    }
    g_f7_prev = f7;

    if (!g_vog_cfg.teleport || !_vg_game || !_vg_game->local_player) return;

    for (int i = 0; i < _vg_game->local_player->avatar_count && i < 4; i++) {
        struct _tavatar *av = _vg_game->local_player->avatars[i];
        if (!bb_alive(av) || av->is_dead != 0 || av->entity <= 0 || !bb_alive(av->cur_action)) continue;
        if (av->cur_action->action_type == 8) continue; /* never interrupt death/respawn */

        /* Find clicked walk/run action in current or pending queue (e.g. queued behind fall/land).
         * IMPORTANT: Always test liveness via bb_alive() (__bbObjCompare != NULL), because
         * _favatarcancelactions() deletes BBObj nodes in-place (leaving tombstone pointers). */
        struct _tavataraction *act = av->cur_action;
        while (bb_alive(act) && !(act->action_type == 1 && !bb_alive(act->target_avatar))) {
            act = act->next_action;
        }
        if (!bb_alive(act)) continue;

        int32_t ref_ent = (bb_alive(act->target_gentity) && act->target_gentity->entity > 0)
                        ? act->target_gentity->entity : 0;
        _ftformpoint(act->target_x, act->target_y, act->target_z, ref_ent, 0);
        float wx = _ftformedx(), wy = _ftformedy(), wz = _ftformedz();

        float cx, cy, cz;
        vog_entity_world_pos(av->entity, &cx, &cy, &cz);

        /* Snap destination Y cleanly onto walkable floor below clicked surface */
        float floor_y = wy;
        float spawn_y = tp_find_floor_y(wx, wy + 1.8f, wz, &floor_y)
                      ? (floor_y + av->radius + 0.06f)
                      : (wy + av->radius + 0.06f);

        /* Detach from any moving elevator/platform before teleporting */
        if (av->is_parented != 0) {
            _fentityparent(av->entity, 0, 1);
            av->is_parented = 0;
        }

        /* Face travel direction (Blitz3D LH yaw: +yaw turns +Z toward -X) */
        float dx = wx - cx, dz = wz - cz;
        float dist2_xz = dx * dx + dz * dz;
        if (dist2_xz > 0.04f) {
            float yaw = atan2f(-dx, dz) * 57.29577951308232f;
            _frotateentity(av->entity, 0.0f, yaw, 0.0f, 1);
        }

        _fpositionentity(av->entity, wx, spawn_y, wz, 1);
        _fresetentity(av->entity);
        if (av->entity > 0 && av->entity < MAX_ENTITIES) g_entities[av->entity].capt_valid = false;
        av->pos_reset = 1;
        av->on_ground = 1;
        av->prev_x = wx; av->prev_y = spawn_y; av->prev_z = wz;
        av->vel_x = av->vel_y = av->vel_z = 0.0f;
        av->fatigue = 0.0f;

        /* Cancel actions AND clear av->cur_action to NULL so the deleted tombstone is never re-read! */
        (void)_favatarcancelactions(av, 0, 0);
        __bbObjStore(&av->cur_action, NULL);

        /* Subtle, auto-freed sparkle puff only when actually moving (> 0.5m) */
        if (dist2_xz > 0.25f) {
            cheats_spawn_poof(wx, spawn_y, wz);
        }
    }
}

/* ==========================================================================
 * Port Easter Egg (Shift -> / -> Ctrl in strict press order)
 * ==========================================================================
 * Holding Shift first, then '/' (US '/', Brazilian ABNT2 '/', or Numpad '/')
 * while holding Shift, then Ctrl while holding Shift+'/' freezes the game,
 * plays 5 slow, gentle (non-strobe, 1.25 Hz) white surges that briefly
 * crossfade in the glowing green-aura sorceress graphic over the frozen frame,
 * and locks the display permanently until ESC or Alt+F4 exits the application.
 * Works unconditionally (without --cheats or --debug).
 */

static int  g_easter_key_stage = 0; /* 0=idle, 1=Shift, 2=Shift+Slash, -1=poisoned/latched */
static bool g_easter_pending   = false;

void vog_easter_egg_reset_input(void) {
    g_easter_key_stage = 0;
    g_easter_pending = false;
}

bool vog_easter_egg_is_pending(void) {
    return g_easter_pending;
}

bool vog_easter_egg_consume_pending(void) {
    bool v = g_easter_pending;
    g_easter_pending = false;
    return v;
}

void vog_easter_egg_on_key_state(bool shift_down, bool slash_down, bool ctrl_down) {
    if (!shift_down && !slash_down && !ctrl_down) {
        g_easter_key_stage = 0;
        return;
    }
    switch (g_easter_key_stage) {
    case 0:
        if (shift_down && !slash_down && !ctrl_down) {
            g_easter_key_stage = 1;
        } else {
            g_easter_key_stage = -1;
        }
        break;
    case 1:
        if (!shift_down || ctrl_down) {
            g_easter_key_stage = -1;
        } else if (slash_down) {
            g_easter_key_stage = 2;
        }
        break;
    case 2:
        if (!shift_down || !slash_down) {
            g_easter_key_stage = -1;
        } else if (ctrl_down) {
            /* Exact ordered chord Shift -> / -> Ctrl achieved! Latch until full release. */
            g_easter_key_stage = -1;
            g_easter_pending = true;
        }
        break;
    default: /* -1: wrong order or already triggered; wait until all 3 keys are released */
        break;
    }
}

/* Photosensitive-safe (non-strobe) envelope for the 5 gentle white pulses and
 * brief crossfade-in of the overlay graphic:
 *   - 5 smooth sin^2 pulses of 0.80 s each (1.25 Hz, well below the 3 Hz threshold)
 *   - Moderate soft white wash peak (0.38 .. 0.54, never harsh full-white strobe)
 *   - Overlay graphic briefly glimpses stronger during each surge and smoothly
 *     locks to 1.00 across the 5th pulse, then stays completely still forever. */
void vog_easter_egg_eval_phase(float elapsed_sec, float *out_white_alpha, float *out_art_alpha) {
    const int   num_pulses = 5;
    const float pulse_dur  = 0.80f; /* 1.25 Hz -> safe, gentle, non-strobe */
    const float total_dur  = (float)num_pulses * pulse_dur; /* 4.00 s */

    float w_a = 0.0f;
    float a_a = 1.0f;

    if (elapsed_sec <= 0.0f) {
        w_a = 0.0f;
        a_a = 0.0f;
    } else if (elapsed_sec < total_dur) {
        int idx = (int)(elapsed_sec / pulse_dur);
        if (idx >= num_pulses) idx = num_pulses - 1;
        float u = (elapsed_sec - (float)idx * pulse_dur) / pulse_dur;
        if (u < 0.0f) u = 0.0f;
        if (u > 1.0f) u = 1.0f;

        /* Smooth C1-continuous bell curve sin^2(pi * u) */
        float s = sinf(3.14159265358979323846f * u);
        float bell = s * s;

        float peak_white = 0.38f + 0.04f * (float)idx; /* 0.38, 0.42, 0.46, 0.50, 0.54 */
        w_a = peak_white * bell;

        /* Progressive base + brief crossfade surge on each of the 5 gentle white pulses */
        static const float base_start[5] = { 0.00f, 0.06f, 0.16f, 0.32f, 0.56f };
        static const float base_end[5]   = { 0.06f, 0.16f, 0.32f, 0.56f, 1.00f };
        static const float peek_boost[5] = { 0.14f, 0.20f, 0.24f, 0.26f, 0.28f };

        if (idx < 4) {
            /* Smoothly ramp baseline across the pulse plus a brief ethereal peek */
            float smooth_u = 0.5f - 0.5f * cosf(3.14159265358979323846f * u);
            a_a = base_start[idx] + (base_end[idx] - base_start[idx]) * smooth_u + peek_boost[idx] * bell;
        } else {
            /* Final 5th pulse smoothly brings the graphic to solid 1.00 by pulse peak (u=0.55) and holds */
            float ramp = u / 0.55f;
            if (ramp > 1.0f) ramp = 1.0f;
            float smooth_r = 0.5f - 0.5f * cosf(3.14159265358979323846f * ramp);
            a_a = base_start[4] + (1.0f - base_start[4]) * smooth_r;
        }
        if (a_a > 1.0f) a_a = 1.0f;
        if (a_a < 0.0f) a_a = 0.0f;
    } else {
        w_a = 0.0f;
        a_a = 1.0f;
    }

    if (out_white_alpha) *out_white_alpha = w_a;
    if (out_art_alpha)   *out_art_alpha   = a_a;
}
