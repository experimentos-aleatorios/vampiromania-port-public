#ifndef VOG_SCENE_INT_H
#define VOG_SCENE_INT_H

#include "vog_port.h"
#include <GL/gl.h>

/* ==========================================================================
 * OpenGL 2.1 Compatibility Dynamic Extension Pointers (no GLEW/GLAD needed!)
 * ========================================================================== */

typedef void (APIENTRY *PFN_GLACTIVETEXTURE)(GLenum texture);
typedef void (APIENTRY *PFN_GLCLIENTACTIVETEXTURE)(GLenum texture);
typedef void (APIENTRY *PFN_GLGENBUFFERS)(GLsizei n, GLuint *buffers);
typedef void (APIENTRY *PFN_GLDELETEBUFFERS)(GLsizei n, const GLuint *buffers);
typedef void (APIENTRY *PFN_GLBINDBUFFER)(GLenum target, GLuint buffer);
typedef void (APIENTRY *PFN_GLBUFFERDATA)(GLenum target, ptrdiff_t size, const void *data, GLenum usage);
typedef GLuint (APIENTRY *PFN_GLCREATESHADER)(GLenum type);
typedef void (APIENTRY *PFN_GLDELETESHADER)(GLuint shader);
typedef void (APIENTRY *PFN_GLSHADERSOURCE)(GLuint shader, GLsizei count, const char *const *string, const GLint *length);
typedef void (APIENTRY *PFN_GLCOMPILESHADER)(GLuint shader);
typedef void (APIENTRY *PFN_GLGETSHADERIV)(GLuint shader, GLenum pname, GLint *params);
typedef GLuint (APIENTRY *PFN_GLCREATEPROGRAM)(void);
typedef void (APIENTRY *PFN_GLDELETEPROGRAM)(GLuint program);
typedef void (APIENTRY *PFN_GLATTACHSHADER)(GLuint program, GLuint shader);
typedef void (APIENTRY *PFN_GLLINKPROGRAM)(GLuint program);
typedef void (APIENTRY *PFN_GLGETPROGRAMIV)(GLuint program, GLenum pname, GLint *params);
typedef void (APIENTRY *PFN_GLUSEPROGRAM)(GLuint program);
typedef GLint (APIENTRY *PFN_GLGETUNIFORMLOCATION)(GLuint program, const char *name);
typedef void (APIENTRY *PFN_GLUNIFORM1I)(GLint location, GLint v0);
typedef void (APIENTRY *PFN_GLUNIFORM1F)(GLint location, GLfloat v0);
typedef void (APIENTRY *PFN_GLUNIFORM3F)(GLint location, GLfloat v0, GLfloat v1, GLfloat v2);

#ifndef GL_ARRAY_BUFFER
#define GL_ARRAY_BUFFER         0x8892
#endif
#ifndef GL_ELEMENT_ARRAY_BUFFER
#define GL_ELEMENT_ARRAY_BUFFER 0x8893
#endif
#ifndef GL_STATIC_DRAW
#define GL_STATIC_DRAW          0x88E4
#endif
#ifndef GL_FRAGMENT_SHADER
#define GL_FRAGMENT_SHADER      0x8B30
#endif
#ifndef GL_COMPILE_STATUS
#define GL_COMPILE_STATUS       0x8B81
#endif
#ifndef GL_LINK_STATUS
#define GL_LINK_STATUS          0x8B82
#endif

extern PFN_GLACTIVETEXTURE       g_glActiveTexture;
extern PFN_GLCLIENTACTIVETEXTURE g_glClientActiveTexture;
extern PFN_GLGENBUFFERS          g_glGenBuffers;
extern PFN_GLDELETEBUFFERS       g_glDeleteBuffers;
extern PFN_GLBINDBUFFER          g_glBindBuffer;
extern PFN_GLBUFFERDATA          g_glBufferData;
extern PFN_GLCREATESHADER        g_glCreateShader;
extern PFN_GLDELETESHADER        g_glDeleteShader;
extern PFN_GLSHADERSOURCE        g_glShaderSource;
extern PFN_GLCOMPILESHADER       g_glCompileShader;
extern PFN_GLGETSHADERIV         g_glGetShaderiv;
extern PFN_GLCREATEPROGRAM       g_glCreateProgram;
extern PFN_GLDELETEPROGRAM       g_glDeleteProgram;
extern PFN_GLATTACHSHADER        g_glAttachShader;
extern PFN_GLLINKPROGRAM         g_glLinkProgram;
extern PFN_GLGETPROGRAMIV        g_glGetProgramiv;
extern PFN_GLUSEPROGRAM          g_glUseProgram;
extern PFN_GLGETUNIFORMLOCATION  g_glGetUniformLocation;
extern PFN_GLUNIFORM1I           g_glUniform1i;
extern PFN_GLUNIFORM1F           g_glUniform1f;
extern PFN_GLUNIFORM3F           g_glUniform3f;

