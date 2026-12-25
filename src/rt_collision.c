/* Blitz3D Collision & Picking Engine (verified against vog_unpacked_image.bin):
 *   - Collisions (0x10006883) / ClearCollisions / EntityType (0x1000acd9) /
 *     EntityRadius (0x1000ae08) / EntityBox (0x1000ae22) / ResetEntity (0x1000acc6)
 *   - Continuous swept-sphere + depenetration collision matching World::checkCollisions (0x1003ab20):
 *     methods:   1=sphere-sphere, 2=sphere-poly (terrain fast-path + AABB-culled meshes), 3=sphere-box
 *     responses: 1=stop, 2=full slide, 3=slide-no-down (horizontal/slope-stable slide)
 *   - EntityPickMode (0x1000adb8, geom + obscurer) / LinePick (0x10008b32, swept radius + modes 1/2/3) /
 *     CameraPick (0x1000895a, frustum + zoom) / World::checkLOS helper for EntityVisible (0x1003a910)
 */
#include "vog_scene_int.h"

#include <math.h>
#include <string.h>

typedef struct ColRule {
    int32_t src_type;
    int32_t dst_type;
    int method;   /* 1=sphere-sphere, 2=sphere-poly, 3=sphere-box */
    int response; /* 1=stop, 2=slide, 3=slide-no-down */
} ColRule;

#define MAX_COL_RULES 128
static ColRule g_col_rules[MAX_COL_RULES];
static int g_col_rule_count = 0;

/* Last pick result (only updated by LinePick / CameraPick, NEVER by EntityVisible!) */
static int32_t g_picked_ent = 0;
static float g_picked_x = 0, g_picked_y = 0, g_picked_z = 0;
static float g_picked_nx = 0, g_picked_ny = 1, g_picked_nz = 0;

void vog_collision_reset(void) {
    g_col_rule_count = 0;
    g_picked_ent = 0;
}

void _fclearcollisions(void) {
    g_col_rule_count = 0;
}

void _fcollisions(int32_t src_type, int32_t dest_type, int32_t method, int32_t response) {
    if (g_col_rule_count >= MAX_COL_RULES) return;
    g_col_rules[g_col_rule_count++] = (ColRule){src_type, dest_type, method, response};
}

void _fentitytype(int32_t entity, int32_t collision_type, int32_t recursive) {
    if (entity <= 0 || entity >= MAX_ENTITIES || !g_entities[entity].used) return;
    g_entities[entity].col_type = collision_type;
    if (recursive) {
        for (int32_t c = g_entities[entity].first_child; c > 0; c = g_entities[c].next_sibling) {
            _fentitytype(c, collision_type, 1);
        }
    }
}

void _fentityradius(int32_t entity, float radius) {
    if (entity <= 0 || entity >= MAX_ENTITIES || !g_entities[entity].used) return;
    g_entities[entity].col_rx = (radius > 0.0f) ? radius : 1.0f;
    g_entities[entity].col_ry = g_entities[entity].col_rx;
}

void _fentitybox(int32_t entity, float x, float y, float z, float width, float height, float depth) {
    if (entity <= 0 || entity >= MAX_ENTITIES || !g_entities[entity].used) return;
    BBEntity *e = &g_entities[entity];
    /* Match Box::update(x+w, y+h, z+d) @ 0x1000ae79: normalize min/max even if dims < 0! */
    float x0 = fminf(x, x + width),  x1 = fmaxf(x, x + width);
    float y0 = fminf(y, y + height), y1 = fmaxf(y, y + height);
    float z0 = fminf(z, z + depth),  z1 = fmaxf(z, z + depth);
    e->col_bx = x0; e->col_by = y0; e->col_bz = z0;
    e->col_bw = x1 - x0; e->col_bh = y1 - y0; e->col_bd = z1 - z0;
    e->has_col_box = true;
}

void _fresetentity(int32_t entity) {
    if (entity <= 0 || entity >= MAX_ENTITIES || !g_entities[entity].used) return;
    vog_ent_update_world_mat(entity);
    BBEntity *e = &g_entities[entity];
    /* Exact Blitz3D Object::reset @ 0x10045da0:
     * Clears collisions and resets collision sweep prev_pos ONLY — NEVER clears CaptureWorld
     * render-tween state (captured @ +0xf4), otherwise _favatarloop's per-tick ResetEntity()
     * disables 60 FPS tweening on walking characters and causes 30 Hz judder/fuzziness! */
    e->prev_wx = e->world_mat[12];
    e->prev_wy = e->world_mat[13];
    e->prev_wz = e->world_mat[14];
    e->col_hit_count = 0;
}

int32_t _fcountcollisions(int32_t entity) {
    if (entity <= 0 || entity >= MAX_ENTITIES || !g_entities[entity].used) return 0;
    return g_entities[entity].col_hit_count;
}

int32_t _fcollisionentity(int32_t entity, int32_t index) {
    if (entity <= 0 || entity >= MAX_ENTITIES || !g_entities[entity].used) return 0;
    if (index < 1 || index > g_entities[entity].col_hit_count) return 0;
    return g_entities[entity].col_hits[index - 1].entity;
}

float _fcollisionnx(int32_t entity, int32_t index) {
    if (entity <= 0 || entity >= MAX_ENTITIES || index < 1 || index > g_entities[entity].col_hit_count) return 0.0f;
    return g_entities[entity].col_hits[index - 1].nx;
}
float _fcollisionny(int32_t entity, int32_t index) {
    if (entity <= 0 || entity >= MAX_ENTITIES || index < 1 || index > g_entities[entity].col_hit_count) return 0.0f;
    return g_entities[entity].col_hits[index - 1].ny;
}
float _fcollisionnz(int32_t entity, int32_t index) {
    if (entity <= 0 || entity >= MAX_ENTITIES || index < 1 || index > g_entities[entity].col_hit_count) return 0.0f;
    return g_entities[entity].col_hits[index - 1].nz;
}

/* ==========================================================================
 * Geometry Primitives: Closest Point, Ray-AABB, Ray-Triangle & Swept-Sphere
 * ========================================================================== */

static void closest_pt_triangle(float px, float py, float pz,
                                float ax, float ay, float az,
                                float bx, float by, float bz,
                                float cx, float cy, float cz,
                                float *ox, float *oy, float *oz) {
    float abx = bx - ax, aby = by - ay, abz = bz - az;
    float acx = cx - ax, acy = cy - ay, acz = cz - az;
    float apx = px - ax, apy = py - ay, apz = pz - az;
    float d1 = abx * apx + aby * apy + abz * apz;
    float d2 = acx * apx + acy * apy + acz * apz;
    if (d1 <= 0.0f && d2 <= 0.0f) { *ox = ax; *oy = ay; *oz = az; return; }

    float bpx = px - bx, bpy = py - by, bpz = pz - bz;
    float d3 = abx * bpx + aby * bpy + abz * bpz;
    float d4 = acx * bpx + acy * bpy + acz * bpz;
    if (d3 >= 0.0f && d4 <= d3) { *ox = bx; *oy = by; *oz = bz; return; }

    float vc = d1 * d4 - d3 * d2;
    if (vc <= 0.0f && d1 >= 0.0f && d3 <= 0.0f) {
        float v = d1 / (d1 - d3);
        *ox = ax + v * abx; *oy = ay + v * aby; *oz = az + v * abz; return;
    }

    float cpx = px - cx, cpy = py - cy, cpz = pz - cz;
    float d5 = abx * cpx + aby * cpy + abz * cpz;
    float d6 = acx * cpx + acy * cpy + acz * cpz;
    if (d6 >= 0.0f && d5 <= d6) { *ox = cx; *oy = cy; *oz = cz; return; }

    float vb = d5 * d2 - d1 * d6;
    if (vb <= 0.0f && d2 >= 0.0f && d6 <= 0.0f) {
        float w = d2 / (d2 - d6);
        *ox = ax + w * acx; *oy = ay + w * acy; *oz = az + w * acz; return;
    }

    float va = d3 * d6 - d5 * d4;
    if (va <= 0.0f && (d4 - d3) >= 0.0f && (d5 - d6) >= 0.0f) {
        float w = (d4 - d3) / ((d4 - d3) + (d5 - d6));
        *ox = bx + w * (cx - bx); *oy = by + w * (cy - by); *oz = bz + w * (cz - bz); return;
    }

    float denom = 1.0f / (va + vb + vc);
    float v = vb * denom;
    float w = vc * denom;
    *ox = ax + abx * v + acx * w;
    *oy = ay + aby * v + acy * w;
    *oz = az + abz * v + acz * w;
}

