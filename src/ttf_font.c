/* Pure-C11 TrueType Font Rasterizer (Flora.ttf) + Clean 8x16 Bitmap Fallback.
 * Zero FreeType / SDL2_ttf dependency; handles Latin-1 Portuguese glyphs cleanly.
 */
#include "vog_port.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

extern const char *vog_str_cstr(const BBStr *s);

/* ==========================================================================
 * Minimal TrueType Parser (cmap fmt 4/0, head, hhea, maxp, loca, hmtx, glyf)
 * ========================================================================== */

typedef struct TtfFace {
    uint8_t *data;
    size_t size;
    uint32_t off_cmap, off_head, off_hhea, off_maxp, off_loca, off_hmtx, off_glyf;
    int units_per_em;
    int ascent, descent;
    int num_glyphs;
    int num_hmetrics;
    int index_to_loc_fmt;
} TtfFace;

typedef struct TtfEdge {
    float x0, y0, x1, y1;
    int dir;
} TtfEdge;

typedef struct VogFont {
    bool used;
    int height;
    bool bold;
    bool use_ttf;
    int cached_ss;
    GlyphBmp glyphs[256];
} VogFont;

#define MAX_FONTS 32
static TtfFace g_flora_ttf;
static bool g_flora_loaded = false;
static VogFont g_fonts[MAX_FONTS];
static int32_t g_cur_font = 0;

static uint16_t be16(const uint8_t *p) { return (uint16_t)((p[0] << 8) | p[1]); }
static int16_t be16s(const uint8_t *p) { return (int16_t)be16(p); }
static uint32_t be32(const uint8_t *p) { return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) | ((uint32_t)p[2] << 8) | p[3]; }

static bool ttf_load_file(const char *path, TtfFace *f) {
    memset(f, 0, sizeof(*f));
    FILE *fp = fopen(path, "rb");
    if (!fp) return false;
    fseek(fp, 0, SEEK_END);
    long sz = ftell(fp);
    if (sz <= 64 || sz > 8 * 1024 * 1024) { fclose(fp); return false; }
    fseek(fp, 0, SEEK_SET);
    f->data = (uint8_t *)malloc((size_t)sz);
    if (!f->data || fread(f->data, 1, (size_t)sz, fp) != (size_t)sz) {
        free(f->data); f->data = NULL; fclose(fp); return false;
    }
    fclose(fp);
    f->size = (size_t)sz;

    int ntabs = be16(f->data + 4);
    for (int i = 0; i < ntabs && 12 + (size_t)(i + 1) * 16 <= f->size; i++) {
        const uint8_t *rec = f->data + 12 + i * 16;
        uint32_t off = be32(rec + 8);
        if (memcmp(rec, "cmap", 4) == 0) f->off_cmap = off;
        else if (memcmp(rec, "head", 4) == 0) f->off_head = off;
        else if (memcmp(rec, "hhea", 4) == 0) f->off_hhea = off;
        else if (memcmp(rec, "maxp", 4) == 0) f->off_maxp = off;
        else if (memcmp(rec, "loca", 4) == 0) f->off_loca = off;
        else if (memcmp(rec, "hmtx", 4) == 0) f->off_hmtx = off;
        else if (memcmp(rec, "glyf", 4) == 0) f->off_glyf = off;
    }
    if (!f->off_cmap || !f->off_head || !f->off_hhea || !f->off_maxp || !f->off_loca || !f->off_hmtx || !f->off_glyf) {
        free(f->data); f->data = NULL; return false;
    }
    f->units_per_em = be16(f->data + f->off_head + 18);
    f->index_to_loc_fmt = be16s(f->data + f->off_head + 50);
    f->ascent = be16s(f->data + f->off_hhea + 4);
    f->descent = be16s(f->data + f->off_hhea + 6);
    f->num_hmetrics = be16(f->data + f->off_hhea + 34);
    f->num_glyphs = be16(f->data + f->off_maxp + 4);
    return f->units_per_em > 0 && f->num_glyphs > 0;
}