/* GL texture upload helper with automatic NPOT padding, GL_MAX_TEXTURE_SIZE downsampling,
 * and CPU box-filtered mipmaps (100% OpenGL 1.1+ compatible, zero glGenerateMipmap!). */
GLuint vog_gl_upload_texture(const uint8_t *rgba, int w, int h, int flags,
                             int *out_tex_w, int *out_tex_h, float *out_u_max, float *out_v_max);

/* ==========================================================================
 * Textures & Brushes (Blitz3D Texture / Brush Handles)
 * ========================================================================== */

#define MAX_TEXTURES 1024
#define MAX_BRUSHES  1024

typedef struct BBTexture {
    bool used;
    int refcount;
    bool user_freed;
    bool has_alpha;        /* any pixel alpha < 250 */
    bool has_binary_alpha; /* alpha is strictly cutout (0 or 255) */
    GLuint gl_id;
    GLuint hd_gl_id;       /* optional HD texture override (swappable live via F12 under --cheats) */
    bool hd_has_alpha;
    bool hd_has_binary_alpha;
    int orig_w, orig_h;
    int tex_w, tex_h;
    int flags;        /* Blitz3D flags: 1=color, 2=alpha, 4=masked, 8=mipmap, 16=clampU, 32=clampV */
    int blend;        /* 0=none, 1=alpha, 2=multiply(default), 3=add, 4=dot3, 5=mul2 */
    int coords;       /* 0 or 1 (UV set) */
    float scale_u, scale_v;
    float angle_deg;
    int frames;       /* for LoadAnimTexture */
    GLuint *frame_ids;
} BBTexture;

void vog_tex_retain(int32_t tex);
void vog_tex_release(int32_t tex);

typedef struct BBBrush {
    bool used;
    float r, g, b;    /* 0..255 Blitz3D range */
    float alpha;      /* 0..1 */
    float shininess;  /* 0..1 */
    int blend;        /* 1=alpha, 2=multiply, 3=add */
    int fx;           /* 1=fullbright, 2=vcolor, 4=flat, 8=nofog, 16=nocull */
    int32_t tex[8];
    int32_t tex_frame[8];
} BBBrush;

extern BBTexture g_textures[MAX_TEXTURES];
extern BBBrush   g_brushes[MAX_BRUSHES];

/* ==========================================================================
 * 3D Geometry: Vertices, Surfaces, Bones, Keyframes, Animation Sequences
 * ========================================================================== */

typedef struct BBVertex {
    float x, y, z;
    float nx, ny, nz;
    float r, g, b, a;  /* 0..1 */
    float u0, v0;
    float u1, v1;
    /* Bind pose for skeletal skinning */
    float bx, by, bz;
    float bnx, bny, bnz;
    int16_t bone_idx[4];
    float   bone_w[4];
    uint8_t bone_cnt;
} BBVertex;

typedef struct BBSurface {
    bool used;
    int32_t owner_entity;
    int32_t brush_id;
    bool has_brush;
    BBBrush brush;    /* Copied by value at CreateSurface so FreeBrush() never strips textures! */
    BBVertex *verts;
    int v_count, v_cap;
    uint32_t *indices; /* 3 per triangle */
    int i_count, i_cap;
    bool skinned;
    /* Optional OpenGL 1.5/2.1 static VBO/IBO cache (graceful client-array fallback) */
    GLuint vbo_v;
    GLuint vbo_i;
    bool vbo_dirty;
    bool dynamic_verts; /* set when VertexCoords/VertexTexCoords modifies an already-uploaded surface */
} BBSurface;