static bool point_in_triangle(float px, float py, float pz,
                              float ax, float ay, float az,
                              float bx, float by, float bz,
                              float cx, float cy, float cz) {
    float v0x = cx - ax, v0y = cy - ay, v0z = cz - az;
    float v1x = bx - ax, v1y = by - ay, v1z = bz - az;
    float v2x = px - ax, v2y = py - ay, v2z = pz - az;
    float dot00 = v0x*v0x + v0y*v0y + v0z*v0z;
    float dot01 = v0x*v1x + v0y*v1y + v0z*v1z;
    float dot02 = v0x*v2x + v0y*v2y + v0z*v2z;
    float dot11 = v1x*v1x + v1y*v1y + v1z*v1z;
    float dot12 = v1x*v2x + v1y*v2y + v1z*v2z;
    float denom = dot00 * dot11 - dot01 * dot01;
    if (fabsf(denom) < 1e-12f) return false;
    float inv = 1.0f / denom;
    float u = (dot11 * dot02 - dot01 * dot12) * inv;
    float v = (dot00 * dot12 - dot01 * dot02) * inv;
    return (u >= -1e-4f) && (v >= -1e-4f) && (u + v <= 1.0001f);
}

static bool solve_lowest_root(float a, float b, float c, float max_r, float *out_r) {
    float disc = b * b - 4.0f * a * c;
    if (disc < 0.0f || fabsf(a) < 1e-10f) return false;
    float sq = sqrtf(disc);
    float r1 = (-b - sq) / (2.0f * a);
    float r2 = (-b + sq) / (2.0f * a);
    if (r1 > r2) { float tmp = r1; r1 = r2; r2 = tmp; }
    /* Real Blitz3D Collision::edgeTest/sphereCollide (0x10055e75..0x10055e9c):
     * ONLY accept the entry root min(r1, r2) in [0, max_r); never accept the exit root r2,
     * otherwise projectiles starting overlapping a caster vertex/edge self-hit while exiting! */
    if (r1 >= 0.0f && r1 < max_r) { *out_r = r1; return true; }
    return false;
}

/* Continuous swept unit-sphere (radius r) moving along p0 -> p0 + v against triangle (a, b, c).
 * Returns true if hit in t in [0, max_t), setting out_t, contact point (cx,cy,cz), and outward normal. */
static bool sweep_sphere_tri(float px, float py, float pz,
                             float vx, float vy, float vz, float r,
                             float ax, float ay, float az,
                             float bx, float by, float bz,
                             float cx, float cy, float cz,
                             float max_t, float *out_t,
                             float *ocx, float *ocy, float *ocz,
                             float *onx, float *ony, float *onz) {
    /* Triangle plane normal (LH CW outward: cross(b - a, c - a), verified @ 0x10055f84..0x10055fb7) */
    float e1x = bx - ax, e1y = by - ay, e1z = bz - az;
    float e2x = cx - ax, e2y = cy - ay, e2z = cz - az;
    float nx = e1y * e2z - e1z * e2y;
    float ny = e1z * e2x - e1x * e2z;
    float nz = e1x * e2y - e1y * e2x;
    float nl = sqrtf(nx*nx + ny*ny + nz*nz);
    if (nl < 1e-7f) return false;
    nx /= nl; ny /= nl; nz /= nl;

    /* Real Blitz3D Collision::triangleCollide (0x10055fe2..0x10056016):
     * Front-face-only collision! Reject triangles facing along or away from motion
     * (dot(n, v) >= 0) so projectiles spawning near/inside a caster exit cleanly! */
    float ndotv = nx*vx + ny*vy + nz*vz;
    if (ndotv >= 0.0f) return false;

    float signed_dist = (px - ax)*nx + (py - ay)*ny + (pz - az)*nz;
    /* Since ndotv < 0, t0 <= t1 strictly. */
    float t0 = (r - signed_dist) / ndotv;
    float t1 = (-r - signed_dist) / ndotv;
    if (t0 > max_t || t1 < 0.0f) return false;

    /* Check interior plane hit at t0 (including tiny grazing front margin for stable floor contact) */
    if ((t0 >= 0.0f && t0 < max_t) || (t0 < 0.0f && signed_dist >= r - 0.01f)) {
        float hit_t = (t0 > 0.0f) ? t0 : 0.0f;
        float ipx = px + vx * hit_t - nx * r;
        float ipy = py + vy * hit_t - ny * r;
        float ipz = pz + vz * hit_t - nz * r;
        if (point_in_triangle(ipx, ipy, ipz, ax, ay, az, bx, by, bz, cx, cy, cz)) {
            *out_t = hit_t;
            *ocx = ipx; *ocy = ipy; *ocz = ipz;
            *onx = nx; *ony = ny; *onz = nz;
            return true;
        }
    }

    /* Check swept sphere vs 3 vertices and 3 edges */
    float best_t = max_t;
    bool hit = false;
    float hcx = 0, hcy = 0, hcz = 0;
    float v2 = vx*vx + vy*vy + vz*vz;
    float r2 = r * r;

    float verts[3][3] = {{ax, ay, az}, {bx, by, bz}, {cx, cy, cz}};
    for (int i = 0; i < 3; i++) {
        float dx = px - verts[i][0], dy = py - verts[i][1], dz = pz - verts[i][2];
        float b = 2.0f * (vx*dx + vy*dy + vz*dz);
        float c = dx*dx + dy*dy + dz*dz - r2;
        float rt;
        if (solve_lowest_root(v2, b, c, best_t, &rt)) {
            best_t = rt; hit = true;
            hcx = verts[i][0]; hcy = verts[i][1]; hcz = verts[i][2];
        }
    }

    for (int i = 0; i < 3; i++) {
        int j = (i + 1) % 3;
        float p1x = verts[i][0], p1y = verts[i][1], p1z = verts[i][2];
        float ex = verts[j][0] - p1x, ey = verts[j][1] - p1y, ez = verts[j][2] - p1z;
        float bvx = p1x - px, bvy = p1y - py, bvz = p1z - pz;
        float e2 = ex*ex + ey*ey + ez*ez;
        float edv = ex*vx + ey*vy + ez*vz;
        float edb = ex*bvx + ey*bvy + ez*bvz;
        float a = e2 * (-v2) + edv * edv;
        float b = e2 * (2.0f * (vx*bvx + vy*bvy + vz*bvz)) - 2.0f * edv * edb;
        float c = e2 * (r2 - (bvx*bvx + bvy*bvy + bvz*bvz)) + edb * edb;
        float rt;
        if (solve_lowest_root(a, b, c, best_t, &rt)) {
            float f = (edv * rt - edb) / e2;
            if (f >= 0.0f && f <= 1.0f) {
                best_t = rt; hit = true;
                hcx = p1x + f * ex; hcy = p1y + f * ey; hcz = p1z + f * ez;
            }
        }
    }

    if (hit) {
        float sx = px + vx * best_t - hcx;
        float sy = py + vy * best_t - hcy;
        float sz = pz + vz * best_t - hcz;
        float sl = sqrtf(sx*sx + sy*sy + sz*sz);
        if (sl > 1e-6f) { sx /= sl; sy /= sl; sz /= sl; }
        else { sx = nx; sy = ny; sz = nz; }
        *out_t = best_t;
        *ocx = hcx; *ocy = hcy; *ocz = hcz;
        *onx = sx; *ony = sy; *onz = sz;
        return true;
    }
    return false;
}

