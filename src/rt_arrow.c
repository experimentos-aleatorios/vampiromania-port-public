/* Crazy Taxi-Style 3D Objective Arrow (--arrow, toggle in-game with F8).
 *
 * Dynamically inspects live game world state across all 10 stages without
 * modifying any lifted game code in src/game/:
 *   - Stage 1 (city):        Mana Well (until Ecaterina has >=20 mana) -> Mill Door -> Shield/Crossbow (or Lever) -> Travel House
 *   - Stage 2 (forest):      Corridor-pathfinding through the hedge maze to Maze Exit (bring all 3)
 *   - Stage 3 (river):       Mana Well -> Real Mine Door -> Mine Entrance
 *   - Stage 4 (mine):        Gear Room Door -> Spare Gear -> Fit Gear (Cable Car) -> Exit Door -> Exit
 *   - Stage 5 (snow):        Canyon Exit
 *   - Stage 6 (cemetery):    Temple Door -> 3 Crystals -> 3 Pedestals -> Super Mana -> Bridge -> Castle Gate
 *   - Stage 7 (underground): Corridor-pathfinding through the dungeon to Gate Lever -> Dungeon Exit
 *   - Stage 8 (bridges):     Destroy Portal -> Throne Hall Exit
 *   - Stage 9 (bighall):     Shatter Stained-Glass Windows -> Defeat Vlad -> Portal Exit
 *   - Stage 10 (endgame):    Final Exit
 *
 * On walled maze/dungeon stages (Stage 2 & Stage 7), automatically builds a 2D
 * walkability grid directly from the level's col_type==2 wall geometry, computes
 * the shortest open corridor path via 8-connected Dijkstra with wall-clearance
 * weighting, and string-pulls a Crazy Taxi lookahead corner waypoint so the 3D
 * arrow guides you turn-by-turn through corridors instead of pointing through walls!
 */
#include "vog_scene_int.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

extern const char *vog_str_cstr(const BBStr *s);
extern void vog_entity_world_pos(int32_t ent, float *ox, float *oy, float *oz);

#define RAD2DEG 57.29577951308232f

typedef enum ArrowKind {
    ARROW_EXIT = 0,   /* Classic Crazy Taxi emerald green: destination / exit */
    ARROW_ITEM,       /* Golden yellow: weapon / key / crystal / pedestal */
    ARROW_ACTION,     /* Bright cyan: magic door / mana fountain / lever */
    ARROW_COMBAT,     /* Fiery orange-red: boss / portal / glass / target to destroy */
} ArrowKind;

typedef struct ArrowTarget {
    bool valid;
    float tx, ty, tz;
    ArrowKind kind;
    int step_cur;
    int step_total;
    char label[128];
    char hint[288];
    char plan[288];
} ArrowTarget;

static inline const char *ar_tr(const char *pt, const char *en) {
    return g_vog_cfg.tips_en ? en : pt;
}

static bool  g_f8_prev = false;
static bool  g_smooth_init = false;
static float g_smooth_yaw = 0.0f;
static float g_smooth_pitch = 0.0f;
static float g_bob_phase = 0.0f;

/* ==========================================================================
 * 2D Corridor Navigation Grid & Dijkstra Pathfinder (Maze / Dungeon Levels)
 * ========================================================================== */

#define NAV_MAX_W 320
#define NAV_MAX_H 192
#define NAV_MAX_CELLS (NAV_MAX_W * NAV_MAX_H)

typedef struct NavGrid {
    bool valid;
    struct _tglworld *world_ptr;
    int level;
    int extra_state; /* e.g. upblock open state on Stage 7 */
    float origin_x, origin_z;
    float floor_y;
    float cell;
    int w, h;
    uint8_t blocked[NAV_MAX_CELLS];  /* 1 = solid wall */
    uint8_t near_wall[NAV_MAX_CELLS];/* 1 = adjacent to wall (soft cost to stay centered) */
} NavGrid;

static NavGrid g_nav;
static int32_t g_dist_buf[NAV_MAX_CELLS];
static int32_t g_prev_buf[NAV_MAX_CELLS];
static int32_t g_heap_idx[NAV_MAX_CELLS];
static int32_t g_heap_cost[NAV_MAX_CELLS];
static int32_t g_path_cells[4096];

static inline int nav_x_to_gx(float wx) {
    int gx = (int)floorf((wx - g_nav.origin_x) / g_nav.cell);
    if (gx < 0) gx = 0; else if (gx >= g_nav.w) gx = g_nav.w - 1;
    return gx;
}
static inline int nav_z_to_gz(float wz) {
    int gz = (int)floorf((wz - g_nav.origin_z) / g_nav.cell);
    if (gz < 0) gz = 0; else if (gz >= g_nav.h) gz = g_nav.h - 1;
    return gz;
}
static inline float nav_gx_to_x(int gx) { return g_nav.origin_x + ((float)gx + 0.5f) * g_nav.cell; }
static inline float nav_gz_to_z(int gz) { return g_nav.origin_z + ((float)gz + 0.5f) * g_nav.cell; }

static void nav_stamp_disc(float wx, float wz, float radius) {
    int r_cells = (int)ceilf(radius / g_nav.cell);
    int cx = (int)floorf((wx - g_nav.origin_x) / g_nav.cell);
    int cz = (int)floorf((wz - g_nav.origin_z) / g_nav.cell);
    float r2 = radius * radius;
    for (int dz = -r_cells; dz <= r_cells; dz++) {
        int gz = cz + dz;
        if (gz < 0 || gz >= g_nav.h) continue;
        float pz = nav_gz_to_z(gz) - wz;
        for (int dx = -r_cells; dx <= r_cells; dx++) {
            int gx = cx + dx;
            if (gx < 0 || gx >= g_nav.w) continue;
            float px = nav_gx_to_x(gx) - wx;
            if (px * px + pz * pz <= r2) {
                g_nav.blocked[gz * g_nav.w + gx] = 1;
            }
        }
    }
}

static void nav_stamp_seg(float x0, float z0, float x1, float z1, float radius) {
    float dx = x1 - x0, dz = z1 - z0;
    float len = sqrtf(dx * dx + dz * dz);
    int steps = (int)ceilf(len / 0.30f);
    if (steps < 1) steps = 1;
    if (steps > 400) steps = 400;
    for (int s = 0; s <= steps; s++) {
        float t = (float)s / (float)steps;
        nav_stamp_disc(x0 + dx * t, z0 + dz * t, radius);
    }
}

static void nav_build_for_level(struct _tglworld *w, int level, int extra_state,
                                float floor_y, float min_x, float max_x, float min_z, float max_z) {
    memset(&g_nav, 0, sizeof(g_nav));
    g_nav.world_ptr = w;
    g_nav.level = level;
    g_nav.extra_state = extra_state;
    g_nav.floor_y = floor_y;

    float pad = 8.0f;
    min_x -= pad; max_x += pad;
    min_z -= pad; max_z += pad;
    float span_x = max_x - min_x;
    float span_z = max_z - min_z;
    float cell = 0.75f;
    while ((int)ceilf(span_x / cell) > NAV_MAX_W || (int)ceilf(span_z / cell) > NAV_MAX_H) {
        cell += 0.25f;
    }
    g_nav.cell = cell;
    g_nav.origin_x = min_x;
    g_nav.origin_z = min_z;
    g_nav.w = (int)ceilf(span_x / cell);
    g_nav.h = (int)ceilf(span_z / cell);
    if (g_nav.w > NAV_MAX_W) g_nav.w = NAV_MAX_W;
    if (g_nav.h > NAV_MAX_H) g_nav.h = NAV_MAX_H;

    /* Rasterize vertical wall triangles (col_type == 2) overlapping avatar chest height */
    float y_lo = floor_y + 0.35f;
    float y_mid = floor_y + 1.00f;
    float y_hi = floor_y + 1.85f;
    float inflate_r = 0.55f;

    for (int32_t i = 1; i <= g_max_ent; i++) {
        BBEntity *e = &g_entities[i];
        if (!e->used || e->col_type != 2 || e->kind != ENT_MESH) continue;
        if (!vog_ent_effectively_visible(i) || e->surf_count <= 0) continue;
        vog_ent_update_world_mat(i);
        const float *m = e->world_mat;
        for (int s = 0; s < e->surf_count; s++) {
            const BBSurface *sf = &g_surfaces[e->surfs[s]];
            for (int ti = 0; ti + 2 < sf->i_count; ti += 3) {
                const BBVertex *v0 = &sf->verts[sf->indices[ti + 0]];
                const BBVertex *v1 = &sf->verts[sf->indices[ti + 1]];
                const BBVertex *v2 = &sf->verts[sf->indices[ti + 2]];
                float p[3][3];
                vog_mat4_transform_pt(m, v0->x, v0->y, v0->z, &p[0][0], &p[0][1], &p[0][2]);
                vog_mat4_transform_pt(m, v1->x, v1->y, v1->z, &p[1][0], &p[1][1], &p[1][2]);
                vog_mat4_transform_pt(m, v2->x, v2->y, v2->z, &p[2][0], &p[2][1], &p[2][2]);

                float tmin_y = fminf(p[0][1], fminf(p[1][1], p[2][1]));
                float tmax_y = fmaxf(p[0][1], fmaxf(p[1][1], p[2][1]));
                if (tmax_y < y_lo || tmin_y > y_hi) continue;

                float e1x = p[1][0] - p[0][0], e1y = p[1][1] - p[0][1], e1z = p[1][2] - p[0][2];
                float e2x = p[2][0] - p[0][0], e2y = p[2][1] - p[0][1], e2z = p[2][2] - p[0][2];
                float nx = e1y * e2z - e1z * e2y;
                float ny = e1z * e2x - e1x * e2z;
                float nz = e1x * e2y - e1y * e2x;
                float nl = sqrtf(nx*nx + ny*ny + nz*nz);
                if (nl < 1e-5f) continue;
                /* Skip floors & ceilings (only vertical/steep walls block corridors) */
                if (fabsf(ny / nl) > 0.60f) continue;

                /* Intersect triangle with horizontal chest plane y = y_mid */
                float ix[2], iz[2];
                int icnt = 0;
                for (int eidx = 0; eidx < 3 && icnt < 2; eidx++) {
                    int a = eidx, b = (eidx + 1) % 3;
                    float ya = p[a][1] - y_mid, yb = p[b][1] - y_mid;
                    if ((ya <= 0.0f && yb >= 0.0f) || (ya >= 0.0f && yb <= 0.0f)) {
                        float denom = yb - ya;
                        if (fabsf(denom) < 1e-5f) continue;
                        float t = -ya / denom;
                        ix[icnt] = p[a][0] + (p[b][0] - p[a][0]) * t;
                        iz[icnt] = p[a][2] + (p[b][2] - p[a][2]) * t;
                        icnt++;
                    }
                }
                if (icnt == 2) {
                    nav_stamp_seg(ix[0], iz[0], ix[1], iz[1], inflate_r);
                } else {
                    nav_stamp_seg(p[0][0], p[0][2], p[1][0], p[1][2], inflate_r);
                    nav_stamp_seg(p[1][0], p[1][2], p[2][0], p[2][2], inflate_r);
                    nav_stamp_seg(p[2][0], p[2][2], p[0][0], p[0][2], inflate_r);
                }
            }
        }
    }

    /* Mark cells within 1 step of a wall so Dijkstra naturally prefers corridor centers */
    for (int z = 0; z < g_nav.h; z++) {
        for (int x = 0; x < g_nav.w; x++) {
            if (g_nav.blocked[z * g_nav.w + x]) continue;
            for (int dz = -1; dz <= 1; dz++) {
                int nz = z + dz;
                if (nz < 0 || nz >= g_nav.h) continue;
                for (int dx = -1; dx <= 1; dx++) {
                    int nx = x + dx;
                    if (nx < 0 || nx >= g_nav.w) continue;
                    if (g_nav.blocked[nz * g_nav.w + nx]) {
                        g_nav.near_wall[z * g_nav.w + x] = 1;
                    }
                }
            }
        }
    }
    g_nav.valid = true;
}

static bool nav_snap_open(int *gx, int *gz) {
    int sx = *gx, sz = *gz;
    if (!g_nav.blocked[sz * g_nav.w + sx]) return true;
    for (int r = 1; r <= 6; r++) {
        for (int dz = -r; dz <= r; dz++) {
            for (int dx = -r; dx <= r; dx++) {
                if (abs(dx) != r && abs(dz) != r) continue;
                int nx = sx + dx, nz = sz + dz;
                if (nx >= 0 && nx < g_nav.w && nz >= 0 && nz < g_nav.h &&
                    !g_nav.blocked[nz * g_nav.w + nx]) {
                    *gx = nx; *gz = nz;
                    return true;
                }
            }
        }
    }
    return false;
}

static bool nav_line_clear(float x0, float z0, float x1, float z1) {
    float dx = x1 - x0, dz = z1 - z0;
    float len = sqrtf(dx * dx + dz * dz);
    int steps = (int)ceilf(len / (g_nav.cell * 0.45f));
    if (steps < 1) return true;
    for (int s = 1; s <= steps; s++) {
        float t = (float)s / (float)steps;
        int gx = nav_x_to_gx(x0 + dx * t);
        int gz = nav_z_to_gz(z0 + dz * t);
        if (g_nav.blocked[gz * g_nav.w + gx]) return false;
    }
    return true;
}

static bool nav_find_corridor_waypoint(float px, float pz, float tx, float tz,
                                       float *out_wx, float *out_wz, float *out_path_dist) {
    if (!g_nav.valid) return false;
    int sx = nav_x_to_gx(px), sz = nav_z_to_gz(pz);
    int gx = nav_x_to_gx(tx), gz = nav_z_to_gz(tz);
    if (!nav_snap_open(&sx, &sz) || !nav_snap_open(&gx, &gz)) return false;

    int start = sz * g_nav.w + sx;
    int goal  = gz * g_nav.w + gx;
    if (start == goal) {
        *out_wx = tx; *out_wz = tz;
        *out_path_dist = hypotf(tx - px, tz - pz);
        return true;
    }

    int total = g_nav.w * g_nav.h;
    for (int i = 0; i < total; i++) {
        g_dist_buf[i] = 0x3FFFFFFF;
        g_prev_buf[i] = -1;
    }

    int hsz = 0;
    g_dist_buf[start] = 0;
    g_heap_idx[hsz] = start;
    g_heap_cost[hsz] = 0;
    hsz++;

    static const int ddx[8] = { 1, -1, 0,  0,  1,  1, -1, -1 };
    static const int ddz[8] = { 0,  0, 1, -1,  1, -1,  1, -1 };
    static const int dco[8] = { 10, 10, 10, 10, 14, 14, 14, 14 };

    bool found = false;
    while (hsz > 0) {
        int u = g_heap_idx[0];
        int uc = g_heap_cost[0];
        hsz--;
        if (hsz > 0) {
            int li = g_heap_idx[hsz], lc = g_heap_cost[hsz];
            int p = 0;
            while (1) {
                int c = p * 2 + 1;
                if (c >= hsz) break;
                if (c + 1 < hsz && g_heap_cost[c + 1] < g_heap_cost[c]) c++;
                if (lc <= g_heap_cost[c]) break;
                g_heap_idx[p] = g_heap_idx[c];
                g_heap_cost[p] = g_heap_cost[c];
                p = c;
            }
            g_heap_idx[p] = li;
            g_heap_cost[p] = lc;
        }
        if (uc > g_dist_buf[u]) continue;
        if (u == goal) { found = true; break; }

        int ux = u % g_nav.w, uz = u / g_nav.w;
        for (int dir = 0; dir < 8; dir++) {
            int nx = ux + ddx[dir], nz = uz + ddz[dir];
            if (nx < 0 || nx >= g_nav.w || nz < 0 || nz >= g_nav.h) continue;
            int v = nz * g_nav.w + nx;
            if (g_nav.blocked[v]) continue;
            /* Prevent diagonal corner-cutting through solid wall corners */
            if (dir >= 4) {
                if (g_nav.blocked[uz * g_nav.w + nx] || g_nav.blocked[nz * g_nav.w + ux]) continue;
            }
            int step = dco[dir] + (g_nav.near_wall[v] ? 4 : 0);
            int nc = uc + step;
            if (nc < g_dist_buf[v]) {
                g_dist_buf[v] = nc;
                g_prev_buf[v] = u;
                int p = hsz++;
                while (p > 0) {
                    int par = (p - 1) >> 1;
                    if (g_heap_cost[par] <= nc) break;
                    g_heap_idx[p] = g_heap_idx[par];
                    g_heap_cost[p] = g_heap_cost[par];
                    p = par;
                }
                g_heap_idx[p] = v;
                g_heap_cost[p] = nc;
            }
        }
    }
    if (!found) return false;

    /* Reconstruct path start -> goal */
    int plen = 0;
    for (int cur = goal; cur != -1 && plen < 4096; cur = g_prev_buf[cur]) {
        g_path_cells[plen++] = cur;
    }
    for (int a = 0, b = plen - 1; a < b; a++, b--) {
        int t = g_path_cells[a]; g_path_cells[a] = g_path_cells[b]; g_path_cells[b] = t;
    }

    /* Compute true corridor walking distance in meters */
    float path_dist = 0.0f;
    float prev_x = px, prev_z = pz;
    for (int k = 1; k < plen; k++) {
        float wx = nav_gx_to_x(g_path_cells[k] % g_nav.w);
        float wz = nav_gz_to_z(g_path_cells[k] / g_nav.w);
        path_dist += hypotf(wx - prev_x, wz - prev_z);
        prev_x = wx; prev_z = wz;
    }
    *out_path_dist = path_dist;

    /* Crazy Taxi string-pulling lookahead: pick furthest corridor node still in clear LOS! */
    int best_k = (plen > 2) ? 2 : (plen - 1);
    float accum = 0.0f;
    float lx = px, lz = pz;
    for (int k = 1; k < plen; k++) {
        float wx = nav_gx_to_x(g_path_cells[k] % g_nav.w);
        float wz = nav_gz_to_z(g_path_cells[k] / g_nav.w);
        accum += hypotf(wx - lx, wz - lz);
        lx = wx; lz = wz;
        if (nav_line_clear(px, pz, wx, wz)) {
            best_k = k;
        } else {
            break;
        }
        if (accum > 16.0f) break;
    }
    if (best_k == plen - 1 && nav_line_clear(px, pz, tx, tz)) {
        *out_wx = tx; *out_wz = tz;
    } else {
        *out_wx = nav_gx_to_x(g_path_cells[best_k] % g_nav.w);
        *out_wz = nav_gz_to_z(g_path_cells[best_k] / g_nav.w);
    }
    return true;
}

