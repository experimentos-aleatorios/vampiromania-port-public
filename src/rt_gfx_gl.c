/* Compatibility-First OpenGL 2.1 Renderer, Hardware Capability Probing & 2D Blitz3D Layer.
 *
 * Designed specifically for maximum compatibility across older / low-end / integrated PCs
 * (Intel Bay Trail, Intel GMA/HD 2000-4000, older Radeon/GeForce, Mesa llvmpipe, VMs):
 *   - Targets OpenGL 2.1 Compatibility (runs down to OpenGL 1.4/2.0 without GLSL or VAOs!)
 *   - Probes GL_MAX_TEXTURE_SIZE, GL_MAX_TEXTURE_UNITS, GL_MAX_LIGHTS, GL_STENCIL_BITS, NPOT
 *   - Pads NPOT textures automatically when GPU lacks GL_ARB_texture_non_power_of_two
 *   - Downsamples oversized textures to min(GL_MAX_TEXTURE_SIZE, --max-tex)
 *   - Uses CPU box-filtered mipmaps instead of GL 3.0 glGenerateMipmap()
 *   - Supports full headless --smoke / --selftest mode with zero GPU/X11 requirement
 */
#include "vog_scene_int.h"

#include <SDL2/SDL.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

extern const char *vog_str_cstr(const BBStr *s);
extern BBStr *vog_str_from_cstr(const char *cstr);

PFN_GLACTIVETEXTURE       g_glActiveTexture = NULL;
PFN_GLCLIENTACTIVETEXTURE g_glClientActiveTexture = NULL;
PFN_GLGENBUFFERS          g_glGenBuffers = NULL;
PFN_GLDELETEBUFFERS       g_glDeleteBuffers = NULL;
PFN_GLBINDBUFFER          g_glBindBuffer = NULL;
PFN_GLBUFFERDATA          g_glBufferData = NULL;
PFN_GLCREATESHADER        g_glCreateShader = NULL;
PFN_GLDELETESHADER        g_glDeleteShader = NULL;
PFN_GLSHADERSOURCE        g_glShaderSource = NULL;
PFN_GLCOMPILESHADER       g_glCompileShader = NULL;
PFN_GLGETSHADERIV         g_glGetShaderiv = NULL;
PFN_GLCREATEPROGRAM       g_glCreateProgram = NULL;
PFN_GLDELETEPROGRAM       g_glDeleteProgram = NULL;
PFN_GLATTACHSHADER        g_glAttachShader = NULL;
PFN_GLLINKPROGRAM         g_glLinkProgram = NULL;
PFN_GLGETPROGRAMIV        g_glGetProgramiv = NULL;
PFN_GLUSEPROGRAM          g_glUseProgram = NULL;
PFN_GLGETUNIFORMLOCATION  g_glGetUniformLocation = NULL;
PFN_GLUNIFORM1I           g_glUniform1i = NULL;
PFN_GLUNIFORM1F           g_glUniform1f = NULL;
PFN_GLUNIFORM3F           g_glUniform3f = NULL;

/* ==========================================================================
 * Window, GL Context, 2D State & Images
 * ========================================================================== */

static SDL_Window *g_win = NULL;
static SDL_GLContext g_gl_ctx = NULL;
static int g_gfx_w = 800;
static int g_gfx_h = 600;
static int g_win_w = 800;
static int g_win_h = 600;
static int g_vp_x = 0, g_vp_y = 0, g_vp_w = 800, g_vp_h = 600;
static bool g_is_fullscreen = false;
static bool g_is_3d_mode = false;
static int g_saved_win_x = SDL_WINDOWPOS_CENTERED;
static int g_saved_win_y = SDL_WINDOWPOS_CENTERED;
static int g_saved_win_w = 800;
static int g_saved_win_h = 600;
static char g_app_title[128] = "Vampiromania - O Game";
static int g_flip_count = 0;

/* 2D drawing state */
static uint8_t g_col_r = 255, g_col_g = 255, g_col_b = 255;
static uint8_t g_cls_r = 0, g_cls_g = 0, g_cls_b = 0;
static int g_origin_x = 0, g_origin_y = 0;
static int32_t g_cur_buffer = 2; /* 1=front, 2=back */
static GLuint g_scratch_tex = 0;

/* 2D Blitz3D Images */
typedef struct BBImage {
    bool used;
    int w, h;
    int hx, hy; /* handle offset */
    uint8_t *rgba;
    GLuint gl_id_opaque;
    GLuint gl_id_masked;
    int tex_w, tex_h;
    float u_max, v_max;
    bool mask_set;
    uint8_t mask_r, mask_g, mask_b;
    bool from_grab;
    bool dirty_gl;
    /* Optional high-resolution / 16:9 widescreen override (keeps logical w,h intact!) */
    bool has_hd;
    int hd_w, hd_h;
    uint8_t *hd_rgba;
    GLuint hd_gl_id_opaque;
    GLuint hd_gl_id_masked;
    int hd_tex_w, hd_tex_h;
    float hd_u_max, hd_v_max;
    int grab_evx, grab_evy, grab_evw, grab_evh;
} BBImage;

static bool g_hd_wide_active = false;
static int  g_hd_evx = 0, g_hd_evy = 0, g_hd_evw = 0, g_hd_evh = 0;
static bool g_movie_bars_drawn_this_frame = false;
static int  g_outer_bars_need_clear = 0;

static void clear_outer_bars_black(int vx, int vy, int vw, int vh) {
    if (!g_gl_caps.gl_active) return;
    if (vx <= 0 && vx + vw >= g_win_w && vy <= 0 && vy + vh >= g_win_h) return;
    glEnable(GL_SCISSOR_TEST);
    glClearColor(0.0f, 0.0f, 0.0f, 1.0f);
    if (vx > 0) {
        glScissor(0, 0, vx, g_win_h);
        glClear(GL_COLOR_BUFFER_BIT);
    }
    if (vx + vw < g_win_w) {
        glScissor(vx + vw, 0, g_win_w - (vx + vw), g_win_h);
        glClear(GL_COLOR_BUFFER_BIT);
    }
    if (vy > 0) {
        glScissor(0, 0, g_win_w, vy);
        glClear(GL_COLOR_BUFFER_BIT);
    }
    if (vy + vh < g_win_h) {
        glScissor(0, vy + vh, g_win_w, g_win_h - (vy + vh));
        glClear(GL_COLOR_BUFFER_BIT);
    }
    glDisable(GL_SCISSOR_TEST);
}

#define MAX_IMAGES 1024
static BBImage g_images[MAX_IMAGES];

static int next_pow2(int v) {
    int p = 1;
    while (p < v && p < 8192) p <<= 1;
    return p;
}

static bool has_gl_extension(const char *ext) {
    const char *exts = (const char *)glGetString(GL_EXTENSIONS);
    if (!exts || !ext) return false;
    size_t elen = strlen(ext);
    const char *p = exts;
    while ((p = strstr(p, ext)) != NULL) {
        if ((p == exts || p[-1] == ' ') && (p[elen] == '\0' || p[elen] == ' ')) return true;
        p += elen;
    }
    return false;
}

static void gl_probe_caps(void) {
    memset(&g_gl_caps, 0, sizeof(g_gl_caps));
    g_gl_caps.max_tex_size = 1024;
    g_gl_caps.max_tex_units = 1;
    g_gl_caps.max_lights = 8;
    if (g_vog_cfg.headless || !g_gl_ctx) return;

    const char *vend = (const char *)glGetString(GL_VENDOR);
    const char *rend = (const char *)glGetString(GL_RENDERER);
    const char *vers = (const char *)glGetString(GL_VERSION);
    snprintf(g_gl_caps.vendor, sizeof(g_gl_caps.vendor), "%s", vend ? vend : "unknown");
    snprintf(g_gl_caps.renderer, sizeof(g_gl_caps.renderer), "%s", rend ? rend : "unknown");
    snprintf(g_gl_caps.version, sizeof(g_gl_caps.version), "%s", vers ? vers : "1.1");
    if (vers) sscanf(vers, "%d.%d", &g_gl_caps.gl_major, &g_gl_caps.gl_minor);

    GLint v = 0;
    glGetIntegerv(GL_MAX_TEXTURE_SIZE, &v);
    g_gl_caps.max_tex_size = (v >= 256) ? (int)v : 512;
    if (g_vog_cfg.max_tex_size > 0 && g_vog_cfg.max_tex_size < g_gl_caps.max_tex_size) {
        g_gl_caps.max_tex_size = g_vog_cfg.max_tex_size;
    }
    v = 1;
    glGetIntegerv(GL_MAX_TEXTURE_UNITS, &v);
    g_gl_caps.max_tex_units = (v >= 1) ? (int)v : 1;
    v = 8;
    glGetIntegerv(GL_MAX_LIGHTS, &v);
    g_gl_caps.max_lights = (v >= 1) ? (int)v : 8;
    v = 0;
    glGetIntegerv(GL_STENCIL_BITS, &v);
    g_gl_caps.stencil_bits = (int)v;

    g_gl_caps.has_npot = (g_gl_caps.gl_major >= 2) || has_gl_extension("GL_ARB_texture_non_power_of_two");
    g_gl_caps.has_clamp_to_edge = (g_gl_caps.gl_major > 1 || g_gl_caps.gl_minor >= 2) || has_gl_extension("GL_EXT_texture_edge_clamp");
    g_gl_caps.max_anisotropy = 1.0f;
    if (has_gl_extension("GL_EXT_texture_filter_anisotropic")) {
        GLfloat ma = 1.0f;
        glGetFloatv(0x84FF /* GL_MAX_TEXTURE_MAX_ANISOTROPY_EXT */, &ma);
        if (ma > 1.0f) g_gl_caps.max_anisotropy = (float)ma;
    }
    g_gl_caps.is_software = (strstr(g_gl_caps.renderer, "llvmpipe") != NULL ||
                             strstr(g_gl_caps.renderer, "softpipe") != NULL ||
                             strstr(g_gl_caps.renderer, "SwiftShader") != NULL);

    /* Load optional multitexture entry points dynamically (safe on GL 1.3+) */
    g_glActiveTexture = (PFN_GLACTIVETEXTURE)SDL_GL_GetProcAddress("glActiveTexture");
    if (!g_glActiveTexture) g_glActiveTexture = (PFN_GLACTIVETEXTURE)SDL_GL_GetProcAddress("glActiveTextureARB");
    g_glClientActiveTexture = (PFN_GLCLIENTACTIVETEXTURE)SDL_GL_GetProcAddress("glClientActiveTexture");
    if (!g_glClientActiveTexture) g_glClientActiveTexture = (PFN_GLCLIENTACTIVETEXTURE)SDL_GL_GetProcAddress("glClientActiveTextureARB");
    g_gl_caps.has_multitex = (g_glActiveTexture != NULL && g_glClientActiveTexture != NULL && g_gl_caps.max_tex_units >= 2);

    /* Load optional OpenGL 1.5 / ARB VBO entry points (graceful fallback to client arrays!) */
    g_glGenBuffers = (PFN_GLGENBUFFERS)SDL_GL_GetProcAddress("glGenBuffers");
    if (!g_glGenBuffers) g_glGenBuffers = (PFN_GLGENBUFFERS)SDL_GL_GetProcAddress("glGenBuffersARB");
    g_glDeleteBuffers = (PFN_GLDELETEBUFFERS)SDL_GL_GetProcAddress("glDeleteBuffers");
    if (!g_glDeleteBuffers) g_glDeleteBuffers = (PFN_GLDELETEBUFFERS)SDL_GL_GetProcAddress("glDeleteBuffersARB");
    g_glBindBuffer = (PFN_GLBINDBUFFER)SDL_GL_GetProcAddress("glBindBuffer");
    if (!g_glBindBuffer) g_glBindBuffer = (PFN_GLBINDBUFFER)SDL_GL_GetProcAddress("glBindBufferARB");
    g_glBufferData = (PFN_GLBUFFERDATA)SDL_GL_GetProcAddress("glBufferData");
    if (!g_glBufferData) g_glBufferData = (PFN_GLBUFFERDATA)SDL_GL_GetProcAddress("glBufferDataARB");
    g_gl_caps.has_vbo = (g_glGenBuffers != NULL && g_glDeleteBuffers != NULL &&
                         g_glBindBuffer != NULL && g_glBufferData != NULL);

    /* Load optional OpenGL 2.0 GLSL entry points for exact per-pixel linear fog
     * (automatic fallback to fixed-function fog on pre-GL 2.0 GPUs). */
    if (g_gl_caps.gl_major >= 2) {
        g_glCreateShader       = (PFN_GLCREATESHADER)SDL_GL_GetProcAddress("glCreateShader");
        g_glDeleteShader       = (PFN_GLDELETESHADER)SDL_GL_GetProcAddress("glDeleteShader");
        g_glShaderSource       = (PFN_GLSHADERSOURCE)SDL_GL_GetProcAddress("glShaderSource");
        g_glCompileShader      = (PFN_GLCOMPILESHADER)SDL_GL_GetProcAddress("glCompileShader");
        g_glGetShaderiv        = (PFN_GLGETSHADERIV)SDL_GL_GetProcAddress("glGetShaderiv");
        g_glCreateProgram      = (PFN_GLCREATEPROGRAM)SDL_GL_GetProcAddress("glCreateProgram");
        g_glDeleteProgram      = (PFN_GLDELETEPROGRAM)SDL_GL_GetProcAddress("glDeleteProgram");
        g_glAttachShader       = (PFN_GLATTACHSHADER)SDL_GL_GetProcAddress("glAttachShader");
        g_glLinkProgram        = (PFN_GLLINKPROGRAM)SDL_GL_GetProcAddress("glLinkProgram");
        g_glGetProgramiv       = (PFN_GLGETPROGRAMIV)SDL_GL_GetProcAddress("glGetProgramiv");
        g_glUseProgram         = (PFN_GLUSEPROGRAM)SDL_GL_GetProcAddress("glUseProgram");
        g_glGetUniformLocation = (PFN_GLGETUNIFORMLOCATION)SDL_GL_GetProcAddress("glGetUniformLocation");
        g_glUniform1i          = (PFN_GLUNIFORM1I)SDL_GL_GetProcAddress("glUniform1i");
        g_glUniform1f          = (PFN_GLUNIFORM1F)SDL_GL_GetProcAddress("glUniform1f");
        g_glUniform3f          = (PFN_GLUNIFORM3F)SDL_GL_GetProcAddress("glUniform3f");
        g_gl_caps.has_glsl = (g_glCreateShader && g_glDeleteShader && g_glShaderSource &&
                              g_glCompileShader && g_glGetShaderiv && g_glCreateProgram &&
                              g_glDeleteProgram && g_glAttachShader && g_glLinkProgram &&
                              g_glGetProgramiv && g_glUseProgram && g_glGetUniformLocation &&
                              g_glUniform1i && g_glUniform1f && g_glUniform3f);
    }
    g_gl_caps.gl_active = true;

    /* Automatically adapt conservative settings on software renderers or very old GPUs */
    if (g_gl_caps.is_software && g_vog_cfg.max_tex_size == 0) {
        g_gl_caps.max_tex_size = 512;
        g_vog_cfg.no_mirrors = true;
    }

    fprintf(stderr, "[GL] %s | %s | OpenGL %s (max_tex=%d, units=%d, lights=%d, stencil=%d, npot=%d, multitex=%d, vbo=%d, glsl=%d%s)\n",
            g_gl_caps.vendor, g_gl_caps.renderer, g_gl_caps.version,
            g_gl_caps.max_tex_size, g_gl_caps.max_tex_units, g_gl_caps.max_lights,
            g_gl_caps.stencil_bits, g_gl_caps.has_npot ? 1 : 0, g_gl_caps.has_multitex ? 1 : 0,
            g_gl_caps.has_vbo ? 1 : 0, g_gl_caps.has_glsl ? 1 : 0,
            g_gl_caps.is_software ? ", software-adapted" : "");
}