/* Extract orthonormalized rigid basis (no scale, matching World::hitTest @ 0x1003a594..0x1003a658) */
static void extract_rigid_basis(const float wm[16], float R[9], float pos[3]) {
    pos[0] = wm[12]; pos[1] = wm[13]; pos[2] = wm[14];
    for (int col = 0; col < 3; col++) {
        float x = wm[col * 4 + 0], y = wm[col * 4 + 1], z = wm[col * 4 + 2];
        float l = sqrtf(x*x + y*y + z*z);
        if (l > 1e-6f) { R[col * 3 + 0] = x / l; R[col * 3 + 1] = y / l; R[col * 3 + 2] = z / l; }
        else { R[col * 3 + 0] = (col == 0); R[col * 3 + 1] = (col == 1); R[col * 3 + 2] = (col == 2); }
    }
}

/* Exact Blitz3D Method 3 (Oriented Bounding Box) swept-sphere collision:
 * Verified against World::hitTest (0x1003a580..0x1003a84e) & Collision::boxCollide (0x10056a60):
 * transforms swept sphere into dst's orthonormalized rigid local frame and tests all 12 outward
 * box triangles via sweep_sphere_tri, then rotates contact & normal back to world space! */
static bool sweep_sphere_obb(float px, float py, float pz,
                             float vx, float vy, float vz, float r,
                             const BBEntity *dst, float max_t,
                             float *out_t, float *ocx, float *ocy, float *ocz,
                             float *onx, float *ony, float *onz) {
    float R[9], pos[3];
    extract_rigid_basis(dst->world_mat, R, pos);
    float rx0 = px - pos[0], ry0 = py - pos[1], rz0 = pz - pos[2];
    float lpx = R[0]*rx0 + R[1]*ry0 + R[2]*rz0;
    float lpy = R[3]*rx0 + R[4]*ry0 + R[5]*rz0;
    float lpz = R[6]*rx0 + R[7]*ry0 + R[8]*rz0;
    float lvx = R[0]*vx + R[1]*vy + R[2]*vz;
    float lvy = R[3]*vx + R[4]*vy + R[5]*vz;
    float lvz = R[6]*vx + R[7]*vy + R[8]*vz;

    float x0 = dst->col_bx, x1 = dst->col_bx + dst->col_bw;
    float y0 = dst->col_by, y1 = dst->col_by + dst->col_bh;
    float z0 = dst->col_bz, z1 = dst->col_bz + dst->col_bd;
    /* Fast local expanded-AABB reject before 12-triangle exact boxCollide */
    if (fmaxf(lpx, lpx + lvx) + r < x0 || fminf(lpx, lpx + lvx) - r > x1 ||
        fmaxf(lpy, lpy + lvy) + r < y0 || fminf(lpy, lpy + lvy) - r > y1 ||
        fmaxf(lpz, lpz + lvz) + r < z0 || fminf(lpz, lpz + lvz) - r > z1) {
        return false;
    }

    const float v[8][3] = {
        {x0, y0, z0}, {x1, y0, z0}, {x1, y1, z0}, {x0, y1, z0},
        {x0, y0, z1}, {x1, y0, z1}, {x1, y1, z1}, {x0, y1, z1},
    };
    /* 12 LH CW outward triangles (verified cross(b-a, c-a) points strictly outward!) */
    static const int tris[12][3] = {
        {3,2,1}, {3,1,0}, /* -Z */
        {6,7,4}, {6,4,5}, /* +Z */
        {7,3,0}, {7,0,4}, /* -X */
        {2,6,5}, {2,5,1}, /* +X */
        {7,6,2}, {7,2,3}, /* +Y */
        {0,1,5}, {0,5,4}, /* -Y */
    };
    float best_t = max_t;
    bool hit = false;
    float lcx = 0, lcy = 0, lcz = 0, lnx = 0, lny = 1, lnz = 0;
    for (int i = 0; i < 12; i++) {
        const float *a = v[tris[i][0]], *b = v[tris[i][1]], *c = v[tris[i][2]];
        float rt, cx, cy, cz, nx, ny, nz;
        if (sweep_sphere_tri(lpx, lpy, lpz, lvx, lvy, lvz, r,
                             a[0], a[1], a[2], b[0], b[1], b[2], c[0], c[1], c[2],
                             best_t, &rt, &cx, &cy, &cz, &nx, &ny, &nz)) {
            best_t = rt; hit = true;
            lcx = cx; lcy = cy; lcz = cz;
            lnx = nx; lny = ny; lnz = nz;
        }
    }
    if (!hit) return false;
    *out_t = best_t;
    *ocx = pos[0] + R[0]*lcx + R[3]*lcy + R[6]*lcz;
    *ocy = pos[1] + R[1]*lcx + R[4]*lcy + R[7]*lcz;
    *ocz = pos[2] + R[2]*lcx + R[5]*lcy + R[8]*lcz;
    *onx = R[0]*lnx + R[3]*lny + R[6]*lnz;
    *ony = R[1]*lnx + R[4]*lny + R[7]*lnz;
    *onz = R[2]*lnx + R[5]*lny + R[8]*lnz;
    return true;
}

static bool ray_aabb_hit(float ox, float oy, float oz, float dx, float dy, float dz,
                         float bminx, float bminy, float bminz,
                         float bmaxx, float bmaxy, float bmaxz,
                         float max_t, float *out_t, float *onx, float *ony, float *onz) {
    float tmin = 0.0f, tmax = max_t;
    float nx = 0.0f, ny = 0.0f, nz = 0.0f;
    float o[3] = {ox, oy, oz}, d[3] = {dx, dy, dz};
    float mn[3] = {bminx, bminy, bminz}, mx[3] = {bmaxx, bmaxy, bmaxz};
    for (int a = 0; a < 3; a++) {
        if (fabsf(d[a]) < 1e-8f) {
            if (o[a] < mn[a] || o[a] > mx[a]) return false;
        } else {
            float inv = 1.0f / d[a];
            float t1 = (mn[a] - o[a]) * inv;
            float t2 = (mx[a] - o[a]) * inv;
            float sgn = -1.0f;
            if (t1 > t2) { float tmp = t1; t1 = t2; t2 = tmp; sgn = 1.0f; }
            if (t1 > tmin) {
                tmin = t1;
                nx = (a == 0) ? sgn : 0.0f;
                ny = (a == 1) ? sgn : 0.0f;
                nz = (a == 2) ? sgn : 0.0f;
            }
            if (t2 < tmax) tmax = t2;
            if (tmin > tmax) return false;
        }
    }
    if (tmin < 0.0f || tmin > max_t) return false;
    if (out_t) *out_t = tmin;
    if (onx) *onx = nx;
    if (ony) *ony = ny;
    if (onz) *onz = nz;
    return true;
}

static bool ray_tri_hit(float ox, float oy, float oz, float dx, float dy, float dz,
                        float ax, float ay, float az, float bx, float by, float bz, float cx, float cy, float cz,
                        float max_t, float *out_t, float *onx, float *ony, float *onz) {
    float e1x = bx - ax, e1y = by - ay, e1z = bz - az;
    float e2x = cx - ax, e2y = cy - ay, e2z = cz - az;
    float hx = dy * e2z - dz * e2y;
    float hy = dz * e2x - dx * e2z;
    float hz = dx * e2y - dy * e2x;
    float a = e1x * hx + e1y * hy + e1z * hz;
    if (fabsf(a) < 1e-7f) return false;
    float f = 1.0f / a;
    float sx = ox - ax, sy = oy - ay, sz = oz - az;
    float u = f * (sx * hx + sy * hy + sz * hz);
    if (u < 0.0f || u > 1.0f) return false;
    float qx = sy * e1z - sz * e1y;
    float qy = sz * e1x - sx * e1z;
    float qz = sx * e1y - sy * e1x;
    float v = f * (dx * qx + dy * qy + dz * qz);
    if (v < 0.0f || u + v > 1.0f) return false;
    float t = f * (e2x * qx + e2y * qy + e2z * qz);
    if (t < 0.0f || t > max_t) return false;
    /* Geometric normal */
    float nx = e1y * e2z - e1z * e2y;
    float ny = e1z * e2x - e1x * e2z;
    float nz = e1x * e2y - e1y * e2x;
    float nl = sqrtf(nx * nx + ny * ny + nz * nz);
    if (nl > 1e-6f) { nx /= nl; ny /= nl; nz /= nl; }
    if (nx * dx + ny * dy + nz * dz > 0.0f) { nx = -nx; ny = -ny; nz = -nz; }
    *out_t = t; *onx = nx; *ony = ny; *onz = nz;
    return true;
}

