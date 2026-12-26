/* Blitz3D File & Bank I/O + Case-Insensitive Linux Path & Virtual CD-ROM Resolver. */
#include "vog_port.h"

#include <ctype.h>
#include <dirent.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

extern BBStr *vog_str_from_buf(const char *buf, int32_t len);
extern BBStr *vog_str_from_cstr(const char *cstr);
extern const char *vog_str_cstr(const BBStr *s);

/* ==========================================================================
 * Path Resolution: Windows backslashes, case-insensitive lookup, virtual CD D:\
 * ========================================================================== */

static char g_game_root[1024] = ".";
static char g_cur_dir[1024] = ""; /* relative subdir inside g_game_root */

void vog_fs_init(const char *game_dir) {
    if (game_dir && game_dir[0]) {
        snprintf(g_game_root, sizeof(g_game_root), "%s", game_dir);
    } else {
        snprintf(g_game_root, sizeof(g_game_root), ".");
    }
    /* Strip trailing slashes */
    size_t n = strlen(g_game_root);
    while (n > 1 && (g_game_root[n - 1] == '/' || g_game_root[n - 1] == '\\')) {
        g_game_root[--n] = '\0';
    }
    g_cur_dir[0] = '\0';
}

const char *vog_get_game_dir(void) {
    return g_game_root;
}

static bool ci_match(const char *a, const char *b) {
    while (*a && *b) {
        if (tolower((unsigned char)*a) != tolower((unsigned char)*b)) return false;
        a++; b++;
    }
    return *a == '\0' && *b == '\0';
}

static void path_join(char *dst, size_t cap, const char *a, const char *b) {
    size_t la = strlen(a);
    size_t lb = strlen(b);
    if (la + 1 + lb >= cap) {
        if (cap > 0) dst[0] = '\0';
        return;
    }
    if (dst != a) memcpy(dst, a, la);
    dst[la] = '/';
    memcpy(dst + la + 1, b, lb);
    dst[la + 1 + lb] = '\0';
}

static bool resolve_ci_components(const char *base_dir, const char *rel_path, char *out_buf, size_t out_sz, bool for_write) {
    char cur[2048];
    snprintf(cur, sizeof(cur), "%s", base_dir);
    for (char *q = cur; *q; q++) if (*q == '\\') *q = '/';
    size_t clen = strlen(cur);
    while (clen > 1 && cur[clen - 1] == '/') cur[--clen] = '\0';

    char tmp[1024];
    snprintf(tmp, sizeof(tmp), "%s", rel_path);
    for (char *p = tmp; *p; p++) {
        if (*p == '\\') *p = '/';
    }

    char *p = tmp;
    while (*p == '/') p++;

    while (*p) {
        char *slash = strchr(p, '/');
        if (slash) *slash = '\0';
        if (strcmp(p, ".") == 0 || p[0] == '\0') {
            if (!slash) break;
            p = slash + 1;
            continue;
        }
        if (strcmp(p, "..") == 0) {
            clen = strlen(cur);
            while (clen > 1 && cur[clen - 1] == '/') cur[--clen] = '\0';
            char *last = strrchr(cur, '/');
            if (last && last > cur && strcmp(last + 1, "..") != 0) {
                *last = '\0';
            } else if (!last && cur[0] && strcmp(cur, ".") != 0 && strcmp(cur, "..") != 0) {
                snprintf(cur, sizeof(cur), ".");
            } else {
                char joined[2048];
                path_join(joined, sizeof(joined), cur, "..");
                snprintf(cur, sizeof(cur), "%s", joined);
            }
            if (!slash) break;
            p = slash + 1;
            continue;
        }

        /* Try exact match first (fast path) */
        char candidate[2048];
        path_join(candidate, sizeof(candidate), cur, p);
        struct stat st;
        if (stat(candidate, &st) == 0) {
            snprintf(cur, sizeof(cur), "%s", candidate);
        } else {
            /* Case-insensitive directory scan */
            DIR *d = opendir(cur);
            bool found = false;
            if (d) {
                struct dirent *de;
                while ((de = readdir(d)) != NULL) {
                    if (ci_match(de->d_name, p)) {
                        path_join(candidate, sizeof(candidate), cur, de->d_name);
                        snprintf(cur, sizeof(cur), "%s", candidate);
                        found = true;
                        break;
                    }
                }
                closedir(d);
            }
            if (!found) {
                if (for_write && !slash) {
                    path_join(candidate, sizeof(candidate), cur, p);
                    snprintf(out_buf, out_sz, "%s", candidate);
                    return true;
                }
                path_join(candidate, sizeof(candidate), cur, p);
                snprintf(out_buf, out_sz, "%s", candidate);
                return false;
            }
        }
        if (!slash) break;
        p = slash + 1;
    }

    snprintf(out_buf, out_sz, "%s", cur);
    return true;
}

