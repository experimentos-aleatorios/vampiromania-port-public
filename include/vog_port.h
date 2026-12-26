#ifndef VOG_PORT_H
#define VOG_PORT_H

#include <stdint.h>
#include <stdbool.h>
#include <stddef.h>
#include "bb_core.h"
#include "bb_types.h"
#include "bb_globals.h"
#include "bb_runtime.h"
#include "vog_funcs.h"

/* ==========================================================================
 * Port configuration & CLI options
 * ========================================================================== */

typedef struct VogConfig {
    const char *game_dir;     /* Path to extracted game/ directory */
    int req_width;            /* 0 = follow game Graphics/Graphics3D calls */
    int req_height;
    bool windowed;            /* true = windowed mode (default on Linux) */
    bool fullscreen;
    bool widescreen;          /* 16:9 Hor+ widescreen mode (--16:9 / --widescreen / --720p / --1080p) */
    bool cheats;              /* unlock cheats toolbar (F3:HP F4:MP F5:Gear F6:Heal F7:TP F8:Arrow F9:Next C:Cam F12:HD) */
    bool inf_hp;              /* runtime toggle (F3 under --cheats): infinite health/god mode & stamina (except pits) */
    bool inf_mp;              /* runtime toggle (F4 under --cheats): infinite mana (Ecaterina stays at 100) */
    bool arrow;               /* runtime toggle (F8 under --cheats): Crazy Taxi 3D objective arrow */
    bool teleport;            /* runtime toggle (F7 under --cheats): instant click-to-teleport */
    bool freecam;             /* runtime toggle (C under --cheats): free-flying WASD+mouse camera */
    bool hd_classic;          /* runtime toggle (F12 under --cheats): swap live between HD and original retail textures */
    bool tips_en;             /* runtime toggle (L): false = Brazilian Portuguese (default), true = English */
    bool debug;               /* --debug: recover dead dev tools (FPS, Wireframe, Hitboxes, BBox, Speed, VCR) */
    const char *record_demo;  /* --record <file.vmnd>: record deterministic VCR input demo */
    const char *play_demo;    /* --play <file.vmnd>: replay deterministic VCR input demo */
    bool low_spec;            /* conservative limits for older GPUs / software GL */
    bool no_mirrors;          /* disable planar mirror stencil pass */
    bool no_fog;              /* disable GL fog */
    bool skip_movies;         /* skip intro/cutscene AVIs immediately */
    bool no_audio;            /* disable audio output (auto-set in --smoke) */
    bool headless;            /* no window / dummy driver (--smoke / --selftest) */
    bool selftest;            /* run built-in C11 lifted-logic self-tests and exit */
    int smoke_frames;         /* >0: exit cleanly after N Flip() calls */
    const char *dump_frame;   /* optional PPM screenshot path captured before smoke exit */
    int start_level;          /* >0: boot directly into 3D level N (1..10) */
    int max_tex_size;         /* 0 = GPU GL_MAX_TEXTURE_SIZE (capped to 512 in --low-spec) */
    bool det_clock;           /* deterministic virtual millisecond clock */
    int det_step_ms;          /* ms per Flip() when det_clock is active (default 33) */
    const char *hd_dir;       /* --hd-dir <path>: optional directory of reconstructed HD 16:9 stills */
    bool no_hd;               /* --no-hd: disable HD 16:9 image overrides even if hd_gfx/ exists */
    bool verbose;
} VogConfig;

extern VogConfig g_vog_cfg;

/* ==========================================================================
 * Probed OpenGL hardware capabilities (OpenGL 1.4 / 2.1 Compatibility First)
 * ========================================================================== */

typedef struct VogGLCaps {
    int gl_major;
    int gl_minor;
    char vendor[128];
    char renderer[128];
    char version[128];
    int max_tex_size;
    int max_tex_units;
    int max_lights;
    int stencil_bits;
    float max_anisotropy;
    bool has_npot;
    bool has_multitex;
    bool has_clamp_to_edge;
    bool has_vbo;
    bool has_glsl;
    bool is_software;
    bool gl_active;
} VogGLCaps;

extern VogGLCaps g_gl_caps;

/* ==========================================================================
 * Internal runtime subsystem hooks
 * ========================================================================== */

/* Core / lifecycle */
void vog_core_init(void);
void vog_core_shutdown(void);
void vog_request_quit(int exit_code);
bool vog_should_quit(void);

/* Virtual clock */
void vog_clock_tick_flip(void);

/* Filesystem / case-insensitive path resolution */
void vog_fs_init(const char *game_dir);
bool vog_resolve_path(const char *bb_path, char *out_buf, size_t out_sz, bool for_write);
bool vog_resolve_hd_override(const char *resolved_orig_path, char *out_buf, size_t out_sz);
bool vog_resolve_hd_asset(const char *rel_path, char *out_buf, size_t out_sz);
const char *vog_get_game_dir(void);

/* Image decoding (pure C11: JPG baseline+progressive, PNG, TGA, BMP) */
uint8_t *vog_img_load_rgba(const char *path, int *out_w, int *out_h);
uint8_t *vog_img_load_rgba_ex(const char *path, int *out_w, int *out_h, bool *out_has_native_alpha);
void vog_img_free(uint8_t *rgba);