static void record_col_hit(BBEntity *src, int32_t dst_h, float hx, float hy, float hz, float nx, float ny, float nz) {
    if (src->col_hit_count >= MAX_COL_HITS) return;
    src->col_hits[src->col_hit_count++] = (BBColHit){dst_h, hx, hy, hz, nx, ny, nz};
}

static void world_aabb_of(int32_t h, float bmin[3], float bmax[3]) {
    BBEntity *e = &g_entities[h];
    vog_ent_update_world_mat(h);
    if (!e->aabb_valid) vog_ent_recompute_aabb(h);
    float mn[3] = {1e30f, 1e30f, 1e30f};
    float mx[3] = {-1e30f, -1e30f, -1e30f};
    for (int i = 0; i < 8; i++) {
        float lx = (i & 1) ? e->aabb_max[0] : e->aabb_min[0];
        float ly = (i & 2) ? e->aabb_max[1] : e->aabb_min[1];
        float lz = (i & 4) ? e->aabb_max[2] : e->aabb_min[2];
        float wx, wy, wz;
        vog_mat4_transform_pt(e->world_mat, lx, ly, lz, &wx, &wy, &wz);
        if (wx < mn[0]) mn[0] = wx;
        if (wx > mx[0]) mx[0] = wx;
        if (wy < mn[1]) mn[1] = wy;
        if (wy > mx[1]) mx[1] = wy;
        if (wz < mn[2]) mn[2] = wz;
        if (wz > mx[2]) mx[2] = wz;
    }
    memcpy(bmin, mn, 12); memcpy(bmax, mx, 12);
}

/* ==========================================================================
 * Continuous Swept Sphere/Ellipsoid Collision Step (World::checkCollisions)
 * ========================================================================== */

typedef struct SweepHit {
    bool hit;
    float t;
    int32_t dst_h;
    int response;
    float cx, cy, cz;
    float nx, ny, nz;
} SweepHit;

/* Per-step collision spatial cache: avoids scanning MAX_ENTITIES (12.8 MB!) per rule/pass! */
#define MAX_COL_TYPES 32
typedef struct ColCacheEntry {
    int32_t ent;
    float bmin[3], bmax[3];
    float inv_mat[16];
    bool has_aabb;
    bool has_inv;
} ColCacheEntry;

static ColCacheEntry g_col_cache[MAX_ENTITIES];
static int32_t       g_col_buckets[MAX_COL_TYPES][MAX_ENTITIES];
static int           g_col_bucket_cnt[MAX_COL_TYPES];
static int32_t       g_col_srcs[MAX_ENTITIES];
static int           g_col_src_cnt = 0;

static void build_col_cache(void) {
    memset(g_col_bucket_cnt, 0, sizeof(g_col_bucket_cnt));
    g_col_src_cnt = 0;

    uint32_t src_mask = 0, dst_mask = 0;
    for (int r = 0; r < g_col_rule_count; r++) {
        int st = g_col_rules[r].src_type;
        int dt = g_col_rules[r].dst_type;
        if (st > 0 && st < MAX_COL_TYPES) src_mask |= (1u << st);
        if (dt > 0 && dt < MAX_COL_TYPES) dst_mask |= (1u << dt);
    }

    int32_t lim = g_max_ent;
    for (int32_t i = 1; i <= lim; i++) {
        BBEntity *e = &g_entities[i];
        if (!e->used) continue;
        e->col_hit_count = 0;
        int ct = e->col_type;
        if (ct <= 0 || ct >= MAX_COL_TYPES) continue;
        vog_ent_update_world_mat(i);
        if (!vog_ent_effectively_visible(i)) continue;
        if (src_mask & (1u << ct)) {
            g_col_srcs[g_col_src_cnt++] = i;
        }
        if (dst_mask & (1u << ct)) {
            ColCacheEntry *ce = &g_col_cache[i];
            ce->ent = i;
            ce->has_aabb = false;
            ce->has_inv = false;
            if (e->surf_count > 0) {
                world_aabb_of(i, ce->bmin, ce->bmax);
                ce->has_aabb = true;
                if (e->kind == ENT_TERRAIN && e->terrain) {
                    vog_mat4_inv(ce->inv_mat, e->world_mat);
                    ce->has_inv = true;
                }
            }
            g_col_buckets[ct][g_col_bucket_cnt[ct]++] = i;
        }
    }
}