static int ttf_find_glyph(const TtfFace *f, uint32_t cp) {
    const uint8_t *cm = f->data + f->off_cmap;
    int nsub = be16(cm + 2);
    uint32_t sub_off = 0;
    for (int i = 0; i < nsub; i++) {
        int pid = be16(cm + 4 + i * 8);
        int eid = be16(cm + 6 + i * 8);
        uint32_t off = be32(cm + 8 + i * 8);
        if ((pid == 3 && (eid == 1 || eid == 0)) || pid == 0) {
            sub_off = f->off_cmap + off;
            break;
        }
    }
    if (!sub_off || sub_off + 14 > f->size) return 0;
    int fmt = be16(f->data + sub_off);
    if (fmt == 4) {
        const uint8_t *s = f->data + sub_off;
        int segx2 = be16(s + 6);
        int segs = segx2 / 2;
        const uint8_t *endc = s + 14;
        const uint8_t *startc = endc + segx2 + 2;
        const uint8_t *id_delta = startc + segx2;
        const uint8_t *id_ro = id_delta + segx2;
        for (int i = 0; i < segs; i++) {
            uint16_t ec = be16(endc + i * 2);
            uint16_t sc = be16(startc + i * 2);
            if (cp >= sc && cp <= ec) {
                uint16_t ro = be16(id_ro + i * 2);
                int16_t delta = be16s(id_delta + i * 2);
                if (ro == 0) return (int)((cp + delta) & 0xFFFF);
                const uint8_t *gp = (id_ro + i * 2) + ro + (cp - sc) * 2;
                if ((size_t)(gp - f->data) + 2 <= f->size) {
                    uint16_t gid = be16(gp);
                    return gid ? (int)((gid + delta) & 0xFFFF) : 0;
                }
            }
        }
    } else if (fmt == 0 && cp < 256 && sub_off + 6 + cp < f->size) {
        return f->data[sub_off + 6 + cp];
    }
    return 0;
}

static int ttf_glyph_advance(const TtfFace *f, int gid) {
    if (gid < f->num_hmetrics) return be16(f->data + f->off_hmtx + (size_t)gid * 4);
    return be16(f->data + f->off_hmtx + (size_t)(f->num_hmetrics - 1) * 4);
}

typedef struct EdgeList {
    TtfEdge *e;
    int count, cap;
} EdgeList;

static void edge_push(EdgeList *el, float x0, float y0, float x1, float y1) {
    if (fabsf(y1 - y0) < 1e-4f) return;
    if (el->count >= el->cap) {
        el->cap = el->cap ? el->cap * 2 : 128;
        el->e = (TtfEdge *)realloc(el->e, (size_t)el->cap * sizeof(TtfEdge));
    }
    TtfEdge *ed = &el->e[el->count++];
    if (y0 < y1) { ed->x0 = x0; ed->y0 = y0; ed->x1 = x1; ed->y1 = y1; ed->dir = 1; }
    else         { ed->x0 = x1; ed->y0 = y1; ed->x1 = x0; ed->y1 = y0; ed->dir = -1; }
}

static void edge_quad(EdgeList *el, float x0, float y0, float cx, float cy, float x1, float y1) {
    const int steps = 10;
    float px = x0, py = y0;
    for (int i = 1; i <= steps; i++) {
        float t = (float)i / (float)steps;
        float it = 1.0f - t;
        float nx = it * it * x0 + 2.0f * it * t * cx + t * t * x1;
        float ny = it * it * y0 + 2.0f * it * t * cy + t * t * y1;
        edge_push(el, px, py, nx, ny);
        px = nx; py = ny;
    }
}

