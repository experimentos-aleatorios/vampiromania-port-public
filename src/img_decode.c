/* Pure-C11 zero-external-dep image decoder:
 * - BMP (via SDL_LoadBMP)
 * - TGA (uncompressed & RLE, 8/24/32-bit, top-down & bottom-up)
 * - PNG (via zlib: color types 0/2/3/4/6, tRNS, Adam7 interlace, 1/2/4/8/16-bit)
 * - JPEG (Baseline SOF0 & Progressive SOF2, Huffman, 2D IDCT, 4:4:4/4:2:2/4:2:0)
 */
#include "vog_port.h"

#include <SDL2/SDL.h>
#include <zlib.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static uint8_t *read_entire_file(const char *path, size_t *out_sz) {
    FILE *fp = fopen(path, "rb");
    if (!fp) return NULL;
    fseek(fp, 0, SEEK_END);
    long sz = ftell(fp);
    if (sz <= 0 || sz > 64 * 1024 * 1024) { fclose(fp); return NULL; }
    fseek(fp, 0, SEEK_SET);
    uint8_t *buf = (uint8_t *)malloc((size_t)sz);
    if (!buf) { fclose(fp); return NULL; }
    if (fread(buf, 1, (size_t)sz, fp) != (size_t)sz) { free(buf); fclose(fp); return NULL; }
    fclose(fp);
    *out_sz = (size_t)sz;
    return buf;
}

static inline uint8_t clamp_u8(int v) {
    return (uint8_t)(v < 0 ? 0 : (v > 255 ? 255 : v));
}

/* ==========================================================================
 * 1. BMP via SDL2
 * ========================================================================== */

static uint8_t *decode_bmp(const char *path, int *out_w, int *out_h, bool *out_has_alpha) {
    SDL_Surface *s = SDL_LoadBMP(path);
    if (!s) return NULL;
    if (out_has_alpha) {
        *out_has_alpha = (s->format && s->format->BitsPerPixel == 32 && s->format->Amask != 0);
    }
    SDL_Surface *rgba = SDL_ConvertSurfaceFormat(s, SDL_PIXELFORMAT_RGBA32, 0);
    SDL_FreeSurface(s);
    if (!rgba) return NULL;
    int w = rgba->w, h = rgba->h;
    uint8_t *out = (uint8_t *)malloc((size_t)w * (size_t)h * 4);
    if (out) {
        for (int y = 0; y < h; y++) {
            memcpy(out + (size_t)y * (size_t)w * 4, (const uint8_t *)rgba->pixels + (size_t)y * (size_t)rgba->pitch, (size_t)w * 4);
        }
    }
    SDL_FreeSurface(rgba);
    *out_w = w;
    *out_h = h;
    return out;
}

/* ==========================================================================
 * 2. TGA (uncompressed + RLE, 8/24/32-bit)
 * ========================================================================== */

static inline void tga_decode_px(const uint8_t *src, int bytes_pp, uint8_t desc, uint8_t dst[4]) {
    if (bytes_pp == 1) {
        dst[0] = dst[1] = dst[2] = src[0]; dst[3] = 255;
    } else if (bytes_pp == 2) {
        uint16_t v = (uint16_t)(src[0] | (src[1] << 8));
        dst[0] = (uint8_t)(((v >> 10) & 31) * 255 / 31);
        dst[1] = (uint8_t)(((v >>  5) & 31) * 255 / 31);
        dst[2] = (uint8_t)((v & 31) * 255 / 31);
        dst[3] = ((desc & 0x0F) > 0) ? ((v & 0x8000u) ? 255 : 0) : 255;
    } else if (bytes_pp == 3) {
        dst[0] = src[2]; dst[1] = src[1]; dst[2] = src[0]; dst[3] = 255;
    } else {
        dst[0] = src[2]; dst[1] = src[1]; dst[2] = src[0]; dst[3] = src[3];
    }
}

