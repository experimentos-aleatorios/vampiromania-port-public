/* Blitz3D 3D Scene Graph, Skeletal Animation, Textures/Brushes/Surfaces & OpenGL 2.1 Fixed-Function Renderer.
 *
 * Implements the full 3D API surface used by Vampiromania (left-handed Blitz3D Y-up +Z-forward
 * mapped cleanly to OpenGL 2.1 fixed-function vertex arrays + lighting + fog + 2-stage multitexturing).
 */
#include "vog_scene_int.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

extern const char *vog_str_cstr(const BBStr *s);
extern BBStr *vog_str_from_cstr(const char *cstr);

#define DEG2RAD 0.017453292519943295f
#define RAD2DEG 57.29577951308232f

#ifndef GL_COMBINE
#define GL_COMBINE       0x8570
#define GL_COMBINE_RGB   0x8571
#define GL_COMBINE_ALPHA 0x8572
#define GL_RGB_SCALE     0x8573
#endif

static void destroy_texture_slot(int32_t tex);

BBTexture g_textures[MAX_TEXTURES];
BBBrush   g_brushes[MAX_BRUSHES];
BBEntity  g_entities[MAX_ENTITIES];
BBSurface g_surfaces[MAX_SURFACES];
int32_t   g_max_ent = 0;

float g_ambient_r = 128.0f, g_ambient_g = 128.0f, g_ambient_b = 128.0f;
static int32_t g_tris_rendered = 0;
static float g_tformed_x = 0, g_tformed_y = 0, g_tformed_z = 0;

/* ==========================================================================
 * 4x4 Matrix Math (Column-Major, Blitz3D LH Space)
 * ========================================================================== */

static void mat4_identity(float m[16]) {
    memset(m, 0, 16 * sizeof(float));
    m[0] = m[5] = m[10] = m[15] = 1.0f;
}

void vog_mat4_mul(float out[16], const float a[16], const float b[16]) {
    float r[16];
    for (int col = 0; col < 4; col++) {
        for (int row = 0; row < 4; row++) {
            r[col * 4 + row] =
                a[0 * 4 + row] * b[col * 4 + 0] +
                a[1 * 4 + row] * b[col * 4 + 1] +
                a[2 * 4 + row] * b[col * 4 + 2] +
                a[3 * 4 + row] * b[col * 4 + 3];
        }
    }
    memcpy(out, r, 16 * sizeof(float));
}

bool vog_mat4_inv(float out[16], const float m[16]) {
    float inv[16];
    inv[0] =  m[5]*m[10]*m[15] - m[5]*m[11]*m[14] - m[9]*m[6]*m[15] + m[9]*m[7]*m[14] + m[13]*m[6]*m[11] - m[13]*m[7]*m[10];
    inv[4] = -m[4]*m[10]*m[15] + m[4]*m[11]*m[14] + m[8]*m[6]*m[15] - m[8]*m[7]*m[14] - m[12]*m[6]*m[11] + m[12]*m[7]*m[10];
    inv[8] =  m[4]*m[9]*m[15]  - m[4]*m[11]*m[13] - m[8]*m[5]*m[15] + m[8]*m[7]*m[13] + m[12]*m[5]*m[11] - m[12]*m[7]*m[9];
    inv[12]= -m[4]*m[9]*m[14]  + m[4]*m[10]*m[13] + m[8]*m[5]*m[14] - m[8]*m[6]*m[13] - m[12]*m[5]*m[10] + m[12]*m[6]*m[9];
    inv[1] = -m[1]*m[10]*m[15] + m[1]*m[11]*m[14] + m[9]*m[2]*m[15] - m[9]*m[3]*m[14] - m[13]*m[2]*m[11] + m[13]*m[3]*m[10];
    inv[5] =  m[0]*m[10]*m[15] - m[0]*m[11]*m[14] - m[8]*m[2]*m[15] + m[8]*m[3]*m[14] + m[12]*m[2]*m[11] - m[12]*m[3]*m[10];
    inv[9] = -m[0]*m[9]*m[15]  + m[0]*m[11]*m[13] + m[8]*m[1]*m[15] - m[8]*m[3]*m[13] - m[12]*m[1]*m[11] + m[12]*m[3]*m[9];
    inv[13]=  m[0]*m[9]*m[14]  - m[0]*m[10]*m[13] - m[8]*m[1]*m[14] + m[8]*m[2]*m[13] + m[12]*m[1]*m[10] - m[12]*m[2]*m[9];
    inv[2] =  m[1]*m[6]*m[15]  - m[1]*m[7]*m[14]  - m[5]*m[2]*m[15] + m[5]*m[3]*m[14] + m[13]*m[2]*m[7]  - m[13]*m[3]*m[6];
    inv[6] = -m[0]*m[6]*m[15]  + m[0]*m[7]*m[14]  + m[4]*m[2]*m[15] - m[4]*m[3]*m[14] - m[12]*m[2]*m[7]  + m[12]*m[3]*m[6];
    inv[10]=  m[0]*m[5]*m[15]  - m[0]*m[7]*m[13]  - m[4]*m[1]*m[15] + m[4]*m[3]*m[13] + m[12]*m[1]*m[7]  - m[12]*m[3]*m[5];
    inv[14]= -m[0]*m[5]*m[14]  + m[0]*m[6]*m[13]  + m[4]*m[1]*m[14] - m[4]*m[2]*m[13] - m[12]*m[1]*m[6]  + m[12]*m[2]*m[5];
    inv[3] = -m[1]*m[6]*m[11]  + m[1]*m[7]*m[10]  + m[5]*m[2]*m[11] - m[5]*m[3]*m[10] - m[9]*m[2]*m[7]   + m[9]*m[3]*m[6];
    inv[7] =  m[0]*m[6]*m[11]  - m[0]*m[7]*m[10]  - m[4]*m[2]*m[11] + m[4]*m[3]*m[10] + m[8]*m[2]*m[7]   - m[8]*m[3]*m[6];
    inv[11]= -m[0]*m[5]*m[11]  + m[0]*m[7]*m[9]   + m[4]*m[1]*m[11] - m[4]*m[3]*m[9]  - m[8]*m[1]*m[7]   + m[8]*m[3]*m[5];
    inv[15]=  m[0]*m[5]*m[10]  - m[0]*m[6]*m[9]   - m[4]*m[1]*m[10] + m[4]*m[2]*m[9]  + m[8]*m[1]*m[6]   - m[8]*m[2]*m[5];
    float det = m[0]*inv[0] + m[1]*inv[4] + m[2]*inv[8] + m[3]*inv[12];
    if (fabsf(det) < 1e-10f) { mat4_identity(out); return false; }
    det = 1.0f / det;
    for (int i = 0; i < 16; i++) out[i] = inv[i] * det;
    return true;
}

void vog_mat4_transform_pt(const float m[16], float x, float y, float z, float *ox, float *oy, float *oz) {
    *ox = m[0]*x + m[4]*y + m[8]*z + m[12];
    *oy = m[1]*x + m[5]*y + m[9]*z + m[13];
    *oz = m[2]*x + m[6]*y + m[10]*z + m[14];
}

void vog_mat4_transform_vec(const float m[16], float x, float y, float z, float *ox, float *oy, float *oz) {
    *ox = m[0]*x + m[4]*y + m[8]*z;
    *oy = m[1]*x + m[5]*y + m[9]*z;
    *oz = m[2]*x + m[6]*y + m[10]*z;
}

static void euler_to_mat_lh(float pitch_deg, float yaw_deg, float roll_deg, float m[16]) {
    /* Blitz3D LH rotation order: Ry(yaw) * Rx(pitch) * Rz(roll) */
    float px = pitch_deg * DEG2RAD, py = -yaw_deg * DEG2RAD, pz = roll_deg * DEG2RAD;
    float cx = cosf(px), sx = sinf(px);
    float cy = cosf(py), sy = sinf(py);
    float cz = cosf(pz), sz = sinf(pz);
    float ry[16], rx[16], rz[16], tmp[16];
    mat4_identity(ry); ry[0]=cy; ry[8]=sy; ry[2]=-sy; ry[10]=cy;
    mat4_identity(rx); rx[5]=cx; rx[9]=-sx; rx[6]=sx; rx[10]=cx;
    mat4_identity(rz); rz[0]=cz; rz[4]=-sz; rz[1]=sz; rz[5]=cz;
    vog_mat4_mul(tmp, ry, rx);
    vog_mat4_mul(m, tmp, rz);
}

static void quat_to_mat(float w, float x, float y, float z, float m[16]) {
    /* Exact Blitz3D left-handed Matrix::Matrix(const Quat&) verified @ 0x1000a6a2 in vog_unpacked_image.bin! */
    float n = sqrtf(w*w + x*x + y*y + z*z);
    if (n > 1e-6f) { w /= n; x /= n; y /= n; z /= n; } else { w = 1; x = y = z = 0; }
    mat4_identity(m);
    m[0] = 1 - 2*(y*y + z*z); m[4] = 2*(x*y + z*w);     m[8]  = 2*(x*z - y*w);
    m[1] = 2*(x*y - z*w);     m[5] = 1 - 2*(x*x + z*z); m[9]  = 2*(y*z + x*w);
    m[2] = 2*(x*z + y*w);     m[6] = 2*(y*z - x*w);     m[10] = 1 - 2*(x*x + y*y);
}

static void quat_mul_lh(float aw, float ax, float ay, float az,
                        float bw, float bx, float by, float bz,
                        float *ow, float *ox, float *oy, float *oz) {
    /* Exact Blitz3D LH Quat::operator* verified @ 0x1000b202 (uses cross(b.v, a.v) = -(a.v x b.v))! */
    *ow = aw*bw - (ax*bx + ay*by + az*bz);
    *ox = aw*bx + bw*ax + (by*az - bz*ay);
    *oy = aw*by + bw*ay + (bz*ax - bx*az);
    *oz = aw*bz + bw*az + (bx*ay - by*ax);
}

static void euler_to_quat_lh(float pitch_deg, float yaw_deg, float roll_deg,
                             float *ow, float *ox, float *oy, float *oz) {
    /* Exact Blitz3D eulerToQuat verified @ 0x1000b392..0x1000b48b:
     *   yawQuat(y) * pitchQuat(p) * rollQuat(r)
     *   pitchQuat(p) = (cos(-p/2), sin(-p/2), 0, 0)
     *   yawQuat(y)   = (cos(+y/2), 0, sin(+y/2), 0)
     *   rollQuat(r)  = (cos(-r/2), 0, 0, sin(-r/2)) */
    float hp = -0.5f * pitch_deg * DEG2RAD;
    float hy =  0.5f * yaw_deg   * DEG2RAD;
    float hr = -0.5f * roll_deg  * DEG2RAD;
    float pw = cosf(hp), px = sinf(hp);
    float yw = cosf(hy), yy = sinf(hy);
    float rw = cosf(hr), rz = sinf(hr);
    float tw, tx, ty, tz;
    quat_mul_lh(yw, 0.0f, yy, 0.0f, pw, px, 0.0f, 0.0f, &tw, &tx, &ty, &tz);
    quat_mul_lh(tw, tx, ty, tz, rw, 0.0f, 0.0f, rz, ow, ox, oy, oz);
}

static void mat_to_euler_lh(const float m[16], float *pitch, float *yaw, float *roll) {
    /* Exact Blitz3D pitch/yaw/roll extraction verified @ 0x1000a5a9, 0x1000a659, 0x1000a7c5! */
    float c0l = sqrtf(m[0]*m[0] + m[1]*m[1] + m[2]*m[2]); if (c0l < 1e-6f) c0l = 1.0f;
    float c1l = sqrtf(m[4]*m[4] + m[5]*m[5] + m[6]*m[6]); if (c1l < 1e-6f) c1l = 1.0f;
    float c2l = sqrtf(m[8]*m[8] + m[9]*m[9] + m[10]*m[10]); if (c2l < 1e-6f) c2l = 1.0f;
    float nm[16];
    mat4_identity(nm);
    nm[0] = m[0]/c0l; nm[1] = m[1]/c0l; nm[2]  = m[2]/c0l;
    nm[4] = m[4]/c1l; nm[5] = m[5]/c1l; nm[6]  = m[6]/c1l;
    nm[8] = m[8]/c2l; nm[9] = m[9]/c2l; nm[10] = m[10]/c2l;
    float zx = nm[8], zy = nm[9], zz = nm[10];
    float horiz = sqrtf(zx * zx + zz * zz);
    float p_rad = -atan2f(zy, horiz);
    float y_rad = -atan2f(zx, zz);
    /* Exact roll @ 0x1000a7c5: R = pitchMatrix(-p) * yawMatrix(-y) * M; roll = atan2(R.i.y, R.i.x) */
    float unyaw[16], unpitch[16], tmp[16], rmat[16];
    euler_to_mat_lh(0.0f, -y_rad * RAD2DEG, 0.0f, unyaw);
    euler_to_mat_lh(-p_rad * RAD2DEG, 0.0f, 0.0f, unpitch);
    vog_mat4_mul(tmp, unyaw, nm);
    vog_mat4_mul(rmat, unpitch, tmp);
    *pitch = p_rad * RAD2DEG;
    *yaw   = y_rad * RAD2DEG;
    *roll  = atan2f(rmat[1], rmat[0]) * RAD2DEG;
}

static void mat3_to_quat(const float m[16], float *qw, float *qx, float *qy, float *qz) {
    /* Exact inverse of Blitz3D left-handed quat_to_mat()! */
    float c0l = sqrtf(m[0]*m[0] + m[1]*m[1] + m[2]*m[2]); if (c0l < 1e-6f) c0l = 1.0f;
    float c1l = sqrtf(m[4]*m[4] + m[5]*m[5] + m[6]*m[6]); if (c1l < 1e-6f) c1l = 1.0f;
    float c2l = sqrtf(m[8]*m[8] + m[9]*m[9] + m[10]*m[10]); if (c2l < 1e-6f) c2l = 1.0f;
    float m00 = m[0]/c0l, m01 = m[4]/c1l, m02 = m[8]/c2l;
    float m10 = m[1]/c0l, m11 = m[5]/c1l, m12 = m[9]/c2l;
    float m20 = m[2]/c0l, m21 = m[6]/c1l, m22 = m[10]/c2l;
    float tr = m00 + m11 + m22;
    float w, x, y, z;
    if (tr > 0.0f) {
        float s = sqrtf(tr + 1.0f) * 2.0f;
        w = 0.25f * s;
        x = (m12 - m21) / s;
        y = (m20 - m02) / s;
        z = (m01 - m10) / s;
    } else if (m00 > m11 && m00 > m22) {
        float s = sqrtf(1.0f + m00 - m11 - m22) * 2.0f;
        w = (m12 - m21) / s;
        x = 0.25f * s;
        y = (m01 + m10) / s;
        z = (m02 + m20) / s;
    } else if (m11 > m22) {
        float s = sqrtf(1.0f + m11 - m00 - m22) * 2.0f;
        w = (m20 - m02) / s;
        x = (m01 + m10) / s;
        y = 0.25f * s;
        z = (m12 + m21) / s;
    } else {
        float s = sqrtf(1.0f + m22 - m00 - m11) * 2.0f;
        w = (m01 - m10) / s;
        x = (m02 + m20) / s;
        y = (m12 + m21) / s;
        z = 0.25f * s;
    }
    float n = sqrtf(w*w + x*x + y*y + z*z);
    if (n > 1e-6f) { *qw = w/n; *qx = x/n; *qy = y/n; *qz = z/n; }
    else { *qw = 1.0f; *qx = *qy = *qz = 0.0f; }
}

bool vog_ent_effectively_visible(int32_t h) {
    int guard = 0;
    while (h > 0 && h < MAX_ENTITIES && g_entities[h].used && guard++ < 64) {
        if (!g_entities[h].visible) return false;
        h = g_entities[h].parent;
    }
    return true;
}

void vog_ent_set_world_mat(int32_t h, const float wmat[16]) {
    if (h <= 0 || h >= MAX_ENTITIES || !g_entities[h].used) return;
    BBEntity *e = &g_entities[h];
    float local[16];
    if (e->parent > 0 && g_entities[e->parent].used) {
        float pinv[16];
        vog_ent_update_world_mat(e->parent);
        vog_mat4_inv(pinv, g_entities[e->parent].world_mat);
        vog_mat4_mul(local, pinv, wmat);
    } else {
        memcpy(local, wmat, sizeof(local));
    }
    e->px = local[12]; e->py = local[13]; e->pz = local[14];
    float sx = sqrtf(local[0]*local[0] + local[1]*local[1] + local[2]*local[2]);
    float sy = sqrtf(local[4]*local[4] + local[5]*local[5] + local[6]*local[6]);
    float sz = sqrtf(local[8]*local[8] + local[9]*local[9] + local[10]*local[10]);
    e->sx = (sx > 1e-6f) ? sx : 1.0f;
    e->sy = (sy > 1e-6f) ? sy : 1.0f;
    e->sz = (sz > 1e-6f) ? sz : 1.0f;
    mat3_to_quat(local, &e->qw, &e->qx, &e->qy, &e->qz);
    e->use_quat = true;
    mat_to_euler_lh(local, &e->rx, &e->ry, &e->rz);
    vog_ent_mark_dirty(h);
}

static void build_local_mat(const BBEntity *e, float m[16]) {
    float rot[16], sc[16], tr[16], tmp[16];
    if (e->use_quat) quat_to_mat(e->qw, e->qx, e->qy, e->qz, rot);
    else euler_to_mat_lh(e->rx, e->ry, e->rz, rot);
    mat4_identity(sc); sc[0] = e->sx; sc[5] = e->sy; sc[10] = e->sz;
    mat4_identity(tr); tr[12] = e->px; tr[13] = e->py; tr[14] = e->pz;
    vog_mat4_mul(tmp, tr, rot);
    vog_mat4_mul(m, tmp, sc);
}

void vog_ent_mark_dirty(int32_t h) {
    if (h <= 0 || h >= MAX_ENTITIES || !g_entities[h].used) return;
    g_entities[h].mat_dirty = true;
    for (int32_t c = g_entities[h].first_child; c > 0; c = g_entities[c].next_sibling) {
        vog_ent_mark_dirty(c);
    }
}

void vog_ent_update_world_mat(int32_t h) {
    if (h <= 0 || h >= MAX_ENTITIES || !g_entities[h].used) return;
    BBEntity *e = &g_entities[h];
    if (!e->mat_dirty) return;
    float local[16];
    build_local_mat(e, local);
    if (e->parent > 0 && g_entities[e->parent].used) {
        vog_ent_update_world_mat(e->parent);
        vog_mat4_mul(e->world_mat, g_entities[e->parent].world_mat, local);
    } else {
        memcpy(e->world_mat, local, 16 * sizeof(float));
    }
    e->mat_dirty = false;
}

void vog_entity_world_pos(int32_t ent, float *ox, float *oy, float *oz) {
    if (ent <= 0 || ent >= MAX_ENTITIES || !g_entities[ent].used) { *ox = *oy = *oz = 0; return; }
    vog_ent_update_world_mat(ent);
    *ox = g_entities[ent].world_mat[12];
    *oy = g_entities[ent].world_mat[13];
    *oz = g_entities[ent].world_mat[14];
}

void vog_ent_recompute_aabb(int32_t h) {
    if (h <= 0 || h >= MAX_ENTITIES || !g_entities[h].used) return;
    BBEntity *e = &g_entities[h];
    float mn[3] = {1e30f, 1e30f, 1e30f}, mx[3] = {-1e30f, -1e30f, -1e30f};
    bool any = false;
    for (int s = 0; s < e->surf_count; s++) {
        BBSurface *sf = &g_surfaces[e->surfs[s]];
        bool use_bind = sf->skinned;
        for (int i = 0; i < sf->v_count; i++) {
            BBVertex *v = &sf->verts[i];
            float vx = use_bind ? v->bx : v->x;
            float vy = use_bind ? v->by : v->y;
            float vz = use_bind ? v->bz : v->z;
            if (vx < mn[0]) mn[0] = vx;
            if (vx > mx[0]) mx[0] = vx;
            if (vy < mn[1]) mn[1] = vy;
            if (vy > mx[1]) mx[1] = vy;
            if (vz < mn[2]) mn[2] = vz;
            if (vz > mx[2]) mx[2] = vz;
            any = true;
        }
    }
    if (!any) { mn[0]=mn[1]=mn[2]=-0.5f; mx[0]=mx[1]=mx[2]=0.5f; }
    memcpy(e->aabb_min, mn, 12); memcpy(e->aabb_max, mx, 12);
    e->aabb_valid = true;
}

/* ==========================================================================
 * Init / Shutdown / Allocators
 * ========================================================================== */

static void surface_release_vbo(BBSurface *sf) {
    if (g_gl_caps.gl_active && g_gl_caps.has_vbo) {
        if (sf->vbo_v) { g_glDeleteBuffers(1, &sf->vbo_v); sf->vbo_v = 0; }
        if (sf->vbo_i) { g_glDeleteBuffers(1, &sf->vbo_i); sf->vbo_i = 0; }
    }
    sf->vbo_dirty = true;
}

static void terrain_destroy(BBTerrain *tr) {
    if (!tr) return;
    if (tr->patch_ibo && g_gl_caps.gl_active && g_gl_caps.has_vbo) {
        g_glDeleteBuffers(1, &tr->patch_ibo);
    }
    free(tr->patch_indices);
    free(tr->heights);
    free(tr);
}

/* Blitz3D TextureFilter rules (verified @ 0x1003f880 & default ("", 9) @ 0x1000bb99) */
typedef struct TexFilterRule {
    char match[64];
    int32_t flags;
} TexFilterRule;

#define MAX_TEX_FILTERS 32
static TexFilterRule g_tex_filters[MAX_TEX_FILTERS];
static int g_tex_filter_count = 0;

static void tex_filters_reset_default(void) {
    g_tex_filter_count = 1;
    g_tex_filters[0].match[0] = '\0';
    g_tex_filters[0].flags = 9; /* color + mipmap default from blitz3d_create @ 0x1000bb99 */
}

static int32_t apply_tex_filters(const char *path, int32_t flags) {
    if (!path) return flags;
    for (int i = 0; i < g_tex_filter_count; i++) {
        const char *pat = g_tex_filters[i].match;
        if (pat[0] == '\0') {
            flags |= g_tex_filters[i].flags;
        } else {
            /* Case-insensitive substring match */
            size_t plen = strlen(pat);
            for (const char *p = path; *p; p++) {
                if (strncasecmp(p, pat, plen) == 0) {
                    flags |= g_tex_filters[i].flags;
                    break;
                }
            }
        }
    }
    return flags;
}

void vog_scene_init(void) {
    memset(g_textures, 0, sizeof(g_textures));
    memset(g_brushes, 0, sizeof(g_brushes));
    memset(g_entities, 0, sizeof(g_entities));
    memset(g_surfaces, 0, sizeof(g_surfaces));
    g_max_ent = 0;
    g_ambient_r = g_ambient_g = g_ambient_b = 128.0f;
    tex_filters_reset_default();
    vog_collision_reset();
}

static void fog_shader_shutdown(void);

void vog_scene_shutdown(void) {
    fog_shader_shutdown();
    for (int i = 1; i <= g_max_ent; i++) {
        if (g_entities[i].used) {
            free(g_entities[i].keys);
            free(g_entities[i].bone_list);
            terrain_destroy(g_entities[i].terrain);
        }
    }
    for (int i = 1; i < MAX_SURFACES; i++) {
        if (g_surfaces[i].used) {
            surface_release_vbo(&g_surfaces[i]);
            free(g_surfaces[i].verts);
            free(g_surfaces[i].indices);
        }
    }
    for (int i = 1; i < MAX_TEXTURES; i++) {
        if (g_textures[i].used) destroy_texture_slot(i);
    }
    memset(g_entities, 0, sizeof(g_entities));
    memset(g_surfaces, 0, sizeof(g_surfaces));
    g_max_ent = 0;
}

static void detach_from_parent(int32_t h) {
    BBEntity *e = &g_entities[h];
    if (e->parent > 0 && g_entities[e->parent].used) {
        int32_t *pp = &g_entities[e->parent].first_child;
        while (*pp > 0) {
            if (*pp == h) { *pp = e->next_sibling; break; }
            pp = &g_entities[*pp].next_sibling;
        }
    }
    e->parent = 0;
    e->next_sibling = 0;
}

