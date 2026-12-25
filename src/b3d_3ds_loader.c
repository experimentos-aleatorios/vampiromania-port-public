/* Native 3D Loaders: Blitz3D (.b3d), Autodesk 3DS (.3ds), and Heightmap Terrain (.png).
 * Supports all 10 B3D chunks used across all 119 game .b3d files:
 *   BB3D, TEXS, BRUS, NODE, MESH, VRTS, TRIS, ANIM, BONE, KEYS.
 */
#include "vog_scene_int.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

extern BBStr *vog_str_from_cstr(const char *cstr);

static uint8_t *slurp_file(const char *path, size_t *out_sz) {
    FILE *fp = fopen(path, "rb");
    if (!fp) return NULL;
    fseek(fp, 0, SEEK_END);
    long sz = ftell(fp);
    if (sz <= 0 || sz > 64 * 1024 * 1024) { fclose(fp); return NULL; }
    fseek(fp, 0, SEEK_SET);
    uint8_t *buf = (uint8_t *)malloc((size_t)sz);
    if (!buf || fread(buf, 1, (size_t)sz, fp) != (size_t)sz) { free(buf); fclose(fp); return NULL; }
    fclose(fp);
    *out_sz = (size_t)sz;
    return buf;
}

/* ==========================================================================
 * 1. Blitz3D (.b3d) Loader (Full Hierarchy, Brushes, Bones & Keyframes!)
 * ========================================================================== */

typedef struct B3dReader {
    const uint8_t *buf;
    size_t pos, end;
} B3dReader;

static int32_t b3d_i32(B3dReader *r) {
    if (r->pos + 4 > r->end) return 0;
    const uint8_t *p = r->buf + r->pos; r->pos += 4;
    return (int32_t)((uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24));
}

static float b3d_f32(B3dReader *r) {
    return bb_i2f_bits(b3d_i32(r));
}

static void b3d_cstr(B3dReader *r, char *out, size_t cap) {
    size_t n = 0;
    while (r->pos < r->end) {
        char c = (char)r->buf[r->pos++];
        if (c == '\0') break;
        if (n + 1 < cap) out[n++] = c;
    }
    out[n] = '\0';
}

static bool b3d_next_chunk(B3dReader *r, char tag[5], B3dReader *sub) {
    if (r->pos + 8 > r->end) return false;
    memcpy(tag, r->buf + r->pos, 4); tag[4] = '\0';
    uint32_t sz = (uint32_t)b3d_i32(&(B3dReader){r->buf, r->pos + 4, r->end});
    r->pos += 8;
    size_t ce = r->pos + sz;
    if (ce > r->end) ce = r->end;
    sub->buf = r->buf; sub->pos = r->pos; sub->end = ce;
    r->pos = ce;
    return true;
}

typedef struct B3dWeight {
    int vert_id;
    int bone_idx;
    float weight;
} B3dWeight;

typedef struct B3dCtx {
    char dir[1024];
    int32_t tex_handles[256];
    int tex_count;
    int32_t brush_handles[256];
    int brush_count;
    int32_t root_ent;
    int32_t mesh_ent;
    int32_t *bones;
    int bone_count, bone_cap;
    B3dWeight *weights;
    int weight_count, weight_cap;
    /* Shared VRTS pool of current MESH chunk */
    BBVertex *vrts;
    int vrt_count;
} B3dCtx;

static void b3d_resolve_tex_path(const char *model_dir, const char *tex_name, char *out, size_t cap) {
    /* Strip Windows drive/directory prefix and try model_dir + basename */
    const char *base = tex_name;
    for (const char *p = tex_name; *p; p++) {
        if (*p == '\\' || *p == '/') base = p + 1;
    }
    if (model_dir[0]) snprintf(out, cap, "%s/%s", model_dir, base);
    else snprintf(out, cap, "%s", base);
}