/* ==========================================================================
 * Stage 4 (mine.glw) 3D Multi-Floor Tunnel & Vehicle Waypoint Graph
 * ==========================================================================
 * Stage 4 spans two floors separated by a 140m vertical elevator shaft
 * (y ~= -1..+18 upper mine, y ~= -143..-132 lower mine) linked by winding
 * rail tunnels, minecarts, a rotating bridge, and a cable car. Straight-line
 * pointing shoots through solid rock, so we route over the exact 3D tunnel
 * graph via Dijkstra and smoothly advance lookahead waypoints along corridors.
 */
typedef struct MineNode {
    float x, y, z;
} MineNode;

static const MineNode g_mine_nodes[] = {
    /* 0..10: Startroom -> Minecart #1 (minecorridor01..03) -> Central Hub */
    {   5.0f,    6.7f, -120.0f }, /*  0: startroom spawn */
    {  15.0f,    6.4f, -116.8f }, /*  1: smallminecar / lever */
    {  30.5f,    6.4f, -108.0f }, /*  2: minecorridor01 bend */
    {  34.0f,    6.4f,  -62.0f }, /*  3: minecorridor02 N */
    {  60.0f,    6.0f,  -41.0f }, /*  4: minecorridor02 NE */
    { 118.0f,   -0.8f,  -62.0f }, /*  5: minecorridor02 E hairpin */
    {  95.0f,   -1.1f,  -80.0f }, /*  6: minecorridor02 SE */
    {  40.0f,   -1.1f,  -71.0f }, /*  7: minecorridor02 SW */
    {  10.0f,   -1.1f,  -28.0f }, /*  8: minecorridor03 */
    {   2.5f,   -1.1f,  -12.0f }, /*  9: smallminecar arrival / lever007 */
    {   2.0f,   -1.1f,    6.0f }, /* 10: centralroom hub */
    /* 11..13: Central Hub -> Mana Well (manacorridor -> manaroom) */
    {  31.0f,   -1.1f,   11.5f }, /* 11: manacorridor W */
    {  45.0f,   -1.1f,   14.5f }, /* 12: manacorridor E */
    {  71.8f,   -1.6f,   21.6f }, /* 13: mana fountain (bbox001) */
    /* 14..20: Central Hub -> Minecart #2 (minecorridor04..05) -> Elevator Pit Top */
    {   5.5f,   -1.1f,   23.0f }, /* 14: smallminecar001 / lever001 */
    {   3.0f,   -1.1f,   42.0f }, /* 15: minecorridor04 bend */
    { -34.0f,   -1.1f,   56.0f }, /* 16: minecorridor05 S */
    { -56.0f,   -1.1f,   73.0f }, /* 17: minecorridor05 SW bend */
    { -53.0f,   -1.1f,  105.0f }, /* 18: minecorridor05 mid */
    { -49.0f,   -1.1f,  147.0f }, /* 19: minecorridor05 N / lever004 */
    { -55.5f,   -1.1f,  154.5f }, /* 20: elevatorpit top / lever009 */
    /* 21..23: 140m Elevator Shaft (Teodor shield slow-fall down / elevator ride) */
    { -58.7f,  -45.0f,  156.6f }, /* 21: shaft upper-mid */
    { -58.7f,  -95.0f,  156.6f }, /* 22: shaft lower-mid */
    { -59.5f, -140.2f,  157.5f }, /* 23: elevatorpit bottom / lever005 */
    /* 24..39: Lower Mine (pit -> corridor06 -> moblefloor -> bigminecar -> fallingrocks -> gearoom) */
    { -82.0f, -140.8f,  160.0f }, /* 24: elevatorpit floor */
    {-100.0f, -140.8f,  165.0f }, /* 25: minecorridor06 entrance */
    {-117.5f, -141.2f,  186.0f }, /* 26: minecorridor06 mid */
    {-106.4f, -143.3f,  209.3f }, /* 27: mobleflooroom / lever006 */
    { -93.0f, -143.3f,  213.5f }, /* 28: moblefloor center */
    { -75.5f, -142.8f,  225.5f }, /* 29: bigminecar / lever008 */
    { -67.0f, -142.8f,  265.0f }, /* 30: minecorridor07/08 S */
    { -67.0f, -142.8f,  338.0f }, /* 31: minecorridor08 NE */
    { -96.0f, -142.8f,  349.0f }, /* 32: minecorridor08 NW hairpin */
    {-104.0f, -142.5f,  322.0f }, /* 33: minecorridor08 W */
    { -58.0f, -135.2f,  275.0f }, /* 34: minecorridor08 E climb */
    { -10.5f, -135.3f,  296.5f }, /* 35: bigminecar arrival / lever010 */
    {  18.5f, -134.0f,  291.0f }, /* 36: fallingrocks bridge (Ctrl sneak!) */
    {  44.0f, -132.5f,  286.0f }, /* 37: gearoom entrance */
    {  60.7f, -132.1f,  281.4f }, /* 38: gear_door */
    {  66.1f, -132.6f,  281.7f }, /* 39: gear_reserve */
    /* 40..49: Central Hub -> Cable Car -> Exit (exitcorridor01 -> exitpit -> exitcorridor02 -> exitroom) */
    { -19.0f,    1.4f,    9.7f }, /* 40: exitcorridor01 E */
    { -35.2f,    6.6f,    5.5f }, /* 41: exitcorridor01 mid */
    { -48.5f,    8.8f,   -6.7f }, /* 42: exitcorridor01 W */
    { -56.5f,    8.4f,  -11.6f }, /* 43: gear01 / chairlift E / lever002 */
    { -75.0f,   10.5f,  -23.5f }, /* 44: chairlift mid-chasm */
    { -93.5f,    8.4f,  -32.5f }, /* 45: chairlift W / lever003 */
    {-108.0f,   12.6f,  -42.0f }, /* 46: exitcorridor02 E */
    {-121.0f,   14.6f,  -49.0f }, /* 47: exitcorridor02 W */
    {-147.8f,   18.7f,  -65.6f }, /* 48: exit_door */
    {-154.7f,   18.5f,  -64.0f }, /* 49: mine exit (bbox) */
};

#define MINE_NODE_COUNT ((int)(sizeof(g_mine_nodes) / sizeof(g_mine_nodes[0])))

static const uint8_t g_mine_edges[][2] = {
    /* Startroom -> Minecart #1 -> Central Hub */
    { 0, 1 }, { 1, 2 }, { 2, 3 }, { 3, 4 }, { 4, 5 }, { 5, 6 }, { 6, 7 }, { 7, 8 }, { 8, 9 }, { 9, 10 },
    /* Central Hub -> Mana Well */
    { 10, 11 }, { 11, 12 }, { 12, 13 },
    /* Central Hub -> Minecart #2 -> Elevator Pit Top */
    { 10, 14 }, { 14, 15 }, { 15, 16 }, { 16, 17 }, { 17, 18 }, { 18, 19 }, { 19, 20 },
    /* Elevator Shaft -> Lower Mine -> Gear Room */
    { 20, 21 }, { 21, 22 }, { 22, 23 }, { 23, 24 }, { 24, 25 }, { 25, 26 }, { 26, 27 },
    { 27, 28 }, { 28, 29 }, { 29, 30 }, { 30, 31 }, { 31, 32 }, { 32, 33 }, { 33, 34 },
    { 34, 35 }, { 35, 36 }, { 36, 37 }, { 37, 38 }, { 38, 39 },
    /* Central Hub -> Cable Car -> Exit Room */
    { 10, 40 }, { 40, 41 }, { 41, 42 }, { 42, 43 }, { 43, 44 }, { 44, 45 }, { 45, 46 },
    { 46, 47 }, { 47, 48 }, { 48, 49 },
};

#define MINE_EDGE_COUNT ((int)(sizeof(g_mine_edges) / sizeof(g_mine_edges[0])))

static float mine_node_dist(int a, int b) {
    float dx = g_mine_nodes[a].x - g_mine_nodes[b].x;
    float dy = g_mine_nodes[a].y - g_mine_nodes[b].y;
    float dz = g_mine_nodes[a].z - g_mine_nodes[b].z;
    return sqrtf(dx*dx + dy*dy + dz*dz);
}

static int mine_nearest_node(float x, float y, float z) {
    int best = 0;
    float best_d2 = 1e30f;
    for (int i = 0; i < MINE_NODE_COUNT; i++) {
        float dx = x - g_mine_nodes[i].x;
        float dy = (y - g_mine_nodes[i].y) * 3.0f; /* strongly separate upper & lower mine floors */
        float dz = z - g_mine_nodes[i].z;
        float d2 = dx*dx + dy*dy + dz*dz;
        if (d2 < best_d2) { best_d2 = d2; best = i; }
    }
    return best;
}

static bool mine_find_3d_waypoint(float px, float py, float pz,
                                  float tx, float ty, float tz,
                                  float *out_wx, float *out_wy, float *out_wz,
                                  float *out_path_dist, int *out_next_node) {
    int sn = mine_nearest_node(px, py, pz);
    int gn = mine_nearest_node(tx, ty, tz);

    if (sn == gn) {
        *out_wx = tx; *out_wy = ty; *out_wz = tz;
        float dx = tx - px, dy = ty - py, dz = tz - pz;
        if (out_path_dist) *out_path_dist = sqrtf(dx*dx + dy*dy + dz*dz);
        if (out_next_node) *out_next_node = gn;
        return true;
    }

    float dist[MINE_NODE_COUNT];
    int prev[MINE_NODE_COUNT];
    bool vis[MINE_NODE_COUNT];
    for (int i = 0; i < MINE_NODE_COUNT; i++) {
        dist[i] = 1e30f; prev[i] = -1; vis[i] = false;
    }
    dist[sn] = 0.0f;

    for (int it = 0; it < MINE_NODE_COUNT; it++) {
        int u = -1;
        float bd = 1e29f;
        for (int i = 0; i < MINE_NODE_COUNT; i++) {
            if (!vis[i] && dist[i] < bd) { bd = dist[i]; u = i; }
        }
        if (u < 0 || u == gn) break;
        vis[u] = true;
        for (int e = 0; e < MINE_EDGE_COUNT; e++) {
            int a = g_mine_edges[e][0], b = g_mine_edges[e][1];
            int v = (a == u) ? b : ((b == u) ? a : -1);
            if (v < 0 || vis[v]) continue;
            float w = mine_node_dist(u, v);
            if (dist[u] + w < dist[v]) {
                dist[v] = dist[u] + w;
                prev[v] = u;
            }
        }
    }
    if (prev[gn] < 0) return false;

    int path[MINE_NODE_COUNT] = {0};
    int plen = 0;
    for (int c = gn; c != -1 && plen < MINE_NODE_COUNT; c = prev[c]) path[plen++] = c;
    if (plen <= 0) return false;
    for (int a = 0, b = plen - 1; a < b; a++, b--) {
        int t = path[a]; path[a] = path[b]; path[b] = t;
    }

    /* Choose forward lookahead node so arrow never points backward at a node we just passed */
    int pick = 0;
    if (plen >= 2) {
        const MineNode *n0 = &g_mine_nodes[path[0]];
        const MineNode *n1 = &g_mine_nodes[path[1]];
        float sx = n1->x - n0->x, sy = n1->y - n0->y, sz = n1->z - n0->z;
        float ux = px - n0->x,    uy = py - n0->y,    uz = pz - n0->z;
        float d0 = sqrtf(ux*ux + uy*uy + uz*uz);
        float dot = ux*sx + uy*sy + uz*sz;
        if (d0 < 5.0f || dot > 0.0f) {
            pick = 1;
            /* If we are already close to path[1] too, look ahead to path[2] (or exact goal) */
            if (plen >= 3) {
                float dx1 = px - n1->x, dy1 = py - n1->y, dz1 = pz - n1->z;
                if (sqrtf(dx1*dx1 + dy1*dy1 + dz1*dz1) < 5.0f) pick = 2;
            }
        }
    }

    /* Compute remaining route distance from current position along the tunnel graph */
    float rem = 0.0f;
    {
        float dx = g_mine_nodes[path[pick]].x - px;
        float dy = g_mine_nodes[path[pick]].y - py;
        float dz = g_mine_nodes[path[pick]].z - pz;
        rem += sqrtf(dx*dx + dy*dy + dz*dz);
        for (int k = pick; k + 1 < plen; k++) rem += mine_node_dist(path[k], path[k + 1]);
        float gdx = tx - g_mine_nodes[gn].x;
        float gdy = ty - g_mine_nodes[gn].y;
        float gdz = tz - g_mine_nodes[gn].z;
        rem += sqrtf(gdx*gdx + gdy*gdy + gdz*gdz);
    }

    /* If aiming at the final graph node and we're close to it, point directly at the exact entity */
    if (pick == plen - 1) {
        *out_wx = tx; *out_wy = ty; *out_wz = tz;
    } else {
        *out_wx = g_mine_nodes[path[pick]].x;
        *out_wy = g_mine_nodes[path[pick]].y;
        *out_wz = g_mine_nodes[path[pick]].z;
    }
    if (out_path_dist) *out_path_dist = rem;
    if (out_next_node) *out_next_node = path[pick];
    return true;
}

/* ==========================================================================
 * Stage 8 Exact Cooperative Bridge-Puzzle Solver (bridges.glw)
 *
 * Linear chain of 8 platforms connected by 1 portal bridge + 3 opposed toggle sets:
 *   0:START ==(bridge1)== 1:T1 --(S1=1)-- 2:T2 --(S2=1)-- 3:T3 --(S3=1)-- 4:T4
 *                             --(S3=0)-- 5:T5 --(S2=0)-- 6:T6 --(S1=0)-- 7:EXIT
 * Levers:
 *   T1: lever (S1), T2: lever001 (S2), T3: lever002 (S3),
 *   T5: lever004 (S3), T6: lever005 (S2), EXIT: lever006 (S1).
 *
 * Precomputes exact optimal real-control policy (1/2/3 single hero or 4 all-3)
 * across all 8^3 * 2^3 * 3 = 12,288 states via backward binary-heap Dijkstra
 * (runs once in <1 ms; guarantees minimum 12 lever pulls and 0 deadlocks from
 * ANY live hero/bridge configuration).
 * ========================================================================== */

#define S8_STATES (8 * 8 * 8 * 8 * 3) /* 12288 */

enum {
    S8_ACT_DONE     = 0,
    S8_ACT_MOVE_ALL = 1,
    S8_ACT_MOVE_ONE = 2,
    S8_ACT_PULL     = 3,
};

static bool     g_s8_ready = false;
static uint16_t g_s8_dist[S8_STATES];
static uint8_t  g_s8_pulls[S8_STATES];
static uint8_t  g_s8_act_type[S8_STATES];
static uint8_t  g_s8_act_hero[S8_STATES];
static uint8_t  g_s8_act_node[S8_STATES];
static uint16_t g_s8_next_st[S8_STATES];

static int g_s8_heap_st[S8_STATES * 4];
static int g_s8_heap_cost[S8_STATES * 4];