static void sweep_against_rules(int32_t si, float px, float py, float pz,
                                float vx, float vy, float vz, float rx,
                                SweepHit *best) {
    BBEntity *src = &g_entities[si];
    float sminx = fminf(px, px + vx) - rx, smaxx = fmaxf(px, px + vx) + rx;
    float sminy = fminf(py, py + vy) - rx, smaxy = fmaxf(py, py + vy) + rx;
    float sminz = fminf(pz, pz + vz) - rx, smaxz = fmaxf(pz, pz + vz) + rx;

    for (int r = 0; r < g_col_rule_count; r++) {
        const ColRule *cr = &g_col_rules[r];
        if (cr->src_type != src->col_type) continue;
        int dt = cr->dst_type;
        if (dt <= 0 || dt >= MAX_COL_TYPES) continue;
        int cnt = g_col_bucket_cnt[dt];
        const int32_t *bucket = g_col_buckets[dt];

        for (int bi = 0; bi < cnt; bi++) {
            int32_t di = bucket[bi];
            if (di == si) continue;
            BBEntity *dst = &g_entities[di];
            const ColCacheEntry *ce = &g_col_cache[di];

            if (cr->method == 1) {
                /* Swept sphere vs sphere */
                float dr = (dst->col_rx > 0.0f ? dst->col_rx : 1.0f) + rx;
                float fx = px - dst->world_mat[12];
                float fy = py - dst->world_mat[13];
                float fz = pz - dst->world_mat[14];
                float a = vx*vx + vy*vy + vz*vz;
                float b = 2.0f * (fx*vx + fy*vy + fz*vz);
                float c = fx*fx + fy*fy + fz*fz - dr*dr;
                float rt;
                if (solve_lowest_root(a, b, c, best->t, &rt)) {
                    float nx = px + vx*rt - dst->world_mat[12];
                    float ny = py + vy*rt - dst->world_mat[13];
                    float nz = pz + vz*rt - dst->world_mat[14];
                    float nl = sqrtf(nx*nx + ny*ny + nz*nz);
                    if (nl > 1e-6f) { nx /= nl; ny /= nl; nz /= nl; }
                    best->hit = true; best->t = rt; best->dst_h = di; best->response = cr->response;
                    best->nx = nx; best->ny = ny; best->nz = nz;
                    best->cx = px + vx*rt - nx*rx; best->cy = py + vy*rt - ny*rx; best->cz = pz + vz*rt - nz*rx;
                }
            } else if (cr->method == 3) {
                /* Exact Blitz3D Method 3: Swept sphere vs Oriented Bounding Box (World::hitTest @ 0x1003a580)!
                 * Every Object defaults to coll_box = [-1,-1,-1]..[+1,+1,+1] (0x10045536), so Ghosts (col_type=9)
                 * and Teodor's rotated Shield (col_type=8) collide accurately at all angles! */
                float rt, hcx, hcy, hcz, nx, ny, nz;
                if (sweep_sphere_obb(px, py, pz, vx, vy, vz, rx, dst, best->t,
                                     &rt, &hcx, &hcy, &hcz, &nx, &ny, &nz)) {
                    best->hit = true; best->t = rt; best->dst_h = di; best->response = cr->response;
                    best->nx = nx; best->ny = ny; best->nz = nz;
                    best->cx = hcx; best->cy = hcy; best->cz = hcz;
                }
            } else if (cr->method == 2 && dst->kind == ENT_TERRAIN && dst->terrain && dst->surf_count > 0) {
                if (ce->has_aabb && (smaxx < ce->bmin[0] || sminx > ce->bmax[0] ||
                                     smaxy < ce->bmin[1] || sminy > ce->bmax[1] ||
                                     smaxz < ce->bmin[2] || sminz > ce->bmax[2])) {
                    continue;
                }
                float l0x, l0y, l0z, l1x, l1y, l1z;
                vog_mat4_transform_pt(ce->inv_mat, px, py, pz, &l0x, &l0y, &l0z);
                vog_mat4_transform_pt(ce->inv_mat, px + vx, py + vy, pz + vz, &l1x, &l1y, &l1z);
                int gs = dst->terrain->grid_size;
                BBSurface *sf = &g_surfaces[dst->surfs[0]];
                float step_x = (gs > 1 && sf->v_count >= 2) ? (sf->verts[1].x - sf->verts[0].x) : 1.0f;
                if (step_x < 0.01f) step_x = 1.0f;
                float rad_cells = (rx / (fabsf(dst->sx) > 1e-3f ? fabsf(dst->sx) : 1.0f)) / step_x + 2.0f;
                int gx0 = (int)floorf((fminf(l0x, l1x)) / step_x - rad_cells);
                int gx1 = (int)ceilf((fmaxf(l0x, l1x)) / step_x + rad_cells);
                int gz0 = (int)floorf((fminf(l0z, l1z)) / step_x - rad_cells);
                int gz1 = (int)ceilf((fmaxf(l0z, l1z)) / step_x + rad_cells);
                if (gx0 < 0) gx0 = 0;
                if (gx1 > gs - 2) gx1 = gs - 2;
                if (gz0 < 0) gz0 = 0;
                if (gz1 > gs - 2) gz1 = gs - 2;
                for (int gz = gz0; gz <= gz1; gz++) {
                    for (int gx = gx0; gx <= gx1; gx++) {
                        int quad = gz * (gs - 1) + gx;
                        for (int k = 0; k < 2; k++) {
                            int t = (quad * 2 + k) * 3;
                            if (t + 2 >= sf->i_count) continue;
                            const BBVertex *v0 = &sf->verts[sf->indices[t]];
                            const BBVertex *v1 = &sf->verts[sf->indices[t + 1]];
                            const BBVertex *v2 = &sf->verts[sf->indices[t + 2]];
                            float ax, ay, az, bx, by, bz, cx, cy, cz;
                            vog_mat4_transform_pt(dst->world_mat, v0->x, v0->y, v0->z, &ax, &ay, &az);
                            vog_mat4_transform_pt(dst->world_mat, v1->x, v1->y, v1->z, &bx, &by, &bz);
                            vog_mat4_transform_pt(dst->world_mat, v2->x, v2->y, v2->z, &cx, &cy, &cz);
                            float rt, hcx, hcy, hcz, nx, ny, nz;
                            if (sweep_sphere_tri(px, py, pz, vx, vy, vz, rx,
                                                 ax, ay, az, bx, by, bz, cx, cy, cz,
                                                 best->t, &rt, &hcx, &hcy, &hcz, &nx, &ny, &nz)) {
                                best->hit = true; best->t = rt; best->dst_h = di; best->response = cr->response;
                                best->cx = hcx; best->cy = hcy; best->cz = hcz;
                                best->nx = nx; best->ny = ny; best->nz = nz;
                            }
                        }
                    }
                }
            } else if (cr->method == 2 && dst->surf_count > 0) {
                if (ce->has_aabb && (smaxx < ce->bmin[0] || sminx > ce->bmax[0] ||
                                     smaxy < ce->bmin[1] || sminy > ce->bmax[1] ||
                                     smaxz < ce->bmin[2] || sminz > ce->bmax[2])) {
                    continue;
                }
                for (int s = 0; s < dst->surf_count; s++) {
                    BBSurface *sf = &g_surfaces[dst->surfs[s]];
                    /* Real Blitz3D MeshModel::Rep::getCollider (0x10044260) caches static bind-pose
                     * geometry and NEVER collides against skeletal bone-skinned vertices! */
                    bool use_bind = sf->skinned;
                    for (int t = 0; t + 2 < sf->i_count; t += 3) {
                        const BBVertex *v0 = &sf->verts[sf->indices[t]];
                        const BBVertex *v1 = &sf->verts[sf->indices[t + 1]];
                        const BBVertex *v2 = &sf->verts[sf->indices[t + 2]];
                        float ax, ay, az, bx, by, bz, cx, cy, cz;
                        if (use_bind) {
                            vog_mat4_transform_pt(dst->world_mat, v0->bx, v0->by, v0->bz, &ax, &ay, &az);
                            vog_mat4_transform_pt(dst->world_mat, v1->bx, v1->by, v1->bz, &bx, &by, &bz);
                            vog_mat4_transform_pt(dst->world_mat, v2->bx, v2->by, v2->bz, &cx, &cy, &cz);
                        } else {
                            vog_mat4_transform_pt(dst->world_mat, v0->x, v0->y, v0->z, &ax, &ay, &az);
                            vog_mat4_transform_pt(dst->world_mat, v1->x, v1->y, v1->z, &bx, &by, &bz);
                            vog_mat4_transform_pt(dst->world_mat, v2->x, v2->y, v2->z, &cx, &cy, &cz);
                        }
                        if (smaxx < fminf(ax, fminf(bx, cx)) || sminx > fmaxf(ax, fmaxf(bx, cx))) continue;
                        if (smaxy < fminf(ay, fminf(by, cy)) || sminy > fmaxf(ay, fmaxf(by, cy))) continue;
                        if (smaxz < fminf(az, fminf(bz, cz)) || sminz > fmaxf(az, fmaxf(bz, cz))) continue;
                        float rt, hcx, hcy, hcz, nx, ny, nz;
                        if (sweep_sphere_tri(px, py, pz, vx, vy, vz, rx,
                                             ax, ay, az, bx, by, bz, cx, cy, cz,
                                             best->t, &rt, &hcx, &hcy, &hcz, &nx, &ny, &nz)) {
                            best->hit = true; best->t = rt; best->dst_h = di; best->response = cr->response;
                            best->cx = hcx; best->cy = hcy; best->cz = hcz;
                            best->nx = nx; best->ny = ny; best->nz = nz;
                        }
                    }
                }
            }
        }
    }
}

/* Static depenetration pass at (wx, wy, wz) for sliding entities (response 2/3 only;
 * real Blitz3D World::checkCollisions @ 0x1003ab20 NEVER statically depenetrates response-1 projectiles!) */