static void b3d_parse_mesh(B3dCtx *ctx, B3dReader *r, int32_t ent_h) {
    int32_t def_brush = b3d_i32(r);
    free(ctx->vrts); ctx->vrts = NULL; ctx->vrt_count = 0;
    bool had_normals = false;
    ctx->mesh_ent = ent_h;
    g_entities[ent_h].kind = ENT_MESH;

    char tag[5]; B3dReader sub;
    while (b3d_next_chunk(r, tag, &sub)) {
        if (strcmp(tag, "VRTS") == 0) {
            int flags = b3d_i32(&sub);
            if (flags & 1) had_normals = true;
            int tc_sets = b3d_i32(&sub);
            int tc_size = b3d_i32(&sub);
            int stride = 3 + ((flags & 1) ? 3 : 0) + ((flags & 2) ? 4 : 0) + tc_sets * tc_size;
            if (stride <= 0) continue;
            int count = (int)((sub.end - sub.pos) / (size_t)(stride * 4));
            ctx->vrts = (BBVertex *)calloc((size_t)(count > 0 ? count : 1), sizeof(BBVertex));
            ctx->vrt_count = count;
            for (int i = 0; i < count; i++) {
                BBVertex *v = &ctx->vrts[i];
                v->x = v->bx = b3d_f32(&sub);
                v->y = v->by = b3d_f32(&sub);
                v->z = v->bz = b3d_f32(&sub);
                v->nx = v->bnx = 0.0f; v->ny = v->bny = 1.0f; v->nz = v->bnz = 0.0f;
                v->r = v->g = v->b = v->a = 1.0f;
                if (flags & 1) {
                    v->nx = v->bnx = b3d_f32(&sub);
                    v->ny = v->bny = b3d_f32(&sub);
                    v->nz = v->bnz = b3d_f32(&sub);
                }
                if (flags & 2) {
                    v->r = b3d_f32(&sub);
                    v->g = b3d_f32(&sub);
                    v->b = b3d_f32(&sub);
                    v->a = b3d_f32(&sub);
                }
                for (int s = 0; s < tc_sets; s++) {
                    float u = (tc_size >= 1) ? b3d_f32(&sub) : 0.0f;
                    float vv = (tc_size >= 2) ? b3d_f32(&sub) : 0.0f;
                    for (int k = 2; k < tc_size; k++) (void)b3d_f32(&sub);
                    if (s == 0) { v->u0 = u; v->v0 = vv; }
                    else if (s == 1) { v->u1 = u; v->v1 = vv; }
                }
            }
        } else if (strcmp(tag, "TRIS") == 0 && ctx->vrts && ctx->vrt_count > 0) {
            int32_t b_id = b3d_i32(&sub);
            if (b_id < 0) b_id = def_brush;
            int32_t brush_h = (b_id >= 0 && b_id < ctx->brush_count) ? ctx->brush_handles[b_id] : 0;
            int32_t surf_h = vog_surf_alloc(ent_h, brush_h);
            if (!surf_h) continue;
            BBSurface *sf = &g_surfaces[surf_h];
            /* Copy full vertex pool so bone vertex IDs match directly! */
            sf->v_count = sf->v_cap = ctx->vrt_count;
            sf->verts = (BBVertex *)malloc((size_t)sf->v_count * sizeof(BBVertex));
            memcpy(sf->verts, ctx->vrts, (size_t)sf->v_count * sizeof(BBVertex));

            int ntris = (int)((sub.end - sub.pos) / 12);
            sf->i_cap = ntris * 3;
            sf->indices = (uint32_t *)malloc((size_t)(sf->i_cap > 0 ? sf->i_cap : 3) * sizeof(uint32_t));
            sf->i_count = 0;
            for (int t = 0; t < ntris; t++) {
                int v0 = b3d_i32(&sub), v1 = b3d_i32(&sub), v2 = b3d_i32(&sub);
                if (v0 >= 0 && v0 < sf->v_count && v1 >= 0 && v1 < sf->v_count && v2 >= 0 && v2 < sf->v_count) {
                    sf->indices[sf->i_count++] = (uint32_t)v0;
                    sf->indices[sf->i_count++] = (uint32_t)v1;
                    sf->indices[sf->i_count++] = (uint32_t)v2;
                }
            }
        }
    }
    if (!had_normals) _fupdatenormals(ent_h);
    vog_ent_recompute_aabb(ent_h);
}

