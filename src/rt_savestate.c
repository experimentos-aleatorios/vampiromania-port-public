/* Emulator-Style Save / Load State Runtime (F1: Save, F2: Load, F10: Cycle Slot 1..5).
 *
 * Captures and restores complete mid-stage game state (all 3 heroes, gear/items,
 * platform parenting, camera, world environment/ambient/fog, every world gentity's
 * animation/door/lever/keyfit/fountain/glass/portal state, and all enemy/boss NPCs)
 * to binary `.vss` files under `<game_dir>/savegame/state_slot<N>.vss` with CRC32
 * integrity verification and atomic rename. Supports both instant in-place reload
 * on the current stage and seamless cross-stage / cross-restart loading.
 */
#include "vog_scene_int.h"

#include <errno.h>
#include <math.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

extern const char *vog_str_cstr(const BBStr *s);
extern void vog_entity_world_pos(int32_t ent, float *ox, float *oy, float *oz);

#define VSS_MAGIC   "VOGS"
#define VSS_VERSION 1u
#define VSS_SLOTS   5

static const char *const k_level_maps[11] = {
    NULL,
    "gfx\\levels\\city\\city.glw",
    "gfx\\levels\\forest\\forest.glw",
    "gfx\\levels\\forest\\river.glw",
    "gfx\\levels\\mine\\mine.glw",
    "gfx\\levels\\snow\\snow.glw",
    "gfx\\levels\\cemetery\\cemetery.glw",
    "gfx\\levels\\underground\\underground.glw",
    "gfx\\levels\\bridges\\bridges.glw",
    "gfx\\levels\\bighall\\bighall.glw",
    "gfx\\levels\\endgame\\endgame.glw",
};

typedef struct VssHeader {
    char     magic[4];
    uint32_t version;
    uint32_t crc32;
    uint32_t payload_bytes;

    int32_t  level;
    int32_t  spawn_level;
    int32_t  game_time_ms;
    int32_t  rng_seed;
    int32_t  level_started;
    int32_t  fullhud_locked;

    float    env_amb_r, env_amb_g, env_amb_b;
    int32_t  env_fog_mode;
    float    env_fog_r, env_fog_g, env_fog_b, env_fog_near, env_fog_far;

    float    cam_dist, cam_height;
    float    sel_cx, sel_cy, sel_cz;
    int32_t  num_sel_avatars;
    int32_t  walk_mode;
    int32_t  ctrl_always_run;
    int32_t  ctrl_walk_mode;
    int32_t  cur_avatar_idx;
    float    ctrl_cam_yaw, ctrl_cam_pitch;

    float    cam_pos[3], cam_rot[3];
    float    camtgt_pos[3], camtgt_rot[3];

    uint32_t num_heroes;
    uint32_t num_gentities;
    uint32_t num_npcs;
} VssHeader;

typedef struct VssHero {
    int32_t avatar_class;
    float   pos[3];
    float   rot[3];
    float   vel[3];
    float   prev[3];
    float   health;
    float   mana;
    float   fatigue;
    float   shield_scale;
    float   cam_pitch;
    float   cam_yaw;
    float   alpha;
    int32_t is_dead;
    int32_t on_ground;
    int32_t is_parented;
    int32_t parent_gent_idx;
    int32_t items[4];
    int32_t item_count;
    int32_t has_shield;
    int32_t has_crossbow;
    int32_t spawn_level;
    int32_t invulnerable;
    int32_t state;
    int32_t selected;
    int32_t hidden;
} VssHero;

typedef struct VssGEntity {
    char    name[48];
    int32_t class_id;
    float   anim_time;
    float   anim_speed;
    float   alpha;
    float   color_r, color_g, color_b;
    int32_t anim_playing;
    int32_t anim_forward;
    int32_t anim_mode;
    int32_t visible;
    int32_t fx;
    int32_t hidden;
    int32_t has_keyframes;
    float   pos[3];
    float   rot[3];

    int32_t has_usr;
    int32_t killed;
    int32_t usable;
    float   health;

    int32_t i0, i1, i2, i3;
    float   f0, f1, f2, f3;
} VssGEntity;

typedef struct VssNpc {
    int32_t avatar_class;
    float   pos[3];
    float   rot[3];
    float   vel[3];
    float   health;
    float   fade_timer;
    float   alpha;
    int32_t is_dead;
    int32_t on_ground;
    int32_t state;
    int32_t ai_counter;
    int32_t invulnerable;
    int32_t hidden;
    int32_t ai_gent_idx;
    int32_t box_gent_idx;
    int32_t portal_gent_idx;
} VssNpc;

static int   g_cur_slot = 1;
static bool  g_f1_prev = false;
static bool  g_f2_prev = false;
static bool  g_f10_prev = false;

static char    g_toast_msg[128] = "";
static float   g_toast_timer = 0.0f;
static uint8_t g_toast_r = 120, g_toast_g = 255, g_toast_b = 140;

static inline bool bb_is_alive(void *obj) {
    return __bbObjCompare((BBObj *)obj, NULL) != 0;
}

static uint32_t vss_crc32(const uint8_t *data, size_t len) {
    uint32_t crc = 0xFFFFFFFFu;
    for (size_t i = 0; i < len; i++) {
        crc ^= data[i];
        for (int b = 0; b < 8; b++) {
            crc = (crc >> 1) ^ (0xEDB88320u & (uint32_t)(-(int32_t)(crc & 1u)));
        }
    }
    return ~crc;
}

static inline const char *ss_tr(const char *pt, const char *en) {
    return g_vog_cfg.tips_en ? en : pt;
}

static void set_toast(uint8_t r, uint8_t g, uint8_t b, const char *fmt, ...) {
    char utf8[256];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(utf8, sizeof(utf8), fmt, ap);
    va_end(ap);
    vog_utf8_to_latin1(utf8, g_toast_msg, sizeof(g_toast_msg));
    g_toast_r = r; g_toast_g = g; g_toast_b = b;
    g_toast_timer = 2.6f;
    fprintf(stderr, "[SaveState] %s\n", utf8);
}

static void vss_slot_path(int slot, char *out, size_t out_sz) {
    const char *base = (g_vog_cfg.game_dir && g_vog_cfg.game_dir[0]) ? g_vog_cfg.game_dir : ".";
    char dir[1024];
    snprintf(dir, sizeof(dir), "%s/savegame", base);
    (void)mkdir(dir, 0755);
    snprintf(out, out_sz, "%s/state_slot%d.vss", dir, slot);
}