static bool depenetrate_at(int32_t si, float *wxp, float *wyp, float *wzp, float rx) {
    BBEntity *src = &g_entities[si];
    float wx = *wxp, wy = *wyp, wz = *wzp;
    bool pushed = false;

    for (int r = 0; r < g_col_rule_count; r++) {
        const ColRule *cr = &g_col_rules[r];
        if (cr->src_type != src->col_type) continue;
        if (cr->response == 1) continue;
        int dt = cr->dst_type;
        if (dt <= 0 || dt >= MAX_COL_TYPES) continue;
        int cnt = g_col_bucket_cnt[dt];
        const int32_t *bucket = g_col_buckets[dt];

        for (int bi = 0; bi < cnt; bi++) {
            int32_t di = bucket[bi];
            if (di == si) continue;
            BBEntity *dst = &g_entities[di];
            const ColCacheEntry *ce = &g_col_cache[di];

            if (cr->method == 1) {
                float sum_r = rx + (dst->col_rx > 0.0f ? dst->col_rx : 1.0f);
                float dx = wx - dst->world_mat[12];
                float dy = wy - dst->world_mat[13];
                float dz = wz - dst->world_mat[14];
                float d2 = dx*dx + dy*dy + dz*dz;
                if (d2 < sum_r * sum_r && d2 > 1e-10f) {
                    float d = sqrtf(d2);
                    float push = sum_r - d;
                    float nx = dx / d, ny = dy / d, nz = dz / d;
                    wx += nx * push; wy += ny * push; wz += nz * push;
                    pushed = true;
                    record_col_hit(src, di, wx - nx*rx, wy - ny*rx, wz - nz*rx, nx, ny, nz);
                }
            } else if (cr->method == 3) {
                /* Static depenetration in dst's rigid local OBB space (for response 2/3 sliding) */
                float R[9], pos[3];
                extract_rigid_basis(dst->world_mat, R, pos);
                float rx0 = wx - pos[0], ry0 = wy - pos[1], rz0 = wz - pos[2];
                float lpx = R[0]*rx0 + R[1]*ry0 + R[2]*rz0;
                float lpy = R[3]*rx0 + R[4]*ry0 + R[5]*rz0;
                float lpz = R[6]*rx0 + R[7]*ry0 + R[8]*rz0;
                float bx0 = dst->col_bx, by0 = dst->col_by, bz0 = dst->col_bz;
                float bx1 = bx0 + dst->col_bw, by1 = by0 + dst->col_bh, bz1 = bz0 + dst->col_bd;
                float lcx = fmaxf(bx0, fminf(lpx, bx1));
                float lcy = fmaxf(by0, fminf(lpy, by1));
                float lcz = fmaxf(bz0, fminf(lpz, bz1));
                float dx = lpx - lcx, dy = lpy - lcy, dz = lpz - lcz;
                float d2 = dx*dx + dy*dy + dz*dz;
                if (d2 < rx * rx && d2 > 1e-10f) {
                    float d = sqrtf(d2);
                    float push = rx - d;
                    float lnx = dx / d, lny = dy / d, lnz = dz / d;
                    float nx = R[0]*lnx + R[3]*lny + R[6]*lnz;
                    float ny = R[1]*lnx + R[4]*lny + R[7]*lnz;
                    float nz = R[2]*lnx + R[5]*lny + R[8]*lnz;
                    float cx = pos[0] + R[0]*lcx + R[3]*lcy + R[6]*lcz;
                    float cy = pos[1] + R[1]*lcx + R[4]*lcy + R[7]*lcz;
                    float cz = pos[2] + R[2]*lcx + R[5]*lcy + R[8]*lcz;
                    wx += nx * push; wy += ny * push; wz += nz * push;
                    pushed = true;
                    record_col_hit(src, di, cx, cy, cz, nx, ny, nz);
                }
            } else if (cr->method == 2 && dst->kind == ENT_TERRAIN && dst->terrain && dst->surf_count > 0) {
                if (ce->has_aabb && (wx + rx < ce->bmin[0] || wx - rx > ce->bmax[0] ||
                                     wy + rx < ce->bmin[1] || wy - rx > ce->bmax[1] ||
                                     wz + rx < ce->bmin[2] || wz - rx > ce->bmax[2])) {
                    continue;
                }
                float lx, ly, lz;
                vog_mat4_transform_pt(ce->inv_mat, wx, wy, wz, &lx, &ly, &lz);
                int gs = dst->terrain->grid_size;
                BBSurface *sf = &g_surfaces[dst->surfs[0]];
                float step_x = (gs > 1 && sf->v_count >= 2) ? (sf->verts[1].x - sf->verts[0].x) : 1.0f;
                if (step_x < 0.01f) step_x = 1.0f;
                float rad_cells = (rx / (fabsf(dst->sx) > 1e-3f ? fabsf(dst->sx) : 1.0f)) / step_x + 2.0f;
                int cgx = (int)(lx / step_x), cgz = (int)(lz / step_x);
                int rci = (int)ceilf(rad_cells); if (rci < 2) rci = 2; if (rci > 8) rci = 8;
                int gx0 = cgx - rci; if (gx0 < 0) gx0 = 0;
                int gx1 = cgx + rci; if (gx1 > gs - 2) gx1 = gs - 2;
                int gz0 = cgz - rci; if (gz0 < 0) gz0 = 0;
                int gz1 = cgz + rci; if (gz1 > gs - 2) gz1 = gs - 2;
                for (int gz = gz0; gz <= gz1; gz++) {
                    for (int gx = gx0; gx <= gx1; gx++) {
                        int quad = gz * (gs - 1) + gx;
                        for (int k = 0; k < 2; k++) {
                            int t = (quad * 2 + k) * 3;
                            if (t + 2 >= sf->i_count) continue;
                            const BBVertex *v0 = &sf->verts[sf->indices[t]];
                            const BBVertex *v1 = &sf->verts[sf->indices[t + 1]];
                            const BBVertex *v2 = &sf->verts[sf->indices[t + 2]];
                            float ax, ay, az, bx, by, bz, cx, cy, cz;
                            vog_mat4_transform_pt(dst->world_mat, v0->x, v0->y, v0->z, &ax, &ay, &az);
                            vog_mat4_transform_pt(dst->world_mat, v1->x, v1->y, v1->z, &bx, &by, &bz);
                            vog_mat4_transform_pt(dst->world_mat, v2->x, v2->y, v2->z, &cx, &cy, &cz);
                            float qx, qy, qz;
                            closest_pt_triangle(wx, wy, wz, ax, ay, az, bx, by, bz, cx, cy, cz, &qx, &qy, &qz);
                            float dx = wx - qx, dy = wy - qy, dz = wz - qz;
                            float d2 = dx*dx + dy*dy + dz*dz;
                            if (d2 < rx * rx && d2 > 1e-10f) {
                                float d = sqrtf(d2);
                                float push = rx - d;
                                float nx = dx / d, ny = dy / d, nz = dz / d;
                                /* For response 3 (slide-no-down) on terrain ground, push vertically up so slope doesn't push sideways! */
                                if (cr->response == 3 && ny > 0.5f) {
                                    wy += push / ny;
                                } else {
                                    wx += nx * push; wy += ny * push; wz += nz * push;
                                }
                                pushed = true;
                                record_col_hit(src, di, qx, qy, qz, nx, ny, nz);
                            }
                        }
                    }
                }
            } else if (cr->method == 2 && dst->surf_count > 0) {
                if (ce->has_aabb && (wx + rx < ce->bmin[0] || wx - rx > ce->bmax[0] ||
                                     wy + rx < ce->bmin[1] || wy - rx > ce->bmax[1] ||
                                     wz + rx < ce->bmin[2] || wz - rx > ce->bmax[2])) {
                    continue;
                }
                for (int s = 0; s < dst->surf_count; s++) {
                    BBSurface *sf = &g_surfaces[dst->surfs[s]];
                    bool use_bind = sf->skinned;
                    for (int t = 0; t + 2 < sf->i_count; t += 3) {
                        const BBVertex *v0 = &sf->verts[sf->indices[t]];
                        const BBVertex *v1 = &sf->verts[sf->indices[t + 1]];
                        const BBVertex *v2 = &sf->verts[sf->indices[t + 2]];
                        float ax, ay, az, bx, by, bz, cx, cy, cz;
                        if (use_bind) {
                            vog_mat4_transform_pt(dst->world_mat, v0->bx, v0->by, v0->bz, &ax, &ay, &az);
                            vog_mat4_transform_pt(dst->world_mat, v1->bx, v1->by, v1->bz, &bx, &by, &bz);
                            vog_mat4_transform_pt(dst->world_mat, v2->bx, v2->by, v2->bz, &cx, &cy, &cz);
                        } else {
                            vog_mat4_transform_pt(dst->world_mat, v0->x, v0->y, v0->z, &ax, &ay, &az);
                            vog_mat4_transform_pt(dst->world_mat, v1->x, v1->y, v1->z, &bx, &by, &bz);
                            vog_mat4_transform_pt(dst->world_mat, v2->x, v2->y, v2->z, &cx, &cy, &cz);
                        }
                        if (wx + rx < fminf(ax, fminf(bx, cx)) || wx - rx > fmaxf(ax, fmaxf(bx, cx))) continue;
                        if (wy + rx < fminf(ay, fminf(by, cy)) || wy - rx > fmaxf(ay, fmaxf(by, cy))) continue;
                        if (wz + rx < fminf(az, fminf(bz, cz)) || wz - rx > fmaxf(az, fmaxf(bz, cz))) continue;
                        float qx, qy, qz;
                        closest_pt_triangle(wx, wy, wz, ax, ay, az, bx, by, bz, cx, cy, cz, &qx, &qy, &qz);
                        float dx = wx - qx, dy = wy - qy, dz = wz - qz;
                        float d2 = dx*dx + dy*dy + dz*dz;
                        if (d2 < rx * rx && d2 > 1e-10f) {
                            float d = sqrtf(d2);
                            float push = rx - d;
                            float nx = dx / d, ny = dy / d, nz = dz / d;
                            if (cr->response == 3 && ny > 0.5f) {
                                wy += push / ny;
                            } else {
                                wx += nx * push; wy += ny * push; wz += nz * push;
                            }
                            pushed = true;
                            record_col_hit(src, di, qx, qy, qz, nx, ny, nz);
                        }
                    }
                }
            }
        }
    }
    *wxp = wx; *wyp = wy; *wzp = wz;
    return pushed;
}