/* Font rasterization (pure C11 High-DPI vector Flora.ttf + fallback) */
typedef struct GlyphBmp {
    bool cached;
    int w, h;
    int xoff, yoff;
    int ss;         /* vector supersampling factor (1..4) */
    int advance;    /* logical 1x advance width */
    uint8_t *alpha; /* w * h */
} GlyphBmp;

void vog_font_init(void);
void vog_font_shutdown(void);
const GlyphBmp *vog_font_get_glyph(int32_t font_h, uint8_t ch);
int32_t vog_font_current(void);

/* Graphics / OpenGL 2.1 Compat + 2D layer */
void vog_gfx_init(void);
void vog_gfx_shutdown(void);
void vog_gfx_poll_events(void);
void vog_gfx_on_font_freed(int32_t font_h);
void vog_gfx_toggle_fullscreen(void);
void vog_gfx_refresh_viewport(void);
void vog_gfx_get_viewport(int *vx, int *vy, int *vw, int *vh);
void vog_gfx_get_2d_viewport(int *vx, int *vy, int *vw, int *vh);
void vog_gfx_get_drawable_size(int *dw, int *dh);
void vog_gfx_get_origin(int *ox, int *oy);
void vog_gfx_gfx_to_win(int gx, int gy, int *wx, int *wy);
int vog_gfx_width(void);
int vog_gfx_height(void);
bool vog_gfx_image_get_hd_info(int32_t image, int *out_hd_w, int *out_hd_h);
void vog_gfx_on_hd_toggle(void);
size_t vog_utf8_to_latin1(const char *src, char *dst, size_t dst_sz);

/* Testing cheats (--cheats: F3:HP, F4:MP, F5:Gear, F6:Heal, F7:TP, F8:Arrow, F9:Next, C:FreeCam, F12:HD/Orig, L:PT/EN) */
void vog_lang_tick(void);
void vog_hd_toggle_tick(void);
void vog_hd_toggle_draw_hud(void);
void vog_cheats_tick(void);
void vog_cheats_draw_hud(void);
void vog_tp_tick(void);
void vog_freecam_tick(bool from_render);
bool vog_freecam_is_active(void);
void vog_freecam_disable(void);
void vog_freecam_get_pose(float *x, float *y, float *z, float *pitch, float *yaw);

/* Port easter egg (press Shift -> / -> Ctrl in strict order: freeze, 5 soft white pulses, crossfade & lock) */
void vog_easter_egg_on_key_state(bool shift_down, bool slash_down, bool ctrl_down);
void vog_easter_egg_reset_input(void);
bool vog_easter_egg_is_pending(void);
bool vog_easter_egg_consume_pending(void);
void vog_easter_egg_eval_phase(float elapsed_sec, float *out_white_alpha, float *out_art_alpha);
void vog_gfx_run_easter_freeze(void);

/* Crazy Taxi-style 3D objective arrow (toggled via F8 under --cheats) */
void vog_arrow_tick(void);
void vog_arrow_draw_3d(void);
bool vog_arrow_get_objective(float *ox, float *oy, float *oz, char *label_buf, size_t label_sz);
bool vog_arrow_get_waypoint(float *wx, float *wy, float *wz, float *out_path_dist, char *label_buf, size_t label_sz);

/* Emulator-style Save / Load State (F1:Save, F2:Load, F10:Cycle Slot 1..5) */
void vog_savestate_tick(void);
void vog_savestate_draw_hud(void);
bool vog_savestate_save(int slot);
bool vog_savestate_load(int slot);

/* Recovered developer debug tools (--debug, --record, --play) */
void vog_debug_tick(void);
void vog_debug_draw_3d(void);
void vog_debug_draw_hud(void);
void vog_debug_shutdown(void);
bool vog_debug_is_bbox_active(void);
bool vog_debug_hitboxes_enabled(void);

/* 3D Scene / Entities / Meshes / Collisions */
void vog_scene_init(void);
void vog_scene_shutdown(void);
void vog_scene_render_camera_all(float tween);

/* Input */
void vog_input_init(void);
void vog_input_on_key(int sdl_scancode, bool down, int unicode_ch);
void vog_input_on_mouse_motion(int x, int y);
void vog_input_on_mouse_delta(int dx, int dy);
void vog_input_consume_mouse_delta(int *dx, int *dy);
void vog_input_on_mouse_button(int button, bool down);
void vog_input_begin_frame(void);
bool vog_input_raw_keydown(int dik);
void vog_input_set_freecam_suspend(bool active);
void vog_input_on_focus_lost(void);

/* Audio (SDL2_mixer) */
void vog_audio_init(void);
void vog_audio_shutdown(void);
void vog_audio_update_listener(float x, float y, float z, float yaw_deg);

/* Movies */
void vog_movie_shutdown(void);

/* Built-in native verification suite (--selftest) */
int vog_run_selftest(void);

#endif /* VOG_PORT_H */