static int32_t b3d_parse_node(B3dCtx *ctx, B3dReader *r, int32_t parent_h) {
    char name[128];
    b3d_cstr(r, name, sizeof(name));
    float px = b3d_f32(r), py = b3d_f32(r), pz = b3d_f32(r);
    float sx = b3d_f32(r), sy = b3d_f32(r), sz = b3d_f32(r);
    float qw = b3d_f32(r), qx = b3d_f32(r), qy = b3d_f32(r), qz = b3d_f32(r);

    int32_t h = vog_ent_alloc(ENT_PIVOT, parent_h);
    if (!h) return 0;
    if (ctx->root_ent == 0) ctx->root_ent = h;

    BBEntity *e = &g_entities[h];
    snprintf(e->name, sizeof(e->name), "%s", name);
    e->px = px; e->py = py; e->pz = pz;
    e->sx = sx; e->sy = sy; e->sz = sz;
    e->use_quat = true;
    e->qw = qw; e->qx = qx; e->qy = qy; e->qz = qz;
    vog_ent_mark_dirty(h);

    char tag[5]; B3dReader sub;
    while (b3d_next_chunk(r, tag, &sub)) {
        if (strcmp(tag, "MESH") == 0) {
            b3d_parse_mesh(ctx, &sub, h);
        } else if (strcmp(tag, "BONE") == 0) {
            e->is_bone = true;
            int bidx = ctx->bone_count++;
            if (ctx->bone_count > ctx->bone_cap) {
                ctx->bone_cap = ctx->bone_cap ? ctx->bone_cap * 2 : 32;
                ctx->bones = (int32_t *)realloc(ctx->bones, (size_t)ctx->bone_cap * sizeof(int32_t));
            }
            ctx->bones[bidx] = h;
            while (sub.pos + 8 <= sub.end) {
                int vid = b3d_i32(&sub);
                float w = b3d_f32(&sub);
                if (w > 1e-4f) {
                    if (ctx->weight_count >= ctx->weight_cap) {
                        ctx->weight_cap = ctx->weight_cap ? ctx->weight_cap * 2 : 512;
                        ctx->weights = (B3dWeight *)realloc(ctx->weights, (size_t)ctx->weight_cap * sizeof(B3dWeight));
                    }
                    ctx->weights[ctx->weight_count++] = (B3dWeight){vid, bidx, w};
                }
            }
        } else if (strcmp(tag, "KEYS") == 0) {
            int kflags = b3d_i32(&sub);
            while (sub.pos + 4 <= sub.end) {
                int frame = b3d_i32(&sub);
                BBKey key;
                memset(&key, 0, sizeof(key));
                key.frame = (float)frame;
                key.flags = (uint8_t)kflags;
                if (kflags & 1) { key.px = b3d_f32(&sub); key.py = b3d_f32(&sub); key.pz = b3d_f32(&sub); }
                if (kflags & 2) { key.sx = b3d_f32(&sub); key.sy = b3d_f32(&sub); key.sz = b3d_f32(&sub); }
                if (kflags & 4) { key.qw = b3d_f32(&sub); key.qx = b3d_f32(&sub); key.qy = b3d_f32(&sub); key.qz = b3d_f32(&sub); }
                if (e->key_count >= e->key_cap) {
                    e->key_cap = e->key_cap ? e->key_cap * 2 : 64;
                    e->keys = (BBKey *)realloc(e->keys, (size_t)e->key_cap * sizeof(BBKey));
                }
                e->keys[e->key_count++] = key;
            }
        } else if (strcmp(tag, "ANIM") == 0) {
            (void)b3d_i32(&sub); /* flags */
            int frames = b3d_i32(&sub);
            float fps = b3d_f32(&sub);
            e->anim_len = (float)(frames > 0 ? frames : 0);
            e->anim_fps = (fps > 0.0f) ? fps : 60.0f;
            if (ctx->root_ent > 0) {
                g_entities[ctx->root_ent].anim_len = e->anim_len;
                g_entities[ctx->root_ent].anim_fps = e->anim_fps;
            }
        } else if (strcmp(tag, "NODE") == 0) {
            b3d_parse_node(ctx, &sub, h);
        }
    }
    return h;
}

