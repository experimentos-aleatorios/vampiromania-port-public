/* Blitz3D String, Math/RNG, and System/DLL APIs (including blitzsys.dll dispatch). */
#include "vog_port.h"
#include "blitzsys.h"

#include <SDL2/SDL.h>
#include <ctype.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

/* Helpers from rt_core.c */
extern BBStr *vog_str_from_buf(const char *buf, int32_t len);
extern BBStr *vog_str_from_cstr(const char *cstr);
extern const char *vog_str_cstr(const BBStr *s);

/* Helper from rt_file.c */
extern uint8_t *vog_bank_ptr(int32_t handle, int32_t *out_size);

/* ==========================================================================
 * String APIs (15 Blitz3D built-ins)
 * ========================================================================== */

int32_t _fasc(BBStr *s) {
    int32_t r = (s && s->len > 0) ? (unsigned char)s->data[0] : 0;
    __bbStrRelease(s);
    return r;
}

BBStr *_fchr(int32_t ascii) {
    char c = (char)(ascii & 0xFF);
    return vog_str_from_buf(&c, 1);
}

BBStr *_fhex(int32_t value) {
    char buf[16];
    snprintf(buf, sizeof(buf), "%08X", (uint32_t)value);
    return vog_str_from_buf(buf, 8);
}

int32_t _flen(BBStr *s) {
    int32_t r = s ? s->len : 0;
    __bbStrRelease(s);
    return r;
}

BBStr *_fleft(BBStr *s, int32_t count) {
    int32_t slen = s ? s->len : 0;
    if (count < 0) count = 0;
    if (count > slen) count = slen;
    BBStr *r = vog_str_from_buf(s ? s->data : "", count);
    __bbStrRelease(s);
    return r;
}

BBStr *_fright(BBStr *s, int32_t count) {
    int32_t slen = s ? s->len : 0;
    if (count < 0) count = 0;
    if (count > slen) count = slen;
    BBStr *r = vog_str_from_buf((s && s->data) ? (s->data + slen - count) : "", count);
    __bbStrRelease(s);
    return r;
}

BBStr *_fmid(BBStr *s, int32_t start, int32_t count) {
    int32_t slen = s ? s->len : 0;
    int32_t idx = start - 1; /* 1-based in BlitzBasic! */
    if (idx < 0) idx = 0;
    if (idx >= slen) {
        __bbStrRelease(s);
        return vog_str_from_buf("", 0);
    }
    int32_t avail = slen - idx;
    if (count < 0 || count > avail) count = avail;
    BBStr *r = vog_str_from_buf(s->data + idx, count);
    __bbStrRelease(s);
    return r;
}

int32_t _finstr(BBStr *s, BBStr *find, int32_t from) {
    int32_t slen = s ? s->len : 0;
    int32_t flen = find ? find->len : 0;
    int32_t idx = (from < 1) ? 0 : (from - 1);
    int32_t res = 0;
    if (flen == 0) {
        res = (idx <= slen) ? (idx + 1) : 0;
    } else if (idx <= slen - flen) {
        for (int32_t i = idx; i <= slen - flen; i++) {
            if (memcmp(s->data + i, find->data, (size_t)flen) == 0) {
                res = i + 1;
                break;
            }
        }
    }
    __bbStrRelease(s);
    __bbStrRelease(find);
    return res;
}

BBStr *_flower(BBStr *s) {
    int32_t slen = s ? s->len : 0;
    BBStr *r = vog_str_from_buf(s ? s->data : "", slen);
    for (int32_t i = 0; i < slen; i++) {
        unsigned char c = (unsigned char)r->data[i];
        if (c >= 'A' && c <= 'Z') r->data[i] = (char)(c + 32);
        else if (c >= 0xC0 && c <= 0xDE && c != 0xD7) r->data[i] = (char)(c + 32);
    }
    __bbStrRelease(s);
    return r;
}

BBStr *_fupper(BBStr *s) {
    int32_t slen = s ? s->len : 0;
    BBStr *r = vog_str_from_buf(s ? s->data : "", slen);
    for (int32_t i = 0; i < slen; i++) {
        unsigned char c = (unsigned char)r->data[i];
        if (c >= 'a' && c <= 'z') r->data[i] = (char)(c - 32);
        else if (c >= 0xE0 && c <= 0xFE && c != 0xF7) r->data[i] = (char)(c - 32);
    }
    __bbStrRelease(s);
    return r;
}