static const char *const k_s8_node_name_en[8] = {
    "Start", "Tower 1", "Tower 2", "Tower 3", "Tower 4", "Tower 5", "Tower 6", "Exit"
};
static const char *const k_s8_node_name_pt[8] = {
    "Início", "Torre 1", "Torre 2", "Torre 3", "Torre 4", "Torre 5", "Torre 6", "Saída"
};
static const char *const k_s8_node_short_en[8] = {
    "ST", "T1", "T2", "T3", "T4", "T5", "T6", "EX"
};
static const char *const k_s8_node_short_pt[8] = {
    "IN", "T1", "T2", "T3", "T4", "T5", "T6", "SA"
};
static inline const char *s8_node_name(int idx) {
    return g_vog_cfg.tips_en ? k_s8_node_name_en[idx] : k_s8_node_name_pt[idx];
}
static inline const char *s8_node_short(int idx) {
    return g_vog_cfg.tips_en ? k_s8_node_short_en[idx] : k_s8_node_short_pt[idx];
}
/* Node -> bridge set index (0..2) or -1 if no lever on that node */
static const int k_s8_lever_set[8] = { -1, 0, 1, 2, -1, 2, 1, 0 };
/* Node -> human lever number 1..6 */
static const int k_s8_lever_num[8] = {  0, 1, 2, 3,  0, 4, 5, 6 };
static const char *const k_s8_lever_ent[8] = {
    NULL, "lever", "lever001", "lever002", NULL, "lever004", "lever005", "lever006"
};
static const char *const k_s8_hero_name[3] = { "Petru", "Ecaterina", "Teodor" };

static const float k_s8_node_pos[8][3] = {
    {   0.0f, 2.2f, -31.0f }, /* 0: START (near bridge1 entrance) */
    {   0.0f, 2.2f,   5.0f }, /* 1: T1 */
    {   0.0f, 2.2f,  41.2f }, /* 2: T2 */
    {   0.0f, 2.2f,  77.5f }, /* 3: T3 */
    { -36.2f, 2.2f,  77.5f }, /* 4: T4 */
    { -36.2f, 2.2f,  41.2f }, /* 5: T5 */
    { -36.3f, 2.2f,   5.2f }, /* 6: T6 */
    { -74.0f, 2.2f,   4.6f }, /* 7: EXIT landing (beside Lever 6, safely off bridge) */
};

static inline int s8_encode(int p0, int p1, int p2, int s1, int s2, int s3, int lh) {
    return (((((p0 * 8 + p1) * 8 + p2) * 2 + s1) * 2 + s2) * 2 + s3) * 3 + lh;
}

static inline bool s8_can_walk(int u, int v, int s1, int s2, int s3) {
    int diff = u - v;
    if (diff != 1 && diff != -1) return false;
    int lo = (u < v) ? u : v;
    switch (lo) {
    case 0: return true;
    case 1: return s1 == 1;
    case 2: return s2 == 1;
    case 3: return s3 == 1;
    case 4: return s3 == 0;
    case 5: return s2 == 0;
    case 6: return s1 == 0;
    default: return false;
    }
}

/* Bridge set index (0..2) controlling edge (lo, lo+1), or -1 for bridge1 (0-1) */
static inline int s8_edge_set(int lo) {
    switch (lo) {
    case 1: case 6: return 0; /* bridge_set1 */
    case 2: case 5: return 1; /* bridge_set2 */
    case 3: case 4: return 2; /* bridge_set3 */
    default: return -1;
    }
}

static void s8_heap_push(int *hsz, int st, int cost) {
    int i = (*hsz)++;
    g_s8_heap_st[i] = st;
    g_s8_heap_cost[i] = cost;
    while (i > 0) {
        int par = (i - 1) >> 1;
        if (g_s8_heap_cost[par] <= g_s8_heap_cost[i]) break;
        int ts = g_s8_heap_st[par], tc = g_s8_heap_cost[par];
        g_s8_heap_st[par] = g_s8_heap_st[i]; g_s8_heap_cost[par] = g_s8_heap_cost[i];
        g_s8_heap_st[i] = ts;                g_s8_heap_cost[i] = tc;
        i = par;
    }
}

static int s8_heap_pop(int *hsz, int *out_cost) {
    int top_st = g_s8_heap_st[0];
    if (out_cost) *out_cost = g_s8_heap_cost[0];
    int n = --(*hsz);
    g_s8_heap_st[0] = g_s8_heap_st[n];
    g_s8_heap_cost[0] = g_s8_heap_cost[n];
    int i = 0;
    for (;;) {
        int l = i * 2 + 1, r = l + 1, sm = i;
        if (l < n && g_s8_heap_cost[l] < g_s8_heap_cost[sm]) sm = l;
        if (r < n && g_s8_heap_cost[r] < g_s8_heap_cost[sm]) sm = r;
        if (sm == i) break;
        int ts = g_s8_heap_st[i], tc = g_s8_heap_cost[i];
        g_s8_heap_st[i] = g_s8_heap_st[sm]; g_s8_heap_cost[i] = g_s8_heap_cost[sm];
        g_s8_heap_st[sm] = ts;              g_s8_heap_cost[sm] = tc;
        i = sm;
    }
    return top_st;
}

static void s8_init_solver(void) {
    if (g_s8_ready) return;
    for (int i = 0; i < S8_STATES; i++) {
        g_s8_dist[i] = 0xFFFFu;
        g_s8_pulls[i] = 0;
        g_s8_act_type[i] = S8_ACT_DONE;
        g_s8_act_hero[i] = 0;
        g_s8_act_node[i] = 7;
        g_s8_next_st[i] = (uint16_t)i;
    }

    int hsz = 0;
    for (int s1 = 0; s1 < 2; s1++) {
        for (int s2 = 0; s2 < 2; s2++) {
            for (int s3 = 0; s3 < 2; s3++) {
                for (int lh = 0; lh < 3; lh++) {
                    int st = s8_encode(7, 7, 7, s1, s2, s3, lh);
                    g_s8_dist[st] = 0;
                    g_s8_pulls[st] = 0;
                    s8_heap_push(&hsz, st, 0);
                }
            }
        }
    }

    while (hsz > 0) {
        int d = 0;
        int st = s8_heap_pop(&hsz, &d);
        if (d > (int)g_s8_dist[st]) continue;

        int tmp = st;
        int cur_lh = tmp % 3; tmp /= 3;
        int s3     = tmp % 2; tmp /= 2;
        int s2     = tmp % 2; tmp /= 2;
        int s1     = tmp % 2; tmp /= 2;
        int p2     = tmp % 8; tmp /= 8;
        int p1     = tmp % 8; tmp /= 8;
        int p0     = tmp % 8;
        int ps[3] = { p0, p1, p2 };

        /* 1. Reverse of MOVE_ALL (key 4: all 3 co-located heroes walked u -> v together) */
        if (p0 == p1 && p1 == p2) {
            int v = p0;
            for (int dir = -1; dir <= 1; dir += 2) {
                int u = v + dir;
                if (u < 0 || u > 7 || !s8_can_walk(u, v, s1, s2, s3)) continue;
                int nd = d + 11;
                for (int prev_lh = 0; prev_lh < 3; prev_lh++) {
                    int pst = s8_encode(u, u, u, s1, s2, s3, prev_lh);
                    if (nd < (int)g_s8_dist[pst]) {
                        g_s8_dist[pst]     = (uint16_t)nd;
                        g_s8_pulls[pst]    = g_s8_pulls[st];
                        g_s8_act_type[pst] = S8_ACT_MOVE_ALL;
                        g_s8_act_hero[pst] = (uint8_t)cur_lh;
                        g_s8_act_node[pst] = (uint8_t)v;
                        g_s8_next_st[pst]  = (uint16_t)st;
                        s8_heap_push(&hsz, pst, nd);
                    }
                }
            }
        }

        /* 2. Reverse of MOVE_ONE (hero cur_lh walked u -> v) */
        {
            int v = ps[cur_lh];
            for (int dir = -1; dir <= 1; dir += 2) {
                int u = v + dir;
                if (u < 0 || u > 7 || !s8_can_walk(u, v, s1, s2, s3)) continue;
                int nps[3] = { p0, p1, p2 };
                nps[cur_lh] = u;
                for (int prev_lh = 0; prev_lh < 3; prev_lh++) {
                    int sw = (prev_lh == cur_lh) ? 0 : 15;
                    int nd = d + 10 + sw;
                    int pst = s8_encode(nps[0], nps[1], nps[2], s1, s2, s3, prev_lh);
                    if (nd < (int)g_s8_dist[pst]) {
                        g_s8_dist[pst]     = (uint16_t)nd;
                        g_s8_pulls[pst]    = g_s8_pulls[st];
                        g_s8_act_type[pst] = S8_ACT_MOVE_ONE;
                        g_s8_act_hero[pst] = (uint8_t)cur_lh;
                        g_s8_act_node[pst] = (uint8_t)v;
                        g_s8_next_st[pst]  = (uint16_t)st;
                        s8_heap_push(&hsz, pst, nd);
                    }
                }
            }
        }

        /* 3. Reverse of PULL lever by hero cur_lh on node ps[cur_lh] */
        {
            int node = ps[cur_lh];
            int si = k_s8_lever_set[node];
            if (si >= 0) {
                int ns1 = s1 ^ (si == 0 ? 1 : 0);
                int ns2 = s2 ^ (si == 1 ? 1 : 0);
                int ns3 = s3 ^ (si == 2 ? 1 : 0);
                for (int prev_lh = 0; prev_lh < 3; prev_lh++) {
                    int sw = (prev_lh == cur_lh) ? 0 : 15;
                    int nd = d + 200 + sw;
                    int pst = s8_encode(p0, p1, p2, ns1, ns2, ns3, prev_lh);
                    if (nd < (int)g_s8_dist[pst]) {
                        g_s8_dist[pst]     = (uint16_t)nd;
                        g_s8_pulls[pst]    = (uint8_t)(g_s8_pulls[st] + 1);
                        g_s8_act_type[pst] = S8_ACT_PULL;
                        g_s8_act_hero[pst] = (uint8_t)cur_lh;
                        g_s8_act_node[pst] = (uint8_t)node;
                        g_s8_next_st[pst]  = (uint16_t)st;
                        s8_heap_push(&hsz, pst, nd);
                    }
                }
            }
        }
    }
    g_s8_ready = true;
}

/* Classify hero world position (x,z) into either a safe solid platform (on_bridge=false)
 * or an active bridge span between adjacent nodes (bridge_lo, bridge_lo+1). */
static void s8_classify_hero(struct _tavatar *av, int *out_node, bool *out_on_bridge, int *out_bridge_lo) {
    *out_node = 0;
    *out_on_bridge = false;
    *out_bridge_lo = -1;
    if (!av || av->entity <= 0 || av->is_dead != 0) return;

    float x, y, z;
    vog_entity_world_pos(av->entity, &x, &y, &z);
    (void)y;

    /* Solid island / tower bounding checks (strictly off every moving iron bridge!) */
    if (z <= -29.0f) { *out_node = 0; return; }
    if (x <= -70.5f) { *out_node = 7; return; }
    for (int n = 1; n <= 6; n++) {
        if (fabsf(x - k_s8_node_pos[n][0]) <= 3.8f && fabsf(z - k_s8_node_pos[n][2]) <= 3.8f) {
            *out_node = n;
            return;
        }
    }

    /* Hero is currently standing on one of the 7 bridges! */
    *out_on_bridge = true;
    int lo = 0;
    if (x > -18.0f) {
        if (z < 5.0f)        lo = 0; /* bridge1: START <-> T1 */
        else if (z < 41.2f)  lo = 1; /* bridge2: T1 <-> T2 */
        else                 lo = 2; /* bridge2001: T2 <-> T3 */
    } else if (z > 60.0f) {
        lo = 3;                      /* bridge2003: T3 <-> T4 */
    } else if (x > -48.0f) {
        if (z >= 41.2f)      lo = 4; /* bridge2002: T4 <-> T5 */
        else                 lo = 5; /* bridge2004: T5 <-> T6 */
    } else {
        lo = 6;                      /* bridge1001: T6 <-> EXIT */
    }
    *out_bridge_lo = lo;

    /* Snap discrete solver node to closer endpoint of this bridge */
    float d0 = (x - k_s8_node_pos[lo][0]) * (x - k_s8_node_pos[lo][0])
             + (z - k_s8_node_pos[lo][2]) * (z - k_s8_node_pos[lo][2]);
    float d1 = (x - k_s8_node_pos[lo + 1][0]) * (x - k_s8_node_pos[lo + 1][0])
             + (z - k_s8_node_pos[lo + 1][2]) * (z - k_s8_node_pos[lo + 1][2]);
    *out_node = (d1 < d0) ? (lo + 1) : lo;
}

static void s8_format_lever_plan(int start_st, char *out, size_t out_sz) {
    int pulls = g_s8_pulls[start_st];
    if (pulls <= 0) {
        snprintf(out, out_sz, "%s",
                 ar_tr("Plano: Pontes alinhadas! Leve TODOS OS 3 heróis até a Saída da Sala do Trono (defenda com Teodor 3+BD)",
                       "Plan: All bridges aligned! Bring ALL 3 heroes across to the Throne Hall Exit (block Bat Demon with Teodor 3+RMB)"));
        return;
    }
    int pos = snprintf(out, out_sz,
                       g_vog_cfg.tips_en ? "Levers (%d left):" : "Alavancas (%d rest.):", pulls);
    int cur = start_st;
    int shown = 0;
    for (int step = 0; step < 64 && g_s8_act_type[cur] != S8_ACT_DONE; step++) {
        if (g_s8_act_type[cur] == S8_ACT_PULL) {
            int n = g_s8_act_node[cur];
            const char *sep = (shown == 0) ? " " : "->";
            if (pos > 0 && (size_t)pos + 16 < out_sz) {
                pos += snprintf(out + pos, out_sz - (size_t)pos,
                                g_vog_cfg.tips_en ? "%sL%d(%s)" : "%sA%d(%s)",
                                sep, k_s8_lever_num[n], s8_node_short(n));
                shown++;
            } else {
                break;
            }
        }
        cur = g_s8_next_st[cur];
    }
}

/* ==========================================================================
 * Live World Inspection Helpers
 * ========================================================================== */

static struct _tavatar *get_selected_avatar(void) {
    if (!_vg_game || !_vg_game->local_player) return NULL;
    struct _tavatar *fallback = NULL;
    for (int i = 0; i < _vg_game->local_player->avatar_count && i < 4; i++) {
        struct _tavatar *av = _vg_game->local_player->avatars[i];
        if (!av || av->entity <= 0) continue;
        if (av->selected != 0) return av;
        if (!fallback && av->is_dead == 0) fallback = av;
    }
    return fallback ? fallback : _vg_game->local_player->avatars[0];
}

static struct _tavatar *get_player_hero(int avatar_class) {
    if (!_vg_game || !_vg_game->local_player) return NULL;
    for (int i = 0; i < _vg_game->local_player->avatar_count && i < 4; i++) {
        struct _tavatar *av = _vg_game->local_player->avatars[i];
        if (av && av->avatar_class == avatar_class) return av;
    }
    return NULL;
}

static bool party_has_item(int item_id) {
    if (!_vg_game || !_vg_game->local_player) return false;
    if (item_id == 1) {
        struct _tavatar *t = get_player_hero(3);
        return t && t->has_shield != 0;
    }
    if (item_id == 2) {
        struct _tavatar *p = get_player_hero(1);
        return p && p->has_crossbow != 0;
    }
    for (int i = 0; i < _vg_game->local_player->avatar_count && i < 4; i++) {
        struct _tavatar *av = _vg_game->local_player->avatars[i];
        if (!av) continue;
        for (int s = 0; s < 3; s++) {
            if (av->items[s] == item_id) return true;
        }
    }
    return false;
}

static struct _tgentity *find_gent_ci(struct _tglworld *w, const char *name) {
    if (!w || !name) return NULL;
    for (struct _tgentity *ge = w->entities; ge; ge = ge->next_entity) {
        if (strcasecmp(vog_str_cstr(ge->name), name) == 0) return ge;
    }
    return NULL;
}

static struct _tgentity *find_gent_by_targetname_ci(struct _tglworld *w, const char *tname) {
    if (!w || !tname) return NULL;
    for (struct _tgentity *ge = w->entities; ge; ge = ge->next_entity) {
        if (ge->user_data && strcasecmp(vog_str_cstr(ge->user_data->target_name), tname) == 0) {
            return ge;
        }
    }
    return NULL;
}

static bool gent_pos(struct _tgentity *ge, float *ox, float *oy, float *oz) {
    if (!ge || ge->entity <= 0) return false;
    vog_entity_world_pos(ge->entity, ox, oy, oz);
    return true;
}

static float dist3(float ax, float ay, float az, float bx, float by, float bz) {
    float dx = ax - bx, dy = ay - by, dz = az - bz;
    return sqrtf(dx*dx + dy*dy + dz*dz);
}

static bool is_breakable_door_closed(struct _tgentity *ge) {
    if (!ge || !ge->user_data || ge->entity <= 0) return false;
    if (ge->user_data->killed != 0) return false;
    if (ge->anim_playing != 0 || ge->anim_time > 0.05f) return false;
    if (ge->user_data->health <= 0.0f) return false;
    return true;
}