static uint8_t *decode_tga(const uint8_t *buf, size_t sz, int *out_w, int *out_h, bool *out_has_alpha) {
    if (sz < 18) return NULL;
    uint8_t id_len = buf[0];
    uint8_t cmap_type = buf[1];
    uint8_t img_type = buf[2];
    int cmap_len = buf[5] | (buf[6] << 8);
    int cmap_bpp = buf[7];
    int w = buf[12] | (buf[13] << 8);
    int h = buf[14] | (buf[15] << 8);
    int bpp = buf[16];
    uint8_t desc = buf[17];
    if (w <= 0 || h <= 0 || w > 8192 || h > 8192) return NULL;
    if (bpp != 8 && bpp != 16 && bpp != 24 && bpp != 32) return NULL;

    size_t pos = 18 + id_len + (cmap_type ? (size_t)cmap_len * (size_t)((cmap_bpp + 7) / 8) : 0);
    if (pos >= sz) return NULL;

    uint8_t *out = (uint8_t *)malloc((size_t)w * (size_t)h * 4);
    if (!out) return NULL;

    bool top_down = (desc & 0x20) != 0;
    int bytes_pp = bpp / 8;
    int total = w * h;
    int idx = 0;

    if (img_type == 2 || img_type == 3) {
        for (int i = 0; i < total && pos + (size_t)bytes_pp <= sz; i++) {
            int x = i % w;
            int y = top_down ? (i / w) : (h - 1 - (i / w));
            tga_decode_px(buf + pos, bytes_pp, desc, out + ((size_t)y * (size_t)w + (size_t)x) * 4);
            pos += (size_t)bytes_pp;
        }
    } else if (img_type == 10 || img_type == 11) {
        while (idx < total && pos < sz) {
            uint8_t hdr = buf[pos++];
            int cnt = (hdr & 0x7F) + 1;
            if (hdr & 0x80) {
                if (pos + (size_t)bytes_pp > sz) break;
                uint8_t p[4];
                tga_decode_px(buf + pos, bytes_pp, desc, p);
                pos += (size_t)bytes_pp;
                for (int k = 0; k < cnt && idx < total; k++, idx++) {
                    int x = idx % w;
                    int y = top_down ? (idx / w) : (h - 1 - (idx / w));
                    memcpy(out + ((size_t)y * (size_t)w + (size_t)x) * 4, p, 4);
                }
            } else {
                for (int k = 0; k < cnt && idx < total && pos + (size_t)bytes_pp <= sz; k++, idx++) {
                    int x = idx % w;
                    int y = top_down ? (idx / w) : (h - 1 - (idx / w));
                    tga_decode_px(buf + pos, bytes_pp, desc, out + ((size_t)y * (size_t)w + (size_t)x) * 4);
                    pos += (size_t)bytes_pp;
                }
            }
        }
    } else {
        free(out);
        return NULL;
    }

    *out_w = w;
    *out_h = h;
    if (out_has_alpha) {
        *out_has_alpha = (bpp == 32) || (bpp == 16 && (desc & 0x0F) > 0);
    }
    return out;
}

/* ==========================================================================
 * 3. PNG via zlib (color types 0/2/3/4/6, tRNS, Adam7)
 * ========================================================================== */

static uint32_t rd_be32(const uint8_t *p) {
    return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) | ((uint32_t)p[2] << 8) | p[3];
}

static uint8_t paeth_pred(uint8_t a, uint8_t b, uint8_t c) {
    int p = (int)a + (int)b - (int)c;
    int pa = abs(p - (int)a), pb = abs(p - (int)b), pc = abs(p - (int)c);
    if (pa <= pb && pa <= pc) return a;
    if (pb <= pc) return b;
    return c;
}

static void png_unfilter_row(uint8_t *cur, const uint8_t *prev, int row_bytes, int bpp_bytes, uint8_t ftype) {
    for (int i = 0; i < row_bytes; i++) {
        uint8_t a = (i >= bpp_bytes) ? cur[i - bpp_bytes] : 0;
        uint8_t b = prev ? prev[i] : 0;
        uint8_t c = (prev && i >= bpp_bytes) ? prev[i - bpp_bytes] : 0;
        if (ftype == 1) cur[i] = (uint8_t)(cur[i] + a);
        else if (ftype == 2) cur[i] = (uint8_t)(cur[i] + b);
        else if (ftype == 3) cur[i] = (uint8_t)(cur[i] + ((a + b) >> 1));
        else if (ftype == 4) cur[i] = (uint8_t)(cur[i] + paeth_pred(a, b, c));
    }
}