BBStr *_ftrim(BBStr *s) {
    int32_t slen = s ? s->len : 0;
    int32_t lo = 0, hi = slen;
    while (lo < hi && (unsigned char)s->data[lo] <= ' ') lo++;
    while (hi > lo && (unsigned char)s->data[hi - 1] <= ' ') hi--;
    BBStr *r = vog_str_from_buf((s && hi > lo) ? s->data + lo : "", hi - lo);
    __bbStrRelease(s);
    return r;
}

BBStr *_freplace(BBStr *s, BBStr *from, BBStr *to) {
    int32_t slen = s ? s->len : 0;
    int32_t flen = from ? from->len : 0;
    int32_t tlen = to ? to->len : 0;
    if (flen <= 0 || slen <= 0) {
        BBStr *r = vog_str_from_buf(s ? s->data : "", slen);
        __bbStrRelease(s);
        __bbStrRelease(from);
        __bbStrRelease(to);
        return r;
    }
    size_t cap = (size_t)slen + 64;
    size_t len = 0;
    char *out = (char *)malloc(cap);
    for (int32_t i = 0; i < slen; ) {
        if (i <= slen - flen && memcmp(s->data + i, from->data, (size_t)flen) == 0) {
            while (len + (size_t)tlen + 1 > cap) { cap *= 2; out = (char *)realloc(out, cap); }
            if (tlen > 0) memcpy(out + len, to->data, (size_t)tlen);
            len += (size_t)tlen;
            i += flen;
        } else {
            if (len + 2 > cap) { cap *= 2; out = (char *)realloc(out, cap); }
            out[len++] = s->data[i++];
        }
    }
    BBStr *r = vog_str_from_buf(out, (int32_t)len);
    free(out);
    __bbStrRelease(s);
    __bbStrRelease(from);
    __bbStrRelease(to);
    return r;
}

BBStr *_fstring(BBStr *s, int32_t repeat) {
    int32_t slen = s ? s->len : 0;
    if (repeat <= 0 || slen <= 0) {
        __bbStrRelease(s);
        return vog_str_from_buf("", 0);
    }
    int32_t total = slen * repeat;
    char *buf = (char *)malloc((size_t)total);
    for (int32_t i = 0; i < repeat; i++) {
        memcpy(buf + i * slen, s->data, (size_t)slen);
    }
    BBStr *r = vog_str_from_buf(buf, total);
    free(buf);
    __bbStrRelease(s);
    return r;
}

BBStr *_frset(BBStr *s, int32_t size) {
    if (size < 0) size = 0;
    char *buf = (char *)malloc((size_t)size + 1);
    memset(buf, ' ', (size_t)size);
    int32_t slen = s ? s->len : 0;
    if (slen >= size) {
        if (size > 0) memcpy(buf, s->data, (size_t)size);
    } else if (slen > 0) {
        memcpy(buf + (size - slen), s->data, (size_t)slen);
    }
    BBStr *r = vog_str_from_buf(buf, size);
    free(buf);
    __bbStrRelease(s);
    return r;
}

/* ==========================================================================
 * Math & RNG (Blitz3D uses DEGREES for Sin/Cos/ATan2!)
 * ========================================================================== */

static uint32_t g_rng_state = 0x1234;

static uint32_t bb_rnd_next(void) {
    /* Exact Blitz3D Park-Miller LCG verified @ 0x1001d6f2 in vog_unpacked_image.bin */
    int32_t s = (int32_t)g_rng_state;
    s = 48271 * (s % 44488) - 3399 * (s / 44488);
    if (s < 0) s += 2147483647;
    g_rng_state = (uint32_t)s;
    return g_rng_state;
}

static float bb_rnd_unit(void) {
    /* Exact 16-bit extraction & float scale verified @ 0x1001d735..0x1001d74e:
     *   (float)(state & 0xFFFF) * (1.0f / 65536.0f) + (0.5f / 65536.0f) */
    return (float)(bb_rnd_next() & 0xFFFFu) * (1.0f / 65536.0f) + (0.5f / 65536.0f);
}

