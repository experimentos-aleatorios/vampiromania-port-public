/* Recovered Developer & Debug Runtime (--debug, --record, --play).
 *
 * Restores the original 2002 developer tools still present inside the lifted
 * retail game code (src/game/) without modifying any
 * decompiled game source:
 *   - F11:    Original FPS / Tris / VidMem overlay (_vg_bscrinfo, auto-ON under --debug)
 *   - M:      Original 3D Wireframe mode (_vg_bwire, also honors vog.ini Wireframe=True)
 *   - H:      3D Triggers / Exits / Collision Spheres & OBBs wireframe overlay
 *   - B:      Original interactive BBox editor (_fsetupbbox / _fupdatebbox / _fdisplaybbox):
 *             J/L (X), I/K (Y), U/O (Z), Right-Shift + keys to resize, 9 to log via _fdebuglog
 *   - -/=/0:  Original game speed control via _fsetgamespeed (0.25x / 0.5x / 1.0x / 2.0x / 4.0x)
 *   - R:      Original VCR demo recorder (_fvcr_record / _fvcr_stop -> savegame/demo_NNN.vmnd)
 *   - CLI:    --record <file.vmnd> and --play <file.vmnd> (deterministic _fvcr_play playback)
 */
#include "vog_scene_int.h"
#include <math.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>

extern void vog_entity_world_pos(int32_t ent, float *ox, float *oy, float *oz);

static const float k_debug_speeds[5] = { 0.25f, 0.5f, 1.0f, 2.0f, 4.0f };
static int   g_speed_idx    = 2; /* 1.0x */
static bool  g_show_hitboxes = false;
static bool  g_auto_fps_done = false;
static bool  g_cli_rec_started = false;
static char  g_rec_path[512] = "";

static bool g_m_prev     = false;
static bool g_h_prev     = false;
static bool g_b_prev     = false;
static bool g_minus_prev = false;
static bool g_eq_prev    = false;
static bool g_zero_prev  = false;
static bool g_r_prev     = false;

static inline bool bb_alive(void *obj) {
    return __bbObjCompare((BBObj *)obj, NULL) != 0;
}

static struct _tavatar *debug_selected_avatar(void) {
    if (!_vg_game || !_vg_game->local_player) return NULL;
    for (int i = 0; i < _vg_game->local_player->avatar_count && i < 4; i++) {
        struct _tavatar *av = _vg_game->local_player->avatars[i];
        if (bb_alive(av) && av->entity > 0 && av->selected != 0) return av;
    }
    return _vg_game->local_player->avatars[0];
}

static void debug_toggle_bbox(void) {
    if (_vg_bboxent > 0 && _vg_bboxent < MAX_ENTITIES && g_entities[_vg_bboxent].used) {
        _ffreeentity(_vg_bboxent);
        _vg_bboxent = 0;
        fprintf(stderr, "[Debug] BBox editor OFF (B).\n");
        return;
    }
    _vg_bboxent = 0;
    struct _tavatar *av = debug_selected_avatar();
    if (!bb_alive(av) || av->entity <= 0 || av->entity >= MAX_ENTITIES || !g_entities[av->entity].used) return;
    BBEntity *e = &g_entities[av->entity];
    float bx, by, bz, bw, bh, bd;
    if (e->has_col_box) {
        bx = e->col_bx; by = e->col_by; bz = e->col_bz;
        bw = e->col_bw; bh = e->col_bh; bd = e->col_bd;
    } else {
        float r = (e->col_rx > 0.05f) ? e->col_rx : 0.45f;
        bx = -r; by = -r; bz = -r;
        bw = r * 2.0f; bh = r * 2.0f; bd = r * 2.0f;
    }
    _fsetupbbox(av->entity, bx, by, bz, bw, bh, bd);
    fprintf(stderr, "[Debug] BBox editor ON (B) on entity #%d: (%.2f, %.2f, %.2f, %.2f, %.2f, %.2f).\n",
            av->entity, bx, by, bz, bw, bh, bd);
}