static uint8_t *decode_png(const uint8_t *buf, size_t sz, int *out_w, int *out_h, bool *out_has_alpha) {
    static const uint8_t sig[8] = {137, 80, 78, 71, 13, 10, 26, 10};
    if (sz < 33 || memcmp(buf, sig, 8) != 0) return NULL;

    int w = 0, h = 0, bit_depth = 0, color_type = 0, interlace = 0;
    uint8_t palette[256 * 3];
    uint8_t trns[256];
    int pal_entries = 0, trns_len = 0;
    memset(trns, 255, sizeof(trns));
    bool has_trns_key = false;
    uint16_t trns_r = 0, trns_g = 0, trns_b = 0;
    double file_gamma = 0.0;

    uint8_t *idat = NULL;
    size_t idat_len = 0, idat_cap = 0;

    size_t pos = 8;
    while (pos + 12 <= sz) {
        uint32_t clen = rd_be32(buf + pos);
        const uint8_t *tag = buf + pos + 4;
        const uint8_t *cdata = buf + pos + 8;
        if (pos + 12 + clen > sz) break;
        if (memcmp(tag, "IHDR", 4) == 0 && clen >= 13) {
            w = (int)rd_be32(cdata);
            h = (int)rd_be32(cdata + 4);
            bit_depth = cdata[8];
            color_type = cdata[9];
            interlace = cdata[12];
        } else if (memcmp(tag, "PLTE", 4) == 0) {
            pal_entries = (int)(clen / 3);
            if (pal_entries > 256) pal_entries = 256;
            memcpy(palette, cdata, (size_t)pal_entries * 3);
        } else if (memcmp(tag, "tRNS", 4) == 0) {
            if (color_type == 3) {
                trns_len = (int)(clen > 256 ? 256 : clen);
                memcpy(trns, cdata, (size_t)trns_len);
            } else if (color_type == 0 && clen >= 2) {
                has_trns_key = true;
                trns_r = (uint16_t)((cdata[0] << 8) | cdata[1]);
            } else if (color_type == 2 && clen >= 6) {
                has_trns_key = true;
                trns_r = (uint16_t)((cdata[0] << 8) | cdata[1]);
                trns_g = (uint16_t)((cdata[2] << 8) | cdata[3]);
                trns_b = (uint16_t)((cdata[4] << 8) | cdata[5]);
            }
        } else if (memcmp(tag, "gAMA", 4) == 0 && clen >= 4) {
            uint32_t g = rd_be32(cdata);
            if (g > 0) file_gamma = (double)g / 100000.0;
        } else if (memcmp(tag, "IDAT", 4) == 0 && clen > 0) {
            if (idat_len + clen > idat_cap) {
                idat_cap = (idat_len + clen) * 2 + 4096;
                idat = (uint8_t *)realloc(idat, idat_cap);
            }
            memcpy(idat + idat_len, cdata, clen);
            idat_len += clen;
        } else if (memcmp(tag, "IEND", 4) == 0) {
            break;
        }
        pos += 12 + clen;
    }

    if (w <= 0 || h <= 0 || w > 8192 || h > 8192 || !idat) { free(idat); return NULL; }
    int channels = (color_type == 0) ? 1 : (color_type == 2) ? 3 : (color_type == 3) ? 1 : (color_type == 4) ? 2 : (color_type == 6) ? 4 : 0;
    if (channels == 0) { free(idat); return NULL; }

    /* Decompress IDAT stream with zlib */
    size_t raw_cap = (size_t)h * ((size_t)w * (size_t)channels * (size_t)((bit_depth + 7) / 8) + 1) + 4096;
    if (interlace) raw_cap *= 2;
    uint8_t *raw = (uint8_t *)malloc(raw_cap);
    z_stream zs;
    memset(&zs, 0, sizeof(zs));
    zs.next_in = idat;
    zs.avail_in = (uInt)idat_len;
    if (inflateInit(&zs) != Z_OK) { free(idat); free(raw); return NULL; }
    int zrc = Z_OK;
    while (zrc == Z_OK) {
        if (zs.total_out >= raw_cap) {
            raw_cap *= 2;
            raw = (uint8_t *)realloc(raw, raw_cap);
        }
        zs.next_out = raw + zs.total_out;
        zs.avail_out = (uInt)(raw_cap - zs.total_out);
        zrc = inflate(&zs, Z_NO_FLUSH);
    }
    size_t raw_len = zs.total_out;
    inflateEnd(&zs);
    free(idat);
    if (zrc != Z_STREAM_END && raw_len == 0) { free(raw); return NULL; }

    uint8_t *out = (uint8_t *)calloc((size_t)w * (size_t)h, 4);
    int bpp_bytes = (channels * bit_depth + 7) / 8;

    static const int a7_x0[7] = {0, 4, 0, 2, 0, 1, 0};
    static const int a7_y0[7] = {0, 0, 4, 0, 2, 0, 1};
    static const int a7_dx[7] = {8, 8, 4, 4, 2, 2, 1};
    static const int a7_dy[7] = {8, 8, 8, 4, 4, 2, 2};

    int npasses = interlace ? 7 : 1;
    size_t rpos = 0;
    for (int pass = 0; pass < npasses; pass++) {
        int x0 = interlace ? a7_x0[pass] : 0;
        int y0 = interlace ? a7_y0[pass] : 0;
        int dx = interlace ? a7_dx[pass] : 1;
        int dy = interlace ? a7_dy[pass] : 1;
        int pw = (w - x0 + dx - 1) / dx;
        int ph = (h - y0 + dy - 1) / dy;
        if (pw <= 0 || ph <= 0) continue;
        int row_bytes = (pw * channels * bit_depth + 7) / 8;
        uint8_t *prev_row = NULL;
        for (int py = 0; py < ph; py++) {
            if (rpos + 1 + (size_t)row_bytes > raw_len) break;
            uint8_t ftype = raw[rpos++];
            uint8_t *cur = raw + rpos;
            rpos += (size_t)row_bytes;
            png_unfilter_row(cur, prev_row, row_bytes, bpp_bytes, ftype);
            prev_row = cur;
            int dy_pos = y0 + py * dy;
            for (int px = 0; px < pw; px++) {
                int dx_pos = x0 + px * dx;
                uint8_t *dst = out + ((size_t)dy_pos * (size_t)w + (size_t)dx_pos) * 4;
                if (color_type == 6 && bit_depth == 8) {
                    memcpy(dst, cur + px * 4, 4);
                } else if (color_type == 2 && bit_depth == 8) {
                    dst[0] = cur[px * 3]; dst[1] = cur[px * 3 + 1]; dst[2] = cur[px * 3 + 2];
                    dst[3] = (has_trns_key && dst[0] == trns_r && dst[1] == trns_g && dst[2] == trns_b) ? 0 : 255;
                } else if (color_type == 0) {
                    int val = 0;
                    if (bit_depth == 8) val = cur[px];
                    else if (bit_depth == 16) val = cur[px * 2];
                    else {
                        int ppb = 8 / bit_depth;
                        int shift = (ppb - 1 - (px % ppb)) * bit_depth;
                        int mask = (1 << bit_depth) - 1;
                        val = ((cur[px / ppb] >> shift) & mask) * 255 / mask;
                    }
                    dst[0] = dst[1] = dst[2] = (uint8_t)val;
                    dst[3] = (has_trns_key && val == trns_r) ? 0 : 255;
                } else if (color_type == 4 && bit_depth == 8) {
                    dst[0] = dst[1] = dst[2] = cur[px * 2];
                    dst[3] = cur[px * 2 + 1];
                } else if (color_type == 3) {
                    int idx = 0;
                    if (bit_depth == 8) idx = cur[px];
                    else {
                        int ppb = 8 / bit_depth;
                        int shift = (ppb - 1 - (px % ppb)) * bit_depth;
                        idx = (cur[px / ppb] >> shift) & ((1 << bit_depth) - 1);
                    }
                    if (idx < pal_entries) {
                        dst[0] = palette[idx * 3]; dst[1] = palette[idx * 3 + 1]; dst[2] = palette[idx * 3 + 2];
                        dst[3] = trns[idx];
                    }
                } else if (bit_depth == 16) {
                    if (color_type == 2) { dst[0] = cur[px * 6]; dst[1] = cur[px * 6 + 2]; dst[2] = cur[px * 6 + 4]; dst[3] = 255; }
                    else if (color_type == 6) { dst[0] = cur[px * 8]; dst[1] = cur[px * 8 + 2]; dst[2] = cur[px * 8 + 4]; dst[3] = cur[px * 8 + 6]; }
                    else if (color_type == 4) { dst[0] = dst[1] = dst[2] = cur[px * 4]; dst[3] = cur[px * 4 + 2]; }
                }
            }
        }
    }

    free(raw);
    /* Match Blitz3D/libpng png_set_gamma(screen_gamma=2.2, file_gamma) when gAMA chunk is present! */
    if (file_gamma > 0.01 && fabs(file_gamma * 2.2 - 1.0) > 0.05) {
        uint8_t glut[256];
        double exp_v = 1.0 / (file_gamma * 2.2);
        for (int i = 0; i < 256; i++) {
            glut[i] = clamp_u8((int)lrint(pow((double)i / 255.0, exp_v) * 255.0));
        }
        size_t npix = (size_t)w * (size_t)h;
        for (size_t i = 0; i < npix; i++) {
            out[i * 4 + 0] = glut[out[i * 4 + 0]];
            out[i * 4 + 1] = glut[out[i * 4 + 1]];
            out[i * 4 + 2] = glut[out[i * 4 + 2]];
        }
    }
    *out_w = w;
    *out_h = h;
    if (out_has_alpha) {
        *out_has_alpha = (color_type == 6 || color_type == 4 || has_trns_key || trns_len > 0);
    }
    return out;
}