static struct _tgentity *find_nearest_class(struct _tglworld *w, int class_id, float px, float py, float pz) {
    struct _tgentity *best = NULL;
    float best_d = 1e30f;
    for (struct _tgentity *ge = w->entities; ge; ge = ge->next_entity) {
        if (!ge->user_data || ge->user_data->class_id != class_id || ge->user_data->killed != 0) continue;
        float x, y, z;
        if (!gent_pos(ge, &x, &y, &z)) continue;
        float d = dist3(px, py, pz, x, y, z);
        if (d < best_d) { best_d = d; best = ge; }
    }
    return best;
}

static struct _tgentity *find_nearest_mana_fountain(struct _tglworld *w, int req_type, float px, float py, float pz) {
    struct _tgentity *best = NULL;
    float best_d = 1e30f;
    for (struct _tgentity *ge = w->entities; ge; ge = ge->next_entity) {
        if (!ge->user_data || ge->user_data->class_id != 5 || !ge->user_data->mana_fountain) continue;
        struct _ttmana_fountain *mf = ge->user_data->mana_fountain;
        if (req_type >= 0 && mf->fountain_type != req_type) continue;
        if (mf->fountain_type != 0 && mf->active == 0) continue;
        if (mf->amount <= 1.0f && mf->fountain_type == 0) continue;
        float x, y, z;
        if (!gent_pos(ge, &x, &y, &z)) continue;
        float d = dist3(px, py, pz, x, y, z);
        if (d < best_d) { best_d = d; best = ge; }
    }
    return best;
}

static int count_heroes_in_exit(struct _tgentity *exit_ge) {
    if (!exit_ge || !_vg_game || !_vg_game->local_player) return 0;
    int inside = 0;
    for (int i = 0; i < _vg_game->local_player->avatar_count && i < 4; i++) {
        struct _tavatar *av = _vg_game->local_player->avatars[i];
        if (!av || av->entity <= 0) continue;
        float ax, ay, az;
        vog_entity_world_pos(av->entity, &ax, &ay, &az);
        if (_fgentityspheretest(exit_ge, ax, ay, az, av->radius) != 0) inside++;
    }
    return inside;
}

static void set_pos_target(ArrowTarget *out, float tx, float ty, float tz, ArrowKind kind,
                           int step_cur, int step_total,
                           const char *label, const char *hint, const char *plan) {
    out->valid = true;
    out->tx = tx; out->ty = ty; out->tz = tz;
    out->kind = kind;
    out->step_cur = step_cur;
    out->step_total = step_total;
    snprintf(out->label, sizeof(out->label), "%s", label);
    snprintf(out->hint, sizeof(out->hint), "%s", hint ? hint : "");
    snprintf(out->plan, sizeof(out->plan), "%s", plan ? plan : "");
}

static void set_target(ArrowTarget *out, struct _tgentity *ge, ArrowKind kind,
                       int step_cur, int step_total,
                       const char *label, const char *hint, const char *plan) {
    if (!ge || !gent_pos(ge, &out->tx, &out->ty, &out->tz)) return;
    out->valid = true;
    out->kind = kind;
    out->step_cur = step_cur;
    out->step_total = step_total;
    snprintf(out->label, sizeof(out->label), "%s", label);
    snprintf(out->hint, sizeof(out->hint), "%s", hint ? hint : "");
    snprintf(out->plan, sizeof(out->plan), "%s", plan ? plan : "");
}

static void set_exit_target(ArrowTarget *out, struct _tgentity *exit_ge,
                            int step_cur, int step_total,
                            const char *base_name, const char *hint, const char *plan) {
    if (!exit_ge || !gent_pos(exit_ge, &out->tx, &out->ty, &out->tz)) return;
    int inside = count_heroes_in_exit(exit_ge);
    out->valid = true;
    out->kind = ARROW_EXIT;
    out->step_cur = step_cur;
    out->step_total = step_total;
    if (inside > 0 && inside < 3) {
        snprintf(out->label, sizeof(out->label),
                 g_vog_cfg.tips_en ? "%s (%d/3 HEROES)" : "%s (%d/3 HERÓIS)", base_name, inside);
    } else {
        snprintf(out->label, sizeof(out->label),
                 g_vog_cfg.tips_en ? "%s (ALL 3)" : "%s (TODOS OS 3)", base_name);
    }
    snprintf(out->hint, sizeof(out->hint), "%s", hint ? hint : "");
    snprintf(out->plan, sizeof(out->plan), "%s", plan ? plan : "");
}

/* ==========================================================================
 * Stage-Aware Objective Resolver (Stages 1..10 + Generic Fallback)
 * ========================================================================== */