void _fseedrnd(int32_t seed) {
    /* Verified @ 0x1001d77d: masks to low 16 bits, maps 0 -> 1 */
    seed &= 0xFFFF;
    g_rng_state = (seed == 0) ? 1u : (uint32_t)seed;
}

float _frnd(float from, float to) {
    return from + bb_rnd_unit() * (to - from);
}

int32_t _frand(int32_t from, int32_t to) {
    if (to < from) { int32_t t = from; from = to; to = t; }
    int32_t range = to - from + 1;
    int32_t r = from + (int32_t)(bb_rnd_unit() * (float)range);
    if (r > to) r = to;
    return r;
}

float _fsin(float degrees) {
    return sinf(degrees * (3.14159265358979323846f / 180.0f));
}

float _fatan2(float floata, float floatb) {
    return atan2f(floata, floatb) * (180.0f / 3.14159265358979323846f);
}

float _ffloor(float x) { return floorf(x); }
float _fsqr(float x) { return (x > 0.0f) ? sqrtf(x) : 0.0f; }

/* ==========================================================================
 * System, Clock & CallDLL (wired directly to decompiled blitzsys.c!)
 * ========================================================================== */

static uint32_t g_det_ms = 1000;

void vog_clock_tick_flip(void) {
    if (g_vog_cfg.det_clock) {
        g_det_ms += (uint32_t)(g_vog_cfg.det_step_ms > 0 ? g_vog_cfg.det_step_ms : 33);
    }
}

int32_t _fmillisecs(void) {
    if (g_vog_cfg.det_clock) {
        /* Advance 1ms per poll so busy-wait MilliSecs() timers (e.g. HQ cutscenes) never stall */
        g_det_ms += 1;
        return (int32_t)g_det_ms;
    }
    return (int32_t)SDL_GetTicks();
}

BBStr *_fcurrentdate(void) {
    static const char *months[12] = {
        "Jan","Feb","Mar","Apr","May","Jun","Jul","Aug","Sep","Oct","Nov","Dec"
    };
    time_t t = time(NULL);
    struct tm *tmv = localtime(&t);
    char buf[32];
    if (tmv) {
        snprintf(buf, sizeof(buf), "%02d %s %04d", tmv->tm_mday, months[tmv->tm_mon % 12], tmv->tm_year + 1900);
    } else {
        strcpy(buf, "01 Jan 2002");
    }
    return vog_str_from_cstr(buf);
}

BBStr *_fcurrenttime(void) {
    time_t t = time(NULL);
    struct tm *tmv = localtime(&t);
    char buf[32];
    if (tmv) {
        snprintf(buf, sizeof(buf), "%02d:%02d:%02d", tmv->tm_hour, tmv->tm_min, tmv->tm_sec);
    } else {
        strcpy(buf, "00:00:00");
    }
    return vog_str_from_cstr(buf);
}

void _fdebuglog(BBStr *msg) {
    if (g_vog_cfg.verbose) {
        fprintf(stderr, "[DebugLog] %s\n", vog_str_cstr(msg));
    }
    __bbStrRelease(msg);
}

void _fruntimeerror(BBStr *msg) {
    fprintf(stderr, "[RuntimeError] %s\n", vog_str_cstr(msg));
    __bbStrRelease(msg);
    vog_request_quit(1);
    exit(1);
}

void _fend(void) {
    vog_request_quit(0);
    exit(0);
}

int32_t _fcalldll(BBStr *dll_name, BBStr *func_name, int32_t in_bank, int32_t out_bank) {
    int32_t in_sz = 0, out_sz = 0;
    uint8_t *in_ptr = vog_bank_ptr(in_bank, &in_sz);
    uint8_t *out_ptr = vog_bank_ptr(out_bank, &out_sz);
    const char *dn = vog_str_cstr(dll_name);
    const char *fn = vog_str_cstr(func_name);
    int32_t r = 0;
    if (strstr(dn, "blitzsys") || strstr(dn, "BLITZSYS")) {
        r = blitzsys_dispatch(fn, in_ptr, in_sz, out_ptr, out_sz);
    } else if (g_vog_cfg.verbose) {
        fprintf(stderr, "[CallDLL] Unknown DLL %s!%s\n", dn, fn);
    }
    __bbStrRelease(dll_name);
    __bbStrRelease(func_name);
    return r;
}