/* Bleed nearby visible RGB into A==0 transparent pixels (keeping A==0 intact)
 * so GL_LINEAR edge filtering never pulls white/magenta garbage from transparent
 * backgrounds (e.g. gfx\fire.png & gfx\glasspiece.png have (255,255,255,0) corners). */
static void rgba_bleed_transparent_rgb(uint8_t *rgba, int w, int h) {
    bool has_zero = false, has_vis = false;
    size_t n = (size_t)w * (size_t)h;
    for (size_t i = 0; i < n; i++) {
        uint8_t a = rgba[i * 4 + 3];
        if (a == 0) has_zero = true;
        else        has_vis = true;
    }
    if (!has_zero || !has_vis) return;

    uint8_t *tmp = (uint8_t *)malloc(n * 4);
    uint8_t *known = (uint8_t *)malloc(n);
    uint8_t *known_next = (uint8_t *)malloc(n);
    if (!tmp || !known || !known_next) { free(tmp); free(known); free(known_next); return; }
    for (size_t i = 0; i < n; i++) known[i] = (rgba[i * 4 + 3] > 0) ? 1 : 0;

    /* Two dilation passes cover both level-0 bilinear border and 2x2 mip footprints */
    for (int pass = 0; pass < 2; pass++) {
        memcpy(tmp, rgba, n * 4);
        memcpy(known_next, known, n);
        for (int y = 0; y < h; y++) {
            int y0 = (y > 0) ? y - 1 : 0;
            int y1 = (y + 1 < h) ? y + 1 : h - 1;
            for (int x = 0; x < w; x++) {
                size_t pix = (size_t)y * (size_t)w + (size_t)x;
                if (known[pix]) continue;
                int x0 = (x > 0) ? x - 1 : 0;
                int x1 = (x + 1 < w) ? x + 1 : w - 1;
                unsigned sr = 0, sg = 0, sb = 0, sw = 0;
                for (int ny = y0; ny <= y1; ny++) {
                    for (int nx = x0; nx <= x1; nx++) {
                        size_t npix = (size_t)ny * (size_t)w + (size_t)nx;
                        if (!known[npix]) continue;
                        const uint8_t *np = rgba + npix * 4;
                        unsigned wgt = np[3] > 0 ? (unsigned)np[3] : 1u;
                        sr += (unsigned)np[0] * wgt;
                        sg += (unsigned)np[1] * wgt;
                        sb += (unsigned)np[2] * wgt;
                        sw += wgt;
                    }
                }
                if (sw > 0) {
                    tmp[pix * 4 + 0] = (uint8_t)((sr + sw / 2u) / sw);
                    tmp[pix * 4 + 1] = (uint8_t)((sg + sw / 2u) / sw);
                    tmp[pix * 4 + 2] = (uint8_t)((sb + sw / 2u) / sw);
                    known_next[pix] = 1;
                }
            }
        }
        memcpy(rgba, tmp, n * 4);
        memcpy(known, known_next, n);
    }
    free(tmp);
    free(known);
    free(known_next);
}

/* Downsample RGBA buffer by ~2x (exact OpenGL NPOT floor(w/2) x floor(h/2) dimensions,
 * alpha-weighted area/box filter) for safe max-tex capping & crisp NPOT CPU mipmaps.
 * Weighting RGB by pixel alpha prevents A==0 transparent background colors (such as pure white
 * (255,255,255,0) in fire.png/glasspiece.png) from polluting mipmap edges with bright halos! */
static uint8_t *rgba_downsample_2x(const uint8_t *src, int sw, int sh, int *ow, int *oh) {
    int dw = sw > 1 ? sw / 2 : 1;
    int dh = sh > 1 ? sh / 2 : 1;
    uint8_t *dst = (uint8_t *)malloc((size_t)dw * (size_t)dh * 4);
    bool exact_2x = (sw == dw * 2) && (sh == dh * 2);
    if (exact_2x) {
        for (int y = 0; y < dh; y++) {
            int sy0 = y * 2, sy1 = sy0 + 1;
            for (int x = 0; x < dw; x++) {
                int sx0 = x * 2, sx1 = sx0 + 1;
                const uint8_t *p00 = src + ((size_t)sy0 * (size_t)sw + (size_t)sx0) * 4;
                const uint8_t *p10 = src + ((size_t)sy0 * (size_t)sw + (size_t)sx1) * 4;
                const uint8_t *p01 = src + ((size_t)sy1 * (size_t)sw + (size_t)sx0) * 4;
                const uint8_t *p11 = src + ((size_t)sy1 * (size_t)sw + (size_t)sx1) * 4;
                uint8_t *d = dst + ((size_t)y * (size_t)dw + (size_t)x) * 4;
                unsigned a0 = p00[3], a1 = p10[3], a2 = p01[3], a3 = p11[3];
                unsigned asum = a0 + a1 + a2 + a3;
                d[3] = (uint8_t)((asum + 2u) >> 2);
                if (asum > 0) {
                    for (int c = 0; c < 3; c++) {
                        unsigned wsum = (unsigned)p00[c] * a0 + (unsigned)p10[c] * a1 +
                                        (unsigned)p01[c] * a2 + (unsigned)p11[c] * a3;
                        d[c] = (uint8_t)((wsum + asum / 2u) / asum);
                    }
                } else {
                    for (int c = 0; c < 3; c++) {
                        d[c] = (uint8_t)(((unsigned)p00[c] + p10[c] + p01[c] + p11[c] + 2u) >> 2);
                    }
                }
            }
        }
    } else {
        /* Exact fractional area filter for odd NPOT mip levels (zero edge shift or skipped texels) */
        double scale_x = (double)sw / (double)dw;
        double scale_y = (double)sh / (double)dh;
        for (int y = 0; y < dh; y++) {
            double fy0 = (double)y * scale_y;
            double fy1 = (double)(y + 1) * scale_y;
            int iy0 = (int)floor(fy0);
            int iy1 = (int)ceil(fy1);
            if (iy1 > sh) iy1 = sh;
            for (int x = 0; x < dw; x++) {
                double fx0 = (double)x * scale_x;
                double fx1 = (double)(x + 1) * scale_x;
                int ix0 = (int)floor(fx0);
                int ix1 = (int)ceil(fx1);
                if (ix1 > sw) ix1 = sw;
                double wa_sum = 0.0, w_sum = 0.0;
                double r_sum = 0.0, g_sum = 0.0, b_sum = 0.0;
                double r_raw = 0.0, g_raw = 0.0, b_raw = 0.0;
                for (int sy = iy0; sy < iy1; sy++) {
                    double wy = (fmin((double)(sy + 1), fy1) - fmax((double)sy, fy0));
                    if (wy <= 0.0) continue;
                    for (int sx = ix0; sx < ix1; sx++) {
                        double wx = (fmin((double)(sx + 1), fx1) - fmax((double)sx, fx0));
                        if (wx <= 0.0) continue;
                        double wgt = wx * wy;
                        const uint8_t *p = src + ((size_t)sy * (size_t)sw + (size_t)sx) * 4;
                        double a = (double)p[3];
                        double wa = wgt * a;
                        w_sum += wgt;
                        wa_sum += wa;
                        r_sum += (double)p[0] * wa;
                        g_sum += (double)p[1] * wa;
                        b_sum += (double)p[2] * wa;
                        r_raw += (double)p[0] * wgt;
                        g_raw += (double)p[1] * wgt;
                        b_raw += (double)p[2] * wgt;
                    }
                }
                uint8_t *d = dst + ((size_t)y * (size_t)dw + (size_t)x) * 4;
                if (w_sum > 0.0) {
                    int a_out = (int)lrint(wa_sum / w_sum);
                    d[3] = (uint8_t)(a_out < 0 ? 0 : (a_out > 255 ? 255 : a_out));
                    if (wa_sum > 1e-6) {
                        int ro = (int)lrint(r_sum / wa_sum);
                        int go = (int)lrint(g_sum / wa_sum);
                        int bo = (int)lrint(b_sum / wa_sum);
                        d[0] = (uint8_t)(ro < 0 ? 0 : (ro > 255 ? 255 : ro));
                        d[1] = (uint8_t)(go < 0 ? 0 : (go > 255 ? 255 : go));
                        d[2] = (uint8_t)(bo < 0 ? 0 : (bo > 255 ? 255 : bo));
                    } else {
                        int ro = (int)lrint(r_raw / w_sum);
                        int go = (int)lrint(g_raw / w_sum);
                        int bo = (int)lrint(b_raw / w_sum);
                        d[0] = (uint8_t)(ro < 0 ? 0 : (ro > 255 ? 255 : ro));
                        d[1] = (uint8_t)(go < 0 ? 0 : (go > 255 ? 255 : go));
                        d[2] = (uint8_t)(bo < 0 ? 0 : (bo > 255 ? 255 : bo));
                    }
                } else {
                    d[0] = d[1] = d[2] = d[3] = 0;
                }
            }
        }
    }
    *ow = dw;
    *oh = dh;
    return dst;
}

GLuint vog_gl_upload_texture(const uint8_t *rgba, int w, int h, int flags,
                             int *out_tex_w, int *out_tex_h, float *out_u_max, float *out_v_max) {
    if (out_tex_w) *out_tex_w = w;
    if (out_tex_h) *out_tex_h = h;
    if (out_u_max) *out_u_max = 1.0f;
    if (out_v_max) *out_v_max = 1.0f;
    if (!g_gl_caps.gl_active || !rgba || w <= 0 || h <= 0) return 0;

    /* Copy so we can safely downsample or pad to POT when needed */
    int cw = w, ch = h;
    uint8_t *cur = (uint8_t *)malloc((size_t)cw * (size_t)ch * 4);
    memcpy(cur, rgba, (size_t)cw * (size_t)ch * 4);

    /* Eliminate transparent-border RGB bleeding (e.g. white (255,255,255,0) corners on fire.png) */
    if (flags & (2 | 4)) {
        rgba_bleed_transparent_rgb(cur, cw, ch);
    }

    /* Respect hardware GL_MAX_TEXTURE_SIZE (and --low-spec / --max-tex!) */
    int cap = g_gl_caps.max_tex_size > 0 ? g_gl_caps.max_tex_size : 1024;
    while (cw > cap || ch > cap) {
        int nw, nh;
        uint8_t *down = rgba_downsample_2x(cur, cw, ch, &nw, &nh);
        free(cur);
        cur = down; cw = nw; ch = nh;
    }

    int tw = cw, th = ch;
    float u_max = 1.0f, v_max = 1.0f;
    bool need_pot = (!g_gl_caps.has_npot) && ((cw & (cw - 1)) != 0 || (ch & (ch - 1)) != 0);
    if (need_pot) {
        tw = next_pow2(cw);
        th = next_pow2(ch);
        if (tw > cap) tw = cap;
        if (th > cap) th = cap;
        uint8_t *padded = (uint8_t *)calloc((size_t)tw * (size_t)th, 4);
        int copy_w = cw < tw ? cw : tw;
        int copy_h = ch < th ? ch : th;
        for (int y = 0; y < copy_h; y++) {
            memcpy(padded + (size_t)y * (size_t)tw * 4, cur + (size_t)y * (size_t)cw * 4, (size_t)copy_w * 4);
        }
        free(cur);
        cur = padded;
        u_max = (float)copy_w / (float)tw;
        v_max = (float)copy_h / (float)th;
    }

    GLuint id = 0;
    glGenTextures(1, &id);
    glBindTexture(GL_TEXTURE_2D, id);
    glPixelStorei(GL_UNPACK_ALIGNMENT, 1);

    GLenum clamp_enum = g_gl_caps.has_clamp_to_edge ? 0x812F /* GL_CLAMP_TO_EDGE */ : GL_CLAMP;
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, (flags & 16) ? (GLint)clamp_enum : GL_REPEAT);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, (flags & 32) ? (GLint)clamp_enum : GL_REPEAT);

    bool is_pot = ((tw & (tw - 1)) == 0) && ((th & (th - 1)) == 0);
    bool want_mip = ((flags & 8) != 0) && !need_pot && (is_pot || g_gl_caps.has_npot) && !g_gl_caps.is_software;
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, want_mip ? GL_LINEAR_MIPMAP_LINEAR : GL_LINEAR);
    if (want_mip && g_gl_caps.max_anisotropy > 1.0f) {
        float aniso = g_gl_caps.max_anisotropy > 8.0f ? 8.0f : g_gl_caps.max_anisotropy;
        glTexParameterf(GL_TEXTURE_2D, 0x84FE /* GL_TEXTURE_MAX_ANISOTROPY_EXT */, aniso);
    }

    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, tw, th, 0, GL_RGBA, GL_UNSIGNED_BYTE, cur);
    if (want_mip) {
        int lvl = 1, mw = tw, mh = th;
        uint8_t *mcur = cur;
        cur = NULL;
        while (mw > 1 || mh > 1) {
            int nw, nh;
            uint8_t *next = rgba_downsample_2x(mcur, mw, mh, &nw, &nh);
            free(mcur);
            mcur = next; mw = nw; mh = nh;
            glTexImage2D(GL_TEXTURE_2D, lvl++, GL_RGBA, mw, mh, 0, GL_RGBA, GL_UNSIGNED_BYTE, mcur);
        }
        free(mcur);
    } else {
        free(cur);
    }

    if (out_tex_w) *out_tex_w = tw;
    if (out_tex_h) *out_tex_h = th;
    if (out_u_max) *out_u_max = u_max;
    if (out_v_max) *out_v_max = v_max;
    return id;
}