typedef struct BBKey {
    float frame;
    uint8_t flags; /* 1=pos, 2=scale, 4=rot */
    float px, py, pz;
    float sx, sy, sz;
    float qw, qx, qy, qz;
} BBKey;

typedef struct BBAnimSeq {
    float first_frame;
    float last_frame;
} BBAnimSeq;

#define MAX_TERRAIN_PATCHES 64

typedef struct BBTerrainPatch {
    int idx_offset;
    int idx_count;
    float aabb_min[3];
    float aabb_max[3];
} BBTerrainPatch;

typedef struct BBTerrain {
    int grid_size;     /* e.g. 64, 128, 256 */
    float *heights;    /* grid_size * grid_size in [0..1] */
    int32_t surface_id;
    int patch_count;
    BBTerrainPatch patches[MAX_TERRAIN_PATCHES];
    uint32_t *patch_indices;
    int patch_i_count;
    GLuint patch_ibo;
} BBTerrain;

/* ==========================================================================
 * 3D Entity Scene Graph Node (Camera / Light / Pivot / Mesh / Sprite / Mirror / Terrain)
 * ========================================================================== */

typedef enum BBEntityKind {
    ENT_NONE = 0,
    ENT_PIVOT,
    ENT_MESH,
    ENT_CAMERA,
    ENT_LIGHT,
    ENT_SPRITE,
    ENT_MIRROR,
    ENT_TERRAIN,
} BBEntityKind;

#define MAX_ENTITIES  8192
#define MAX_SURFACES  8192
#define MAX_ENT_SURFS 32
#define MAX_ANIM_SEQS 64
#define MAX_COL_HITS  16

typedef struct BBColHit {
    int32_t entity;
    float x, y, z;
    float nx, ny, nz;
} BBColHit;

typedef struct BBEntity {
    bool used;
    bool visible;
    BBEntityKind kind;
    char name[128];

    /* Hierarchy */
    int32_t parent;
    int32_t first_child;
    int32_t next_sibling;

    /* Local transform (Blitz3D LH Y-up, +Z forward, Euler degrees Pitch/Yaw/Roll) */
    float px, py, pz;
    float rx, ry, rz; /* pitch(X), yaw(Y), roll(Z) in degrees */
    float sx, sy, sz;
    /* Optional quaternion override from B3D KEYS animation */
    bool use_quat;
    float qw, qx, qy, qz;

    /* Previous world position for collision sweep (separate from CaptureWorld render tween!) */
    float prev_wx, prev_wy, prev_wz;
    float world_mat[16]; /* column-major 4x4 in Blitz3D LH space */
    bool mat_dirty;

    /* CaptureWorld / RenderWorld(tween) interpolation snapshot (local + world for reparenting) */
    bool capt_valid;
    int32_t capt_parent;
    float capt_px, capt_py, capt_pz;
    float capt_sx, capt_sy, capt_sz;
    float capt_qw, capt_qx, capt_qy, capt_qz;
    float capt_wx, capt_wy, capt_wz;
    float capt_wsx, capt_wsy, capt_wsz;
    float capt_wqw, capt_wqx, capt_wqy, capt_wqz;
    float capt_spr_angle, capt_spr_sx, capt_spr_sy;

    /* Appearance (overrides/multiplies brush) */
    float r, g, b;     /* 0..255 */
    float alpha;       /* 0..1 */
    float shininess;
    int blend;         /* 1=alpha, 2=mul, 3=add */
    int fx;            /* 1=fullbright, 2=vcolor, 4=flat, 8=nofog, 16=nocull, 32=forcealpha */
    int order;
    bool auto_fade;
    float fade_near, fade_far;
    int32_t tex[8];
    int32_t tex_frame[8];

    /* Mesh surfaces */
    int32_t surfs[MAX_ENT_SURFS];
    int surf_count;
    bool is_plane; /* created by CreatePlane(): rendered as camera-snapped subdivided grid */

    /* Sprite properties */
    float spr_sx, spr_sy;
    float spr_hx, spr_hy;
    float spr_angle;
    int spr_view_mode; /* 1=fixed(billboard), 2=free, 3=upright, 4=fixed-roll */

    /* Camera properties */
    float cam_cls_r, cam_cls_g, cam_cls_b;
    float cam_near, cam_far;
    float cam_zoom;
    int cam_fog_mode;
    float cam_fog_r, cam_fog_g, cam_fog_b;
    float cam_fog_near, cam_fog_far;

    /* Light properties */
    int light_type;    /* 1=directional, 2=point, 3=spot */
    float light_range;
    float light_inner, light_outer;

    /* Terrain */
    BBTerrain *terrain;

    /* Skeletal Animation (B3D) */
    bool is_bone;
    float inv_bind[16];
    BBKey *keys;
    int key_count, key_cap;
    float anim_len;
    float anim_fps;
    int anim_mode;      /* 0=stop, 1=loop, 2=pingpong, 3=oneshot (| 0x8000 while transitioning!) */
    float anim_speed;
    float anim_time;
    int anim_seq;
    float anim_first, anim_last;
    float trans_time, trans_speed;
    bool has_trans_pose;
    float trans_px, trans_py, trans_pz;
    float trans_sx, trans_sy, trans_sz;
    float trans_qw, trans_qx, trans_qy, trans_qz;
    BBAnimSeq seqs[MAX_ANIM_SEQS];
    int seq_count;
    int32_t *bone_list; /* root mesh stores flat list of bone entity handles */
    int bone_count;

    /* Collision & Picking */
    int32_t col_type;
    float col_rx, col_ry; /* ellipsoid radius (x/z, y) */
    float col_bx, col_by, col_bz, col_bw, col_bh, col_bd;
    bool has_col_box;
    int pick_mode;        /* 0=none, 1=sphere, 2=poly, 3=box */
    bool pick_obscurer;   /* EntityPickMode obscurer flag for EntityVisible */
    BBColHit col_hits[MAX_COL_HITS];
    int col_hit_count;

    /* Local AABB (computed from surfaces) */
    float aabb_min[3], aabb_max[3];
    bool aabb_valid;
} BBEntity;