static void ttf_extract_edges(const TtfFace *f, int gid, float scale, float ox, float oy, EdgeList *el, int depth) {
    if (depth > 4 || gid < 0 || gid >= f->num_glyphs) return;
    uint32_t g0, g1;
    if (f->index_to_loc_fmt == 0) {
        g0 = (uint32_t)be16(f->data + f->off_loca + (size_t)gid * 2) * 2u;
        g1 = (uint32_t)be16(f->data + f->off_loca + (size_t)(gid + 1) * 2) * 2u;
    } else {
        g0 = be32(f->data + f->off_loca + (size_t)gid * 4);
        g1 = be32(f->data + f->off_loca + (size_t)(gid + 1) * 4);
    }
    if (g1 <= g0 || f->off_glyf + g1 > f->size) return;

    const uint8_t *g = f->data + f->off_glyf + g0;
    int ncont = be16s(g);
    if (ncont == 0) return;

    if (ncont < 0) {
        /* Compound glyph (e.g. Portuguese accented chars á, é, ã, ç!) */
        const uint8_t *p = g + 10;
        for (;;) {
            uint16_t flags = be16(p); p += 2;
            uint16_t sub_gid = be16(p); p += 2;
            float dx = 0, dy = 0;
            if (flags & 1) {
                int16_t a1 = be16s(p); int16_t a2 = be16s(p + 2); p += 4;
                if (flags & 2) { dx = (float)a1; dy = (float)a2; }
            } else {
                int8_t a1 = (int8_t)p[0]; int8_t a2 = (int8_t)p[1]; p += 2;
                if (flags & 2) { dx = (float)a1; dy = (float)a2; }
            }
            if (flags & 8) p += 2;
            else if (flags & 64) p += 4;
            else if (flags & 128) p += 8;
            ttf_extract_edges(f, sub_gid, scale, ox + dx * scale, oy - dy * scale, el, depth + 1);
            if (!(flags & 32)) break;
        }
        return;
    }

    const uint8_t *end_pts = g + 10;
    int npts = be16(end_pts + (ncont - 1) * 2) + 1;
    if (npts <= 0 || npts > 4096) return;
    int instr_len = be16(end_pts + ncont * 2);
    const uint8_t *p = end_pts + ncont * 2 + 2 + instr_len;

    uint8_t *flags = (uint8_t *)malloc((size_t)npts);
    float *xs = (float *)malloc((size_t)npts * sizeof(float));
    float *ys = (float *)malloc((size_t)npts * sizeof(float));

    for (int i = 0; i < npts; ) {
        uint8_t fl = *p++;
        flags[i++] = fl;
        if (fl & 8) {
            int rep = *p++;
            while (rep-- > 0 && i < npts) flags[i++] = fl;
        }
    }
    int cur_x = 0;
    for (int i = 0; i < npts; i++) {
        uint8_t fl = flags[i];
        if (fl & 2) cur_x += (fl & 16) ? (int)(*p++) : -(int)(*p++);
        else if (!(fl & 16)) { cur_x += be16s(p); p += 2; }
        xs[i] = ox + (float)cur_x * scale;
    }
    int cur_y = 0;
    for (int i = 0; i < npts; i++) {
        uint8_t fl = flags[i];
        if (fl & 4) cur_y += (fl & 32) ? (int)(*p++) : -(int)(*p++);
        else if (!(fl & 32)) { cur_y += be16s(p); p += 2; }
        ys[i] = oy - (float)cur_y * scale; /* Y down in screen pixels */
    }

    int start = 0;
    for (int c = 0; c < ncont; c++) {
        int end = be16(end_pts + c * 2);
        int cnt = end - start + 1;
        if (cnt >= 2) {
            /* Find starting on-curve point (or midpoint between first/last off-curve) */
            float sx, sy;
            int first_idx = start;
            if (flags[start] & 1) {
                sx = xs[start]; sy = ys[start];
                first_idx = start + 1;
            } else if (flags[end] & 1) {
                sx = xs[end]; sy = ys[end];
            } else {
                sx = 0.5f * (xs[start] + xs[end]);
                sy = 0.5f * (ys[start] + ys[end]);
            }
            float px = sx, py = sy;
            bool have_ctrl = false;
            float cx = 0, cy = 0;
            for (int k = 0; k < cnt; k++) {
                int idx = start + ((first_idx - start + k) % cnt);
                float x = xs[idx], y = ys[idx];
                bool on = (flags[idx] & 1) != 0;
                if (on) {
                    if (have_ctrl) { edge_quad(el, px, py, cx, cy, x, y); have_ctrl = false; }
                    else           { edge_push(el, px, py, x, y); }
                    px = x; py = y;
                } else {
                    if (have_ctrl) {
                        float mx = 0.5f * (cx + x), my = 0.5f * (cy + y);
                        edge_quad(el, px, py, cx, cy, mx, my);
                        px = mx; py = my;
                    }
                    cx = x; cy = y;
                    have_ctrl = true;
                }
            }
            if (have_ctrl) edge_quad(el, px, py, cx, cy, sx, sy);
            else           edge_push(el, px, py, sx, sy);
        }
        start = end + 1;
    }

    free(flags); free(xs); free(ys);
}