/* ==========================================================================
 * 4. Pure-C11 JPEG Decoder (Baseline SOF0 + Progressive SOF2!)
 * ========================================================================== */

static const uint8_t g_jpeg_zz[64] = {
     0,  1,  8, 16,  9,  2,  3, 10,
    17, 24, 32, 25, 18, 11,  4,  5,
    12, 19, 26, 33, 40, 48, 41, 34,
    27, 20, 13,  6,  7, 14, 21, 28,
    35, 42, 49, 56, 57, 50, 43, 36,
    29, 22, 15, 23, 30, 37, 44, 51,
    58, 59, 52, 45, 38, 31, 39, 46,
    53, 60, 61, 54, 47, 55, 62, 63
};

typedef struct JpegHuff {
    bool valid;
    int maxcode[17];
    int valptr[17];
    int mincode[17];
    uint8_t vals[256];
} JpegHuff;

typedef struct JpegComp {
    int id;
    int h, v;
    int qt;
    int dc_tab, ac_tab;
    int dc_pred;
    int bw, bh;      /* in 8x8 blocks */
    int16_t *coeffs; /* bw * bh * 64 */
    uint8_t *plane;  /* bw*8 * bh*8 */
} JpegComp;

typedef struct JpegDec {
    const uint8_t *buf;
    size_t sz;
    size_t pos;
    uint32_t bitbuf;
    int bitcnt;
    bool hit_marker;
    int w, h;
    int ncomp;
    bool progressive;
    int restart_interval;
    int eobrun;
    uint16_t qtab[4][64];
    JpegHuff huff[2][4]; /* [0=DC, 1=AC][id] */
    JpegComp comp[4];
} JpegDec;

static void jpeg_reset_bits(JpegDec *j) {
    j->bitbuf = 0;
    j->bitcnt = 0;
    j->hit_marker = false;
}

static void jpeg_fill_bits(JpegDec *j) {
    while (j->bitcnt <= 24) {
        if (j->pos >= j->sz || j->hit_marker) {
            j->bitbuf <<= 8;
            j->bitcnt += 8;
            continue;
        }
        uint8_t b = j->buf[j->pos++];
        if (b == 0xFF) {
            while (j->pos < j->sz && j->buf[j->pos] == 0xFF) j->pos++;
            if (j->pos < j->sz && j->buf[j->pos] == 0x00) {
                j->pos++; /* stuffed 0xFF00 -> literal 0xFF */
            } else {
                /* Hit real marker! Back up 2 bytes so main loop reads it */
                if (j->pos >= 2) j->pos -= 2;
                j->hit_marker = true;
                j->bitbuf <<= 8;
                j->bitcnt += 8;
                continue;
            }
        }
        j->bitbuf = (j->bitbuf << 8) | b;
        j->bitcnt += 8;
    }
}