static void compute_aspect_viewport(float target_aspect, int *vx, int *vy, int *vw, int *vh) {
    int dw = (g_win_w > 0) ? g_win_w : (g_gfx_w > 0 ? g_gfx_w : 800);
    int dh = (g_win_h > 0) ? g_win_h : (g_gfx_h > 0 ? g_gfx_h : 600);
    float win_aspect = (float)dw / (float)dh;

    if (fabsf(win_aspect - target_aspect) < 0.005f) {
        *vx = 0; *vy = 0;
        *vw = dw; *vh = dh;
    } else if (win_aspect > target_aspect) {
        /* Scale to full height while retaining aspect ratio (clean black pillarbox bars for 4:3 art) */
        *vh = dh;
        *vw = (int)lrintf((float)dh * target_aspect);
        if (*vw > dw) *vw = dw;
        *vx = (dw - *vw) / 2;
        *vy = 0;
    } else {
        /* Scale to full width while retaining aspect ratio (clean black letterbox bars) */
        *vw = dw;
        *vh = (int)lrintf((float)dw / target_aspect);
        if (*vh > dh) *vh = dh;
        *vx = 0;
        *vy = (dh - *vh) / 2;
    }
}

static void update_viewport(void) {
    if (g_win) {
        SDL_GL_GetDrawableSize(g_win, &g_win_w, &g_win_h);
    }
    if (g_win_w <= 0) g_win_w = g_gfx_w > 0 ? g_gfx_w : 800;
    if (g_win_h <= 0) g_win_h = g_gfx_h > 0 ? g_gfx_h : 600;

    float target_aspect = (float)(g_gfx_w > 0 ? g_gfx_w : 800) / (float)(g_gfx_h > 0 ? g_gfx_h : 600);
    compute_aspect_viewport(target_aspect, &g_vp_x, &g_vp_y, &g_vp_w, &g_vp_h);
}

/* Compute active 2D viewport & ortho bounds.
 * Whenever the game centers a smaller 4:3 2D canvas via Origin(ox, oy)
 * (e.g. 640x480 HQ comics or 800x600 in-game pause menu inside 1280x720/1920x1080),
 * scale that sub-canvas up to fill the display height while strictly retaining its
 * native aspect ratio (clean black pillarbox bars on left/right, no windowboxing!). */
static void gfx_get_2d_view(int *vx, int *vy, int *vw, int *vh,
                            float *ox0, float *oy0, float *ox1, float *oy1) {
    if (g_origin_x > 0 || g_origin_y > 0) {
        int sub_w = g_gfx_w - 2 * g_origin_x;
        int sub_h = g_gfx_h - 2 * g_origin_y;
        if (sub_w >= 320 && sub_h >= 240) {
            float sub_aspect = (float)sub_w / (float)sub_h;
            compute_aspect_viewport(sub_aspect, vx, vy, vw, vh);
            *ox0 = (float)g_origin_x;
            *oy0 = (float)g_origin_y;
            *ox1 = (float)(g_origin_x + sub_w);
            *oy1 = (float)(g_origin_y + sub_h);
            return;
        }
    }
    *vx = g_vp_x; *vy = g_vp_y; *vw = g_vp_w; *vh = g_vp_h;
    *ox0 = 0.0f;
    *oy0 = 0.0f;
    *ox1 = (float)(g_gfx_w > 0 ? g_gfx_w : 800);
    *oy1 = (float)(g_gfx_h > 0 ? g_gfx_h : 600);
}

void vog_gfx_refresh_viewport(void) {
    update_viewport();
}

void vog_gfx_get_viewport(int *vx, int *vy, int *vw, int *vh) {
    if (vx) *vx = g_vp_x;
    if (vy) *vy = g_vp_y;
    if (vw) *vw = g_vp_w;
    if (vh) *vh = g_vp_h;
}

void vog_gfx_get_2d_viewport(int *vx, int *vy, int *vw, int *vh) {
    int x, y, w, h;
    float ox0, oy0, ox1, oy1;
    gfx_get_2d_view(&x, &y, &w, &h, &ox0, &oy0, &ox1, &oy1);
    if (vx) *vx = x;
    if (vy) *vy = y;
    if (vw) *vw = w;
    if (vh) *vh = h;
}

void vog_gfx_get_drawable_size(int *dw, int *dh) {
    if (dw) *dw = g_win_w;
    if (dh) *dh = g_win_h;
}

void vog_gfx_get_origin(int *ox, int *oy) {
    if (ox) *ox = g_origin_x;
    if (oy) *oy = g_origin_y;
}

size_t vog_utf8_to_latin1(const char *src, char *dst, size_t dst_sz) {
    if (!dst || dst_sz == 0) return 0;
    if (!src) { dst[0] = '\0'; return 0; }
    size_t out = 0;
    const uint8_t *p = (const uint8_t *)src;
    while (*p && out + 1 < dst_sz) {
        if (*p < 0x80) {
            dst[out++] = (char)(*p++);
        } else if ((p[0] == 0xC2 || p[0] == 0xC3) && (p[1] & 0xC0) == 0x80) {
            uint8_t cp = (uint8_t)(((p[0] & 0x03) << 6) | (p[1] & 0x3F));
            dst[out++] = (char)cp;
            p += 2;
        } else if ((p[0] & 0xE0) == 0xC0 && p[1]) {
            dst[out++] = '?';
            p += 2;
        } else if ((p[0] & 0xF0) == 0xE0 && p[1] && p[2]) {
            dst[out++] = '?';
            p += 3;
        } else if ((p[0] & 0xF8) == 0xF0 && p[1] && p[2] && p[3]) {
            dst[out++] = '?';
            p += 4;
        } else {
            /* Already raw Latin-1 byte */
            dst[out++] = (char)(*p++);
        }
    }
    dst[out] = '\0';
    return out;
}

void vog_gfx_gfx_to_win(int gx, int gy, int *wx, int *wy) {
    int lw = g_win_w, lh = g_win_h;
    if (g_win) SDL_GetWindowSize(g_win, &lw, &lh);
    float sx = (g_win_w > 0) ? ((float)lw / (float)g_win_w) : 1.0f;
    float sy = (g_win_h > 0) ? ((float)lh / (float)g_win_h) : 1.0f;
    int vx, vy, vw, vh;
    float ox0, oy0, ox1, oy1;
    gfx_get_2d_view(&vx, &vy, &vw, &vh, &ox0, &oy0, &ox1, &oy1);
    float ow = (ox1 - ox0 > 1.0f) ? (ox1 - ox0) : 1.0f;
    float oh = (oy1 - oy0 > 1.0f) ? (oy1 - oy0) : 1.0f;
    float vp_top = (float)(g_win_h - vy - vh);
    float fx = (float)vx + (((float)(gx + g_origin_x) - ox0) / ow) * (float)vw;
    float fy = vp_top + (((float)(gy + g_origin_y) - oy0) / oh) * (float)vh;
    if (wx) *wx = (int)lrintf(fx * sx);
    if (wy) *wy = (int)lrintf(fy * sy);
}

static void begin_2d_ortho(void) {
    if (!g_gl_caps.gl_active) return;
    update_viewport();
    int vx, vy, vw, vh;
    float ox0, oy0, ox1, oy1;
    gfx_get_2d_view(&vx, &vy, &vw, &vh, &ox0, &oy0, &ox1, &oy1);
    glViewport(vx, vy, vw, vh);
    glEnable(GL_SCISSOR_TEST);
    glScissor(vx, vy, vw, vh);
    glDisable(GL_DEPTH_TEST);
    glDisable(GL_LIGHTING);
    glDisable(GL_FOG);
    glDisable(GL_CULL_FACE);
    glDisable(GL_ALPHA_TEST);
    if (g_gl_caps.has_multitex) {
        g_glActiveTexture(GL_TEXTURE1);
        glDisable(GL_TEXTURE_2D);
        glMatrixMode(GL_TEXTURE);
        glLoadIdentity();
        g_glActiveTexture(GL_TEXTURE0);
    }
    glMatrixMode(GL_TEXTURE);
    glLoadIdentity();
    glMatrixMode(GL_PROJECTION);
    glLoadIdentity();
    glOrtho((double)ox0, (double)ox1, (double)oy1, (double)oy0, -1.0, 1.0);
    glMatrixMode(GL_MODELVIEW);
    glLoadIdentity();
    glEnable(GL_BLEND);
    glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
}

static void ensure_image_gl(BBImage *im, bool masked) {
    if (!g_gl_caps.gl_active || !im || !im->rgba) return;
    if (im->dirty_gl) {
        if (im->gl_id_opaque)    { glDeleteTextures(1, &im->gl_id_opaque);    im->gl_id_opaque = 0; }
        if (im->gl_id_masked)    { glDeleteTextures(1, &im->gl_id_masked);    im->gl_id_masked = 0; }
        if (im->hd_gl_id_opaque) { glDeleteTextures(1, &im->hd_gl_id_opaque); im->hd_gl_id_opaque = 0; }
        if (im->hd_gl_id_masked) { glDeleteTextures(1, &im->hd_gl_id_masked); im->hd_gl_id_masked = 0; }
        im->dirty_gl = false;
    }
    bool want_hd = (im->from_grab || (!g_vog_cfg.no_hd && !g_vog_cfg.hd_classic)) &&
                   im->has_hd && im->hd_rgba && im->hd_w > 0 && im->hd_h > 0;
    if (want_hd) {
        if (!masked) {
            if (!im->hd_gl_id_opaque) {
                im->hd_gl_id_opaque = vog_gl_upload_texture(im->hd_rgba, im->hd_w, im->hd_h, 8 | 16 | 32,
                                                            &im->hd_tex_w, &im->hd_tex_h, &im->hd_u_max, &im->hd_v_max);
            }
        } else if (!im->hd_gl_id_masked) {
            size_t n = (size_t)im->hd_w * (size_t)im->hd_h;
            uint8_t *tmp = (uint8_t *)malloc(n * 4);
            if (tmp) {
                memcpy(tmp, im->hd_rgba, n * 4);
                bool has_alpha = false;
                if (!im->mask_set || (im->mask_r == 0 && im->mask_g == 0 && im->mask_b == 0)) {
                    for (size_t i = 0; i < n; i++) {
                        if (tmp[i * 4 + 3] < 255) { has_alpha = true; break; }
                    }
                }
                if (!has_alpha) {
                    uint8_t mr = im->mask_set ? im->mask_r : 0;
                    uint8_t mg = im->mask_set ? im->mask_g : 0;
                    uint8_t mb = im->mask_set ? im->mask_b : 0;
                    for (size_t i = 0; i < n; i++) {
                        uint8_t *p = tmp + i * 4;
                        if (p[0] == mr && p[1] == mg && p[2] == mb) p[3] = 0;
                    }
                }
                im->hd_gl_id_masked = vog_gl_upload_texture(tmp, im->hd_w, im->hd_h, 2 | 8 | 16 | 32,
                                                            &im->hd_tex_w, &im->hd_tex_h, &im->hd_u_max, &im->hd_v_max);
                free(tmp);
            }
        }
        return;
    }
    if (!masked) {
        if (!im->gl_id_opaque) {
            im->gl_id_opaque = vog_gl_upload_texture(im->rgba, im->w, im->h, 16 | 32, &im->tex_w, &im->tex_h, &im->u_max, &im->v_max);
        }
    } else if (!im->gl_id_masked) {
        /* Blitz3D DrawImage masks out MaskImage color (default pure black 0,0,0) */
        size_t n = (size_t)im->w * (size_t)im->h;
        uint8_t *tmp = (uint8_t *)malloc(n * 4);
        memcpy(tmp, im->rgba, n * 4);
        uint8_t mr = im->mask_set ? im->mask_r : 0;
        uint8_t mg = im->mask_set ? im->mask_g : 0;
        uint8_t mb = im->mask_set ? im->mask_b : 0;
        for (size_t i = 0; i < n; i++) {
            uint8_t *p = tmp + i * 4;
            if (p[0] == mr && p[1] == mg && p[2] == mb) p[3] = 0;
        }
        im->gl_id_masked = vog_gl_upload_texture(tmp, im->w, im->h, 16 | 32, &im->tex_w, &im->tex_h, &im->u_max, &im->v_max);
        free(tmp);
    }
}

static void sample_edge_median_rgb(const uint8_t *rgba, int w, int h, int col_x,
                                   uint8_t *out_r, uint8_t *out_g, uint8_t *out_b) {
    if (!rgba || w <= 0 || h <= 0) {
        *out_r = *out_g = *out_b = 0;
        return;
    }
    if (col_x < 0) col_x = 0;
    if (col_x >= w) col_x = w - 1;
    unsigned hist_r[256] = {0}, hist_g[256] = {0}, hist_b[256] = {0};
    int y0 = (h > 16) ? 4 : 0;
    int y1 = (h > 16) ? (h - 4) : h;
    int count = 0;
    for (int y = y0; y < y1; y++) {
        const uint8_t *p = rgba + ((size_t)y * (size_t)w + (size_t)col_x) * 4;
        hist_r[p[0]]++;
        hist_g[p[1]]++;
        hist_b[p[2]]++;
        count++;
    }
    int half = (count > 0) ? (count / 2) : 0;
    unsigned acc;
    int v;
    acc = 0; for (v = 0; v < 255; v++) { acc += hist_r[v]; if ((int)acc > half) break; } *out_r = (uint8_t)v;
    acc = 0; for (v = 0; v < 255; v++) { acc += hist_g[v]; if ((int)acc > half) break; } *out_g = (uint8_t)v;
    acc = 0; for (v = 0; v < 255; v++) { acc += hist_b[v]; if ((int)acc > half) break; } *out_b = (uint8_t)v;
}