static int choose_font_ss(int height) {
    if (g_vog_cfg.headless || g_vog_cfg.low_spec) return 1;
    if (g_gl_caps.gl_active && g_gl_caps.max_tex_size < 1024) return 1;

    int dw = 0, dh = 0;
    vog_gfx_get_drawable_size(&dw, &dh);
    int gh = vog_gfx_height();
    int ox = 0, oy = 0;
    vog_gfx_get_origin(&ox, &oy);
    int logical_h = (oy > 0 && gh > 2 * oy) ? (gh - 2 * oy) : (gh > 0 ? gh : 600);
    float disp_scale = (dh > 0 && logical_h > 0) ? ((float)dh / (float)logical_h) : 2.0f;

    int ss = (int)ceilf(disp_scale);
    if (ss < 2) ss = 2;
    if (ss > 4) ss = 4;
    while (ss > 1 && height * ss > 96) ss--;
    return ss;
}

static void rasterize_ttf_glyph(const TtfFace *f, int height, int ss, bool bold, uint8_t ch, GlyphBmp *out) {
    out->cached = true;
    out->ss = (ss > 0) ? ss : 1;
    int gid = ttf_find_glyph(f, (uint32_t)ch);
    float em_h = (float)(f->ascent - f->descent > 0 ? (f->ascent - f->descent) : f->units_per_em);
    float logical_scale = (float)height / em_h;
    float scale = logical_scale * (float)out->ss;
    out->advance = (int)lrintf((float)ttf_glyph_advance(f, gid) * logical_scale);
    if (out->advance < 1) out->advance = height / 2;

    EdgeList el = {0};
    float baseline = (float)f->ascent * scale;
    ttf_extract_edges(f, gid, scale, 0.0f, baseline, &el, 0);
    if (el.count == 0) { free(el.e); return; }

    float minx = 1e9f, maxx = -1e9f, miny = 1e9f, maxy = -1e9f;
    for (int i = 0; i < el.count; i++) {
        if (el.e[i].x0 < minx) minx = el.e[i].x0;
        if (el.e[i].x1 < minx) minx = el.e[i].x1;
        if (el.e[i].x0 > maxx) maxx = el.e[i].x0;
        if (el.e[i].x1 > maxx) maxx = el.e[i].x1;
        if (el.e[i].y0 < miny) miny = el.e[i].y0;
        if (el.e[i].y1 < miny) miny = el.e[i].y1;
        if (el.e[i].y0 > maxy) maxy = el.e[i].y0;
        if (el.e[i].y1 > maxy) maxy = el.e[i].y1;
    }
    int bold_pad = bold ? ((out->ss >= 2) ? (out->ss / 2) : 1) : 0;
    int ix0 = (int)floorf(minx) - 1, ix1 = (int)ceilf(maxx) + 1 + bold_pad;
    int iy0 = (int)floorf(miny) - 1, iy1 = (int)ceilf(maxy) + 1;
    int bw = ix1 - ix0, bh = iy1 - iy0;
    if (bw <= 0 || bh <= 0 || bw > 384 || bh > 384) { free(el.e); return; }

    uint8_t *alpha = (uint8_t *)calloc((size_t)bw * (size_t)bh, 1);
    float *xs = (float *)malloc((size_t)(el.count + 4) * sizeof(float));
    int *dirs = (int *)malloc((size_t)(el.count + 4) * sizeof(int));

    /* 4x4 subpixel supersampled non-zero winding scanline rasterizer (ultra-crisp HD AA!) */
    int *acc = (int *)malloc((size_t)bw * sizeof(int));
    for (int py = 0; py < bh; py++) {
        memset(acc, 0, (size_t)bw * sizeof(int));
        for (int suby = 0; suby < 4; suby++) {
            float sy = (float)(iy0 + py) + ((float)suby + 0.5f) * 0.25f;
            int n = 0;
            for (int i = 0; i < el.count; i++) {
                TtfEdge *ed = &el.e[i];
                if (sy >= ed->y0 && sy < ed->y1) {
                    float t = (sy - ed->y0) / (ed->y1 - ed->y0);
                    xs[n] = ed->x0 + t * (ed->x1 - ed->x0);
                    dirs[n] = ed->dir;
                    n++;
                }
            }
            for (int a = 1; a < n; a++) {
                float vx = xs[a]; int vd = dirs[a];
                int b = a - 1;
                while (b >= 0 && xs[b] > vx) { xs[b + 1] = xs[b]; dirs[b + 1] = dirs[b]; b--; }
                xs[b + 1] = vx; dirs[b + 1] = vd;
            }
            for (int subx = 0; subx < 4; subx++) {
                float xbias = ((float)subx + 0.5f) * 0.25f;
                int wind = 0, ei = 0;
                for (int px = 0; px < bw; px++) {
                    float sx = (float)(ix0 + px) + xbias;
                    while (ei < n && xs[ei] <= sx) { wind += dirs[ei++]; }
                    if (wind != 0) acc[px] += 16;
                }
            }
        }
        for (int px = 0; px < bw; px++) {
            int v = acc[px];
            alpha[py * bw + px] = (uint8_t)(v > 255 ? 255 : v);
        }
    }
    free(acc);

    if (bold_pad > 0) {
        /* Subtle horizontal coverage dilation for authentic bold weight */
        for (int py = 0; py < bh; py++) {
            uint8_t *row = alpha + (size_t)py * (size_t)bw;
            for (int px = bw - 1; px >= 0; px--) {
                uint8_t m = row[px];
                for (int k = 1; k <= bold_pad && px - k >= 0; k++) {
                    if (row[px - k] > m) m = row[px - k];
                }
                row[px] = m;
            }
        }
    }

    free(xs); free(dirs); free(el.e);
    out->w = bw; out->h = bh;
    out->xoff = ix0; out->yoff = iy0;
    out->alpha = alpha;
}