int32_t vog_load_b3d(const char *path, int32_t parent, bool anim_hierarchy) {
    (void)anim_hierarchy;
    size_t sz = 0;
    uint8_t *buf = slurp_file(path, &sz);
    if (!buf || sz < 12) { free(buf); return 0; }

    B3dCtx ctx;
    memset(&ctx, 0, sizeof(ctx));
    snprintf(ctx.dir, sizeof(ctx.dir), "%s", path);
    char *slash = strrchr(ctx.dir, '/');
    if (slash) *slash = '\0'; else ctx.dir[0] = '\0';

    B3dReader top = {buf, 0, sz};
    char tag[5]; B3dReader bb3d;
    if (!b3d_next_chunk(&top, tag, &bb3d) || strcmp(tag, "BB3D") != 0) {
        free(buf); return 0;
    }
    (void)b3d_i32(&bb3d); /* version */

    B3dReader sub;
    while (b3d_next_chunk(&bb3d, tag, &sub)) {
        if (strcmp(tag, "TEXS") == 0) {
            while (sub.pos < sub.end && ctx.tex_count < 256) {
                char tname[256]; b3d_cstr(&sub, tname, sizeof(tname));
                int tflags = b3d_i32(&sub);
                int tblend = b3d_i32(&sub);
                (void)b3d_f32(&sub); (void)b3d_f32(&sub); /* pos */
                float su = b3d_f32(&sub), sv = b3d_f32(&sub);
                float rot = b3d_f32(&sub);
                char tpath[1024];
                b3d_resolve_tex_path(ctx.dir, tname, tpath, sizeof(tpath));
                int32_t th = _floadtexture(vog_str_from_cstr(tpath), tflags ? tflags : 1);
                if (th > 0) {
                    _ftextureblend(th, tblend);
                    if (su != 0.0f && sv != 0.0f) _fscaletexture(th, su, sv);
                    if (rot != 0.0f) _frotatetexture(th, rot * 57.29578f);
                }
                ctx.tex_handles[ctx.tex_count++] = th;
            }
        } else if (strcmp(tag, "BRUS") == 0) {
            int n_texs = b3d_i32(&sub);
            while (sub.pos < sub.end && ctx.brush_count < 256) {
                char bname[128]; b3d_cstr(&sub, bname, sizeof(bname));
                float r = b3d_f32(&sub) * 255.0f;
                float g = b3d_f32(&sub) * 255.0f;
                float b = b3d_f32(&sub) * 255.0f;
                float a = b3d_f32(&sub);
                float shine = b3d_f32(&sub);
                int blend = b3d_i32(&sub);
                int fx = b3d_i32(&sub);
                int32_t bh = _fcreatebrush(r, g, b);
                if (bh > 0) {
                    _fbrushalpha(bh, a);
                    _fbrushshininess(bh, shine);
                    g_brushes[bh].blend = blend ? blend : 1;
                    g_brushes[bh].fx = fx;
                    for (int s = 0; s < n_texs; s++) {
                        int tid = b3d_i32(&sub);
                        if (s < 8 && tid >= 0 && tid < ctx.tex_count && ctx.tex_handles[tid] > 0) {
                            _fbrushtexture(bh, ctx.tex_handles[tid], 0, s);
                        }
                    }
                } else {
                    for (int s = 0; s < n_texs; s++) (void)b3d_i32(&sub);
                }
                ctx.brush_handles[ctx.brush_count++] = bh;
            }
        } else if (strcmp(tag, "NODE") == 0) {
            b3d_parse_node(&ctx, &sub, parent);
        }
    }

    /* Attach skeletal weights & inverse bind matrices if model has BONEs! */
    if (ctx.bone_count > 0 && ctx.mesh_ent > 0 && ctx.root_ent > 0) {
        BBEntity *root = &g_entities[ctx.root_ent];
        root->bone_list = ctx.bones;
        root->bone_count = ctx.bone_count;
        ctx.bones = NULL;

        /* Compute bind-pose inverse matrices relative to mesh_ent */
        float mesh_inv[16];
        vog_ent_update_world_mat(ctx.mesh_ent);
        vog_mat4_inv(mesh_inv, g_entities[ctx.mesh_ent].world_mat);
        for (int bi = 0; bi < root->bone_count; bi++) {
            int32_t bh = root->bone_list[bi];
            vog_ent_update_world_mat(bh);
            float rel[16];
            vog_mat4_mul(rel, mesh_inv, g_entities[bh].world_mat);
            vog_mat4_inv(g_entities[bh].inv_bind, rel);
        }

        /* Apply vertex weights to all surfaces of mesh_ent */
        BBEntity *me = &g_entities[ctx.mesh_ent];
        for (int s = 0; s < me->surf_count; s++) {
            BBSurface *sf = &g_surfaces[me->surfs[s]];
            sf->skinned = true;
            for (int wi = 0; wi < ctx.weight_count; wi++) {
                B3dWeight *bw = &ctx.weights[wi];
                if (bw->vert_id >= 0 && bw->vert_id < sf->v_count) {
                    BBVertex *v = &sf->verts[bw->vert_id];
                    if (v->bone_cnt < 4) {
                        v->bone_idx[v->bone_cnt] = (int16_t)bw->bone_idx;
                        v->bone_w[v->bone_cnt] = bw->weight;
                        v->bone_cnt++;
                    }
                }
            }
        }
    }

    for (int i = 0; i < ctx.brush_count; i++) {
        if (ctx.brush_handles[i] > 0) _ffreebrush(ctx.brush_handles[i]);
    }
    for (int i = 0; i < ctx.tex_count; i++) {
        if (ctx.tex_handles[i] > 0) _ffreetexture(ctx.tex_handles[i]);
    }
    free(ctx.bones);
    free(ctx.weights);
    free(ctx.vrts);
    free(buf);
    return ctx.root_ent;
}