static void debug_next_demo_path(char *out, size_t out_sz) {
    const char *base = (g_vog_cfg.game_dir && g_vog_cfg.game_dir[0]) ? g_vog_cfg.game_dir : ".";
    char dir[1024];
    snprintf(dir, sizeof(dir), "%s/savegame", base);
    (void)mkdir(dir, 0755);
    for (int n = 1; n <= 999; n++) {
        char probe[1200];
        snprintf(probe, sizeof(probe), "%s/demo_%03d.vmnd", dir, n);
        struct stat st;
        if (stat(probe, &st) != 0) {
            snprintf(out, out_sz, "savegame\\demo_%03d.vmnd", n);
            return;
        }
    }
    snprintf(out, out_sz, "savegame\\demo_999.vmnd");
}

bool vog_debug_is_bbox_active(void) {
    return (_vg_bboxent > 0 && _vg_bboxent < MAX_ENTITIES && g_entities[_vg_bboxent].used);
}

bool vog_debug_hitboxes_enabled(void) {
    return g_vog_cfg.debug && g_show_hitboxes;
}

void vog_debug_shutdown(void) {
    if (bb_alive(_vg_vcr) && _vg_vcr->state != 0) {
        _fvcr_stop();
        fprintf(stderr, "[Debug] Stopped active VCR stream on shutdown.\n");
    }
    g_cli_rec_started = false;
    g_rec_path[0] = '\0';
}

void vog_debug_tick(void) {
    /* Guard against stale _vg_bboxent after map change / _ffreegame() */
    if (_vg_bboxent != 0 && (_vg_bboxent < 0 || _vg_bboxent >= MAX_ENTITIES || !g_entities[_vg_bboxent].used)) {
        _vg_bboxent = 0;
    }

    if (!_vg_game || !_vg_game->world) {
        g_m_prev = g_h_prev = g_b_prev = g_minus_prev = g_eq_prev = g_zero_prev = g_r_prev = false;
        return;
    }

    /* CLI --record <path.vmnd>: auto-start original _fvcr_record() as soon as 3D level is live */
    if (g_vog_cfg.record_demo && g_vog_cfg.record_demo[0] && !g_cli_rec_started &&
        bb_alive(_vg_vcr) && _vg_vcr->state == 0 && _vg_game->current_level > 0) {
        g_cli_rec_started = true;
        if (_fvcr_record(__bbStrConst(g_vog_cfg.record_demo),
                         _vg_game->current_level, _vg_game->game_time_ms, 1) != 0) {
            snprintf(g_rec_path, sizeof(g_rec_path), "%s", g_vog_cfg.record_demo);
            fprintf(stderr, "[VCR] Recording demo -> %s (level %d, seed %d)\n",
                    g_rec_path, _vg_game->current_level, _vg_game->rng_seed);
        } else {
            fprintf(stderr, "[VCR] Failed to open demo for recording: %s\n", g_vog_cfg.record_demo);
        }
    }

    if (!g_vog_cfg.debug) return;

    /* Auto-enable built-in FPS / Tris / VidMem overlay once when --debug enters a stage */
    if (!g_auto_fps_done) {
        _vg_bscrinfo = 1;
        g_auto_fps_done = true;
    }

    /* Keep original BBox editor interactive while active */
    if (vog_debug_is_bbox_active()) {
        _fupdatebbox();
    }

    /* Ignore debug hotkeys while FreeCam owns keyboard focus */
    if (vog_freecam_is_active()) {
        g_m_prev = g_h_prev = g_b_prev = g_minus_prev = g_eq_prev = g_zero_prev = g_r_prev = false;
        return;
    }

    /* DIK codes: M=50, H=35, B=48, MINUS=12, EQUALS=13, 0=11, R=19 */
    bool m_key     = (_fkeydown(50) != 0);
    bool h_key     = (_fkeydown(35) != 0);
    bool b_key     = (_fkeydown(48) != 0);
    bool minus_key = (_fkeydown(12) != 0);
    bool eq_key    = (_fkeydown(13) != 0);
    bool zero_key  = (_fkeydown(11) != 0);
    bool r_key     = (_fkeydown(19) != 0);

    if (m_key && !g_m_prev) {
        _vg_bwire = (_vg_bwire == 0) ? 1 : 0;
        fprintf(stderr, "[Debug] Wireframe %s (M).\n", _vg_bwire ? "ON" : "OFF");
    }
    if (h_key && !g_h_prev) {
        g_show_hitboxes = !g_show_hitboxes;
        fprintf(stderr, "[Debug] 3D Triggers/Hitboxes %s (H).\n", g_show_hitboxes ? "ON" : "OFF");
    }
    if (b_key && !g_b_prev) {
        debug_toggle_bbox();
    }
    if (minus_key && !g_minus_prev && bb_alive(_vg_gameskeleton)) {
        if (g_speed_idx > 0) g_speed_idx--;
        _fsetgamespeed(k_debug_speeds[g_speed_idx]);
        fprintf(stderr, "[Debug] Game speed %.2fx (-).\n", k_debug_speeds[g_speed_idx]);
    }
    if (eq_key && !g_eq_prev && bb_alive(_vg_gameskeleton)) {
        if (g_speed_idx < 4) g_speed_idx++;
        _fsetgamespeed(k_debug_speeds[g_speed_idx]);
        fprintf(stderr, "[Debug] Game speed %.2fx (=).\n", k_debug_speeds[g_speed_idx]);
    }
    if (zero_key && !g_zero_prev && bb_alive(_vg_gameskeleton)) {
        g_speed_idx = 2;
        _fsetgamespeed(1.0f);
        fprintf(stderr, "[Debug] Game speed reset to 1.00x (0).\n");
    }
    if (r_key && !g_r_prev && bb_alive(_vg_vcr)) {
        if (_vg_vcr->state == 1) {
            _fvcr_stop();
            fprintf(stderr, "[Debug] VCR recording stopped -> %s (R).\n", g_rec_path);
            g_rec_path[0] = '\0';
        } else if (_vg_vcr->state == 0 && _vg_game->current_level > 0) {
            debug_next_demo_path(g_rec_path, sizeof(g_rec_path));
            if (_fvcr_record(__bbStrConst(g_rec_path),
                             _vg_game->current_level, _vg_game->game_time_ms, 1) != 0) {
                fprintf(stderr, "[Debug] VCR recording started -> %s (R).\n", g_rec_path);
            } else {
                fprintf(stderr, "[Debug] VCR recording failed for %s.\n", g_rec_path);
                g_rec_path[0] = '\0';
            }
        }
    }

    g_m_prev     = m_key;
    g_h_prev     = h_key;
    g_b_prev     = b_key;
    g_minus_prev = minus_key;
    g_eq_prev    = eq_key;
    g_zero_prev  = zero_key;
    g_r_prev     = r_key;
}