static bool resolve_objective_target(ArrowTarget *out) {
    memset(out, 0, sizeof(*out));
    if (!_vg_game || !_vg_game->world || !_vg_game->local_player) return false;
    struct _tglworld *w = _vg_game->world;
    struct _tavatar *sel = get_selected_avatar();
    if (!sel || sel->entity <= 0) return false;

    float px, py, pz;
    vog_entity_world_pos(sel->entity, &px, &py, &pz);

    struct _tavatar *petru     = get_player_hero(1);
    struct _tavatar *ecaterina = get_player_hero(2);
    struct _tavatar *teodor    = get_player_hero(3);
    int lvl = _vg_game->current_level;

    ArrowTarget tgt;
    memset(&tgt, 0, sizeof(tgt));

    /* --- Stage 1: Arrumando as malas (city.glw) --- */
    if (lvl == 1) {
        const char *plan1 = ar_tr(
            "Plano: Carregue a mana da Ecaterina -> quebre a porta do moinho -> suba Teodor e Petru (Escudo/Besta) -> Casa de Viagem (os 3)",
            "Plan: Charge Ecaterina's mana -> blast windmill door -> lift Teodor & Petru for Shield/Crossbow -> Travel House (all 3)");
        struct _tgentity *milldoor = find_gent_ci(w, "milldoor");
        struct _tgentity *dooropen = find_gent_by_targetname_ci(w, "dooropen");
        bool door_closed = is_breakable_door_closed(milldoor) && (!dooropen || dooropen->user_data->killed == 0);
        if (door_closed) {
            /* Mana bolt costs 20.0 mana (14_avatars.c:287) -> send Ecaterina to Mana Well first! */
            if (ecaterina && ecaterina->mana < 20.0f) {
                struct _tgentity *mf = find_nearest_mana_fountain(w, 0, px, py, pz);
                if (mf) {
                    const char *lbl = (sel == ecaterina)
                        ? ar_tr("FONTE DE MANA (Absorver Magia)", "MANA WELL (Absorb Magic)")
                        : ar_tr("FONTE DE MANA (Use a Ecaterina)", "MANA WELL (Use Ecaterina)");
                    const char *hnt = (sel == ecaterina)
                        ? ar_tr("Fique dentro da fonte brilhante até a Ecaterina absorver pelo menos 20 de mana",
                                "Stand inside the glowing well until Ecaterina absorbs at least 20 mana")
                        : ar_tr("Troque para a Ecaterina (tecla 2) e fique na fonte brilhante até ter 20+ de mana",
                                "Switch to Ecaterina (key 2) and stand in the glowing well until she absorbs 20+ mana");
                    set_target(&tgt, mf, ARROW_ACTION, 1, 4, lbl, hnt, plan1);
                }
            }
            if (!tgt.valid) {
                const char *lbl = (sel == ecaterina)
                    ? ar_tr("PORTA DO MOINHO (Botão Direito)", "MILL DOOR (Right-Click Magic)")
                    : ar_tr("PORTA DO MOINHO (Use a Ecaterina)", "MILL DOOR (Use Ecaterina)");
                const char *hnt = ar_tr(
                    "Com a Ecaterina (tecla 2), clique com o BOTÃO DIREITO na porta do moinho para explodi-la",
                    "With Ecaterina (key 2), RIGHT-CLICK the locked windmill door to blast it open");
                set_target(&tgt, milldoor, ARROW_ACTION, 2, 4, lbl, hnt, plan1);
            }
        } else {
            bool need_shield = !(teodor && teodor->has_shield != 0);
            bool need_xbow   = !(petru && petru->has_crossbow != 0);
            if (need_shield || need_xbow) {
                struct _tgentity *elev = find_gent_ci(w, "elevator");
                struct _tgentity *lever = find_gent_ci(w, "unnamed");
                if (elev && lever && py < 22.0f) {
                    float ex, ey, ez;
                    if (gent_pos(elev, &ex, &ey, &ez) && ey < 22.0f) {
                        bool sel_on_elev = (hypotf(px - ex, pz - ez) < 3.5f);
                        bool other_on_elev = false;
                        for (int i = 0; i < 3; i++) {
                            struct _tavatar *av = _vg_game->local_player->avatars[i];
                            if (!av || av == sel || av->entity <= 0) continue;
                            float ax, ay, az;
                            vog_entity_world_pos(av->entity, &ax, &ay, &az);
                            if (ay < 22.0f && hypotf(ax - ex, az - ez) < 3.5f) other_on_elev = true;
                        }
                        if (other_on_elev && !sel_on_elev) {
                            set_target(&tgt, lever, ARROW_ACTION, 3, 4,
                                       ar_tr("ALAVANCA DO ELEVADOR", "ELEVATOR LEVER"),
                                       ar_tr("Aproxime-se da alavanca do moinho e clique com o BOTÃO ESQUERDO para subir seu aliado",
                                             "Walk close to the windmill lever and LEFT-CLICK it to lift your teammate upstairs"),
                                       plan1);
                        }
                    }
                }
                if (!tgt.valid) {
                    struct _tgentity *sh = find_gent_ci(w, "unnamed001");
                    struct _tgentity *cb = find_gent_ci(w, "unnamed002");
                    if (need_shield && (!need_xbow || sel->avatar_class == 3)) {
                        set_target(&tgt, sh, ARROW_ITEM, 3, 4,
                                   ar_tr("ESCUDO (Teodor)", "SHIELD (Teodor)"),
                                   ar_tr("Coloque Teodor (3) no elevador, puxe a alavanca com outro herói (BE) e pegue o Escudo",
                                         "Stand Teodor (3) on the elevator while another hero LEFT-CLICKs the lever, then grab the Shield"),
                                   plan1);
                    } else if (need_xbow) {
                        set_target(&tgt, cb, ARROW_ITEM, 3, 4,
                                   ar_tr("BESTA (Petru)", "CROSSBOW (Petru)"),
                                   ar_tr("Coloque Petru (1) no elevador, puxe a alavanca com outro herói (BE) e pegue a Besta",
                                         "Stand Petru (1) on the elevator while another hero LEFT-CLICKs the lever, then grab the Crossbow"),
                                   plan1);
                    } else if (need_shield) {
                        set_target(&tgt, sh, ARROW_ITEM, 3, 4,
                                   ar_tr("ESCUDO (Teodor)", "SHIELD (Teodor)"),
                                   ar_tr("Coloque Teodor (3) no elevador, puxe a alavanca com outro herói (BE) e pegue o Escudo",
                                         "Stand Teodor (3) on the elevator while another hero LEFT-CLICKs the lever, then grab the Shield"),
                                   plan1);
                    }
                }
            } else {
                struct _tgentity *ex = find_nearest_class(w, 11, px, py, pz);
                set_exit_target(&tgt, ex, 4, 4,
                                ar_tr("CASA DE VIAGEM", "TRAVEL HOUSE"),
                                ar_tr("Atravesse a ponte e leve TODOS OS 3 heróis para a Casa de Viagem (tecla 4 seleciona todos)",
                                      "Cross the bridge and bring ALL 3 heroes into the Travel House (press 4 to select all)"),
                                plan1);
            }
        }
    }
    /* --- Stage 2: Jardim da Perdicao (forest.glw) --- */
    else if (lvl == 2) {
        const char *plan2 = ar_tr(
            "Plano: Siga a seta nos corredores (segure Ctrl para passar silencioso pelas Árvores Mágicas!) até a saída com os 3",
            "Plan: Follow the corridor arrow (hold Ctrl to sneak silently past Magic Trees!) and bring ALL 3 heroes to the exit");
        bool near_tree = false;
        for (struct _tgentity *ge = w->entities; ge; ge = ge->next_entity) {
            if (ge->user_data && ge->user_data->class_id == 16) {
                float tx, ty, tz;
                if (gent_pos(ge, &tx, &ty, &tz) && dist3(px, py, pz, tx, ty, tz) < 12.0f) {
                    near_tree = true;
                    break;
                }
            }
        }
        const char *hnt2 = near_tree
            ? ar_tr("ÁRVORE MÁGICA PERTO! Segure Ctrl (andar devagar) ao clicar para passar sem acordá-la - correr ou pular acorda ela!",
                    "MAGIC TREE NEARBY! Hold Ctrl (turtle sneak) while clicking to walk past silently - normal steps/jumps wake it!")
            : ar_tr("Segure Ctrl nas Árvores Mágicas; defenda plantas com Teodor (3+BD), atire com Petru (1+BD), cure com Ecaterina (2+BD)",
                    "Hold Ctrl (sneak) past Magic Trees; block plants with Teodor (3+RMB), shoot with Petru (1+RMB), heal allies with Ecaterina (2+RMB)");
        struct _tgentity *ex = find_nearest_class(w, 11, px, py, pz);
        set_exit_target(&tgt, ex, 1, 1, ar_tr("SAÍDA DO LABIRINTO", "MAZE EXIT"), hnt2, plan2);
    }
    /* --- Stage 3: Rio Bravo (river.glw) --- */
    else if (lvl == 3) {
        const char *plan3 = ar_tr(
            "Plano: Atravesse os troncos do rio -> ignore a entrada bloqueada -> exploda a porta real da mina (Ecaterina) -> entre (os 3)",
            "Plan: Cross floating river logs -> skip fake blocked entrance -> blast real mine door (Ecaterina) -> enter (all 3)");
        struct _tgentity *minedoor = find_gent_ci(w, "minedoor");
        if (is_breakable_door_closed(minedoor)) {
            if (ecaterina && ecaterina->mana < 20.0f) {
                struct _tgentity *mf = find_nearest_mana_fountain(w, 0, px, py, pz);
                if (mf) {
                    const char *lbl = (sel == ecaterina)
                        ? ar_tr("FONTE DE MANA (Absorver Magia)", "MANA WELL (Absorb Magic)")
                        : ar_tr("FONTE DE MANA (Use a Ecaterina)", "MANA WELL (Use Ecaterina)");
                    set_target(&tgt, mf, ARROW_ACTION, 1, 3, lbl,
                               ar_tr("Leve a Ecaterina (tecla 2) à Fonte de Mana até ter 20+ de mana para abrir a porta da mina",
                                     "Send Ecaterina (key 2) into the Mana Well until she has 20+ mana for the mine door"),
                               plan3);
                }
            }
            if (!tgt.valid) {
                set_target(&tgt, minedoor, ARROW_ACTION, 2, 3,
                           ar_tr("PORTA DA MINA (Magia da Ecaterina)", "MINE DOOR (Ecaterina Magic)"),
                           ar_tr("Pule os troncos no rio (ignore a entrada falsa) e clique com o BOTÃO DIREITO nesta porta com a Ecaterina (2)",
                                 "Hop the floating logs (skip the blocked fake entrance) and RIGHT-CLICK this real door with Ecaterina (2)"),
                           plan3);
            }
        } else {
            struct _tgentity *ex = find_nearest_class(w, 11, px, py, pz);
            set_exit_target(&tgt, ex, 3, 3,
                            ar_tr("ENTRADA DA MINA", "MINE ENTRANCE"),
                            ar_tr("Leve TODOS OS 3 heróis para dentro da entrada secundária da mina (tecla 4 seleciona todos)",
                                  "Bring ALL 3 heroes into the open secondary mine entrance (press 4 to move all)"),
                            plan3);
        }
    }
    /* --- Stage 4: Mina Abandonada (mine.glw) --- */
    else if (lvl == 4) {
        const char *plan4 = ar_tr(
            "Plano: Carrinhos -> Teodor desce o poço (escudo) e sobe elevador p/ Ecaterina -> ponte e carrão -> Ctrl pedras -> Engrenagem -> Teleférico",
            "Plan: Carts -> Teodor shield-drop down pit & lift Ecaterina -> bridge & big cart -> Ctrl-sneak rocks -> Gear -> Cable Car -> Exit");
        struct _tgentity *gearfit = find_gent_ci(w, "gear01");
        struct _tgentity *elev    = find_gent_ci(w, "elevator");
        struct _tgentity *lev5    = find_gent_ci(w, "lever005");
        bool gear_locked = (gearfit && gearfit->user_data && gearfit->user_data->func_keyfit &&
                            gearfit->user_data->func_keyfit->locked != 0);
        bool in_lower = (py < -60.0f);
        float ec_x = px, ec_y = py, ec_z = pz;
        if (ecaterina && ecaterina->entity > 0) vog_entity_world_pos(ecaterina->entity, &ec_x, &ec_y, &ec_z);
        bool ec_lower = (ec_y < -60.0f);
        float el_x = 0, el_y = -136.8f, el_z = 0;
        bool elev_down = (elev && gent_pos(elev, &el_x, &el_y, &el_z) && el_y < -70.0f);

        if (gear_locked) {
            if (party_has_item(3)) {
                const char *hnt = in_lower
                    ? ar_tr("Volte pelas pedras (segure Ctrl!), Carrão e ponte, depois suba o Elevador até o Teleférico",
                            "Return across rocks (hold Ctrl!), Big Cart & bridge, then ride the Elevator UP to the Cable Car")
                    : ar_tr("Volte pelo túnel superior até o Centro, suba a Oeste pelo corredor da saída e encaixe a Engrenagem",
                            "Return through the upper tunnel to Central Hub, climb West up exit corridor & fit the Spare Gear");
                set_target(&tgt, gearfit, ARROW_ITEM, 3, 5,
                           ar_tr("ENCAIXAR ENGRENAGEM (Teleférico)", "FIT GEAR (Cable Car)"), hnt, plan4);
            } else {
                struct _tgentity *gdoor = find_gent_ci(w, "gear_door");
                struct _tgentity *gitem = find_gent_ci(w, "gear_reserve");
                if (is_breakable_door_closed(gdoor)) {
                    if (ecaterina && ecaterina->mana < 20.0f) {
                        struct _tgentity *mf = find_nearest_mana_fountain(w, 0, px, py, pz);
                        if (mf) {
                            const char *mh = (py > 2.0f && pz < -95.0f)
                                ? ar_tr("Use o Carrinho #1 (puxe a alavanca) até o Centro, depois vá a Leste carregar a Ecaterina (2) na Fonte",
                                        "Ride Minecart #1 (pull lever) to Central Hub, then go East to charge Ecaterina (2) at the Mana Well")
                                : ar_tr("Siga a seta a Leste do Centro para carregar a Ecaterina (2) até 20+ de mana primeiro",
                                        "Follow the arrow East from Central Hub to charge Ecaterina (2) to 20+ mana first");
                            set_target(&tgt, mf, ARROW_ACTION, 1, 5,
                                       ar_tr("FONTE DE MANA (Use a Ecaterina)", "MANA WELL (Use Ecaterina)"), mh, plan4);
                        }
                    }
                    /* If Teodor reached bottom first while Ecaterina is still upstairs, call elevator up for her! */
                    if (!tgt.valid && in_lower && !ec_lower && elev_down && lev5) {
                        set_target(&tgt, lev5, ARROW_ACTION, 1, 5,
                                   ar_tr("ALAVANCA DO ELEVADOR (Subir p/ Ecaterina)", "ELEVATOR LEVER (Bring Ecaterina)"),
                                   ar_tr("Clique (BE) na alavanca inferior para subir o elevador p/ a Ecaterina (2) - só ela quebra a Porta!",
                                         "LEFT-CLICK the bottom elevator lever to send the lift UP for Ecaterina (2) - she must blast the Gear Door!"),
                                   plan4);
                    }
                    if (!tgt.valid) {
                        const char *hnt = NULL;
                        if (py > 2.0f && pz < -95.0f) {
                            hnt = ar_tr("Siga a seta até o Carrinho #1 e clique (BE) na alavanca (ou ande nos trilhos) até o Centro",
                                        "Follow the arrow onto Minecart #1 & LEFT-CLICK its lever (or walk the rail tunnel) to Central Hub");
                        } else if (!in_lower && px < -38.0f && pz > 135.0f) {
                            hnt = elev_down
                                ? ar_tr("Alavanca de cima travada! Desça o poço com Teodor (3 - Escudo amortece a queda!) e puxe a alavanca embaixo",
                                        "Top lever is jammed! Drop down the pit with Teodor (3 - Shield slows his fall!), then pull bottom lever")
                                : ar_tr("O elevador subiu! Embarque com a Ecaterina (2) e puxe a alavanca para descer à mina inferior",
                                        "Elevator is UP! Board it with Ecaterina (2) and pull lever to descend to the lower mine");
                        } else if (!in_lower) {
                            hnt = ar_tr("Siga a seta ao Norte pelo túnel do Carrinho #2 até o Poço do Elevador (Teodor desce com escudo)",
                                        "Follow the arrow North through Minecart #2 tunnel to the Elevator Pit (Teodor shield-drops safely down)");
                        } else if (px < -82.0f && pz > 195.0f && pz < 230.0f) {
                            hnt = ar_tr("Clique (BE) na alavanca para girar a ponte de pedra sobre o abismo até o Carrão",
                                        "LEFT-CLICK the lever to rotate the stone bridge across the pit toward the Big Minecart");
                        } else if (px < -15.0f && pz > 220.0f) {
                            hnt = ar_tr("Suba no Carrão e clique (BE) na alavanca dele para viajar até a Sala da Engrenagem",
                                        "Board the Big Minecart and LEFT-CLICK its on-board lever to ride toward the Gear Room");
                        } else if (px > -15.0f && px < 45.0f && pz > 270.0f) {
                            hnt = ar_tr("SEGURE Ctrl (andar devagar) ao cruzar a ponte de Pedras Soltas para não derrubar pedregulhos!",
                                        "HOLD Ctrl (turtle sneak) across the Loose Rocks bridge so boulders don't fall!");
                        } else {
                            hnt = ar_tr("Com a Ecaterina (tecla 2), clique com o BOTÃO DIREITO na porta da Sala da Engrenagem para abri-la",
                                        "With Ecaterina (key 2), RIGHT-CLICK the Gear Room door to blast it open");
                        }
                        set_target(&tgt, gdoor, ARROW_ACTION, 1, 5,
                                   ar_tr("PORTA DA ENGRENAGEM (Magia da Ecaterina)", "GEAR DOOR (Ecaterina Magic)"), hnt, plan4);
                    }
                } else if (gitem) {
                    set_target(&tgt, gitem, ARROW_ITEM, 2, 5,
                               ar_tr("ENGRENAGEM RESERVA", "SPARE GEAR"),
                               ar_tr("Passe com qualquer herói sobre a Engrenagem Reserva para consertar o Teleférico lá em cima",
                                     "Walk any hero onto the Spare Gear inside the room to repair the Cable Car upstairs"),
                               plan4);
                }
            }
        } else {
            struct _tgentity *edoor = find_gent_ci(w, "exit_door");
            if (is_breakable_door_closed(edoor)) {
                if (ecaterina && ecaterina->mana < 20.0f) {
                    struct _tgentity *mf = find_nearest_mana_fountain(w, 0, px, py, pz);
                    if (mf) {
                        set_target(&tgt, mf, ARROW_ACTION, 4, 5,
                                   ar_tr("FONTE DE MANA (Use a Ecaterina)", "MANA WELL (Use Ecaterina)"),
                                   ar_tr("Recarregue a Ecaterina (2) até 20+ de mana na Fonte antes de cruzar no Teleférico",
                                         "Recharge Ecaterina (2) to 20+ mana at the Mana Well before riding the Cable Car"),
                                   plan4);
                    }
                }
                if (!tgt.valid) {
                    const char *hnt = (px > -85.0f)
                        ? ar_tr("Embarque no Teleférico consertado e clique (BE) na alavanca para cruzar o abismo, depois exploda a Porta (Ecaterina 2)",
                                "Board the repaired Cable Car & LEFT-CLICK its lever to cross the chasm, then blast Exit Door (Ecaterina 2)")
                        : ar_tr("Suba o corredor Oeste da saída e clique com o BOTÃO DIREITO na Porta de Saída com a Ecaterina (2)",
                                "Climb the West exit corridor and RIGHT-CLICK the Exit Door with Ecaterina (key 2)");
                    set_target(&tgt, edoor, ARROW_ACTION, 4, 5,
                               ar_tr("PORTA DE SAÍDA (Magia da Ecaterina)", "EXIT DOOR (Ecaterina Magic)"), hnt, plan4);
                }
            } else {
                struct _tgentity *ex = find_nearest_class(w, 11, px, py, pz);
                const char *hnt = (px > -85.0f)
                    ? ar_tr("Transporte os heróis restantes no Teleférico (alavancas) e leve TODOS OS 3 até a Saída da Mina",
                            "Ferry all remaining heroes across on the Cable Car (lever002/003) and bring ALL 3 into the Mine Exit")
                    : ar_tr("Leve TODOS OS 3 heróis para dentro do túnel aberto da Saída da Mina (tecla 4 seleciona todos)",
                            "Bring ALL 3 heroes into the open Mine Exit tunnel (press 4 to select all)");
                set_exit_target(&tgt, ex, 5, 5, ar_tr("SAÍDA DA MINA", "MINE EXIT"), hnt, plan4);
            }
        }
    }
    /* --- Stage 5: Garganta das Almas (snow.glw) --- */
    else if (lvl == 5) {
        const char *plan5 = ar_tr(
            "Plano: Atravesse os penhascos nevados e pontes estreitas (Espaço para pular vãos) e leve TODOS OS 3 heróis à saída",
            "Plan: Cross the narrow snowy cliffs and mountain bridges (Space to jump gaps) and bring ALL 3 heroes to the exit");
        struct _tgentity *ex = find_nearest_class(w, 11, px, py, pz);
        set_exit_target(&tgt, ex, 1, 1,
                        ar_tr("SAÍDA DO DESFILADEIRO", "CANYON EXIT"),
                        ar_tr("Siga o caminho nevado com cuidado (evite cair no abismo mortal!) e leve TODOS OS 3 à Saída",
                              "Follow the snowy cliff path carefully (avoid the fatal abyss!) and bring ALL 3 heroes to the Canyon Exit"),
                        plan5);
    }
    /* --- Stage 6: Cemiterio do Castelo (cemetery.glw) --- */
    else if (lvl == 6) {
        const char *plan6 = ar_tr(
            "Plano: Coloque os Cristais Fogo(Vermelho), Água(Azul) e Terra(Verde - no Mausoléu Oeste) no Altar -> Super Mana -> Ponte -> Portão",
            "Plan: Place Fire(Red), Water(Blue) & Earth(Green - inside West Mausoleum) Crystals on Altar -> Super Mana -> Drawbridge -> Gate");
        static const struct {
            int id; const char *item_ent; const char *fit_ent;
            const char *name_pt; const char *name_en;
        } crystals[3] = {
            { 4, "firestone2",  "firestone",  "CRISTAL DE FOGO (VERMELHO)", "FIRE (RED) CRYSTAL"    },
            { 5, "earthstone2", "earthstone", "CRISTAL DA TERRA (VERDE)",   "EARTH (GREEN) CRYSTAL" },
            { 6, "waterstone2", "waterstone", "CRISTAL DA ÁGUA (AZUL)",     "WATER (BLUE) CRYSTAL"  },
        };
        int placed_cnt = 0;
        for (int c = 0; c < 3; c++) {
            struct _tgentity *kf = find_gent_ci(w, crystals[c].fit_ent);
            if (!kf || !kf->user_data || !kf->user_data->func_keyfit || kf->user_data->func_keyfit->locked == 0) {
                placed_cnt++;
            }
        }
        /* Step 1/4 (part A): If holding any crystal, place it on its Altar pedestal immediately */
        for (int c = 0; c < 3 && !tgt.valid; c++) {
            struct _tgentity *kf = find_gent_ci(w, crystals[c].fit_ent);
            if (kf && kf->user_data && kf->user_data->func_keyfit &&
                kf->user_data->func_keyfit->locked != 0 && party_has_item(crystals[c].id)) {
                const char *cname = ar_tr(crystals[c].name_pt, crystals[c].name_en);
                char buf[128], hbuf[288];
                snprintf(buf, sizeof(buf),
                         g_vog_cfg.tips_en ? "PLACE %s (%d/3)" : "COLOCAR %s (%d/3)", cname, placed_cnt);
                snprintf(hbuf, sizeof(hbuf),
                         g_vog_cfg.tips_en
                             ? "Walk the hero holding the %s onto its Altar pedestal (all 3 awaken Super Mana)"
                             : "Leve o herói segurando o %s até o pedestal no Altar (os 3 despertam a Super Mana)",
                         cname);
                set_target(&tgt, kf, ARROW_ITEM, 1, 4, buf, hbuf, plan6);
            }
        }
        /* Step 1/4 (part B): Collect remaining crystals. */
        if (!tgt.valid && placed_cnt < 3) {
            struct _tgentity *tdoor = find_gent_ci(w, "templedoor");
            bool tdoor_closed = is_breakable_door_closed(tdoor);
            bool need_mana_for_earth = (tdoor_closed && ecaterina && ecaterina->mana < 20.0f);
            float tdoor_x = 37.1f, tdoor_y = 16.3f, tdoor_z = 159.8f;
            if (tdoor) (void)gent_pos(tdoor, &tdoor_x, &tdoor_y, &tdoor_z);
            bool near_mausoleum = (dist3(px, py, pz, tdoor_x, tdoor_y, tdoor_z) < 48.0f);

            struct _tgentity *best_item = NULL;
            const char *best_name = NULL;
            int best_id = 0;
            float best_score = 1e30f;
            for (int c = 0; c < 3; c++) {
                struct _tgentity *kf = find_gent_ci(w, crystals[c].fit_ent);
                struct _tgentity *it = find_gent_ci(w, crystals[c].item_ent);
                if (!kf || !kf->user_data || !kf->user_data->func_keyfit || kf->user_data->func_keyfit->locked == 0) continue;
                if (!it || !it->user_data || !it->user_data->func_item || it->user_data->func_item->picked_up != 0) continue;
                float x, y, z;
                if (!gent_pos(it, &x, &y, &z)) continue;
                float score = dist3(px, py, pz, x, y, z);
                if (crystals[c].id == 5 && need_mana_for_earth && !near_mausoleum) {
                    score += 500.0f;
                }
                if (score < best_score) {
                    best_score = score;
                    best_item = it;
                    best_name = ar_tr(crystals[c].name_pt, crystals[c].name_en);
                    best_id = crystals[c].id;
                }
            }
            if (best_item) {
                if (best_id == 5 && tdoor && tdoor_closed) {
                    if (ecaterina && ecaterina->mana < 20.0f) {
                        struct _tgentity *mf = find_nearest_mana_fountain(w, 0, px, py, pz);
                        if (mf) {
                            char buf[128];
                            snprintf(buf, sizeof(buf),
                                     g_vog_cfg.tips_en ? "MANA WELL -> EARTH CRYSTAL (%d/3)"
                                                       : "FONTE DE MANA -> CRISTAL DA TERRA (%d/3)", placed_cnt);
                            set_target(&tgt, mf, ARROW_ACTION, 1, 4, buf,
                                       ar_tr("O Cristal da Terra (Verde) está selado no Mausoléu Oeste! Carregue 20+ de mana com a Ecaterina (2) aqui",
                                             "Earth (Green) Crystal is sealed inside the West Mausoleum! Stand Ecaterina (2) here for 20+ mana first"),
                                       plan6);
                        }
                    }
                    if (!tgt.valid) {
                        char buf[128];
                        snprintf(buf, sizeof(buf),
                                 g_vog_cfg.tips_en ? "MAUSOLEUM DOOR -> EARTH CRYSTAL (%d/3)"
                                                   : "PORTA DO MAUSOLÉU -> CRISTAL DA TERRA (%d/3)", placed_cnt);
                        set_target(&tgt, tdoor, ARROW_ACTION, 1, 4, buf,
                                   ar_tr("Com a Ecaterina (2), clique com o BOTÃO DIREITO neste alçapão de pedra - o Cristal da Terra está descendo a escada!",
                                         "With Ecaterina (2), RIGHT-CLICK this stone trapdoor to blast it open - Earth (Green) Crystal is down the stairs inside!"),
                                   plan6);
                    }
                } else if (best_id == 5) {
                    bool inside_crypt = (pz <= 158.0f && py <= 13.8f && fabsf(px - 37.2f) <= 8.5f);
                    char buf[128];
                    if (!inside_crypt && tdoor) {
                        snprintf(buf, sizeof(buf),
                                 g_vog_cfg.tips_en ? "ENTER MAUSOLEUM -> EARTH CRYSTAL (%d/3)"
                                                   : "ENTRAR NO MAUSOLÉU -> CRISTAL DA TERRA (%d/3)", placed_cnt);
                        set_target(&tgt, tdoor, ARROW_ITEM, 1, 4, buf,
                                   ar_tr("Entre pela porta aberta do Mausoléu Oeste e desça a escada até o Cristal da Terra (Verde)",
                                         "Walk through the open West Mausoleum doorway and down the stairs to the Earth (Green) Crystal"),
                                   plan6);
                    } else {
                        snprintf(buf, sizeof(buf),
                                 g_vog_cfg.tips_en ? "GET %s (%d/3)" : "PEGAR %s (%d/3)", best_name, placed_cnt);
                        set_target(&tgt, best_item, ARROW_ITEM, 1, 4, buf,
                                   ar_tr("Pegue o Cristal da Terra (Verde) no fundo da cripta (cuidado com zumbis e fantasma!) e leve ao Altar",
                                         "Grab the Earth (Green) Crystal at the back of the crypt (watch for zombies & ghost!), then place on Altar"),
                                   plan6);
                    }
                } else {
                    char buf[128], hbuf[288];
                    snprintf(buf, sizeof(buf),
                             g_vog_cfg.tips_en ? "GET %s (%d/3)" : "PEGAR %s (%d/3)", best_name, placed_cnt);
                    if (best_id == 4 && need_mana_for_earth) {
                        snprintf(hbuf, sizeof(hbuf), "%s",
                                 ar_tr("Pegue o Cristal de Fogo (Vermelho) na colina Leste (Dica: recarregue a Ecaterina na Fonte Leste ao lado!)",
                                       "Grab the Fire (Red) Crystal on the East ridge (Tip: top up Ecaterina's mana at the nearby East Mana Well too!)"));
                    } else {
                        snprintf(hbuf, sizeof(hbuf),
                                 g_vog_cfg.tips_en
                                     ? "Walk any hero onto the %s, then place all 3 crystals on the Altar pedestals"
                                     : "Passe com qualquer herói no %s e depois coloque os 3 cristais nos pedestais do Altar",
                                 best_name);
                    }
                    set_target(&tgt, best_item, ARROW_ITEM, 1, 4, buf, hbuf, plan6);
                }
            } else {
                for (int c = 0; c < 3 && !tgt.valid; c++) {
                    struct _tgentity *kf = find_gent_ci(w, crystals[c].fit_ent);
                    if (kf && kf->user_data && kf->user_data->func_keyfit && kf->user_data->func_keyfit->locked != 0) {
                        const char *cname = ar_tr(crystals[c].name_pt, crystals[c].name_en);
                        char buf[128], hbuf[288];
                        snprintf(buf, sizeof(buf),
                                 g_vog_cfg.tips_en ? "MISSING %s (%d/3)" : "FALTANDO %s (%d/3)", cname, placed_cnt);
                        snprintf(hbuf, sizeof(hbuf),
                                 g_vog_cfg.tips_en
                                     ? "Bring the %s to its Altar pedestal (%d/3 crystals placed so far)"
                                     : "Leve o %s até o pedestal no Altar (%d/3 cristais colocados)",
                                 cname, placed_cnt);
                        set_target(&tgt, kf, ARROW_ITEM, 1, 4, buf, hbuf, plan6);
                    }
                }
            }
        }
        /* Steps 2-4/4: All 3 crystals placed -> Super Mana -> Drawbridge -> Castle Gate */
        if (!tgt.valid) {
            struct _tgentity *bridge = find_gent_ci(w, "bridge");
            if (is_breakable_door_closed(bridge)) {
                if (ecaterina && ecaterina->state == 0) {
                    struct _tgentity *smf = find_nearest_mana_fountain(w, 1, px, py, pz);
                    if (!smf) smf = find_gent_by_targetname_ci(w, "powermana");
                    if (smf) {
                        set_target(&tgt, smf, ARROW_ACTION, 2, 4,
                                   ar_tr("SUPER MANA NO ALTAR (Ecaterina 2)", "SUPER MANA AT ALTAR (Ecaterina 2)"),
                                   ar_tr("Fique com a Ecaterina (2) dentro do raio do Altar até a mana atingir 100% Supercarga",
                                         "Stand Ecaterina (2) inside the awakened Altar beam until her mana hits 100% Supercharge"),
                                   plan6);
                    }
                }
                if (!tgt.valid) {
                    set_target(&tgt, bridge, ARROW_COMBAT, 3, 4,
                               ar_tr("PONTE LEVADIÇA (Super Magia)", "CASTLE DRAWBRIDGE (Super Magic)"),
                               ar_tr("Com a Ecaterina Supercarregada (2), clique com o BOTÃO DIREITO na ponte levadiça para abaixá-la",
                                     "With Supercharged Ecaterina (2), RIGHT-CLICK the raised iron drawbridge to lower it"),
                               plan6);
                }
            } else {
                struct _tgentity *ex = find_nearest_class(w, 11, px, py, pz);
                set_exit_target(&tgt, ex, 4, 4,
                                ar_tr("PORTÃO DO CASTELO", "CASTLE GATE"),
                                ar_tr("Atravesse a ponte levadiça abaixada e leve TODOS OS 3 heróis até o Portão do Castelo",
                                      "Cross the lowered drawbridge and bring ALL 3 heroes into the Castle Gate"),
                                plan6);
            }
        }
    }
    /* --- Stage 7: Calabouco Eterno (underground.glw) --- */
    else if (lvl == 7) {
        const char *plan7 = ar_tr(
            "Plano: Siga a seta pelos corredores das catacumbas -> puxe a Alavanca do Portão -> chegue à Saída (todos os 3)",
            "Plan: Follow the corridor arrow through the catacombs -> pull Gate Lever to raise stone gate -> reach Exit (all 3)");
        struct _tgentity *upblock = find_gent_by_targetname_ci(w, "upblock");
        if (!upblock) upblock = find_gent_ci(w, "upblock");
        bool gate_down = (upblock && upblock->anim_playing == 0 && upblock->anim_time <= 0.05f);
        if (gate_down) {
            struct _tgentity *lev = find_gent_ci(w, "roof_lever");
            if (lev) {
                set_target(&tgt, lev, ARROW_ACTION, 1, 2,
                           ar_tr("ALAVANCA DO PORTÃO", "GATE LEVER"),
                           ar_tr("Siga a seta nos corredores (cuidado com zumbis nas portas!) e clique (BE) de perto na alavanca",
                                 "Follow the corridor arrow (watch for zombies behind sliding doors!) and LEFT-CLICK the lever up close"),
                           plan7);
            }
        }
        if (!tgt.valid) {
            struct _tgentity *ex = find_nearest_class(w, 11, px, py, pz);
            set_exit_target(&tgt, ex, 2, 2,
                            ar_tr("SAÍDA DO CALABOUÇO", "DUNGEON EXIT"),
                            ar_tr("Siga a seta passando pelo portão de pedra erguido e leve TODOS OS 3 heróis à Saída",
                                  "Follow the corridor arrow past the raised stone gate and bring ALL 3 heroes to the Catacombs Exit"),
                            plan7);
        }
    }
    /* --- Stage 8: Pontes Escaldantes (bridges.glw) --- */
    else if (lvl == 8) {
        const char *plan8_portal = ar_tr(
            "Plano: Destrua o Portal Sombrio com a Ecaterina (abaixa a Ponte 1) -> siga a ordem das alavancas -> leve OS 3 à Saída",
            "Plan: Destroy Dark Portal with Ecaterina (drops Bridge 1) -> follow live lever relay order -> bring ALL 3 to Exit");
        struct _tgentity *portal = find_nearest_class(w, 27, px, py, pz);
        if (portal && portal->user_data && portal->user_data->func_portal &&
            portal->user_data->func_portal->destroyed == 0) {
            if (ecaterina && ecaterina->mana < 20.0f) {
                struct _tgentity *mf = find_nearest_mana_fountain(w, 0, px, py, pz);
                if (mf) {
                    set_target(&tgt, mf, ARROW_ACTION, 1, 14,
                               ar_tr("FONTE DE MANA (Use a Ecaterina 2)", "MANA WELL (Use Ecaterina 2)"),
                               ar_tr("Recarregue a Ecaterina (2) na Fonte (20+ mana) - SÓ a magia dela destrói o Portal Sombrio!",
                                     "Recharge Ecaterina (2) at the Mana Well (20+ mana) - ONLY her magic bolts damage the Dark Portal!"),
                               plan8_portal);
                }
            }
            if (!tgt.valid) {
                set_target(&tgt, portal, ARROW_COMBAT, 1, 14,
                           ar_tr("DESTRUIR PORTAL SOMBRIO (Ecaterina 2)", "DESTROY DARK PORTAL (Ecaterina 2)"),
                           ar_tr("Com a Ecaterina (2), clique com o BOTÃO DIREITO no Portal Sombrio (8 golpes; a besta do Petru não dá dano!)",
                                 "With Ecaterina (2), RIGHT-CLICK the Dark Portal (8 magic hits; Petru's crossbow cannot hurt it!)"),
                           plan8_portal);
            }
        } else {
            s8_init_solver();

            struct _tgentity *b1   = find_gent_ci(w, "bridge1");
            struct _tgentity *bs1  = find_gent_ci(w, "bridge2");    /* bridge_set1 canonical */
            struct _tgentity *bs2  = find_gent_ci(w, "bridge2001"); /* bridge_set2 canonical */
            struct _tgentity *bs3  = find_gent_ci(w, "bridge2003"); /* bridge_set3 canonical */
            struct _tgentity *ex   = find_nearest_class(w, 11, px, py, pz);

            /* Wait for Bridge 1 to finish dropping right after Dark Portal breaks */
            bool b1_lowering = (b1 && (b1->anim_playing != 0 || b1->anim_time < 43.5f));
            if (b1_lowering) {
                char pbuf[288];
                int init_st = s8_encode(0, 0, 0, 0, 0, 0, 0);
                s8_format_lever_plan(init_st, pbuf, sizeof(pbuf));
                set_pos_target(&tgt, k_s8_node_pos[1][0], k_s8_node_pos[1][1], k_s8_node_pos[1][2],
                               ARROW_ACTION, 2, 14,
                               ar_tr("AGUARDE A PONTE 1 ABAIXAR", "WAIT FOR BRIDGE 1 TO DROP"),
                               ar_tr("Portal Sombrio destruído! Aguarde a Ponte 1 terminar de descer, aperte 4 (Os 3) e cruze à Torre 1",
                                     "Dark Portal destroyed! Wait for Bridge 1 to finish lowering, then press 4 (All 3) and cross to Tower 1"),
                               pbuf);
            } else {
                struct _tavatar *heroes[3] = { petru, ecaterina, teodor };
                int p[3] = { 0, 0, 0 };
                bool on_br[3] = { false, false, false };
                int br_lo[3] = { -1, -1, -1 };
                for (int i = 0; i < 3; i++) {
                    s8_classify_hero(heroes[i], &p[i], &on_br[i], &br_lo[i]);
                }

                int s1 = (bs1 && bs1->anim_forward != 0) ? 1 : 0;
                int s2 = (bs2 && bs2->anim_forward != 0) ? 1 : 0;
                int s3 = (bs3 && bs3->anim_forward != 0) ? 1 : 0;
                bool set_moving[3] = {
                    (bs1 && bs1->anim_playing != 0),
                    (bs2 && bs2->anim_playing != 0),
                    (bs3 && bs3->anim_playing != 0),
                };

                bool single_sel = (_vg_numselavatars == 1 && _vg_curavatar != NULL);
                int sel_idx = -1;
                if (single_sel) {
                    for (int i = 0; i < 3; i++) {
                        if (_vg_curavatar == heroes[i]) { sel_idx = i; break; }
                    }
                }

                int cur_st = 0;
                if (sel_idx >= 0) {
                    cur_st = s8_encode(p[0], p[1], p[2], s1, s2, s3, sel_idx);
                } else {
                    int best_st = s8_encode(p[0], p[1], p[2], s1, s2, s3, 0);
                    for (int lh = 1; lh < 3; lh++) {
                        int cand = s8_encode(p[0], p[1], p[2], s1, s2, s3, lh);
                        if (g_s8_dist[cand] < g_s8_dist[best_st]) best_st = cand;
                    }
                    cur_st = best_st;
                }

                int act      = g_s8_act_type[cur_st];
                int act_hero = g_s8_act_hero[cur_st];
                int act_node = g_s8_act_node[cur_st];
                int pulls_rem = g_s8_pulls[cur_st];
                int step_tot  = (pulls_rem > 12) ? (pulls_rem + 2) : 14;
                int step_cur  = (pulls_rem == 0) ? step_tot : (step_tot - pulls_rem);
                if (step_cur < 2) step_cur = 2;

                char pbuf[288];
                s8_format_lever_plan(cur_st, pbuf, sizeof(pbuf));

                int bridge_hazard_hero = -1;
                if (act == S8_ACT_PULL) {
                    int target_set = k_s8_lever_set[act_node];
                    for (int i = 0; i < 3; i++) {
                        if (on_br[i] && s8_edge_set(br_lo[i]) == target_set) {
                            bridge_hazard_hero = i;
                            break;
                        }
                    }
                }

                if (bridge_hazard_hero >= 0) {
                    int hi = bridge_hazard_hero;
                    int lo = br_lo[hi];
                    int np0[3] = { p[0], p[1], p[2] }; np0[hi] = lo;
                    int np1[3] = { p[0], p[1], p[2] }; np1[hi] = lo + 1;
                    int st0 = s8_encode(np0[0], np0[1], np0[2], s1, s2, s3, hi);
                    int st1 = s8_encode(np1[0], np1[1], np1[2], s1, s2, s3, hi);
                    int safe_n = (g_s8_dist[st1] <= g_s8_dist[st0]) ? (lo + 1) : lo;
                    char buf[128], hbuf[288];
                    snprintf(buf, sizeof(buf),
                             g_vog_cfg.tips_en ? "GET %s OFF BRIDGE -> %s" : "TIRE %s DA PONTE -> %s",
                             k_s8_hero_name[hi], s8_node_name(safe_n));
                    snprintf(hbuf, sizeof(hbuf),
                             g_vog_cfg.tips_en
                                 ? "Move %s (key %d) safely onto %s BEFORE pulling Lever %d (so the bridge doesn't drop them in lava!)"
                                 : "Mova %s (tecla %d) para %s com segurança ANTES de puxar a Alavanca %d (senão cai na lava!)",
                             k_s8_hero_name[hi], hi + 1, s8_node_name(safe_n), k_s8_lever_num[act_node]);
                    set_pos_target(&tgt, k_s8_node_pos[safe_n][0], k_s8_node_pos[safe_n][1], k_s8_node_pos[safe_n][2],
                                   ARROW_ACTION, step_cur, step_tot, buf, hbuf, pbuf);
                } else if (act == S8_ACT_DONE) {
                    set_exit_target(&tgt, ex, step_tot, step_tot,
                                    ar_tr("SAÍDA DA SALA DO TRONO", "THRONE HALL EXIT"),
                                    ar_tr("Todos os 3 heróis cruzaram as pontes de lava! Aperte 4 (Os 3) e entre na Saída da Sala do Trono",
                                          "All 3 heroes crossed the lava bridges! Press 4 (All 3) and walk everyone into the Throne Hall Exit"),
                                    pbuf);
                } else if (act == S8_ACT_PULL) {
                    struct _tgentity *lev = k_s8_lever_ent[act_node] ? find_gent_ci(w, k_s8_lever_ent[act_node]) : NULL;
                    int lnum = k_s8_lever_num[act_node];
                    int next_st = g_s8_next_st[cur_st];
                    int next_node = g_s8_act_node[next_st];
                    bool right_sel = (single_sel && sel_idx == act_hero);
                    char buf[128], hbuf[288];
                    if (!right_sel) {
                        snprintf(buf, sizeof(buf),
                                 g_vog_cfg.tips_en ? "PRESS %d (%s) -> PULL LEVER %d (%s)"
                                                   : "APERTE %d (%s) -> PUXAR ALAVANCA %d (%s)",
                                 act_hero + 1, k_s8_hero_name[act_hero], lnum, s8_node_short(act_node));
                        snprintf(hbuf, sizeof(hbuf),
                                 g_vog_cfg.tips_en
                                     ? "Press %d to select %s alone on %s, then walk close & LEFT-CLICK Lever %d (key 4 cannot click levers!)"
                                     : "Aperte %d para selecionar só %s na %s, chegue perto e clique (BE) na Alavanca %d (tecla 4 não puxa alavanca!)",
                                 act_hero + 1, k_s8_hero_name[act_hero], s8_node_name(act_node), lnum);
                    } else {
                        snprintf(buf, sizeof(buf),
                                 g_vog_cfg.tips_en ? "PULL LEVER %d on %s (%s %d)"
                                                   : "PUXAR ALAVANCA %d na %s (%s %d)",
                                 lnum, s8_node_name(act_node), k_s8_hero_name[act_hero], act_hero + 1);
                        if (g_s8_act_type[next_st] == S8_ACT_MOVE_ALL || g_s8_act_type[next_st] == S8_ACT_MOVE_ONE) {
                            snprintf(hbuf, sizeof(hbuf),
                                     g_vog_cfg.tips_en
                                         ? "Walk close (<1.5m) & LEFT-CLICK Lever %d right here on %s (next: cross to %s)"
                                         : "Chegue perto (<1,5m) e clique (BE) na Alavanca %d aqui na %s (depois: cruzar para %s)",
                                     lnum, s8_node_name(act_node), s8_node_name(next_node));
                        } else {
                            snprintf(hbuf, sizeof(hbuf),
                                     g_vog_cfg.tips_en
                                         ? "Walk close (<1.5m) & LEFT-CLICK Lever %d right here on %s to align the lava bridges"
                                         : "Chegue perto (<1,5m) e clique (BE) na Alavanca %d aqui na %s para alinhar as pontes",
                                     lnum, s8_node_name(act_node));
                        }
                    }
                    if (lev) {
                        set_target(&tgt, lev, ARROW_ACTION, step_cur, step_tot, buf, hbuf, pbuf);
                    } else {
                        set_pos_target(&tgt, k_s8_node_pos[act_node][0], k_s8_node_pos[act_node][1], k_s8_node_pos[act_node][2],
                                       ARROW_ACTION, step_cur, step_tot, buf, hbuf, pbuf);
                    }
                } else if (act == S8_ACT_MOVE_ALL || act == S8_ACT_MOVE_ONE) {
                    int from_n = p[act_hero];
                    int to_n   = act_node;
                    int lo     = (from_n < to_n) ? from_n : to_n;
                    int eset   = s8_edge_set(lo);
                    bool br_moving = (eset >= 0 && set_moving[eset]);
                    int next_pulls = g_s8_pulls[g_s8_next_st[cur_st]];

                    float tx = k_s8_node_pos[to_n][0];
                    float ty = k_s8_node_pos[to_n][1];
                    float tz = k_s8_node_pos[to_n][2];
                    if (to_n == 7 && next_pulls == 0 && ex) {
                        (void)gent_pos(ex, &tx, &ty, &tz);
                    }

                    char buf[128], hbuf[288];
                    if (br_moving) {
                        snprintf(buf, sizeof(buf),
                                 g_vog_cfg.tips_en ? "WAIT FOR BRIDGE -> %s" : "AGUARDE A PONTE -> %s", s8_node_name(to_n));
                        if (act == S8_ACT_MOVE_ALL) {
                            snprintf(hbuf, sizeof(hbuf),
                                     g_vog_cfg.tips_en
                                         ? "Wait a moment for the bridge to finish lowering, then press 4 (All 3) and cross to %s"
                                         : "Aguarde a ponte terminar de descer, depois aperte 4 (Os 3) e atravesse para %s",
                                     s8_node_name(to_n));
                        } else {
                            snprintf(hbuf, sizeof(hbuf),
                                     g_vog_cfg.tips_en
                                         ? "Wait a moment for the bridge to finish lowering, then move %s (%d) across to %s"
                                         : "Aguarde a ponte terminar de descer e leve %s (%d) para %s",
                                     k_s8_hero_name[act_hero], act_hero + 1, s8_node_name(to_n));
                        }
                    } else if (act == S8_ACT_MOVE_ALL) {
                        if (_vg_numselavatars < 3) {
                            snprintf(buf, sizeof(buf),
                                     g_vog_cfg.tips_en ? "PRESS 4 (ALL 3) -> CROSS TO %s"
                                                       : "APERTE 4 (OS 3) -> ATRAVESSAR PARA %s", s8_node_name(to_n));
                            snprintf(hbuf, sizeof(hbuf),
                                     g_vog_cfg.tips_en
                                         ? "Press 4 to select ALL 3 heroes on %s and cross together to %s (block Bat Demon with Teodor 3+RMB)"
                                         : "Aperte 4 para selecionar TODOS OS 3 na %s e atravessem juntos para %s (defenda o Demônio com Teodor 3+BD)",
                                     s8_node_name(from_n), s8_node_name(to_n));
                        } else {
                            snprintf(buf, sizeof(buf),
                                     g_vog_cfg.tips_en ? "CROSS TO %s (ALL 3)" : "ATRAVESSAR PARA %s (OS 3)", s8_node_name(to_n));
                            snprintf(hbuf, sizeof(hbuf),
                                     g_vog_cfg.tips_en
                                         ? "Walk ALL 3 heroes together across the lowered bridge from %s to %s"
                                         : "Atravesse TODOS OS 3 heróis juntos pela ponte abaixada de %s até %s",
                                     s8_node_name(from_n), s8_node_name(to_n));
                        }
                    } else {
                        bool right_sel = (single_sel && sel_idx == act_hero);
                        if (!right_sel) {
                            snprintf(buf, sizeof(buf),
                                     g_vog_cfg.tips_en ? "PRESS %d (%s) -> CROSS TO %s"
                                                       : "APERTE %d (%s) -> ATRAVESSAR PARA %s",
                                     act_hero + 1, k_s8_hero_name[act_hero], s8_node_name(to_n));
                            snprintf(hbuf, sizeof(hbuf),
                                     g_vog_cfg.tips_en
                                         ? "Press %d to select %s alone on %s, then cross the open bridge to %s"
                                         : "Aperte %d para selecionar só %s em %s, depois atravesse a ponte aberta para %s",
                                     act_hero + 1, k_s8_hero_name[act_hero], s8_node_name(from_n), s8_node_name(to_n));
                        } else {
                            snprintf(buf, sizeof(buf),
                                     g_vog_cfg.tips_en ? "CROSS TO %s (%s %d)" : "ATRAVESSAR PARA %s (%s %d)",
                                     s8_node_name(to_n), k_s8_hero_name[act_hero], act_hero + 1);
                            snprintf(hbuf, sizeof(hbuf),
                                     g_vog_cfg.tips_en
                                         ? "Walk %s across the open bridge from %s to %s"
                                         : "Leve %s pela ponte aberta de %s até %s",
                                     k_s8_hero_name[act_hero], s8_node_name(from_n), s8_node_name(to_n));
                        }
                    }
                    set_pos_target(&tgt, tx, ty, tz, (to_n == 7 && next_pulls == 0) ? ARROW_EXIT : ARROW_ITEM,
                                   step_cur, step_tot, buf, hbuf, pbuf);
                }
            }
        }
    }
    /* --- Stage 9: Sala do Trono (bighall.glw - Count Vlad!) --- */
    else if (lvl == 9) {
        const char *plan9 = ar_tr(
            "Plano: Estilhace os 12 vitrais com a magia da Ecaterina (a luz do sol derrota o Conde Vlad!) -> leve OS 3 à Saída",
            "Plan: Shatter all 12 stained-glass windows with Ecaterina's magic (sunlight kills Count Vlad!) -> bring ALL 3 to Exit");
        struct _tavatar *vlad = NULL;
        for (struct _tavatar *av = _vg_game->avatar_list; av; av = av->next_avatar) {
            if (av->avatar_class == 15 && av->is_dead == 0 && av->entity > 0) { vlad = av; break; }
        }
        if (vlad) {
            int intact = 0;
            struct _tgentity *best_glass = NULL;
            float best_d = 1e30f;
            for (struct _tgentity *ge = w->entities; ge; ge = ge->next_entity) {
                if (!ge->user_data || ge->user_data->class_id != 26 || ge->user_data->health <= 0.0f) continue;
                intact++;
                float x, y, z;
                if (!gent_pos(ge, &x, &y, &z)) continue;
                float d = dist3(px, py, pz, x, y, z);
                if (d < best_d) { best_d = d; best_glass = ge; }
            }
            if (best_glass) {
                if (ecaterina && ecaterina->mana < 20.0f) {
                    struct _tgentity *mf = find_nearest_mana_fountain(w, 0, px, py, pz);
                    if (mf) {
                        set_target(&tgt, mf, ARROW_ACTION, 1, 2,
                                   ar_tr("FONTE DE MANA (Use a Ecaterina)", "MANA WELL (Use Ecaterina)"),
                                   ar_tr("Recarregue a Ecaterina (2) na Fonte do salão (20+ mana) para quebrar mais vitrais",
                                         "Recharge Ecaterina (2) at the hall's Mana Well (20+ mana) to shatter more stained-glass windows"),
                                   plan9);
                    }
                }
                if (!tgt.valid) {
                    char buf[128];
                    snprintf(buf, sizeof(buf),
                             g_vog_cfg.tips_en ? "SHATTER WINDOW (%d/12 left)" : "QUEBRAR VITRAL (%d/12 rest.)", intact);
                    set_target(&tgt, best_glass, ARROW_COMBAT, 1, 2, buf,
                               ar_tr("Com a Ecaterina (2), clique com o BOTÃO DIREITO nos vitrais altos (1000 de dano solar no Vlad cada!)",
                                     "With Ecaterina (2), RIGHT-CLICK the high stained-glass windows (1000 sunlight dmg to Vlad each!)"),
                               plan9);
                }
            } else {
                vog_entity_world_pos(vlad->entity, &tgt.tx, &tgt.ty, &tgt.tz);
                tgt.valid = true;
                tgt.kind = ARROW_COMBAT;
                tgt.step_cur = 1;
                tgt.step_total = 2;
                snprintf(tgt.label, sizeof(tgt.label), "%s", ar_tr("DERROTAR CONDE VLAD", "DEFEAT COUNT VLAD"));
                snprintf(tgt.hint, sizeof(tgt.hint), "%s",
                         ar_tr("Finalize o Conde Vlad com Petru (1+BD) e Ecaterina (2+BD) enquanto Teodor defende (3+BD)!",
                               "Finish Count Vlad with Petru (1+RMB) and Ecaterina (2+RMB) while Teodor blocks (3+RMB)!"));
                snprintf(tgt.plan, sizeof(tgt.plan), "%s", plan9);
            }
        } else {
            struct _tgentity *ex = find_nearest_class(w, 11, px, py, pz);
            set_exit_target(&tgt, ex, 2, 2,
                            ar_tr("PORTAL DE FUGA", "ESCAPE PORTAL"),
                            ar_tr("O Conde Vlad foi derrotado! Leve TODOS OS 3 heróis até a saída da Sala do Trono para fugir",
                                  "Count Vlad is vanquished! Bring ALL 3 heroes into the Throne Hall exit to escape"),
                            plan9);
        }
    }
    /* --- Stage 10: Depois de tudo... (endgame.glw) --- */
    else if (lvl == 10) {
        const char *plan10 = ar_tr(
            "Plano: Corra pelo corredor da torre em ruínas (Espaço para pular vãos; o chão não cai) - QUALQUER herói na saída vence!",
            "Plan: Cross the ruined castle tower walkway (Space to jump gaps; floor does not fall) - ANY hero reaching the end wins!");
        struct _tgentity *eg = find_nearest_class(w, 29, px, py, pz);
        if (eg) {
            set_target(&tgt, eg, ARROW_EXIT, 1, 1,
                       ar_tr("SAÍDA FINAL", "FINAL EXIT"),
                       ar_tr("Siga em frente até o fim do salão em ruínas (cuidado para não cair nas bordas!) - QUALQUER herói ativa o final",
                             "Run straight to the end of the ruined hall (don't fall off edges!) - ANY hero reaching the exit triggers the ending"),
                       plan10);
        }
    }

    /* Generic fallback across any level */
    if (!tgt.valid) {
        for (struct _tgentity *ge = w->entities; ge; ge = ge->next_entity) {
            if (ge->user_data && ge->user_data->class_id == 8 && ge->user_data->func_item &&
                ge->user_data->func_item->picked_up == 0) {
                set_target(&tgt, ge, ARROW_ITEM, 1, 1,
                           ar_tr("ITEM DE OBJETIVO", "OBJECTIVE ITEM"),
                           ar_tr("Passe sobre este item para coletá-lo", "Walk onto this item to collect it"),
                           ar_tr("Plano: Colete os itens de objetivo e alcance a saída da fase",
                                 "Plan: Collect objective items and reach the stage exit"));
                break;
            }
        }
    }
    if (!tgt.valid) {
        struct _tgentity *ex = find_nearest_class(w, 11, px, py, pz);
        if (ex) set_exit_target(&tgt, ex, 1, 1,
                                ar_tr("SAÍDA DA FASE", "STAGE EXIT"),
                                ar_tr("Leve TODOS OS 3 heróis até a saída da fase", "Bring ALL 3 heroes to the stage exit"),
                                ar_tr("Plano: Alcance a saída da fase com os 3 heróis",
                                      "Plan: Reach the stage exit with all 3 heroes"));
    }
    if (!tgt.valid) {
        struct _tgentity *eg = find_nearest_class(w, 29, px, py, pz);
        if (eg) set_target(&tgt, eg, ARROW_EXIT, 1, 1,
                           ar_tr("SAÍDA FINAL", "FINAL EXIT"),
                           ar_tr("Alcance a saída final!", "Reach the final exit!"),
                           ar_tr("Plano: Escape do castelo em ruínas", "Plan: Escape the ruined castle"));
    }

    if (!tgt.valid) return false;
    *out = tgt;
    return true;
}