static int jpeg_get_bits(JpegDec *j, int n) {
    if (n == 0) return 0;
    if (j->bitcnt < n) jpeg_fill_bits(j);
    j->bitcnt -= n;
    return (int)((j->bitbuf >> j->bitcnt) & ((1u << n) - 1u));
}

static int jpeg_receive_extend(JpegDec *j, int n) {
    if (n == 0) return 0;
    int v = jpeg_get_bits(j, n);
    int vt = 1 << (n - 1);
    if (v < vt) v += (int)(-(1u << n)) + 1;
    return v;
}

static int jpeg_huff_decode(JpegDec *j, const JpegHuff *h) {
    if (!h->valid) return 0;
    int code = 0;
    for (int len = 1; len <= 16; len++) {
        code = (code << 1) | jpeg_get_bits(j, 1);
        if (code <= h->maxcode[len]) {
            int idx = h->valptr[len] + (code - h->mincode[len]);
            return h->vals[idx & 255];
        }
    }
    return 0;
}

static void jpeg_build_huff(JpegHuff *h, const uint8_t bits[16], const uint8_t *vals) {
    memset(h, 0, sizeof(*h));
    int total = 0;
    for (int i = 0; i < 16; i++) total += bits[i];
    if (total > 256) total = 256;
    memcpy(h->vals, vals, (size_t)total);
    int code = 0, k = 0;
    for (int len = 1; len <= 16; len++) {
        if (bits[len - 1] == 0) {
            h->maxcode[len] = -1;
        } else {
            h->valptr[len] = k;
            h->mincode[len] = code;
            code += bits[len - 1];
            h->maxcode[len] = code - 1;
            k += bits[len - 1];
        }
        code <<= 1;
    }
    h->valid = true;
}

static void jpeg_idct_block(const int16_t coef[64], const uint16_t qt[64], uint8_t *out, int stride) {
    /* Exact float separable 8x8 IDCT (super clean, fast enough for load-time textures!) */
    static float cos_tab[8][8];
    static bool cos_ready = false;
    if (!cos_ready) {
        for (int u = 0; u < 8; u++) {
            float cu = (u == 0) ? 0.35355339f : 0.5f;
            for (int x = 0; x < 8; x++) {
                cos_tab[u][x] = cu * cosf((float)(2 * x + 1) * (float)u * (3.14159265358979323846f / 16.0f));
            }
        }
        cos_ready = true;
    }

    float tmp[64];
    for (int y = 0; y < 8; y++) {
        for (int x = 0; x < 8; x++) {
            float sum = 0.0f;
            for (int u = 0; u < 8; u++) {
                sum += (float)coef[y * 8 + u] * (float)qt[y * 8 + u] * cos_tab[u][x];
            }
            tmp[y * 8 + x] = sum;
        }
    }
    for (int x = 0; x < 8; x++) {
        for (int y = 0; y < 8; y++) {
            float sum = 0.0f;
            for (int v = 0; v < 8; v++) {
                sum += tmp[v * 8 + x] * cos_tab[v][y];
            }
            out[y * stride + x] = clamp_u8((int)lrintf(sum + 128.0f));
        }
    }
}

static void jpeg_decode_baseline_block(JpegDec *j, JpegComp *c, int16_t *blk) {
    memset(blk, 0, 64 * sizeof(int16_t));
    int t = jpeg_huff_decode(j, &j->huff[0][c->dc_tab]);
    c->dc_pred += jpeg_receive_extend(j, t & 15);
    blk[0] = (int16_t)c->dc_pred;
    for (int k = 1; k < 64; ) {
        int rs = jpeg_huff_decode(j, &j->huff[1][c->ac_tab]);
        int r = rs >> 4, s = rs & 15;
        if (s == 0) {
            if (r == 15) { k += 16; continue; }
            break;
        }
        k += r;
        if (k >= 64) break;
        blk[g_jpeg_zz[k]] = (int16_t)jpeg_receive_extend(j, s);
        k++;
    }
}

static void jpeg_decode_prog_dc_first(JpegDec *j, JpegComp *c, int16_t *blk, int al) {
    int t = jpeg_huff_decode(j, &j->huff[0][c->dc_tab]);
    c->dc_pred += jpeg_receive_extend(j, t & 15);
    blk[0] = (int16_t)(c->dc_pred << al);
}

static void jpeg_decode_prog_dc_refine(JpegDec *j, int16_t *blk, int al) {
    if (jpeg_get_bits(j, 1)) blk[0] |= (int16_t)(1 << al);
}

static void jpeg_decode_prog_ac_first(JpegDec *j, JpegComp *c, int16_t *blk, int ss, int se, int al) {
    if (j->eobrun > 0) { j->eobrun--; return; }
    for (int k = ss; k <= se; ) {
        int rs = jpeg_huff_decode(j, &j->huff[1][c->ac_tab]);
        int r = rs >> 4, s = rs & 15;
        if (s == 0) {
            if (r == 15) { k += 16; continue; }
            j->eobrun = (1 << r) + jpeg_get_bits(j, r) - 1;
            break;
        }
        k += r;
        if (k > se) break;
        blk[g_jpeg_zz[k]] = (int16_t)(jpeg_receive_extend(j, s) << al);
        k++;
    }
}