/* ==========================================================================
 * 3D Triggers, Exits & Collision Bounds Wireframe Overlay (H under --debug)
 * Called inside _frenderworld() while active camera Projection/ModelView are bound!
 * ========================================================================== */

static void draw_wire_box(float x0, float y0, float z0, float x1, float y1, float z1) {
    glBegin(GL_LINES);
    glVertex3f(x0, y0, z0); glVertex3f(x1, y0, z0);
    glVertex3f(x1, y0, z0); glVertex3f(x1, y0, z1);
    glVertex3f(x1, y0, z1); glVertex3f(x0, y0, z1);
    glVertex3f(x0, y0, z1); glVertex3f(x0, y0, z0);

    glVertex3f(x0, y1, z0); glVertex3f(x1, y1, z0);
    glVertex3f(x1, y1, z0); glVertex3f(x1, y1, z1);
    glVertex3f(x1, y1, z1); glVertex3f(x0, y1, z1);
    glVertex3f(x0, y1, z1); glVertex3f(x0, y1, z0);

    glVertex3f(x0, y0, z0); glVertex3f(x0, y1, z0);
    glVertex3f(x1, y0, z0); glVertex3f(x1, y1, z0);
    glVertex3f(x1, y0, z1); glVertex3f(x1, y1, z1);
    glVertex3f(x0, y0, z1); glVertex3f(x0, y1, z1);
    glEnd();
}