bool vog_arrow_get_objective(float *ox, float *oy, float *oz, char *label_buf, size_t label_sz) {
    ArrowTarget tgt;
    if (!resolve_objective_target(&tgt)) return false;
    if (ox) *ox = tgt.tx;
    if (oy) *oy = tgt.ty;
    if (oz) *oz = tgt.tz;
    if (label_buf && label_sz > 0) snprintf(label_buf, label_sz, "%s", tgt.label);
    return true;
}

static bool resolve_waypoint_target(ArrowTarget *out, float *out_path_dist) {
    if (!resolve_objective_target(out)) return false;

    struct _tavatar *sel = get_selected_avatar();
    if (!sel || sel->entity <= 0 || !_vg_game || !_vg_game->world) {
        if (out_path_dist) *out_path_dist = 0.0f;
        return true;
    }

    float px, py, pz;
    vog_entity_world_pos(sel->entity, &px, &py, &pz);
    int lvl = _vg_game->current_level;

    /* Use 3D tunnel & vehicle waypoint graph on Stage 4 (mine.glw) so arrow follows corridors, carts & shaft */
    if (lvl == 4) {
        float wx = out->tx, wy = out->ty, wz = out->tz, pdist = 0.0f;
        int next_n = -1;
        if (mine_find_3d_waypoint(px, py, pz, out->tx, out->ty, out->tz, &wx, &wy, &wz, &pdist, &next_n)) {
            out->tx = wx;
            out->ty = wy;
            out->tz = wz;
            if (out_path_dist) *out_path_dist = pdist;
            return true;
        }
    }

    /* Use corridor pathfinding on walled labyrinth stages (Stage 2 maze & Stage 7 underground dungeon) */
    if (lvl == 2 || lvl == 7) {
        int extra_state = 0;
        if (lvl == 7) {
            struct _tgentity *upblock = find_gent_by_targetname_ci(_vg_game->world, "upblock");
            if (!upblock) upblock = find_gent_ci(_vg_game->world, "upblock");
            if (upblock && (upblock->anim_playing != 0 || upblock->anim_time > 0.05f)) extra_state = 1;
        }
        if (!g_nav.valid || g_nav.world_ptr != _vg_game->world ||
            g_nav.level != lvl || g_nav.extra_state != extra_state) {
            if (lvl == 2) {
                nav_build_for_level(_vg_game->world, lvl, extra_state, 59.9f, 515.0f, 590.0f, 424.0f, 515.0f);
            } else {
                nav_build_for_level(_vg_game->world, lvl, extra_state, 0.0f, -70.0f, 200.0f, -55.0f, 55.0f);
            }
        }
        float way_x = out->tx, way_z = out->tz, pdist = 0.0f;
        if (nav_find_corridor_waypoint(px, pz, out->tx, out->tz, &way_x, &way_z, &pdist)) {
            out->tx = way_x;
            out->tz = way_z;
            if (out_path_dist) *out_path_dist = pdist;
            return true;
        }
    }

    if (out_path_dist) *out_path_dist = dist3(px, py, pz, out->tx, out->ty, out->tz);
    return true;
}