static void jpeg_decode_prog_ac_refine(JpegDec *j, JpegComp *c, int16_t *blk, int ss, int se, int al) {
    int p1 = 1 << al, m1 = -p1;
    int k = ss;
    if (j->eobrun == 0) {
        for (; k <= se; k++) {
            int rs = jpeg_huff_decode(j, &j->huff[1][c->ac_tab]);
            int r = rs >> 4, s = rs & 15;
            int val = 0;
            if (s != 0) {
                val = jpeg_get_bits(j, 1) ? p1 : m1;
            } else if (r != 15) {
                j->eobrun = (1 << r) + jpeg_get_bits(j, r);
                break;
            }
            for (; k <= se; k++) {
                int16_t *cf = &blk[g_jpeg_zz[k]];
                if (*cf != 0) {
                    if (jpeg_get_bits(j, 1)) {
                        if ((*cf & p1) == 0) *cf += (*cf > 0) ? (int16_t)p1 : (int16_t)m1;
                    }
                } else {
                    if (r == 0) { *cf = (int16_t)val; break; }
                    r--;
                }
            }
        }
    }
    if (j->eobrun > 0) {
        for (; k <= se; k++) {
            int16_t *cf = &blk[g_jpeg_zz[k]];
            if (*cf != 0) {
                if (jpeg_get_bits(j, 1)) {
                    if ((*cf & p1) == 0) *cf += (*cf > 0) ? (int16_t)p1 : (int16_t)m1;
                }
            }
        }
        j->eobrun--;
    }
}

static void jpeg_handle_restart(JpegDec *j, int *rst_todo) {
    if (j->restart_interval <= 0) return;
    if (--(*rst_todo) > 0) return;
    *rst_todo = j->restart_interval;
    for (int i = 0; i < j->ncomp; i++) j->comp[i].dc_pred = 0;
    j->eobrun = 0;
    jpeg_reset_bits(j);
    /* Advance past RSTm marker (0xFFD0..0xFFD7) */
    while (j->pos + 1 < j->sz) {
        if (j->buf[j->pos] == 0xFF && j->buf[j->pos + 1] >= 0xD0 && j->buf[j->pos + 1] <= 0xD7) {
            j->pos += 2;
            break;
        }
        j->pos++;
    }
}