void vog_gfx_blit_rgba_rect(const uint8_t *rgba, int img_w, int img_h, int dx, int dy, int dw, int dh) {
    if (!g_gl_caps.gl_active || !rgba || img_w <= 0 || img_h <= 0) return;
    if (g_scratch_tex) { glDeleteTextures(1, &g_scratch_tex); g_scratch_tex = 0; }
    int tw, th;
    float um, vm;
    g_scratch_tex = vog_gl_upload_texture(rgba, img_w, img_h, 16 | 32, &tw, &th, &um, &vm);

    /* For full-canvas 4:3 movies (e.g. startup studio logos), match lateral/letterbox
     * bars dynamically to the current frame's edge background color (e.g. white)! */
    if (dx <= 0 && dy <= 0 && dw >= g_gfx_w && dh >= g_gfx_h &&
        g_origin_x == 0 && g_origin_y == 0) {
        update_viewport();
        int vx, vy, vw, vh;
        float ox0, oy0, ox1, oy1;
        gfx_get_2d_view(&vx, &vy, &vw, &vh, &ox0, &oy0, &ox1, &oy1);
        (void)ox0; (void)oy0; (void)ox1; (void)oy1;
        if (vx > 0 || vx + vw < g_win_w || vy > 0 || vy + vh < g_win_h) {
            int lx = (img_w > 16) ? 4 : 0;
            int rx = (img_w > 16) ? (img_w - 5) : (img_w - 1);
            uint8_t lr, lg, lb, rr, rg, rb;
            sample_edge_median_rgb(rgba, img_w, img_h, lx, &lr, &lg, &lb);
            sample_edge_median_rgb(rgba, img_w, img_h, rx, &rr, &rg, &rb);
            glEnable(GL_SCISSOR_TEST);
            if (vx > 0) {
                glScissor(0, 0, vx, g_win_h);
                glClearColor(lr / 255.0f, lg / 255.0f, lb / 255.0f, 1.0f);
                glClear(GL_COLOR_BUFFER_BIT);
            }
            if (vx + vw < g_win_w) {
                glScissor(vx + vw, 0, g_win_w - (vx + vw), g_win_h);
                glClearColor(rr / 255.0f, rg / 255.0f, rb / 255.0f, 1.0f);
                glClear(GL_COLOR_BUFFER_BIT);
            }
            if (vy > 0 || vy + vh < g_win_h) {
                float mr = ((float)lr + (float)rr) / 510.0f;
                float mg = ((float)lg + (float)rg) / 510.0f;
                float mb = ((float)lb + (float)rb) / 510.0f;
                glClearColor(mr, mg, mb, 1.0f);
                if (vy > 0) {
                    glScissor(0, 0, g_win_w, vy);
                    glClear(GL_COLOR_BUFFER_BIT);
                }
                if (vy + vh < g_win_h) {
                    glScissor(0, vy + vh, g_win_w, g_win_h - (vy + vh));
                    glClear(GL_COLOR_BUFFER_BIT);
                }
            }
            g_movie_bars_drawn_this_frame = true;
            g_outer_bars_need_clear = 3; /* ensure all swapchain buffers clear back to black once movie ends/ESC */
        }
    }

    begin_2d_ortho();
    glDisable(GL_BLEND);
    glEnable(GL_TEXTURE_2D);
    glBindTexture(GL_TEXTURE_2D, g_scratch_tex);
    glColor4f(1.0f, 1.0f, 1.0f, 1.0f);
    float x0 = (float)(dx + g_origin_x), y0 = (float)(dy + g_origin_y);
    float x1 = x0 + (float)dw, y1 = y0 + (float)dh;
    glBegin(GL_QUADS);
    glTexCoord2f(0.0f, 0.0f); glVertex2f(x0, y0);
    glTexCoord2f(um,   0.0f); glVertex2f(x1, y0);
    glTexCoord2f(um,   vm);   glVertex2f(x1, y1);
    glTexCoord2f(0.0f, vm);   glVertex2f(x0, y1);
    glEnd();
    glDisable(GL_TEXTURE_2D);
}

/* ==========================================================================
 * Init / Shutdown / Window Creation / Event Pump
 * ========================================================================== */

void vog_gfx_init(void) {
    memset(g_images, 0, sizeof(g_images));
    memset(&g_gl_caps, 0, sizeof(g_gl_caps));
    g_gl_caps.max_tex_size = 1024;
    g_gl_caps.max_tex_units = 2;
    g_gl_caps.max_lights = 8;
    if (g_vog_cfg.headless) return;
    if (SDL_Init(SDL_INIT_VIDEO | SDL_INIT_TIMER) != 0) {
        fprintf(stderr, "[GFX] SDL_Init failed (%s), switching to headless mode!\n", SDL_GetError());
        g_vog_cfg.headless = true;
    }
}

/* Cached per-font OpenGL glyph atlases (zero per-frame texture allocs in _ftext!) */
#define MAX_FONT_ATLASES 64

typedef struct FontAtlasGlyph {
    bool packed;
    bool has_pixels;
    float u0, v0, u1, v1;
} FontAtlasGlyph;

typedef struct FontAtlas {
    GLuint tex_id;
    int atlas_sz;
    int pen_x, pen_y, row_h;
    FontAtlasGlyph glyphs[256];
} FontAtlas;

static FontAtlas g_font_atlases[MAX_FONT_ATLASES];

void vog_gfx_on_font_freed(int32_t font_h) {
    if (font_h < 0 || font_h >= MAX_FONT_ATLASES) return;
    if (g_font_atlases[font_h].tex_id && g_gl_caps.gl_active) {
        glDeleteTextures(1, &g_font_atlases[font_h].tex_id);
    }
    memset(&g_font_atlases[font_h], 0, sizeof(FontAtlas));
}

static bool font_atlas_ensure_glyph(int32_t font_h, uint8_t ch, const GlyphBmp *gb, FontAtlas *fa) {
    if (fa->glyphs[ch].packed) return fa->glyphs[ch].has_pixels;
    fa->glyphs[ch].packed = true;
    int asz = fa->atlas_sz ? fa->atlas_sz : ((g_gl_caps.max_tex_size >= 1024) ? 1024 : 512);
    if (!gb->alpha || gb->w <= 0 || gb->h <= 0 || gb->w >= asz - 4 || gb->h >= asz - 4) {
        fa->glyphs[ch].has_pixels = false;
        return false;
    }
    if (!fa->tex_id) {
        fa->atlas_sz = asz;
        glGenTextures(1, &fa->tex_id);
        glBindTexture(GL_TEXTURE_2D, fa->tex_id);
        glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
        GLenum clamp_enum = g_gl_caps.has_clamp_to_edge ? 0x812F : GL_CLAMP;
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, (GLint)clamp_enum);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, (GLint)clamp_enum);
        uint8_t *zeros = (uint8_t *)calloc((size_t)asz * (size_t)asz, 4);
        glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, asz, asz, 0, GL_RGBA, GL_UNSIGNED_BYTE, zeros);
        free(zeros);
        fa->pen_x = 2; fa->pen_y = 2; fa->row_h = 0;
    }
    if (fa->pen_x + gb->w + 2 >= fa->atlas_sz) {
        fa->pen_x = 2;
        fa->pen_y += fa->row_h + 2;
        fa->row_h = 0;
    }
    if (fa->pen_y + gb->h + 2 >= fa->atlas_sz) {
        fa->glyphs[ch].has_pixels = false;
        return false;
    }
    int px = fa->pen_x, py = fa->pen_y;
    fa->pen_x += gb->w + 2;
    if (gb->h > fa->row_h) fa->row_h = gb->h;

    size_t np = (size_t)gb->w * (size_t)gb->h;
    uint8_t *rgba = (uint8_t *)malloc(np * 4);
    for (size_t i = 0; i < np; i++) {
        rgba[i * 4 + 0] = 255;
        rgba[i * 4 + 1] = 255;
        rgba[i * 4 + 2] = 255;
        rgba[i * 4 + 3] = gb->alpha[i];
    }
    if (g_gl_caps.has_multitex) g_glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_2D, fa->tex_id);
    glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
    glTexSubImage2D(GL_TEXTURE_2D, 0, px, py, gb->w, gb->h, GL_RGBA, GL_UNSIGNED_BYTE, rgba);
    free(rgba);

    fa->glyphs[ch].has_pixels = true;
    fa->glyphs[ch].u0 = (float)px / (float)fa->atlas_sz;
    fa->glyphs[ch].v0 = (float)py / (float)fa->atlas_sz;
    fa->glyphs[ch].u1 = (float)(px + gb->w) / (float)fa->atlas_sz;
    fa->glyphs[ch].v1 = (float)(py + gb->h) / (float)fa->atlas_sz;
    (void)font_h;
    return true;
}

void vog_gfx_shutdown(void) {
    for (int i = 1; i < MAX_IMAGES; i++) {
        if (g_images[i].used) _ffreeimage(i);
    }
    for (int f = 0; f < MAX_FONT_ATLASES; f++) {
        vog_gfx_on_font_freed(f);
    }
    if (g_scratch_tex && g_gl_caps.gl_active) { glDeleteTextures(1, &g_scratch_tex); g_scratch_tex = 0; }
    if (g_gl_ctx) { SDL_GL_DeleteContext(g_gl_ctx); g_gl_ctx = NULL; }
    if (g_win) { SDL_DestroyWindow(g_win); g_win = NULL; }
    g_gl_caps.gl_active = false;
    if (!g_vog_cfg.headless) SDL_Quit();
}

int vog_gfx_width(void)  { return g_gfx_w; }
int vog_gfx_height(void) { return g_gfx_h; }

void vog_gfx_toggle_fullscreen(void) {
    if (g_vog_cfg.headless || !g_win) return;
    if (!g_is_fullscreen) {
        SDL_GetWindowPosition(g_win, &g_saved_win_x, &g_saved_win_y);
        SDL_GetWindowSize(g_win, &g_saved_win_w, &g_saved_win_h);
        if (SDL_SetWindowFullscreen(g_win, SDL_WINDOW_FULLSCREEN_DESKTOP) == 0) {
            g_is_fullscreen = true;
            g_vog_cfg.fullscreen = true;
            g_vog_cfg.windowed = false;
        }
    } else {
        if (SDL_SetWindowFullscreen(g_win, 0) == 0) {
            g_is_fullscreen = false;
            g_vog_cfg.fullscreen = false;
            g_vog_cfg.windowed = true;
            if (g_saved_win_w > 0 && g_saved_win_h > 0) {
                SDL_SetWindowSize(g_win, g_saved_win_w, g_saved_win_h);
                SDL_SetWindowPosition(g_win, g_saved_win_x, g_saved_win_y);
            }
        }
    }
    update_viewport();
    if (g_gl_caps.gl_active) {
        glDisable(GL_SCISSOR_TEST);
        glViewport(0, 0, g_win_w, g_win_h);
        glClearColor(0.0f, 0.0f, 0.0f, 1.0f);
        glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
    }
    if (g_vog_cfg.verbose) {
        fprintf(stderr, "[GFX] Toggled %s (drawable=%dx%d, vp=%d,%d %dx%d, logical=%dx%d)\n",
                g_is_fullscreen ? "FULLSCREEN" : "WINDOWED",
                g_win_w, g_win_h, g_vp_x, g_vp_y, g_vp_w, g_vp_h, g_gfx_w, g_gfx_h);
    }
}

static void setup_window_mode(int width, int height, int mode_flag, bool is_3d) {
    g_is_3d_mode = is_3d;
    g_hd_wide_active = false;
    g_movie_bars_drawn_this_frame = false;
    if (g_outer_bars_need_clear < 3) g_outer_bars_need_clear = 3;
    /* Match Blitz3D Graphics/Graphics3D reset: always clear stale Origin/Color/ClsColor
     * (prevents post-stage/menu Origin from shifting loading/main-menu screens to bottom-right!) */
    g_origin_x = 0;
    g_origin_y = 0;
    g_col_r = 255; g_col_g = 255; g_col_b = 255;
    g_cls_r = 0;   g_cls_g = 0;   g_cls_b = 0;

    int eff_w = (width > 0) ? width : 800;
    int eff_h = (height > 0) ? height : 600;

    if (is_3d) {
        /* Apply --720p / --1080p / --16:9 / --width / --height overrides to 3D resolution
         * AND sync _vg_iscrwidth / _vg_iscrheight so the game's HUD natively adapts! */
        if (g_vog_cfg.req_width > 0 && g_vog_cfg.req_height > 0) {
            eff_w = g_vog_cfg.req_width;
            eff_h = g_vog_cfg.req_height;
        }
        _vg_iscrwidth = eff_w;
        _vg_iscrheight = eff_h;
    }

    g_gfx_w = eff_w;
    g_gfx_h = eff_h;
    int target_win_w = (g_vog_cfg.req_width > 0) ? g_vog_cfg.req_width : g_gfx_w;
    int target_win_h = (g_vog_cfg.req_height > 0) ? g_vog_cfg.req_height : g_gfx_h;
    (void)mode_flag;

    if (g_vog_cfg.headless) {
        g_is_fullscreen = g_vog_cfg.fullscreen;
        g_win_w = target_win_w;
        g_win_h = target_win_h;
        update_viewport();
        return;
    }

    if (!g_win) {
        /* Compatibility-first OpenGL 2.1 request (no forced 3.3 Core, safe on older PCs!) */
        SDL_GL_SetAttribute(SDL_GL_CONTEXT_PROFILE_MASK, SDL_GL_CONTEXT_PROFILE_COMPATIBILITY);
        SDL_GL_SetAttribute(SDL_GL_CONTEXT_MAJOR_VERSION, 2);
        SDL_GL_SetAttribute(SDL_GL_CONTEXT_MINOR_VERSION, 1);
        SDL_GL_SetAttribute(SDL_GL_DOUBLEBUFFER, 1);
        SDL_GL_SetAttribute(SDL_GL_DEPTH_SIZE, 24);
        SDL_GL_SetAttribute(SDL_GL_STENCIL_SIZE, g_vog_cfg.no_mirrors ? 0 : 8);

        g_saved_win_w = target_win_w;
        g_saved_win_h = target_win_h;
        g_is_fullscreen = g_vog_cfg.fullscreen;
        Uint32 wflags = SDL_WINDOW_OPENGL | SDL_WINDOW_SHOWN | SDL_WINDOW_RESIZABLE;
        if (g_is_fullscreen) wflags |= SDL_WINDOW_FULLSCREEN_DESKTOP;

        g_win = SDL_CreateWindow(g_app_title, SDL_WINDOWPOS_CENTERED, SDL_WINDOWPOS_CENTERED,
                                 target_win_w, target_win_h, wflags);
        if (!g_win) {
            /* Ultra-compatible fallback: minimal 16-bit depth, 0 stencil, default GL profile */
            SDL_GL_ResetAttributes();
            SDL_GL_SetAttribute(SDL_GL_DOUBLEBUFFER, 1);
            SDL_GL_SetAttribute(SDL_GL_DEPTH_SIZE, 16);
            g_win = SDL_CreateWindow(g_app_title, SDL_WINDOWPOS_CENTERED, SDL_WINDOWPOS_CENTERED,
                                     target_win_w, target_win_h, SDL_WINDOW_OPENGL | SDL_WINDOW_SHOWN);
        }
        if (g_win) {
            g_gl_ctx = SDL_GL_CreateContext(g_win);
            if (!g_gl_ctx) {
                /* Retry default GL version if driver rejected explicit 2.1 */
                SDL_GL_ResetAttributes();
                SDL_GL_SetAttribute(SDL_GL_DOUBLEBUFFER, 1);
                SDL_GL_SetAttribute(SDL_GL_DEPTH_SIZE, 16);
                g_gl_ctx = SDL_GL_CreateContext(g_win);
            }
            if (g_gl_ctx) {
                SDL_GL_MakeCurrent(g_win, g_gl_ctx);
                SDL_GL_SetSwapInterval(1);
                gl_probe_caps();
            }
        }
    } else if (!g_is_fullscreen && g_vog_cfg.req_width == 0 && g_vog_cfg.req_height == 0) {
        SDL_SetWindowSize(g_win, target_win_w, target_win_h);
    }

    update_viewport();

    if (g_gl_caps.gl_active) {
        glDisable(GL_SCISSOR_TEST);
        glViewport(0, 0, g_win_w, g_win_h);
        glClearColor(0.0f, 0.0f, 0.0f, 1.0f);
        glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
    }
}