bool vog_arrow_get_waypoint(float *wx, float *wy, float *wz, float *out_path_dist, char *label_buf, size_t label_sz) {
    ArrowTarget tgt;
    float pdist = 0.0f;
    if (!resolve_waypoint_target(&tgt, &pdist)) return false;
    if (wx) *wx = tgt.tx;
    if (wy) *wy = tgt.ty;
    if (wz) *wz = tgt.tz;
    if (out_path_dist) *out_path_dist = pdist;
    if (label_buf && label_sz > 0) snprintf(label_buf, label_sz, "%s", tgt.label);
    return true;
}

/* ==========================================================================
 * Update Tick (F8 Toggle + Smooth Spring Damping)
 * ========================================================================== */

void vog_arrow_tick(void) {
    if (!g_vog_cfg.cheats) return;
    /* DIK_F8 = 66: toggle Crazy Taxi objective arrow under --cheats */
    bool f8 = (_fkeydown(66) != 0);
    if (f8 && !g_f8_prev) {
        g_vog_cfg.arrow = !g_vog_cfg.arrow;
        g_smooth_init = false;
        fprintf(stderr, "[Cheats] Crazy Taxi objective arrow %s (F8).\n", g_vog_cfg.arrow ? "ON" : "OFF");
    }
    g_f8_prev = f8;

    if (!g_vog_cfg.arrow) return;
    float dt = (_vg_fdeltatime > 0.001f && _vg_fdeltatime < 0.2f) ? _vg_fdeltatime : (1.0f / 30.0f);
    g_bob_phase += dt * 4.5f;
    if (g_bob_phase > 628.3185f) g_bob_phase -= 628.3185f;
}