/* ==========================================================================
 * Public Font API & Blitz3D Built-ins
 * ========================================================================== */

void vog_font_init(void) {
    memset(g_fonts, 0, sizeof(g_fonts));
    g_cur_font = 0;
    char path[1024];
    if (vog_resolve_path("gfx/Flora.ttf", path, sizeof(path), false)) {
        g_flora_loaded = ttf_load_file(path, &g_flora_ttf);
        if (g_flora_loaded && g_vog_cfg.verbose) {
            fprintf(stderr, "[Font] Loaded Flora.ttf (%d glyphs, upem=%d)\n", g_flora_ttf.num_glyphs, g_flora_ttf.units_per_em);
        }
    }
    /* Default font slot 0 (16px) */
    g_fonts[0].used = true;
    g_fonts[0].height = 16;
    g_fonts[0].use_ttf = g_flora_loaded;
}

void vog_font_shutdown(void) {
    for (int f = 0; f < MAX_FONTS; f++) {
        for (int c = 0; c < 256; c++) {
            free(g_fonts[f].glyphs[c].alpha);
            g_fonts[f].glyphs[c].alpha = NULL;
            g_fonts[f].glyphs[c].cached = false;
        }
    }
    free(g_flora_ttf.data);
    g_flora_ttf.data = NULL;
    g_flora_loaded = false;
}