static void attach_to_parent(int32_t h, int32_t parent) {
    detach_from_parent(h);
    if (parent > 0 && parent < MAX_ENTITIES && g_entities[parent].used && parent != h) {
        g_entities[h].parent = parent;
        g_entities[h].next_sibling = 0;
        /* Append at tail to preserve exact Blitz3D GetChild(1..N) creation order! */
        int32_t *pp = &g_entities[parent].first_child;
        while (*pp > 0) pp = &g_entities[*pp].next_sibling;
        *pp = h;
    }
}

int32_t vog_ent_alloc(BBEntityKind kind, int32_t parent) {
    for (int32_t i = 1; i < MAX_ENTITIES; i++) {
        if (!g_entities[i].used) {
            BBEntity *e = &g_entities[i];
            memset(e, 0, sizeof(BBEntity));
            e->used = true;
            e->visible = true;
            e->kind = kind;
            e->sx = e->sy = e->sz = 1.0f;
            e->r = e->g = e->b = 255.0f;
            e->alpha = 1.0f;
            e->blend = 1;
            e->spr_sx = e->spr_sy = 1.0f;
            e->spr_view_mode = 1;
            e->cam_near = 1.0f; e->cam_far = 1000.0f; e->cam_zoom = 1.0f;
            e->light_type = 1; e->light_range = 1000.0f;
            e->col_rx = e->col_ry = 1.0f;
            /* Blitz3D Object::Object() @ 0x10045536 initializes coll_box = [-1,-1,-1]..[+1,+1,+1]! */
            e->col_bx = -1.0f; e->col_by = -1.0f; e->col_bz = -1.0f;
            e->col_bw =  2.0f; e->col_bh =  2.0f; e->col_bd =  2.0f;
            e->has_col_box = true;
            e->mat_dirty = true;
            mat4_identity(e->world_mat);
            if (i > g_max_ent) g_max_ent = i;
            if (parent > 0) attach_to_parent(i, parent);
            return i;
        }
    }
    return 0;
}

int32_t vog_surf_alloc(int32_t owner_entity, int32_t brush_id) {
    if (owner_entity <= 0 || owner_entity >= MAX_ENTITIES || !g_entities[owner_entity].used) return 0;
    BBEntity *e = &g_entities[owner_entity];
    if (e->surf_count >= MAX_ENT_SURFS) return 0;
    for (int32_t i = 1; i < MAX_SURFACES; i++) {
        if (!g_surfaces[i].used) {
            memset(&g_surfaces[i], 0, sizeof(BBSurface));
            g_surfaces[i].used = true;
            g_surfaces[i].owner_entity = owner_entity;
            g_surfaces[i].brush_id = brush_id;
            g_surfaces[i].vbo_dirty = true;
            if (brush_id > 0 && brush_id < MAX_BRUSHES && g_brushes[brush_id].used) {
                g_surfaces[i].has_brush = true;
                g_surfaces[i].brush = g_brushes[brush_id];
                for (int t = 0; t < 8; t++) vog_tex_retain(g_surfaces[i].brush.tex[t]);
            }
            e->surfs[e->surf_count++] = i;
            return i;
        }
    }
    return 0;
}

/* ==========================================================================
 * Textures & Brushes API (Blitz3D Reference-Counted Textures!)
 * ========================================================================== */

static void destroy_texture_slot(int32_t tex) {
    if (tex <= 0 || tex >= MAX_TEXTURES || !g_textures[tex].used) return;
    BBTexture *t = &g_textures[tex];
    if (g_gl_caps.gl_active) {
        if (t->frame_ids) { glDeleteTextures(t->frames, t->frame_ids); }
        else if (t->gl_id) { glDeleteTextures(1, &t->gl_id); }
        if (t->hd_gl_id) { glDeleteTextures(1, &t->hd_gl_id); }
    }
    free(t->frame_ids);
    memset(t, 0, sizeof(BBTexture));
}

void vog_tex_retain(int32_t tex) {
    if (tex <= 0 || tex >= MAX_TEXTURES || !g_textures[tex].used) return;
    g_textures[tex].refcount++;
}

void vog_tex_release(int32_t tex) {
    if (tex <= 0 || tex >= MAX_TEXTURES || !g_textures[tex].used) return;
    g_textures[tex].refcount--;
    if (g_textures[tex].refcount <= 0) {
        destroy_texture_slot(tex);
    }
}

static int32_t alloc_texture_slot(void) {
    for (int32_t i = 1; i < MAX_TEXTURES; i++) {
        if (!g_textures[i].used) {
            memset(&g_textures[i], 0, sizeof(BBTexture));
            g_textures[i].used = true;
            g_textures[i].refcount = 1;
            g_textures[i].user_freed = false;
            g_textures[i].scale_u = g_textures[i].scale_v = 1.0f;
            g_textures[i].blend = 2; /* multiply default */
            return i;
        }
    }
    return 0;
}

/* Exact Blitz3D loadSurface / buildMask / buildAlpha semantics verified in
 * vog_unpacked_image.bin @ 0x1002ed76..0x1002f0ca & Texture::Texture @ 0x1003f0f0:
 *   - flags & 4 (MASK) implies flags |= 3 and runs buildMask: a = (R|G|B) != 0 ? 255 : 0
 *   - flags & 2 (ALPHA) without MASK on an image with no native alpha (e.g. indexed
 *     gfx\smoke.png or RGB city\clouds.jpg) runs buildAlpha: a = (R+G+B)/3, and if
 *     !(flags & 1) also sets RGB = 255.
 *   - !(flags & 2) forces all pixel alpha to 255. */
static void apply_tex_flags_rgba(uint8_t *rgba, int w, int h, int flags, bool file_has_alpha,
                                 bool preserve_hd_alpha, bool *out_has_alpha, bool *out_binary_alpha) {
    size_t n = (size_t)w * (size_t)h;
    if (flags & 4) flags |= 3;
    if (flags & 2) {
        if ((flags & 4) && !(preserve_hd_alpha && file_has_alpha)) {
            for (size_t i = 0; i < n; i++) {
                uint8_t *p = rgba + i * 4;
                p[3] = (p[0] || p[1] || p[2]) ? 255 : 0;
            }
        } else if (!file_has_alpha) {
            bool white_rgb = !(flags & 1);
            for (size_t i = 0; i < n; i++) {
                uint8_t *p = rgba + i * 4;
                p[3] = (uint8_t)(((unsigned)p[0] + (unsigned)p[1] + (unsigned)p[2]) / 3u);
                if (white_rgb) { p[0] = p[1] = p[2] = 255; }
            }
        }
    } else {
        for (size_t i = 0; i < n; i++) {
            rgba[i * 4 + 3] = 255;
        }
    }
    bool any_trans = false, any_mid = false;
    for (size_t i = 0; i < n; i++) {
        uint8_t a = rgba[i * 4 + 3];
        if (a < 250) {
            any_trans = true;
            if (a > 5) any_mid = true;
        }
    }
    if (out_has_alpha) *out_has_alpha = any_trans;
    if (out_binary_alpha) *out_binary_alpha = any_trans && !any_mid;
}

int32_t _floadtexture(BBStr *file, int32_t flags) {
    char path[1024];
    const char *raw = vog_str_cstr(file);
    int32_t eff_flags = apply_tex_filters(raw, flags ? flags : 1);
    if (eff_flags & 4) eff_flags |= 3;
    bool ok = vog_resolve_path(raw, path, sizeof(path), false);
    __bbStrRelease(file);
    if (!ok) return 0;

    char hd_path[1200];
    bool has_hd_file = vog_resolve_hd_override(path, hd_path, sizeof(hd_path));

    int w = 0, h = 0;
    bool file_has_alpha = false;
    uint8_t *rgba = NULL;
    bool base_is_hd = false;

    /* When --cheats is enabled and an HD override exists, keep BOTH original and HD GL textures
     * resident so F12 can swap between HD and original retail textures instantaneously. */
    if (has_hd_file && !g_vog_cfg.cheats) {
        rgba = vog_img_load_rgba_ex(hd_path, &w, &h, &file_has_alpha);
        if (rgba && w > 0 && h > 0) {
            base_is_hd = true;
            if (g_vog_cfg.verbose) {
                fprintf(stderr, "[HD] Loaded texture override %s (%dx%d)\n", hd_path, w, h);
            }
        } else if (rgba) {
            vog_img_free(rgba);
            rgba = NULL;
        }
    }
    if (!rgba) {
        rgba = vog_img_load_rgba_ex(path, &w, &h, &file_has_alpha);
    }
    if (!rgba) return 0;
    bool has_a = false, bin_a = false;
    apply_tex_flags_rgba(rgba, w, h, eff_flags, file_has_alpha, base_is_hd, &has_a, &bin_a);
    int32_t slot = alloc_texture_slot();
    if (!slot) { vog_img_free(rgba); return 0; }
    BBTexture *t = &g_textures[slot];
    t->orig_w = w; t->orig_h = h; t->flags = eff_flags;
    t->has_alpha = has_a; t->has_binary_alpha = bin_a;
    t->gl_id = vog_gl_upload_texture(rgba, w, h, eff_flags, &t->tex_w, &t->tex_h, NULL, NULL);
    vog_img_free(rgba);

    if (has_hd_file && !base_is_hd) {
        int hdw = 0, hdh = 0;
        bool hd_file_alpha = false;
        uint8_t *hd_rgba = vog_img_load_rgba_ex(hd_path, &hdw, &hdh, &hd_file_alpha);
        if (hd_rgba && hdw > 0 && hdh > 0) {
            bool hd_a = false, hd_bin_a = false;
            apply_tex_flags_rgba(hd_rgba, hdw, hdh, eff_flags, hd_file_alpha, true, &hd_a, &hd_bin_a);
            t->hd_has_alpha = hd_a;
            t->hd_has_binary_alpha = hd_bin_a;
            t->hd_gl_id = vog_gl_upload_texture(hd_rgba, hdw, hdh, eff_flags, NULL, NULL, NULL, NULL);
            if (g_vog_cfg.verbose) {
                fprintf(stderr, "[HD] Loaded swappable texture override %s (%dx%d)\n", hd_path, hdw, hdh);
            }
        }
        if (hd_rgba) vog_img_free(hd_rgba);
    }
    return slot;
}

int32_t _floadanimtexture(BBStr *file, int32_t flags, int32_t width, int32_t height, int32_t first, int32_t count) {
    char path[1024];
    const char *raw = vog_str_cstr(file);
    int32_t eff_flags = apply_tex_filters(raw, flags ? flags : 1);
    if (eff_flags & 4) eff_flags |= 3;
    bool ok = vog_resolve_path(raw, path, sizeof(path), false);
    __bbStrRelease(file);
    if (!ok || width <= 0 || height <= 0 || count <= 0) return 0;
    int w = 0, h = 0;
    bool file_has_alpha = false;
    uint8_t *rgba = vog_img_load_rgba_ex(path, &w, &h, &file_has_alpha);
    if (!rgba) return 0;
    bool has_a = false, bin_a = false;
    apply_tex_flags_rgba(rgba, w, h, eff_flags, file_has_alpha, false, &has_a, &bin_a);
    int32_t slot = alloc_texture_slot();
    if (!slot) { vog_img_free(rgba); return 0; }
    BBTexture *t = &g_textures[slot];
    t->orig_w = width; t->orig_h = height; t->flags = eff_flags;
    t->has_alpha = has_a; t->has_binary_alpha = bin_a;
    t->frames = count;
    t->frame_ids = (GLuint *)calloc((size_t)count, sizeof(GLuint));
    int cols = w / width; if (cols < 1) cols = 1;
    uint8_t *sub = (uint8_t *)malloc((size_t)width * (size_t)height * 4);
    for (int f = 0; f < count; f++) {
        int fi = first + f;
        int fx = (fi % cols) * width;
        int fy = (fi / cols) * height;
        for (int row = 0; row < height; row++) {
            int sy = fy + row; if (sy >= h) sy = h - 1;
            int sx = fx; if (sx + width > w) sx = 0;
            memcpy(sub + (size_t)row * (size_t)width * 4, rgba + ((size_t)sy * (size_t)w + (size_t)sx) * 4, (size_t)width * 4);
        }
        t->frame_ids[f] = vog_gl_upload_texture(sub, width, height, eff_flags, &t->tex_w, &t->tex_h, NULL, NULL);
    }
    t->gl_id = t->frame_ids[0];
    free(sub);
    vog_img_free(rgba);
    return slot;
}

void _ffreetexture(int32_t tex) {
    if (tex <= 0 || tex >= MAX_TEXTURES || !g_textures[tex].used) return;
    if (!g_textures[tex].user_freed) {
        g_textures[tex].user_freed = true;
        vog_tex_release(tex);
    }
}

void _ftextureblend(int32_t tex, int32_t blend) { if (tex > 0 && tex < MAX_TEXTURES && g_textures[tex].used) g_textures[tex].blend = blend; }
void _ftexturecoords(int32_t tex, int32_t coords) { if (tex > 0 && tex < MAX_TEXTURES && g_textures[tex].used) g_textures[tex].coords = coords; }
void _fscaletexture(int32_t tex, float u, float v) { if (tex > 0 && tex < MAX_TEXTURES && g_textures[tex].used) { g_textures[tex].scale_u = u; g_textures[tex].scale_v = v; } }
void _frotatetexture(int32_t tex, float angle) { if (tex > 0 && tex < MAX_TEXTURES && g_textures[tex].used) g_textures[tex].angle_deg = angle; }
void _ftexturefilter(BBStr *match_text, int32_t flags) {
    if (g_tex_filter_count < MAX_TEX_FILTERS) {
        TexFilterRule *f = &g_tex_filters[g_tex_filter_count++];
        snprintf(f->match, sizeof(f->match), "%s", vog_str_cstr(match_text));
        f->flags = flags;
    }
    __bbStrRelease(match_text);
}
void _fcleartexturefilters(void) { g_tex_filter_count = 0; }

int32_t _fcreatebrush(float r, float g, float b) {
    for (int32_t i = 1; i < MAX_BRUSHES; i++) {
        if (!g_brushes[i].used) {
            memset(&g_brushes[i], 0, sizeof(BBBrush));
            g_brushes[i].used = true;
            g_brushes[i].r = r; g_brushes[i].g = g; g_brushes[i].b = b;
            g_brushes[i].alpha = 1.0f; g_brushes[i].blend = 1;
            return i;
        }
    }
    return 0;
}

int32_t _floadbrush(BBStr *file, int32_t flags, float u_scale, float v_scale) {
    int32_t th = _floadtexture(file, flags);
    int32_t bh = _fcreatebrush(255.0f, 255.0f, 255.0f);
    if (bh && th) {
        _fscaletexture(th, u_scale != 0.0f ? u_scale : 1.0f, v_scale != 0.0f ? v_scale : 1.0f);
        _fbrushtexture(bh, th, 0, 0);
        _ffreetexture(th); /* brush holds its own ref */
    } else if (th) {
        _ffreetexture(th);
    }
    return bh;
}

void _ffreebrush(int32_t brush) {
    if (brush <= 0 || brush >= MAX_BRUSHES || !g_brushes[brush].used) return;
    for (int t = 0; t < 8; t++) {
        if (g_brushes[brush].tex[t] > 0) vog_tex_release(g_brushes[brush].tex[t]);
        g_brushes[brush].tex[t] = 0;
    }
    g_brushes[brush].used = false;
}
void _fbrushalpha(int32_t brush, float alpha) { if (brush > 0 && brush < MAX_BRUSHES && g_brushes[brush].used) g_brushes[brush].alpha = alpha; }
void _fbrushshininess(int32_t brush, float s) { if (brush > 0 && brush < MAX_BRUSHES && g_brushes[brush].used) g_brushes[brush].shininess = s; }
void _fbrushtexture(int32_t brush, int32_t tex, int32_t frame, int32_t idx) {
    if (brush > 0 && brush < MAX_BRUSHES && g_brushes[brush].used && idx >= 0 && idx < 8) {
        int32_t old = g_brushes[brush].tex[idx];
        if (tex > 0) vog_tex_retain(tex);
        if (old > 0) vog_tex_release(old);
        g_brushes[brush].tex[idx] = tex;
        g_brushes[brush].tex_frame[idx] = frame;
    }
}

/* ==========================================================================
 * Surface Construction & Manipulation
 * ========================================================================== */

int32_t _fcreatesurface(int32_t mesh, int32_t brush) { return vog_surf_alloc(mesh, brush); }
int32_t _fgetsurface(int32_t mesh, int32_t idx) {
    if (mesh <= 0 || mesh >= MAX_ENTITIES || !g_entities[mesh].used) return 0;
    if (idx < 1 || idx > g_entities[mesh].surf_count) return 0;
    return g_entities[mesh].surfs[idx - 1];
}

int32_t _faddvertex(int32_t surf, float x, float y, float z, float u, float v, float w) {
    (void)w;
    if (surf <= 0 || surf >= MAX_SURFACES || !g_surfaces[surf].used) return 0;
    BBSurface *sf = &g_surfaces[surf];
    if (sf->v_count >= sf->v_cap) {
        sf->v_cap = sf->v_cap ? sf->v_cap * 2 : 32;
        sf->verts = (BBVertex *)realloc(sf->verts, (size_t)sf->v_cap * sizeof(BBVertex));
    }
    int idx = sf->v_count++;
    BBVertex *vt = &sf->verts[idx];
    memset(vt, 0, sizeof(*vt));
    vt->x = vt->bx = x; vt->y = vt->by = y; vt->z = vt->bz = z;
    vt->ny = vt->bny = 1.0f;
    vt->r = vt->g = vt->b = vt->a = 1.0f;
    vt->u0 = vt->u1 = u; vt->v0 = vt->v1 = v;
    sf->vbo_dirty = true;
    g_entities[sf->owner_entity].aabb_valid = false;
    return idx;
}

int32_t _faddtriangle(int32_t surf, int32_t v0, int32_t v1, int32_t v2) {
    if (surf <= 0 || surf >= MAX_SURFACES || !g_surfaces[surf].used) return 0;
    BBSurface *sf = &g_surfaces[surf];
    if (sf->i_count + 3 > sf->i_cap) {
        sf->i_cap = sf->i_cap ? sf->i_cap * 2 : 96;
        sf->indices = (uint32_t *)realloc(sf->indices, (size_t)sf->i_cap * sizeof(uint32_t));
    }
    int tid = sf->i_count / 3;
    sf->indices[sf->i_count++] = (uint32_t)v0;
    sf->indices[sf->i_count++] = (uint32_t)v1;
    sf->indices[sf->i_count++] = (uint32_t)v2;
    sf->vbo_dirty = true;
    return tid;
}

int32_t _fcountvertices(int32_t surf) { return (surf > 0 && surf < MAX_SURFACES && g_surfaces[surf].used) ? g_surfaces[surf].v_count : 0; }
float _fvertexx(int32_t surf, int32_t idx) { return (surf > 0 && surf < MAX_SURFACES && idx >= 0 && idx < g_surfaces[surf].v_count) ? g_surfaces[surf].verts[idx].x : 0.0f; }
float _fvertexz(int32_t surf, int32_t idx) { return (surf > 0 && surf < MAX_SURFACES && idx >= 0 && idx < g_surfaces[surf].v_count) ? g_surfaces[surf].verts[idx].z : 0.0f; }
void _fvertexcoords(int32_t surf, int32_t idx, float x, float y, float z) {
    if (surf <= 0 || surf >= MAX_SURFACES || idx < 0 || idx >= g_surfaces[surf].v_count) return;
    BBSurface *sf = &g_surfaces[surf];
    BBVertex *v = &sf->verts[idx];
    v->x = v->bx = x; v->y = v->by = y; v->z = v->bz = z;
    if (sf->vbo_v) sf->dynamic_verts = true;
    sf->vbo_dirty = true;
    g_entities[sf->owner_entity].aabb_valid = false;
}
void _fvertextexcoords(int32_t surf, int32_t idx, float u, float v, float w, int32_t set) {
    (void)w;
    if (surf <= 0 || surf >= MAX_SURFACES || idx < 0 || idx >= g_surfaces[surf].v_count) return;
    BBSurface *sf = &g_surfaces[surf];
    if (set == 0) { sf->verts[idx].u0 = u; sf->verts[idx].v0 = v; }
    else          { sf->verts[idx].u1 = u; sf->verts[idx].v1 = v; }
    if (sf->vbo_v) sf->dynamic_verts = true;
    sf->vbo_dirty = true;
}

void _fupdatenormals(int32_t mesh) {
    if (mesh <= 0 || mesh >= MAX_ENTITIES || !g_entities[mesh].used) return;
    BBEntity *e = &g_entities[mesh];
    for (int s = 0; s < e->surf_count; s++) {
        BBSurface *sf = &g_surfaces[e->surfs[s]];
        for (int i = 0; i < sf->v_count; i++) { sf->verts[i].nx = sf->verts[i].ny = sf->verts[i].nz = 0.0f; }
        for (int t = 0; t + 2 < sf->i_count; t += 3) {
            BBVertex *a = &sf->verts[sf->indices[t]];
            BBVertex *b = &sf->verts[sf->indices[t + 1]];
            BBVertex *c = &sf->verts[sf->indices[t + 2]];
            float e1x = b->x - a->x, e1y = b->y - a->y, e1z = b->z - a->z;
            float e2x = c->x - a->x, e2y = c->y - a->y, e2z = c->z - a->z;
            float nx = e1y*e2z - e1z*e2y, ny = e1z*e2x - e1x*e2z, nz = e1x*e2y - e1y*e2x;
            a->nx += nx; a->ny += ny; a->nz += nz;
            b->nx += nx; b->ny += ny; b->nz += nz;
            c->nx += nx; c->ny += ny; c->nz += nz;
        }
        for (int i = 0; i < sf->v_count; i++) {
            BBVertex *v = &sf->verts[i];
            float l = sqrtf(v->nx*v->nx + v->ny*v->ny + v->nz*v->nz);
            if (l > 1e-6f) { v->nx /= l; v->ny /= l; v->nz /= l; } else { v->ny = 1.0f; }
            v->bnx = v->nx; v->bny = v->ny; v->bnz = v->nz;
        }
        sf->vbo_dirty = true;
    }
}

/* ==========================================================================
 * Entity Creation Primitives & Loaders
 * ========================================================================== */

int32_t _fcreatepivot(int32_t parent)  { return vog_ent_alloc(ENT_PIVOT, parent); }
int32_t _fcreatemesh(int32_t parent)   { return vog_ent_alloc(ENT_MESH, parent); }
int32_t _fcreatecamera(int32_t parent) { return vog_ent_alloc(ENT_CAMERA, parent); }
int32_t _fcreatemirror(int32_t parent) { return vog_ent_alloc(ENT_MIRROR, parent); }

int32_t _fcreatelight(int32_t type, int32_t parent) {
    int32_t h = vog_ent_alloc(ENT_LIGHT, parent);
    if (h) g_entities[h].light_type = type > 0 ? type : 1;
    return h;
}

int32_t _fcreatesprite(int32_t parent) {
    /* Real Blitz3D bbCreateSprite (0x10009193): defaults to FX=1 (fullbright). */
    int32_t h = vog_ent_alloc(ENT_SPRITE, parent);
    if (h) g_entities[h].fx = 1;
    return h;
}

int32_t _floadsprite(BBStr *file, int32_t flags, int32_t parent) {
    /* Real Blitz3D bbLoadSprite (0x100091fd):
     * 1. Texture::Texture (0x1003f010) sets is_transparent = ((flags & (2|4)) != 0).
     * 2. If texture fails to load, returns 0.
     * 3. Sets blend = is_transparent ? BLEND_ALPHA(1) : BLEND_ADD(3) (0x10009283..0x10009295)
     *    and FX = 1 (fullbright, 0x1000929a..0x1000929e).
     * This is why opaque RGB sprites loaded with flags=1 or 9 (like gfx\anchor.png)
     * automatically render additively with black transparent! */
    int32_t eff_flags = flags ? flags : 1;
    int32_t th = _floadtexture(file, eff_flags);
    if (!th) return 0;
    int32_t h = vog_ent_alloc(ENT_SPRITE, parent);
    if (h) {
        _fentitytexture(h, th, 0, 0);
        g_entities[h].blend = ((eff_flags & (2 | 4)) != 0) ? 1 : 3;
        g_entities[h].fx = 1;
    }
    _ffreetexture(th);
    return h;
}