static bool is_virtual_cd_path(const char *p, const char **rest_out) {
    /* Virtual CD-ROM drive reported by blitzsys.c is D:\ */
    if (p && ((p[0] == 'D' || p[0] == 'd') && p[1] == ':' && (p[2] == '\\' || p[2] == '/' || p[2] == '\0'))) {
        const char *r = p + 2;
        while (*r == '\\' || *r == '/') r++;
        if (rest_out) *rest_out = r;
        return true;
    }
    return false;
}

bool vog_resolve_path(const char *bb_path, char *out_buf, size_t out_sz, bool for_write) {
    if (!bb_path) {
        snprintf(out_buf, out_sz, "%s", g_game_root);
        return true;
    }
    const char *cd_rest = NULL;
    if (is_virtual_cd_path(bb_path, &cd_rest)) {
        char cd_base[2048];
        path_join(cd_base, sizeof(cd_base), g_game_root, "cdrom");
        if (resolve_ci_components(cd_base, cd_rest, out_buf, out_sz, for_write)) return true;
        return resolve_ci_components(g_game_root, cd_rest, out_buf, out_sz, for_write);
    }

    /* Normalize backslashes for direct / root-prefixed path checks (both reads and writes!) */
    char norm_direct[2048];
    snprintf(norm_direct, sizeof(norm_direct), "%s", bb_path);
    for (char *q = norm_direct; *q; q++) if (*q == '\\') *q = '/';

    /* Strip g_game_root prefix whenever the path already starts with g_game_root
     * (e.g. _fcurrentdir() + "savegame\\vog.sav" in _fmenu_initialize()), for BOTH
     * reads and writes, so writes never double-prefix into a nested duplicate directory! */
    char norm_root[1024];
    snprintf(norm_root, sizeof(norm_root), "%s", g_game_root);
    for (char *q = norm_root; *q; q++) if (*q == '\\') *q = '/';
    size_t rlen = strlen(norm_root);
    while (rlen > 1 && norm_root[rlen - 1] == '/') norm_root[--rlen] = '\0';
    if (rlen > 0 && strncmp(norm_direct, norm_root, rlen) == 0 &&
        (norm_direct[rlen] == '/' || norm_direct[rlen] == '\0')) {
        const char *sub = norm_direct + rlen;
        while (*sub == '/') sub++;
        return resolve_ci_components(g_game_root, sub, out_buf, out_sz, for_write);
    }

    /* Absolute POSIX path outside g_game_root */
    if (norm_direct[0] == '/') {
        snprintf(out_buf, out_sz, "%s", norm_direct);
        struct stat st;
        return for_write || stat(out_buf, &st) == 0;
    }

    if (!for_write) {
        struct stat st;
        if (stat(norm_direct, &st) == 0) {
            snprintf(out_buf, out_sz, "%s", norm_direct);
            return true;
        }
    }

    /* Strip leading ".\" or "./" */
    while (bb_path[0] == '.' && (bb_path[1] == '\\' || bb_path[1] == '/')) bb_path += 2;

    /* Try relative to g_cur_dir first, then g_game_root */
    if (g_cur_dir[0]) {
        char base[2048];
        path_join(base, sizeof(base), g_game_root, g_cur_dir);
        if (resolve_ci_components(base, bb_path, out_buf, out_sz, for_write)) return true;
    }
    return resolve_ci_components(g_game_root, bb_path, out_buf, out_sz, for_write);
}

static bool ci_starts_with(const char *s, const char *prefix) {
    while (*prefix) {
        if (tolower((unsigned char)*s) != tolower((unsigned char)*prefix)) return false;
        s++; prefix++;
    }
    return true;
}