/* ==========================================================================
 * 2. Autodesk 3DS (.3ds) Loader (flecha.3ds & moinho.3ds, respects LoaderMatrix!)
 * ========================================================================== */

static void load_3ds_commit_mesh(int32_t ent, const float *verts, int nverts,
                                 const float *uvs, int nuvs,
                                 const uint16_t *faces, int nfaces,
                                 const float lm[9], bool flip_wind) {
    if (!verts || !faces || nverts <= 0 || nfaces <= 0) return;
    int32_t sh = vog_surf_alloc(ent, 0);
    if (!sh) return;
    BBSurface *sf = &g_surfaces[sh];
    sf->v_count = sf->v_cap = nverts;
    sf->verts = (BBVertex *)calloc((size_t)nverts, sizeof(BBVertex));
    for (int i = 0; i < nverts; i++) {
        float vx = verts[i * 3 + 0], vy = verts[i * 3 + 1], vz = verts[i * 3 + 2];
        /* Blitz3D LoaderMatrix column basis: x*i + y*j + z*k (verified @ 0x100066c4) */
        sf->verts[i].x = sf->verts[i].bx = vx * lm[0] + vy * lm[3] + vz * lm[6];
        sf->verts[i].y = sf->verts[i].by = vx * lm[1] + vy * lm[4] + vz * lm[7];
        sf->verts[i].z = sf->verts[i].bz = vx * lm[2] + vy * lm[5] + vz * lm[8];
        sf->verts[i].r = sf->verts[i].g = sf->verts[i].b = sf->verts[i].a = 1.0f;
        if (uvs && i < nuvs) { sf->verts[i].u0 = uvs[i * 2 + 0]; sf->verts[i].v0 = 1.0f - uvs[i * 2 + 1]; }
    }
    sf->i_count = sf->i_cap = nfaces * 3;
    sf->indices = (uint32_t *)malloc((size_t)sf->i_count * sizeof(uint32_t));
    for (int i = 0; i < nfaces; i++) {
        sf->indices[i * 3 + 0] = faces[i * 3 + 0];
        sf->indices[i * 3 + 1] = flip_wind ? faces[i * 3 + 2] : faces[i * 3 + 1];
        sf->indices[i * 3 + 2] = flip_wind ? faces[i * 3 + 1] : faces[i * 3 + 2];
    }
}

