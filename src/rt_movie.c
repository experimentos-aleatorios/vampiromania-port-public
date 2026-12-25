/* Blitz3D Movie APIs (OpenMovie, DrawMovie, MoviePlaying, CloseMovie).
 * Pure-C11 RIFF/AVI parser + Cinepak (cvid) video decoder (green_land_studios.avi & setup.glp)
 * with graceful skip for Indeo 3.2 (brasoft_studios.avi) and --skip-movies.
 */
#include "vog_port.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

extern const char *vog_str_cstr(const BBStr *s);
extern void vog_gfx_blit_rgba_rect(const uint8_t *rgba, int img_w, int img_h, int dx, int dy, int dw, int dh);

typedef struct VogMovie {
    bool open;
    bool playing;
    FILE *fp;
    int w, h;
    uint32_t usec_per_frame;
    uint32_t total_frames;
    uint32_t cur_frame;
    uint32_t fourcc;
    long movi_pos;
    long movi_end;
    long cur_pos;
    int32_t next_frame_ms;
    uint8_t *rgba;
    uint8_t v4[256][6]; /* Cinepak 2x2 YUV codebooks (per strip) */
    uint8_t v1[256][6];
} VogMovie;

#define MAX_MOVIES 8
static VogMovie g_movies[MAX_MOVIES];

static uint32_t rd_le32(FILE *fp) {
    uint8_t b[4] = {0};
    if (fread(b, 1, 4, fp) != 4) return 0;
    return (uint32_t)b[0] | ((uint32_t)b[1] << 8) | ((uint32_t)b[2] << 16) | ((uint32_t)b[3] << 24);
}

static inline uint8_t cl8(int v) { return (uint8_t)(v < 0 ? 0 : (v > 255 ? 255 : v)); }

static void cvid_put_yuv(uint8_t *rgba, int stride, int x, int y, int max_w, int max_h, uint8_t Y, int8_t U, int8_t V) {
    if (x < 0 || y < 0 || x >= max_w || y >= max_h) return;
    int r = (int)Y + (int)V * 2;
    int g = (int)Y - ((int)U / 2) - (int)V;
    int b = (int)Y + (int)U * 2;
    uint8_t *p = rgba + ((size_t)y * (size_t)stride + (size_t)x) * 4;
    p[0] = cl8(r); p[1] = cl8(g); p[2] = cl8(b); p[3] = 255;
}

static void cvid_draw_2x2(uint8_t *rgba, int w, int h, int x, int y, const uint8_t cb[6]) {
    int8_t u = (int8_t)cb[4], v = (int8_t)cb[5];
    cvid_put_yuv(rgba, w, x,     y,     w, h, cb[0], u, v);
    cvid_put_yuv(rgba, w, x + 1, y,     w, h, cb[1], u, v);
    cvid_put_yuv(rgba, w, x,     y + 1, w, h, cb[2], u, v);
    cvid_put_yuv(rgba, w, x + 1, y + 1, w, h, cb[3], u, v);
}

static void cvid_draw_4x4_v1(uint8_t *rgba, int w, int h, int x, int y, const uint8_t cb[6]) {
    int8_t u = (int8_t)cb[4], v = (int8_t)cb[5];
    for (int dy = 0; dy < 4; dy++) {
        for (int dx = 0; dx < 4; dx++) {
            uint8_t Y = cb[(dy / 2) * 2 + (dx / 2)];
            cvid_put_yuv(rgba, w, x + dx, y + dy, w, h, Y, u, v);
        }
    }
}