static void draw_wire_sphere(float cx, float cy, float cz, float r) {
    if (r < 0.05f) r = 0.05f;
    const int segs = 20;
    const float step = 6.283185307f / (float)segs;
    glBegin(GL_LINE_LOOP);
    for (int i = 0; i < segs; i++) glVertex3f(cx + cosf(i * step) * r, cy, cz + sinf(i * step) * r);
    glEnd();
    glBegin(GL_LINE_LOOP);
    for (int i = 0; i < segs; i++) glVertex3f(cx + cosf(i * step) * r, cy + sinf(i * step) * r, cz);
    glEnd();
    glBegin(GL_LINE_LOOP);
    for (int i = 0; i < segs; i++) glVertex3f(cx, cy + cosf(i * step) * r, cz + sinf(i * step) * r);
    glEnd();
}

void vog_debug_draw_3d(void) {
    if (!g_vog_cfg.debug || !g_show_hitboxes || !g_gl_caps.gl_active) return;
    if (!_vg_game || !_vg_game->world) return;

    glPushAttrib(GL_ALL_ATTRIB_BITS);
    glDisable(GL_LIGHTING);
    glDisable(GL_TEXTURE_2D);
    glDisable(GL_FOG);
    glDisable(GL_CULL_FACE);
    glEnable(GL_BLEND);
    glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
    glEnable(GL_DEPTH_TEST);
    glDepthMask(GL_FALSE);
    glPolygonMode(GL_FRONT_AND_BACK, GL_FILL);
    glLineWidth(1.5f);

    /* 1. World triggers, exits, items, fountains, portals, buttons */
    for (struct _tgentity *ge = _vg_game->world->entities; bb_alive(ge); ge = ge->next_entity) {
        if (!bb_alive(ge->user_data) || ge->entity <= 0 || ge->entity >= MAX_ENTITIES || !g_entities[ge->entity].used) continue;
        int cid = ge->user_data->class_id;
        float cr = 0.0f, cg = 0.0f, cb = 0.0f;
        switch (cid) {
        case 11: case 29:       cr = 0.15f; cg = 1.00f; cb = 0.30f; break; /* changelevel / endgame: green */
        case 14:                cr = 1.00f; cg = 0.18f; cb = 0.18f; break; /* trigger_hurt: red */
        case 4: case 5: case 9: cr = 0.20f; cg = 0.90f; cb = 1.00f; break; /* touch / mana / button: cyan */
        case 8: case 18:        cr = 1.00f; cg = 0.85f; cb = 0.15f; break; /* item / keyfit: yellow */
        case 27:                cr = 1.00f; cg = 0.25f; cb = 1.00f; break; /* portal: magenta */
        default: continue;
        }
        BBEntity *e = &g_entities[ge->entity];
        vog_ent_update_world_mat(ge->entity);
        glColor4f(cr, cg, cb, 0.85f);
        if (ge->mesh_type == 6) {
            /* GLW BBox trigger: local unit box scaled by entity world matrix */
            glPushMatrix();
            glMultMatrixf(e->world_mat);
            draw_wire_box(-0.5f, -0.5f, -0.5f, 0.5f, 0.5f, 0.5f);
            glPopMatrix();
        } else if (ge->mesh_type == 7) {
            /* GLW BSphere trigger: radius from world scale X */
            float r = sqrtf(e->world_mat[0]*e->world_mat[0] + e->world_mat[1]*e->world_mat[1] + e->world_mat[2]*e->world_mat[2]);
            draw_wire_sphere(e->world_mat[12], e->world_mat[13], e->world_mat[14], r > 0.1f ? r : 1.0f);
        } else if (e->aabb_valid) {
            glPushMatrix();
            glMultMatrixf(e->world_mat);
            draw_wire_box(e->aabb_min[0], e->aabb_min[1], e->aabb_min[2],
                          e->aabb_max[0], e->aabb_max[1], e->aabb_max[2]);
            glPopMatrix();
        } else {
            draw_wire_sphere(e->world_mat[12], e->world_mat[13], e->world_mat[14], 0.8f);
        }
    }

    /* 2. Avatars (heroes = white, enemies/bosses = orange) */
    for (struct _tavatar *av = _vg_game->avatar_list; bb_alive(av); av = av->next_avatar) {
        if (av->is_dead != 0 || av->entity <= 0 || av->entity >= MAX_ENTITIES || !g_entities[av->entity].used) continue;
        BBEntity *e = &g_entities[av->entity];
        vog_ent_update_world_mat(av->entity);
        bool is_hero = (av->avatar_class >= 1 && av->avatar_class <= 3);
        if (is_hero) glColor4f(0.95f, 0.98f, 1.00f, 0.90f);
        else         glColor4f(1.00f, 0.55f, 0.10f, 0.90f);
        if (e->has_col_box) {
            glPushMatrix();
            glMultMatrixf(e->world_mat);
            draw_wire_box(e->col_bx, e->col_by, e->col_bz,
                          e->col_bx + e->col_bw, e->col_by + e->col_bh, e->col_bz + e->col_bd);
            glPopMatrix();
        } else {
            float r = (e->col_rx > 0.05f) ? e->col_rx : ((av->radius > 0.05f) ? av->radius : 0.45f);
            draw_wire_sphere(e->world_mat[12], e->world_mat[13], e->world_mat[14], r);
        }
    }

    glLineWidth(1.0f);
    glPopAttrib();
}