int32_t vog_load_3ds(const char *path, int32_t parent) {
    size_t sz = 0;
    uint8_t *buf = slurp_file(path, &sz);
    if (!buf || sz < 16) { free(buf); return 0; }

    int32_t ent = vog_ent_alloc(ENT_MESH, parent);
    if (!ent) { free(buf); return 0; }

    float lm[9] = { 1,0,0, 0,0,1, 0,1,0 };
    vog_get_loader_matrix("3ds", lm);
    float det = lm[0] * (lm[4] * lm[8] - lm[5] * lm[7])
              - lm[3] * (lm[1] * lm[8] - lm[2] * lm[7])
              + lm[6] * (lm[1] * lm[5] - lm[2] * lm[4]);
    /* Exact Loader_3DS::load @ 0x1003376b: flip triangle winding when det(conv_tform.m) < 0! */
    bool flip_wind = (det < 0.0f);

    /* Recursive chunk walker for 0x4D4D -> 0x3D3D -> 0x4000 -> 0x4100 -> 0x4110/4120/4140 */
    size_t pos = 0;
    float *verts = NULL; int nverts = 0;
    float *uvs = NULL;   int nuvs = 0;
    uint16_t *faces = NULL; int nfaces = 0;

    /* Simple iterative chunk stack */
    size_t stack_end[16];
    int sp = 0;
    stack_end[sp++] = sz;

    while (pos + 6 <= sz) {
        while (sp > 1 && pos >= stack_end[sp - 1]) sp--;
        uint16_t cid = (uint16_t)(buf[pos] | (buf[pos + 1] << 8));
        uint32_t clen = (uint32_t)buf[pos + 2] | ((uint32_t)buf[pos + 3] << 8) | ((uint32_t)buf[pos + 4] << 16) | ((uint32_t)buf[pos + 5] << 24);
        if (clen < 6 || pos + clen > sz) break;
        size_t cstart = pos + 6;
        size_t cend = pos + clen;

        if (cid == 0x4D4D || cid == 0x3D3D || cid == 0x4100) {
            if (sp < 16) stack_end[sp++] = cend;
            pos = cstart;
            continue;
        } else if (cid == 0x4000) {
            /* Object block: commit previous object, skip cstr name, descend into children */
            load_3ds_commit_mesh(ent, verts, nverts, uvs, nuvs, faces, nfaces, lm, flip_wind);
            free(verts); free(uvs); free(faces);
            verts = NULL; uvs = NULL; faces = NULL; nverts = nuvs = nfaces = 0;
            size_t p = cstart;
            while (p < cend && buf[p] != 0) p++;
            if (p < cend) p++;
            if (sp < 16) stack_end[sp++] = cend;
            pos = p;
            continue;
        } else if (cid == 0x4110 && cstart + 2 <= cend) {
            nverts = buf[cstart] | (buf[cstart + 1] << 8);
            if (cstart + 2 + (size_t)nverts * 12 <= cend) {
                verts = (float *)malloc((size_t)nverts * 3 * sizeof(float));
                memcpy(verts, buf + cstart + 2, (size_t)nverts * 12);
            } else nverts = 0;
        } else if (cid == 0x4140 && cstart + 2 <= cend) {
            nuvs = buf[cstart] | (buf[cstart + 1] << 8);
            if (cstart + 2 + (size_t)nuvs * 8 <= cend) {
                uvs = (float *)malloc((size_t)nuvs * 2 * sizeof(float));
                memcpy(uvs, buf + cstart + 2, (size_t)nuvs * 8);
            } else nuvs = 0;
        } else if (cid == 0x4120 && cstart + 2 <= cend) {
            nfaces = buf[cstart] | (buf[cstart + 1] << 8);
            if (cstart + 2 + (size_t)nfaces * 8 <= cend) {
                faces = (uint16_t *)malloc((size_t)nfaces * 3 * sizeof(uint16_t));
                const uint8_t *fp = buf + cstart + 2;
                for (int i = 0; i < nfaces; i++) {
                    faces[i * 3 + 0] = (uint16_t)(fp[i * 8 + 0] | (fp[i * 8 + 1] << 8));
                    faces[i * 3 + 1] = (uint16_t)(fp[i * 8 + 2] | (fp[i * 8 + 3] << 8));
                    faces[i * 3 + 2] = (uint16_t)(fp[i * 8 + 4] | (fp[i * 8 + 5] << 8));
                }
            } else nfaces = 0;
        }
        pos = cend;
    }

    load_3ds_commit_mesh(ent, verts, nverts, uvs, nuvs, faces, nfaces, lm, flip_wind);

    free(verts); free(uvs); free(faces); free(buf);
    _fupdatenormals(ent);
    vog_ent_recompute_aabb(ent);
    return ent;
}