static int find_gent_index(struct _tglworld *w, struct _tgentity *target) {
    if (!w || !bb_is_alive(target)) return -1;
    int idx = 0;
    for (struct _tgentity *ge = w->entities; bb_is_alive(ge); ge = ge->next_entity, idx++) {
        if (ge == target) return idx;
    }
    return -1;
}

static struct _tgentity *gent_by_index(struct _tglworld *w, int target_idx) {
    if (!w || target_idx < 0) return NULL;
    int idx = 0;
    for (struct _tgentity *ge = w->entities; bb_is_alive(ge); ge = ge->next_entity, idx++) {
        if (idx == target_idx) return ge;
    }
    return NULL;
}

static int find_gent_index_by_ent(struct _tglworld *w, int32_t ent_h) {
    if (!w || ent_h <= 0) return -1;
    int idx = 0;
    for (struct _tgentity *ge = w->entities; bb_is_alive(ge); ge = ge->next_entity, idx++) {
        if (ge->entity == ent_h) return idx;
    }
    return -1;
}

static bool can_use_savestate(void) {
    if (!_vg_game || !bb_is_alive(_vg_game->world) || !bb_is_alive(_vg_game->local_player)) return false;
    if (_vg_game->current_level < 1 || _vg_game->current_level > 10) return false;
    if (_vg_game->level_fade_out != 0.0f || _vg_game->queued_level != 0) return false;
    if (_vg_game->local_player->avatar_count <= 0) return false;
    return true;
}

/* ==========================================================================
 * Save State
 * ========================================================================== */