int32_t _fcreatecube(int32_t parent) {
    int32_t m = vog_ent_alloc(ENT_MESH, parent);
    int32_t s = vog_surf_alloc(m, 0);
    /* Blitz3D LH CW outward winding */
    static const float faces[6][4][5] = {
        {{-1, 1,-1,0,0},{ 1, 1,-1,1,0},{ 1,-1,-1,1,1},{-1,-1,-1,0,1}},
        {{ 1, 1, 1,0,0},{-1, 1, 1,1,0},{-1,-1, 1,1,1},{ 1,-1, 1,0,1}},
        {{-1, 1, 1,0,0},{-1, 1,-1,1,0},{-1,-1,-1,1,1},{-1,-1, 1,0,1}},
        {{ 1, 1,-1,0,0},{ 1, 1, 1,1,0},{ 1,-1, 1,1,1},{ 1,-1,-1,0,1}},
        {{-1, 1, 1,0,0},{ 1, 1, 1,1,0},{ 1, 1,-1,1,1},{-1, 1,-1,0,1}},
        {{-1,-1,-1,0,0},{ 1,-1,-1,1,0},{ 1,-1, 1,1,1},{-1,-1, 1,0,1}},
    };
    for (int f = 0; f < 6; f++) {
        int v0 = _faddvertex(s, faces[f][0][0], faces[f][0][1], faces[f][0][2], faces[f][0][3], faces[f][0][4], 1);
        int v1 = _faddvertex(s, faces[f][1][0], faces[f][1][1], faces[f][1][2], faces[f][1][3], faces[f][1][4], 1);
        int v2 = _faddvertex(s, faces[f][2][0], faces[f][2][1], faces[f][2][2], faces[f][2][3], faces[f][2][4], 1);
        int v3 = _faddvertex(s, faces[f][3][0], faces[f][3][1], faces[f][3][2], faces[f][3][3], faces[f][3][4], 1);
        _faddtriangle(s, v0, v1, v2); _faddtriangle(s, v0, v2, v3);
    }
    _fupdatenormals(m);
    vog_ent_recompute_aabb(m);
    return m;
}

int32_t _fcreateplane(int32_t segments, int32_t parent) {
    (void)segments;
    int32_t m = vog_ent_alloc(ENT_MESH, parent);
    int32_t s = vog_surf_alloc(m, 0);
    float d = 500.0f;
    int v0 = _faddvertex(s, -d, 0, -d, 0, 0, 1);
    int v1 = _faddvertex(s, -d, 0,  d, 0, 100, 1);
    int v2 = _faddvertex(s,  d, 0,  d, 100, 100, 1);
    int v3 = _faddvertex(s,  d, 0, -d, 100, 0, 1);
    _faddtriangle(s, v0, v1, v2); _faddtriangle(s, v0, v2, v3);
    _fupdatenormals(m);
    vog_ent_recompute_aabb(m);
    g_entities[m].is_plane = true;
    return m;
}

int32_t _fcreatesphere(int32_t segments, int32_t parent) {
    int seg = segments < 4 ? 8 : (segments > 32 ? 32 : segments);
    int32_t m = vog_ent_alloc(ENT_MESH, parent);
    int32_t s = vog_surf_alloc(m, 0);
    int rings = seg, slices = seg * 2;
    for (int r = 0; r <= rings; r++) {
        float phi = (float)r * 3.14159265f / (float)rings;
        float y = cosf(phi), sr = sinf(phi);
        for (int sl = 0; sl <= slices; sl++) {
            float th = (float)sl * 6.2831853f / (float)slices;
            _faddvertex(s, sr * cosf(th), y, sr * sinf(th), (float)sl / (float)slices, (float)r / (float)rings, 1);
        }
    }
    for (int r = 0; r < rings; r++) {
        for (int sl = 0; sl < slices; sl++) {
            int a = r * (slices + 1) + sl, b = a + slices + 1;
            _faddtriangle(s, a, b, a + 1);
            _faddtriangle(s, a + 1, b, b + 1);
        }
    }
    _fupdatenormals(m);
    vog_ent_recompute_aabb(m);
    return m;
}

int32_t _fcreatecylinder(int32_t segments, int32_t solid, int32_t parent) {
    (void)solid;
    int seg = segments < 4 ? 8 : (segments > 32 ? 32 : segments);
    int32_t m = vog_ent_alloc(ENT_MESH, parent);
    int32_t s = vog_surf_alloc(m, 0);
    for (int i = 0; i <= seg; i++) {
        float th = (float)i * 6.2831853f / (float)seg;
        _faddvertex(s, cosf(th), -1.0f, sinf(th), (float)i / (float)seg, 1.0f, 1);
        _faddvertex(s, cosf(th),  1.0f, sinf(th), (float)i / (float)seg, 0.0f, 1);
    }
    for (int i = 0; i < seg; i++) {
        int b = i * 2;
        _faddtriangle(s, b, b + 1, b + 2);
        _faddtriangle(s, b + 2, b + 1, b + 3);
    }
    _fupdatenormals(m);
    vog_ent_recompute_aabb(m);
    return m;
}

static int32_t load_mesh_common(BBStr *file, int32_t parent, bool anim) {
    char path[1024];
    bool ok = vog_resolve_path(vog_str_cstr(file), path, sizeof(path), false);
    __bbStrRelease(file);
    if (!ok) return 0;
    const char *ext = strrchr(path, '.');
    if (ext && (strcasecmp(ext, ".3ds") == 0)) return vog_load_3ds(path, parent);
    return vog_load_b3d(path, parent, anim);
}

int32_t _floadmesh(BBStr *file, int32_t parent)     { return load_mesh_common(file, parent, false); }
int32_t _floadanimmesh(BBStr *file, int32_t parent) { return load_mesh_common(file, parent, true); }

int32_t _floadterrain(BBStr *heightmap_file, int32_t parent) {
    char path[1024];
    bool ok = vog_resolve_path(vog_str_cstr(heightmap_file), path, sizeof(path), false);
    __bbStrRelease(heightmap_file);
    if (!ok) return 0;
    return vog_load_terrain_png(path, parent);
}

void _fterraindetail(int32_t terrain, int32_t detail_level, int32_t morph) { (void)terrain; (void)detail_level; (void)morph; }
void _fterrainshading(int32_t terrain, int32_t enable) { (void)terrain; (void)enable; }

/* Deep clone entity + surfaces + collision/pick/bones + child hierarchy.
 * Verified against vog_unpacked_image.bin:
 *   CopyEntity (0x10009e19) -> Object::Object(copy) (0x10045810) -> Object::copy (0x10045c30)
 *   -> showEntityRecursive (0x10007005, makes clone visible & calls ResetEntity recursively). */
typedef struct CopyMapEntry {
    int32_t src;
    int32_t dst;
} CopyMapEntry;

typedef struct CopyMap {
    CopyMapEntry entries[512];
    int count;
} CopyMap;

static int32_t copy_map_lookup(const CopyMap *m, int32_t src_h) {
    for (int i = 0; i < m->count; i++) {
        if (m->entries[i].src == src_h) return m->entries[i].dst;
    }
    return src_h;
}

static void clear_capture_recursive(int32_t h) {
    if (h <= 0 || h >= MAX_ENTITIES || !g_entities[h].used) return;
    g_entities[h].capt_valid = false;
    for (int32_t c = g_entities[h].first_child; c > 0; c = g_entities[c].next_sibling) {
        clear_capture_recursive(c);
    }
}

static void reset_entity_recursive(int32_t h) {
    if (h <= 0 || h >= MAX_ENTITIES || !g_entities[h].used) return;
    _fresetentity(h);
    g_entities[h].capt_valid = false;
    for (int32_t c = g_entities[h].first_child; c > 0; c = g_entities[c].next_sibling) {
        reset_entity_recursive(c);
    }
}

static int32_t copy_entity_rec(int32_t entity, int32_t parent, CopyMap *map) {
    if (entity <= 0 || entity >= MAX_ENTITIES || !g_entities[entity].used) return 0;
    BBEntity *src = &g_entities[entity];
    int32_t nh = vog_ent_alloc(src->kind, parent);
    if (!nh) return 0;
    if (map->count < 512) {
        map->entries[map->count++] = (CopyMapEntry){entity, nh};
    }
    BBEntity *dst = &g_entities[nh];
    memcpy(dst->name, src->name, sizeof(dst->name));
    /* CopyEntity ALWAYS makes cloned entities visible via 0x10007005 (showEntityRecursive)! */
    dst->visible = true;
    dst->px = src->px; dst->py = src->py; dst->pz = src->pz;
    dst->rx = src->rx; dst->ry = src->ry; dst->rz = src->rz;
    dst->sx = src->sx; dst->sy = src->sy; dst->sz = src->sz;
    dst->use_quat = src->use_quat;
    dst->qw = src->qw; dst->qx = src->qx; dst->qy = src->qy; dst->qz = src->qz;
    dst->r = src->r; dst->g = src->g; dst->b = src->b;
    dst->alpha = src->alpha; dst->shininess = src->shininess;
    dst->blend = src->blend; dst->fx = src->fx; dst->order = src->order;
    dst->is_plane = src->is_plane;
    dst->auto_fade = src->auto_fade;
    dst->fade_near = src->fade_near; dst->fade_far = src->fade_far;
    dst->spr_sx = src->spr_sx; dst->spr_sy = src->spr_sy;
    dst->spr_hx = src->spr_hx; dst->spr_hy = src->spr_hy;
    dst->spr_angle = src->spr_angle; dst->spr_view_mode = src->spr_view_mode;
    dst->cam_cls_r = src->cam_cls_r; dst->cam_cls_g = src->cam_cls_g; dst->cam_cls_b = src->cam_cls_b;
    dst->cam_near = src->cam_near; dst->cam_far = src->cam_far; dst->cam_zoom = src->cam_zoom;
    dst->cam_fog_mode = src->cam_fog_mode;
    dst->cam_fog_r = src->cam_fog_r; dst->cam_fog_g = src->cam_fog_g; dst->cam_fog_b = src->cam_fog_b;
    dst->cam_fog_near = src->cam_fog_near; dst->cam_fog_far = src->cam_fog_far;
    dst->light_type = src->light_type; dst->light_range = src->light_range;
    dst->light_inner = src->light_inner; dst->light_outer = src->light_outer;
    /* Collision & picking fields from Object::Object(copy) @ 0x10045810! */
    dst->col_type = src->col_type;
    dst->col_rx = src->col_rx; dst->col_ry = src->col_ry;
    dst->col_bx = src->col_bx; dst->col_by = src->col_by; dst->col_bz = src->col_bz;
    dst->col_bw = src->col_bw; dst->col_bh = src->col_bh; dst->col_bd = src->col_bd;
    dst->has_col_box = src->has_col_box;
    dst->pick_mode = src->pick_mode;
    dst->pick_obscurer = src->pick_obscurer;
    /* Skeletal bone metadata */
    dst->is_bone = src->is_bone;
    memcpy(dst->inv_bind, src->inv_bind, sizeof(dst->inv_bind));
    memcpy(dst->tex, src->tex, sizeof(dst->tex));
    memcpy(dst->tex_frame, src->tex_frame, sizeof(dst->tex_frame));
    for (int t = 0; t < 8; t++) vog_tex_retain(dst->tex[t]);
    dst->anim_len = src->anim_len; dst->anim_fps = src->anim_fps;
    dst->seq_count = src->seq_count;
    memcpy(dst->seqs, src->seqs, sizeof(dst->seqs));
    if (src->key_count > 0) {
        dst->key_count = dst->key_cap = src->key_count;
        dst->keys = (BBKey *)malloc((size_t)src->key_count * sizeof(BBKey));
        memcpy(dst->keys, src->keys, (size_t)src->key_count * sizeof(BBKey));
    }
    for (int s = 0; s < src->surf_count; s++) {
        BBSurface *ssf = &g_surfaces[src->surfs[s]];
        int32_t nsh = vog_surf_alloc(nh, 0);
        if (nsh) {
            BBSurface *dsf = &g_surfaces[nsh];
            dsf->brush_id = ssf->brush_id;
            dsf->has_brush = ssf->has_brush;
            dsf->brush = ssf->brush;
            if (dsf->has_brush) {
                for (int t = 0; t < 8; t++) vog_tex_retain(dsf->brush.tex[t]);
            }
            dsf->v_count = dsf->v_cap = ssf->v_count;
            dsf->verts = (BBVertex *)malloc((size_t)(ssf->v_count > 0 ? ssf->v_count : 1) * sizeof(BBVertex));
            if (ssf->v_count > 0) memcpy(dsf->verts, ssf->verts, (size_t)ssf->v_count * sizeof(BBVertex));
            dsf->i_count = dsf->i_cap = ssf->i_count;
            dsf->indices = (uint32_t *)malloc((size_t)(ssf->i_count > 0 ? ssf->i_count : 1) * sizeof(uint32_t));
            if (ssf->i_count > 0) memcpy(dsf->indices, ssf->indices, (size_t)ssf->i_count * sizeof(uint32_t));
            dsf->skinned = ssf->skinned;
        }
    }
    for (int32_t c = src->first_child; c > 0; c = g_entities[c].next_sibling) {
        copy_entity_rec(c, nh, map);
    }
    vog_ent_recompute_aabb(nh);
    vog_ent_mark_dirty(nh);
    return nh;
}

int32_t _fcopyentity(int32_t entity, int32_t parent) {
    CopyMap map;
    map.count = 0;
    int32_t nh = copy_entity_rec(entity, parent, &map);
    if (!nh) return 0;
    /* Remap skeletal bone_list pointers to cloned child bone entities (Object::copy @ 0x10045ca2)! */
    for (int i = 0; i < map.count; i++) {
        BBEntity *src = &g_entities[map.entries[i].src];
        BBEntity *dst = &g_entities[map.entries[i].dst];
        if (src->bone_count > 0 && src->bone_list) {
            dst->bone_count = src->bone_count;
            dst->bone_list = (int32_t *)malloc((size_t)src->bone_count * sizeof(int32_t));
            for (int bi = 0; bi < src->bone_count; bi++) {
                dst->bone_list[bi] = copy_map_lookup(&map, src->bone_list[bi]);
            }
        }
    }
    reset_entity_recursive(nh);
    return nh;
}

void _ffreeentity(int32_t entity) {
    if (entity <= 0 || entity >= MAX_ENTITIES || !g_entities[entity].used) return;
    while (g_entities[entity].first_child > 0) {
        _ffreeentity(g_entities[entity].first_child);
    }
    detach_from_parent(entity);
    BBEntity *e = &g_entities[entity];
    for (int t = 0; t < 8; t++) {
        if (e->tex[t] > 0) vog_tex_release(e->tex[t]);
    }
    for (int s = 0; s < e->surf_count; s++) {
        int32_t sh = e->surfs[s];
        if (sh > 0 && sh < MAX_SURFACES && g_surfaces[sh].used) {
            if (g_surfaces[sh].has_brush) {
                for (int t = 0; t < 8; t++) {
                    if (g_surfaces[sh].brush.tex[t] > 0) vog_tex_release(g_surfaces[sh].brush.tex[t]);
                }
            }
            surface_release_vbo(&g_surfaces[sh]);
            free(g_surfaces[sh].verts); free(g_surfaces[sh].indices);
            memset(&g_surfaces[sh], 0, sizeof(BBSurface));
        }
    }
    free(e->keys); free(e->bone_list);
    terrain_destroy(e->terrain);
    memset(e, 0, sizeof(BBEntity));
    while (g_max_ent > 0 && !g_entities[g_max_ent].used) g_max_ent--;
}

/* ==========================================================================
 * Mesh Geometry Modifiers
 * ========================================================================== */

void _fpositionmesh(int32_t mesh, float x, float y, float z) {
    if (mesh <= 0 || mesh >= MAX_ENTITIES || !g_entities[mesh].used) return;
    BBEntity *e = &g_entities[mesh];
    for (int s = 0; s < e->surf_count; s++) {
        BBSurface *sf = &g_surfaces[e->surfs[s]];
        for (int i = 0; i < sf->v_count; i++) {
            sf->verts[i].x += x; sf->verts[i].bx += x;
            sf->verts[i].y += y; sf->verts[i].by += y;
            sf->verts[i].z += z; sf->verts[i].bz += z;
        }
        sf->vbo_dirty = true;
    }
    vog_ent_recompute_aabb(mesh);
}

void _fscalemesh(int32_t mesh, float sx, float sy, float sz) {
    if (mesh <= 0 || mesh >= MAX_ENTITIES || !g_entities[mesh].used) return;
    BBEntity *e = &g_entities[mesh];
    for (int s = 0; s < e->surf_count; s++) {
        BBSurface *sf = &g_surfaces[e->surfs[s]];
        for (int i = 0; i < sf->v_count; i++) {
            sf->verts[i].x *= sx; sf->verts[i].bx *= sx;
            sf->verts[i].y *= sy; sf->verts[i].by *= sy;
            sf->verts[i].z *= sz; sf->verts[i].bz *= sz;
        }
        sf->vbo_dirty = true;
    }
    vog_ent_recompute_aabb(mesh);
}

void _frotatemesh(int32_t mesh, float pitch, float yaw, float roll) {
    if (mesh <= 0 || mesh >= MAX_ENTITIES || !g_entities[mesh].used) return;
    float rm[16]; euler_to_mat_lh(pitch, yaw, roll, rm);
    BBEntity *e = &g_entities[mesh];
    for (int s = 0; s < e->surf_count; s++) {
        BBSurface *sf = &g_surfaces[e->surfs[s]];
        for (int i = 0; i < sf->v_count; i++) {
            BBVertex *v = &sf->verts[i];
            float nx, ny, nz;
            vog_mat4_transform_vec(rm, v->x, v->y, v->z, &nx, &ny, &nz);
            v->x = v->bx = nx; v->y = v->by = ny; v->z = v->bz = nz;
        }
        sf->vbo_dirty = true;
    }
    _fupdatenormals(mesh);
    vog_ent_recompute_aabb(mesh);
}

void _fflipmesh(int32_t mesh) {
    if (mesh <= 0 || mesh >= MAX_ENTITIES || !g_entities[mesh].used) return;
    BBEntity *e = &g_entities[mesh];
    for (int s = 0; s < e->surf_count; s++) {
        BBSurface *sf = &g_surfaces[e->surfs[s]];
        for (int t = 0; t + 2 < sf->i_count; t += 3) {
            uint32_t tmp = sf->indices[t + 1];
            sf->indices[t + 1] = sf->indices[t + 2];
            sf->indices[t + 2] = tmp;
        }
        sf->vbo_dirty = true;
    }
    _fupdatenormals(mesh);
}

void _ffitmesh(int32_t mesh, float x, float y, float z, float w, float h, float d, int32_t uniform) {
    if (mesh <= 0 || mesh >= MAX_ENTITIES || !g_entities[mesh].used) return;
    vog_ent_recompute_aabb(mesh);
    BBEntity *e = &g_entities[mesh];
    float bw = e->aabb_max[0] - e->aabb_min[0]; if (bw < 1e-5f) bw = 1.0f;
    float bh = e->aabb_max[1] - e->aabb_min[1]; if (bh < 1e-5f) bh = 1.0f;
    float bd = e->aabb_max[2] - e->aabb_min[2]; if (bd < 1e-5f) bd = 1.0f;
    float sx = w / bw, sy = h / bh, sz = d / bd;
    if (uniform) { float u = fminf(sx, fminf(sy, sz)); sx = sy = sz = u; }
    for (int s = 0; s < e->surf_count; s++) {
        BBSurface *sf = &g_surfaces[e->surfs[s]];
        for (int i = 0; i < sf->v_count; i++) {
            BBVertex *v = &sf->verts[i];
            v->x = v->bx = x + (v->x - e->aabb_min[0]) * sx;
            v->y = v->by = y + (v->y - e->aabb_min[1]) * sy;
            v->z = v->bz = z + (v->z - e->aabb_min[2]) * sz;
        }
        sf->vbo_dirty = true;
    }
    vog_ent_recompute_aabb(mesh);
}

/* ==========================================================================
 * Entity Hierarchy, Transforms, Properties & TForm*
 * ========================================================================== */

void _fentityparent(int32_t ent, int32_t parent, int32_t global) {
    if (ent <= 0 || ent >= MAX_ENTITIES || !g_entities[ent].used) return;
    if (g_entities[ent].parent == parent) return;
    float old_world[16];
    if (global) {
        vog_ent_update_world_mat(ent);
        memcpy(old_world, g_entities[ent].world_mat, sizeof(old_world));
    }
    attach_to_parent(ent, parent);
    vog_ent_mark_dirty(ent);
    if (global) {
        /* Preserve full world position + rotation + scale (Entity::setWorldTform @ 0x100420d0)
         * WITHOUT clearing capt_valid: _frenderworld() interpolates world-space capture cleanly
         * across moving-platform reparenting (matching Blitz3D Object::capture @ 0x10046240)! */
        vog_ent_set_world_mat(ent, old_world);
    } else {
        /* EntityParent(..., 0) calls Object::reset() @ 0x10009fbf and snaps to new parent space! */
        _fresetentity(ent);
        g_entities[ent].capt_valid = false;
    }
}

int32_t _fgetparent(int32_t ent) { return (ent > 0 && ent < MAX_ENTITIES && g_entities[ent].used) ? g_entities[ent].parent : 0; }
int32_t _fcountchildren(int32_t ent) {
    if (ent <= 0 || ent >= MAX_ENTITIES || !g_entities[ent].used) return 0;
    int32_t n = 0;
    for (int32_t c = g_entities[ent].first_child; c > 0; c = g_entities[c].next_sibling) n++;
    return n;
}
int32_t _fgetchild(int32_t ent, int32_t idx) {
    if (ent <= 0 || ent >= MAX_ENTITIES || !g_entities[ent].used || idx < 1) return 0;
    int32_t n = 1;
    for (int32_t c = g_entities[ent].first_child; c > 0; c = g_entities[c].next_sibling, n++) {
        if (n == idx) return c;
    }
    return 0;
}
int32_t _ffindchild(int32_t ent, BBStr *name) {
    const char *tgt = vog_str_cstr(name);
    int32_t found = 0;
    if (ent > 0 && ent < MAX_ENTITIES && g_entities[ent].used && tgt[0]) {
        for (int32_t c = g_entities[ent].first_child; c > 0; c = g_entities[c].next_sibling) {
            if (strcasecmp(g_entities[c].name, tgt) == 0) { found = c; break; }
            int32_t sub = _ffindchild(c, vog_str_from_cstr(tgt));
            if (sub) { found = sub; break; }
        }
    }
    __bbStrRelease(name);
    return found;
}

void _fnameentity(int32_t ent, BBStr *name) {
    if (ent > 0 && ent < MAX_ENTITIES && g_entities[ent].used) {
        snprintf(g_entities[ent].name, sizeof(g_entities[ent].name), "%s", vog_str_cstr(name));
    }
    __bbStrRelease(name);
}
BBStr *_fentityname(int32_t ent) {
    return vog_str_from_cstr((ent > 0 && ent < MAX_ENTITIES && g_entities[ent].used) ? g_entities[ent].name : "");
}

void _fpositionentity(int32_t ent, float x, float y, float z, int32_t global) {
    if (ent <= 0 || ent >= MAX_ENTITIES || !g_entities[ent].used) return;
    BBEntity *e = &g_entities[ent];
    if (global && e->parent > 0 && g_entities[e->parent].used) {
        float pinv[16];
        vog_ent_update_world_mat(e->parent);
        vog_mat4_inv(pinv, g_entities[e->parent].world_mat);
        vog_mat4_transform_pt(pinv, x, y, z, &e->px, &e->py, &e->pz);
    } else {
        e->px = x; e->py = y; e->pz = z;
    }
    vog_ent_mark_dirty(ent);
}

void _ftranslateentity(int32_t ent, float x, float y, float z, int32_t global) {
    if (ent <= 0 || ent >= MAX_ENTITIES || !g_entities[ent].used) return;
    if (global) {
        float wx, wy, wz; vog_entity_world_pos(ent, &wx, &wy, &wz);
        _fpositionentity(ent, wx + x, wy + y, wz + z, 1);
    } else {
        g_entities[ent].px += x; g_entities[ent].py += y; g_entities[ent].pz += z;
        vog_ent_mark_dirty(ent);
    }
}