void vog_debug_draw_hud(void) {
    bool vcr_rec  = (bb_alive(_vg_vcr) && _vg_vcr->state == 1);
    bool vcr_play = (bb_alive(_vg_vcr) && _vg_vcr->state == 2);
    if (!g_vog_cfg.debug && !vcr_rec && !vcr_play) return;
    if (!_vg_game || !_vg_game->world) return;

    int y = g_vog_cfg.cheats ? 94 : 6;
    char utf8[256], lat[256];
    float spd = bb_alive(_vg_gameskeleton) ? _vg_gameskeleton->game_speed : 1.0f;

    if (g_vog_cfg.debug) {
        if (g_vog_cfg.tips_en) {
            snprintf(utf8, sizeof(utf8),
                     "DEBUG [F11:FPS:%s M:Wire:%s H:Boxes:%s B:BBox:%s -/=:Spd:%.2fx R:VCR:%s]",
                     _vg_bscrinfo ? "ON" : "OFF",
                     _vg_bwire ? "ON" : "OFF",
                     g_show_hitboxes ? "ON" : "OFF",
                     vog_debug_is_bbox_active() ? "ON" : "OFF",
                     spd,
                     vcr_rec ? "REC" : (vcr_play ? "PLAY" : "OFF"));
        } else {
            snprintf(utf8, sizeof(utf8),
                     "DEBUG [F11:FPS:%s M:Malha:%s H:Caixas:%s B:BBox:%s -/=:Vel:%.2fx R:VCR:%s]",
                     _vg_bscrinfo ? "ON" : "OFF",
                     _vg_bwire ? "ON" : "OFF",
                     g_show_hitboxes ? "ON" : "OFF",
                     vog_debug_is_bbox_active() ? "ON" : "OFF",
                     spd,
                     vcr_rec ? "GRAV" : (vcr_play ? "PLAY" : "OFF"));
        }
    } else if (vcr_rec) {
        snprintf(utf8, sizeof(utf8), "%s",
                 g_vog_cfg.tips_en ? "VCR [REC]" : "VCR [GRAVANDO]");
    } else {
        snprintf(utf8, sizeof(utf8), "%s",
                 g_vog_cfg.tips_en ? "VCR [PLAYBACK]" : "VCR [REPRODUZINDO]");
    }
    vog_utf8_to_latin1(utf8, lat, sizeof(lat));
    _fcolor(0, 0, 0);
    _ftext(9, y + 1, __bbStrConst(lat), 0, 0);
    _fcolor(vcr_rec ? 255 : 110, vcr_rec ? 90 : 240, vcr_rec ? 90 : 255);
    _ftext(8, y, __bbStrConst(lat), 0, 0);

    if (g_vog_cfg.debug && vog_debug_is_bbox_active()) {
        const char *bh = g_vog_cfg.tips_en
            ? "BBOX EDITOR [J/L: X | I/K: Y | U/O: Z | RShift+Keys: Size | 9: Log | B: Close]"
            : "EDITOR BBOX [J/L: X | I/K: Y | U/O: Z | ShiftDir+Teclas: Tamanho | 9: Log | B: Fechar]";
        vog_utf8_to_latin1(bh, lat, sizeof(lat));
        _fcolor(0, 0, 0);
        _ftext(9, 139, __bbStrConst(lat), 0, 0);
        _fcolor(255, 210, 120);
        _ftext(8, 138, __bbStrConst(lat), 0, 0);
    }
}