void vog_collision_step(void) {
    if (g_col_rule_count == 0) {
        for (int32_t i = 1; i <= g_max_ent; i++) {
            if (g_entities[i].used) g_entities[i].col_hit_count = 0;
        }
        return;
    }

    build_col_cache();

    for (int idx = 0; idx < g_col_src_cnt; idx++) {
        int32_t si = g_col_srcs[idx];
        BBEntity *src = &g_entities[si];

        float rx = src->col_rx > 0.0f ? src->col_rx : 1.0f;
        float px = src->prev_wx, py = src->prev_wy, pz = src->prev_wz;
        float wx = src->world_mat[12], wy = src->world_mat[13], wz = src->world_mat[14];
        float vx = wx - px, vy = wy - py, vz = wz - pz;
        float move_len2 = vx*vx + vy*vy + vz*vz;
        bool moved_back = false;

        if (move_len2 > 1e-10f) {
            /* Continuous swept sphere collision with up to 4 slide passes! */
            float curx = px, cury = py, curz = pz;
            float remx = vx, remy = vy, remz = vz;
            bool had_horiz_input = (vx*vx + vz*vz) > 1e-8f;

            for (int iter = 0; iter < 4; iter++) {
                float rlen2 = remx*remx + remy*remy + remz*remz;
                if (rlen2 < 1e-10f) break;

                SweepHit best = {0};
                best.hit = false;
                best.t = 1.0f;
                sweep_against_rules(si, curx, cury, curz, remx, remy, remz, rx, &best);
                if (!best.hit) {
                    curx += remx; cury += remy; curz += remz;
                    break;
                }

                moved_back = true;
                record_col_hit(src, best.dst_h, best.cx, best.cy, best.cz, best.nx, best.ny, best.nz);

                /* Advance to impact point with tiny normal standoff to prevent numerical re-penetration */
                const float eps = 1e-3f;
                curx += remx * best.t + best.nx * eps;
                cury += remy * best.t + best.ny * eps;
                curz += remz * best.t + best.nz * eps;

                if (best.response == 1) {
                    /* Response 1 = STOP immediately on contact! */
                    break;
                }

                /* Remaining motion after impact */
                float frac = 1.0f - best.t;
                remx *= frac; remy *= frac; remz *= frac;
                float d = remx * best.nx + remy * best.ny + remz * best.nz;
                if (d < 0.0f) {
                    remx -= best.nx * d;
                    remy -= best.ny * d;
                    remz -= best.nz * d;
                }
                if (best.response == 3 && !had_horiz_input && best.ny > 0.5f) {
                    /* Response 3 = slide-no-down: stationary entity under gravity does NOT slip down slopes! */
                    break;
                }
            }
            wx = curx; wy = cury; wz = curz;
        }

        /* Always run static depenetration fallback for any initial/residual overlap */
        if (depenetrate_at(si, &wx, &wy, &wz, rx)) {
            moved_back = true;
        }

        if (moved_back) {
            _fpositionentity(si, wx, wy, wz, 1);
            vog_ent_update_world_mat(si);
        }
        src->prev_wx = src->world_mat[12];
        src->prev_wy = src->world_mat[13];
        src->prev_wz = src->world_mat[14];
    }
}

/* ==========================================================================
 * Picking (EntityPickMode, LinePick, CameraPick, Shared Ray/Swept-Sphere Test)
 * ========================================================================== */

void _fentitypickmode(int32_t entity, int32_t pick_geometry, int32_t obscurer) {
    if (entity <= 0 || entity >= MAX_ENTITIES || !g_entities[entity].used) return;
    g_entities[entity].pick_mode = pick_geometry;
    g_entities[entity].pick_obscurer = (obscurer != 0);
}