bool vog_savestate_save(int slot) {
    if (!can_use_savestate()) {
        set_toast(255, 130, 100, "%s", ss_tr("Salvar Estado indisponível aqui", "Save State unavailable here"));
        return false;
    }

    struct _tglworld *w = _vg_game->world;
    struct _tplayer *plr = _vg_game->local_player;

    /* Count gentities and non-player NPC avatars */
    uint32_t num_heroes = (uint32_t)((plr->avatar_count > 4) ? 4 : plr->avatar_count);
    uint32_t num_gents = 0;
    for (struct _tgentity *ge = w->entities; bb_is_alive(ge); ge = ge->next_entity) num_gents++;

    uint32_t num_npcs = 0;
    for (struct _tavatar *av = _vg_game->avatar_list; bb_is_alive(av); av = av->next_avatar) {
        if (!bb_is_alive(av->owner) && av->delete_queued == 0 && av->entity > 0) num_npcs++;
    }

    size_t payload_sz = num_heroes * sizeof(VssHero)
                      + num_gents  * sizeof(VssGEntity)
                      + num_npcs   * sizeof(VssNpc);
    uint8_t *payload = (uint8_t *)calloc(1, payload_sz > 0 ? payload_sz : 1);
    if (!payload) return false;

    VssHero    *heroes = (VssHero *)payload;
    VssGEntity *gents  = (VssGEntity *)(payload + num_heroes * sizeof(VssHero));
    VssNpc     *npcs   = (VssNpc *)(payload + num_heroes * sizeof(VssHero) + num_gents * sizeof(VssGEntity));

    /* 1. Serialize player heroes */
    for (uint32_t i = 0; i < num_heroes; i++) {
        struct _tavatar *av = plr->avatars[i];
        VssHero *h = &heroes[i];
        if (!bb_is_alive(av) || av->entity <= 0) continue;
        h->avatar_class = av->avatar_class;
        vog_entity_world_pos(av->entity, &h->pos[0], &h->pos[1], &h->pos[2]);
        h->rot[0] = _fentitypitch(av->entity, 1);
        h->rot[1] = _fentityyaw(av->entity, 1);
        h->rot[2] = _fentityroll(av->entity, 1);
        h->vel[0] = av->vel_x;  h->vel[1] = av->vel_y;  h->vel[2] = av->vel_z;
        h->prev[0] = av->prev_x; h->prev[1] = av->prev_y; h->prev[2] = av->prev_z;
        h->health = av->health;
        h->mana = av->mana;
        h->fatigue = av->fatigue;
        h->shield_scale = av->shield_scale;
        h->cam_pitch = av->cam_pitch;
        h->cam_yaw = av->cam_yaw;
        h->is_dead = av->is_dead;
        h->on_ground = av->on_ground;
        h->is_parented = av->is_parented;
        h->parent_gent_idx = -1;
        if (av->is_parented != 0 && av->entity < MAX_ENTITIES && g_entities[av->entity].used) {
            h->parent_gent_idx = find_gent_index_by_ent(w, g_entities[av->entity].parent);
        }
        for (int s = 0; s < 4; s++) h->items[s] = av->items[s];
        h->item_count = av->item_count;
        h->has_shield = av->has_shield;
        h->has_crossbow = av->has_crossbow;
        h->spawn_level = av->spawn_level;
        h->invulnerable = av->invulnerable;
        h->state = av->state;
        h->selected = av->selected;
        if (av->entity < MAX_ENTITIES && g_entities[av->entity].used) {
            h->hidden = g_entities[av->entity].visible ? 0 : 1;
            h->alpha  = g_entities[av->entity].alpha;
        } else {
            h->hidden = 0;
            h->alpha = 1.0f;
        }
    }

    /* 2. Serialize all world gentities */
    uint32_t gi = 0;
    for (struct _tgentity *ge = w->entities; bb_is_alive(ge) && gi < num_gents; ge = ge->next_entity, gi++) {
        VssGEntity *g = &gents[gi];
        snprintf(g->name, sizeof(g->name), "%s", vog_str_cstr(ge->name));
        g->anim_time     = ge->anim_time;
        g->anim_speed    = ge->anim_speed;
        g->alpha         = ge->alpha;
        g->color_r       = ge->color_r;
        g->color_g       = ge->color_g;
        g->color_b       = ge->color_b;
        g->anim_playing  = ge->anim_playing;
        g->anim_forward  = ge->anim_forward;
        g->anim_mode     = ge->anim_mode;
        g->visible       = ge->visible;
        g->fx            = ge->fx;
        g->has_keyframes = bb_is_alive(ge->keyframes) ? 1 : 0;
        if (ge->entity > 0 && ge->entity < MAX_ENTITIES && g_entities[ge->entity].used) {
            g->hidden = g_entities[ge->entity].visible ? 0 : 1;
            vog_entity_world_pos(ge->entity, &g->pos[0], &g->pos[1], &g->pos[2]);
            g->rot[0] = _fentitypitch(ge->entity, 1);
            g->rot[1] = _fentityyaw(ge->entity, 1);
            g->rot[2] = _fentityroll(ge->entity, 1);
        }
        if (bb_is_alive(ge->user_data)) {
            struct _tgentusr *u = ge->user_data;
            g->has_usr  = 1;
            g->class_id = u->class_id;
            g->killed   = u->killed;
            g->usable   = u->usable;
            g->health   = u->health;
            switch (u->class_id) {
            case 4:
                if (bb_is_alive(u->trigger_touch)) {
                    g->f0 = u->trigger_touch->wait_timer;
                    g->i0 = u->trigger_touch->touched;
                    g->i1 = u->trigger_touch->remaining_count;
                }
                break;
            case 5:
                if (bb_is_alive(u->mana_fountain)) {
                    g->f0 = u->mana_fountain->amount;
                    g->f1 = u->mana_fountain->recharge_delay;
                    g->f2 = u->mana_fountain->beam_fade_timer;
                    g->i0 = u->mana_fountain->active;
                }
                break;
            case 6:
                if (bb_is_alive(u->func_animate)) {
                    g->f0 = u->func_animate->anim_time;
                }
                break;
            case 8:
                if (bb_is_alive(u->func_item)) {
                    g->i0 = u->func_item->picked_up;
                }
                break;
            case 11:
                if (bb_is_alive(u->func_changelevel)) {
                    g->i0 = u->func_changelevel->remain_msg_count;
                }
                break;
            case 14:
                if (bb_is_alive(u->trigger_hurt)) {
                    g->f0 = u->trigger_hurt->wait_timer;
                }
                break;
            case 17:
                if (bb_is_alive(u->func_looserocks)) {
                    g->f0 = u->func_looserocks->spawn_accum;
                }
                break;
            case 18:
                if (bb_is_alive(u->func_keyfit)) {
                    g->i0 = u->func_keyfit->locked;
                    g->i1 = u->func_keyfit->touched;
                }
                break;
            case 21:
                if (bb_is_alive(u->trigger_count)) {
                    g->i0 = u->trigger_count->remaining_count;
                    g->i1 = u->trigger_count->triggered;
                }
                break;
            case 25:
                if (bb_is_alive(u->func_env)) {
                    g->i0 = u->func_env->active;
                }
                break;
            case 27:
                if (bb_is_alive(u->func_portal)) {
                    g->i0 = u->func_portal->destroyed;
                    g->f0 = u->func_portal->prev_health;
                    g->f1 = u->func_portal->spawn_timer;
                    g->f2 = u->func_portal->hurt_timer;
                }
                break;
            case 29:
                if (bb_is_alive(u->func_endgame)) {
                    g->i0 = u->func_endgame->state;
                }
                break;
            default:
                break;
            }
        }
    }

    /* 3. Serialize non-player NPC / monster / boss avatars */
    uint32_t ni = 0;
    for (struct _tavatar *av = _vg_game->avatar_list; bb_is_alive(av) && ni < num_npcs; av = av->next_avatar) {
        if (bb_is_alive(av->owner) || av->delete_queued != 0 || av->entity <= 0) continue;
        VssNpc *n = &npcs[ni++];
        n->avatar_class = av->avatar_class;
        vog_entity_world_pos(av->entity, &n->pos[0], &n->pos[1], &n->pos[2]);
        n->rot[0] = _fentitypitch(av->entity, 1);
        n->rot[1] = _fentityyaw(av->entity, 1);
        n->rot[2] = _fentityroll(av->entity, 1);
        n->vel[0] = av->vel_x; n->vel[1] = av->vel_y; n->vel[2] = av->vel_z;
        n->health = av->health;
        n->fade_timer = av->fade_timer;
        n->is_dead = av->is_dead;
        n->on_ground = av->on_ground;
        n->state = av->state;
        n->ai_counter = av->ai_counter;
        n->invulnerable = av->invulnerable;
        if (av->entity < MAX_ENTITIES && g_entities[av->entity].used) {
            n->hidden = g_entities[av->entity].visible ? 0 : 1;
            n->alpha  = g_entities[av->entity].alpha;
        } else {
            n->hidden = 0;
            n->alpha  = 1.0f;
        }
        n->ai_gent_idx  = find_gent_index(w, av->ai_gentity);
        n->box_gent_idx = find_gent_index(w, av->box_gentity);
        n->portal_gent_idx = -1;
        int32_t av_handle = __bbObjToHandle((BBObj *)av);
        int pidx = 0;
        for (struct _tgentity *ge = w->entities; bb_is_alive(ge); ge = ge->next_entity, pidx++) {
            if (bb_is_alive(ge->user_data) && ge->user_data->class_id == 27 &&
                bb_is_alive(ge->user_data->func_portal)) {
                struct _ttfunc_portal *fp = ge->user_data->func_portal;
                for (int k = 0; k < 4; k++) {
                    if (fp->spawned_handles[k] == av_handle && av_handle != 0) {
                        n->portal_gent_idx = pidx;
                        break;
                    }
                }
                if (n->portal_gent_idx >= 0) break;
            }
        }
    }

    /* 4. Fill header */
    VssHeader hdr;
    memset(&hdr, 0, sizeof(hdr));
    memcpy(hdr.magic, VSS_MAGIC, 4);
    hdr.version       = VSS_VERSION;
    hdr.payload_bytes = (uint32_t)payload_sz;
    hdr.crc32         = vss_crc32(payload, payload_sz);

    hdr.level          = _vg_game->current_level;
    hdr.spawn_level    = _vg_game->spawn_level;
    hdr.game_time_ms   = _vg_game->game_time_ms;
    hdr.rng_seed       = _vg_game->rng_seed;
    hdr.level_started  = _vg_game->level_started;
    hdr.fullhud_locked = _vg_game->fullhud_locked;

    if (bb_is_alive(w->env)) {
        hdr.env_amb_r    = w->env->ambient_r;
        hdr.env_amb_g    = w->env->ambient_g;
        hdr.env_amb_b    = w->env->ambient_b;
        hdr.env_fog_mode = w->env->fog_mode;
        hdr.env_fog_r    = w->env->fog_r;
        hdr.env_fog_g    = w->env->fog_g;
        hdr.env_fog_b    = w->env->fog_b;
        hdr.env_fog_near = w->env->fog_near;
        hdr.env_fog_far  = w->env->fog_far;
    }
    hdr.cam_dist        = _vg_fcamdist;
    hdr.cam_height      = _vg_fcamheight;
    hdr.sel_cx          = _vg_selcenterx;
    hdr.sel_cy          = _vg_selcentery;
    hdr.sel_cz          = _vg_selcenterz;
    hdr.num_sel_avatars = _vg_numselavatars;
    hdr.walk_mode       = _vg_walkmode;
    if (bb_is_alive(_vg_controls)) {
        hdr.ctrl_always_run = _vg_controls->always_run;
        hdr.ctrl_walk_mode  = _vg_controls->walk_mode;
        hdr.ctrl_cam_yaw    = _vg_controls->cam_yaw;
        hdr.ctrl_cam_pitch  = _vg_controls->cam_pitch;
    }
    hdr.cur_avatar_idx = 0;
    for (uint32_t i = 0; i < num_heroes; i++) {
        if (plr->avatars[i] == _vg_curavatar) { hdr.cur_avatar_idx = (int32_t)i; break; }
    }
    if (w->camera > 0) {
        vog_entity_world_pos(w->camera, &hdr.cam_pos[0], &hdr.cam_pos[1], &hdr.cam_pos[2]);
        hdr.cam_rot[0] = _fentitypitch(w->camera, 1);
        hdr.cam_rot[1] = _fentityyaw(w->camera, 1);
        hdr.cam_rot[2] = _fentityroll(w->camera, 1);
    }
    if (_vg_camtarget > 0) {
        vog_entity_world_pos(_vg_camtarget, &hdr.camtgt_pos[0], &hdr.camtgt_pos[1], &hdr.camtgt_pos[2]);
        hdr.camtgt_rot[0] = _fentitypitch(_vg_camtarget, 1);
        hdr.camtgt_rot[1] = _fentityyaw(_vg_camtarget, 1);
        hdr.camtgt_rot[2] = _fentityroll(_vg_camtarget, 1);
    }
    hdr.num_heroes    = num_heroes;
    hdr.num_gentities = num_gents;
    hdr.num_npcs      = ni;

    /* 5. Write atomically to disk */
    char path[1100], tmp_path[1120];
    vss_slot_path(slot, path, sizeof(path));
    snprintf(tmp_path, sizeof(tmp_path), "%s.tmp", path);

    FILE *fp = fopen(tmp_path, "wb");
    if (!fp) {
        free(payload);
        set_toast(255, 110, 90, ss_tr("Erro ao salvar: não foi possível gravar o Slot %d",
                                      "Save State failed: cannot write Slot %d"), slot);
        return false;
    }
    bool ok = (fwrite(&hdr, sizeof(hdr), 1, fp) == 1) &&
              (payload_sz == 0 || fwrite(payload, 1, payload_sz, fp) == payload_sz);
    if (fclose(fp) != 0) ok = false;
    free(payload);

    if (!ok || rename(tmp_path, path) != 0) {
        remove(tmp_path);
        set_toast(255, 110, 90, ss_tr("Erro de gravação no Slot %d",
                                      "Save State failed: write error on Slot %d"), slot);
        return false;
    }

    set_toast(120, 255, 140, ss_tr("ESTADO SALVO - Slot %d (Fase %d)",
                                   "STATE SAVED - Slot %d (Stage %d)"), slot, hdr.level);
    return true;
}