void vog_gfx_poll_events(void) {
    if (g_vog_cfg.headless || !g_win) return;
    SDL_Event ev;
    while (SDL_PollEvent(&ev)) {
        if (ev.type == SDL_QUIT) {
            _fend();
        } else if (ev.type == SDL_WINDOWEVENT &&
                   (ev.window.event == SDL_WINDOWEVENT_SIZE_CHANGED ||
                    ev.window.event == SDL_WINDOWEVENT_RESIZED)) {
            update_viewport();
        } else if (ev.type == SDL_WINDOWEVENT &&
                   ev.window.event == SDL_WINDOWEVENT_FOCUS_LOST) {
            vog_input_on_focus_lost();
        } else if (ev.type == SDL_KEYDOWN) {
            /* Alt+Enter toggles fullscreen cleanly without leaking Enter into game input! */
            if ((ev.key.keysym.sym == SDLK_RETURN || ev.key.keysym.sym == SDLK_KP_ENTER) &&
                (ev.key.keysym.mod & KMOD_ALT) != 0) {
                if (!ev.key.repeat) vog_gfx_toggle_fullscreen();
                continue;
            }
            int ch = (ev.key.keysym.sym >= 32 && ev.key.keysym.sym < 127) ? (int)ev.key.keysym.sym :
                     (ev.key.keysym.sym == SDLK_RETURN ? 13 : (ev.key.keysym.sym == SDLK_BACKSPACE ? 8 : 0));
            vog_input_on_key(ev.key.keysym.scancode, true, ch);
        } else if (ev.type == SDL_KEYUP) {
            if ((ev.key.keysym.sym == SDLK_RETURN || ev.key.keysym.sym == SDLK_KP_ENTER) &&
                (ev.key.keysym.mod & KMOD_ALT) != 0) {
                continue;
            }
            vog_input_on_key(ev.key.keysym.scancode, false, 0);
        } else if (ev.type == SDL_MOUSEMOTION) {
            vog_input_on_mouse_delta(ev.motion.xrel, ev.motion.yrel);
            if (!vog_freecam_is_active()) {
                int lw = g_win_w, lh = g_win_h;
                SDL_GetWindowSize(g_win, &lw, &lh);
                float dx = (lw > 0) ? ((float)ev.motion.x * (float)g_win_w / (float)lw) : (float)ev.motion.x;
                float dy = (lh > 0) ? ((float)ev.motion.y * (float)g_win_h / (float)lh) : (float)ev.motion.y;
                int vx, vy, vw, vh;
                float ox0, oy0, ox1, oy1;
                gfx_get_2d_view(&vx, &vy, &vw, &vh, &ox0, &oy0, &ox1, &oy1);
                float vp_top = (float)(g_win_h - vy - vh);
                float ow = ox1 - ox0, oh = oy1 - oy0;
                int mx = (vw > 0) ? (int)lrintf(ox0 + ((dx - (float)vx) / (float)vw) * ow) - g_origin_x : ev.motion.x;
                int my = (vh > 0) ? (int)lrintf(oy0 + ((dy - vp_top) / (float)vh) * oh) - g_origin_y : ev.motion.y;
                int max_x = (g_origin_x > 0 && g_gfx_w > 2 * g_origin_x) ? (g_gfx_w - 2 * g_origin_x - 1) : (g_gfx_w - 1);
                int max_y = (g_origin_y > 0 && g_gfx_h > 2 * g_origin_y) ? (g_gfx_h - 2 * g_origin_y - 1) : (g_gfx_h - 1);
                if (mx < 0) mx = 0; else if (mx > max_x) mx = max_x;
                if (my < 0) my = 0; else if (my > max_y) my = max_y;
                vog_input_on_mouse_motion(mx, my);
            }
        } else if (ev.type == SDL_MOUSEBUTTONDOWN) {
            vog_input_on_mouse_button(ev.button.button, true);
        } else if (ev.type == SDL_MOUSEBUTTONUP) {
            vog_input_on_mouse_button(ev.button.button, false);
        }
    }
}

/* ==========================================================================
 * Blitz3D Display Mode & System Video Queries
 * ========================================================================== */

static const struct { int w, h, d; } g_std_modes[] = {
    {640, 480, 16}, {640, 480, 32},
    {800, 600, 16}, {800, 600, 32},
    {1024, 768, 16}, {1024, 768, 32},
    {1280, 720, 32}, {1280, 960, 32}, {1280, 1024, 32},
    {1600, 900, 32}, {1920, 1080, 32},
};

void _fapptitle(BBStr *title, BBStr *close_prompt) {
    snprintf(g_app_title, sizeof(g_app_title), "%s", vog_str_cstr(title));
    if (g_win) SDL_SetWindowTitle(g_win, g_app_title);
    __bbStrRelease(title);
    __bbStrRelease(close_prompt);
}

int32_t _fcountgfxdrivers(void) { return 1; }
BBStr *_fgfxdrivername(int32_t driver) { (void)driver; return vog_str_from_cstr("OpenGL 2.1 Compatibility"); }
void _fsetgfxdriver(int32_t driver) { (void)driver; }
int32_t _fcountgfxmodes(void) { return (int32_t)(sizeof(g_std_modes) / sizeof(g_std_modes[0])); }
int32_t _fgfxmodewidth(int32_t mode) { return (mode >= 1 && mode <= _fcountgfxmodes()) ? g_std_modes[mode - 1].w : 640; }
int32_t _fgfxmodeheight(int32_t mode) { return (mode >= 1 && mode <= _fcountgfxmodes()) ? g_std_modes[mode - 1].h : 480; }
int32_t _fgfxmodedepth(int32_t mode) { return (mode >= 1 && mode <= _fcountgfxmodes()) ? g_std_modes[mode - 1].d : 32; }
int32_t _fgfxmodeexists(int32_t width, int32_t height, int32_t depth) {
    (void)depth;
    return (width >= 320 && height >= 200) ? 1 : 0;
}
int32_t _fgraphicswidth(void)  { return g_gfx_w; }
int32_t _fgraphicsheight(void) { return g_gfx_h; }
int32_t _ftotalvidmem(void)    { return 128 * 1024 * 1024; }
int32_t _favailvidmem(void)    { return 96 * 1024 * 1024; }

void _fgraphics(int32_t width, int32_t height, int32_t depth, int32_t mode) {
    (void)depth;
    setup_window_mode(width, height, mode, false);
}

void _fgraphics3d(int32_t width, int32_t height, int32_t depth, int32_t mode) {
    (void)depth;
    setup_window_mode(width, height, mode, true);
}

int32_t _ffrontbuffer(void) { return 1; }
int32_t _fbackbuffer(void)  { return 2; }
void _fsetbuffer(int32_t buffer) { g_cur_buffer = buffer; }

static void dump_framebuffer_ppm(const char *path) {
    if (!g_gl_caps.gl_active || !path || g_win_w <= 0 || g_win_h <= 0) return;
    uint8_t *rgb = (uint8_t *)malloc((size_t)g_win_w * (size_t)g_win_h * 3);
    if (!rgb) return;
    glPixelStorei(GL_PACK_ALIGNMENT, 1);
    glReadPixels(0, 0, g_win_w, g_win_h, GL_RGB, GL_UNSIGNED_BYTE, rgb);
    FILE *fp = fopen(path, "wb");
    if (fp) {
        fprintf(fp, "P6\n%d %d\n255\n", g_win_w, g_win_h);
        for (int y = g_win_h - 1; y >= 0; y--) {
            fwrite(rgb + (size_t)y * (size_t)g_win_w * 3, 1, (size_t)g_win_w * 3, fp);
        }
        fclose(fp);
        fprintf(stderr, "[GFX] Saved framebuffer screenshot %dx%d -> %s\n", g_win_w, g_win_h, path);
    }
    free(rgb);
}

void vog_gfx_on_hd_toggle(void) {
    g_hd_wide_active = false;
    g_outer_bars_need_clear = 3;
}

static GLuint upload_easter_rgba_tex(const uint8_t *rgba, int w, int h, float *out_umax, float *out_vmax) {
    int tw = w, th = h;
    if (!g_gl_caps.has_npot) {
        tw = next_pow2(w);
        th = next_pow2(h);
    }
    uint8_t *buf = (uint8_t *)calloc((size_t)tw * (size_t)th, 4);
    if (!buf) return 0;
    for (int y = 0; y < h; y++) {
        memcpy(buf + (size_t)y * (size_t)tw * 4, rgba + (size_t)y * (size_t)w * 4, (size_t)w * 4);
    }
    GLuint tid = 0;
    glGenTextures(1, &tid);
    glBindTexture(GL_TEXTURE_2D, tid);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    GLint wrap = g_gl_caps.has_clamp_to_edge ? GL_CLAMP_TO_EDGE : GL_CLAMP;
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, wrap);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, wrap);
    glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, tw, th, 0, GL_RGBA, GL_UNSIGNED_BYTE, buf);
    free(buf);
    *out_umax = (float)w / (float)tw;
    *out_vmax = (float)h / (float)th;
    return tid;
}

/* Shift -> / -> Ctrl easter egg:
 * Freeze the live backbuffer, cut audio, run 5 slow gentle non-strobe white
 * surges (1.25 Hz) that briefly crossfade in the recreated green-aura sorceress
 * graphic, and lock permanently until ESC or Alt+F4 exits the application. */