bool vog_ray_test_entity(int32_t i, float x, float y, float z,
                         float dx, float dy, float dz, float radius,
                         float max_t, float *out_t,
                         float *onx, float *ony, float *onz) {
    BBEntity *e = &g_entities[i];
    vog_ent_update_world_mat(i);

    if (e->pick_mode == 1) {
        /* Ray/swept-sphere vs entity sphere */
        float cx = e->world_mat[12], cy = e->world_mat[13], cz = e->world_mat[14];
        float r = (e->col_rx > 0.0f ? e->col_rx : 1.0f) + radius;
        float fx = x - cx, fy = y - cy, fz = z - cz;
        float a = dx * dx + dy * dy + dz * dz;
        float b = 2.0f * (fx * dx + fy * dy + fz * dz);
        float c = fx * fx + fy * fy + fz * fz - r * r;
        float disc = b * b - 4.0f * a * c;
        if (disc >= 0.0f && a > 1e-8f) {
            float t = (-b - sqrtf(disc)) / (2.0f * a);
            if (t >= 0.0f && t < max_t) {
                float hx = x + dx * t, hy = y + dy * t, hz = z + dz * t;
                float nx = hx - cx, ny = hy - cy, nz = hz - cz;
                float nl = sqrtf(nx * nx + ny * ny + nz * nz);
                if (nl > 1e-6f) { nx /= nl; ny /= nl; nz /= nl; }
                *out_t = t; *onx = nx; *ony = ny; *onz = nz;
                return true;
            }
        }
        return false;
    }

    if (e->pick_mode == 3) {
        /* Ray/swept-sphere vs Oriented Bounding Box (World::hitTest @ 0x1003a580) */
        if (radius > 1e-4f) {
            float hcx, hcy, hcz;
            return sweep_sphere_obb(x, y, z, dx, dy, dz, radius, e, max_t,
                                    out_t, &hcx, &hcy, &hcz, onx, ony, onz);
        }
        float R[9], pos[3];
        extract_rigid_basis(e->world_mat, R, pos);
        float rx0 = x - pos[0], ry0 = y - pos[1], rz0 = z - pos[2];
        float lox = R[0]*rx0 + R[1]*ry0 + R[2]*rz0;
        float loy = R[3]*rx0 + R[4]*ry0 + R[5]*rz0;
        float loz = R[6]*rx0 + R[7]*ry0 + R[8]*rz0;
        float ldx = R[0]*dx + R[1]*dy + R[2]*dz;
        float ldy = R[3]*dx + R[4]*dy + R[5]*dz;
        float ldz = R[6]*dx + R[7]*dy + R[8]*dz;
        float lnx, lny, lnz;
        if (!ray_aabb_hit(lox, loy, loz, ldx, ldy, ldz,
                          e->col_bx, e->col_by, e->col_bz,
                          e->col_bx + e->col_bw, e->col_by + e->col_bh, e->col_bz + e->col_bd,
                          max_t, out_t, &lnx, &lny, &lnz)) {
            return false;
        }
        if (onx) *onx = R[0]*lnx + R[3]*lny + R[6]*lnz;
        if (ony) *ony = R[1]*lnx + R[4]*lny + R[7]*lnz;
        if (onz) *onz = R[2]*lnx + R[5]*lny + R[8]*lnz;
        return true;
    }

    if (e->pick_mode == 2 && e->surf_count > 0) {
        /* World AABB quick-reject first (huge speedup on large scenes & terrains!) */
        float bmin[3], bmax[3];
        world_aabb_of(i, bmin, bmax);
        float aabb_t;
        if (!ray_aabb_hit(x, y, z, dx, dy, dz,
                          bmin[0] - radius, bmin[1] - radius, bmin[2] - radius,
                          bmax[0] + radius, bmax[1] + radius, bmax[2] + radius,
                          max_t, &aabb_t, NULL, NULL, NULL)) {
            return false;
        }

        bool any = false;
        float best_t = max_t;
        float bnx = 0, bny = 1, bnz = 0;

        /* Fast XZ-clipped grid test for terrains */
        if (e->kind == ENT_TERRAIN && e->terrain) {
            float inv_m[16];
            vog_mat4_inv(inv_m, e->world_mat);
            float l0x, l0y, l0z, l1x, l1y, l1z;
            vog_mat4_transform_pt(inv_m, x, y, z, &l0x, &l0y, &l0z);
            vog_mat4_transform_pt(inv_m, x + dx, y + dy, z + dz, &l1x, &l1y, &l1z);
            int gs = e->terrain->grid_size;
            BBSurface *sf = &g_surfaces[e->surfs[0]];
            float step_x = (gs > 1 && sf->v_count >= 2) ? (sf->verts[1].x - sf->verts[0].x) : 1.0f;
            if (step_x < 0.01f) step_x = 1.0f;
            float pad = (radius / (fabsf(e->sx) > 1e-3f ? fabsf(e->sx) : 1.0f)) / step_x + 2.0f;
            int gx0 = (int)floorf(fminf(l0x, l1x) / step_x - pad);
            int gx1 = (int)ceilf(fmaxf(l0x, l1x) / step_x + pad);
            int gz0 = (int)floorf(fminf(l0z, l1z) / step_x - pad);
            int gz1 = (int)ceilf(fmaxf(l0z, l1z) / step_x + pad);
            if (gx0 < 0) gx0 = 0;
            if (gx1 > gs - 2) gx1 = gs - 2;
            if (gz0 < 0) gz0 = 0;
            if (gz1 > gs - 2) gz1 = gs - 2;
            for (int gz = gz0; gz <= gz1; gz++) {
                for (int gx = gx0; gx <= gx1; gx++) {
                    int quad = gz * (gs - 1) + gx;
                    for (int k = 0; k < 2; k++) {
                        int t = (quad * 2 + k) * 3;
                        if (t + 2 >= sf->i_count) continue;
                        const BBVertex *v0 = &sf->verts[sf->indices[t]];
                        const BBVertex *v1 = &sf->verts[sf->indices[t + 1]];
                        const BBVertex *v2 = &sf->verts[sf->indices[t + 2]];
                        float ax, ay, az, bx, by, bz, cx, cy, cz;
                        vog_mat4_transform_pt(e->world_mat, v0->x, v0->y, v0->z, &ax, &ay, &az);
                        vog_mat4_transform_pt(e->world_mat, v1->x, v1->y, v1->z, &bx, &by, &bz);
                        vog_mat4_transform_pt(e->world_mat, v2->x, v2->y, v2->z, &cx, &cy, &cz);
                        float ht, nx, ny, nz, hcx, hcy, hcz;
                        bool ok = (radius > 1e-4f)
                            ? sweep_sphere_tri(x, y, z, dx, dy, dz, radius,
                                               ax, ay, az, bx, by, bz, cx, cy, cz,
                                               best_t, &ht, &hcx, &hcy, &hcz, &nx, &ny, &nz)
                            : ray_tri_hit(x, y, z, dx, dy, dz,
                                          ax, ay, az, bx, by, bz, cx, cy, cz,
                                          best_t, &ht, &nx, &ny, &nz);
                        if (ok) { best_t = ht; bnx = nx; bny = ny; bnz = nz; any = true; }
                    }
                }
            }
        } else {
            for (int s = 0; s < e->surf_count; s++) {
                BBSurface *sf = &g_surfaces[e->surfs[s]];
                bool use_bind = sf->skinned;
                for (int t = 0; t + 2 < sf->i_count; t += 3) {
                    const BBVertex *v0 = &sf->verts[sf->indices[t]];
                    const BBVertex *v1 = &sf->verts[sf->indices[t + 1]];
                    const BBVertex *v2 = &sf->verts[sf->indices[t + 2]];
                    float ax, ay, az, bx, by, bz, cx, cy, cz;
                    if (use_bind) {
                        vog_mat4_transform_pt(e->world_mat, v0->bx, v0->by, v0->bz, &ax, &ay, &az);
                        vog_mat4_transform_pt(e->world_mat, v1->bx, v1->by, v1->bz, &bx, &by, &bz);
                        vog_mat4_transform_pt(e->world_mat, v2->bx, v2->by, v2->bz, &cx, &cy, &cz);
                    } else {
                        vog_mat4_transform_pt(e->world_mat, v0->x, v0->y, v0->z, &ax, &ay, &az);
                        vog_mat4_transform_pt(e->world_mat, v1->x, v1->y, v1->z, &bx, &by, &bz);
                        vog_mat4_transform_pt(e->world_mat, v2->x, v2->y, v2->z, &cx, &cy, &cz);
                    }
                    float ht, nx, ny, nz, hcx, hcy, hcz;
                    bool ok = (radius > 1e-4f)
                        ? sweep_sphere_tri(x, y, z, dx, dy, dz, radius,
                                           ax, ay, az, bx, by, bz, cx, cy, cz,
                                           best_t, &ht, &hcx, &hcy, &hcz, &nx, &ny, &nz)
                        : ray_tri_hit(x, y, z, dx, dy, dz,
                                      ax, ay, az, bx, by, bz, cx, cy, cz,
                                      best_t, &ht, &nx, &ny, &nz);
                    if (ok) { best_t = ht; bnx = nx; bny = ny; bnz = nz; any = true; }
                }
            }
        }
        if (any) {
            *out_t = best_t; *onx = bnx; *ony = bny; *onz = bnz;
            return true;
        }
    }
    return false;
}

int32_t _flinepick(float x, float y, float z, float dx, float dy, float dz, float radius) {
    g_picked_ent = 0;
    float best_t = 1.0001f;

    for (int32_t i = 1; i <= g_max_ent; i++) {
        BBEntity *e = &g_entities[i];
        if (!e->used || e->pick_mode <= 0 || !vog_ent_effectively_visible(i)) continue;
        float ht, nx, ny, nz;
        if (vog_ray_test_entity(i, x, y, z, dx, dy, dz, radius, best_t, &ht, &nx, &ny, &nz)) {
            best_t = ht;
            g_picked_ent = i;
            g_picked_x = x + dx * ht;
            g_picked_y = y + dy * ht;
            g_picked_z = z + dz * ht;
            g_picked_nx = nx;
            g_picked_ny = ny;
            g_picked_nz = nz;
        }
    }
    return g_picked_ent;
}

int32_t _fcamerapick(int32_t camera, float viewport_x, float viewport_y) {
    if (camera <= 0 || camera >= MAX_ENTITIES || !g_entities[camera].used) return 0;
    vog_ent_update_world_mat(camera);
    BBEntity *cam = &g_entities[camera];
    float gw = (float)(vog_gfx_width() > 0 ? vog_gfx_width() : 800);
    float gh = (float)(vog_gfx_height() > 0 ? vog_gfx_height() : 600);
    float zoom = (cam->cam_zoom > 1e-4f) ? cam->cam_zoom : 1.0f;
    /* Exact inverse of RenderWorld's Hor+ frustum:
     *   half_h = 0.75 / zoom, half_w = half_h * (gw / gh)
     * Matches original 4:3 Blitz3D CameraPick @ 0x1000895a bit-for-bit on 4:3,
     * AND aligns pixel-perfectly on 16:9 (720p/1080p) and any custom aspect ratio! */
    float aspect = gw / gh;
    float ndc_x = (viewport_x / gw) * 2.0f - 1.0f;
    float ndc_y = 1.0f - (viewport_y / gh) * 2.0f;
    float half_h = 0.75f / zoom;
    float half_w = half_h * aspect;
    float far_d = cam->cam_far > 1.0f ? cam->cam_far : 1000.0f;
    float ldx = ndc_x * half_w * far_d, ldy = ndc_y * half_h * far_d, ldz = far_d;
    float wdx, wdy, wdz;
    vog_mat4_transform_vec(cam->world_mat, ldx, ldy, ldz, &wdx, &wdy, &wdz);
    return _flinepick(cam->world_mat[12], cam->world_mat[13], cam->world_mat[14], wdx, wdy, wdz, 0.0f);
}

int32_t _fpickedentity(void) { return g_picked_ent; }
float _fpickedx(void)  { return g_picked_x; }
float _fpickedy(void)  { return g_picked_y; }
float _fpickedz(void)  { return g_picked_z; }
float _fpickednx(void) { return g_picked_nx; }
float _fpickedny(void) { return g_picked_ny; }
float _fpickednz(void) { return g_picked_nz; }