static bool strip_game_root_prefix(const char *resolved, char *rel_out, size_t rel_sz) {
    char norm_res[1024], norm_root[1024];
    snprintf(norm_res, sizeof(norm_res), "%s", resolved);
    snprintf(norm_root, sizeof(norm_root), "%s", g_game_root);
    for (char *p = norm_res; *p; p++) if (*p == '\\') *p = '/';
    for (char *p = norm_root; *p; p++) if (*p == '\\') *p = '/';
    size_t rlen = strlen(norm_root);
    while (rlen > 1 && norm_root[rlen - 1] == '/') norm_root[--rlen] = '\0';

    if (rlen > 0 && strncmp(norm_res, norm_root, rlen) == 0 && norm_res[rlen] == '/') {
        snprintf(rel_out, rel_sz, "%s", norm_res + rlen + 1);
        return true;
    }
    /* Fallback: locate "/gfx/" case-insensitively inside resolved path */
    for (const char *p = norm_res; *p; p++) {
        if (p[0] == '/' && ci_starts_with(p + 1, "gfx/")) {
            snprintf(rel_out, rel_sz, "%s", p + 1);
            return true;
        }
    }
    if (ci_starts_with(norm_res, "gfx/")) {
        snprintf(rel_out, rel_sz, "%s", norm_res);
        return true;
    }
    return false;
}

static bool try_hd_in_dir(const char *hd_root, const char *rel_path, char *out_buf, size_t out_sz) {
    if (!hd_root || !hd_root[0]) return false;
    struct stat st;
    if (stat(hd_root, &st) != 0 || !S_ISDIR(st.st_mode)) return false;

    char base_rel[1024];
    snprintf(base_rel, sizeof(base_rel), "%s", rel_path);
    char *dot = strrchr(base_rel, '.');
    char *slash = strrchr(base_rel, '/');
    if (dot && (!slash || dot > slash)) *dot = '\0';

    static const char *exts[] = { ".png", ".jpg", ".jpeg", ".bmp", ".tga" };
    char cand[1100];
    for (size_t i = 0; i < sizeof(exts) / sizeof(exts[0]); i++) {
        snprintf(cand, sizeof(cand), "%s%s", base_rel, exts[i]);
        if (resolve_ci_components(hd_root, cand, out_buf, out_sz, false)) return true;
    }
    return resolve_ci_components(hd_root, rel_path, out_buf, out_sz, false);
}

bool vog_resolve_hd_asset(const char *rel_path, char *out_buf, size_t out_sz) {
    if (!rel_path || !rel_path[0]) return false;
    if (g_vog_cfg.hd_dir && g_vog_cfg.hd_dir[0]) {
        return try_hd_in_dir(g_vog_cfg.hd_dir, rel_path, out_buf, out_sz);
    }
    char game_hd[1200];
    path_join(game_hd, sizeof(game_hd), g_game_root, "hd_gfx");
    if (try_hd_in_dir(game_hd, rel_path, out_buf, out_sz)) return true;
    if (try_hd_in_dir("hd_gfx", rel_path, out_buf, out_sz)) return true;
    return false;
}

bool vog_resolve_hd_override(const char *resolved_orig_path, char *out_buf, size_t out_sz) {
    if (g_vog_cfg.no_hd || !resolved_orig_path || !resolved_orig_path[0]) return false;
    char rel[1024];
    if (!strip_game_root_prefix(resolved_orig_path, rel, sizeof(rel))) return false;
    return vog_resolve_hd_asset(rel, out_buf, out_sz);
}

/* ==========================================================================
 * File Handles (1..255)
 * ========================================================================== */

#define MAX_BB_FILES 256
static FILE *g_files[MAX_BB_FILES];

static int32_t alloc_file_slot(FILE *fp) {
    if (!fp) return 0;
    for (int32_t i = 1; i < MAX_BB_FILES; i++) {
        if (!g_files[i]) {
            g_files[i] = fp;
            return i;
        }
    }
    fclose(fp);
    return 0;
}

static FILE *get_file(int32_t h) {
    if (h <= 0 || h >= MAX_BB_FILES) return NULL;
    return g_files[h];
}