void _fmoveentity(int32_t ent, float x, float y, float z) {
    if (ent <= 0 || ent >= MAX_ENTITIES || !g_entities[ent].used) return;
    BBEntity *e = &g_entities[ent];
    float rm[16];
    if (e->use_quat) quat_to_mat(e->qw, e->qx, e->qy, e->qz, rm);
    else euler_to_mat_lh(e->rx, e->ry, e->rz, rm);
    float dx, dy, dz;
    vog_mat4_transform_vec(rm, x, y, z, &dx, &dy, &dz);
    e->px += dx; e->py += dy; e->pz += dz;
    vog_ent_mark_dirty(ent);
}

void _frotateentity(int32_t ent, float pitch, float yaw, float roll, int32_t global) {
    if (ent <= 0 || ent >= MAX_ENTITIES || !g_entities[ent].used) return;
    BBEntity *e = &g_entities[ent];
    if (global && e->parent > 0 && g_entities[e->parent].used) {
        vog_ent_update_world_mat(ent);
        float w[16], rot[16], sc[16], tr[16], tmp[16];
        float wsx = sqrtf(e->world_mat[0]*e->world_mat[0] + e->world_mat[1]*e->world_mat[1] + e->world_mat[2]*e->world_mat[2]);
        float wsy = sqrtf(e->world_mat[4]*e->world_mat[4] + e->world_mat[5]*e->world_mat[5] + e->world_mat[6]*e->world_mat[6]);
        float wsz = sqrtf(e->world_mat[8]*e->world_mat[8] + e->world_mat[9]*e->world_mat[9] + e->world_mat[10]*e->world_mat[10]);
        euler_to_mat_lh(pitch, yaw, roll, rot);
        mat4_identity(sc); sc[0] = wsx; sc[5] = wsy; sc[10] = wsz;
        mat4_identity(tr); tr[12] = e->world_mat[12]; tr[13] = e->world_mat[13]; tr[14] = e->world_mat[14];
        vog_mat4_mul(tmp, tr, rot);
        vog_mat4_mul(w, tmp, sc);
        vog_ent_set_world_mat(ent, w);
        return;
    }
    e->use_quat = false;
    e->rx = pitch; e->ry = yaw; e->rz = roll;
    vog_ent_mark_dirty(ent);
}

void _fturnentity(int32_t ent, float pitch, float yaw, float roll, int32_t global) {
    if (ent <= 0 || ent >= MAX_ENTITIES || !g_entities[ent].used) return;
    BBEntity *e = &g_entities[ent];
    /* Exact Blitz3D TurnEntity quaternion composition verified @ 0x1000b2ea:
     *   global == 0: local_q = local_q * eulerToQuat(p, y, r)
     *   global != 0: world_q = eulerToQuat(p, y, r) * world_q */
    float dw, dx, dy, dz;
    euler_to_quat_lh(pitch, yaw, roll, &dw, &dx, &dy, &dz);
    if (global) {
        vog_ent_update_world_mat(ent);
        const float *wm = e->world_mat;
        float wsx = sqrtf(wm[0]*wm[0] + wm[1]*wm[1] + wm[2]*wm[2]); if (wsx < 1e-6f) wsx = 1.0f;
        float wsy = sqrtf(wm[4]*wm[4] + wm[5]*wm[5] + wm[6]*wm[6]); if (wsy < 1e-6f) wsy = 1.0f;
        float wsz = sqrtf(wm[8]*wm[8] + wm[9]*wm[9] + wm[10]*wm[10]); if (wsz < 1e-6f) wsz = 1.0f;
        float cw, cx, cy, cz, nw, nx, ny, nz;
        mat3_to_quat(wm, &cw, &cx, &cy, &cz);
        quat_mul_lh(dw, dx, dy, dz, cw, cx, cy, cz, &nw, &nx, &ny, &nz);
        float rot[16], sc[16], tr[16], tmp[16], new_w[16];
        quat_to_mat(nw, nx, ny, nz, rot);
        mat4_identity(sc); sc[0] = wsx; sc[5] = wsy; sc[10] = wsz;
        mat4_identity(tr); tr[12] = wm[12]; tr[13] = wm[13]; tr[14] = wm[14];
        vog_mat4_mul(tmp, tr, rot);
        vog_mat4_mul(new_w, tmp, sc);
        vog_ent_set_world_mat(ent, new_w);
        return;
    }
    float cw, cx, cy, cz, nw, nx, ny, nz;
    if (e->use_quat) {
        cw = e->qw; cx = e->qx; cy = e->qy; cz = e->qz;
    } else {
        euler_to_quat_lh(e->rx, e->ry, e->rz, &cw, &cx, &cy, &cz);
    }
    quat_mul_lh(cw, cx, cy, cz, dw, dx, dy, dz, &nw, &nx, &ny, &nz);
    float n = sqrtf(nw*nw + nx*nx + ny*ny + nz*nz);
    if (n > 1e-6f) { nw /= n; nx /= n; ny /= n; nz /= n; } else { nw = 1.0f; nx = ny = nz = 0.0f; }
    e->qw = nw; e->qx = nx; e->qy = ny; e->qz = nz;
    e->use_quat = true;
    vog_ent_mark_dirty(ent);
}

void _fscaleentity(int32_t ent, float sx, float sy, float sz, int32_t global) {
    if (ent <= 0 || ent >= MAX_ENTITIES || !g_entities[ent].used) return;
    BBEntity *e = &g_entities[ent];
    if (global && e->parent > 0 && g_entities[e->parent].used) {
        vog_ent_update_world_mat(e->parent);
        const float *pm = g_entities[e->parent].world_mat;
        float psx = sqrtf(pm[0]*pm[0] + pm[1]*pm[1] + pm[2]*pm[2]); if (psx < 1e-6f) psx = 1.0f;
        float psy = sqrtf(pm[4]*pm[4] + pm[5]*pm[5] + pm[6]*pm[6]); if (psy < 1e-6f) psy = 1.0f;
        float psz = sqrtf(pm[8]*pm[8] + pm[9]*pm[9] + pm[10]*pm[10]); if (psz < 1e-6f) psz = 1.0f;
        e->sx = sx / psx; e->sy = sy / psy; e->sz = sz / psz;
        vog_ent_mark_dirty(ent);
        return;
    }
    e->sx = sx; e->sy = sy; e->sz = sz;
    vog_ent_mark_dirty(ent);
}

void _faligntovector(int32_t ent, float vx, float vy, float vz, int32_t axis, float rate) {
    if (ent <= 0 || ent >= MAX_ENTITIES || !g_entities[ent].used) return;
    float vl = sqrtf(vx*vx + vy*vy + vz*vz);
    if (vl < 1e-6f) return;
    float tx = vx / vl, ty = vy / vl, tz = vz / vl;
    if (rate <= 0.0f) return;
    if (rate > 1.0f) rate = 1.0f;

    vog_ent_update_world_mat(ent);
    BBEntity *e = &g_entities[ent];
    const float *wm = e->world_mat;
    float wsx = sqrtf(wm[0]*wm[0] + wm[1]*wm[1] + wm[2]*wm[2]); if (wsx < 1e-6f) wsx = 1.0f;
    float wsy = sqrtf(wm[4]*wm[4] + wm[5]*wm[5] + wm[6]*wm[6]); if (wsy < 1e-6f) wsy = 1.0f;
    float wsz = sqrtf(wm[8]*wm[8] + wm[9]*wm[9] + wm[10]*wm[10]); if (wsz < 1e-6f) wsz = 1.0f;

    /* Extract current world direction of the requested local axis (1=X, 2=Y, 3=Z) */
    float cx, cy, cz;
    if (axis == 1)      { cx = wm[0]/wsx; cy = wm[1]/wsx; cz = wm[2]/wsx; }
    else if (axis == 2) { cx = wm[4]/wsy; cy = wm[5]/wsy; cz = wm[6]/wsy; }
    else                { cx = wm[8]/wsz; cy = wm[9]/wsz; cz = wm[10]/wsz; }

    float dot = cx*tx + cy*ty + cz*tz;
    if (dot > 1.0f) dot = 1.0f;
    if (dot < -1.0f) dot = -1.0f;
    float angle = acosf(dot) * rate;
    if (angle < 1e-5f) return;

    /* Shortest-arc rotation axis = cross(cur, target) */
    float ax = cy*tz - cz*ty;
    float ay = cz*tx - cx*tz;
    float az = cx*ty - cy*tx;
    float al = sqrtf(ax*ax + ay*ay + az*az);
    if (al < 1e-5f) {
        /* 180-degree opposite vector: pick stable Y-up fallback axis */
        ax = 0.0f; ay = 1.0f; az = 0.0f;
        if (fabsf(cy) > 0.9f) { ax = 1.0f; ay = 0.0f; az = 0.0f; }
    } else {
        ax /= al; ay /= al; az /= al;
    }

    float half = angle * 0.5f;
    float sh = sinf(half), ch = cosf(half);
    /* Rodrigues / LH quaternion rotation delta around cross(cur, target) */
    float drot[16], cur_rot[16], rot[16], sc[16], tr[16], tmp[16], new_w[16];
    quat_to_mat(ch, -ax * sh, -ay * sh, -az * sh, drot);
    mat4_identity(cur_rot);
    cur_rot[0] = wm[0]/wsx; cur_rot[1] = wm[1]/wsx; cur_rot[2]  = wm[2]/wsx;
    cur_rot[4] = wm[4]/wsy; cur_rot[5] = wm[5]/wsy; cur_rot[6]  = wm[6]/wsy;
    cur_rot[8] = wm[8]/wsz; cur_rot[9] = wm[9]/wsz; cur_rot[10] = wm[10]/wsz;
    vog_mat4_mul(rot, drot, cur_rot);
    mat4_identity(sc); sc[0] = wsx; sc[5] = wsy; sc[10] = wsz;
    mat4_identity(tr); tr[12] = wm[12]; tr[13] = wm[13]; tr[14] = wm[14];
    vog_mat4_mul(tmp, tr, rot);
    vog_mat4_mul(new_w, tmp, sc);
    vog_ent_set_world_mat(ent, new_w);
}

float _fentityx(int32_t ent, int32_t global) {
    if (ent <= 0 || ent >= MAX_ENTITIES || !g_entities[ent].used) return 0.0f;
    if (global) { vog_ent_update_world_mat(ent); return g_entities[ent].world_mat[12]; }
    return g_entities[ent].px;
}
float _fentityy(int32_t ent, int32_t global) {
    if (ent <= 0 || ent >= MAX_ENTITIES || !g_entities[ent].used) return 0.0f;
    if (global) { vog_ent_update_world_mat(ent); return g_entities[ent].world_mat[13]; }
    return g_entities[ent].py;
}
float _fentityz(int32_t ent, int32_t global) {
    if (ent <= 0 || ent >= MAX_ENTITIES || !g_entities[ent].used) return 0.0f;
    if (global) { vog_ent_update_world_mat(ent); return g_entities[ent].world_mat[14]; }
    return g_entities[ent].pz;
}
float _fentitypitch(int32_t ent, int32_t global) {
    if (ent <= 0 || ent >= MAX_ENTITIES || !g_entities[ent].used) return 0.0f;
    if (!global) {
        if (!g_entities[ent].use_quat) return g_entities[ent].rx;
        float lm[16], p, y, r;
        build_local_mat(&g_entities[ent], lm);
        mat_to_euler_lh(lm, &p, &y, &r);
        return p;
    }
    vog_ent_update_world_mat(ent);
    float p, y, r; mat_to_euler_lh(g_entities[ent].world_mat, &p, &y, &r); return p;
}
float _fentityyaw(int32_t ent, int32_t global) {
    if (ent <= 0 || ent >= MAX_ENTITIES || !g_entities[ent].used) return 0.0f;
    if (!global) {
        if (!g_entities[ent].use_quat) return g_entities[ent].ry;
        float lm[16], p, y, r;
        build_local_mat(&g_entities[ent], lm);
        mat_to_euler_lh(lm, &p, &y, &r);
        return y;
    }
    vog_ent_update_world_mat(ent);
    float p, y, r; mat_to_euler_lh(g_entities[ent].world_mat, &p, &y, &r); return y;
}
float _fentityroll(int32_t ent, int32_t global) {
    if (ent <= 0 || ent >= MAX_ENTITIES || !g_entities[ent].used) return 0.0f;
    if (!global) {
        if (!g_entities[ent].use_quat) return g_entities[ent].rz;
        float lm[16], p, y, r;
        build_local_mat(&g_entities[ent], lm);
        mat_to_euler_lh(lm, &p, &y, &r);
        return r;
    }
    vog_ent_update_world_mat(ent);
    float p, y, r; mat_to_euler_lh(g_entities[ent].world_mat, &p, &y, &r); return r;
}

float _fentitydistance(int32_t e1, int32_t e2) {
    float x1, y1, z1, x2, y2, z2;
    vog_entity_world_pos(e1, &x1, &y1, &z1);
    vog_entity_world_pos(e2, &x2, &y2, &z2);
    float dx = x1 - x2, dy = y1 - y2, dz = z1 - z2;
    return sqrtf(dx*dx + dy*dy + dz*dz);
}

/* World::checkLOS (0x1003a910): tests ray e1->e2 strictly against visible obscurer
 * entities (pick_mode > 0 && pick_obscurer), skipping e1 & e2, WITHOUT modifying Picked*! */
int32_t _fentityvisible(int32_t e1, int32_t e2) {
    if (e1 <= 0 || e1 >= MAX_ENTITIES || !g_entities[e1].used) return 0;
    if (e2 <= 0 || e2 >= MAX_ENTITIES || !g_entities[e2].used) return 0;
    float x1, y1, z1, x2, y2, z2;
    vog_entity_world_pos(e1, &x1, &y1, &z1);
    vog_entity_world_pos(e2, &x2, &y2, &z2);
    float dx = x2 - x1, dy = y2 - y1, dz = z2 - z1;
    for (int32_t i = 1; i <= g_max_ent; i++) {
        if (i == e1 || i == e2) continue;
        BBEntity *e = &g_entities[i];
        if (!e->used || e->pick_mode <= 0 || !e->pick_obscurer) continue;
        if (!vog_ent_effectively_visible(i)) continue;
        float ht, nx, ny, nz;
        if (vog_ray_test_entity(i, x1, y1, z1, dx, dy, dz, 0.0f, 1.0f, &ht, &nx, &ny, &nz)) {
            return 0;
        }
    }
    return 1;
}

void _fshowentity(int32_t ent) {
    if (ent <= 0 || ent >= MAX_ENTITIES || !g_entities[ent].used) return;
    bool was_hidden = !g_entities[ent].visible;
    g_entities[ent].visible = true;
    /* ShowEntity (0x10009f3b -> 0x10007005) resets entity when entering the world! */
    if (was_hidden) reset_entity_recursive(ent);
}
void _fhideentity(int32_t ent) {
    if (ent > 0 && ent < MAX_ENTITIES && g_entities[ent].used) {
        g_entities[ent].visible = false;
        /* HideEntity removes entity from World active set -> suppresses tween on next ShowEntity */
        clear_capture_recursive(ent);
    }
}
void _fentityalpha(int32_t ent, float a) { if (ent > 0 && ent < MAX_ENTITIES && g_entities[ent].used) g_entities[ent].alpha = a; }
void _fentitycolor(int32_t ent, float r, float g, float b) { if (ent > 0 && ent < MAX_ENTITIES && g_entities[ent].used) { g_entities[ent].r = r; g_entities[ent].g = g; g_entities[ent].b = b; } }
void _fentityshininess(int32_t ent, float s) { if (ent > 0 && ent < MAX_ENTITIES && g_entities[ent].used) g_entities[ent].shininess = s; }
void _fentityblend(int32_t ent, int32_t b) { if (ent > 0 && ent < MAX_ENTITIES && g_entities[ent].used) g_entities[ent].blend = b; }
void _fentityfx(int32_t ent, int32_t fx) { if (ent > 0 && ent < MAX_ENTITIES && g_entities[ent].used) g_entities[ent].fx = fx; }
void _fentityorder(int32_t ent, int32_t order) { if (ent > 0 && ent < MAX_ENTITIES && g_entities[ent].used) g_entities[ent].order = order; }
void _fentityautofade(int32_t ent, float n, float f) { if (ent > 0 && ent < MAX_ENTITIES && g_entities[ent].used) { g_entities[ent].auto_fade = true; g_entities[ent].fade_near = n; g_entities[ent].fade_far = f; } }
void _fentitytexture(int32_t ent, int32_t tex, int32_t frame, int32_t idx) {
    if (ent > 0 && ent < MAX_ENTITIES && g_entities[ent].used && idx >= 0 && idx < 8) {
        int32_t old = g_entities[ent].tex[idx];
        if (tex > 0) vog_tex_retain(tex);
        if (old > 0) vog_tex_release(old);
        g_entities[ent].tex[idx] = tex;
        g_entities[ent].tex_frame[idx] = frame;
    }
}

/* Sprite helpers */
void _fscalesprite(int32_t s, float x, float y) { if (s > 0 && s < MAX_ENTITIES && g_entities[s].used) { g_entities[s].spr_sx = x; g_entities[s].spr_sy = y; } }
void _fhandlesprite(int32_t s, float x, float y) { if (s > 0 && s < MAX_ENTITIES && g_entities[s].used) { g_entities[s].spr_hx = x; g_entities[s].spr_hy = y; } }
void _frotatesprite(int32_t s, float a) { if (s > 0 && s < MAX_ENTITIES && g_entities[s].used) g_entities[s].spr_angle = a; }
void _fspriteviewmode(int32_t s, int32_t m) { if (s > 0 && s < MAX_ENTITIES && g_entities[s].used) g_entities[s].spr_view_mode = m; }

/* Camera & Light helpers */
void _fambientlight(float r, float g, float b) { g_ambient_r = r; g_ambient_g = g; g_ambient_b = b; }
void _flightcolor(int32_t l, float r, float g, float b) { _fentitycolor(l, r, g, b); }
void _flightrange(int32_t l, float range) { if (l > 0 && l < MAX_ENTITIES && g_entities[l].used) g_entities[l].light_range = range; }
void _flightconeangles(int32_t l, float inner, float outer) { if (l > 0 && l < MAX_ENTITIES && g_entities[l].used) { g_entities[l].light_inner = inner; g_entities[l].light_outer = outer; } }
void _fcameraclscolor(int32_t c, float r, float g, float b) { if (c > 0 && c < MAX_ENTITIES && g_entities[c].used) { g_entities[c].cam_cls_r = r; g_entities[c].cam_cls_g = g; g_entities[c].cam_cls_b = b; } }
void _fcamerarange(int32_t c, float n, float f) { if (c > 0 && c < MAX_ENTITIES && g_entities[c].used) { g_entities[c].cam_near = n > 0.01f ? n : 0.01f; g_entities[c].cam_far = f > n ? f : n + 100.0f; } }
void _fcamerafogmode(int32_t c, int32_t mode) { if (c > 0 && c < MAX_ENTITIES && g_entities[c].used) g_entities[c].cam_fog_mode = mode; }
void _fcamerafogcolor(int32_t c, float r, float g, float b) { if (c > 0 && c < MAX_ENTITIES && g_entities[c].used) { g_entities[c].cam_fog_r = r; g_entities[c].cam_fog_g = g; g_entities[c].cam_fog_b = b; } }
void _fcamerafogrange(int32_t c, float n, float f) { if (c > 0 && c < MAX_ENTITIES && g_entities[c].used) { g_entities[c].cam_fog_near = n; g_entities[c].cam_fog_far = f; } }

/* TForm* */
void _ftformpoint(float x, float y, float z, int32_t src, int32_t dst) {
    float wx = x, wy = y, wz = z;
    if (src > 0 && src < MAX_ENTITIES && g_entities[src].used) {
        vog_ent_update_world_mat(src);
        vog_mat4_transform_pt(g_entities[src].world_mat, x, y, z, &wx, &wy, &wz);
    }
    if (dst > 0 && dst < MAX_ENTITIES && g_entities[dst].used) {
        float inv[16]; vog_ent_update_world_mat(dst); vog_mat4_inv(inv, g_entities[dst].world_mat);
        vog_mat4_transform_pt(inv, wx, wy, wz, &g_tformed_x, &g_tformed_y, &g_tformed_z);
    } else {
        g_tformed_x = wx; g_tformed_y = wy; g_tformed_z = wz;
    }
}

void _ftformvector(float x, float y, float z, int32_t src, int32_t dst) {
    float wx = x, wy = y, wz = z;
    if (src > 0 && src < MAX_ENTITIES && g_entities[src].used) {
        vog_ent_update_world_mat(src);
        vog_mat4_transform_vec(g_entities[src].world_mat, x, y, z, &wx, &wy, &wz);
    }
    if (dst > 0 && dst < MAX_ENTITIES && g_entities[dst].used) {
        float inv[16]; vog_ent_update_world_mat(dst); vog_mat4_inv(inv, g_entities[dst].world_mat);
        vog_mat4_transform_vec(inv, wx, wy, wz, &g_tformed_x, &g_tformed_y, &g_tformed_z);
    } else {
        g_tformed_x = wx; g_tformed_y = wy; g_tformed_z = wz;
    }
}

void _ftformnormal(float x, float y, float z, int32_t src, int32_t dst) {
    _ftformvector(x, y, z, src, dst);
    float l = sqrtf(g_tformed_x*g_tformed_x + g_tformed_y*g_tformed_y + g_tformed_z*g_tformed_z);
    if (l > 1e-6f) { g_tformed_x /= l; g_tformed_y /= l; g_tformed_z /= l; }
}

float _ftformedx(void) { return g_tformed_x; }
float _ftformedy(void) { return g_tformed_y; }
float _ftformedz(void) { return g_tformed_z; }

/* ==========================================================================
 * Skeletal Animation & UpdateWorld
 * ========================================================================== */

int32_t _fextractanimseq(int32_t ent, int32_t first_frame, int32_t last_frame, int32_t anim_seq) {
    (void)anim_seq;
    if (ent <= 0 || ent >= MAX_ENTITIES || !g_entities[ent].used) return 0;
    BBEntity *e = &g_entities[ent];
    if (e->seq_count >= MAX_ANIM_SEQS - 1) return 0;
    int id = ++e->seq_count;
    e->seqs[id].first_frame = (float)first_frame;
    e->seqs[id].last_frame = (float)last_frame;
    return id;
}

static void apply_keys_recursive(int32_t h, float frame);
static void capture_trans_pose_recursive(int32_t h);
static void apply_trans_blend_recursive(int32_t h, float frame, float blend_t);
static void update_entity_skinning(int32_t root_h);

void _fanimate(int32_t ent, int32_t mode, float speed, int32_t seq, float transition) {
    if (ent <= 0 || ent >= MAX_ENTITIES || !g_entities[ent].used) return;
    BBEntity *e = &g_entities[ent];
    /* Exact Animator::animate verified @ 0x10049d80:
     *   - mode == 0 && speed == 0 -> stops immediately (anim_mode = 0)
     *   - anim_time is ALWAYS sequence-local in [0 .. (last - first)]
     *   - transition > 0 -> captures current poses, sets mode |= 0x8000, blends over transition! */
    if (mode == 0 && speed == 0.0f) {
        e->anim_mode = 0;
        return;
    }
    if (seq < 0 || seq > e->seq_count) return;
    e->anim_mode = mode;
    e->anim_speed = speed;
    e->anim_seq = seq;
    if (seq > 0) {
        e->anim_first = e->seqs[seq].first_frame;
        e->anim_last = e->seqs[seq].last_frame;
    } else {
        e->anim_first = 0.0f;
        e->anim_last = e->anim_len;
    }
    float seq_len = e->anim_last - e->anim_first;
    if (seq_len < 0.0f) seq_len = 0.0f;
    e->anim_time = (speed >= 0.0f) ? 0.0f : seq_len;
    if (transition <= 0.0f) {
        apply_keys_recursive(ent, e->anim_first + e->anim_time);
        update_entity_skinning(ent);
        if (speed == 0.0f) e->anim_mode = 0;
        return;
    }
    e->anim_mode = mode | 0x8000;
    e->trans_time = 0.0f;
    e->trans_speed = 1.0f / transition;
    capture_trans_pose_recursive(ent);
}

int32_t _fanimseq(int32_t ent)   { return (ent > 0 && ent < MAX_ENTITIES && g_entities[ent].used) ? g_entities[ent].anim_seq : 0; }
float _fanimtime(int32_t ent)    { return (ent > 0 && ent < MAX_ENTITIES && g_entities[ent].used) ? g_entities[ent].anim_time : 0.0f; }
int32_t _fanimating(int32_t ent) { return (ent > 0 && ent < MAX_ENTITIES && g_entities[ent].used && g_entities[ent].anim_mode != 0) ? 1 : 0; }