/* ==========================================================================
 * Load State
 * ========================================================================== */

bool vog_savestate_load(int slot) {
    if (!_vg_game || !bb_is_alive(_vg_game->local_player)) {
        set_toast(255, 130, 100, "%s", ss_tr("Carregar Estado indisponível aqui", "Load State unavailable here"));
        return false;
    }

    char path[1100];
    vss_slot_path(slot, path, sizeof(path));
    FILE *fp = fopen(path, "rb");
    if (!fp) {
        set_toast(255, 200, 90, ss_tr("Slot %d vazio (aperte F1 para Salvar Estado)",
                                      "Slot %d is empty (press F1 to Save State)"), slot);
        return false;
    }

    VssHeader hdr;
    if (fread(&hdr, sizeof(hdr), 1, fp) != 1) {
        fclose(fp);
        set_toast(255, 110, 90, ss_tr("Erro ao carregar: cabeçalho ilegível no Slot %d",
                                      "Load State failed: unreadable header in Slot %d"), slot);
        return false;
    }
    if (memcmp(hdr.magic, VSS_MAGIC, 4) != 0 || hdr.version != VSS_VERSION ||
        hdr.level < 1 || hdr.level > 10 || hdr.num_heroes > 4 ||
        hdr.num_gentities > 4096 || hdr.num_npcs > 512) {
        fclose(fp);
        set_toast(255, 110, 90, ss_tr("Erro ao carregar: Slot %d inválido ou incompatível",
                                      "Load State failed: invalid/incompatible Slot %d"), slot);
        return false;
    }

    size_t expected_sz = (size_t)hdr.num_heroes    * sizeof(VssHero)
                       + (size_t)hdr.num_gentities * sizeof(VssGEntity)
                       + (size_t)hdr.num_npcs      * sizeof(VssNpc);
    if (expected_sz != (size_t)hdr.payload_bytes) {
        fclose(fp);
        set_toast(255, 110, 90, ss_tr("Erro ao carregar: dados corrompidos no Slot %d",
                                      "Load State failed: corrupted payload size in Slot %d"), slot);
        return false;
    }

    uint8_t *payload = (uint8_t *)malloc(expected_sz > 0 ? expected_sz : 1);
    if (!payload) { fclose(fp); return false; }
    bool read_ok = (expected_sz == 0 || fread(payload, 1, expected_sz, fp) == expected_sz);
    fclose(fp);
    if (!read_ok || vss_crc32(payload, expected_sz) != hdr.crc32) {
        free(payload);
        set_toast(255, 110, 90, ss_tr("Erro ao carregar: checksum inválido no Slot %d",
                                      "Load State failed: checksum mismatch in Slot %d"), slot);
        return false;
    }

    const VssHero    *heroes = (const VssHero *)payload;
    const VssGEntity *gents  = (const VssGEntity *)(payload + hdr.num_heroes * sizeof(VssHero));
    const VssNpc     *npcs   = (const VssNpc *)(payload + hdr.num_heroes * sizeof(VssHero) + hdr.num_gentities * sizeof(VssGEntity));

    /* Decide whether we can restore instantaneously in-place or need a clean map reload:
     * reload map if different stage, world not loaded, or hero weapon visual regressed (1 -> 0). */
    bool need_map_reload = (!bb_is_alive(_vg_game->world) || _vg_game->current_level != hdr.level);
    if (!need_map_reload) {
        struct _tplayer *plr = _vg_game->local_player;
        uint32_t cur_gents = 0;
        for (struct _tgentity *ge = _vg_game->world->entities; bb_is_alive(ge); ge = ge->next_entity) cur_gents++;
        if (cur_gents != hdr.num_gentities || (uint32_t)plr->avatar_count != hdr.num_heroes) {
            need_map_reload = true;
        } else {
            for (uint32_t i = 0; i < hdr.num_heroes; i++) {
                struct _tavatar *av = plr->avatars[i];
                if (!bb_is_alive(av)) { need_map_reload = true; break; }
                if (av->has_crossbow != 0 && heroes[i].has_crossbow == 0) need_map_reload = true;
                if (av->has_shield   != 0 && heroes[i].has_shield   == 0) need_map_reload = true;
            }
        }
    }

    if (need_map_reload) {
        const char *mpath = k_level_maps[hdr.level];
        if (!mpath) { free(payload); return false; }
        _fgamechangemap(__bbStrConst(mpath), hdr.level);
        _vg_game->current_level = hdr.level;
    }

    struct _tglworld *w = _vg_game->world;
    struct _tplayer *plr = _vg_game->local_player;
    if (!bb_is_alive(w) || !bb_is_alive(plr)) {
        free(payload);
        set_toast(255, 110, 90, ss_tr("Erro ao carregar: falha ao recarregar a Fase %d",
                                      "Load State failed: map reload failed for Stage %d"), hdr.level);
        return false;
    }

    /* 1. Clear transient projectiles, untween queue, and screen messages so nothing stale survives */
    _fclearuntweened();
    (void)_fclearscrmessages();
    _fclearhomingbats();
    _fclearfireballs();
    _fclearfallingrocks();
    _fclearfirebolts();
    _fclearmanabolts();
    _fclearspitslimes();

    /* 2. Restore game globals & environment */
    _vg_game->current_level  = hdr.level;
    _vg_game->spawn_level    = hdr.spawn_level;
    _vg_game->game_time_ms   = hdr.game_time_ms;
    _vg_game->rng_seed       = hdr.rng_seed;
    _vg_game->level_started  = hdr.level_started;
    _vg_game->level_fade_in  = 0.0f;
    _vg_game->level_fade_out = 0.0f;
    _vg_game->queued_level   = 0;
    _vg_game->fullhud_locked = hdr.fullhud_locked;
    if (_vg_game->fullhud_sprite > 0 && _vg_game->fullhud_sprite < MAX_ENTITIES &&
        g_entities[_vg_game->fullhud_sprite].used) {
        _fentityalpha(_vg_game->fullhud_sprite, 0.0f);
    }

    if (bb_is_alive(w->env)) {
        w->env->ambient_r = hdr.env_amb_r;
        w->env->ambient_g = hdr.env_amb_g;
        w->env->ambient_b = hdr.env_amb_b;
        w->env->fog_mode  = hdr.env_fog_mode;
        w->env->fog_r     = hdr.env_fog_r;
        w->env->fog_g     = hdr.env_fog_g;
        w->env->fog_b     = hdr.env_fog_b;
        w->env->fog_near  = hdr.env_fog_near;
        w->env->fog_far   = hdr.env_fog_far;
        _fambientlight(w->env->ambient_r, w->env->ambient_g, w->env->ambient_b);
        if (w->camera > 0) {
            _fcamerafogmode(w->camera, w->env->fog_mode);
            _fcamerafogcolor(w->camera, w->env->fog_r, w->env->fog_g, w->env->fog_b);
            _fcamerafogrange(w->camera, w->env->fog_near, w->env->fog_far);
        }
    }

    /* 3. Restore all world gentities BEFORE heroes (so moving platforms/carts are at exact saved poses!) */
    uint32_t gi = 0;
    for (struct _tgentity *ge = w->entities; bb_is_alive(ge) && gi < hdr.num_gentities; ge = ge->next_entity, gi++) {
        const VssGEntity *g = &gents[gi];
        ge->anim_time    = g->anim_time;
        ge->anim_speed   = g->anim_speed;
        ge->anim_playing = g->anim_playing;
        ge->anim_forward = g->anim_forward;
        ge->anim_mode    = g->anim_mode;
        ge->alpha        = g->alpha;
        ge->color_r      = g->color_r;
        ge->color_g      = g->color_g;
        ge->color_b      = g->color_b;
        ge->visible      = g->visible;
        ge->fx           = g->fx;

        if (ge->entity > 0) {
            if (g->has_keyframes && bb_is_alive(ge->keyframes)) {
                (void)_fgentitysettime(ge, g->anim_time);
            }
            if (g->hidden) _fhideentity(ge->entity);
            else           _fshowentity(ge->entity);
            /* Never overwrite ge->entity alpha/color/fx on sprite proxies (mesh_type==2,
             * where ge->entity is an invisible 0.0-alpha collision/picking proxy mesh
             * parenting the real sprite), lights (4), pivots/bboxes/bspheres (5..7),
             * or func_portal (class_id==27, whose collision cube stays 0.0-alpha).
             * Map-load alpha on world geometry is never permanently mutated at runtime,
             * and only standard meshes (0/1/3) can carry hover highlight color/fx. */
            bool is_portal = (g->has_usr && bb_is_alive(ge->user_data) && ge->user_data->class_id == 27);
            if (!is_portal && (ge->mesh_type == 0 || ge->mesh_type == 1 || ge->mesh_type == 3)) {
                _fentitycolor(ge->entity, g->color_r, g->color_g, g->color_b);
                _fentityfx(ge->entity, g->fx);
            }
        }

        if (g->has_usr && bb_is_alive(ge->user_data)) {
            struct _tgentusr *u = ge->user_data;
            u->killed = g->killed;
            u->usable = g->usable;
            u->health = g->health;
            switch (u->class_id) {
            case 4:
                if (bb_is_alive(u->trigger_touch)) {
                    u->trigger_touch->wait_timer      = g->f0;
                    u->trigger_touch->touched         = g->i0;
                    u->trigger_touch->remaining_count = g->i1;
                }
                break;
            case 5:
                if (bb_is_alive(u->mana_fountain)) {
                    struct _ttmana_fountain *mf = u->mana_fountain;
                    mf->amount          = g->f0;
                    mf->recharge_delay  = g->f1;
                    mf->beam_fade_timer = g->f2;
                    mf->active          = g->i0;
                    if (bb_is_alive(mf->emitter)) {
                        if (mf->active != 0) (void)_femitterplay(mf->emitter, 9999999.0f, 0);
                        else                 (void)_femitterstop(mf->emitter);
                    }
                    if (mf->beam_entity > 0) {
                        if (mf->active != 0) {
                            float prog = 1.0f - (mf->beam_fade_timer / 2.0f);
                            if (prog < 0.01f) prog = 0.01f;
                            if (prog > 1.0f)  prog = 1.0f;
                            _fshowentity(mf->beam_entity);
                            _fentityalpha(mf->beam_entity, prog * 0.7f);
                            _fscaleentity(mf->beam_entity, 1.0f, prog, 1.0f, 0);
                        } else {
                            _fhideentity(mf->beam_entity);
                        }
                    }
                }
                break;
            case 6:
                if (bb_is_alive(u->func_animate)) {
                    u->func_animate->anim_time = g->f0;
                    if (u->func_animate->sound_channel != 0) {
                        (void)_fstopgchannel(u->func_animate->sound_channel);
                        u->func_animate->sound_channel = 0;
                    }
                }
                break;
            case 8:
                if (bb_is_alive(u->func_item)) {
                    u->func_item->picked_up = g->i0;
                    if (ge->entity > 0) {
                        if (g->i0 != 0) _fhideentity(ge->entity);
                        else            _fshowentity(ge->entity);
                    }
                }
                break;
            case 11:
                if (bb_is_alive(u->func_changelevel)) {
                    u->func_changelevel->remain_msg_count = g->i0;
                }
                break;
            case 14:
                if (bb_is_alive(u->trigger_hurt)) {
                    u->trigger_hurt->wait_timer = g->f0;
                }
                break;
            case 17:
                if (bb_is_alive(u->func_looserocks)) {
                    u->func_looserocks->spawn_accum = g->f0;
                }
                break;
            case 18:
                if (bb_is_alive(u->func_keyfit)) {
                    u->func_keyfit->locked  = g->i0;
                    u->func_keyfit->touched = g->i1;
                    if (ge->entity > 0) {
                        if (g->i0 != 0) _fhideentity(ge->entity);
                        else            _fshowentity(ge->entity);
                    }
                }
                break;
            case 21:
                if (bb_is_alive(u->trigger_count)) {
                    u->trigger_count->remaining_count = g->i0;
                    u->trigger_count->triggered       = g->i1;
                }
                break;
            case 25:
                if (bb_is_alive(u->func_env)) {
                    u->func_env->active = g->i0;
                }
                break;
            case 27:
                if (bb_is_alive(u->func_portal)) {
                    struct _ttfunc_portal *fp = u->func_portal;
                    fp->destroyed     = g->i0;
                    fp->prev_health   = g->f0;
                    fp->spawn_timer   = g->f1;
                    fp->hurt_timer    = g->f2;
                    fp->spawned_count = 0;
                    for (int k = 0; k < 5; k++) fp->spawned_handles[k] = 0;
                    if (fp->sprite_entity > 0) {
                        if (fp->destroyed != 0) {
                            _fhideentity(fp->sprite_entity);
                            if (ge->entity > 0) _fhideentity(ge->entity);
                        } else {
                            float sc = (u->health / 160.0f) * 3.0f + 0.5f;
                            _fshowentity(fp->sprite_entity);
                            _fscalesprite(fp->sprite_entity, sc, sc);
                            _fentityalpha(fp->sprite_entity, 1.0f);
                            if (ge->entity > 0) _fshowentity(ge->entity);
                        }
                    }
                }
                break;
            case 29:
                if (bb_is_alive(u->func_endgame)) {
                    u->func_endgame->state = g->i0;
                }
                break;
            default:
                break;
            }
        }
    }

    /* 4. Restore all 3 player heroes */
    for (uint32_t i = 0; i < hdr.num_heroes && i < (uint32_t)plr->avatar_count; i++) {
        struct _tavatar *av = plr->avatars[i];
        const VssHero *h = &heroes[i];
        if (!bb_is_alive(av) || av->entity <= 0) continue;

        /* Cancel active/queued actions cleanly and silence running sound channels */
        (void)_favatarcancelactions(av, 0, 0);
        __bbObjStore(&av->cur_action, NULL);
        if (av->sound_channel != 0)    { (void)_fstopgchannel(av->sound_channel);    av->sound_channel = 0; }
        if (av->shield_channel != 0)   { (void)_fstopgchannel(av->shield_channel);   av->shield_channel = 0; }
        if (av->footstep_channel != 0) { (void)_fstopgchannel(av->footstep_channel); av->footstep_channel = 0; }

        /* Detach first, move to exact world pose, then re-parent onto saved platform/cart if any */
        _fentityparent(av->entity, 0, 1);
        _fpositionentity(av->entity, h->pos[0], h->pos[1], h->pos[2], 1);
        _frotateentity(av->entity, h->rot[0], h->rot[1], h->rot[2], 1);
        _fresetentity(av->entity);
        if (av->entity > 0 && av->entity < MAX_ENTITIES) g_entities[av->entity].capt_valid = false;

        av->is_parented = 0;
        if (h->is_parented != 0 && h->parent_gent_idx >= 0) {
            struct _tgentity *pge = gent_by_index(w, h->parent_gent_idx);
            if (bb_is_alive(pge) && pge->entity > 0) {
                _fentityparent(av->entity, pge->entity, 1);
                av->is_parented = 1;
            }
        }

        av->vel_x = h->vel[0];   av->vel_y = h->vel[1];   av->vel_z = h->vel[2];
        av->prev_x = h->prev[0]; av->prev_y = h->prev[1]; av->prev_z = h->prev[2];
        av->pos_reset = 1;
        av->frame_vel_x = av->frame_vel_y = av->frame_vel_z = 0.0f;

        av->is_dead      = h->is_dead;
        av->on_ground    = h->on_ground;
        av->health       = h->health;
        av->mana         = h->mana;
        av->fatigue      = h->fatigue;
        av->shield_scale = h->shield_scale;
        av->spawn_level  = h->spawn_level;
        av->invulnerable = g_vog_cfg.inf_hp ? 1 : h->invulnerable;
        av->cam_pitch    = h->cam_pitch;
        av->cam_yaw      = h->cam_yaw;
        av->selected     = h->selected;

        if (h->has_crossbow != 0 && av->has_crossbow == 0 && av->avatar_class == 1) {
            (void)_favatarpetrugetcrossbow(av);
        }
        if (h->has_shield != 0 && av->has_shield == 0 && av->avatar_class == 3) {
            (void)_favatarteodorgetshield(av);
        }
        for (int s = 0; s < 4; s++) av->items[s] = h->items[s];
        av->item_count = h->item_count;

        /* Restore Ecaterina Supercharge aura (Stage 6) cleanly */
        if (av->avatar_class == 2) {
            if (bb_is_alive(av->mana_emitter)) {
                (void)_femitterstop(av->mana_emitter);
                __bbObjStore(&av->mana_emitter, NULL);
            }
            av->state = h->state;
            if (av->state != 0) {
                __bbObjStore(&av->mana_emitter, (BBObj *)_fcreatemanafountainemitter(av->entity, 10));
                if (bb_is_alive(av->mana_emitter)) {
                    (void)_femittersetposoffset(av->mana_emitter, 0.0f, 0.0f, 0.0f, 0.5f, 0.5f, 0.5f);
                    (void)_femitterplay(av->mana_emitter, 9999999.0f, 0);
                }
            }
        } else {
            av->state = h->state;
        }

        if (h->hidden) _fhideentity(av->entity);
        else           _fshowentity(av->entity);
        _fentityalpha(av->entity, h->alpha);

        if (av->is_dead != 0) {
            av->is_dead = 0; /* allow _favataractiondeath to re-enter respawn loop cleanly */
            (void)_favataractiondeath(av);
        }
    }

    /* 5. Replace non-player enemy/boss avatars cleanly */
    {
        struct _tavatar *av = _vg_game->avatar_list;
        while (bb_is_alive(av)) {
            struct _tavatar *next_av = av->next_avatar;
            if (!bb_is_alive(av->owner)) {
                __bbObjStore(&_vg_game->avatar_list, (BBObj *)_fdeleteavatar(_vg_game->avatar_list, av));
            }
            av = next_av;
        }
    }
    for (uint32_t i = 0; i < hdr.num_npcs; i++) {
        const VssNpc *n = &npcs[i];
        struct _tavatar *av = _fcreateavatar(_vg_game->avatar_list, n->avatar_class, NULL);
        if (!bb_is_alive(av)) continue;
        if (!bb_is_alive(_vg_game->avatar_list)) {
            __bbObjStore(&_vg_game->avatar_list, (BBObj *)av);
        }
        _fpositionentity(av->entity, n->pos[0], n->pos[1], n->pos[2], 1);
        _frotateentity(av->entity, n->rot[0], n->rot[1], n->rot[2], 1);
        _fresetentity(av->entity);
        if (av->entity > 0 && av->entity < MAX_ENTITIES) g_entities[av->entity].capt_valid = false;
        av->pos_reset = 1;
        av->prev_x = n->pos[0]; av->prev_y = n->pos[1]; av->prev_z = n->pos[2];
        av->vel_x  = n->vel[0]; av->vel_y  = n->vel[1]; av->vel_z  = n->vel[2];
        av->health       = n->health;
        av->fade_timer   = n->fade_timer;
        av->is_dead      = n->is_dead;
        av->on_ground    = n->on_ground;
        av->ai_counter   = n->ai_counter;
        av->invulnerable = n->invulnerable;
        /* For Vlad (15) and Bat Demon (14), state=0 triggers clean _fassemblypath() on next tick */
        av->state = (n->avatar_class == 14 || n->avatar_class == 15) ? 0 : n->state;

        if (n->ai_gent_idx >= 0) {
            __bbObjStore(&av->ai_gentity, (BBObj *)gent_by_index(w, n->ai_gent_idx));
        }
        if (n->box_gent_idx >= 0) {
            __bbObjStore(&av->box_gentity, (BBObj *)gent_by_index(w, n->box_gent_idx));
        }
        if (n->portal_gent_idx >= 0) {
            struct _tgentity *pge = gent_by_index(w, n->portal_gent_idx);
            if (bb_is_alive(pge) && bb_is_alive(pge->user_data) && pge->user_data->class_id == 27 &&
                bb_is_alive(pge->user_data->func_portal)) {
                struct _ttfunc_portal *fp = pge->user_data->func_portal;
                if (fp->spawned_count < 4) {
                    for (int k = 0; k < 4; k++) {
                        if (fp->spawned_handles[k] == 0) {
                            fp->spawned_handles[k] = __bbObjToHandle((BBObj *)av);
                            fp->spawned_count++;
                            break;
                        }
                    }
                }
            }
        }
        if (n->hidden) _fhideentity(av->entity);
        else           _fshowentity(av->entity);
        _fentityalpha(av->entity, n->alpha);
    }

    /* 6. Restore camera, selection & controls */
    _vg_fcamdist      = hdr.cam_dist;
    _vg_fcamheight    = hdr.cam_height;
    _vg_selcenterx    = hdr.sel_cx;
    _vg_selcentery    = hdr.sel_cy;
    _vg_selcenterz    = hdr.sel_cz;
    _vg_numselavatars = hdr.num_sel_avatars;
    _vg_walkmode      = hdr.walk_mode;
    if (bb_is_alive(_vg_controls)) {
        _vg_controls->always_run = hdr.ctrl_always_run;
        _vg_controls->walk_mode  = hdr.ctrl_walk_mode;
        _vg_controls->cam_yaw    = hdr.ctrl_cam_yaw;
        _vg_controls->cam_pitch  = hdr.ctrl_cam_pitch;
    }
    if (hdr.cur_avatar_idx >= 0 && hdr.cur_avatar_idx < plr->avatar_count &&
        bb_is_alive(plr->avatars[hdr.cur_avatar_idx])) {
        __bbObjStore(&_vg_curavatar, (BBObj *)plr->avatars[hdr.cur_avatar_idx]);
    }
    if (_vg_camtarget > 0) {
        _fpositionentity(_vg_camtarget, hdr.camtgt_pos[0], hdr.camtgt_pos[1], hdr.camtgt_pos[2], 1);
        _frotateentity(_vg_camtarget, hdr.camtgt_rot[0], hdr.camtgt_rot[1], hdr.camtgt_rot[2], 1);
    }
    if (w->camera > 0) {
        _fpositionentity(w->camera, hdr.cam_pos[0], hdr.cam_pos[1], hdr.cam_pos[2], 1);
        _frotateentity(w->camera, hdr.cam_rot[0], hdr.cam_rot[1], hdr.cam_rot[2], 1);
    }

    /* Capture clean tween state & reset skeleton frame timer so there's zero streak or catchup */
    _fcaptureworld();
    (void)_fresumegame();

    free(payload);
    set_toast(120, 235, 255, ss_tr("ESTADO CARREGADO - Slot %d (Fase %d)",
                                   "STATE LOADED - Slot %d (Stage %d)"), slot, hdr.level);
    return true;
}