int32_t _freadfile(BBStr *filename) {
    char path[1024];
    int32_t h = 0;
    if (vog_resolve_path(vog_str_cstr(filename), path, sizeof(path), false)) {
        h = alloc_file_slot(fopen(path, "rb"));
    }
    __bbStrRelease(filename);
    return h;
}

int32_t _fwritefile(BBStr *filename) {
    char path[1024];
    vog_resolve_path(vog_str_cstr(filename), path, sizeof(path), true);
    FILE *fp = fopen(path, "wb");
    int32_t h = alloc_file_slot(fp);
    __bbStrRelease(filename);
    return h;
}

void _fclosefile(int32_t file_stream) {
    if (file_stream > 0 && file_stream < MAX_BB_FILES && g_files[file_stream]) {
        fclose(g_files[file_stream]);
        g_files[file_stream] = NULL;
    }
}

int32_t _feof(int32_t stream) {
    FILE *fp = get_file(stream);
    if (!fp) return 1;
    int c = fgetc(fp);
    if (c == EOF) return 1;
    ungetc(c, fp);
    return 0;
}

int32_t _ffilepos(int32_t file_stream) {
    FILE *fp = get_file(file_stream);
    return fp ? (int32_t)ftell(fp) : 0;
}

int32_t _fseekfile(int32_t file_stream, int32_t pos) {
    FILE *fp = get_file(file_stream);
    if (!fp) return 0;
    fseek(fp, (long)pos, SEEK_SET);
    return (int32_t)ftell(fp);
}

int32_t _ffilesize(BBStr *file) {
    const char *raw = vog_str_cstr(file);
    const char *cd_rest = NULL;
    if (is_virtual_cd_path(raw, &cd_rest) && ci_match(cd_rest, "vog_instalar.exe")) {
        __bbStrRelease(file);
        return 50888569; /* authentic retail installer size on virtual CD */
    }
    char path[1024];
    int32_t sz = 0;
    if (vog_resolve_path(raw, path, sizeof(path), false)) {
        struct stat st;
        if (stat(path, &st) == 0 && S_ISREG(st.st_mode)) sz = (int32_t)st.st_size;
    }
    __bbStrRelease(file);
    return sz;
}

int32_t _ffiletype(BBStr *file) {
    const char *raw = vog_str_cstr(file);
    const char *cd_rest = NULL;
    if (is_virtual_cd_path(raw, &cd_rest) && ci_match(cd_rest, "vog_instalar.exe")) {
        __bbStrRelease(file);
        return 1; /* file exists on virtual CD */
    }
    char path[1024];
    int32_t r = 0;
    if (vog_resolve_path(raw, path, sizeof(path), false)) {
        struct stat st;
        if (stat(path, &st) == 0) {
            if (S_ISREG(st.st_mode)) r = 1;
            else if (S_ISDIR(st.st_mode)) r = 2;
        }
    }
    __bbStrRelease(file);
    return r;
}

void _fdeletefile(BBStr *file) {
    char path[1024];
    if (vog_resolve_path(vog_str_cstr(file), path, sizeof(path), false)) {
        remove(path);
    }
    __bbStrRelease(file);
}

void _fcreatedir(BBStr *dir) {
    char path[1024];
    vog_resolve_path(vog_str_cstr(dir), path, sizeof(path), true);
    mkdir(path, 0755);
    __bbStrRelease(dir);
}