static void eval_node_keys(const BBEntity *e, float frame,
                           bool *hp, float *px, float *py, float *pz,
                           bool *hs, float *sx, float *sy, float *sz,
                           bool *hr, float *qw, float *qx, float *qy, float *qz) {
    *hp = *hs = *hr = false;
    if (e->key_count <= 0) return;
    const BBKey *kp0 = NULL, *kp1 = NULL, *kr0 = NULL, *kr1 = NULL, *ks0 = NULL, *ks1 = NULL;
    for (int i = 0; i < e->key_count; i++) {
        const BBKey *k = &e->keys[i];
        if (k->flags & 1) { if (k->frame <= frame) kp0 = k; else if (!kp1) kp1 = k; }
        if (k->flags & 2) { if (k->frame <= frame) ks0 = k; else if (!ks1) ks1 = k; }
        if (k->flags & 4) { if (k->frame <= frame) kr0 = k; else if (!kr1) kr1 = k; }
    }
    if (kp0 && kp1 && kp1->frame > kp0->frame) {
        float t = (frame - kp0->frame) / (kp1->frame - kp0->frame);
        *px = kp0->px + (kp1->px - kp0->px) * t;
        *py = kp0->py + (kp1->py - kp0->py) * t;
        *pz = kp0->pz + (kp1->pz - kp0->pz) * t;
        *hp = true;
    } else if (kp0) {
        *px = kp0->px; *py = kp0->py; *pz = kp0->pz;
        *hp = true;
    }
    if (ks0 && ks1 && ks1->frame > ks0->frame) {
        float t = (frame - ks0->frame) / (ks1->frame - ks0->frame);
        *sx = ks0->sx + (ks1->sx - ks0->sx) * t;
        *sy = ks0->sy + (ks1->sy - ks0->sy) * t;
        *sz = ks0->sz + (ks1->sz - ks0->sz) * t;
        *hs = true;
    } else if (ks0) {
        *sx = ks0->sx; *sy = ks0->sy; *sz = ks0->sz;
        *hs = true;
    }
    if (kr0 && kr1 && kr1->frame > kr0->frame) {
        float t = (frame - kr0->frame) / (kr1->frame - kr0->frame);
        float dot = kr0->qw*kr1->qw + kr0->qx*kr1->qx + kr0->qy*kr1->qy + kr0->qz*kr1->qz;
        float sgn = (dot < 0.0f) ? -1.0f : 1.0f;
        *qw = kr0->qw + (sgn * kr1->qw - kr0->qw) * t;
        *qx = kr0->qx + (sgn * kr1->qx - kr0->qx) * t;
        *qy = kr0->qy + (sgn * kr1->qy - kr0->qy) * t;
        *qz = kr0->qz + (sgn * kr1->qz - kr0->qz) * t;
        float n = sqrtf((*qw)*(*qw) + (*qx)*(*qx) + (*qy)*(*qy) + (*qz)*(*qz));
        if (n > 1e-6f) { *qw /= n; *qx /= n; *qy /= n; *qz /= n; }
        *hr = true;
    } else if (kr0) {
        *qw = kr0->qw; *qx = kr0->qx; *qy = kr0->qy; *qz = kr0->qz;
        *hr = true;
    }
}

static void capture_trans_pose_recursive(int32_t h) {
    BBEntity *e = &g_entities[h];
    if (e->key_count > 0) {
        e->trans_px = e->px; e->trans_py = e->py; e->trans_pz = e->pz;
        e->trans_sx = e->sx; e->trans_sy = e->sy; e->trans_sz = e->sz;
        if (e->use_quat) {
            e->trans_qw = e->qw; e->trans_qx = e->qx; e->trans_qy = e->qy; e->trans_qz = e->qz;
        } else {
            euler_to_quat_lh(e->rx, e->ry, e->rz, &e->trans_qw, &e->trans_qx, &e->trans_qy, &e->trans_qz);
        }
        e->has_trans_pose = true;
    }
    for (int32_t c = e->first_child; c > 0; c = g_entities[c].next_sibling) {
        capture_trans_pose_recursive(c);
    }
}

static void apply_trans_blend_recursive(int32_t h, float frame, float blend_t) {
    BBEntity *e = &g_entities[h];
    if (e->key_count > 0) {
        bool hp, hs, hr;
        float tx, ty, tz, sx, sy, sz, qw, qx, qy, qz;
        eval_node_keys(e, frame, &hp, &tx, &ty, &tz, &hs, &sx, &sy, &sz, &hr, &qw, &qx, &qy, &qz);
        if (e->has_trans_pose) {
            if (hp) {
                e->px = e->trans_px + (tx - e->trans_px) * blend_t;
                e->py = e->trans_py + (ty - e->trans_py) * blend_t;
                e->pz = e->trans_pz + (tz - e->trans_pz) * blend_t;
            }
            if (hs) {
                e->sx = e->trans_sx + (sx - e->trans_sx) * blend_t;
                e->sy = e->trans_sy + (sy - e->trans_sy) * blend_t;
                e->sz = e->trans_sz + (sz - e->trans_sz) * blend_t;
            }
            if (hr) {
                float dot = e->trans_qw*qw + e->trans_qx*qx + e->trans_qy*qy + e->trans_qz*qz;
                float sgn = (dot < 0.0f) ? -1.0f : 1.0f;
                float bw = e->trans_qw + (sgn * qw - e->trans_qw) * blend_t;
                float bx = e->trans_qx + (sgn * qx - e->trans_qx) * blend_t;
                float by = e->trans_qy + (sgn * qy - e->trans_qy) * blend_t;
                float bz = e->trans_qz + (sgn * qz - e->trans_qz) * blend_t;
                float n = sqrtf(bw*bw + bx*bx + by*by + bz*bz);
                if (n > 1e-6f) { bw /= n; bx /= n; by /= n; bz /= n; }
                e->use_quat = true;
                e->qw = bw; e->qx = bx; e->qy = by; e->qz = bz;
            }
        } else {
            if (hp) { e->px = tx; e->py = ty; e->pz = tz; }
            if (hs) { e->sx = sx; e->sy = sy; e->sz = sz; }
            if (hr) { e->use_quat = true; e->qw = qw; e->qx = qx; e->qy = qy; e->qz = qz; }
        }
        vog_ent_mark_dirty(h);
    }
    for (int32_t c = e->first_child; c > 0; c = g_entities[c].next_sibling) {
        apply_trans_blend_recursive(c, frame, blend_t);
    }
}

static void apply_keys_recursive(int32_t h, float frame) {
    BBEntity *e = &g_entities[h];
    if (e->key_count > 0) {
        bool hp, hs, hr;
        float tx, ty, tz, sx, sy, sz, qw, qx, qy, qz;
        eval_node_keys(e, frame, &hp, &tx, &ty, &tz, &hs, &sx, &sy, &sz, &hr, &qw, &qx, &qy, &qz);
        if (hp) { e->px = tx; e->py = ty; e->pz = tz; }
        if (hs) { e->sx = sx; e->sy = sy; e->sz = sz; }
        if (hr) { e->use_quat = true; e->qw = qw; e->qx = qx; e->qy = qy; e->qz = qz; }
        vog_ent_mark_dirty(h);
    }
    for (int32_t c = e->first_child; c > 0; c = g_entities[c].next_sibling) {
        apply_keys_recursive(c, frame);
    }
}

static void skin_mesh_recursive(int32_t h, const int32_t *bone_list, int bone_count) {
    BBEntity *e = &g_entities[h];
    bool has_skinned = false;
    for (int s = 0; s < e->surf_count; s++) {
        if (g_surfaces[e->surfs[s]].skinned) { has_skinned = true; break; }
    }
    if (has_skinned && bone_count > 0 && bone_list) {
        float mesh_inv[16];
        vog_ent_update_world_mat(h);
        vog_mat4_inv(mesh_inv, e->world_mat);
        float bmats_stack[128 * 16];
        float *bmats = (bone_count <= 128) ? bmats_stack : (float *)malloc((size_t)bone_count * 16 * sizeof(float));
        for (int bi = 0; bi < bone_count; bi++) {
            int32_t bh = bone_list[bi];
            vog_ent_update_world_mat(bh);
            float rel[16];
            vog_mat4_mul(rel, mesh_inv, g_entities[bh].world_mat);
            vog_mat4_mul(&bmats[bi * 16], rel, g_entities[bh].inv_bind);
        }
        for (int s = 0; s < e->surf_count; s++) {
            BBSurface *sf = &g_surfaces[e->surfs[s]];
            if (!sf->skinned) continue;
            for (int i = 0; i < sf->v_count; i++) {
                BBVertex *v = &sf->verts[i];
                if (v->bone_cnt == 0) continue;
                float ox = 0, oy = 0, oz = 0, onx = 0, ony = 0, onz = 0;
                for (int k = 0; k < v->bone_cnt; k++) {
                    int bi = v->bone_idx[k];
                    if (bi < 0 || bi >= bone_count) continue;
                    const float *bm = &bmats[bi * 16];
                    float tx, ty, tz, tnx, tny, tnz;
                    vog_mat4_transform_pt(bm, v->bx, v->by, v->bz, &tx, &ty, &tz);
                    vog_mat4_transform_vec(bm, v->bnx, v->bny, v->bnz, &tnx, &tny, &tnz);
                    float w = v->bone_w[k];
                    ox += tx * w; oy += ty * w; oz += tz * w;
                    onx += tnx * w; ony += tny * w; onz += tnz * w;
                }
                v->x = ox; v->y = oy; v->z = oz;
                v->nx = onx; v->ny = ony; v->nz = onz;
            }
        }
        if (bmats != bmats_stack) free(bmats);
    }
    for (int32_t c = e->first_child; c > 0; c = g_entities[c].next_sibling) {
        skin_mesh_recursive(c, bone_list, bone_count);
    }
}

static void update_entity_skinning(int32_t root_h) {
    BBEntity *e = &g_entities[root_h];
    if (e->bone_count > 0 && e->bone_list) {
        skin_mesh_recursive(root_h, e->bone_list, e->bone_count);
    }
}

void _fcaptureworld(void) {
    /* Exact World::capture() verified @ 0x1003bc00 -> Object::capture @ 0x10046240:
     * Snapshots local + world render-tween state for all visible entities (including bones!)
     * WITHOUT clobbering collision prev_wx/y/z! */
    for (int32_t i = 1; i <= g_max_ent; i++) {
        BBEntity *e = &g_entities[i];
        if (!e->used) continue;
        if (!vog_ent_effectively_visible(i)) {
            e->capt_valid = false;
            continue;
        }
        e->capt_parent = e->parent;
        e->capt_px = e->px; e->capt_py = e->py; e->capt_pz = e->pz;
        e->capt_sx = e->sx; e->capt_sy = e->sy; e->capt_sz = e->sz;
        if (e->use_quat) {
            e->capt_qw = e->qw; e->capt_qx = e->qx; e->capt_qy = e->qy; e->capt_qz = e->qz;
        } else {
            euler_to_quat_lh(e->rx, e->ry, e->rz, &e->capt_qw, &e->capt_qx, &e->capt_qy, &e->capt_qz);
        }
        if (!e->is_bone) {
            vog_ent_update_world_mat(i);
            const float *wm = e->world_mat;
            e->capt_wx = wm[12]; e->capt_wy = wm[13]; e->capt_wz = wm[14];
            e->capt_wsx = sqrtf(wm[0]*wm[0] + wm[1]*wm[1] + wm[2]*wm[2]);
            e->capt_wsy = sqrtf(wm[4]*wm[4] + wm[5]*wm[5] + wm[6]*wm[6]);
            e->capt_wsz = sqrtf(wm[8]*wm[8] + wm[9]*wm[9] + wm[10]*wm[10]);
            mat3_to_quat(wm, &e->capt_wqw, &e->capt_wqx, &e->capt_wqy, &e->capt_wqz);
        }
        e->capt_spr_angle = e->spr_angle;
        e->capt_spr_sx = e->spr_sx;
        e->capt_spr_sy = e->spr_sy;
        e->capt_valid = true;
    }
}

void _fupdateworld(float elapsed_time) {
    /* Advance animations (matching Animator::update @ 0x10049e60 — sequence-local anim_time in [0..span]
     * plus smooth transition pose blending while anim_mode & 0x8000!).
     * When elapsed_time == 0 (e.g. collision-only UpdateWorld(0) inside _fupdategame),
     * skip redundant keyframe interpolation & CPU skeletal skinning! */
    if (elapsed_time != 0.0f) {
        for (int32_t i = 1; i <= g_max_ent; i++) {
            BBEntity *e = &g_entities[i];
            if (!e->used || !vog_ent_effectively_visible(i) || e->anim_mode == 0) continue;
            if (e->anim_mode & 0x8000) {
                e->trans_time += elapsed_time * e->trans_speed;
                if (e->trans_time < 1.0f) {
                    apply_trans_blend_recursive(i, e->anim_first + e->anim_time, e->trans_time);
                    update_entity_skinning(i);
                    continue;
                }
                e->anim_mode &= 0x7FFF;
                if (e->anim_mode == 0 || e->anim_speed == 0.0f) {
                    apply_keys_recursive(i, e->anim_first + e->anim_time);
                    update_entity_skinning(i);
                    e->anim_mode = 0;
                    continue;
                }
            }
            float span = e->anim_last - e->anim_first;
            if (span <= 0.0f) {
                e->anim_time = 0.0f;
                apply_keys_recursive(i, e->anim_first);
                update_entity_skinning(i);
                if (e->anim_mode == 3) e->anim_mode = 0;
                continue;
            }
            e->anim_time += e->anim_speed * elapsed_time;
            if (e->anim_time >= span) {
                if (e->anim_mode == 1) { /* loop */
                    while (e->anim_time >= span) e->anim_time -= span;
                } else if (e->anim_mode == 2) { /* pingpong */
                    e->anim_time = span - (e->anim_time - span);
                    if (e->anim_time < 0.0f) e->anim_time = 0.0f;
                    e->anim_speed = -e->anim_speed;
                } else if (e->anim_mode == 3) { /* oneshot */
                    e->anim_time = span;
                    e->anim_mode = 0;
                }
            } else if (e->anim_time < 0.0f) {
                if (e->anim_mode == 1) { /* loop */
                    while (e->anim_time < 0.0f) e->anim_time += span;
                } else if (e->anim_mode == 2) { /* pingpong */
                    e->anim_time = -e->anim_time;
                    if (e->anim_time > span) e->anim_time = span;
                    e->anim_speed = -e->anim_speed;
                } else if (e->anim_mode == 3) { /* oneshot */
                    e->anim_time = 0.0f;
                    e->anim_mode = 0;
                }
            }
            apply_keys_recursive(i, e->anim_first + e->anim_time);
            update_entity_skinning(i);
        }
    }
    /* Language toggle (L) & Free-Flying Camera (F11 under --cheats) */
    vog_lang_tick();
    vog_freecam_tick(false);
    /* Instant click-to-teleport (--tp) runs before collision sweep so teleported avatars don't clip walls */
    vog_tp_tick();
    /* Step collisions */
    vog_collision_step();
    /* Testing cheats (--cheats), Crazy Taxi objective arrow (F8), Save/Load State (F1/F2/F10), and Debug (--debug) */
    vog_cheats_tick();
    vog_arrow_tick();
    vog_savestate_tick();
    vog_debug_tick();
}

/* ==========================================================================
 * OpenGL 2.1 Compatibility Fixed-Function 3D Renderer (RenderWorld)
 * ========================================================================== */

/* Fragment-only GLSL 1.20 program for exact per-pixel linear fog (matching
 * Direct3D 7 table/pixel fog instead of OpenGL fixed-function per-vertex
 * |z_eye| fog, which makes large triangles spanning z_eye=0 snap dark/bright).
 * Falls back transparently to fixed-function fog when GLSL 1.20 is absent. */
typedef struct FogShaderState {
    bool init_done;
    GLuint prog;
    GLint u_tex0_on;
    GLint u_tex1_mode;
    GLint u_alpha_test;
    GLint u_fog_color;
    GLint u_fog_start;
    GLint u_fog_end;
    bool bound;
    int cur_t0;
    int cur_t1;
    int cur_at;
} FogShaderState;

static FogShaderState g_fog_sh;

static void fog_shader_shutdown(void) {
    if (g_fog_sh.prog && g_gl_caps.gl_active && g_glUseProgram && g_glDeleteProgram) {
        g_glUseProgram(0);
        g_glDeleteProgram(g_fog_sh.prog);
    }
    memset(&g_fog_sh, 0, sizeof(g_fog_sh));
}

static bool fog_shader_ensure(void) {
    if (g_fog_sh.init_done) return g_fog_sh.prog != 0;
    g_fog_sh.init_done = true;
    if (!g_gl_caps.gl_active || !g_gl_caps.has_glsl) return false;

    static const char *const k_fs_src =
        "#version 120\n"
        "uniform sampler2D u_tex0;\n"
        "uniform sampler2D u_tex1;\n"
        "uniform int u_tex0_on;\n"
        "uniform int u_tex1_mode;\n"
        "uniform int u_alpha_test;\n"
        "uniform vec3 u_fog_color;\n"
        "uniform float u_fog_start;\n"
        "uniform float u_fog_end;\n"
        "void main() {\n"
        "    vec4 c = gl_Color;\n"
        "    if (u_tex0_on != 0) {\n"
        "        c *= texture2D(u_tex0, gl_TexCoord[0].st);\n"
        "    }\n"
        "    if (u_tex1_mode == 1) {\n"
        "        c *= texture2D(u_tex1, gl_TexCoord[1].st);\n"
        "    } else if (u_tex1_mode == 2) {\n"
        "        vec4 s1 = texture2D(u_tex1, gl_TexCoord[1].st);\n"
        "        c.rgb += s1.rgb;\n"
        "        c.a *= s1.a;\n"
        "    } else if (u_tex1_mode == 3) {\n"
        "        vec4 s1 = texture2D(u_tex1, gl_TexCoord[1].st);\n"
        "        c.rgb *= s1.rgb * 2.0;\n"
        "    }\n"
        "    c = clamp(c, 0.0, 1.0);\n"
        "    if (u_alpha_test != 0 && c.a <= 0.5) discard;\n"
        "    float eye_z = 1.0 / max(gl_FragCoord.w, 1e-6);\n"
        "    float fog_f = clamp((u_fog_end - eye_z) / max(u_fog_end - u_fog_start, 1e-4), 0.0, 1.0);\n"
        "    c.rgb = mix(u_fog_color, c.rgb, fog_f);\n"
        "    gl_FragColor = c;\n"
        "}\n";

    GLuint fs = g_glCreateShader(GL_FRAGMENT_SHADER);
    if (!fs) return false;
    g_glShaderSource(fs, 1, &k_fs_src, NULL);
    g_glCompileShader(fs);
    GLint ok = 0;
    g_glGetShaderiv(fs, GL_COMPILE_STATUS, &ok);
    if (!ok) {
        g_glDeleteShader(fs);
        return false;
    }

    GLuint prog = g_glCreateProgram();
    if (!prog) {
        g_glDeleteShader(fs);
        return false;
    }
    g_glAttachShader(prog, fs);
    g_glLinkProgram(prog);
    g_glDeleteShader(fs);
    ok = 0;
    g_glGetProgramiv(prog, GL_LINK_STATUS, &ok);
    if (!ok) {
        g_glDeleteProgram(prog);
        return false;
    }

    g_fog_sh.prog         = prog;
    g_fog_sh.u_tex0_on    = g_glGetUniformLocation(prog, "u_tex0_on");
    g_fog_sh.u_tex1_mode  = g_glGetUniformLocation(prog, "u_tex1_mode");
    g_fog_sh.u_alpha_test = g_glGetUniformLocation(prog, "u_alpha_test");
    g_fog_sh.u_fog_color  = g_glGetUniformLocation(prog, "u_fog_color");
    g_fog_sh.u_fog_start  = g_glGetUniformLocation(prog, "u_fog_start");
    g_fog_sh.u_fog_end    = g_glGetUniformLocation(prog, "u_fog_end");

    GLint loc_t0 = g_glGetUniformLocation(prog, "u_tex0");
    GLint loc_t1 = g_glGetUniformLocation(prog, "u_tex1");
    g_glUseProgram(prog);
    if (loc_t0 >= 0) g_glUniform1i(loc_t0, 0);
    if (loc_t1 >= 0) g_glUniform1i(loc_t1, 1);
    g_glUseProgram(0);
    return true;
}

static void fog_shader_begin_camera(float r, float g, float b, float fnear, float ffar) {
    g_fog_sh.bound  = false;
    g_fog_sh.cur_t0 = -1;
    g_fog_sh.cur_t1 = -1;
    g_fog_sh.cur_at = -1;
    if (!fog_shader_ensure()) return;
    g_glUseProgram(g_fog_sh.prog);
    if (g_fog_sh.u_fog_color >= 0) g_glUniform3f(g_fog_sh.u_fog_color, r, g, b);
    if (g_fog_sh.u_fog_start >= 0) g_glUniform1f(g_fog_sh.u_fog_start, fnear);
    if (g_fog_sh.u_fog_end   >= 0) g_glUniform1f(g_fog_sh.u_fog_end,   ffar);
    g_glUseProgram(0);
}

static void fog_shader_apply(bool fog_on, int m0, int m1, bool alpha_test) {
    if (fog_on && g_fog_sh.prog != 0) {
        if (!g_fog_sh.bound) {
            g_glUseProgram(g_fog_sh.prog);
            g_fog_sh.bound = true;
        }
        int t0 = m0 ? 1 : 0;
        int at = alpha_test ? 1 : 0;
        if (t0 != g_fog_sh.cur_t0 && g_fog_sh.u_tex0_on >= 0) {
            g_glUniform1i(g_fog_sh.u_tex0_on, t0);
            g_fog_sh.cur_t0 = t0;
        }
        if (m1 != g_fog_sh.cur_t1 && g_fog_sh.u_tex1_mode >= 0) {
            g_glUniform1i(g_fog_sh.u_tex1_mode, m1);
            g_fog_sh.cur_t1 = m1;
        }
        if (at != g_fog_sh.cur_at && g_fog_sh.u_alpha_test >= 0) {
            g_glUniform1i(g_fog_sh.u_alpha_test, at);
            g_fog_sh.cur_at = at;
        }
    } else if (g_fog_sh.bound) {
        g_glUseProgram(0);
        g_fog_sh.bound = false;
    }
}

static void fog_shader_unbind(void) {
    if (g_fog_sh.bound && g_glUseProgram) {
        g_glUseProgram(0);
        g_fog_sh.bound = false;
    }
}

/* Camera-snapped subdivided grid for CreatePlane() entities so point lights
 * (and pre-GL 2.0 fallback vertex fog) illuminate floors/planes evenly near
 * the camera while keeping the 2-triangle surface intact for O(1) collision. */
#define PLANE_GRID_N 33
static BBVertex g_plane_verts[PLANE_GRID_N * PLANE_GRID_N];
static uint32_t g_plane_indices[(PLANE_GRID_N - 1) * (PLANE_GRID_N - 1) * 6];
static bool     g_plane_idx_init = false;