void vog_gfx_run_easter_freeze(void) {
    if (g_vog_cfg.headless || !g_gl_caps.gl_active || !g_win || g_win_w <= 0 || g_win_h <= 0) return;

    vog_freecam_disable();
    _fsoundsysoff();
    SDL_ShowCursor(SDL_DISABLE);

    /* 1. Capture the frozen live frame from the current GL backbuffer */
    int bg_w = g_win_w, bg_h = g_win_h;
    uint8_t *bg_rgba = (uint8_t *)malloc((size_t)bg_w * (size_t)bg_h * 4);
    GLuint bg_tex = 0;
    float bg_umax = 1.0f, bg_vmax = 1.0f;
    if (bg_rgba) {
        glFinish();
        glPixelStorei(GL_PACK_ALIGNMENT, 1);
        glReadBuffer(GL_BACK);
        glReadPixels(0, 0, bg_w, bg_h, GL_RGBA, GL_UNSIGNED_BYTE, bg_rgba);
        bg_tex = upload_easter_rgba_tex(bg_rgba, bg_w, bg_h, &bg_umax, &bg_vmax);
        free(bg_rgba);
    }

    /* 2. Load the reconstructed RGBA sorceress graphic from hd_gfx/gfx/bg_book.png
     *    (reconstructed locally via make hd-apply from cryptographic hd_patches/gfx/bg_book.jpg.vogpatch),
     *    falling back to a procedural glowing green energy vortex if HD patches were not applied yet. */
    int art_w = 0, art_h = 0;
    uint8_t *art_rgba = NULL;
    char art_path[1200];
    if (vog_resolve_hd_asset("gfx/bg_book.jpg", art_path, sizeof(art_path))) {
        art_rgba = vog_img_load_rgba(art_path, &art_w, &art_h);
    }
    if (!art_rgba || art_w <= 0 || art_h <= 0) {
        fprintf(stderr, "[EasterEgg] HD easter-egg graphic not applied yet (run 'make hd-apply' to unlock gfx/bg_book.png); using procedural green portal fallback.\n");
        art_w = 256; art_h = 256;
        art_rgba = (uint8_t *)calloc((size_t)art_w * (size_t)art_h, 4);
        if (art_rgba) {
            for (int y = 0; y < art_h; y++) {
                float ny = ((float)y + 0.5f) / (float)art_h * 2.0f - 1.0f;
                for (int x = 0; x < art_w; x++) {
                    float nx = ((float)x + 0.5f) / (float)art_w * 2.0f - 1.0f;
                    float r = sqrtf(nx * nx * 1.18f + ny * ny);
                    float ang = atan2f(ny, nx);
                    float swirl = 0.06f * sinf(ang * 7.0f + r * 9.0f);
                    float d = fabsf(r + swirl - 0.66f);
                    float ring = expf(-(d * d) / 0.022f);
                    float core = (r < 0.72f) ? (0.45f * expf(-(r * r) / 0.36f)) : 0.0f;
                    float a = ring + core;
                    if (a > 1.0f) a = 1.0f;
                    if (a < 0.02f) a = 0.0f;
                    float cr = 0.35f + 0.65f * ring * ring;
                    float cg = 0.95f + 0.05f * ring;
                    float cb = 0.28f + 0.55f * ring * ring;
                    size_t idx = ((size_t)y * (size_t)art_w + (size_t)x) * 4;
                    art_rgba[idx + 0] = (uint8_t)(cr * 255.0f);
                    art_rgba[idx + 1] = (uint8_t)(cg * 255.0f);
                    art_rgba[idx + 2] = (uint8_t)(cb * 255.0f);
                    art_rgba[idx + 3] = (uint8_t)(a * 255.0f);
                }
            }
        }
    }
    GLuint art_tex = 0;
    float art_umax = 1.0f, art_vmax = 1.0f;
    if (art_rgba && art_w > 0 && art_h > 0) {
        art_tex = upload_easter_rgba_tex(art_rgba, art_w, art_h, &art_umax, &art_vmax);
    }
    vog_img_free(art_rgba);

    /* Flush any pre-existing queued SDL events */
    SDL_Event ev;
    while (SDL_PollEvent(&ev)) {
        if (ev.type == SDL_QUIT) {
            if (bg_tex) glDeleteTextures(1, &bg_tex);
            if (art_tex) glDeleteTextures(1, &art_tex);
            vog_debug_shutdown();
            vog_movie_shutdown();
            vog_audio_shutdown();
            vog_gfx_shutdown();
            _fend();
        }
    }

    fprintf(stderr, "[EasterEgg] Shift -> / -> Ctrl triggered! Screen frozen (press ESC or Alt+F4 to exit).\n");

    uint32_t t0 = SDL_GetTicks();
    bool exit_now = false;
    while (!exit_now) {
        while (SDL_PollEvent(&ev)) {
            if (ev.type == SDL_QUIT) {
                exit_now = true;
            } else if (ev.type == SDL_KEYDOWN && !ev.key.repeat) {
                if (ev.key.keysym.sym == SDLK_ESCAPE) {
                    exit_now = true;
                } else if (ev.key.keysym.sym == SDLK_F4 && (ev.key.keysym.mod & KMOD_ALT) != 0) {
                    exit_now = true;
                }
            } else if (ev.type == SDL_WINDOWEVENT &&
                       (ev.window.event == SDL_WINDOWEVENT_SIZE_CHANGED ||
                        ev.window.event == SDL_WINDOWEVENT_RESIZED)) {
                update_viewport();
            }
        }
        if (exit_now) break;

        float elapsed = (float)(SDL_GetTicks() - t0) * 0.001f;
        float white_alpha = 0.0f, art_alpha = 1.0f;
        vog_easter_egg_eval_phase(elapsed, &white_alpha, &art_alpha);

        glPushAttrib(GL_ALL_ATTRIB_BITS);
        glDisable(GL_DEPTH_TEST);
        glDisable(GL_LIGHTING);
        glDisable(GL_FOG);
        glDisable(GL_CULL_FACE);
        glDisable(GL_SCISSOR_TEST);
        glViewport(0, 0, g_win_w, g_win_h);
        glClearColor(0.0f, 0.0f, 0.0f, 1.0f);
        glClear(GL_COLOR_BUFFER_BIT);

        glMatrixMode(GL_PROJECTION);
        glPushMatrix();
        glLoadIdentity();
        glOrtho(0.0, (double)g_win_w, (double)g_win_h, 0.0, -1.0, 1.0);
        glMatrixMode(GL_MODELVIEW);
        glPushMatrix();
        glLoadIdentity();

        /* Layer 1: Frozen game framebuffer (glReadPixels row 0 is bottom -> flip V) */
        if (bg_tex) {
            glEnable(GL_TEXTURE_2D);
            glDisable(GL_BLEND);
            glBindTexture(GL_TEXTURE_2D, bg_tex);
            glTexEnvi(GL_TEXTURE_ENV, GL_TEXTURE_ENV_MODE, GL_REPLACE);
            glColor4f(1.0f, 1.0f, 1.0f, 1.0f);
            glBegin(GL_QUADS);
            glTexCoord2f(0.0f,    bg_vmax); glVertex2f(0.0f,         0.0f);
            glTexCoord2f(bg_umax, bg_vmax); glVertex2f((float)g_win_w, 0.0f);
            glTexCoord2f(bg_umax, 0.0f);    glVertex2f((float)g_win_w, (float)g_win_h);
            glTexCoord2f(0.0f,    0.0f);    glVertex2f(0.0f,         (float)g_win_h);
            glEnd();
        }

        /* Layer 2: Centered glowing green-aura sorceress graphic crossfading over frozen screen */
        if (art_tex && art_alpha > 0.002f) {
            int vx = 0, vy = 0, vw = g_win_w, vh = g_win_h;
            if (g_is_3d_mode) {
                vog_gfx_get_viewport(&vx, &vy, &vw, &vh);
            } else {
                vog_gfx_get_2d_viewport(&vx, &vy, &vw, &vh);
            }
            float cx = (float)vx + (float)vw * 0.5f;
            float cy = (float)(g_win_h - vy - vh) + (float)vh * 0.5f;
            float side = (float)((vh < vw) ? vh : vw) * 0.86f;
            float x0 = cx - side * 0.5f, y0 = cy - side * 0.5f;
            float x1 = cx + side * 0.5f, y1 = cy + side * 0.5f;

            glEnable(GL_TEXTURE_2D);
            glEnable(GL_BLEND);
            glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
            glBindTexture(GL_TEXTURE_2D, art_tex);
            glTexEnvi(GL_TEXTURE_ENV, GL_TEXTURE_ENV_MODE, GL_MODULATE);
            glColor4f(1.0f, 1.0f, 1.0f, art_alpha);
            glBegin(GL_QUADS);
            glTexCoord2f(0.0f,     0.0f);     glVertex2f(x0, y0);
            glTexCoord2f(art_umax, 0.0f);     glVertex2f(x1, y0);
            glTexCoord2f(art_umax, art_vmax); glVertex2f(x1, y1);
            glTexCoord2f(0.0f,     art_vmax); glVertex2f(x0, y1);
            glEnd();
        }

        /* Layer 3: Gentle non-strobe white crossfade surge */
        if (white_alpha > 0.002f) {
            glDisable(GL_TEXTURE_2D);
            glEnable(GL_BLEND);
            glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
            glColor4f(1.0f, 1.0f, 1.0f, white_alpha);
            glBegin(GL_QUADS);
            glVertex2f(0.0f,           0.0f);
            glVertex2f((float)g_win_w, 0.0f);
            glVertex2f((float)g_win_w, (float)g_win_h);
            glVertex2f(0.0f,           (float)g_win_h);
            glEnd();
        }

        glPopMatrix();
        glMatrixMode(GL_PROJECTION);
        glPopMatrix();
        glPopAttrib();

        SDL_GL_SwapWindow(g_win);
        SDL_Delay(16);
    }

    if (bg_tex) glDeleteTextures(1, &bg_tex);
    if (art_tex) glDeleteTextures(1, &art_tex);
    vog_debug_shutdown();
    vog_movie_shutdown();
    vog_audio_shutdown();
    vog_gfx_shutdown();
    _fend();
}

void _fflip(int32_t vwait) {
    (void)vwait;
    vog_gfx_poll_events();
    vog_hd_toggle_tick();
    if (g_is_3d_mode && g_gl_caps.gl_active && g_origin_x == 0 && g_origin_y == 0) {
        int saved_ox = g_origin_x, saved_oy = g_origin_y;
        uint8_t sr = g_col_r, sg = g_col_g, sb = g_col_b;
        g_origin_x = 0; g_origin_y = 0;
        if (g_vog_cfg.cheats) {
            if (g_vog_cfg.arrow) vog_arrow_draw_3d();
            vog_cheats_draw_hud();
        }
        vog_debug_draw_hud();
        vog_savestate_draw_hud();
        g_origin_x = saved_ox; g_origin_y = saved_oy;
        g_col_r = sr; g_col_g = sg; g_col_b = sb;
    }
    if (g_vog_cfg.cheats && g_gl_caps.gl_active) {
        int saved_ox = g_origin_x, saved_oy = g_origin_y;
        uint8_t sr = g_col_r, sg = g_col_g, sb = g_col_b;
        g_origin_x = 0; g_origin_y = 0;
        vog_hd_toggle_draw_hud();
        g_origin_x = saved_ox; g_origin_y = saved_oy;
        g_col_r = sr; g_col_g = sg; g_col_b = sb;
    }
    if (g_gl_caps.gl_active) {
        if (g_movie_bars_drawn_this_frame) {
            g_movie_bars_drawn_this_frame = false;
        } else if (g_outer_bars_need_clear > 0) {
            if (g_hd_wide_active && g_hd_evw > 0 && g_hd_evh > 0) {
                clear_outer_bars_black(g_hd_evx, g_hd_evy, g_hd_evw, g_hd_evh);
            } else {
                int vx, vy, vw, vh;
                float ox0, oy0, ox1, oy1;
                gfx_get_2d_view(&vx, &vy, &vw, &vh, &ox0, &oy0, &ox1, &oy1);
                (void)ox0; (void)oy0; (void)ox1; (void)oy1;
                clear_outer_bars_black(vx, vy, vw, vh);
            }
            g_outer_bars_need_clear--;
        }
    }
    if (g_vog_cfg.smoke_frames > 0 && g_flip_count + 1 >= g_vog_cfg.smoke_frames && g_vog_cfg.dump_frame) {
        dump_framebuffer_ppm(g_vog_cfg.dump_frame);
    }
    /* Trigger Shift -> / -> Ctrl freeze easter egg once the complete backbuffer frame is ready */
    if (vog_easter_egg_is_pending() && !g_vog_cfg.headless && g_gl_caps.gl_active && g_win) {
        (void)vog_easter_egg_consume_pending();
        vog_gfx_run_easter_freeze();
    }
    if (g_gl_caps.gl_active && g_win) {
        SDL_GL_SwapWindow(g_win);
    }
    vog_clock_tick_flip();
    g_flip_count++;
    if (g_vog_cfg.smoke_frames > 0 && g_flip_count >= g_vog_cfg.smoke_frames) {
        fprintf(stderr, "[Smoke] Completed %d Flip() frames cleanly!\n", g_flip_count);
        _fend();
    }
}

void _fshowpointer(void) { if (!g_vog_cfg.headless) SDL_ShowCursor(SDL_ENABLE); }
void _fhidepointer(void) { if (!g_vog_cfg.headless) SDL_ShowCursor(SDL_DISABLE); }

/* ==========================================================================
 * 2D Drawing Primitives & Text (rendered directly in OpenGL 2.1 ortho!)
 * ========================================================================== */

void _fcolor(int32_t red, int32_t green, int32_t blue) {
    g_col_r = (uint8_t)(red < 0 ? 0 : (red > 255 ? 255 : red));
    g_col_g = (uint8_t)(green < 0 ? 0 : (green > 255 ? 255 : green));
    g_col_b = (uint8_t)(blue < 0 ? 0 : (blue > 255 ? 255 : blue));
}

void _fclscolor(int32_t red, int32_t green, int32_t blue) {
    g_cls_r = (uint8_t)(red < 0 ? 0 : (red > 255 ? 255 : red));
    g_cls_g = (uint8_t)(green < 0 ? 0 : (green > 255 ? 255 : green));
    g_cls_b = (uint8_t)(blue < 0 ? 0 : (blue > 255 ? 255 : blue));
}

void _forigin(int32_t x, int32_t y) { g_origin_x = x; g_origin_y = y; }

void _fcls(void) {
    g_hd_wide_active = false;
    if (!g_gl_caps.gl_active) return;
    glDisable(GL_SCISSOR_TEST);
    glViewport(0, 0, g_win_w, g_win_h);
    glClearColor(0.0f, 0.0f, 0.0f, 1.0f);
    glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
    if (g_cls_r != 0 || g_cls_g != 0 || g_cls_b != 0) {
        glEnable(GL_SCISSOR_TEST);
        glScissor(g_vp_x, g_vp_y, g_vp_w, g_vp_h);
        glClearColor(g_cls_r / 255.0f, g_cls_g / 255.0f, g_cls_b / 255.0f, 1.0f);
        glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
        glDisable(GL_SCISSOR_TEST);
    }
}

void _frect(int32_t x, int32_t y, int32_t width, int32_t height, int32_t solid) {
    if (!g_gl_caps.gl_active) return;
    begin_2d_ortho();
    glDisable(GL_TEXTURE_2D);
    glColor4ub(g_col_r, g_col_g, g_col_b, 255);
    float x0 = (float)(x + g_origin_x), y0 = (float)(y + g_origin_y);
    float x1 = x0 + (float)width, y1 = y0 + (float)height;
    glBegin(solid ? GL_QUADS : GL_LINE_LOOP);
    glVertex2f(x0, y0); glVertex2f(x1, y0); glVertex2f(x1, y1); glVertex2f(x0, y1);
    glEnd();
}

void _fline(int32_t x1, int32_t y1, int32_t x2, int32_t y2) {
    if (!g_gl_caps.gl_active) return;
    begin_2d_ortho();
    glDisable(GL_TEXTURE_2D);
    glColor4ub(g_col_r, g_col_g, g_col_b, 255);
    glBegin(GL_LINES);
    glVertex2f((float)(x1 + g_origin_x), (float)(y1 + g_origin_y));
    glVertex2f((float)(x2 + g_origin_x), (float)(y2 + g_origin_y));
    glEnd();
}

void _ftext(int32_t x, int32_t y, BBStr *text, int32_t centre_x, int32_t centre_y) {
    if (!text || text->len <= 0 || !g_gl_caps.gl_active) {
        __bbStrRelease(text);
        return;
    }
    int32_t font_h = vog_font_current();
    if (font_h < 0 || font_h >= MAX_FONT_ATLASES) font_h = 0;
    int32_t fh = _ffontheight();
    int total_w = 0;
    FontAtlas *fa = &g_font_atlases[font_h];
    for (int32_t i = 0; i < text->len; i++) {
        uint8_t ch = (uint8_t)text->data[i];
        const GlyphBmp *gb = vog_font_get_glyph(font_h, ch);
        font_atlas_ensure_glyph(font_h, ch, gb, fa);
        total_w += gb->advance;
    }
    if (fa->tex_id) {
        int draw_x = x - (centre_x ? total_w / 2 : 0) + g_origin_x;
        int draw_y = y - (centre_y ? fh / 2 : 0) + g_origin_y;
        begin_2d_ortho();
        glEnable(GL_TEXTURE_2D);
        glBindTexture(GL_TEXTURE_2D, fa->tex_id);
        glTexEnvi(GL_TEXTURE_ENV, GL_TEXTURE_ENV_MODE, GL_MODULATE);
        glColor4ub(g_col_r, g_col_g, g_col_b, 255);
        glBegin(GL_QUADS);
        int pen_x = draw_x;
        for (int32_t i = 0; i < text->len; i++) {
            uint8_t ch = (uint8_t)text->data[i];
            const GlyphBmp *gb = vog_font_get_glyph(font_h, ch);
            const FontAtlasGlyph *ag = &fa->glyphs[ch];
            if (ag->has_pixels) {
                float inv_ss = (gb->ss > 0) ? (1.0f / (float)gb->ss) : 1.0f;
                float x0 = (float)pen_x + (float)gb->xoff * inv_ss;
                float y0 = (float)draw_y + (float)gb->yoff * inv_ss;
                float x1 = x0 + (float)gb->w * inv_ss;
                float y1 = y0 + (float)gb->h * inv_ss;
                glTexCoord2f(ag->u0, ag->v0); glVertex2f(x0, y0);
                glTexCoord2f(ag->u1, ag->v0); glVertex2f(x1, y0);
                glTexCoord2f(ag->u1, ag->v1); glVertex2f(x1, y1);
                glTexCoord2f(ag->u0, ag->v1); glVertex2f(x0, y1);
            }
            pen_x += gb->advance;
        }
        glEnd();
        glDisable(GL_TEXTURE_2D);
    }
    __bbStrRelease(text);
}