static uint8_t *decode_jpeg(const uint8_t *buf, size_t sz, int *out_w, int *out_h) {
    if (sz < 4 || buf[0] != 0xFF || buf[1] != 0xD8) return NULL;
    JpegDec j;
    memset(&j, 0, sizeof(j));
    j.buf = buf;
    j.sz = sz;
    j.pos = 2;

    int max_h = 1, max_v = 1;
    int mcu_w = 0, mcu_h = 0;

    while (j.pos + 2 <= sz) {
        while (j.pos < sz && buf[j.pos] != 0xFF) j.pos++;
        while (j.pos < sz && buf[j.pos] == 0xFF) j.pos++;
        if (j.pos >= sz) break;
        uint8_t marker = buf[j.pos++];
        if (marker == 0xD9) break; /* EOI */
        if (marker == 0x00 || (marker >= 0xD0 && marker <= 0xD7) || marker == 0x01) continue;
        if (j.pos + 2 > sz) break;
        int seg_len = (buf[j.pos] << 8) | buf[j.pos + 1];
        if (seg_len < 2 || j.pos + (size_t)seg_len > sz) break;
        const uint8_t *seg = buf + j.pos + 2;
        int dlen = seg_len - 2;
        j.pos += (size_t)seg_len;

        if (marker == 0xDB) { /* DQT */
            int p = 0;
            while (p < dlen) {
                int pq = seg[p] >> 4, tq = seg[p] & 15; p++;
                if (tq >= 4) break;
                for (int k = 0; k < 64 && p < dlen; k++) {
                    if (pq == 0) j.qtab[tq][g_jpeg_zz[k]] = seg[p++];
                    else { j.qtab[tq][g_jpeg_zz[k]] = (uint16_t)((seg[p] << 8) | seg[p + 1]); p += 2; }
                }
            }
        } else if (marker == 0xC4) { /* DHT */
            int p = 0;
            while (p + 17 <= dlen) {
                int tc = seg[p] >> 4, th = seg[p] & 15; p++;
                const uint8_t *bits = seg + p; p += 16;
                int sum = 0;
                for (int i = 0; i < 16; i++) sum += bits[i];
                if (p + sum > dlen) break;
                if (tc < 2 && th < 4) jpeg_build_huff(&j.huff[tc][th], bits, seg + p);
                p += sum;
            }
        } else if (marker == 0xDD && dlen >= 2) { /* DRI */
            j.restart_interval = (seg[0] << 8) | seg[1];
        } else if ((marker == 0xC0 || marker == 0xC1 || marker == 0xC2) && dlen >= 6) { /* SOF0/1/2 */
            j.progressive = (marker == 0xC2);
            j.h = (seg[1] << 8) | seg[2];
            j.w = (seg[3] << 8) | seg[4];
            j.ncomp = seg[5];
            if (j.w <= 0 || j.h <= 0 || j.w > 8192 || j.h > 8192 || j.ncomp < 1 || j.ncomp > 4) goto fail;
            max_h = max_v = 1;
            for (int i = 0; i < j.ncomp; i++) {
                j.comp[i].id = seg[6 + i * 3];
                j.comp[i].h = seg[7 + i * 3] >> 4;
                j.comp[i].v = seg[7 + i * 3] & 15;
                j.comp[i].qt = seg[8 + i * 3] & 3;
                if (j.comp[i].h > max_h) max_h = j.comp[i].h;
                if (j.comp[i].v > max_v) max_v = j.comp[i].v;
            }
            mcu_w = (j.w + max_h * 8 - 1) / (max_h * 8);
            mcu_h = (j.h + max_v * 8 - 1) / (max_v * 8);
            for (int i = 0; i < j.ncomp; i++) {
                j.comp[i].bw = mcu_w * j.comp[i].h;
                j.comp[i].bh = mcu_h * j.comp[i].v;
                j.comp[i].coeffs = (int16_t *)calloc((size_t)j.comp[i].bw * (size_t)j.comp[i].bh * 64, sizeof(int16_t));
                if (!j.comp[i].coeffs) goto fail;
            }
        } else if (marker == 0xDA && dlen >= 4 && j.ncomp > 0) { /* SOS */
            int ns = seg[0];
            int scan_ci[4] = {0};
            for (int i = 0; i < ns && i < 4; i++) {
                int cid = seg[1 + i * 2];
                int td = seg[2 + i * 2] >> 4;
                int ta = seg[2 + i * 2] & 15;
                int found = 0;
                for (int c = 0; c < j.ncomp; c++) {
                    if (j.comp[c].id == cid) { found = c; break; }
                }
                scan_ci[i] = found;
                j.comp[found].dc_tab = td & 3;
                j.comp[found].ac_tab = ta & 3;
                j.comp[found].dc_pred = 0;
            }
            int ss = seg[1 + ns * 2];
            int se = seg[2 + ns * 2];
            int ah = seg[3 + ns * 2] >> 4;
            int al = seg[3 + ns * 2] & 15;
            j.eobrun = 0;
            jpeg_reset_bits(&j);
            int rst_todo = j.restart_interval;

            if (!j.progressive) {
                for (int my = 0; my < mcu_h; my++) {
                    for (int mx = 0; mx < mcu_w; mx++) {
                        for (int s = 0; s < ns; s++) {
                            JpegComp *c = &j.comp[scan_ci[s]];
                            for (int vy = 0; vy < c->v; vy++) {
                                for (int hx = 0; hx < c->h; hx++) {
                                    int bx = mx * c->h + hx;
                                    int by = my * c->v + vy;
                                    jpeg_decode_baseline_block(&j, c, c->coeffs + ((size_t)by * (size_t)c->bw + (size_t)bx) * 64);
                                }
                            }
                        }
                        jpeg_handle_restart(&j, &rst_todo);
                    }
                }
            } else if (ns == 1 && ss > 0) {
                /* Progressive AC scan (single component, non-interleaved block order!) */
                JpegComp *c = &j.comp[scan_ci[0]];
                int comp_w = (j.w * c->h + max_h - 1) / max_h;
                int comp_h = (j.h * c->v + max_v - 1) / max_v;
                int nb_x = (comp_w + 7) / 8;
                int nb_y = (comp_h + 7) / 8;
                for (int by = 0; by < nb_y; by++) {
                    for (int bx = 0; bx < nb_x; bx++) {
                        int16_t *blk = c->coeffs + ((size_t)by * (size_t)c->bw + (size_t)bx) * 64;
                        if (ah == 0) jpeg_decode_prog_ac_first(&j, c, blk, ss, se, al);
                        else jpeg_decode_prog_ac_refine(&j, c, blk, ss, se, al);
                        jpeg_handle_restart(&j, &rst_todo);
                    }
                }
            } else if (ns == 1 && ss == 0) {
                /* Non-interleaved progressive DC scan */
                JpegComp *c = &j.comp[scan_ci[0]];
                int comp_w = (j.w * c->h + max_h - 1) / max_h;
                int comp_h = (j.h * c->v + max_v - 1) / max_v;
                int nb_x = (comp_w + 7) / 8;
                int nb_y = (comp_h + 7) / 8;
                for (int by = 0; by < nb_y; by++) {
                    for (int bx = 0; bx < nb_x; bx++) {
                        int16_t *blk = c->coeffs + ((size_t)by * (size_t)c->bw + (size_t)bx) * 64;
                        if (ah == 0) jpeg_decode_prog_dc_first(&j, c, blk, al);
                        else jpeg_decode_prog_dc_refine(&j, blk, al);
                        jpeg_handle_restart(&j, &rst_todo);
                    }
                }
            } else {
                /* Interleaved progressive DC scan */
                for (int my = 0; my < mcu_h; my++) {
                    for (int mx = 0; mx < mcu_w; mx++) {
                        for (int s = 0; s < ns; s++) {
                            JpegComp *c = &j.comp[scan_ci[s]];
                            for (int vy = 0; vy < c->v; vy++) {
                                for (int hx = 0; hx < c->h; hx++) {
                                    int bx = mx * c->h + hx;
                                    int by = my * c->v + vy;
                                    int16_t *blk = c->coeffs + ((size_t)by * (size_t)c->bw + (size_t)bx) * 64;
                                    if (ah == 0) jpeg_decode_prog_dc_first(&j, c, blk, al);
                                    else jpeg_decode_prog_dc_refine(&j, blk, al);
                                }
                            }
                        }
                        jpeg_handle_restart(&j, &rst_todo);
                    }
                }
            }
        }
    }

    if (j.w <= 0 || j.h <= 0 || j.ncomp <= 0) goto fail;

    /* Run 2D IDCT on every component plane */
    for (int i = 0; i < j.ncomp; i++) {
        JpegComp *c = &j.comp[i];
        int pw = c->bw * 8, ph = c->bh * 8;
        c->plane = (uint8_t *)malloc((size_t)pw * (size_t)ph);
        if (!c->plane) goto fail;
        for (int by = 0; by < c->bh; by++) {
            for (int bx = 0; bx < c->bw; bx++) {
                jpeg_idct_block(
                    c->coeffs + ((size_t)by * (size_t)c->bw + (size_t)bx) * 64,
                    j.qtab[c->qt],
                    c->plane + (size_t)(by * 8) * (size_t)pw + (size_t)(bx * 8),
                    pw
                );
            }
        }
    }

    /* Assemble RGBA (YCbCr -> RGB with upsampling for 4:2:0 / 4:2:2 / 4:4:4) */
    uint8_t *out = (uint8_t *)malloc((size_t)j.w * (size_t)j.h * 4);
    if (!out) goto fail;

    for (int y = 0; y < j.h; y++) {
        for (int x = 0; x < j.w; x++) {
            uint8_t *dst = out + ((size_t)y * (size_t)j.w + (size_t)x) * 4;
            if (j.ncomp == 1) {
                uint8_t Y = j.comp[0].plane[(size_t)y * (size_t)(j.comp[0].bw * 8) + (size_t)x];
                dst[0] = dst[1] = dst[2] = Y; dst[3] = 255;
            } else {
                JpegComp *c0 = &j.comp[0], *c1 = &j.comp[1], *c2 = &j.comp[2];
                int y0 = (y * c0->v) / max_v, x0 = (x * c0->h) / max_h;
                int y1 = (y * c1->v) / max_v, x1 = (x * c1->h) / max_h;
                int y2 = (y * c2->v) / max_v, x2 = (x * c2->h) / max_h;
                float Y  = (float)c0->plane[(size_t)y0 * (size_t)(c0->bw * 8) + (size_t)x0];
                float Cb = (float)c1->plane[(size_t)y1 * (size_t)(c1->bw * 8) + (size_t)x1] - 128.0f;
                float Cr = (float)c2->plane[(size_t)y2 * (size_t)(c2->bw * 8) + (size_t)x2] - 128.0f;
                dst[0] = clamp_u8((int)(Y + 1.402f * Cr));
                dst[1] = clamp_u8((int)(Y - 0.344136f * Cb - 0.714136f * Cr));
                dst[2] = clamp_u8((int)(Y + 1.772f * Cb));
                dst[3] = 255;
            }
        }
    }

    for (int i = 0; i < j.ncomp; i++) { free(j.comp[i].coeffs); free(j.comp[i].plane); }
    *out_w = j.w;
    *out_h = j.h;
    return out;

fail:
    for (int i = 0; i < 4; i++) { free(j.comp[i].coeffs); free(j.comp[i].plane); }
    return NULL;
}