static void build_plane_grid_verts(const BBEntity *e, const BBEntity *cam) {
    static const float k_off[PLANE_GRID_N] = {
        -500.0f, -240.0f, -140.0f, -90.0f,
         -60.0f,  -55.0f,  -50.0f, -45.0f, -40.0f, -35.0f, -30.0f, -25.0f,
         -20.0f,  -15.0f,  -10.0f,  -5.0f,   0.0f,   5.0f,  10.0f,  15.0f,
          20.0f,   25.0f,   30.0f,  35.0f,  40.0f,  45.0f,  50.0f,  55.0f,
          60.0f,   90.0f,  140.0f, 240.0f, 500.0f
    };
    if (!g_plane_idx_init) {
        int k = 0;
        for (int iz = 0; iz < PLANE_GRID_N - 1; iz++) {
            for (int ix = 0; ix < PLANE_GRID_N - 1; ix++) {
                uint32_t a = (uint32_t)(iz * PLANE_GRID_N + ix);
                uint32_t b = (uint32_t)((iz + 1) * PLANE_GRID_N + ix);
                uint32_t c = (uint32_t)((iz + 1) * PLANE_GRID_N + ix + 1);
                uint32_t d = (uint32_t)(iz * PLANE_GRID_N + ix + 1);
                g_plane_indices[k++] = a; g_plane_indices[k++] = b; g_plane_indices[k++] = c;
                g_plane_indices[k++] = a; g_plane_indices[k++] = c; g_plane_indices[k++] = d;
            }
        }
        g_plane_idx_init = true;
    }

    float sx0 = 0.0f, sz0 = 0.0f;
    float ent_inv[16];
    if (cam && vog_mat4_inv(ent_inv, e->world_mat)) {
        float lcx, lcy, lcz;
        vog_mat4_transform_pt(ent_inv, cam->world_mat[12], cam->world_mat[13], cam->world_mat[14],
                              &lcx, &lcy, &lcz);
        sx0 = floorf(lcx * 0.1f) * 10.0f;
        sz0 = floorf(lcz * 0.1f) * 10.0f;
    }

    int idx = 0;
    for (int iz = 0; iz < PLANE_GRID_N; iz++) {
        float vz = sz0 + k_off[iz];
        float vv = (vz + 500.0f) * 0.1f;
        for (int ix = 0; ix < PLANE_GRID_N; ix++) {
            float vx = sx0 + k_off[ix];
            float uu = (vx + 500.0f) * 0.1f;
            BBVertex *v = &g_plane_verts[idx++];
            v->x = vx; v->y = 0.0f; v->z = vz;
            v->nx = 0.0f; v->ny = 1.0f; v->nz = 0.0f;
            v->r = 1.0f; v->g = 1.0f; v->b = 1.0f; v->a = 1.0f;
            v->u0 = v->u1 = uu;
            v->v0 = v->v1 = vv;
        }
    }
}

static int gl_bind_tex_stage(int stage, int32_t tex_h, int32_t frame) {
    if (stage > 0 && !g_gl_caps.has_multitex) return 0;
    if (g_gl_caps.has_multitex) g_glActiveTexture(stage == 0 ? GL_TEXTURE0 : GL_TEXTURE1);
    if (tex_h > 0 && tex_h < MAX_TEXTURES && g_textures[tex_h].used) {
        BBTexture *t = &g_textures[tex_h];
        bool use_hd = (!g_vog_cfg.no_hd && !g_vog_cfg.hd_classic) && (t->hd_gl_id != 0);
        GLuint id = use_hd ? t->hd_gl_id : t->gl_id;
        if (t->frame_ids && t->frames > 0) {
            int f = frame % t->frames; if (f < 0) f += t->frames;
            id = t->frame_ids[f];
        }
        if (id) {
            glEnable(GL_TEXTURE_2D);
            glBindTexture(GL_TEXTURE_2D, id);
            glMatrixMode(GL_TEXTURE);
            glLoadIdentity();
            /* Exact Blitz3D Texture::getMatrix verified @ 0x1003f7b0:
             * D3D7 row-vector (u,v)*M(rot=-a)*S(1/su,1/sv) == GL column-vector S(1/su,1/sv)*Rz(+a)*(u,v)^T! */
            if (t->scale_u != 1.0f || t->scale_v != 1.0f) {
                glScalef(1.0f / (t->scale_u != 0.0f ? t->scale_u : 1.0f),
                         1.0f / (t->scale_v != 0.0f ? t->scale_v : 1.0f), 1.0f);
            }
            if (t->angle_deg != 0.0f) glRotatef(t->angle_deg, 0, 0, 1);
            glMatrixMode(GL_MODELVIEW);
            if (stage == 0) {
                glTexEnvi(GL_TEXTURE_ENV, GL_TEXTURE_ENV_MODE, GL_MODULATE);
                glTexEnvf(GL_TEXTURE_ENV, GL_RGB_SCALE, 1.0f);
                return 1;
            } else if (t->blend == 5) {
                /* Blitz3D Multiply2x (terrain detail maps): GL 1.3+ GL_COMBINE * 2.0 */
                glTexEnvi(GL_TEXTURE_ENV, GL_TEXTURE_ENV_MODE, GL_COMBINE);
                glTexEnvi(GL_TEXTURE_ENV, GL_COMBINE_RGB, GL_MODULATE);
                glTexEnvf(GL_TEXTURE_ENV, GL_RGB_SCALE, 2.0f);
                glTexEnvi(GL_TEXTURE_ENV, GL_COMBINE_ALPHA, GL_REPLACE);
                return 3;
            } else if (t->blend == 3) {
                glTexEnvi(GL_TEXTURE_ENV, GL_TEXTURE_ENV_MODE, GL_ADD);
                glTexEnvf(GL_TEXTURE_ENV, GL_RGB_SCALE, 1.0f);
                return 2;
            } else if (t->blend == 0) {
                glDisable(GL_TEXTURE_2D);
                return 0;
            } else {
                glTexEnvi(GL_TEXTURE_ENV, GL_TEXTURE_ENV_MODE, GL_MODULATE);
                glTexEnvf(GL_TEXTURE_ENV, GL_RGB_SCALE, 1.0f);
                return 1;
            }
        }
    }
    glDisable(GL_TEXTURE_2D);
    glTexEnvi(GL_TEXTURE_ENV, GL_TEXTURE_ENV_MODE, GL_MODULATE);
    glTexEnvf(GL_TEXTURE_ENV, GL_RGB_SCALE, 1.0f);
    glMatrixMode(GL_TEXTURE);
    glLoadIdentity();
    glMatrixMode(GL_MODELVIEW);
    return 0;
}

static void frustum_extract(float planes[6][4], const float clip[16]) {
    /* Standard Gribb-Hartmann extraction from column-major clip = Proj * ModelView */
    const float r0[4] = { clip[0], clip[4], clip[8],  clip[12] };
    const float r1[4] = { clip[1], clip[5], clip[9],  clip[13] };
    const float r2[4] = { clip[2], clip[6], clip[10], clip[14] };
    const float r3[4] = { clip[3], clip[7], clip[11], clip[15] };
    for (int k = 0; k < 4; k++) {
        planes[0][k] = r3[k] + r0[k]; /* Left */
        planes[1][k] = r3[k] - r0[k]; /* Right */
        planes[2][k] = r3[k] + r1[k]; /* Bottom */
        planes[3][k] = r3[k] - r1[k]; /* Top */
        planes[4][k] = r3[k] + r2[k]; /* Near */
        planes[5][k] = r3[k] - r2[k]; /* Far */
    }
    for (int p = 0; p < 6; p++) {
        float len = sqrtf(planes[p][0]*planes[p][0] + planes[p][1]*planes[p][1] + planes[p][2]*planes[p][2]);
        if (len > 1e-8f) {
            float inv = 1.0f / len;
            planes[p][0] *= inv; planes[p][1] *= inv; planes[p][2] *= inv; planes[p][3] *= inv;
        }
    }
}

static void transform_local_aabb(const float m[16], const float lmin[3], const float lmax[3],
                                 float wmin[3], float wmax[3]) {
    /* Fast Arvo's method: transform AABB by 4x4 affine matrix in 18 multiplies! */
    for (int axis = 0; axis < 3; axis++) {
        float mn = m[12 + axis], mx = m[12 + axis];
        for (int col = 0; col < 3; col++) {
            float a = m[col * 4 + axis] * lmin[col];
            float b = m[col * 4 + axis] * lmax[col];
            if (a < b) { mn += a; mx += b; }
            else       { mn += b; mx += a; }
        }
        wmin[axis] = mn;
        wmax[axis] = mx;
    }
}

static bool frustum_aabb_visible(const float planes[6][4], const float bmin[3], const float bmax[3]) {
    for (int p = 0; p < 6; p++) {
        float px = (planes[p][0] >= 0.0f) ? bmax[0] : bmin[0];
        float py = (planes[p][1] >= 0.0f) ? bmax[1] : bmin[1];
        float pz = (planes[p][2] >= 0.0f) ? bmax[2] : bmin[2];
        if (planes[p][0] * px + planes[p][1] * py + planes[p][2] * pz + planes[p][3] < 0.0f) {
            return false;
        }
    }
    return true;
}

static bool frustum_sphere_visible(const float planes[6][4], float cx, float cy, float cz, float rad) {
    for (int p = 0; p < 6; p++) {
        if (planes[p][0] * cx + planes[p][1] * cy + planes[p][2] * cz + planes[p][3] < -rad) {
            return false;
        }
    }
    return true;
}

/* ==========================================================================
 * Projected Ground Cursor Decal (Sutherland-Hodgman OBB triangle clipper)
 * Projects move_target_sprite smoothly onto nearby world terrain & meshes
 * so the ground ring hugs hills, curbs, stairs, and ridges without cutoff.
 * ========================================================================== */

typedef struct DecalLocalVert {
    float c[3]; /* normalized decal-box coords (u, v, w) in [-1, +1] */
} DecalLocalVert;

static int decal_clip_plane(const DecalLocalVert *in, int in_n, DecalLocalVert *out,
                            int axis, float sign) {
    if (in_n < 3) return 0;
    int out_n = 0;
    DecalLocalVert prev = in[in_n - 1];
    float prev_d = 1.0f - sign * prev.c[axis]; /* >= 0 is inside */
    for (int i = 0; i < in_n; i++) {
        DecalLocalVert cur = in[i];
        float cur_d = 1.0f - sign * cur.c[axis];
        bool prev_in = (prev_d >= 0.0f);
        bool cur_in  = (cur_d >= 0.0f);
        if (prev_in != cur_in) {
            float denom = prev_d - cur_d;
            float t = (fabsf(denom) > 1e-8f) ? (prev_d / denom) : 0.0f;
            if (t < 0.0f) t = 0.0f; else if (t > 1.0f) t = 1.0f;
            DecalLocalVert iv;
            iv.c[0] = prev.c[0] + (cur.c[0] - prev.c[0]) * t;
            iv.c[1] = prev.c[1] + (cur.c[1] - prev.c[1]) * t;
            iv.c[2] = prev.c[2] + (cur.c[2] - prev.c[2]) * t;
            if (out_n < 12) out[out_n++] = iv;
        }
        if (cur_in && out_n < 12) {
            out[out_n++] = cur;
        }
        prev = cur;
        prev_d = cur_d;
    }
    return out_n;
}

int vog_decal_clip_tri(const float p0[3], const float p1[3], const float p2[3],
                       const float center[3], const float u_axis[3], const float v_axis[3],
                       const float n_axis[3], float hx, float hy, float hz,
                       bool double_sided, float out_uv[][2], float out_pos[][3], float out_fade[],
                       int max_out) {
    /* Blitz3D LH CW outward triangle normal */
    float e1x = p1[0] - p0[0], e1y = p1[1] - p0[1], e1z = p1[2] - p0[2];
    float e2x = p2[0] - p0[0], e2y = p2[1] - p0[1], e2z = p2[2] - p0[2];
    float tnx = e1y * e2z - e1z * e2y;
    float tny = e1z * e2x - e1x * e2z;
    float tnz = e1x * e2y - e1y * e2x;
    float tnl = sqrtf(tnx * tnx + tny * tny + tnz * tnz);
    if (tnl < 1e-7f) return 0;
    tnx /= tnl; tny /= tnl; tnz /= tnl;

    float ndot = tnx * n_axis[0] + tny * n_axis[1] + tnz * n_axis[2];
    if (double_sided && ndot < -0.10f) {
        tnx = -tnx; tny = -tny; tnz = -tnz;
        ndot = -ndot;
    }
    /* Reject backfaces and near-vertical grazing walls to prevent smearing */
    if (ndot <= 0.10f) return 0;

    float inv_hx = 1.0f / hx, inv_hy = 1.0f / hy, inv_hz = 1.0f / hz;
    const float *pts[3] = { p0, p1, p2 };
    DecalLocalVert buf_a[12], buf_b[12];
    for (int k = 0; k < 3; k++) {
        float dx = pts[k][0] - center[0];
        float dy = pts[k][1] - center[1];
        float dz = pts[k][2] - center[2];
        buf_a[k].c[0] = (dx * u_axis[0] + dy * u_axis[1] + dz * u_axis[2]) * inv_hx;
        buf_a[k].c[1] = (dx * v_axis[0] + dy * v_axis[1] + dz * v_axis[2]) * inv_hy;
        buf_a[k].c[2] = (dx * n_axis[0] + dy * n_axis[1] + dz * n_axis[2]) * inv_hz;
    }

    int n = 3;
    n = decal_clip_plane(buf_a, n, buf_b, 0, +1.0f); if (n < 3) return 0;
    n = decal_clip_plane(buf_b, n, buf_a, 0, -1.0f); if (n < 3) return 0;
    n = decal_clip_plane(buf_a, n, buf_b, 1, +1.0f); if (n < 3) return 0;
    n = decal_clip_plane(buf_b, n, buf_a, 1, -1.0f); if (n < 3) return 0;
    n = decal_clip_plane(buf_a, n, buf_b, 2, +1.0f); if (n < 3) return 0;
    n = decal_clip_plane(buf_b, n, buf_a, 2, -1.0f); if (n < 3) return 0;

    if (n > max_out) n = max_out;
    const float lift = 0.015f;
    for (int i = 0; i < n; i++) {
        float ul = buf_a[i].c[0], vl = buf_a[i].c[1], wl = buf_a[i].c[2];
        out_uv[i][0] = 0.5f + 0.5f * ul;
        out_uv[i][1] = 0.5f - 0.5f * vl;
        out_pos[i][0] = center[0] + ul * hx * u_axis[0] + vl * hy * v_axis[0] + wl * hz * n_axis[0] + tnx * lift;
        out_pos[i][1] = center[1] + ul * hx * u_axis[1] + vl * hy * v_axis[1] + wl * hz * n_axis[1] + tny * lift;
        out_pos[i][2] = center[2] + ul * hx * u_axis[2] + vl * hy * v_axis[2] + wl * hz * n_axis[2] + tnz * lift;
        float aw = fabsf(wl);
        float f = 1.0f;
        if (aw > 0.65f) {
            float t = (aw - 0.65f) / 0.35f;
            if (t > 1.0f) t = 1.0f;
            f = 1.0f - t * t * (3.0f - 2.0f * t);
        }
        out_fade[i] = f;
    }
    return n;
}

static int render_projected_cursor_decal(const BBEntity *e, float er, float eg, float eb, float alpha) {
    const float *wm = e->world_mat;
    float u_ax[3] = { wm[0], wm[1], wm[2] };
    float v_ax[3] = { wm[4], wm[5], wm[6] };
    float n_ax[3] = { -wm[8], -wm[9], -wm[10] };
    float lu = sqrtf(u_ax[0]*u_ax[0] + u_ax[1]*u_ax[1] + u_ax[2]*u_ax[2]);
    float lv = sqrtf(v_ax[0]*v_ax[0] + v_ax[1]*v_ax[1] + v_ax[2]*v_ax[2]);
    float ln = sqrtf(n_ax[0]*n_ax[0] + n_ax[1]*n_ax[1] + n_ax[2]*n_ax[2]);
    if (lu < 1e-5f || lv < 1e-5f || ln < 1e-5f) return 0;
    for (int k = 0; k < 3; k++) { u_ax[k] /= lu; v_ax[k] /= lv; n_ax[k] /= ln; }

    float hx = fabsf(e->spr_sx) * lu;
    float hy = fabsf(e->spr_sy) * lv;
    if (hx < 1e-4f || hy < 1e-4f) return 0;
    float hz = (hx > hy ? hx : hy) * 1.4f;
    if (hz < 0.5f) hz = 0.5f;

    if (e->spr_angle != 0.0f) {
        float rad = e->spr_angle * (3.14159265358979323846f / 180.0f);
        float ca = cosf(rad), sa = sinf(rad);
        float nu[3], nv[3];
        for (int k = 0; k < 3; k++) {
            nu[k] = ca * u_ax[k] + sa * v_ax[k];
            nv[k] = -sa * u_ax[k] + ca * v_ax[k];
        }
        memcpy(u_ax, nu, sizeof(nu));
        memcpy(v_ax, nv, sizeof(nv));
    }

    float center[3];
    for (int k = 0; k < 3; k++) {
        center[k] = wm[12 + k] - e->spr_hx * hx * u_ax[k] - e->spr_hy * hy * v_ax[k];
    }

    float dmin[3], dmax[3];
    for (int k = 0; k < 3; k++) {
        float ext = fabsf(u_ax[k]) * hx + fabsf(v_ax[k]) * hy + fabsf(n_ax[k]) * hz;
        dmin[k] = center[k] - ext;
        dmax[k] = center[k] + ext;
    }

    int tris_emitted = 0;
    glEnable(GL_POLYGON_OFFSET_FILL);
    glPolygonOffset(-2.0f, -2.0f);
    glBegin(GL_TRIANGLES);

    for (int32_t i = 1; i <= g_max_ent; i++) {
        BBEntity *t = &g_entities[i];
        if (!t->used || (t->kind != ENT_MESH && t->kind != ENT_TERRAIN)) continue;
        if (t->alpha <= 0.001f || t->order != 0 || t->bone_count > 0 || t->surf_count <= 0) continue;
        if (t->blend == 3 || t->blend == 2) continue;
        if (!vog_ent_effectively_visible(i)) continue;

        vog_ent_update_world_mat(i);
        if (!t->is_plane) {
            if (!t->aabb_valid) vog_ent_recompute_aabb(i);
            float emin[3], emax[3];
            transform_local_aabb(t->world_mat, t->aabb_min, t->aabb_max, emin, emax);
            if (emax[0] < dmin[0] || emin[0] > dmax[0] ||
                emax[1] < dmin[1] || emin[1] > dmax[1] ||
                emax[2] < dmin[2] || emin[2] > dmax[2]) {
                continue;
            }
        }

        for (int s = 0; s < t->surf_count; s++) {
            BBSurface *sf = &g_surfaces[t->surfs[s]];
            if (sf->skinned || sf->i_count < 3 || sf->v_count <= 0) continue;
            BBBrush *br = sf->has_brush ? &sf->brush : NULL;
            float ca = t->alpha * (br ? br->alpha : 1.0f);
            if (ca <= 0.001f) continue;
            int sblend = (t->blend != 1) ? t->blend : (br ? br->blend : 1);
            if (sblend == 3 || sblend == 2) continue;
            bool dbl = (((t->fx | (br ? br->fx : 0)) & 16) != 0);

            bool is_patched_tr = (t->kind == ENT_TERRAIN && t->terrain && t->terrain->patch_count > 0 && s == 0);
            int pass_cnt = is_patched_tr ? t->terrain->patch_count : 1;
            for (int pi = 0; pi < pass_cnt; pi++) {
                const uint32_t *idx_arr = sf->indices;
                int idx_cnt = sf->i_count;
                if (is_patched_tr) {
                    const BBTerrainPatch *p = &t->terrain->patches[pi];
                    float pmin[3], pmax[3];
                    transform_local_aabb(t->world_mat, p->aabb_min, p->aabb_max, pmin, pmax);
                    if (pmax[0] < dmin[0] || pmin[0] > dmax[0] ||
                        pmax[1] < dmin[1] || pmin[1] > dmax[1] ||
                        pmax[2] < dmin[2] || pmin[2] > dmax[2]) {
                        continue;
                    }
                    idx_arr = t->terrain->patch_indices + p->idx_offset;
                    idx_cnt = p->idx_count;
                }

                for (int ti = 0; ti + 2 < idx_cnt; ti += 3) {
                    const BBVertex *v0 = &sf->verts[idx_arr[ti]];
                    const BBVertex *v1 = &sf->verts[idx_arr[ti + 1]];
                    const BBVertex *v2 = &sf->verts[idx_arr[ti + 2]];
                    float p0[3], p1[3], p2[3];
                    vog_mat4_transform_pt(t->world_mat, v0->x, v0->y, v0->z, &p0[0], &p0[1], &p0[2]);
                    vog_mat4_transform_pt(t->world_mat, v1->x, v1->y, v1->z, &p1[0], &p1[1], &p1[2]);
                    vog_mat4_transform_pt(t->world_mat, v2->x, v2->y, v2->z, &p2[0], &p2[1], &p2[2]);

                    if (fmaxf(p0[0], fmaxf(p1[0], p2[0])) < dmin[0] || fminf(p0[0], fminf(p1[0], p2[0])) > dmax[0] ||
                        fmaxf(p0[1], fmaxf(p1[1], p2[1])) < dmin[1] || fminf(p0[1], fminf(p1[1], p2[1])) > dmax[1] ||
                        fmaxf(p0[2], fmaxf(p1[2], p2[2])) < dmin[2] || fminf(p0[2], fminf(p1[2], p2[2])) > dmax[2]) {
                        continue;
                    }

                    float uv[12][2], pos[12][3], fade[12];
                    int pn = vog_decal_clip_tri(p0, p1, p2, center, u_ax, v_ax, n_ax,
                                                hx, hy, hz, dbl, uv, pos, fade, 12);
                    if (pn < 3) continue;
                    for (int k = 1; k + 1 < pn; k++) {
                        int idx3[3] = { 0, k, k + 1 };
                        for (int m = 0; m < 3; m++) {
                            int q = idx3[m];
                            float f = fade[q];
                            glColor4f(er * f, eg * f, eb * f, alpha * f);
                            glTexCoord2f(uv[q][0], uv[q][1]);
                            glVertex3f(pos[q][0], pos[q][1], pos[q][2]);
                        }
                        tris_emitted++;
                    }
                }
            }
        }
    }

    glEnd();
    glDisable(GL_POLYGON_OFFSET_FILL);
    return tris_emitted;
}