/* ==========================================================================
 * 3. PNG Heightmap Terrain Loader (LoadTerrain)
 * ========================================================================== */

int32_t vog_load_terrain_png(const char *path, int32_t parent) {
    int w = 0, h = 0;
    uint8_t *rgba = vog_img_load_rgba(path, &w, &h);
    if (!rgba || w < 2 || h < 2) { vog_img_free(rgba); return 0; }

    /* Cap terrain tessellation on low-spec / software GL to keep triangles nimble! */
    int gs = (w < h) ? w : h;
    int max_gs = (g_vog_cfg.low_spec || g_gl_caps.is_software) ? 65 : 129;
    int step = 1;
    while ((gs / step) > max_gs) step *= 2;
    int gw = (w + step - 1) / step;
    int gh = (h + step - 1) / step;

    int32_t ent = vog_ent_alloc(ENT_TERRAIN, parent);
    if (!ent) { vog_img_free(rgba); return 0; }
    int32_t sh = vog_surf_alloc(ent, 0);
    if (!sh) { vog_img_free(rgba); return ent; }

    BBTerrain *tr = (BBTerrain *)calloc(1, sizeof(BBTerrain));
    tr->grid_size = gw;
    tr->surface_id = sh;
    tr->heights = (float *)malloc((size_t)gw * (size_t)gh * sizeof(float));
    g_entities[ent].terrain = tr;

    BBSurface *sf = &g_surfaces[sh];
    sf->v_count = sf->v_cap = gw * gh;
    sf->verts = (BBVertex *)calloc((size_t)sf->v_count, sizeof(BBVertex));
    for (int gz = 0; gz < gh; gz++) {
        int sy = gz * step; if (sy >= h) sy = h - 1;
        /* Blitz3D terrain: X in [0..w], Z in [0..h], Y in [0..1] from heightmap */
        for (int gx = 0; gx < gw; gx++) {
            int sx = gx * step; if (sx >= w) sx = w - 1;
            float hv = (float)rgba[((size_t)(h - 1 - sy) * (size_t)w + (size_t)sx) * 4] / 255.0f;
            tr->heights[gz * gw + gx] = hv;
            BBVertex *v = &sf->verts[gz * gw + gx];
            v->x = v->bx = (float)sx;
            v->y = v->by = hv;
            v->z = v->bz = (float)sy;
            v->nx = v->bnx = 0.0f; v->ny = v->bny = 1.0f; v->nz = v->bnz = 0.0f;
            v->r = v->g = v->b = v->a = 1.0f;
            /* Blitz3D LoadTerrain UVs are in grid units [0..w, 0..h] so ScaleTexture(tex, 512, 512) maps 1:1! */
            v->u0 = v->u1 = (float)sx;
            v->v0 = v->v1 = (float)(h - 1 - sy);
        }
    }

    int quads = (gw - 1) * (gh - 1);
    sf->i_count = sf->i_cap = quads * 6;
    sf->indices = (uint32_t *)malloc((size_t)sf->i_count * sizeof(uint32_t));
    int ii = 0;
    for (int gz = 0; gz < gh - 1; gz++) {
        for (int gx = 0; gx < gw - 1; gx++) {
            uint32_t i00 = (uint32_t)(gz * gw + gx);
            uint32_t i10 = i00 + 1;
            uint32_t i01 = i00 + (uint32_t)gw;
            uint32_t i11 = i01 + 1;
            sf->indices[ii++] = i00; sf->indices[ii++] = i01; sf->indices[ii++] = i10;
            sf->indices[ii++] = i10; sf->indices[ii++] = i01; sf->indices[ii++] = i11;
        }
    }

    /* Build 8x8 spatial terrain patches for view-frustum culling (keeps sf->indices intact for collision!) */
    int qx = gw - 1, qz = gh - 1;
    int px_cnt = (qx >= 16) ? 8 : 1;
    int pz_cnt = (qz >= 16) ? 8 : 1;
    tr->patch_indices = (uint32_t *)malloc((size_t)sf->i_count * sizeof(uint32_t));
    tr->patch_i_count = 0;
    tr->patch_count = 0;
    for (int pz = 0; pz < pz_cnt; pz++) {
        int z0 = (pz * qz) / pz_cnt;
        int z1 = ((pz + 1) * qz) / pz_cnt;
        if (z1 <= z0) continue;
        for (int px = 0; px < px_cnt; px++) {
            int x0 = (px * qx) / px_cnt;
            int x1 = ((px + 1) * qx) / px_cnt;
            if (x1 <= x0 || tr->patch_count >= MAX_TERRAIN_PATCHES) continue;
            BBTerrainPatch *p = &tr->patches[tr->patch_count++];
            p->idx_offset = tr->patch_i_count;
            p->aabb_min[0] = p->aabb_min[1] = p->aabb_min[2] =  1e30f;
            p->aabb_max[0] = p->aabb_max[1] = p->aabb_max[2] = -1e30f;
            for (int gz = z0; gz <= z1; gz++) {
                for (int gx = x0; gx <= x1; gx++) {
                    const BBVertex *v = &sf->verts[gz * gw + gx];
                    if (v->x < p->aabb_min[0]) p->aabb_min[0] = v->x;
                    if (v->y < p->aabb_min[1]) p->aabb_min[1] = v->y;
                    if (v->z < p->aabb_min[2]) p->aabb_min[2] = v->z;
                    if (v->x > p->aabb_max[0]) p->aabb_max[0] = v->x;
                    if (v->y > p->aabb_max[1]) p->aabb_max[1] = v->y;
                    if (v->z > p->aabb_max[2]) p->aabb_max[2] = v->z;
                }
            }
            for (int gz = z0; gz < z1; gz++) {
                for (int gx = x0; gx < x1; gx++) {
                    uint32_t i00 = (uint32_t)(gz * gw + gx);
                    uint32_t i10 = i00 + 1;
                    uint32_t i01 = i00 + (uint32_t)gw;
                    uint32_t i11 = i01 + 1;
                    tr->patch_indices[tr->patch_i_count++] = i00;
                    tr->patch_indices[tr->patch_i_count++] = i01;
                    tr->patch_indices[tr->patch_i_count++] = i10;
                    tr->patch_indices[tr->patch_i_count++] = i10;
                    tr->patch_indices[tr->patch_i_count++] = i01;
                    tr->patch_indices[tr->patch_i_count++] = i11;
                }
            }
            p->idx_count = tr->patch_i_count - p->idx_offset;
        }
    }

    vog_img_free(rgba);
    _fupdatenormals(ent);
    vog_ent_recompute_aabb(ent);
    return ent;
}