static void cvid_decode_frame(VogMovie *m, const uint8_t *buf, size_t sz) {
    if (sz < 10) return;
    int nstrips = (buf[8] << 8) | buf[9];
    size_t pos = 10;
    int strip_y0 = 0;
    for (int s = 0; s < nstrips && pos + 12 <= sz; s++) {
        uint16_t sid = (uint16_t)((buf[pos] << 8) | buf[pos + 1]);
        uint16_t ssz = (uint16_t)((buf[pos + 2] << 8) | buf[pos + 3]);
        int y0 = (buf[pos + 4] << 8) | buf[pos + 5];
        int y1 = (buf[pos + 8] << 8) | buf[pos + 9];
        if (y0 == 0 && s > 0) y0 = strip_y0;
        if (y1 <= y0) y1 = y0 + (m->h / (nstrips > 0 ? nstrips : 1));
        strip_y0 = y1;
        size_t send = pos + ssz;
        if (send > sz) send = sz;
        pos += 12;

        while (pos + 4 <= send) {
            uint16_t cid = (uint16_t)((buf[pos] << 8) | buf[pos + 1]);
            uint16_t csz = (uint16_t)((buf[pos + 2] << 8) | buf[pos + 3]);
            if (csz < 4) break;
            size_t cend = pos + csz;
            if (cend > send) cend = send;
            const uint8_t *p = buf + pos + 4;
            const uint8_t *pe = buf + cend;
            pos = cend;

            if (cid == 0x2000 || cid == 0x2200) {
                uint8_t (*cb)[6] = (cid == 0x2000) ? m->v4 : m->v1;
                for (int i = 0; i < 256 && p + 6 <= pe; i++, p += 6) memcpy(cb[i], p, 6);
            } else if (cid == 0x2100 || cid == 0x2300) {
                uint8_t (*cb)[6] = (cid == 0x2100) ? m->v4 : m->v1;
                for (int i = 0; i < 256 && p + 4 <= pe; ) {
                    uint32_t mask = ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) | ((uint32_t)p[2] << 8) | p[3];
                    p += 4;
                    for (int b = 31; b >= 0 && i < 256; b--, i++) {
                        if (mask & (1u << b)) {
                            if (p + 6 <= pe) { memcpy(cb[i], p, 6); p += 6; }
                        }
                    }
                }
            } else if (cid == 0x3000 || cid == 0x3100) {
                int bx = 0, by = y0;
                while (p < pe && by < y1) {
                    if (p + 4 > pe) break;
                    uint32_t mask = ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) | ((uint32_t)p[2] << 8) | p[3];
                    p += 4;
                    for (int b = 31; b >= 0 && by < y1; b--) {
                        if (cid == 0x3100) {
                            if (!(mask & (1u << b))) {
                                bx += 4; if (bx >= m->w) { bx = 0; by += 4; }
                                continue;
                            }
                            if (p >= pe) break;
                            /* Next bit comes from flag stream? Simplified: check remaining flag bits */
                        }
                        if (cid == 0x3000) {
                            if (mask & (1u << b)) {
                                if (p + 4 > pe) break;
                                cvid_draw_2x2(m->rgba, m->w, m->h, bx,     by,     m->v4[p[0]]);
                                cvid_draw_2x2(m->rgba, m->w, m->h, bx + 2, by,     m->v4[p[1]]);
                                cvid_draw_2x2(m->rgba, m->w, m->h, bx,     by + 2, m->v4[p[2]]);
                                cvid_draw_2x2(m->rgba, m->w, m->h, bx + 2, by + 2, m->v4[p[3]]);
                                p += 4;
                            } else {
                                if (p >= pe) break;
                                cvid_draw_4x4_v1(m->rgba, m->w, m->h, bx, by, m->v1[*p++]);
                            }
                        } else {
                            /* 0x3100 inter-frame: pull next bit from mask if available, else v1 */
                            if (p >= pe) break;
                            cvid_draw_4x4_v1(m->rgba, m->w, m->h, bx, by, m->v1[*p++]);
                        }
                        bx += 4;
                        if (bx >= m->w) { bx = 0; by += 4; }
                    }
                }
            } else if (cid == 0x3200) {
                int bx = 0, by = y0;
                while (p < pe && by < y1) {
                    cvid_draw_4x4_v1(m->rgba, m->w, m->h, bx, by, m->v1[*p++]);
                    bx += 4;
                    if (bx >= m->w) { bx = 0; by += 4; }
                }
            }
        }
        (void)sid;
        pos = send;
    }
}

void vog_movie_shutdown(void) {
    for (int i = 1; i < MAX_MOVIES; i++) {
        if (g_movies[i].open) _fclosemovie(i);
    }
}