static void render_entity_3d(int32_t h, const float view_mat[16], const BBEntity *cam,
                             const float frustum[6][4],
                             bool alpha_pass, bool allow_depth_write, bool force_both_passes) {
    BBEntity *e = &g_entities[h];
    if (!e->used || !vog_ent_effectively_visible(h)) return;
    if (e->kind != ENT_MESH && e->kind != ENT_TERRAIN && e->kind != ENT_SPRITE) return;
    if (e->alpha <= 0.001f) return;

    vog_ent_update_world_mat(h);

    /* Determine effective blend/alpha/fx */
    int blend = e->blend;
    float alpha = e->alpha;
    int fx = e->fx;
    float er = e->r / 255.0f, eg = e->g / 255.0f, eb = e->b / 255.0f;

    /* EntityAutoFade (0x1000a4bc, used by eyes_sprite 25..30) */
    if (e->auto_fade) {
        float dx = e->world_mat[12] - cam->world_mat[12];
        float dy = e->world_mat[13] - cam->world_mat[13];
        float dz = e->world_mat[14] - cam->world_mat[14];
        float dist = sqrtf(dx*dx + dy*dy + dz*dz);
        if (dist >= e->fade_far) return;
        if (dist > e->fade_near && e->fade_far > e->fade_near) {
            alpha *= (e->fade_far - dist) / (e->fade_far - e->fade_near);
        }
        if (alpha <= 0.001f) return;
    }

    if (e->kind == ENT_SPRITE) {
        BBTexture *st0 = (e->tex[0] > 0 && g_textures[e->tex[0]].used) ? &g_textures[e->tex[0]] : NULL;
        bool st0_hd = (st0 && !g_vog_cfg.no_hd && !g_vog_cfg.hd_classic && st0->hd_gl_id != 0);
        bool st0_a = st0 ? (st0_hd ? st0->hd_has_alpha : st0->has_alpha) : false;
        bool st0_bin = st0 ? (st0_hd ? st0->hd_has_binary_alpha : st0->has_binary_alpha) : false;
        bool cutout = (st0 && ((st0->flags & 4) || st0_bin));
        bool smooth_alpha = (st0 && !cutout && ((st0->flags & 2) || st0_a));
        bool is_trans = (alpha < 0.99f || blend == 3 || blend == 2 || smooth_alpha || (fx & 32));
        if (!force_both_passes && is_trans != alpha_pass) return;

        float sx = e->spr_sx, sy = e->spr_sy;
        float esx = sqrtf(e->world_mat[0]*e->world_mat[0] + e->world_mat[1]*e->world_mat[1] + e->world_mat[2]*e->world_mat[2]);
        float esy = sqrtf(e->world_mat[4]*e->world_mat[4] + e->world_mat[5]*e->world_mat[5] + e->world_mat[6]*e->world_mat[6]);
        if (frustum && e->order == 0) {
            float m_hx = 1.0f + fabsf(e->spr_hx);
            float m_hy = 1.0f + fabsf(e->spr_hy);
            float rx = fabsf(sx) * (e->spr_view_mode == 1 ? 1.0f : esx) * m_hx;
            float ry = fabsf(sy) * (e->spr_view_mode == 1 ? 1.0f : esy) * m_hy;
            float rad = sqrtf(rx * rx + ry * ry) + 0.5f;
            if (!frustum_sphere_visible(frustum, e->world_mat[12], e->world_mat[13], e->world_mat[14], rad)) {
                return;
            }
        }

        /* Projected ground decal for move_target_sprite: drape smoothly across
         * nearby terrain/mesh polygons instead of clipping off as a flat quad! */
        bool is_ground_cursor = (_vg_res && h == _vg_res->move_target_sprite && e->spr_view_mode == 2 && e->order == 0);
        if (is_ground_cursor) {
            glDisable(GL_LIGHTING);
            glDisable(GL_CULL_FACE);
            bool spr_fog = !((fx & 8) || cam->cam_fog_mode == 0 || g_vog_cfg.no_fog);
            if (spr_fog) glEnable(GL_FOG);
            else         glDisable(GL_FOG);
            if (cutout) { glEnable(GL_ALPHA_TEST); glAlphaFunc(GL_GREATER, 0.5f); }
            else        { glDisable(GL_ALPHA_TEST); }
            if (is_trans) {
                glEnable(GL_BLEND);
                glDepthMask(GL_FALSE);
                if (blend == 3) glBlendFunc(GL_SRC_ALPHA, GL_ONE);
                else if (blend == 2) glBlendFunc(GL_DST_COLOR, GL_ZERO);
                else glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
            } else {
                glDisable(GL_BLEND);
                glDepthMask(allow_depth_write ? GL_TRUE : GL_FALSE);
            }
            int sm0 = gl_bind_tex_stage(0, e->tex[0], e->tex_frame[0]);
            int sm1 = gl_bind_tex_stage(1, 0, 0);
            fog_shader_apply(spr_fog, sm0, sm1, cutout);
            int dt = render_projected_cursor_decal(e, er, eg, eb, alpha);
            if (dt > 0) {
                glDisable(GL_ALPHA_TEST);
                glDepthMask(allow_depth_write ? GL_TRUE : GL_FALSE);
                g_tris_rendered += dt;
                return;
            }
        }

        glMatrixMode(GL_MODELVIEW);
        glPushMatrix();

        if (e->order < 0 && e->spr_view_mode == 1) {
            /* Foreground camera-facing HUD/fade overlay in view space */
            float vx, vy, vz;
            vog_mat4_transform_pt(view_mat, e->world_mat[12], e->world_mat[13], e->world_mat[14], &vx, &vy, &vz);
            if (vz < cam->cam_near * 1.05f) {
                /* Keep foreground camera overlays (e.g. fullhud at z=1.0) strictly inside near plane */
                float nz = cam->cam_near * 1.05f;
                float k = nz / (vz > 0.01f ? vz : 1.0f);
                vx *= k; vy *= k; sx *= k; sy *= k; vz = nz;
            }
            if (e->tex[0] == 0) {
                /* Fullscreen fade/flash quad (fullhud_sprite): widen horizontally for 16:9 Hor+! */
                float asp = (float)vog_gfx_width() / (float)(vog_gfx_height() > 0 ? vog_gfx_height() : 1);
                float wide_k = asp / (4.0f / 3.0f);
                if (wide_k > 1.0f) sx *= wide_k;
            }
            glLoadIdentity();
            glTranslatef(vx, vy, -vz);
            if (e->spr_angle != 0.0f) glRotatef(e->spr_angle, 0, 0, 1);
        } else {
            /* Exact Blitz3D Sprite::render view modes 1..4 (verified @ 0x1004fdc0..0x1005013f)! */
            float sm[16];
            memcpy(sm, e->world_mat, sizeof(sm));
            if (e->spr_view_mode == 1) {
                /* Mode 1 (fixed billboard): copy camera orientation basis */
                sm[0] = cam->world_mat[0]; sm[1] = cam->world_mat[1]; sm[2]  = cam->world_mat[2];
                sm[4] = cam->world_mat[4]; sm[5] = cam->world_mat[5]; sm[6]  = cam->world_mat[6];
                sm[8] = cam->world_mat[8]; sm[9] = cam->world_mat[9]; sm[10] = cam->world_mat[10];
            } else if (e->spr_view_mode == 3) {
                /* Mode 3 (upright): keep entity j, face camera k */
                float ck_x = cam->world_mat[8], ck_y = cam->world_mat[9], ck_z = cam->world_mat[10];
                float ckl = sqrtf(ck_x*ck_x + ck_y*ck_y + ck_z*ck_z);
                if (ckl > 1e-6f) { ck_x /= ckl; ck_y /= ckl; ck_z /= ckl; }
                float jx = sm[4], jy = sm[5], jz = sm[6];
                float ix = jy*ck_z - jz*ck_y, iy = jz*ck_x - jx*ck_z, iz = jx*ck_y - jy*ck_x;
                float il = sqrtf(ix*ix + iy*iy + iz*iz);
                if (il > 1e-6f) {
                    ix /= il; iy /= il; iz /= il;
                    sm[0] = ix; sm[1] = iy; sm[2] = iz;
                    sm[8] = iy*jz - iz*jy; sm[9] = iz*jx - ix*jz; sm[10] = ix*jy - iy*jx;
                }
            } else if (e->spr_view_mode == 4) {
                /* Mode 4 (free-yaw, used by spitslime_sprite): Ry(-atan2(cam_k.x, cam_k.z)) * ent_rot */
                float yaw = -atan2f(cam->world_mat[8], cam->world_mat[10]);
                float cy = cosf(yaw), sy_a = sinf(yaw);
                float ry[16];
                mat4_identity(ry);
                ry[0] = cy; ry[2] = sy_a; ry[8] = -sy_a; ry[10] = cy;
                float em3[16], prod[16];
                memcpy(em3, sm, sizeof(em3));
                em3[12] = em3[13] = em3[14] = 0.0f;
                vog_mat4_mul(prod, ry, em3);
                sm[0] = prod[0]; sm[1] = prod[1]; sm[2]  = prod[2];
                sm[4] = prod[4]; sm[5] = prod[5]; sm[6]  = prod[6];
                sm[8] = prod[8]; sm[9] = prod[9]; sm[10] = prod[10];
            }
            /* Mode 2 (free): keep sm = e->world_mat (crossed-quad trees/bushes) */
            glMultMatrixf(sm);
            if (e->spr_angle != 0.0f) glRotatef(e->spr_angle, 0, 0, 1);
        }

        glDisable(GL_LIGHTING);
        glDisable(GL_CULL_FACE);
        bool spr_fog = !((fx & 8) || e->order != 0 || cam->cam_fog_mode == 0 || g_vog_cfg.no_fog);
        if (spr_fog) glEnable(GL_FOG);
        else         glDisable(GL_FOG);

        if (cutout) { glEnable(GL_ALPHA_TEST); glAlphaFunc(GL_GREATER, 0.5f); }
        else        { glDisable(GL_ALPHA_TEST); }

        if (is_trans) {
            glEnable(GL_BLEND);
            glDepthMask(GL_FALSE);
            if (blend == 3) glBlendFunc(GL_SRC_ALPHA, GL_ONE);
            else if (blend == 2) glBlendFunc(GL_DST_COLOR, GL_ZERO);
            else glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
        } else {
            glDisable(GL_BLEND);
            glDepthMask(allow_depth_write ? GL_TRUE : GL_FALSE);
        }
        int sm0 = gl_bind_tex_stage(0, e->tex[0], e->tex_frame[0]);
        int sm1 = gl_bind_tex_stage(1, 0, 0);
        fog_shader_apply(spr_fog, sm0, sm1, cutout);
        glColor4f(er, eg, eb, alpha);
        float x0 = (-1.0f - e->spr_hx) * sx, x1 = (1.0f - e->spr_hx) * sx;
        float y0 = (-1.0f - e->spr_hy) * sy, y1 = (1.0f - e->spr_hy) * sy;
        glBegin(GL_QUADS);
        glTexCoord2f(0, 1); glVertex3f(x0, y0, 0);
        glTexCoord2f(1, 1); glVertex3f(x1, y0, 0);
        glTexCoord2f(1, 0); glVertex3f(x1, y1, 0);
        glTexCoord2f(0, 0); glVertex3f(x0, y1, 0);
        glEnd();
        glDisable(GL_ALPHA_TEST);
        glDepthMask(allow_depth_write ? GL_TRUE : GL_FALSE);
        glPopMatrix();
        g_tris_rendered += 2;
        return;
    }

    /* MESH / TERRAIN: view-frustum cull whole entity when order == 0 (skip infinite CreatePlane) */
    if (e->surf_count <= 0) return;
    if (frustum && e->order == 0 && !e->is_plane) {
        if (!e->aabb_valid) vog_ent_recompute_aabb(h);
        if (e->aabb_valid) {
            float wmin[3], wmax[3];
            transform_local_aabb(e->world_mat, e->aabb_min, e->aabb_max, wmin, wmax);
            bool has_sk = (e->bone_count > 0);
            if (!has_sk) {
                for (int s = 0; s < e->surf_count; s++) {
                    if (g_surfaces[e->surfs[s]].skinned) { has_sk = true; break; }
                }
            }
            if (has_sk) {
                wmin[0] -= 2.5f; wmin[1] -= 2.5f; wmin[2] -= 2.5f;
                wmax[0] += 2.5f; wmax[1] += 2.5f; wmax[2] += 2.5f;
            }
            if (!frustum_aabb_visible(frustum, wmin, wmax)) return;
        }
    }

    glMatrixMode(GL_MODELVIEW);
    glPushMatrix();
    /* Convert Blitz3D LH world_mat -> GL RH view*world via Z flip in projection/view! */
    glMultMatrixf(e->world_mat);

    for (int s = 0; s < e->surf_count; s++) {
        BBSurface *sf = &g_surfaces[e->surfs[s]];
        if (sf->i_count < 3 || sf->v_count <= 0) continue;
        BBBrush *br = sf->has_brush ? &sf->brush : NULL;

        float cr = er * (br ? br->r / 255.0f : 1.0f);
        float cg = eg * (br ? br->g / 255.0f : 1.0f);
        float cb = eb * (br ? br->b / 255.0f : 1.0f);
        float ca = alpha * (br ? br->alpha : 1.0f);
        if (ca <= 0.001f) continue;
        int sfx = fx | (br ? br->fx : 0);
        int sblend = (blend != 1) ? blend : (br ? br->blend : 1);
        int32_t t0 = e->tex[0] ? e->tex[0] : (br ? br->tex[0] : 0);
        int32_t f0 = e->tex[0] ? e->tex_frame[0] : (br ? br->tex_frame[0] : 0);
        int32_t t1 = e->tex[1] ? e->tex[1] : (br ? br->tex[1] : 0);
        int32_t f1 = e->tex[1] ? e->tex_frame[1] : (br ? br->tex_frame[1] : 0);

        BBTexture *tx0 = (t0 > 0 && g_textures[t0].used) ? &g_textures[t0] : NULL;
        bool tx0_hd = (tx0 && !g_vog_cfg.no_hd && !g_vog_cfg.hd_classic && tx0->hd_gl_id != 0);
        bool tx0_a = tx0 ? (tx0_hd ? tx0->hd_has_alpha : tx0->has_alpha) : false;
        bool tx0_bin = tx0 ? (tx0_hd ? tx0->hd_has_binary_alpha : tx0->has_binary_alpha) : false;
        bool masked = (tx0 && ((tx0->flags & 4) || tx0_bin));
        bool smooth_alpha = (tx0 && !masked && ((tx0->flags & 2) || tx0_a));
        bool is_trans = (ca < 0.99f || sblend == 3 || sblend == 2 || smooth_alpha || (sfx & 32));
        if (!force_both_passes && is_trans != alpha_pass) continue;

        if (sfx & 1) glDisable(GL_LIGHTING); else glEnable(GL_LIGHTING);
        if (sfx & 16) glDisable(GL_CULL_FACE); else glEnable(GL_CULL_FACE);
        bool mesh_fog = !((sfx & 8) || e->order != 0 || cam->cam_fog_mode == 0 || g_vog_cfg.no_fog);
        if (mesh_fog) glEnable(GL_FOG); else glDisable(GL_FOG);
        if (sfx & 4) glShadeModel(GL_FLAT); else glShadeModel(GL_SMOOTH);

        if (masked) { glEnable(GL_ALPHA_TEST); glAlphaFunc(GL_GREATER, 0.5f); }
        else        { glDisable(GL_ALPHA_TEST); }

        if (is_trans) {
            glEnable(GL_BLEND);
            glDepthMask(GL_FALSE);
            if (sblend == 3) glBlendFunc(GL_SRC_ALPHA, GL_ONE);
            else if (sblend == 2) glBlendFunc(GL_DST_COLOR, GL_ZERO);
            else glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
        } else {
            glDisable(GL_BLEND);
            glDepthMask(allow_depth_write ? GL_TRUE : GL_FALSE);
        }

        /* Material / Color + EntityShininess/BrushShininess (0x1000a445) */
        if (sfx & 2) {
            glEnable(GL_COLOR_MATERIAL);
            glColorMaterial(GL_FRONT_AND_BACK, GL_AMBIENT_AND_DIFFUSE);
        } else {
            glDisable(GL_COLOR_MATERIAL);
            float mat_d[4] = {cr, cg, cb, ca};
            glMaterialfv(GL_FRONT_AND_BACK, GL_AMBIENT_AND_DIFFUSE, mat_d);
        }
        float shine = (e->shininess > 0.0f) ? e->shininess : (br ? br->shininess : 0.0f);
        if (shine > 0.001f) {
            float spec[4] = {shine, shine, shine, 1.0f};
            float spow = shine * 128.0f;
            if (spow < 1.0f) spow = 1.0f;
            if (spow > 128.0f) spow = 128.0f;
            glMaterialfv(GL_FRONT_AND_BACK, GL_SPECULAR, spec);
            glMaterialf(GL_FRONT_AND_BACK, GL_SHININESS, spow);
        } else {
            float nospec[4] = {0.0f, 0.0f, 0.0f, 1.0f};
            glMaterialfv(GL_FRONT_AND_BACK, GL_SPECULAR, nospec);
            glMaterialf(GL_FRONT_AND_BACK, GL_SHININESS, 0.0f);
        }
        glColor4f(cr, cg, cb, ca);

        int m0 = gl_bind_tex_stage(0, t0, f0);
        int m1 = gl_bind_tex_stage(1, t1, f1);
        fog_shader_apply(mesh_fog, m0, m1, masked);

        /* OpenGL 1.5/2.1 static VBO/IBO with seamless client-array fallback for skinned/dynamic/legacy GL! */
        bool is_plane_grid = (e->is_plane && s == 0);
        bool is_patched_terrain = (e->kind == ENT_TERRAIN && e->terrain && e->terrain->patch_count > 0 && s == 0);
        bool use_vbo = (g_gl_caps.has_vbo && !sf->skinned && !sf->dynamic_verts && !is_plane_grid);
        const char *vbase;
        if (use_vbo) {
            if (!sf->vbo_v) g_glGenBuffers(1, &sf->vbo_v);
            if (!is_patched_terrain && !sf->vbo_i) g_glGenBuffers(1, &sf->vbo_i);
            g_glBindBuffer(GL_ARRAY_BUFFER, sf->vbo_v);
            if (sf->vbo_dirty) {
                g_glBufferData(GL_ARRAY_BUFFER, (ptrdiff_t)((size_t)sf->v_count * sizeof(BBVertex)),
                               sf->verts, GL_STATIC_DRAW);
                if (!is_patched_terrain && sf->vbo_i) {
                    g_glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, sf->vbo_i);
                    g_glBufferData(GL_ELEMENT_ARRAY_BUFFER, (ptrdiff_t)((size_t)sf->i_count * sizeof(uint32_t)),
                                   sf->indices, GL_STATIC_DRAW);
                }
                sf->vbo_dirty = false;
            } else if (!is_patched_terrain && sf->vbo_i) {
                g_glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, sf->vbo_i);
            }
            vbase = (const char *)0;
        } else {
            if (g_gl_caps.has_vbo) {
                g_glBindBuffer(GL_ARRAY_BUFFER, 0);
                g_glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, 0);
            }
            if (is_plane_grid) {
                build_plane_grid_verts(e, cam);
                vbase = (const char *)&g_plane_verts[0];
            } else {
                vbase = (const char *)&sf->verts[0];
            }
        }

        glEnableClientState(GL_VERTEX_ARRAY);
        glEnableClientState(GL_NORMAL_ARRAY);
        glVertexPointer(3, GL_FLOAT, sizeof(BBVertex), vbase + offsetof(BBVertex, x));
        glNormalPointer(GL_FLOAT, sizeof(BBVertex), vbase + offsetof(BBVertex, nx));
        if (sfx & 2) {
            glEnableClientState(GL_COLOR_ARRAY);
            glColorPointer(4, GL_FLOAT, sizeof(BBVertex), vbase + offsetof(BBVertex, r));
        } else {
            glDisableClientState(GL_COLOR_ARRAY);
        }

        if (g_gl_caps.has_multitex) g_glClientActiveTexture(GL_TEXTURE0);
        if (t0 > 0) {
            glEnableClientState(GL_TEXTURE_COORD_ARRAY);
            glTexCoordPointer(2, GL_FLOAT, sizeof(BBVertex),
                              vbase + ((g_textures[t0].coords == 1) ? offsetof(BBVertex, u1) : offsetof(BBVertex, u0)));
        } else {
            glDisableClientState(GL_TEXTURE_COORD_ARRAY);
        }
        if (g_gl_caps.has_multitex) {
            g_glClientActiveTexture(GL_TEXTURE1);
            if (t1 > 0) {
                glEnableClientState(GL_TEXTURE_COORD_ARRAY);
                glTexCoordPointer(2, GL_FLOAT, sizeof(BBVertex),
                                  vbase + ((g_textures[t1].coords == 1) ? offsetof(BBVertex, u1) : offsetof(BBVertex, u0)));
            } else {
                glDisableClientState(GL_TEXTURE_COORD_ARRAY);
            }
            g_glClientActiveTexture(GL_TEXTURE0);
        }

        if (is_plane_grid) {
            int p_icount = (PLANE_GRID_N - 1) * (PLANE_GRID_N - 1) * 6;
            glDrawElements(GL_TRIANGLES, p_icount, GL_UNSIGNED_INT, (const void *)g_plane_indices);
            g_tris_rendered += p_icount / 3;
        } else if (is_patched_terrain) {
            BBTerrain *tr = e->terrain;
            if (use_vbo) {
                if (!tr->patch_ibo) {
                    g_glGenBuffers(1, &tr->patch_ibo);
                    g_glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, tr->patch_ibo);
                    g_glBufferData(GL_ELEMENT_ARRAY_BUFFER,
                                   (ptrdiff_t)((size_t)tr->patch_i_count * sizeof(uint32_t)),
                                   tr->patch_indices, GL_STATIC_DRAW);
                } else {
                    g_glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, tr->patch_ibo);
                }
            }
            for (int pi = 0; pi < tr->patch_count; pi++) {
                const BBTerrainPatch *p = &tr->patches[pi];
                if (frustum) {
                    float pwmin[3], pwmax[3];
                    transform_local_aabb(e->world_mat, p->aabb_min, p->aabb_max, pwmin, pwmax);
                    if (!frustum_aabb_visible(frustum, pwmin, pwmax)) continue;
                }
                const void *idx_ptr = use_vbo
                    ? (const void *)(uintptr_t)((size_t)p->idx_offset * sizeof(uint32_t))
                    : (const void *)(tr->patch_indices + p->idx_offset);
                glDrawElements(GL_TRIANGLES, p->idx_count, GL_UNSIGNED_INT, idx_ptr);
                g_tris_rendered += p->idx_count / 3;
            }
        } else {
            glDrawElements(GL_TRIANGLES, sf->i_count, GL_UNSIGNED_INT,
                           use_vbo ? (const void *)0 : (const void *)sf->indices);
            g_tris_rendered += sf->i_count / 3;
        }
    }

    if (g_gl_caps.has_vbo) {
        g_glBindBuffer(GL_ARRAY_BUFFER, 0);
        g_glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, 0);
    }

    glDisable(GL_ALPHA_TEST);
    glDisableClientState(GL_VERTEX_ARRAY);
    glDisableClientState(GL_NORMAL_ARRAY);
    glDisableClientState(GL_COLOR_ARRAY);
    if (g_gl_caps.has_multitex) {
        g_glClientActiveTexture(GL_TEXTURE1);
        glDisableClientState(GL_TEXTURE_COORD_ARRAY);
        g_glClientActiveTexture(GL_TEXTURE0);
    }
    glDisableClientState(GL_TEXTURE_COORD_ARRAY);
    glDepthMask(allow_depth_write ? GL_TRUE : GL_FALSE);
    glPopMatrix();
}

typedef struct SavedEntTween {
    int32_t handle;
    float px, py, pz;
    float rx, ry, rz;
    float sx, sy, sz;
    bool use_quat;
    float qw, qx, qy, qz;
    float spr_angle, spr_sx, spr_sy;
} SavedEntTween;