/* ==========================================================================
 * 3D Dreamcast Crazy Taxi Floating Arrow Renderer (OpenGL 2.1 Compat)
 * ========================================================================== */

static void draw_extruded_crazy_arrow(float r, float g, float b) {
    static const float px[7] = {  0.00f,  0.74f,  0.31f,  0.31f, -0.31f, -0.31f, -0.74f };
    static const float pz[7] = { -1.12f, -0.14f, -0.14f,  0.96f,  0.96f, -0.14f, -0.14f };
    const float hy = 0.16f;

    float amb[4]  = { r * 0.42f, g * 0.42f, b * 0.42f, 1.0f };
    float diff[4] = { r, g, b, 1.0f };
    float spec[4] = { 0.85f, 0.90f, 0.85f, 1.0f };
    float emis[4] = { r * 0.16f, g * 0.16f, b * 0.16f, 1.0f };
    glMaterialfv(GL_FRONT_AND_BACK, GL_AMBIENT, amb);
    glMaterialfv(GL_FRONT_AND_BACK, GL_DIFFUSE, diff);
    glMaterialfv(GL_FRONT_AND_BACK, GL_SPECULAR, spec);
    glMaterialfv(GL_FRONT_AND_BACK, GL_EMISSION, emis);
    glMaterialf(GL_FRONT_AND_BACK, GL_SHININESS, 48.0f);

    glBegin(GL_TRIANGLES);
    glNormal3f(0.0f, 1.0f, 0.0f);
    glVertex3f(px[0], hy, pz[0]); glVertex3f(px[6], hy, pz[6]); glVertex3f(px[1], hy, pz[1]);
    glVertex3f(px[5], hy, pz[5]); glVertex3f(px[4], hy, pz[4]); glVertex3f(px[3], hy, pz[3]);
    glVertex3f(px[5], hy, pz[5]); glVertex3f(px[3], hy, pz[3]); glVertex3f(px[2], hy, pz[2]);

    glNormal3f(0.0f, -1.0f, 0.0f);
    glVertex3f(px[0], -hy, pz[0]); glVertex3f(px[1], -hy, pz[1]); glVertex3f(px[6], -hy, pz[6]);
    glVertex3f(px[5], -hy, pz[5]); glVertex3f(px[3], -hy, pz[3]); glVertex3f(px[4], -hy, pz[4]);
    glVertex3f(px[5], -hy, pz[5]); glVertex3f(px[2], -hy, pz[2]); glVertex3f(px[3], -hy, pz[3]);
    glEnd();

    glBegin(GL_QUADS);
    for (int i = 0; i < 7; i++) {
        int j = (i + 1) % 7;
        float ex = px[j] - px[i];
        float ez = pz[j] - pz[i];
        float nx = ez, nz = -ex;
        float nl = sqrtf(nx*nx + nz*nz);
        if (nl > 1e-6f) { nx /= nl; nz /= nl; }
        glNormal3f(nx, 0.0f, nz);
        glVertex3f(px[i],  hy, pz[i]);
        glVertex3f(px[j],  hy, pz[j]);
        glVertex3f(px[j], -hy, pz[j]);
        glVertex3f(px[i], -hy, pz[i]);
    }
    glEnd();

    glDisable(GL_LIGHTING);
    glLineWidth(2.0f);
    glColor4f(0.05f, 0.08f, 0.05f, 0.90f);
    glBegin(GL_LINE_LOOP);
    for (int i = 0; i < 7; i++) glVertex3f(px[i], hy + 0.006f, pz[i]);
    glEnd();
    glBegin(GL_LINE_LOOP);
    for (int i = 0; i < 7; i++) glVertex3f(px[i], -hy - 0.006f, pz[i]);
    glEnd();
    glBegin(GL_LINES);
    for (int i = 0; i < 7; i++) {
        glVertex3f(px[i],  hy + 0.006f, pz[i]);
        glVertex3f(px[i], -hy - 0.006f, pz[i]);
    }
    glEnd();
    glLineWidth(1.0f);
}

void vog_arrow_draw_3d(void) {
    if (!g_vog_cfg.cheats || !g_vog_cfg.arrow || !g_gl_caps.gl_active) return;
    if (!_vg_game || !_vg_game->world || !_vg_game->local_player) return;
    if (_vg_game->current_level <= 0 || _vg_game->local_player->avatar_count <= 0) return;
    if (_vg_game->level_fade_out != 0.0f) return;
    if (_vg_game->fullhud_sprite > 0 && _vg_game->fullhud_sprite < MAX_ENTITIES &&
        g_entities[_vg_game->fullhud_sprite].used && g_entities[_vg_game->fullhud_sprite].alpha > 0.5f) {
        return;
    }

    int32_t cam_h = _vg_game->world->camera;
    if (cam_h <= 0 || cam_h >= MAX_ENTITIES || !g_entities[cam_h].used) return;
    struct _tavatar *sel = get_selected_avatar();
    if (!sel || sel->entity <= 0) return;

    ArrowTarget tgt;
    float path_dist = 0.0f;
    if (!resolve_waypoint_target(&tgt, &path_dist)) return;

    vog_ent_update_world_mat(cam_h);
    const BBEntity *cam = &g_entities[cam_h];
    float px, py, pz;
    vog_entity_world_pos(sel->entity, &px, &py, &pz);

    float dx = tgt.tx - px;
    float dy = tgt.ty - py;
    float dz = tgt.tz - pz;
    float horiz = sqrtf(dx*dx + dz*dz);

    float fx = cam->world_mat[8], fz = cam->world_mat[10];
    float fl = sqrtf(fx*fx + fz*fz);
    if (fl < 1e-5f) { fx = 0.0f; fz = 1.0f; } else { fx /= fl; fz /= fl; }
    float rx = fz, rz = -fx;

    float local_x = dx * rx + dz * rz;
    float local_z = dx * fx + dz * fz;

    float target_yaw = (horiz > 0.15f) ? (atan2f(-local_x, local_z) * RAD2DEG) : g_smooth_yaw;
    float target_pitch = atan2f(dy, horiz > 1.5f ? horiz : 1.5f) * RAD2DEG;
    if (target_pitch >  18.0f) target_pitch =  18.0f;
    if (target_pitch < -18.0f) target_pitch = -18.0f;

    if (!g_smooth_init) {
        g_smooth_yaw = target_yaw;
        g_smooth_pitch = target_pitch;
        g_smooth_init = true;
    } else {
        float diff_y = target_yaw - g_smooth_yaw;
        while (diff_y >  180.0f) diff_y -= 360.0f;
        while (diff_y < -180.0f) diff_y += 360.0f;
        g_smooth_yaw += diff_y * 0.22f;
        g_smooth_pitch += (target_pitch - g_smooth_pitch) * 0.18f;
    }

    float ar = 0.12f, ag = 0.92f, ab = 0.25f;
    uint8_t tr = 120, tg = 255, tb = 135;
    if (tgt.kind == ARROW_ITEM) {
        ar = 1.00f; ag = 0.82f; ab = 0.10f; tr = 255; tg = 230; tb = 90;
    } else if (tgt.kind == ARROW_ACTION) {
        ar = 0.15f; ag = 0.85f; ab = 1.00f; tr = 130; tg = 240; tb = 255;
    } else if (tgt.kind == ARROW_COMBAT) {
        ar = 1.00f; ag = 0.28f; ab = 0.12f; tr = 255; tg = 130; tb = 95;
    }
    if (path_dist < 6.0f) {
        float pulse = 0.5f + 0.5f * sinf(g_bob_phase * 2.2f);
        ar = ar + (1.0f - ar) * 0.35f * pulse;
        ag = ag + (1.0f - ag) * 0.35f * pulse;
        ab = ab + (1.0f - ab) * 0.35f * pulse;
    }

    int vx = 0, vy = 0, vw = 800, vh = 600;
    vog_gfx_get_viewport(&vx, &vy, &vw, &vh);
    float aspect = (vh > 0) ? ((float)vw / (float)vh) : (4.0f / 3.0f);

    glPushAttrib(GL_ALL_ATTRIB_BITS);
    glMatrixMode(GL_PROJECTION);
    glPushMatrix();
    glLoadIdentity();
    float znear = 0.5f, zfar = 20.0f;
    float top = znear * 0.42f;
    float right = top * aspect;
    glFrustum(-right, right, -top, top, znear, zfar);

    glMatrixMode(GL_MODELVIEW);
    glPushMatrix();
    glLoadIdentity();

    glViewport(vx, vy, vw, vh);
    glEnable(GL_SCISSOR_TEST);
    glScissor(vx, vy, vw, vh);
    glClear(GL_DEPTH_BUFFER_BIT);
    glEnable(GL_DEPTH_TEST);
    glDepthFunc(GL_LEQUAL);
    glDepthMask(GL_TRUE);
    glDisable(GL_FOG);
    glDisable(GL_TEXTURE_2D);
    glDisable(GL_CULL_FACE);
    glDisable(GL_COLOR_MATERIAL);
    glDisable(GL_BLEND);
    glEnable(GL_NORMALIZE);
    glShadeModel(GL_SMOOTH);

    glEnable(GL_LIGHTING);
    for (int k = 1; k < 8; k++) glDisable((GLenum)(GL_LIGHT0 + k));
    glEnable(GL_LIGHT0);
    float l_pos[4]  = { 0.4f, 1.0f, 0.7f, 0.0f };
    float l_amb[4]  = { 0.35f, 0.35f, 0.35f, 1.0f };
    float l_diff[4] = { 1.0f, 1.0f, 1.0f, 1.0f };
    float l_spec[4] = { 0.9f, 0.9f, 0.9f, 1.0f };
    float m_amb[4]  = { 0.25f, 0.25f, 0.25f, 1.0f };
    glLightModelfv(GL_LIGHT_MODEL_AMBIENT, m_amb);
    glLightfv(GL_LIGHT0, GL_POSITION, l_pos);
    glLightfv(GL_LIGHT0, GL_AMBIENT, l_amb);
    glLightfv(GL_LIGHT0, GL_DIFFUSE, l_diff);
    glLightfv(GL_LIGHT0, GL_SPECULAR, l_spec);

    float bob = sinf(g_bob_phase) * 0.045f;
    glTranslatef(0.0f, 1.44f + bob, -5.8f);
    glRotatef(32.0f, 1.0f, 0.0f, 0.0f);
    glRotatef(g_smooth_yaw, 0.0f, 1.0f, 0.0f);
    glRotatef(g_smooth_pitch, 1.0f, 0.0f, 0.0f);
    glScalef(0.42f, 0.42f, 0.42f);

    draw_extruded_crazy_arrow(ar, ag, ab);

    glMatrixMode(GL_MODELVIEW);
    glPopMatrix();
    glMatrixMode(GL_PROJECTION);
    glPopMatrix();
    glPopAttrib();

    /* Objective title + detailed current action + full stage plan banner beneath the 3D arrow */
    int gw = vog_gfx_width(), gh = vog_gfx_height();
    int cx = gw / 2;
    int ty_px = (gh * 27) / 100;
    const char *elev_tag = (dy > 3.5f)
        ? ar_tr(" ^CIMA", " ^UP")
        : ((dy < -3.5f) ? ar_tr(" vBAIXO", " vDN") : "");
    char hud_utf8[224], hud_lat[224];
    if (tgt.step_total > 1) {
        snprintf(hud_utf8, sizeof(hud_utf8),
                 g_vog_cfg.tips_en ? "Stage %d (Step %d/%d): %s - %dm%s [L:EN]"
                                   : "Fase %d (Passo %d/%d): %s - %dm%s [L:PT-BR]",
                 _vg_game->current_level, tgt.step_cur, tgt.step_total,
                 tgt.label, (int)lrintf(path_dist), elev_tag);
    } else {
        snprintf(hud_utf8, sizeof(hud_utf8),
                 g_vog_cfg.tips_en ? "Stage %d: %s - %dm%s [L:EN]"
                                   : "Fase %d: %s - %dm%s [L:PT-BR]",
                 _vg_game->current_level, tgt.label, (int)lrintf(path_dist), elev_tag);
    }
    vog_utf8_to_latin1(hud_utf8, hud_lat, sizeof(hud_lat));

    /* Build wrapped Latin-1 banner lines: [0]=title, [1..2]=NOW/AGORA action, [3..4]=Stage Plan */
    char lines[5][288];
    uint8_t lcol[5][3];
    int lcnt = 0;

    snprintf(lines[lcnt], sizeof(lines[lcnt]), "%s", hud_lat);
    lcol[lcnt][0] = tr; lcol[lcnt][1] = tg; lcol[lcnt][2] = tb;
    lcnt++;

    int max_px = gw - 100;
    if (max_px < 320) max_px = 320;

    const char *src_texts[2] = { tgt.hint, tgt.plan };
    const char *prefixes[2]  = { ar_tr("Agora: ", "Now: "), "" };
    const uint8_t cols[2][3] = { { 246, 244, 230 }, { 176, 205, 224 } };

    for (int p = 0; p < 2; p++) {
        if (!src_texts[p] || !src_texts[p][0]) continue;
        char full_utf8[320], full[288];
        snprintf(full_utf8, sizeof(full_utf8), "%s%s", prefixes[p], src_texts[p]);
        vog_utf8_to_latin1(full_utf8, full, sizeof(full));
        int full_w = _fstringwidth(__bbStrConst(full));
        if (full_w <= max_px || lcnt >= 4) {
            snprintf(lines[lcnt], sizeof(lines[lcnt]), "%s", full);
            lcol[lcnt][0] = cols[p][0]; lcol[lcnt][1] = cols[p][1]; lcol[lcnt][2] = cols[p][2];
            lcnt++;
        } else {
            /* Split cleanly near the middle word boundary (already single-byte Latin-1!) */
            size_t len = strlen(full);
            size_t mid = len / 2;
            size_t split = 0, best_dist = len;
            for (size_t i = 1; i + 1 < len; i++) {
                if (full[i] == ' ') {
                    size_t d = (i > mid) ? (i - mid) : (mid - i);
                    if (d < best_dist) { best_dist = d; split = i; }
                }
            }
            if (split > 0) {
                snprintf(lines[lcnt], sizeof(lines[lcnt]), "%.*s", (int)split, full);
                lcol[lcnt][0] = cols[p][0]; lcol[lcnt][1] = cols[p][1]; lcol[lcnt][2] = cols[p][2];
                lcnt++;
                snprintf(lines[lcnt], sizeof(lines[lcnt]), "%s", full + split + 1);
                lcol[lcnt][0] = cols[p][0]; lcol[lcnt][1] = cols[p][1]; lcol[lcnt][2] = cols[p][2];
                lcnt++;
            } else {
                snprintf(lines[lcnt], sizeof(lines[lcnt]), "%s", full);
                lcol[lcnt][0] = cols[p][0]; lcol[lcnt][1] = cols[p][1]; lcol[lcnt][2] = cols[p][2];
                lcnt++;
            }
        }
    }

    int fh = _ffontheight();
    if (fh < 14) fh = 18;
    int box_w = 0;
    for (int i = 0; i < lcnt; i++) {
        int lw = _fstringwidth(__bbStrConst(lines[i]));
        if (lw > box_w) box_w = lw;
    }
    box_w += 26;
    int line_step = fh + 2;
    int box_h = lcnt * line_step + 14;
    int bx0 = cx - box_w / 2;
    int by0 = ty_px - 6;

    /* Translucent dark arcade backing plate so text stays crisp over bright skies and dark rooms */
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
    glColor4f(0.02f, 0.03f, 0.05f, 0.66f);
    glBegin(GL_QUADS);
    glVertex2i(bx0,         by0);
    glVertex2i(bx0 + box_w, by0);
    glVertex2i(bx0 + box_w, by0 + box_h);
    glVertex2i(bx0,         by0 + box_h);
    glEnd();
    glColor4f(ar, ag, ab, 0.68f);
    glBegin(GL_LINE_LOOP);
    glVertex2i(bx0,         by0);
    glVertex2i(bx0 + box_w, by0);
    glVertex2i(bx0 + box_w, by0 + box_h);
    glVertex2i(bx0,         by0 + box_h);
    glEnd();
    glPopMatrix();
    glMatrixMode(GL_PROJECTION);
    glPopMatrix();
    glPopAttrib();

    /* Draw title + NOW instruction + Stage Plan lines with crisp drop shadow */
    int cur_y = ty_px;
    for (int i = 0; i < lcnt; i++) {
        _fcolor(0, 0, 0);
        _ftext(cx + 1, cur_y + 1, __bbStrConst(lines[i]), 1, 0);
        _fcolor(lcol[i][0], lcol[i][1], lcol[i][2]);
        _ftext(cx, cur_y, __bbStrConst(lines[i]), 1, 0);
        cur_y += (i == 0) ? (fh + 4) : line_step;
    }
}