/* ==========================================================================
 * 2D Blitz3D Images
 * ========================================================================== */

static int32_t alloc_image_slot(void) {
    for (int32_t i = 1; i < MAX_IMAGES; i++) {
        if (!g_images[i].used) {
            memset(&g_images[i], 0, sizeof(BBImage));
            g_images[i].used = true;
            return i;
        }
    }
    return 0;
}

int32_t _floadimage(BBStr *bmpfile) {
    char path[1024];
    bool ok = vog_resolve_path(vog_str_cstr(bmpfile), path, sizeof(path), false);
    __bbStrRelease(bmpfile);
    if (!ok) return 0;

    int w = 0, h = 0;
    uint8_t *rgba = vog_img_load_rgba(path, &w, &h);
    if (!rgba) return 0;

    int32_t slot = alloc_image_slot();
    if (!slot) { vog_img_free(rgba); return 0; }
    BBImage *im = &g_images[slot];
    im->w = w; im->h = h;
    im->rgba = rgba;
    im->dirty_gl = true;

    /* Check for optional user-reconstructed HD / 16:9 override image.
     * Keep logical im->w, im->h identical to original retail image so all
     * menu hitboxes, Origin() offsets, and ImagesCollide() stay 100% exact! */
    char hd_path[1200];
    if (vog_resolve_hd_override(path, hd_path, sizeof(hd_path))) {
        int hdw = 0, hdh = 0;
        uint8_t *hd_rgba = vog_img_load_rgba(hd_path, &hdw, &hdh);
        if (hd_rgba && hdw > 0 && hdh > 0) {
            im->has_hd = true;
            im->hd_w = hdw;
            im->hd_h = hdh;
            im->hd_rgba = hd_rgba;
            if (g_vog_cfg.verbose) {
                fprintf(stderr, "[HD] Loaded override %s (%dx%d for logical %dx%d)\n",
                        hd_path, hdw, hdh, w, h);
            }
        } else if (hd_rgba) {
            vog_img_free(hd_rgba);
        }
    }
    /* Blitz3D default image mask color is black (0,0,0) for DrawImage; DrawBlock ignores mask */
    return slot;
}

bool vog_gfx_image_get_hd_info(int32_t image, int *out_hd_w, int *out_hd_h) {
    if (image <= 0 || image >= MAX_IMAGES || !g_images[image].used || !g_images[image].has_hd) return false;
    if (out_hd_w) *out_hd_w = g_images[image].hd_w;
    if (out_hd_h) *out_hd_h = g_images[image].hd_h;
    return true;
}

int32_t _fcreateimage(int32_t width, int32_t height, int32_t frames) {
    (void)frames;
    if (width <= 0 || height <= 0) return 0;
    int32_t slot = alloc_image_slot();
    if (!slot) return 0;
    g_images[slot].w = width;
    g_images[slot].h = height;
    size_t npix = (size_t)width * (size_t)height;
    uint8_t *rgba = (uint8_t *)calloc(npix, 4);
    if (rgba) {
        /* Blitz3D CreateImage initializes to opaque black (0,0,0,255); DrawImage/ImagesCollide apply mask color */
        for (size_t i = 0; i < npix; i++) rgba[i * 4 + 3] = 255;
    }
    g_images[slot].rgba = rgba;
    g_images[slot].dirty_gl = true;
    return slot;
}

void _ffreeimage(int32_t image) {
    if (image <= 0 || image >= MAX_IMAGES || !g_images[image].used) return;
    if (g_gl_caps.gl_active) {
        if (g_images[image].gl_id_opaque)    glDeleteTextures(1, &g_images[image].gl_id_opaque);
        if (g_images[image].gl_id_masked)    glDeleteTextures(1, &g_images[image].gl_id_masked);
        if (g_images[image].hd_gl_id_opaque) glDeleteTextures(1, &g_images[image].hd_gl_id_opaque);
        if (g_images[image].hd_gl_id_masked) glDeleteTextures(1, &g_images[image].hd_gl_id_masked);
    }
    vog_img_free(g_images[image].rgba);
    vog_img_free(g_images[image].hd_rgba);
    memset(&g_images[image], 0, sizeof(BBImage));
}

int32_t _fimagewidth(int32_t image)  { return (image > 0 && image < MAX_IMAGES && g_images[image].used) ? g_images[image].w : 0; }
int32_t _fimageheight(int32_t image) { return (image > 0 && image < MAX_IMAGES && g_images[image].used) ? g_images[image].h : 0; }

void _fmidhandle(int32_t image) {
    if (image > 0 && image < MAX_IMAGES && g_images[image].used) {
        g_images[image].hx = g_images[image].w / 2;
        g_images[image].hy = g_images[image].h / 2;
    }
}

void _fmaskimage(int32_t image, int32_t red, int32_t green, int32_t blue) {
    if (image <= 0 || image >= MAX_IMAGES || !g_images[image].used || !g_images[image].rgba) return;
    BBImage *im = &g_images[image];
    im->mask_set = true;
    im->mask_r = (uint8_t)red; im->mask_g = (uint8_t)green; im->mask_b = (uint8_t)blue;
    size_t n = (size_t)im->w * (size_t)im->h;
    for (size_t i = 0; i < n; i++) {
        uint8_t *p = im->rgba + i * 4;
        if (p[0] == im->mask_r && p[1] == im->mask_g && p[2] == im->mask_b) p[3] = 0;
    }
    bool want_hd = (im->from_grab || (!g_vog_cfg.no_hd && !g_vog_cfg.hd_classic)) &&
                   im->has_hd && im->hd_rgba && im->hd_w > 0 && im->hd_h > 0;
    if (want_hd) {
        size_t hn = (size_t)im->hd_w * (size_t)im->hd_h;
        for (size_t i = 0; i < hn; i++) {
            uint8_t *p = im->hd_rgba + i * 4;
            if (p[0] == im->mask_r && p[1] == im->mask_g && p[2] == im->mask_b) p[3] = 0;
        }
    }
    im->dirty_gl = true;
}

void _fscaleimage(int32_t image, float xscale, float yscale) {
    if (image <= 0 || image >= MAX_IMAGES || !g_images[image].used || !g_images[image].rgba) return;
    BBImage *im = &g_images[image];
    bool want_hd = (im->from_grab || (!g_vog_cfg.no_hd && !g_vog_cfg.hd_classic)) &&
                   im->has_hd && im->hd_rgba && im->hd_w > 0 && im->hd_h > 0;
    if (want_hd) {
        if (xscale < 0.0f) {
            for (int y = 0; y < im->hd_h; y++) {
                uint8_t *row = im->hd_rgba + (size_t)y * (size_t)im->hd_w * 4;
                for (int x = 0; x < im->hd_w / 2; x++) {
                    uint8_t *a = row + (size_t)x * 4;
                    uint8_t *b = row + (size_t)(im->hd_w - 1 - x) * 4;
                    for (int c = 0; c < 4; c++) { uint8_t t = a[c]; a[c] = b[c]; b[c] = t; }
                }
            }
        }
        if (yscale < 0.0f) {
            size_t row_bytes = (size_t)im->hd_w * 4;
            uint8_t *tmp_row = (uint8_t *)malloc(row_bytes);
            if (tmp_row) {
                for (int y = 0; y < im->hd_h / 2; y++) {
                    uint8_t *ra = im->hd_rgba + (size_t)y * row_bytes;
                    uint8_t *rb = im->hd_rgba + (size_t)(im->hd_h - 1 - y) * row_bytes;
                    memcpy(tmp_row, ra, row_bytes);
                    memcpy(ra, rb, row_bytes);
                    memcpy(rb, tmp_row, row_bytes);
                }
                free(tmp_row);
            }
        }
    }
    int nw = (int)lrintf((float)im->w * fabsf(xscale));
    int nh = (int)lrintf((float)im->h * fabsf(yscale));
    if (nw < 1) nw = 1;
    if (nh < 1) nh = 1;
    if (nw > 4096) nw = 4096;
    if (nh > 4096) nh = 4096;
    uint8_t *dst = (uint8_t *)malloc((size_t)nw * (size_t)nh * 4);
    for (int y = 0; y < nh; y++) {
        int sy = (y * im->h) / nh;
        for (int x = 0; x < nw; x++) {
            int sx = (x * im->w) / nw;
            memcpy(dst + ((size_t)y * (size_t)nw + (size_t)x) * 4, im->rgba + ((size_t)sy * (size_t)im->w + (size_t)sx) * 4, 4);
        }
    }
    free(im->rgba);
    im->rgba = dst;
    im->w = nw; im->h = nh;
    /* Match Blitz3D ScaleImage (0x100143c1 -> 0x10012518): scale handle offset proportionally! */
    im->hx = (int)lrintf((float)im->hx * fabsf(xscale));
    im->hy = (int)lrintf((float)im->hy * fabsf(yscale));
    im->dirty_gl = true;
}

static void draw_image_common(int32_t image, int32_t x, int32_t y, bool opaque_block) {
    if (!g_gl_caps.gl_active || image <= 0 || image >= MAX_IMAGES || !g_images[image].used) return;
    BBImage *im = &g_images[image];
    ensure_image_gl(im, !opaque_block);

    bool use_hd = (im->from_grab || (!g_vog_cfg.no_hd && !g_vog_cfg.hd_classic)) &&
                  im->has_hd && ((opaque_block ? im->hd_gl_id_opaque : im->hd_gl_id_masked) != 0);
    GLuint tid = use_hd
        ? (opaque_block ? im->hd_gl_id_opaque : im->hd_gl_id_masked)
        : (opaque_block ? im->gl_id_opaque : im->gl_id_masked);
    if (!tid) return;
    float u_max = use_hd ? im->hd_u_max : im->u_max;
    float v_max = use_hd ? im->hd_v_max : im->v_max;

    /* Full-screen GrabImage redraw captured while a widescreen 16:9 HD background was active */
    if (opaque_block && im->from_grab && x == 0 && y == 0 && im->w == g_gfx_w && im->h == g_gfx_h &&
        use_hd && im->grab_evw > 0 && im->grab_evh > 0) {
        update_viewport();
        glViewport(im->grab_evx, im->grab_evy, im->grab_evw, im->grab_evh);
        glEnable(GL_SCISSOR_TEST);
        glScissor(im->grab_evx, im->grab_evy, im->grab_evw, im->grab_evh);
        glDisable(GL_DEPTH_TEST);
        glDisable(GL_LIGHTING);
        glDisable(GL_FOG);
        glDisable(GL_CULL_FACE);
        glDisable(GL_ALPHA_TEST);
        glDisable(GL_BLEND);
        if (g_gl_caps.has_multitex) {
            g_glActiveTexture(GL_TEXTURE1);
            glDisable(GL_TEXTURE_2D);
            glMatrixMode(GL_TEXTURE);
            glLoadIdentity();
            g_glActiveTexture(GL_TEXTURE0);
        }
        glMatrixMode(GL_TEXTURE);
        glLoadIdentity();
        glMatrixMode(GL_PROJECTION);
        glLoadIdentity();
        glOrtho(0.0, 1.0, 1.0, 0.0, -1.0, 1.0);
        glMatrixMode(GL_MODELVIEW);
        glLoadIdentity();
        glEnable(GL_TEXTURE_2D);
        glBindTexture(GL_TEXTURE_2D, tid);
        glColor4f(1.0f, 1.0f, 1.0f, 1.0f);
        glBegin(GL_QUADS);
        glTexCoord2f(0.0f,  0.0f);  glVertex2f(0.0f, 0.0f);
        glTexCoord2f(u_max, 0.0f);  glVertex2f(1.0f, 0.0f);
        glTexCoord2f(u_max, v_max); glVertex2f(1.0f, 1.0f);
        glTexCoord2f(0.0f,  v_max); glVertex2f(0.0f, 1.0f);
        glEnd();
        glDisable(GL_TEXTURE_2D);
        g_hd_wide_active = true;
        g_hd_evx = im->grab_evx; g_hd_evy = im->grab_evy;
        g_hd_evw = im->grab_evw; g_hd_evh = im->grab_evh;
        return;
    }

    /* Check if this HD override extends a 4:3 still horizontally (e.g. 16:9 widescreen art
     * replacing the black pillarbox bars while keeping the center 4:3 region 1:1 aligned!) */
    bool is_hd_wide = false;
    float pad_x = 0.0f;
    if (use_hd && !im->from_grab && im->w > 0 && im->h > 0 && im->hd_w > 0 && im->hd_h > 0) {
        float orig_aspect = (float)im->w / (float)im->h;
        float hd_aspect = (float)im->hd_w / (float)im->hd_h;
        if (hd_aspect > orig_aspect + 0.05f) {
            is_hd_wide = true;
            float hd_logical_w = (float)im->h * hd_aspect;
            pad_x = (hd_logical_w - (float)im->w) * 0.5f;
        }
    }

    if (is_hd_wide) {
        update_viewport();
        int vx, vy, vw, vh;
        float ox0, oy0, ox1, oy1;
        gfx_get_2d_view(&vx, &vy, &vw, &vh, &ox0, &oy0, &ox1, &oy1);
        float ow = (ox1 - ox0 > 1.0f) ? (ox1 - ox0) : 1.0f;
        float sx = (float)vw / ow;
        int want_pad_px = (int)lrintf(pad_x * sx);
        int avail_l = (vx > 0) ? vx : 0;
        int avail_r = (g_win_w > vx + vw) ? (g_win_w - (vx + vw)) : 0;
        int add_l = (avail_l < want_pad_px) ? avail_l : want_pad_px;
        int add_r = (avail_r < want_pad_px) ? avail_r : want_pad_px;
        int evx = vx - add_l;
        int evy = vy;
        int evw = vw + add_l + add_r;
        int evh = vh;
        float eox0 = ox0 - ((sx > 0.0f) ? ((float)add_l / sx) : 0.0f);
        float eox1 = ox1 + ((sx > 0.0f) ? ((float)add_r / sx) : 0.0f);

        if (evx > 0 || evx + evw < g_win_w) {
            glEnable(GL_SCISSOR_TEST);
            glClearColor(0.0f, 0.0f, 0.0f, 1.0f);
            if (evx > 0) {
                glScissor(0, 0, evx, g_win_h);
                glClear(GL_COLOR_BUFFER_BIT);
            }
            if (evx + evw < g_win_w) {
                glScissor(evx + evw, 0, g_win_w - (evx + evw), g_win_h);
                glClear(GL_COLOR_BUFFER_BIT);
            }
        }

        glViewport(evx, evy, evw, evh);
        glEnable(GL_SCISSOR_TEST);
        glScissor(evx, evy, evw, evh);
        glDisable(GL_DEPTH_TEST);
        glDisable(GL_LIGHTING);
        glDisable(GL_FOG);
        glDisable(GL_CULL_FACE);
        glDisable(GL_ALPHA_TEST);
        if (opaque_block) glDisable(GL_BLEND);
        else { glEnable(GL_BLEND); glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA); }
        if (g_gl_caps.has_multitex) {
            g_glActiveTexture(GL_TEXTURE1);
            glDisable(GL_TEXTURE_2D);
            glMatrixMode(GL_TEXTURE);
            glLoadIdentity();
            g_glActiveTexture(GL_TEXTURE0);
        }
        glMatrixMode(GL_TEXTURE);
        glLoadIdentity();
        glMatrixMode(GL_PROJECTION);
        glLoadIdentity();
        glOrtho((double)eox0, (double)eox1, (double)oy1, (double)oy0, -1.0, 1.0);
        glMatrixMode(GL_MODELVIEW);
        glLoadIdentity();

        glEnable(GL_TEXTURE_2D);
        glBindTexture(GL_TEXTURE_2D, tid);
        glColor4f(1.0f, 1.0f, 1.0f, 1.0f);
        float x0 = (float)(x - im->hx + g_origin_x) - pad_x;
        float y0 = (float)(y - im->hy + g_origin_y);
        float x1 = (float)(x - im->hx + g_origin_x + im->w) + pad_x;
        float y1 = y0 + (float)im->h;
        glBegin(GL_QUADS);
        glTexCoord2f(0.0f,  0.0f);  glVertex2f(x0, y0);
        glTexCoord2f(u_max, 0.0f);  glVertex2f(x1, y0);
        glTexCoord2f(u_max, v_max); glVertex2f(x1, y1);
        glTexCoord2f(0.0f,  v_max); glVertex2f(x0, y1);
        glEnd();
        glDisable(GL_TEXTURE_2D);

        g_hd_wide_active = true;
        g_hd_evx = evx; g_hd_evy = evy; g_hd_evw = evw; g_hd_evh = evh;
        return;
    }

    /* Transitioning from an HD widescreen still to an unpatched full-screen 4:3 still:
     * clear stale left/right wings across all swapchain buffers so clean black bars return! */
    if (!use_hd && g_hd_wide_active && x == 0 && y == 0) {
        int sub_w = (g_origin_x > 0 && g_gfx_w > 2 * g_origin_x) ? (g_gfx_w - 2 * g_origin_x) : g_gfx_w;
        int sub_h = (g_origin_y > 0 && g_gfx_h > 2 * g_origin_y) ? (g_gfx_h - 2 * g_origin_y) : g_gfx_h;
        if (im->w >= sub_w && im->h >= sub_h) {
            int vx, vy, vw, vh;
            float ox0, oy0, ox1, oy1;
            gfx_get_2d_view(&vx, &vy, &vw, &vh, &ox0, &oy0, &ox1, &oy1);
            (void)ox0; (void)oy0; (void)ox1; (void)oy1;
            clear_outer_bars_black(vx, vy, vw, vh);
            g_hd_wide_active = false;
            g_outer_bars_need_clear = 3;
        }
    }

    begin_2d_ortho();
    if (opaque_block) glDisable(GL_BLEND);
    glEnable(GL_TEXTURE_2D);
    glBindTexture(GL_TEXTURE_2D, tid);
    glColor4f(1.0f, 1.0f, 1.0f, 1.0f);
    float x0, y0, x1, y1;
    if (opaque_block && im->from_grab && x == 0 && y == 0 && im->w == g_gfx_w && im->h == g_gfx_h) {
        /* Full-screen GrabImage redraw (e.g. ESC "Abandonar o Jogo?" popup background):
         * cover the exact captured 2D ortho rect without double-shifting by Origin(ox, oy)! */
        int vx, vy, vw, vh;
        gfx_get_2d_view(&vx, &vy, &vw, &vh, &x0, &y0, &x1, &y1);
        (void)vx; (void)vy; (void)vw; (void)vh;
    } else {
        x0 = (float)(x - im->hx + g_origin_x);
        y0 = (float)(y - im->hy + g_origin_y);
        x1 = x0 + (float)im->w;
        y1 = y0 + (float)im->h;
    }
    glBegin(GL_QUADS);
    glTexCoord2f(0.0f,  0.0f);  glVertex2f(x0, y0);
    glTexCoord2f(u_max, 0.0f);  glVertex2f(x1, y0);
    glTexCoord2f(u_max, v_max); glVertex2f(x1, y1);
    glTexCoord2f(0.0f,  v_max); glVertex2f(x0, y1);
    glEnd();
    glDisable(GL_TEXTURE_2D);
}