/* ==========================================================================
 * Public Unified Entry Point
 * ========================================================================== */

uint8_t *vog_img_load_rgba_ex(const char *path, int *out_w, int *out_h, bool *out_has_native_alpha) {
    if (out_has_native_alpha) *out_has_native_alpha = false;
    if (!path || !out_w || !out_h) return NULL;
    size_t sz = 0;
    uint8_t *buf = read_entire_file(path, &sz);
    if (!buf) return NULL;

    uint8_t *rgba = NULL;
    if (sz >= 2 && buf[0] == 'B' && buf[1] == 'M') {
        free(buf);
        return decode_bmp(path, out_w, out_h, out_has_native_alpha);
    } else if (sz >= 8 && buf[0] == 137 && buf[1] == 'P' && buf[2] == 'N' && buf[3] == 'G') {
        rgba = decode_png(buf, sz, out_w, out_h, out_has_native_alpha);
    } else if (sz >= 2 && buf[0] == 0xFF && buf[1] == 0xD8) {
        rgba = decode_jpeg(buf, sz, out_w, out_h);
    } else {
        rgba = decode_tga(buf, sz, out_w, out_h, out_has_native_alpha);
    }
    free(buf);
    return rgba;
}

uint8_t *vog_img_load_rgba(const char *path, int *out_w, int *out_h) {
    return vog_img_load_rgba_ex(path, out_w, out_h, NULL);
}

void vog_img_free(uint8_t *rgba) {
    free(rgba);
}