/* ==========================================================================
 * Hotkey Tick (F1 = Save, F2 = Load, F10 = Cycle Slot 1..5) & HUD Toast
 * ========================================================================== */

static int peek_slot_level(int slot) {
    char path[1100];
    vss_slot_path(slot, path, sizeof(path));
    FILE *fp = fopen(path, "rb");
    if (!fp) return 0;
    VssHeader hdr;
    int lvl = 0;
    if (fread(&hdr, sizeof(hdr), 1, fp) == 1 &&
        memcmp(hdr.magic, VSS_MAGIC, 4) == 0 &&
        hdr.version == VSS_VERSION &&
        hdr.level >= 1 && hdr.level <= 10) {
        lvl = hdr.level;
    }
    fclose(fp);
    return lvl;
}

void vog_savestate_tick(void) {
    if (g_toast_timer > 0.0f) {
        float dt = (_vg_fdeltatime > 0.001f && _vg_fdeltatime < 0.2f) ? _vg_fdeltatime : (1.0f / 30.0f);
        g_toast_timer -= dt;
        if (g_toast_timer < 0.0f) g_toast_timer = 0.0f;
    }

    if (!can_use_savestate()) {
        g_f1_prev = g_f2_prev = g_f10_prev = false;
        return;
    }

    bool mod = (_fkeydown(56) != 0 || _fkeydown(184) != 0 || _fkeydown(29) != 0 || _fkeydown(157) != 0);
    /* DIK_F1 = 59, DIK_F2 = 60, DIK_F10 = 68 */
    bool f1  = (!mod && _fkeydown(59) != 0);
    bool f2  = (!mod && _fkeydown(60) != 0);
    bool f10 = (!mod && _fkeydown(68) != 0);

    if (f10 && !g_f10_prev) {
        g_cur_slot = (g_cur_slot % VSS_SLOTS) + 1;
        int lvl = peek_slot_level(g_cur_slot);
        if (lvl > 0) {
            set_toast(255, 225, 110, ss_tr("SLOT %d SELECIONADO (Fase %d)",
                                           "SAVE SLOT %d SELECTED (Stage %d)"), g_cur_slot, lvl);
        } else {
            set_toast(255, 225, 110, ss_tr("SLOT %d SELECIONADO (Vazio)",
                                           "SAVE SLOT %d SELECTED (Empty)"), g_cur_slot);
        }
    }
    if (f1 && !g_f1_prev) {
        (void)vog_savestate_save(g_cur_slot);
    }
    if (f2 && !g_f2_prev) {
        (void)vog_savestate_load(g_cur_slot);
    }

    g_f1_prev  = f1;
    g_f2_prev  = f2;
    g_f10_prev = f10;
}