extern BBEntity  g_entities[MAX_ENTITIES];
extern BBSurface g_surfaces[MAX_SURFACES];
extern int32_t   g_max_ent;
extern float     g_ambient_r, g_ambient_g, g_ambient_b;

/* Scene helpers shared across rt_scene.c, b3d_3ds_loader.c, rt_collision.c */
int vog_decal_clip_tri(const float p0[3], const float p1[3], const float p2[3],
                       const float center[3], const float u_axis[3], const float v_axis[3],
                       const float n_axis[3], float hx, float hy, float hz,
                       bool double_sided, float out_uv[][2], float out_pos[][3], float out_fade[],
                       int max_out);
int32_t vog_ent_alloc(BBEntityKind kind, int32_t parent);
int32_t vog_surf_alloc(int32_t owner_entity, int32_t brush_id);
bool vog_ent_effectively_visible(int32_t h);
void vog_ent_update_world_mat(int32_t h);
void vog_ent_set_world_mat(int32_t h, const float wmat[16]);
void vog_ent_mark_dirty(int32_t h);
void vog_ent_recompute_aabb(int32_t h);
void vog_mat4_mul(float out[16], const float a[16], const float b[16]);
bool vog_mat4_inv(float out[16], const float m[16]);
void vog_mat4_transform_pt(const float m[16], float x, float y, float z, float *ox, float *oy, float *oz);
void vog_mat4_transform_vec(const float m[16], float x, float y, float z, float *ox, float *oy, float *oz);

/* Loader entry points (b3d_3ds_loader.c) & LoaderMatrix (rt_gfx_gl.c) */
bool vog_get_loader_matrix(const char *ext, float m[9]);
int32_t vog_load_b3d(const char *path, int32_t parent, bool anim_hierarchy);
int32_t vog_load_3ds(const char *path, int32_t parent);
int32_t vog_load_terrain_png(const char *path, int32_t parent);

/* Collision & picking (rt_collision.c) */
void vog_collision_reset(void);
void vog_collision_step(void);
bool vog_ray_test_entity(int32_t i, float ox, float oy, float oz,
                         float dx, float dy, float dz, float radius,
                         float max_t, float *out_t,
                         float *onx, float *ony, float *onz);

#endif /* VOG_SCENE_INT_H */