void _fchangedir(BBStr *dir) {
    const char *raw = vog_str_cstr(dir);
    if (!raw || !raw[0] || strcmp(raw, "\\") == 0 || strcmp(raw, "/") == 0) {
        g_cur_dir[0] = '\0';
    } else {
        char norm[512];
        snprintf(norm, sizeof(norm), "%s", raw);
        for (char *p = norm; *p; p++) if (*p == '\\') *p = '/';
        size_t nl = strlen(norm);
        while (nl > 1 && norm[nl - 1] == '/') norm[--nl] = '\0';

        /* Strip g_game_root prefix if absolute / returned by CurrentDir() */
        char combined[2048];
        size_t rlen = strlen(g_game_root);
        if (rlen > 0 && strncmp(norm, g_game_root, rlen) == 0 &&
            (norm[rlen] == '\0' || norm[rlen] == '/')) {
            const char *sub = norm + rlen;
            while (*sub == '/') sub++;
            snprintf(combined, sizeof(combined), "%s", sub);
        } else if (g_cur_dir[0]) {
            path_join(combined, sizeof(combined), g_cur_dir, norm);
        } else {
            snprintf(combined, sizeof(combined), "%s", norm);
        }

        /* Normalize '.' and '..' components and strip trailing slashes */
        char out[1024] = "";
        char *tok = combined;
        while (*tok) {
            while (*tok == '/') tok++;
            if (!*tok) break;
            char *slash = strchr(tok, '/');
            if (slash) *slash = '\0';
            if (strcmp(tok, ".") == 0) {
                /* no-op */
            } else if (strcmp(tok, "..") == 0) {
                char *last = strrchr(out, '/');
                if (last) *last = '\0';
                else out[0] = '\0';
            } else if (tok[0]) {
                if (out[0]) {
                    char next[2048];
                    path_join(next, sizeof(next), out, tok);
                    snprintf(out, sizeof(out), "%.*s", (int)sizeof(out) - 1, next);
                } else {
                    snprintf(out, sizeof(out), "%.*s", (int)sizeof(out) - 1, tok);
                }
            }
            if (!slash) break;
            tok = slash + 1;
        }
        snprintf(g_cur_dir, sizeof(g_cur_dir), "%s", out);
    }
    __bbStrRelease(dir);
}

BBStr *_fcurrentdir(void) {
    char out[2048];
    if (g_cur_dir[0]) {
        path_join(out, sizeof(out) - 1, g_game_root, g_cur_dir);
        strcat(out, "/");
    } else {
        snprintf(out, sizeof(out), "%s/", g_game_root);
    }
    return vog_str_from_cstr(out);
}

int32_t _freadbyte(int32_t stream) {
    FILE *fp = get_file(stream);
    if (!fp) return 0;
    int c = fgetc(fp);
    return (c == EOF) ? 0 : (c & 0xFF);
}

int32_t _freadint(int32_t stream) {
    FILE *fp = get_file(stream);
    uint8_t b[4] = {0};
    if (!fp || fread(b, 1, 4, fp) != 4) return 0;
    return (int32_t)((uint32_t)b[0] | ((uint32_t)b[1] << 8) | ((uint32_t)b[2] << 16) | ((uint32_t)b[3] << 24));
}

float _freadfloat(int32_t stream) {
    int32_t bits = _freadint(stream);
    return bb_i2f_bits(bits);
}

BBStr *_freadline(int32_t stream) {
    FILE *fp = get_file(stream);
    if (!fp) return vog_str_from_buf("", 0);
    size_t cap = 256, len = 0;
    char *buf = (char *)malloc(cap);
    int c;
    while ((c = fgetc(fp)) != EOF) {
        if (c == '\r') {
            int n = fgetc(fp);
            if (n != '\n' && n != EOF) ungetc(n, fp);
            break;
        }
        if (c == '\n') break;
        if (len + 2 > cap) { cap *= 2; buf = (char *)realloc(buf, cap); }
        buf[len++] = (char)c;
    }
    BBStr *r = vog_str_from_buf(buf, (int32_t)len);
    free(buf);
    return r;
}

BBStr *_freadstring(int32_t stream) {
    int32_t n = _freadint(stream);
    if (n <= 0 || n > 16 * 1024 * 1024) return vog_str_from_buf("", 0);
    FILE *fp = get_file(stream);
    char *buf = (char *)calloc(1, (size_t)n);
    if (fp) {
        size_t got = fread(buf, 1, (size_t)n, fp);
        (void)got;
    }
    BBStr *r = vog_str_from_buf(buf, n);
    free(buf);
    return r;
}

void _fwritebyte(int32_t stream, int32_t byte_val) {
    FILE *fp = get_file(stream);
    if (fp) fputc(byte_val & 0xFF, fp);
}

void _fwriteint(int32_t stream, int32_t int_val) {
    FILE *fp = get_file(stream);
    if (!fp) return;
    uint32_t u = (uint32_t)int_val;
    uint8_t b[4] = { (uint8_t)(u & 0xFF), (uint8_t)((u >> 8) & 0xFF), (uint8_t)((u >> 16) & 0xFF), (uint8_t)((u >> 24) & 0xFF) };
    fwrite(b, 1, 4, fp);
}