void vog_savestate_draw_hud(void) {
    if (g_toast_timer <= 0.0f || !g_toast_msg[0]) return;
    if (!g_gl_caps.gl_active) return;

    int gw = vog_gfx_width(), gh = vog_gfx_height();
    int cx = gw / 2;
    int ty = gh - 44;
    int fh = _ffontheight();
    if (fh < 14) fh = 18;
    int tw = _fstringwidth(__bbStrConst(g_toast_msg));
    int bw = tw + 26;
    int bh = fh + 12;
    int bx0 = cx - bw / 2;
    int by0 = ty - 6;

    int vx = 0, vy = 0, vw = gw, vh = gh;
    vog_gfx_get_viewport(&vx, &vy, &vw, &vh);

    float fade = (g_toast_timer < 0.45f) ? (g_toast_timer / 0.45f) : 1.0f;
    glPushAttrib(GL_ALL_ATTRIB_BITS);
    glMatrixMode(GL_PROJECTION);
    glPushMatrix();
    glLoadIdentity();
    glOrtho(0.0, (double)gw, (double)gh, 0.0, -1.0, 1.0);
    glMatrixMode(GL_MODELVIEW);
    glPushMatrix();
    glLoadIdentity();
    glViewport(vx, vy, vw, vh);
    glDisable(GL_DEPTH_TEST);
    glDisable(GL_LIGHTING);
    glDisable(GL_TEXTURE_2D);
    glDisable(GL_FOG);
    glEnable(GL_BLEND);
    glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
    glColor4f(0.02f, 0.03f, 0.05f, 0.72f * fade);
    glBegin(GL_QUADS);
    glVertex2i(bx0,      by0);
    glVertex2i(bx0 + bw, by0);
    glVertex2i(bx0 + bw, by0 + bh);
    glVertex2i(bx0,      by0 + bh);
    glEnd();
    glColor4f((float)g_toast_r / 255.0f, (float)g_toast_g / 255.0f, (float)g_toast_b / 255.0f, 0.80f * fade);
    glBegin(GL_LINE_LOOP);
    glVertex2i(bx0,      by0);
    glVertex2i(bx0 + bw, by0);
    glVertex2i(bx0 + bw, by0 + bh);
    glVertex2i(bx0,      by0 + bh);
    glEnd();
    glPopMatrix();
    glMatrixMode(GL_PROJECTION);
    glPopMatrix();
    glPopAttrib();

    _fcolor(0, 0, 0);
    _ftext(cx + 1, ty + 1, __bbStrConst(g_toast_msg), 1, 0);
    _fcolor(g_toast_r, g_toast_g, g_toast_b);
    _ftext(cx, ty, __bbStrConst(g_toast_msg), 1, 0);
}