void _fdrawimage(int32_t image, int32_t x, int32_t y, int32_t frame) {
    (void)frame;
    draw_image_common(image, x, y, false);
}

void _fdrawblock(int32_t image, int32_t x, int32_t y, int32_t frame) {
    (void)frame;
    draw_image_common(image, x, y, true);
}

void _fgrabimage(int32_t image, int32_t x, int32_t y, int32_t frame) {
    (void)frame;
    if (!g_gl_caps.gl_active || image <= 0 || image >= MAX_IMAGES || !g_images[image].used) return;
    BBImage *im = &g_images[image];
    if (!im->rgba || g_gfx_w <= 0 || g_gfx_h <= 0) return;
    int vx, vy, vw, vh;
    float ox0, oy0, ox1, oy1;
    gfx_get_2d_view(&vx, &vy, &vw, &vh, &ox0, &oy0, &ox1, &oy1);
    (void)ox0; (void)oy0; (void)ox1; (void)oy1;
    if (vw <= 0 || vh <= 0) return;
    int rx, sw, sh, gl_y;
    bool grab_wide = false;
    if (x == 0 && y == 0 && im->w == g_gfx_w && im->h == g_gfx_h) {
        /* Full-canvas capture (ESC popup / menu movie): preserve active 16:9 HD wings if drawn! */
        if (g_hd_wide_active && g_hd_evw > 0 && g_hd_evh > 0) {
            rx = g_hd_evx;
            gl_y = g_hd_evy;
            sw = g_hd_evw;
            sh = g_hd_evh;
            grab_wide = true;
        } else {
            rx = vx;
            gl_y = vy;
            sw = vw;
            sh = vh;
        }
    } else {
        rx = vx + (x * vw) / g_gfx_w;
        int ry_top = (g_win_h - vy - vh) + (y * vh) / g_gfx_h;
        sw = (im->w * vw) / g_gfx_w; if (sw < 1) sw = 1;
        sh = (im->h * vh) / g_gfx_h; if (sh < 1) sh = 1;
        gl_y = g_win_h - ry_top - sh;
    }
    if (gl_y < 0) gl_y = 0;
    if (rx < 0) rx = 0;
    if (rx + sw > g_win_w) sw = g_win_w - rx;
    if (gl_y + sh > g_win_h) sh = g_win_h - gl_y;
    if (sw <= 0 || sh <= 0) return;
    uint8_t *tmp = (uint8_t *)calloc((size_t)sw * (size_t)sh, 4);
    glPixelStorei(GL_PACK_ALIGNMENT, 1);
    glReadBuffer(g_cur_buffer == 1 ? GL_FRONT : GL_BACK);
    glReadPixels(rx, gl_y, sw, sh, GL_RGBA, GL_UNSIGNED_BYTE, tmp);
    for (int row = 0; row < im->h; row++) {
        int srow = sh - 1 - ((row * sh) / im->h);
        if (srow < 0) srow = 0; else if (srow >= sh) srow = sh - 1;
        uint8_t *dst = im->rgba + (size_t)row * (size_t)im->w * 4;
        const uint8_t *src = tmp + (size_t)srow * (size_t)sw * 4;
        for (int col = 0; col < im->w; col++) {
            int scol = (col * sw) / im->w;
            memcpy(dst + (size_t)col * 4, src + (size_t)scol * 4, 4);
        }
    }
    vog_img_free(im->hd_rgba);
    im->hd_rgba = NULL;
    im->has_hd = false;
    im->grab_evx = im->grab_evy = im->grab_evw = im->grab_evh = 0;
    if (grab_wide) {
        uint8_t *hd_buf = (uint8_t *)malloc((size_t)sw * (size_t)sh * 4);
        if (hd_buf) {
            for (int row = 0; row < sh; row++) {
                memcpy(hd_buf + (size_t)row * (size_t)sw * 4,
                       tmp + (size_t)(sh - 1 - row) * (size_t)sw * 4,
                       (size_t)sw * 4);
            }
            im->hd_rgba = hd_buf;
            im->hd_w = sw;
            im->hd_h = sh;
            im->has_hd = true;
            im->grab_evx = rx; im->grab_evy = gl_y;
            im->grab_evw = sw; im->grab_evh = sh;
        }
    }
    free(tmp);
    im->from_grab = true;
    im->dirty_gl = true;
}

int32_t _fimagescollide(int32_t image1, int32_t x1, int32_t y1, int32_t frame1,
                        int32_t image2, int32_t x2, int32_t y2, int32_t frame2) {
    (void)frame1; (void)frame2;
    if (image1 <= 0 || image1 >= MAX_IMAGES || !g_images[image1].used) return 0;
    if (image2 <= 0 || image2 >= MAX_IMAGES || !g_images[image2].used) return 0;
    BBImage *a = &g_images[image1], *b = &g_images[image2];
    int ax0 = x1 - a->hx, ay0 = y1 - a->hy, ax1 = ax0 + a->w, ay1 = ay0 + a->h;
    int bx0 = x2 - b->hx, by0 = y2 - b->hy, bx1 = bx0 + b->w, by1 = by0 + b->h;
    int ix0 = ax0 > bx0 ? ax0 : bx0, iy0 = ay0 > by0 ? ay0 : by0;
    int ix1 = ax1 < bx1 ? ax1 : bx1, iy1 = ay1 < by1 ? ay1 : by1;
    if (ix0 >= ix1 || iy0 >= iy1) return 0;
    /* Pixel-accurate mask+alpha check matching Blitz3D gxCanvas::collide (0x100253d9):
     * default mask color is pure black (0,0,0) unless MaskImage changed it! */
    uint8_t amr = a->mask_set ? a->mask_r : 0, amg = a->mask_set ? a->mask_g : 0, amb = a->mask_set ? a->mask_b : 0;
    uint8_t bmr = b->mask_set ? b->mask_r : 0, bmg = b->mask_set ? b->mask_g : 0, bmb = b->mask_set ? b->mask_b : 0;
    for (int y = iy0; y < iy1; y++) {
        for (int x = ix0; x < ix1; x++) {
            const uint8_t *pa = a->rgba + ((size_t)(y - ay0) * (size_t)a->w + (size_t)(x - ax0)) * 4;
            const uint8_t *pb = b->rgba + ((size_t)(y - by0) * (size_t)b->w + (size_t)(x - bx0)) * 4;
            bool a_solid = (pa[3] > 0) && !(pa[0] == amr && pa[1] == amg && pa[2] == amb);
            bool b_solid = (pb[3] > 0) && !(pb[0] == bmr && pb[1] == bmg && pb[2] == bmb);
            if (a_solid && b_solid) return 1;
        }
    }
    return 0;
}

int32_t _floadbuffer(int32_t buffer, BBStr *bmpfile) {
    (void)buffer;
    int32_t im = _floadimage(bmpfile);
    if (!im) return 0;
    _fdrawblock(im, 0, 0, 0);
    _ffreeimage(im);
    return 1;
}

int32_t _fsavebuffer(int32_t buffer, BBStr *bmpfile) {
    (void)buffer;
    __bbStrRelease(bmpfile);
    return 1;
}

/* LoaderMatrix (0x100066c4): stores per-extension 3x3 conversion matrix (column basis i,j,k) */
typedef struct LoaderMatEntry {
    char ext[16];
    float m[9]; /* [ix,iy,iz, jx,jy,jz, kx,ky,kz] */
} LoaderMatEntry;

static LoaderMatEntry g_loader_mats[16];
static int g_loader_mat_count = 0;

static void loader_mat_ensure_defaults(void) {
    if (g_loader_mat_count > 0) return;
    /* Blitz3D default 3DS conversion matrix (0x1000bbb4): (x, z, y) */
    snprintf(g_loader_mats[0].ext, sizeof(g_loader_mats[0].ext), "3ds");
    static const float def3ds[9] = { 1,0,0, 0,0,1, 0,1,0 };
    memcpy(g_loader_mats[0].m, def3ds, sizeof(def3ds));
    g_loader_mat_count = 1;
}

bool vog_get_loader_matrix(const char *ext, float m[9]) {
    loader_mat_ensure_defaults();
    if (!ext) return false;
    if (*ext == '.') ext++;
    for (int i = 0; i < g_loader_mat_count; i++) {
        if (strcasecmp(g_loader_mats[i].ext, ext) == 0) {
            memcpy(m, g_loader_mats[i].m, 9 * sizeof(float));
            return true;
        }
    }
    return false;
}

void _floadermatrix(BBStr *file_ext, float xx, float xy, float xz, float yx, float yy, float yz, float zx, float zy, float zz) {
    loader_mat_ensure_defaults();
    const char *raw = vog_str_cstr(file_ext);
    if (raw && *raw == '.') raw++;
    if (raw && raw[0]) {
        int slot = -1;
        for (int i = 0; i < g_loader_mat_count; i++) {
            if (strcasecmp(g_loader_mats[i].ext, raw) == 0) { slot = i; break; }
        }
        if (slot < 0 && g_loader_mat_count < 16) slot = g_loader_mat_count++;
        if (slot >= 0) {
            snprintf(g_loader_mats[slot].ext, sizeof(g_loader_mats[slot].ext), "%s", raw);
            float *m = g_loader_mats[slot].m;
            m[0] = xx; m[1] = xy; m[2] = xz;
            m[3] = yx; m[4] = yy; m[5] = yz;
            m[6] = zx; m[7] = zy; m[8] = zz;
        }
    }
    __bbStrRelease(file_ext);
}