void _fwritefloat(int32_t stream, float float_val) {
    _fwriteint(stream, bb_f2i_bits(float_val));
}

void _fwriteline(int32_t stream, BBStr *s) {
    FILE *fp = get_file(stream);
    if (fp) {
        if (s && s->len > 0) fwrite(s->data, 1, (size_t)s->len, fp);
        fwrite("\r\n", 1, 2, fp);
    }
    __bbStrRelease(s);
}

void _fwritestring(int32_t stream, BBStr *s) {
    FILE *fp = get_file(stream);
    int32_t len = s ? s->len : 0;
    if (fp) {
        _fwriteint(stream, len);
        if (len > 0) fwrite(s->data, 1, (size_t)len, fp);
    }
    __bbStrRelease(s);
}

/* ==========================================================================
 * Memory Banks (1..255)
 * ========================================================================== */

typedef struct BBBank {
    uint8_t *data;
    int32_t size;
} BBBank;

#define MAX_BB_BANKS 256
static BBBank g_banks[MAX_BB_BANKS];

uint8_t *vog_bank_ptr(int32_t handle, int32_t *out_size) {
    if (handle <= 0 || handle >= MAX_BB_BANKS || !g_banks[handle].data) {
        if (out_size) *out_size = 0;
        return NULL;
    }
    if (out_size) *out_size = g_banks[handle].size;
    return g_banks[handle].data;
}

int32_t _fcreatebank(int32_t size) {
    if (size < 0) size = 0;
    for (int32_t i = 1; i < MAX_BB_BANKS; i++) {
        if (!g_banks[i].data) {
            g_banks[i].data = (uint8_t *)calloc(1, (size_t)(size > 0 ? size : 1));
            g_banks[i].size = size;
            return i;
        }
    }
    return 0;
}

void _ffreebank(int32_t bank) {
    if (bank > 0 && bank < MAX_BB_BANKS && g_banks[bank].data) {
        free(g_banks[bank].data);
        g_banks[bank].data = NULL;
        g_banks[bank].size = 0;
    }
}

int32_t _fbanksize(int32_t bank) {
    if (bank <= 0 || bank >= MAX_BB_BANKS || !g_banks[bank].data) return 0;
    return g_banks[bank].size;
}

int32_t _fpeekbyte(int32_t bank, int32_t offset) {
    int32_t sz = 0;
    uint8_t *p = vog_bank_ptr(bank, &sz);
    if (!p || offset < 0 || offset >= sz) return 0;
    return p[offset];
}

int32_t _fpeekint(int32_t bank, int32_t offset) {
    int32_t sz = 0;
    uint8_t *p = vog_bank_ptr(bank, &sz);
    if (!p || offset < 0 || offset + 4 > sz) return 0;
    return (int32_t)((uint32_t)p[offset] | ((uint32_t)p[offset + 1] << 8) | ((uint32_t)p[offset + 2] << 16) | ((uint32_t)p[offset + 3] << 24));
}

void _fpokebyte(int32_t bank, int32_t offset, int32_t value) {
    int32_t sz = 0;
    uint8_t *p = vog_bank_ptr(bank, &sz);
    if (!p || offset < 0 || offset >= sz) return;
    p[offset] = (uint8_t)(value & 0xFF);
}

void _fpokeint(int32_t bank, int32_t offset, int32_t value) {
    int32_t sz = 0;
    uint8_t *p = vog_bank_ptr(bank, &sz);
    if (!p || offset < 0 || offset + 4 > sz) return;
    uint32_t u = (uint32_t)value;
    p[offset + 0] = (uint8_t)(u & 0xFF);
    p[offset + 1] = (uint8_t)((u >> 8) & 0xFF);
    p[offset + 2] = (uint8_t)((u >> 16) & 0xFF);
    p[offset + 3] = (uint8_t)((u >> 24) & 0xFF);
}

int32_t _fwritebytes(int32_t bank, int32_t file, int32_t offset, int32_t count) {
    int32_t sz = 0;
    uint8_t *p = vog_bank_ptr(bank, &sz);
    FILE *fp = get_file(file);
    if (!p || !fp || offset < 0 || count <= 0 || offset + count > sz) return 0;
    return (int32_t)fwrite(p + offset, 1, (size_t)count, fp);
}