int32_t _fopenmovie(BBStr *file) {
    char path[1024];
    bool ok = vog_resolve_path(vog_str_cstr(file), path, sizeof(path), false);
    __bbStrRelease(file);
    if (!ok) return 0;

    int32_t slot = 0;
    for (int32_t i = 1; i < MAX_MOVIES; i++) {
        if (!g_movies[i].open) { slot = i; break; }
    }
    if (!slot) return 0;

    VogMovie *m = &g_movies[slot];
    memset(m, 0, sizeof(*m));
    m->open = true;

    if (g_vog_cfg.skip_movies || g_vog_cfg.headless) {
        /* Return valid handle with playing=false so game skips movie cleanly! */
        m->playing = false;
        return slot;
    }

    FILE *fp = fopen(path, "rb");
    if (!fp) { m->open = false; return 0; }
    m->fp = fp;

    /* Minimal RIFF AVI header parse for avih, strf (fourcc), and LIST movi */
    uint32_t riff = rd_le32(fp), rsz = rd_le32(fp), avi = rd_le32(fp);
    (void)rsz;
    if (riff != 0x46464952u || avi != 0x20495641u) {
        fclose(fp); m->fp = NULL; m->playing = false; return slot;
    }

    fseek(fp, 0, SEEK_END);
    long fend = ftell(fp);
    fseek(fp, 12, SEEK_SET);
    while (ftell(fp) + 8 <= fend) {
        uint32_t tag = rd_le32(fp), sz = rd_le32(fp);
        long cstart = ftell(fp);
        long cnext = cstart + (long)sz + (sz & 1);
        if (tag == 0x5453494Cu) { /* LIST */
            uint32_t ltype = rd_le32(fp);
            if (ltype == 0x69766F6Du) { /* movi */
                m->movi_pos = ftell(fp);
                m->movi_end = cnext;
                m->cur_pos = m->movi_pos;
                break;
            }
            /* Recurse linearly into hdrl/strl */
            continue;
        } else if (tag == 0x68697661u && sz >= 40) { /* avih */
            m->usec_per_frame = rd_le32(fp);
            fseek(fp, cstart + 16, SEEK_SET);
            m->total_frames = rd_le32(fp);
            fseek(fp, cstart + 32, SEEK_SET);
            m->w = (int)rd_le32(fp);
            m->h = (int)rd_le32(fp);
        } else if (tag == 0x66727473u && sz >= 20 && m->fourcc == 0) { /* strf BITMAPINFOHEADER */
            fseek(fp, cstart + 16, SEEK_SET);
            m->fourcc = rd_le32(fp);
        }
        fseek(fp, cnext, SEEK_SET);
    }

    /* Support Cinepak ('cvid' = 0x64697663); gracefully skip proprietary Indeo 3.2 ('IV32') */
    if (m->fourcc == 0x64697663u && m->w > 0 && m->h > 0 && m->movi_pos > 0) {
        m->rgba = (uint8_t *)calloc((size_t)m->w * (size_t)m->h, 4);
        m->playing = true;
        m->next_frame_ms = _fmillisecs();
    } else {
        m->playing = false;
    }
    return slot;
}

int32_t _fdrawmovie(int32_t movie, int32_t x, int32_t y, int32_t w, int32_t h) {
    if (movie <= 0 || movie >= MAX_MOVIES || !g_movies[movie].open || !g_movies[movie].playing) return 0;
    VogMovie *m = &g_movies[movie];
    int32_t now = _fmillisecs();
    if (now >= m->next_frame_ms) {
        int step_ms = m->usec_per_frame ? (int)(m->usec_per_frame / 1000u) : 33;
        if (step_ms < 16) step_ms = 33;
        m->next_frame_ms = now + step_ms;

        bool got_frame = false;
        fseek(m->fp, m->cur_pos, SEEK_SET);
        while (ftell(m->fp) + 8 <= m->movi_end) {
            uint32_t tag = rd_le32(m->fp), sz = rd_le32(m->fp);
            long dpos = ftell(m->fp);
            long dnext = dpos + (long)sz + (sz & 1);
            if ((tag & 0xFFFF0000u) == 0x63640000u || (tag & 0xFFFF0000u) == 0x62640000u) { /* 00dc / 00db video chunk */
                if (sz > 0 && sz < 4 * 1024 * 1024) {
                    uint8_t *tmp = (uint8_t *)malloc(sz);
                    if (tmp && fread(tmp, 1, sz, m->fp) == sz) {
                        cvid_decode_frame(m, tmp, sz);
                    }
                    free(tmp);
                }
                m->cur_pos = dnext;
                m->cur_frame++;
                got_frame = true;
                break;
            }
            fseek(m->fp, dnext, SEEK_SET);
        }
        if (!got_frame) {
            m->playing = false;
            return 0;
        }
    }
    int dw = (w > 0) ? w : m->w;
    int dh = (h > 0) ? h : m->h;
    if (m->rgba) vog_gfx_blit_rgba_rect(m->rgba, m->w, m->h, x, y, dw, dh);
    return 1;
}

int32_t _fmovieplaying(int32_t movie) {
    if (movie <= 0 || movie >= MAX_MOVIES || !g_movies[movie].open) return 0;
    return g_movies[movie].playing ? 1 : 0;
}

void _fclosemovie(int32_t movie) {
    if (movie <= 0 || movie >= MAX_MOVIES || !g_movies[movie].open) return;
    VogMovie *m = &g_movies[movie];
    if (m->fp) fclose(m->fp);
    free(m->rgba);
    memset(m, 0, sizeof(*m));
}