void _frenderworld(float tween) {
    g_tris_rendered = 0;
    if (!g_gl_caps.gl_active) return;

    /* Exact CaptureWorld/RenderWorld(tween) interpolation (0x1003bc20 -> 0x100462b0):
     * Temporarily interpolate ALL captured entities (including characters AND skeletal bones!)
     * by tween, re-skin animated meshes at the tweened pose, render, then restore exact sim pose! */
    static SavedEntTween saved_tweens[MAX_ENTITIES];
    int saved_cnt = 0;
    int32_t reparented_idx[128];
    float reparented_wmat[128][16];
    int reparented_cnt = 0;
    int32_t reskinned[256];
    int reskinned_cnt = 0;
    bool do_tween = (tween >= 0.0f && tween < 0.999f);
    if (do_tween) {
        /* Pre-compute world matrices for any entity reparented via EntityParent(..., 1) since CaptureWorld */
        for (int32_t i = 1; i <= g_max_ent; i++) {
            BBEntity *e = &g_entities[i];
            if (!e->used || !e->capt_valid || e->is_bone || e->parent == e->capt_parent) continue;
            if (reparented_cnt < 128) {
                vog_ent_update_world_mat(i);
                const float *wm = e->world_mat;
                float cwsx = sqrtf(wm[0]*wm[0] + wm[1]*wm[1] + wm[2]*wm[2]);
                float cwsy = sqrtf(wm[4]*wm[4] + wm[5]*wm[5] + wm[6]*wm[6]);
                float cwsz = sqrtf(wm[8]*wm[8] + wm[9]*wm[9] + wm[10]*wm[10]);
                float cwqw, cwqx, cwqy, cwqz;
                mat3_to_quat(wm, &cwqw, &cwqx, &cwqy, &cwqz);
                float dot = e->capt_wqw*cwqw + e->capt_wqx*cwqx + e->capt_wqy*cwqy + e->capt_wqz*cwqz;
                float sgn = (dot < 0.0f) ? -1.0f : 1.0f;
                float bw = e->capt_wqw + (sgn * cwqw - e->capt_wqw) * tween;
                float bx = e->capt_wqx + (sgn * cwqx - e->capt_wqx) * tween;
                float by = e->capt_wqy + (sgn * cwqy - e->capt_wqy) * tween;
                float bz = e->capt_wqz + (sgn * cwqz - e->capt_wqz) * tween;
                float rm[16];
                quat_to_mat(bw, bx, by, bz, rm);
                float isx = e->capt_wsx + (cwsx - e->capt_wsx) * tween;
                float isy = e->capt_wsy + (cwsy - e->capt_wsy) * tween;
                float isz = e->capt_wsz + (cwsz - e->capt_wsz) * tween;
                float *dm = reparented_wmat[reparented_cnt];
                dm[0] = rm[0]*isx; dm[1] = rm[1]*isx; dm[2]  = rm[2]*isx;  dm[3]  = 0.0f;
                dm[4] = rm[4]*isy; dm[5] = rm[5]*isy; dm[6]  = rm[6]*isy;  dm[7]  = 0.0f;
                dm[8] = rm[8]*isz; dm[9] = rm[9]*isz; dm[10] = rm[10]*isz; dm[11] = 0.0f;
                dm[12] = e->capt_wx + (wm[12] - e->capt_wx) * tween;
                dm[13] = e->capt_wy + (wm[13] - e->capt_wy) * tween;
                dm[14] = e->capt_wz + (wm[14] - e->capt_wz) * tween;
                dm[15] = 1.0f;
                reparented_idx[reparented_cnt++] = i;
            }
        }
        for (int32_t i = 1; i <= g_max_ent; i++) {
            BBEntity *e = &g_entities[i];
            if (!e->used || !e->capt_valid) continue;
            SavedEntTween *sv = &saved_tweens[saved_cnt++];
            sv->handle = i;
            sv->px = e->px; sv->py = e->py; sv->pz = e->pz;
            sv->rx = e->rx; sv->ry = e->ry; sv->rz = e->rz;
            sv->sx = e->sx; sv->sy = e->sy; sv->sz = e->sz;
            sv->use_quat = e->use_quat;
            sv->qw = e->qw; sv->qx = e->qx; sv->qy = e->qy; sv->qz = e->qz;
            sv->spr_angle = e->spr_angle; sv->spr_sx = e->spr_sx; sv->spr_sy = e->spr_sy;

            if (!e->is_bone && e->parent != e->capt_parent) continue; /* handled via world mat below */

            float cw, cx, cy, cz;
            if (e->use_quat) {
                cw = e->qw; cx = e->qx; cy = e->qy; cz = e->qz;
            } else {
                euler_to_quat_lh(e->rx, e->ry, e->rz, &cw, &cx, &cy, &cz);
            }
            float dot = e->capt_qw*cw + e->capt_qx*cx + e->capt_qy*cy + e->capt_qz*cz;
            float sgn = (dot < 0.0f) ? -1.0f : 1.0f;
            float bw = e->capt_qw + (sgn * cw - e->capt_qw) * tween;
            float bx = e->capt_qx + (sgn * cx - e->capt_qx) * tween;
            float by = e->capt_qy + (sgn * cy - e->capt_qy) * tween;
            float bz = e->capt_qz + (sgn * cz - e->capt_qz) * tween;
            float n = sqrtf(bw*bw + bx*bx + by*by + bz*bz);
            if (n > 1e-6f) { bw /= n; bx /= n; by /= n; bz /= n; } else { bw = 1; bx = by = bz = 0; }

            e->px = e->capt_px + (e->px - e->capt_px) * tween;
            e->py = e->capt_py + (e->py - e->capt_py) * tween;
            e->pz = e->capt_pz + (e->pz - e->capt_pz) * tween;
            e->sx = e->capt_sx + (e->sx - e->capt_sx) * tween;
            e->sy = e->capt_sy + (e->sy - e->capt_sy) * tween;
            e->sz = e->capt_sz + (e->sz - e->capt_sz) * tween;
            e->use_quat = true;
            e->qw = bw; e->qx = bx; e->qy = by; e->qz = bz;
            e->spr_angle = e->capt_spr_angle + (e->spr_angle - e->capt_spr_angle) * tween;
            e->spr_sx = e->capt_spr_sx + (e->spr_sx - e->capt_spr_sx) * tween;
            e->spr_sy = e->capt_spr_sy + (e->spr_sy - e->capt_spr_sy) * tween;
            e->mat_dirty = true;
        }
        /* Mark all descendants dirty so child world matrices inherit tweened parent poses */
        for (int s = 0; s < saved_cnt; s++) {
            vog_ent_mark_dirty(saved_tweens[s].handle);
        }
        /* Apply world-space interpolated transforms for reparented entities after parents are tweened */
        for (int r = 0; r < reparented_cnt; r++) {
            vog_ent_set_world_mat(reparented_idx[r], reparented_wmat[r]);
        }
        /* Re-skin animated skeletal meshes at the smooth 60+ FPS tweened bone pose! */
        for (int32_t i = 1; i <= g_max_ent; i++) {
            BBEntity *e = &g_entities[i];
            if (!e->used || e->bone_count <= 0 || !e->bone_list || !vog_ent_effectively_visible(i)) continue;
            bool any_bone = false;
            for (int b = 0; b < e->bone_count; b++) {
                int32_t bh = e->bone_list[b];
                if (bh > 0 && bh <= g_max_ent && g_entities[bh].capt_valid) {
                    any_bone = true;
                    break;
                }
            }
            if (any_bone) {
                update_entity_skinning(i);
                if (reskinned_cnt < 256) reskinned[reskinned_cnt++] = i;
            }
        }
    }

    int win_w = vog_gfx_width(), win_h = vog_gfx_height();
    (void)win_w; (void)win_h;

    vog_gfx_refresh_viewport();
    vog_freecam_tick(true);

    /* Free-Flying Camera (F11 under --cheats): temporarily override world camera & skybox
     * pose for rendering, then restore exact simulation pose so gameplay resumes seamlessly! */
    int32_t fc_cam_h = 0, fc_sky_h = 0;
    SavedEntTween fc_cam_save = {0};
    float fc_sky_px = 0.0f, fc_sky_py = 0.0f, fc_sky_pz = 0.0f;
    if (vog_freecam_is_active() && _vg_game && _vg_game->world &&
        _vg_game->world->camera > 0 && _vg_game->world->camera < MAX_ENTITIES &&
        g_entities[_vg_game->world->camera].used) {
        fc_cam_h = _vg_game->world->camera;
        BBEntity *ce = &g_entities[fc_cam_h];
        fc_cam_save.handle = fc_cam_h;
        fc_cam_save.px = ce->px; fc_cam_save.py = ce->py; fc_cam_save.pz = ce->pz;
        fc_cam_save.rx = ce->rx; fc_cam_save.ry = ce->ry; fc_cam_save.rz = ce->rz;
        fc_cam_save.sx = ce->sx; fc_cam_save.sy = ce->sy; fc_cam_save.sz = ce->sz;
        fc_cam_save.use_quat = ce->use_quat;
        fc_cam_save.qw = ce->qw; fc_cam_save.qx = ce->qx; fc_cam_save.qy = ce->qy; fc_cam_save.qz = ce->qz;
        fc_cam_save.spr_angle = ce->spr_angle; fc_cam_save.spr_sx = ce->spr_sx; fc_cam_save.spr_sy = ce->spr_sy;

        float fcx, fcy, fcz, fcp, fcyaw;
        vog_freecam_get_pose(&fcx, &fcy, &fcz, &fcp, &fcyaw);
        ce->px = fcx; ce->py = fcy; ce->pz = fcz;
        ce->rx = fcp; ce->ry = fcyaw; ce->rz = 0.0f;
        ce->use_quat = false;
        ce->mat_dirty = true;
        vog_ent_mark_dirty(fc_cam_h);

        if (_vg_game->world->env && _vg_game->world->env->skybox_entity > 0 &&
            _vg_game->world->env->skybox_entity < MAX_ENTITIES &&
            g_entities[_vg_game->world->env->skybox_entity].used) {
            fc_sky_h = _vg_game->world->env->skybox_entity;
            BBEntity *se = &g_entities[fc_sky_h];
            fc_sky_px = se->px; fc_sky_py = se->py; fc_sky_pz = se->pz;
            se->px = fcx; se->py = fcy; se->pz = fcz;
            se->mat_dirty = true;
            vog_ent_mark_dirty(fc_sky_h);
        }
    }

    int vx = 0, vy = 0, vw = 800, vh = 600, dw = 800, dh = 600;
    vog_gfx_get_viewport(&vx, &vy, &vw, &vh);
    vog_gfx_get_drawable_size(&dw, &dh);
    if (vx > 0 || vy > 0 || vw != dw || vh != dh) {
        glDisable(GL_SCISSOR_TEST);
        glViewport(0, 0, dw, dh);
        glClearColor(0.0f, 0.0f, 0.0f, 1.0f);
        glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
    }

    for (int32_t ci = 1; ci <= g_max_ent; ci++) {
        BBEntity *cam = &g_entities[ci];
        if (!cam->used || !cam->visible || cam->kind != ENT_CAMERA) continue;

        vog_ent_update_world_mat(ci);
        /* Update 3D audio listener to camera */
        float cp, cy, cr;
        mat_to_euler_lh(cam->world_mat, &cp, &cy, &cr);
        vog_audio_update_listener(cam->world_mat[12], cam->world_mat[13], cam->world_mat[14], cy);

        glViewport(vx, vy, vw, vh);
        glEnable(GL_SCISSOR_TEST);
        glScissor(vx, vy, vw, vh);
        glClearColor(cam->cam_cls_r / 255.0f, cam->cam_cls_g / 255.0f, cam->cam_cls_b / 255.0f, 1.0f);
        glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT | (g_gl_caps.stencil_bits > 0 ? GL_STENCIL_BUFFER_BIT : 0));

        /* True Hor+ Projection matrix: preserves exact 4:3 vertical FOV while widening
         * horizontal FOV cleanly on 16:9 (720p/1080p) without cropping or stretching! */
        glMatrixMode(GL_PROJECTION);
        glLoadIdentity();
        float aspect = (float)vog_gfx_width() / (float)(vog_gfx_height() > 0 ? vog_gfx_height() : 1);
        float zoom = (cam->cam_zoom > 1e-4f) ? cam->cam_zoom : 1.0f;
        float znear = cam->cam_near, zfar = cam->cam_far;
        float t = (znear * 0.75f) / zoom;
        float r = t * aspect;
        glFrustum(-r, r, -t, t, znear, zfar);

        /* ModelView: Z-flip converts Blitz3D LH (+Z forward) -> OpenGL RH (-Z forward)
         * in EYE space so OpenGL fixed-function lighting & linear fog compute exact eye depth! */
        float view[16];
        vog_mat4_inv(view, cam->world_mat);
        glMatrixMode(GL_MODELVIEW);
        glLoadIdentity();
        glScalef(1.0f, 1.0f, -1.0f);
        glMultMatrixf(view);

        /* Extract 6 world-space frustum planes from Projection * ModelView for culling */
        float gl_proj[16], gl_mv[16], clip_mat[16], frustum[6][4];
        glGetFloatv(GL_PROJECTION_MATRIX, gl_proj);
        glGetFloatv(GL_MODELVIEW_MATRIX, gl_mv);
        vog_mat4_mul(clip_mat, gl_proj, gl_mv);
        frustum_extract(frustum, clip_mat);

        glEnable(GL_DEPTH_TEST);
        glDepthFunc(GL_LEQUAL);
        /* Blitz3D LH clockwise front faces remain CLOCKWISE on screen under pure Z-flip! */
        glFrontFace(GL_CW);
        glCullFace(GL_BACK);
        glEnable(GL_NORMALIZE);

        /* Single pass over 1..g_max_ent to collect lights, bg, world, and fg entities! */
        static int32_t world_list[MAX_ENTITIES];
        int32_t bg_list[256], fg_list[256];
        int world_cnt = 0, bg_cnt = 0, fg_cnt = 0;
        int max_l = g_gl_caps.max_lights < 8 ? g_gl_caps.max_lights : 8;
        int lidx = 0;

        float amb[4] = {g_ambient_r / 255.0f, g_ambient_g / 255.0f, g_ambient_b / 255.0f, 1.0f};
        glLightModelfv(GL_LIGHT_MODEL_AMBIENT, amb);

        for (int32_t i = 1; i <= g_max_ent; i++) {
            BBEntity *e = &g_entities[i];
            if (!e->used || !e->visible) continue;
            if (e->kind == ENT_LIGHT) {
                if (lidx < max_l && vog_ent_effectively_visible(i)) {
                    vog_ent_update_world_mat(i);
                    GLenum lid = (GLenum)(GL_LIGHT0 + lidx);
                    glEnable(lid);
                    float col[4] = {e->r / 255.0f, e->g / 255.0f, e->b / 255.0f, 1.0f};
                    float zero[4] = {0, 0, 0, 1};
                    glLightfv(lid, GL_AMBIENT, zero);
                    glLightfv(lid, GL_DIFFUSE, col);
                    glLightfv(lid, GL_SPECULAR, col);
                    if (e->light_type == 1) {
                        float dir[4] = {-e->world_mat[8], -e->world_mat[9], -e->world_mat[10], 0.0f};
                        glLightfv(lid, GL_POSITION, dir);
                        glLightf(lid, GL_SPOT_CUTOFF, 180.0f);
                    } else {
                        float pos[4] = {e->world_mat[12], e->world_mat[13], e->world_mat[14], 1.0f};
                        glLightfv(lid, GL_POSITION, pos);
                        float rng = e->light_range > 1.0f ? e->light_range : 100.0f;
                        glLightf(lid, GL_CONSTANT_ATTENUATION, 1.0f);
                        glLightf(lid, GL_LINEAR_ATTENUATION, 2.0f / rng);
                        glLightf(lid, GL_QUADRATIC_ATTENUATION, 0.0f);
                        if (e->light_type == 3) {
                            /* Blitz3D spotlight (LightConeAngles @ 0x100090b3): beam along entity +Z */
                            float sdir[3] = {e->world_mat[8], e->world_mat[9], e->world_mat[10]};
                            float cutoff = e->light_outer * 0.5f;
                            if (cutoff < 1.0f) cutoff = 1.0f;
                            if (cutoff > 89.0f) cutoff = 89.0f;
                            float inner = e->light_inner * 0.5f;
                            float ratio = (cutoff > 1e-3f) ? (inner / cutoff) : 0.5f;
                            if (ratio < 0.0f) ratio = 0.0f;
                            if (ratio > 1.0f) ratio = 1.0f;
                            glLightfv(lid, GL_SPOT_DIRECTION, sdir);
                            glLightf(lid, GL_SPOT_CUTOFF, cutoff);
                            glLightf(lid, GL_SPOT_EXPONENT, (1.0f - ratio) * 16.0f);
                        } else {
                            glLightf(lid, GL_SPOT_CUTOFF, 180.0f);
                        }
                    }
                    lidx++;
                }
                continue;
            }
            if (e->kind != ENT_MESH && e->kind != ENT_TERRAIN && e->kind != ENT_SPRITE) continue;
            if (e->alpha <= 0.001f || !vog_ent_effectively_visible(i)) continue;
            if (e->order > 0) {
                if (bg_cnt < 256) bg_list[bg_cnt++] = i;
            } else if (e->order < 0) {
                if (fg_cnt < 256) fg_list[fg_cnt++] = i;
            } else {
                world_list[world_cnt++] = i;
            }
        }
        for (int k = lidx; k < max_l; k++) glDisable((GLenum)(GL_LIGHT0 + k));

        /* Linear fog (fixed-function fallback + exact per-pixel GLSL 1.20 uniforms) */
        if (cam->cam_fog_mode != 0 && !g_vog_cfg.no_fog) {
            float fc[4] = {cam->cam_fog_r / 255.0f, cam->cam_fog_g / 255.0f, cam->cam_fog_b / 255.0f, 1.0f};
            float ffar = cam->cam_fog_far > cam->cam_fog_near ? cam->cam_fog_far : cam->cam_fog_near + 100.0f;
            glEnable(GL_FOG);
            glFogi(GL_FOG_MODE, GL_LINEAR);
            glFogfv(GL_FOG_COLOR, fc);
            glFogf(GL_FOG_START, cam->cam_fog_near);
            glFogf(GL_FOG_END, ffar);
            fog_shader_begin_camera(fc[0], fc[1], fc[2], cam->cam_fog_near, ffar);
        } else {
            glDisable(GL_FOG);
            fog_shader_unbind();
        }

        /* Pass 1: Background entities (order > 0, sorted descending so highest order draws first) */
        glDisable(GL_DEPTH_TEST);
        glDepthMask(GL_FALSE);
        for (int a = 0; a < bg_cnt; a++) {
            for (int b = a + 1; b < bg_cnt; b++) {
                if (g_entities[bg_list[b]].order > g_entities[bg_list[a]].order) {
                    int32_t tmp = bg_list[a]; bg_list[a] = bg_list[b]; bg_list[b] = tmp;
                }
            }
            render_entity_3d(bg_list[a], view, cam, NULL, false, false, true);
        }
        glEnable(GL_DEPTH_TEST);
        glDepthMask(GL_TRUE);

        /* Pass 2: Standard opaque & cutout world geometry (order == 0) */
        glPolygonMode(GL_FRONT_AND_BACK, (_vg_bwire != 0) ? GL_LINE : GL_FILL);
        for (int i = 0; i < world_cnt; i++) {
            render_entity_3d(world_list[i], view, cam, frustum, false, true, false);
        }
        /* Pass 3: Transparent / additive / smooth-alpha world geometry (order == 0).
         * Draw transparent meshes first, then sort transparent sprites back-to-front by
         * squared distance from the camera so overlapping flame/smoke particles blend cleanly. */
        int32_t spr_list[MAX_ENTITIES];
        float   spr_d2[MAX_ENTITIES];
        int spr_cnt = 0;
        for (int i = 0; i < world_cnt; i++) {
            int32_t eh = world_list[i];
            if (g_entities[eh].kind == ENT_SPRITE) {
                vog_ent_update_world_mat(eh);
                float dx = g_entities[eh].world_mat[12] - cam->world_mat[12];
                float dy = g_entities[eh].world_mat[13] - cam->world_mat[13];
                float dz = g_entities[eh].world_mat[14] - cam->world_mat[14];
                spr_list[spr_cnt] = eh;
                spr_d2[spr_cnt]   = dx * dx + dy * dy + dz * dz;
                spr_cnt++;
            } else {
                render_entity_3d(eh, view, cam, frustum, true, false, false);
            }
        }
        /* Insertion sort descending by squared distance (farthest sprites first) */
        for (int a = 1; a < spr_cnt; a++) {
            int32_t kh = spr_list[a];
            float   kd = spr_d2[a];
            int b = a - 1;
            while (b >= 0 && spr_d2[b] < kd) {
                spr_list[b + 1] = spr_list[b];
                spr_d2[b + 1]   = spr_d2[b];
                b--;
            }
            spr_list[b + 1] = kh;
            spr_d2[b + 1]   = kd;
        }
        for (int i = 0; i < spr_cnt; i++) {
            render_entity_3d(spr_list[i], view, cam, frustum, true, false, false);
        }
        glPolygonMode(GL_FRONT_AND_BACK, GL_FILL);
        fog_shader_unbind();
        /* Optional 3D debug triggers, exits & collision bounds overlay (H under --debug) */
        vog_debug_draw_3d();
        /* Pass 4: Foreground overlays (order < 0, sorted descending so most negative draws last on top) */
        glDisable(GL_DEPTH_TEST);
        glDepthMask(GL_FALSE);
        for (int a = 0; a < fg_cnt; a++) {
            for (int b = a + 1; b < fg_cnt; b++) {
                if (g_entities[fg_list[b]].order > g_entities[fg_list[a]].order) {
                    int32_t tmp = fg_list[a]; fg_list[a] = fg_list[b]; fg_list[b] = tmp;
                }
            }
            render_entity_3d(fg_list[a], view, cam, NULL, false, false, true);
        }

        /* Reset GL state cleanly for subsequent 2D HUD drawing */
        fog_shader_unbind();
        gl_bind_tex_stage(1, 0, 0);
        gl_bind_tex_stage(0, 0, 0);
        glDepthMask(GL_TRUE);
        glDisable(GL_BLEND);
        glDisable(GL_LIGHTING);
        glDisable(GL_FOG);
        glDisable(GL_DEPTH_TEST);
        glDisable(GL_CULL_FACE);
        glDisable(GL_SCISSOR_TEST);
        glFrontFace(GL_CCW);
    }

    /* Restore camera & skybox if Free-Flying Camera overrode them for this frame */
    if (fc_cam_h > 0) {
        BBEntity *ce = &g_entities[fc_cam_h];
        ce->px = fc_cam_save.px; ce->py = fc_cam_save.py; ce->pz = fc_cam_save.pz;
        ce->rx = fc_cam_save.rx; ce->ry = fc_cam_save.ry; ce->rz = fc_cam_save.rz;
        ce->sx = fc_cam_save.sx; ce->sy = fc_cam_save.sy; ce->sz = fc_cam_save.sz;
        ce->use_quat = fc_cam_save.use_quat;
        ce->qw = fc_cam_save.qw; ce->qx = fc_cam_save.qx; ce->qy = fc_cam_save.qy; ce->qz = fc_cam_save.qz;
        ce->spr_angle = fc_cam_save.spr_angle; ce->spr_sx = fc_cam_save.spr_sx; ce->spr_sy = fc_cam_save.spr_sy;
        ce->mat_dirty = true;
        vog_ent_mark_dirty(fc_cam_h);
    }
    if (fc_sky_h > 0) {
        BBEntity *se = &g_entities[fc_sky_h];
        se->px = fc_sky_px; se->py = fc_sky_py; se->pz = fc_sky_pz;
        se->mat_dirty = true;
        vog_ent_mark_dirty(fc_sky_h);
    }

    /* Restore exact simulation transforms after render-tweening */
    if (saved_cnt > 0) {
        for (int s = 0; s < saved_cnt; s++) {
            const SavedEntTween *sv = &saved_tweens[s];
            BBEntity *e = &g_entities[sv->handle];
            e->px = sv->px; e->py = sv->py; e->pz = sv->pz;
            e->rx = sv->rx; e->ry = sv->ry; e->rz = sv->rz;
            e->sx = sv->sx; e->sy = sv->sy; e->sz = sv->sz;
            e->use_quat = sv->use_quat;
            e->qw = sv->qw; e->qx = sv->qx; e->qy = sv->qy; e->qz = sv->qz;
            e->spr_angle = sv->spr_angle; e->spr_sx = sv->spr_sx; e->spr_sy = sv->spr_sy;
            e->mat_dirty = true;
        }
        for (int s = 0; s < saved_cnt; s++) {
            vog_ent_mark_dirty(saved_tweens[s].handle);
        }
        for (int r = 0; r < reskinned_cnt; r++) {
            update_entity_skinning(reskinned[r]);
        }
    }
    if (g_vog_cfg.verbose && g_tris_rendered > 0) {
        static int rw_frames = 0;
        rw_frames++;
        if (rw_frames == 1 || rw_frames == 80) {
            fprintf(stderr, "[3D] --- RenderWorld #%d (tris=%d, level_fade_in=%.3f, level_started=%d) ---\n",
                    rw_frames, g_tris_rendered,
                    _vg_game ? _vg_game->level_fade_in : -1.0f, _vg_game ? _vg_game->level_started : -1);
            for (int32_t ci = 1; ci < MAX_ENTITIES; ci++) {
                if (g_entities[ci].used && g_entities[ci].kind == ENT_CAMERA) {
                    BBEntity *c = &g_entities[ci];
                    fprintf(stderr, "[3D] cam#%d pos=(%.2f,%.2f,%.2f) fwd=(%.2f,%.2f,%.2f) near=%.2f far=%.1f fog=%d(%.0f..%.0f)\n",
                            ci, c->world_mat[12], c->world_mat[13], c->world_mat[14],
                            c->world_mat[8], c->world_mat[9], c->world_mat[10],
                            c->cam_near, c->cam_far, c->cam_fog_mode, c->cam_fog_near, c->cam_fog_far);
                }
            }
            for (int32_t i = 1; i < MAX_ENTITIES; i++) {
                BBEntity *e = &g_entities[i];
                if (!e->used) continue;
                if (e->order != 0 || e->kind == ENT_TERRAIN) {
                    int t0 = e->tex[0];
                    if (!t0 && e->surf_count > 0 && g_surfaces[e->surfs[0]].has_brush) t0 = g_surfaces[e->surfs[0]].brush.tex[0];
                    fprintf(stderr, "[3D] ent#%d kind=%d vis=%d order=%d alpha=%.2f fx=%d pos=(%.1f,%.1f,%.1f) sc=(%.1f,%.1f,%.1f) surfs=%d t0=%d(gl=%u) t1=%d(gl=%u,b=%d)\n",
                            i, e->kind, e->visible ? 1 : 0, e->order, e->alpha, e->fx,
                            e->world_mat[12], e->world_mat[13], e->world_mat[14],
                            e->sx, e->sy, e->sz, e->surf_count,
                            t0, (t0 > 0 ? g_textures[t0].gl_id : 0u),
                            e->tex[1], (e->tex[1] > 0 ? g_textures[e->tex[1]].gl_id : 0u),
                            (e->tex[1] > 0 ? g_textures[e->tex[1]].blend : 0));
                }
            }
        }
    }
}

int32_t _ftrisrendered(void) { return g_tris_rendered; }