const GlyphBmp *vog_font_get_glyph(int32_t font_h, uint8_t ch) {
    if (font_h < 0 || font_h >= MAX_FONTS || !g_fonts[font_h].used) font_h = 0;
    VogFont *vf = &g_fonts[font_h];
    int want_ss = choose_font_ss(vf->height);
    if (vf->cached_ss != 0 && vf->cached_ss != want_ss) {
        /* Display DPI changed (e.g. windowed <-> fullscreen): re-rasterize crisply at new DPI! */
        vog_gfx_on_font_freed(font_h);
        for (int c = 0; c < 256; c++) {
            free(vf->glyphs[c].alpha);
            memset(&vf->glyphs[c], 0, sizeof(GlyphBmp));
        }
        vf->cached_ss = 0;
    }
    if (vf->cached_ss == 0) vf->cached_ss = want_ss;

    GlyphBmp *gb = &vf->glyphs[ch];
    if (!gb->cached) {
        if (vf->use_ttf && g_flora_loaded) {
            rasterize_ttf_glyph(&g_flora_ttf, vf->height, vf->cached_ss, vf->bold, ch, gb);
        } else {
            gb->cached = true;
            gb->ss = 1;
            gb->advance = (vf->height * 5) / 8;
            if (gb->advance < 6) gb->advance = 6;
        }
    }
    return gb;
}

int32_t vog_font_current(void) { return g_cur_font; }

int32_t _floadfont(BBStr *fontname, int32_t height, int32_t bold, int32_t italic, int32_t underlined) {
    (void)italic; (void)underlined;
    __bbStrRelease(fontname);
    if (height <= 0) height = 16;
    for (int32_t i = 1; i < MAX_FONTS; i++) {
        if (!g_fonts[i].used) {
            memset(&g_fonts[i], 0, sizeof(VogFont));
            g_fonts[i].used = true;
            g_fonts[i].height = height;
            g_fonts[i].bold = (bold != 0);
            g_fonts[i].use_ttf = g_flora_loaded;
            return i;
        }
    }
    return 0;
}

void _ffreefont(int32_t font) {
    if (font <= 0 || font >= MAX_FONTS || !g_fonts[font].used) return;
    vog_gfx_on_font_freed(font);
    for (int c = 0; c < 256; c++) {
        free(g_fonts[font].glyphs[c].alpha);
        g_fonts[font].glyphs[c].alpha = NULL;
    }
    g_fonts[font].used = false;
    if (g_cur_font == font) g_cur_font = 0;
}

void _fsetfont(int32_t font) {
    if (font >= 0 && font < MAX_FONTS && g_fonts[font].used) {
        g_cur_font = font;
    }
}

int32_t _ffontheight(void) {
    int32_t f = (g_cur_font >= 0 && g_cur_font < MAX_FONTS && g_fonts[g_cur_font].used) ? g_cur_font : 0;
    return g_fonts[f].height;
}

int32_t _fstringwidth(BBStr *s) {
    int32_t w = 0;
    if (s && s->data) {
        for (int32_t i = 0; i < s->len; i++) {
            const GlyphBmp *gb = vog_font_get_glyph(g_cur_font, (uint8_t)s->data[i]);
            w += gb->advance;
        }
    }
    __bbStrRelease(s);
    return w;
}
