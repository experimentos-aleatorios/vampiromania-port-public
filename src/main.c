/* Vampiromania - O Game: Native 64-bit Linux Port Entry Point, CLI & Built-in Self-Test. */
#include "vog_port.h"
#include "vog_scene_int.h"
#include "blitzsys.h"

#include <SDL2/SDL.h>
#include <dirent.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

extern const char *vog_str_cstr(const BBStr *s);

#ifndef VOG_DEFAULT_GAME_DIR
#define VOG_DEFAULT_GAME_DIR "./game"
#endif

VogConfig g_vog_cfg = {
    .game_dir = VOG_DEFAULT_GAME_DIR,
    .req_width = 0,
    .req_height = 0,
    .windowed = true,
    .fullscreen = false,
    .widescreen = false,
    .cheats = false,
    .inf_hp = false,
    .inf_mp = false,
    .arrow = false,
    .teleport = false,
    .freecam = false,
    .tips_en = false,
    .debug = false,
    .record_demo = NULL,
    .play_demo = NULL,
    .low_spec = false,
    .no_mirrors = false,
    .no_fog = false,
    .skip_movies = false,
    .no_audio = false,
    .headless = false,
    .selftest = false,
    .smoke_frames = 0,
    .max_tex_size = 0,
    .det_clock = false,
    .det_step_ms = 33,
    .hd_dir = NULL,
    .no_hd = false,
    .verbose = false,
};

VogGLCaps g_gl_caps;

static void print_usage(const char *prog) {
    printf(
        "Vampiromania - O Game (Native 64-bit Linux Port, OpenGL 2.1 Compatibility)\n"
        "Usage: %s [options]\n"
        "  --game-dir <path>   Path to extracted game/ directory (default: " VOG_DEFAULT_GAME_DIR ")\n"
        "  --hd-dir <path>     Directory of reconstructed HD 16:9 stills (auto-detects <game_dir>/hd_gfx and ./hd_gfx)\n"
        "  --no-hd             Disable HD 16:9 still image overrides\n"
        "  --width <px>        Override 3D render width\n"
        "  --height <px>       Override 3D render height\n"
        "  --16:9, --widescreen Enable 16:9 Hor+ widescreen mode (default 1280x720)\n"
        "  --aspect <4:3|16:9> Set aspect ratio (4:3 or 16:9)\n"
        "  --720p              Render at 1280x720 (16:9 Hor+)\n"
        "  --1080p             Render at 1920x1080 (16:9 Hor+)\n"
        "  --windowed          Run in a window (default; Alt+Enter toggles fullscreen)\n"
        "  --fullscreen        Start in fullscreen (Alt+Enter toggles windowed)\n"
        "  --cheats            Enable cheat hotkeys (all start OFF): F3:HP F4:MP F5:Gear F6:Heal F7:TP F8:Arrow F9:Next C:FreeCam F12:HD/Orig\n"
        "  --debug             Recover original dev tools: F11:FPS M:Wireframe H:Hitboxes B:BBoxEditor -/=/0:Speed R:VCRRec\n"
        "  --record <file>     Record deterministic VCR input demo (.vmnd) using original _fvcr_record()\n"
        "  --play <file>       Replay a recorded VCR demo (.vmnd) deterministically using original _fvcr_play()\n"
        "  (In-game always)    F1: Save State | F2: Load State | F10: Cycle Save Slot (1..5) | L: Tips PT-BR/EN\n"
        "  --low-spec          Compatibility mode for older/low-end GPUs (cap textures 512px, disable mirrors)\n"
        "  --max-tex <px>      Cap uploaded texture dimension (power of two, e.g. 256/512/1024)\n"
        "  --no-mirrors        Disable planar mirror stencil pass\n"
        "  --no-fog            Disable OpenGL fog\n"
        "  --skip-movies       Skip intro & cutscene AVI movies\n"
        "  --no-audio          Disable audio output\n"
        "  --smoke <frames>    Headless smoke test for N Flip() calls\n"
        "  --gl-smoke <frames> Real OpenGL 2.1 smoke test for N Flip() calls\n"
        "  --dump-frame <ppm>  Save OpenGL framebuffer to PPM on smoke exit\n"
        "  --level <1..10>     Jump directly into 3D level N (skip menus)\n"
        "  --det-clock         Deterministic virtual millisecond clock\n"
        "  --selftest          Run native lifted-C11 semantic self-tests and exit\n"
        "  --verbose           Verbose runtime logging\n"
        "  -h, --help          Show this help\n",
        prog
    );
}

/* ==========================================================================
 * Built-in Native Verification Suite (--selftest)
 * Executes our lifted 64-bit C11 game code directly and asserts bit-exactness!
 * ========================================================================== */

static void walk_asset_test(const char *root, const char *rel_dir, int *img_ok, int *img_fail, int *b3d_ok, int *b3d_fail) {
    char dir[2048];
    if (rel_dir[0]) snprintf(dir, sizeof(dir), "%s/%s", root, rel_dir);
    else snprintf(dir, sizeof(dir), "%s", root);
    DIR *d = opendir(dir);
    if (!d) return;
    struct dirent *de;
    while ((de = readdir(d)) != NULL) {
        if (de->d_name[0] == '.' && (de->d_name[1] == '\0' || (de->d_name[1] == '.' && de->d_name[2] == '\0'))) continue;
        char full[2400], rel[1400];
        snprintf(full, sizeof(full), "%.*s/%s", 2048, dir, de->d_name);
        if (rel_dir[0]) snprintf(rel, sizeof(rel), "%.*s/%s", 1024, rel_dir, de->d_name);
        else snprintf(rel, sizeof(rel), "%s", de->d_name);
        struct stat st;
        if (stat(full, &st) != 0) continue;
        if (S_ISDIR(st.st_mode)) {
            walk_asset_test(root, rel, img_ok, img_fail, b3d_ok, b3d_fail);
        } else {
            const char *ext = strrchr(de->d_name, '.');
            if (!ext) continue;
            if (strcasecmp(ext, ".jpg") == 0 || strcasecmp(ext, ".png") == 0 ||
                strcasecmp(ext, ".tga") == 0 || strcasecmp(ext, ".bmp") == 0) {
                int w = 0, h = 0;
                uint8_t *rgba = vog_img_load_rgba(full, &w, &h);
                if (rgba && w > 0 && h > 0) { (*img_ok)++; vog_img_free(rgba); }
                else { (*img_fail)++; fprintf(stderr, "  [IMG FAIL] %s\n", rel); }
            } else if (strcasecmp(ext, ".b3d") == 0 || strcasecmp(ext, ".3ds") == 0) {
                int32_t m = _floadanimmesh(__bbStrConst(rel), 0);
                if (m > 0) { (*b3d_ok)++; _ffreeentity(m); }
                else { (*b3d_fail)++; fprintf(stderr, "  [MESH FAIL] %s\n", rel); }
            }
        }
    }
    closedir(d);
}

int vog_run_selftest(void) {
    int fails = 0;
    printf("=== Vampiromania Native 64-bit C11 Self-Test ===\n");

    /* 1. Lifted _fmd5() against RFC 1321 + Python hashlib test vectors! */
    __bbUndimArray(&_amd5_x);
    _amd5_x.scales[0] = 0;
    __bbDimArray(&_amd5_x);
    struct { const char *in; const char *want; } md5_cases[] = {
        { "", "d41d8cd98f00b204e9800998ecf8427e" },
        { "a", "0cc175b9c0f1b6a831c399e269772661" },
        { "abc", "900150983cd24fb0d6963f7d28e17f72" },
        { "message digest", "f96b697d7cb7938d525a2f31aaf161d0" },
        { "Vampiromania", "36c2be38a6d51b9dc7f3bc60890560c8" },
    };
    for (size_t i = 0; i < sizeof(md5_cases) / sizeof(md5_cases[0]); i++) {
        BBStr *res = _fmd5(__bbStrConst(md5_cases[i].in));
        const char *got = vog_str_cstr(res);
        if (strcasecmp(got, md5_cases[i].want) == 0) {
            printf("  [PASS] lifted _fmd5(%s) == %s\n", md5_cases[i].in, got);
        } else {
            printf("  [FAIL] lifted _fmd5(%s): got=%s want=%s\n", md5_cases[i].in, got, md5_cases[i].want);
            fails++;
        }
        __bbStrRelease(res);
    }

    /* 2. Lifted _fcurveangle() & _fanglediff() (x87 FPU math + fucompp checks) */
    float ca1 = _fcurveangle(0.0f, 90.0f, 0.5f);
    float ca2 = _fcurveangle(170.0f, -170.0f, 0.5f);
    float ad1 = _fanglediff(10.0f, 350.0f);
    if (fabsf(ca1 - 45.0f) < 0.01f && (fabsf(ca2 - 180.0f) < 0.01f || fabsf(ca2 + 180.0f) < 0.01f)) {
        printf("  [PASS] lifted _fcurveangle(0,90,0.5)=%.2f, (170,-170,0.5)=%.2f, _fanglediff(10,350)=%.2f\n", ca1, ca2, ad1);
    } else {
        printf("  [FAIL] lifted _fcurveangle: ca1=%.4f ca2=%.4f ad1=%.4f\n", ca1, ca2, ad1);
        fails++;
    }

    /* 3. Lifted _fgamesetfps(60) (struct _tgameskeleton + fildl + fdiv + idiv) */
    __bbObjStore(&_vg_gameskeleton, __bbObjNew(&_tgameskeleton_type));
    _fgamesetfps(60);
    if (fabsf(_vg_fdeltatime - (1.0f / 60.0f)) < 1e-5f && _vg_gameskeleton->target_fps == 60) {
        printf("  [PASS] lifted _fgamesetfps(60): _vg_fdeltatime=%.6f, target_fps=%d\n",
               _vg_fdeltatime, _vg_gameskeleton->target_fps);
    } else {
        printf("  [FAIL] lifted _fgamesetfps(60): dt=%.6f\n", _vg_fdeltatime);
        fails++;
    }

    /* 4. Decompiled blitzsys.c IEEE 802.3 CRC-32 & InitialiseDLL */
    int32_t ver = blitzsys_InitialiseDLL(NULL, 0, NULL, 0);
    uint32_t crc = (uint32_t)blitzsys_CRCBuffer("123456789", 9, NULL, 0);
    if (ver == 105 && crc == 0xCBF43926u) {
        printf("  [PASS] decompiled blitzsys.c: InitialiseDLL=%d, CRCBuffer(\"123456789\")=0x%08X\n", ver, crc);
    } else {
        printf("  [FAIL] blitzsys.c: ver=%d crc=0x%08X\n", ver, crc);
        fails++;
    }

    /* 5. Lifted _floadlanguagefile("pt-br.lng") + _fmsg("level1name") */
    __bbUndimArray(&_agparsedstr);
    _agparsedstr.scales[0] = 20;
    __bbDimArray(&_agparsedstr);
    (void)_floadlanguagefile(__bbStrConst("pt-br.lng"));
    BBStr *lv1 = _fmsg(__bbStrConst("level1name"));
    if (strcmp(vog_str_cstr(lv1), "Arrumando as malas") == 0) {
        printf("  [PASS] lifted _floadlanguagefile + _fmsg(\"level1name\") == \"%s\"\n", vog_str_cstr(lv1));
    } else {
        printf("  [FAIL] language load: lv1=\"%s\"\n", vog_str_cstr(lv1));
        fails++;
    }
    __bbStrRelease(lv1);

    /* 6. Lifted _ffilesize_checklist("") against all retail game/ files via __DATA! */
    int32_t chk = _ffilesize_checklist(__bbStrConst(""));
    if (chk == 1) {
        printf("  [PASS] lifted _ffilesize_checklist(\"\") == 1 (all retail files match __DATA sizes!)\n");
    } else {
        printf("  [FAIL] lifted _ffilesize_checklist(\"\") == %d\n", chk);
        fails++;
    }

    /* 7. Lifted _fiscd_inserted() via blitzsys.c + virtual CD D:\! */
    __bbStrStore(&_vsblitzsysdllnamea101b6, __bbStrConst("blitzsys"));
    int32_t cd_ok = _fiscd_inserted();
    if (cd_ok == 1) {
        printf("  [PASS] lifted _fiscd_inserted() == 1 (virtual CD drive=%s, setup.glp verified!)\n", vog_str_cstr(_vg_drive_letter));
    } else {
        printf("  [FAIL] lifted _fiscd_inserted == %d\n", cd_ok);
        fails++;
    }

    /* 8. Pure-C11 Flora.ttf rasterizer (Portuguese accented characters!) */
    int32_t fnt = _floadfont(__bbStrConst("Flora"), 24, 0, 0, 0);
    _fsetfont(fnt);
    int32_t sw = _fstringwidth(__bbStrConst("Vampiromania - A\347\343o"));
    if (fnt > 0 && sw > 50) {
        printf("  [PASS] pure-C11 Flora.ttf rasterizer: StringWidth(\"Vampiromania - Acao\") = %d px\n", sw);
    } else {
        printf("  [FAIL] Flora.ttf rasterizer: fnt=%d sw=%d\n", fnt, sw);
        fails++;
    }
    _ffreefont(fnt);

    /* 9. Decode ALL retail images (JPG baseline+progressive, PNG, TGA, BMP) & ALL 3D meshes (.b3d, .3ds)! */
    if (!getenv("VOG_FAST_SELFTEST")) {
    int img_ok = 0, img_fail = 0, b3d_ok = 0, b3d_fail = 0;
    walk_asset_test(vog_get_game_dir(), "", &img_ok, &img_fail, &b3d_ok, &b3d_fail);
    if (img_ok > 500 && img_fail == 0 && b3d_ok >= 120 && b3d_fail == 0) {
        printf("  [PASS] pure-C11 asset sweep: %d/%d images (JPG/PNG/TGA/BMP) + %d/%d 3D meshes (B3D/3DS) decoded!\n",
               img_ok, img_ok + img_fail, b3d_ok, b3d_ok + b3d_fail);
    } else {
        printf("  [FAIL] asset sweep: imgs=%d ok/%d fail, meshes=%d ok/%d fail\n", img_ok, img_fail, b3d_ok, b3d_fail);
        fails++;
    }

    /* 10. Lifted _floadglworld() across ALL 10 retail 3D .glw levels! */
    __bbUndimArray(&_aglw_stack);
    _aglw_stack.scales[0] = 100;
    __bbDimArray(&_aglw_stack);
    static const char *glw_levels[10] = {
        "gfx\\levels\\bighall\\bighall.glw",
        "gfx\\levels\\bridges\\bridges.glw",
        "gfx\\levels\\cemetery\\cemetery.glw",
        "gfx\\levels\\city\\city.glw",
        "gfx\\levels\\endgame\\endgame.glw",
        "gfx\\levels\\forest\\forest.glw",
        "gfx\\levels\\forest\\river.glw",
        "gfx\\levels\\mine\\mine.glw",
        "gfx\\levels\\snow\\snow.glw",
        "gfx\\levels\\underground\\underground.glw",
    };
    int lv_ok = 0, total_ents = 0, zero_ents = 0;
    for (int i = 0; i < 10; i++) {
        struct _tglworld *w = _floadglworld(__bbStrConst(glw_levels[i]));
        if (w != NULL) {
            int lv_zero = 0;
            for (struct _tgentity *ge = w->entities; ge; ge = ge->next_entity) {
                total_ents++;
                if (ge->entity == 0) {
                    printf("  [FAIL] %s entity '%s' failed to load (entity == 0)!\n",
                           glw_levels[i], vog_str_cstr(ge->name));
                    lv_zero++;
                    zero_ents++;
                }
            }
            if (lv_zero == 0) lv_ok++;
            else fails++;
            _ffreeglworld(w);
        } else {
            printf("  [FAIL] lifted _floadglworld(%s) returned NULL\n", glw_levels[i]);
            fails++;
        }
    }
    if (lv_ok == 10 && zero_ents == 0) {
        printf("  [PASS] lifted _floadglworld() loaded ALL 10/10 retail 3D .glw levels cleanly (%d/%d entities valid)!\n",
               total_ents, total_ents);
    }
    } else {
        __bbUndimArray(&_aglw_stack);
        _aglw_stack.scales[0] = 100;
        __bbDimArray(&_aglw_stack);
    }

    /* 11. Level 1 Windmill Door & Ecaterina Mana Bolt regression test:
     *     Verify Ecaterina's right-click mana bolt exits cleanly without self-hitting
     *     (no self-Cure!), opens Level 1's milldoor, AND still heals allies on hit! */
    __bbObjStore(&_vg_sound, __bbObjNew(&_tsoundparams_type));
    __bbObjStore(&_vg_interface, __bbObjNew(&_tinterface_type));
    __bbObjStore(&_vg_savegame, __bbObjNew(&_ttsavegame_type));
    __bbObjStore(&_vg_vcr, __bbObjNew(&_tvcr_type));
    __bbStrStore(&_vg_playername, __bbStrConst("Selftest"));
    _vg_iscrwidth = 800; _vg_iscrheight = 600;
    _vg_bhwmultitex = 1; _vg_bdither = 1; _vg_mirror = 0; _vg_detail = 1;
    (void)_finitializesoundsys(__bbStrConst("sfx\\test.wav"));
    _fgamesetfps(30);
    __bbObjStore(&_vg_game, __bbObjNew(&_tgame_type));
    __bbObjStore(&_vg_controls, __bbObjNew(&_tcontrols_type));
    _fstart_if(800.0f, 600.0f);
    _fsetupcamera();
    _floadermatrix(__bbStrConst("3ds"), -1.0f, 0.0f, 0.0f, 0.0f, 0.0f, -1.0f, 0.0f, 1.0f, 0.0f);
    (void)_floadresources();
    (void)_fsetupcollisions();
    __bbObjStore(&_vg_game->local_player, (BBObj *)_fgamecreateplayer(__bbStrConst("Selftest")));
    _fgamechangemap(__bbStrConst("gfx\\levels\\city\\city.glw"), 1);
    _vg_game->current_level = 1;
    {
        struct _tgentity *milldoor = _ffindgentity(_vg_game->world, __bbStrConst("milldoor"));
        struct _tgentity *dooropen = NULL;
        for (struct _tgentity *ge = _vg_game->world->entities; ge; ge = ge->next_entity) {
            if (ge->user_data && strcmp(vog_str_cstr(ge->user_data->target_name), "dooropen") == 0) {
                dooropen = ge;
                break;
            }
        }
        struct _tavatar *petru     = _vg_game->local_player->avatars[0];
        struct _tavatar *ecaterina = _vg_game->local_player->avatars[1];
        struct _tavatar *teodor    = _vg_game->local_player->avatars[2];
        if (!milldoor || !dooropen || !petru || !ecaterina || !teodor) {
            printf("  [FAIL] Level 1 windmill entities/avatars missing (milldoor=%p dooropen=%p p=%p e=%p t=%p)!\n",
                   (void *)milldoor, (void *)dooropen, (void *)petru, (void *)ecaterina, (void *)teodor);
            fails++;
        } else {
            /* Position Ecaterina right outside milldoor facing it; park Petru/Teodor behind her */
            (void)_fpositionavatar(petru,     385.0f, 13.5f, 571.0f);
            (void)_fpositionavatar(teodor,    391.0f, 13.5f, 571.0f);
            (void)_fpositionavatar(ecaterina, 388.0f, 13.5f, 575.5f);
            (void)_frotateavatar(ecaterina, 0.0f, 0.0f, 0.0f);
            /* Flush deferred untween positioning/rotation & let avatars settle onto the ground */
            for (int f = 0; f < 20; f++) {
                (void)_fupdateappnotween();
                (void)_fupdategame();
                _fupdateworld(_vg_fdeltatime);
            }
            ecaterina->health = 50.0f;
            /* 11a. Verify Stage 1 --arrow guides Ecaterina to MANA WELL first when mana < 20, then MILL DOOR! */
            {
                char lbl0[96] = "", lbl1[96] = "";
                float ox = 0, oy = 0, oz = 0;
                ecaterina->mana = 0.0f;
                bool ok0 = vog_arrow_get_objective(&ox, &oy, &oz, lbl0, sizeof(lbl0));
                ecaterina->mana = 25.0f;
                bool ok1 = vog_arrow_get_objective(&ox, &oy, &oz, lbl1, sizeof(lbl1));
                if (ok0 && strstr(lbl0, "FONTE DE MANA") && ok1 && strstr(lbl1, "PORTA DO MOINHO")) {
                    printf("  [PASS] Stage 1 --arrow magic sequence verified ('%s' -> '%s')!\n", lbl0, lbl1);
                } else {
                    printf("  [FAIL] Stage 1 --arrow magic sequence: (%d:'%s' -> %d:'%s')\n", ok0, lbl0, ok1, lbl1);
                    fails++;
                }
            }
            ecaterina->mana   = 100.0f;
            petru->health     = 50.0f;

            /* 11a-tp. Verify F7 teleport under --cheats moves Petru directly to clicked destination in 1 tick,
             * clears cur_action cleanly (no tombstone re-trigger!), and leaks 0 emitters/particles! */
            {
                int em_base = 0;
                struct _ttemitter *em = NULL;
                for (int32_t _e = __bbObjEachFirst(&em, &_ttemitter_type); _e; _e = __bbObjEachNext(&em)) em_base++;

                g_vog_cfg.cheats = true;
                g_vog_cfg.inf_hp = false;
                g_vog_cfg.inf_mp = false;
                g_vog_cfg.teleport = true;
                petru->health = 55.0f;
                ecaterina->mana = 30.0f;
                (void)_favataractionwalk(petru, 388.0f, 13.0f, 573.5f, 1, NULL);
                _fupdateworld(_vg_fdeltatime);
                float px = _fentityx(petru->entity, 1), pz = _fentityz(petru->entity, 1);
                bool action_cleared = (petru->cur_action == NULL);
                bool both_off_ok = (petru->invulnerable == 0 && fabsf(petru->health - 55.0f) < 1e-3f && fabsf(ecaterina->mana - 30.0f) < 1e-3f);

                /* Tick 45 more frames WITH teleport still ON to verify no infinite particle loop & auto_free cleanup! */
                int em_peak = em_base;
                for (int f = 0; f < 45; f++) {
                    (void)_fupdateappnotween();
                    (void)_fupdategame();
                    _fupdateworld(_vg_fdeltatime);
                    int cnt = 0;
                    for (int32_t _e = __bbObjEachFirst(&em, &_ttemitter_type); _e; _e = __bbObjEachNext(&em)) cnt++;
                    if (cnt > em_peak) em_peak = cnt;
                }
                int em_end = 0;
                for (int32_t _e = __bbObjEachFirst(&em, &_ttemitter_type); _e; _e = __bbObjEachNext(&em)) em_end++;
                __bbObjRelease((BBObj *)em);

                /* Verify F3 (Inf HP) and F4 (Inf MP) operate independently */
                g_vog_cfg.inf_hp = true;
                g_vog_cfg.inf_mp = false;
                vog_cheats_tick();
                bool hp_only_ok = (petru->invulnerable == 1 && fabsf(petru->health - 100.0f) < 1e-3f && fabsf(ecaterina->mana - 30.0f) < 1e-3f);

                g_vog_cfg.inf_hp = false;
                g_vog_cfg.inf_mp = true;
                petru->invulnerable = 0;
                petru->health = 65.0f;
                vog_cheats_tick();
                bool mp_only_ok = (petru->invulnerable == 0 && fabsf(petru->health - 65.0f) < 1e-3f && fabsf(ecaterina->mana - 100.0f) < 1e-3f);

                g_vog_cfg.inf_hp = false;
                g_vog_cfg.inf_mp = false;
                g_vog_cfg.teleport = false;
                g_vog_cfg.cheats = false;
                petru->invulnerable = 0; ecaterina->invulnerable = 0; teodor->invulnerable = 0;
                ecaterina->health = 50.0f; petru->health = 50.0f;
                if (fabsf(px - 388.0f) < 0.25f && fabsf(pz - 573.5f) < 0.25f &&
                    action_cleared && both_off_ok && hp_only_ok && mp_only_ok &&
                    (em_peak - em_base) <= 1 && em_end == em_base) {
                    printf("  [PASS] F3 HP / F4 MP independent toggles + F7 teleport verified (pos=(%.1f, %.1f), cur_action=NULL, emitters %d->peak %d->end %d)!\n",
                           px, pz, em_base, em_peak, em_end);
                } else {
                    printf("  [FAIL] F3/F4/F7 cheats: pos=(%.2f, %.2f) action_cleared=%d off=%d hp_only=%d mp_only=%d emitters=%d->peak %d->end %d\n",
                           px, pz, action_cleared, both_off_ok, hp_only_ok, mp_only_ok, em_base, em_peak, em_end);
                    fails++;
                }
                /* Move Petru back out of Ecaterina's line of fire */
                (void)_fpositionavatar(petru, 385.0f, 13.5f, 571.0f);
                petru->vel_x = petru->vel_y = petru->vel_z = 0.0f;
                for (int f = 0; f < 5; f++) {
                    (void)_fupdateappnotween();
                    (void)_fupdategame();
                    _fupdateworld(_vg_fdeltatime);
                }
            }

            /* 11a. Aim at Level 1 milldoor via real CameraPick and shoot it with Ecaterina's mana bolt */
            int32_t cam = _vg_game->world->camera;
            _fpositionentity(cam, 388.0f, 13.8f, 573.0f, 1);
            _frotateentity(cam, 0.0f, 0.0f, 0.0f, 1);
            int32_t picked = _fcamerapick(cam, 400.0f, 300.0f);
            float tx = (picked == milldoor->entity) ? _fpickedx() : 388.0f;
            float ty = (picked == milldoor->entity) ? _fpickedy() : 13.62f;
            float tz = (picked == milldoor->entity) ? _fpickedz() : 578.9f;
            (void)_favataractionshot(ecaterina, tx, ty, tz, 0, NULL, 0);
            for (int f = 0; f < 90; f++) {
                (void)_fupdateappnotween();
                (void)_fupdategame();
                _fupdateworld(_vg_fdeltatime);
            }
            bool door_opened = (milldoor->anim_playing != 0 || milldoor->anim_time > 0.0f ||
                                dooropen->user_data->killed != 0);
            bool no_self_cure = (fabsf(ecaterina->health - 50.0f) < 1e-3f);
            if (picked == milldoor->entity && door_opened && no_self_cure) {
                printf("  [PASS] CameraPick + Ecaterina mana bolt opened milldoor (anim_playing=%d, anim_time=%.2f, dooropen_killed=%d, self_hp=%.0f)!\n",
                       milldoor->anim_playing, milldoor->anim_time, dooropen->user_data->killed, ecaterina->health);
            } else {
                printf("  [FAIL] Ecaterina vs milldoor: picked=%d(want %d) anim_playing=%d anim_time=%.2f door_hp=%.1f dooropen_killed=%d self_hp=%.1f\n",
                       picked, milldoor->entity, milldoor->anim_playing, milldoor->anim_time,
                       milldoor->user_data->health, dooropen->user_data->killed, ecaterina->health);
                fails++;
            }

            /* 11b. Shoot ally Petru at his settled body position -> MUST heal Petru (+40 HP), NOT Ecaterina */
            (void)_fpositionavatar(ecaterina, 388.0f, 13.5f, 575.0f);
            (void)_fpositionavatar(petru,     388.0f, 13.5f, 572.0f);
            (void)_frotateavatar(ecaterina, 0.0f, 180.0f, 0.0f);
            for (int f = 0; f < 20; f++) {
                (void)_fupdateappnotween();
                (void)_fupdategame();
                _fupdateworld(_vg_fdeltatime);
            }
            ecaterina->health = 50.0f;
            ecaterina->mana   = 100.0f;
            petru->health     = 50.0f;
            (void)_favataractionshot(ecaterina,
                                     _fentityx(petru->entity, 1),
                                     _fentityy(petru->entity, 1),
                                     _fentityz(petru->entity, 1), 0, NULL, 0);
            for (int f = 0; f < 90; f++) {
                (void)_fupdateappnotween();
                (void)_fupdategame();
                _fupdateworld(_vg_fdeltatime);
            }
            if (fabsf(ecaterina->health - 50.0f) < 1e-3f && fabsf(petru->health - 90.0f) < 1e-3f) {
                printf("  [PASS] Ecaterina mana bolt healed ally Petru (petru_hp=%.0f, self_hp=%.0f)!\n",
                       petru->health, ecaterina->health);
            } else {
                printf("  [FAIL] Ecaterina heal ally: petru_hp=%.1f (expected 90.0), self_hp=%.1f (expected 50.0)\n",
                       petru->health, ecaterina->health);
                fails++;
            }

            /* 11c. Petru crossbow shot -> bolt spawns close to Petru's mesh (z=0.30, r=0.10); MUST NOT self-hit! */
            (void)_favatarpetrugetcrossbow(petru);
            (void)_frotateavatar(petru, 0.0f, 0.0f, 0.0f);
            for (int f = 0; f < 5; f++) {
                (void)_fupdateappnotween();
                (void)_fupdategame();
                _fupdateworld(_vg_fdeltatime);
            }
            petru->health = 80.0f;
            (void)_favataractionshot(petru, 388.0f, _fentityy(petru->entity, 1), 578.0f, 0, NULL, 0);
            for (int f = 0; f < 45; f++) {
                (void)_fupdateappnotween();
                (void)_fupdategame();
                _fupdateworld(_vg_fdeltatime);
            }
            if (fabsf(petru->health - 80.0f) < 1e-3f) {
                printf("  [PASS] Petru crossbow bolt exited cleanly without self-hit (petru_hp=%.0f)!\n", petru->health);
            } else {
                printf("  [FAIL] Petru crossbow self-hit: petru_hp=%.1f (expected 80.0)\n", petru->health);
                fails++;
            }

            /* 11d. Ghost default [-1..+1] OBB collision (col_type=9, no EntityBox call -> must be hittable!) */
            {
                struct _tavatar *ghost = _fcreateavatar(_vg_game->avatar_list, 12, NULL);
                if (!ghost) {
                    printf("  [FAIL] Failed to spawn Ghost avatar for Test 11d\n");
                    fails++;
                } else {
                    (void)_fpositionavatar(ecaterina, 388.0f, 13.5f, 575.5f);
                    (void)_fpositionavatar(ghost,     388.0f, 13.5f, 571.5f);
                    (void)_frotateavatar(ecaterina, 0.0f, 180.0f, 0.0f);
                    for (int f = 0; f < 20; f++) {
                        (void)_fupdateappnotween();
                        (void)_fupdategame();
                        _fupdateworld(_vg_fdeltatime);
                    }
                    ghost->health = 100.0f;
                    ecaterina->mana = 100.0f;
                    (void)_favataractionshot(ecaterina,
                                             _fentityx(ghost->entity, 1),
                                             _fentityy(ghost->entity, 1),
                                             _fentityz(ghost->entity, 1), 0, NULL, 0);
                    for (int f = 0; f < 90; f++) {
                        (void)_fupdateappnotween();
                        (void)_fupdategame();
                        _fupdateworld(_vg_fdeltatime);
                    }
                    if (ghost->health < 100.0f) {
                        printf("  [PASS] Ghost (default [-1..+1] OBB) hit & damaged by Ecaterina mana bolt (hp=%.1f)!\n",
                               ghost->health);
                    } else {
                        printf("  [FAIL] Ghost invincible! hp=%.1f (expected < 100.0)\n", ghost->health);
                        fails++;
                    }
                }
            }

            /* 11e. Rotated OBB Method 3 collision (Teodor's shieldcol) */
            {
                int32_t box_p = _fcreatepivot(0);
                int32_t proj_p = _fcreatepivot(0);
                _fcollisions(14, 15, 3, 1);
                _fentitytype(box_p, 15, 0);
                _fentitybox(box_p, -0.2f, -1.0f, -1.0f, 0.4f, 2.0f, 2.0f); /* thin in X, wide in Z */
                _fpositionentity(box_p, 0.0f, 200.0f, 0.0f, 1);
                _frotateentity(box_p, 0.0f, 0.0f, 0.0f, 1);
                _fresetentity(box_p);

                _fentitytype(proj_p, 14, 0);
                _fentityradius(proj_p, 0.1f);
                /* Yaw=0: box covers Z in [-1..+1], so sweep at z=0.8 along X MUST hit */
                _fpositionentity(proj_p, -2.0f, 200.0f, 0.8f, 1);
                _fresetentity(proj_p);
                _fpositionentity(proj_p,  2.0f, 200.0f, 0.8f, 1);
                _fupdateworld(0.0f);
                int32_t hit0 = _fcountcollisions(proj_p);

                /* Yaw=90: box rotated so wide axis is X in [-1..+1], thin axis is Z in [-0.2..+0.2]! */
                _frotateentity(box_p, 0.0f, 90.0f, 0.0f, 1);
                _fresetentity(box_p);
                _fpositionentity(proj_p, -2.0f, 200.0f, 0.8f, 1);
                _fresetentity(proj_p);
                _fpositionentity(proj_p,  2.0f, 200.0f, 0.8f, 1);
                _fupdateworld(0.0f);
                int32_t miss90 = _fcountcollisions(proj_p);

                _fpositionentity(proj_p, 0.8f, 200.0f, -2.0f, 1);
                _fresetentity(proj_p);
                _fpositionentity(proj_p, 0.8f, 200.0f,  2.0f, 1);
                _fupdateworld(0.0f);
                int32_t hit90 = _fcountcollisions(proj_p);

                _ffreeentity(proj_p);
                _ffreeentity(box_p);
                if (hit0 > 0 && miss90 == 0 && hit90 > 0) {
                    printf("  [PASS] Rotated OBB Method 3 collision verified (yaw0_hit=%d, yaw90_miss=%d, yaw90_hit=%d)!\n",
                           hit0, miss90, hit90);
                } else {
                    printf("  [FAIL] Rotated OBB Method 3: hit0=%d miss90=%d hit90=%d (want >0, 0, >0)\n",
                           hit0, miss90, hit90);
                    fails++;
                }
            }

            /* 11f. Petru flecha.3ds LoaderMatrix orientation:
             *      LoaderMatrix("3ds", -1,0,0, 0,0,-1, 0,1,0) + RotateMesh(0,90,0) places
             *      firebolt head at +0.1522 and trailing flame tail at -0.1892 (exact 0x10033670 match!). */
            {
                int32_t sf = _fgetsurface(_vg_res->firebolt_mesh, 1);
                int32_t vc = sf ? _fcountvertices(sf) : 0;
                float min_z = 1e9f, max_z = -1e9f;
                for (int32_t vi = 0; vi < vc; vi++) {
                    float vz = _fvertexz(sf, vi);
                    if (vz < min_z) min_z = vz;
                    if (vz > max_z) max_z = vz;
                }
                if (vc == 22 && fabsf(min_z - (-0.1892f)) < 0.002f && fabsf(max_z - 0.1522f) < 0.002f) {
                    printf("  [PASS] Petru flecha.3ds LoaderMatrix verified (z=[%.4f..%.4f], head +Z, tail -Z)!\n",
                           min_z, max_z);
                } else {
                    printf("  [FAIL] Petru flecha.3ds wrong orientation: vc=%d z=[%.4f..%.4f]\n", vc, min_z, max_z);
                    fails++;
                }
            }

            /* 11g. Transform math (local Pitch/Yaw/Roll, TurnEntity, Roll round-trip), Animate transition, RNG, 2D mask/scale */
            {
                int32_t par = _fcreatepivot(0);
                int32_t ch = _fcreatepivot(par);
                _frotateentity(par, 0.0f, 90.0f, 0.0f, 0);
                _frotateentity(ch, 55.0f, -35.0f, 65.0f, 0);
                _fturnentity(ch, 0.0f, 0.0f, 0.0f, 0); /* force use_quat = true */
                float lp = _fentitypitch(ch, 0), ly = _fentityyaw(ch, 0), lr = _fentityroll(ch, 0);
                bool euler_ok = (fabsf(lp - 55.0f) < 0.05f && fabsf(ly - (-35.0f)) < 0.05f && fabsf(lr - 65.0f) < 0.05f);

                int32_t e_glob = _fcreatepivot(0), e_loc = _fcreatepivot(0);
                _frotateentity(e_glob, 90.0f, 0.0f, 0.0f, 0);
                _frotateentity(e_loc,  90.0f, 0.0f, 0.0f, 0);
                _fturnentity(e_glob, 0.0f, 90.0f, 0.0f, 1); /* world Y turn: +Z stays (0,-1,0) */
                _fturnentity(e_loc,  0.0f, 90.0f, 0.0f, 0); /* local Y turn: +Z goes to (-1,0,0) */
                _ftformvector(0.0f, 0.0f, 1.0f, e_glob, 0);
                bool turn_glob_ok = (fabsf(_ftformedx()) < 0.01f && fabsf(_ftformedy() - (-1.0f)) < 0.01f && fabsf(_ftformedz()) < 0.01f);
                _ftformvector(0.0f, 0.0f, 1.0f, e_loc, 0);
                bool turn_loc_ok = (fabsf(_ftformedx() - (-1.0f)) < 0.01f && fabsf(_ftformedy()) < 0.01f && fabsf(_ftformedz()) < 0.01f);
                _ffreeentity(e_glob);
                _ffreeentity(e_loc);
                _ffreeentity(par);

                /* Animate transition blending */
                _fanimate(ecaterina->entity, 1, 20.0f, 2, 0.2f);
                float t0 = _fanimtime(ecaterina->entity);
                int32_t a0 = _fanimating(ecaterina->entity);
                _fupdateworld(0.05f);
                float t1 = _fanimtime(ecaterina->entity);
                int32_t a1 = _fanimating(ecaterina->entity);
                _fupdateworld(0.20f);
                float t2 = _fanimtime(ecaterina->entity);
                bool anim_ok = (a0 == 1 && fabsf(t0) < 1e-4f && a1 == 1 && fabsf(t1) < 1e-4f && t2 > 0.1f);

                /* Retail Blitz3D SeedRnd(1234) sequence */
                _fseedrnd(1234);
                int32_t r1 = _frand(1, 100), r2 = _frand(1, 100), r3 = _frand(1, 100), r4 = _frand(1, 100);
                bool rng_ok = (r1 == 92 && r2 == 63 && r3 == 76 && r4 == 82);

                /* ImagesCollide default black mask + ScaleImage handle scaling */
                int32_t im1 = _fcreateimage(10, 10, 1);
                int32_t im2 = _fcreateimage(10, 10, 1);
                int32_t col_black_mask = _fimagescollide(im1, 0, 0, 0, im2, 0, 0, 0);
                _fmaskimage(im1, 255, 0, 255);
                _fmaskimage(im2, 255, 0, 255);
                int32_t col_solid = _fimagescollide(im1, 0, 0, 0, im2, 0, 0, 0);
                _fmidhandle(im1);             /* 10x10 -> handle (5,5) */
                _fscaleimage(im1, 2.0f, 2.0f); /* 20x20, handle scaled to (10,10) */
                int32_t col_scaled_hit = _fimagescollide(im1, 10, 10, 0, im2, -9, 0, 0);
                int32_t col_scaled_miss = _fimagescollide(im1, 10, 10, 0, im2, -10, 0, 0);
                _ffreeimage(im1);
                _ffreeimage(im2);
                bool img2d_ok = (col_black_mask == 0 && col_solid == 1 && col_scaled_hit == 1 && col_scaled_miss == 0);

                if (euler_ok && turn_glob_ok && turn_loc_ok && anim_ok && rng_ok && img2d_ok) {
                    printf("  [PASS] Blitz3D semantics verified (local PYR/Roll=(%.1f,%.1f,%.1f), TurnEntity L/G, Animate trans, SeedRnd(1234)=[%d,%d,%d,%d], ImagesCollide/ScaleImage)!\n",
                           lp, ly, lr, r1, r2, r3, r4);
                } else {
                    printf("  [FAIL] Blitz3D semantics: euler=%d(%.2f,%.2f,%.2f) turnG=%d turnL=%d anim=%d(%.2f,%.2f,%.2f) rng=%d(%d,%d,%d,%d) img2d=%d(%d,%d,%d,%d)\n",
                           euler_ok, lp, ly, lr, turn_glob_ok, turn_loc_ok, anim_ok, t0, t1, t2,
                           rng_ok, r1, r2, r3, r4, img2d_ok, col_black_mask, col_solid, col_scaled_hit, col_scaled_miss);
                    fails++;
                }
            }

            /* 11h. Level 1 completion test: windmill upper-floor Shield & Crossbow items (..\..\avatars\*.b3d)
             *      must load, be pickupable by Teodor & Petru, and unlock Stage 2 at the travel house! */
            {
                struct _tgentity *sh_ent = _ffindgentity(_vg_game->world, __bbStrConst("unnamed001"));
                struct _tgentity *cb_ent = _ffindgentity(_vg_game->world, __bbStrConst("unnamed002"));
                struct _tgentity *ex_ent = _ffindgentity(_vg_game->world, __bbStrConst("bbox009"));
                bool loaded = (sh_ent && sh_ent->entity > 0 && cb_ent && cb_ent->entity > 0 && ex_ent && ex_ent->entity > 0);
                float sh_y = loaded ? _fentityy(sh_ent->entity, 1) : 0.0f;
                float cb_y = loaded ? _fentityy(cb_ent->entity, 1) : 0.0f;
                /* Reset weapons from Test 11c so we verify genuine in-world pickup */
                petru->has_crossbow = 0;
                teodor->has_shield = 0;
                if (loaded) {
                    /* Verify --arrow objective tracker progresses: Shield/Crossbow -> Travel House */
                    char arr_lbl_item[96] = "", arr_lbl_exit[96] = "";
                    float ax = 0, ay = 0, az = 0;
                    bool arr1 = vog_arrow_get_objective(&ax, &ay, &az, arr_lbl_item, sizeof(arr_lbl_item));
                    (void)_fpositionavatar(teodor, _fentityx(sh_ent->entity, 1), sh_y, _fentityz(sh_ent->entity, 1));
                    (void)_fpositionavatar(petru,  _fentityx(cb_ent->entity, 1), cb_y, _fentityz(cb_ent->entity, 1));
                    for (int f = 0; f < 5; f++) {
                        (void)_fupdateappnotween();
                        (void)_fupdategame();
                        _fupdateworld(_vg_fdeltatime);
                    }
                    bool got_both = (teodor->has_shield != 0 && petru->has_crossbow != 0);
                    bool arr2 = vog_arrow_get_objective(&ax, &ay, &az, arr_lbl_exit, sizeof(arr_lbl_exit));
                    float ex = _fentityx(ex_ent->entity, 1), ey = _fentityy(ex_ent->entity, 1), ez = _fentityz(ex_ent->entity, 1);
                    (void)_fpositionavatar(petru,     ex, ey, ez);
                    (void)_fpositionavatar(ecaterina, ex, ey, ez);
                    (void)_fpositionavatar(teodor,    ex, ey, ez);
                    for (int f = 0; f < 5; f++) {
                        (void)_fupdateappnotween();
                        (void)_fupdategame();
                        _fupdateworld(_vg_fdeltatime);
                    }
                    bool arr_ok = (arr1 && (strstr(arr_lbl_item, "ESCUDO") || strstr(arr_lbl_item, "BESTA")) &&
                                   arr2 && strstr(arr_lbl_exit, "CASA DE VIAGEM") != NULL);
                    if (sh_y > 28.0f && cb_y > 28.0f && got_both && _vg_game->queued_level == 2 && arr_ok) {
                        printf("  [PASS] Level 1 completable + --arrow verified ('%s' -> '%s', queued Level %d)!\n",
                               arr_lbl_item, arr_lbl_exit, _vg_game->queued_level);
                    } else {
                        printf("  [FAIL] Level 1 completion/arrow: sh_y=%.2f cb_y=%.2f shield=%d xbow=%d queued=%d arr=(%d:'%s' -> %d:'%s')\n",
                               sh_y, cb_y, teodor->has_shield, petru->has_crossbow, _vg_game->queued_level,
                               arr1, arr_lbl_item, arr2, arr_lbl_exit);
                        fails++;
                    }
                } else {
                    printf("  [FAIL] Level 1 windmill items missing (sh=%p/%d cb=%p/%d ex=%p/%d)!\n",
                           (void *)sh_ent, sh_ent ? sh_ent->entity : -1,
                           (void *)cb_ent, cb_ent ? cb_ent->entity : -1,
                           (void *)ex_ent, ex_ent ? ex_ent->entity : -1);
                    fails++;
                }
            }
        }
    }
    _ffreegame();

    /* 12. Stage 2 Maze corridor pathfinding test (--arrow): verify path follows corridors around hedges! */
    __bbObjStore(&_vg_game, __bbObjNew(&_tgame_type));
    __bbObjStore(&_vg_controls, __bbObjNew(&_tcontrols_type));
    _fsetupcamera();
    (void)_floadresources();
    (void)_fsetupcollisions();
    __bbObjStore(&_vg_game->local_player, (BBObj *)_fgamecreateplayer(__bbStrConst("Selftest")));
    _fgamechangemap(__bbStrConst("gfx\\levels\\forest\\forest.glw"), 2);
    _vg_game->current_level = 2;
    for (int f = 0; f < 5; f++) {
        (void)_fupdateappnotween();
        (void)_fupdategame();
        _fupdateworld(_vg_fdeltatime);
    }
    {
        float wx = 0, wy = 0, wz = 0, pdist = 0;
        float ox = 0, oy = 0, oz = 0;
        char lbl[96] = "";
        struct _tavatar *p = _vg_game->local_player->avatars[0];
        float sx = _fentityx(p->entity, 1), sz = _fentityz(p->entity, 1);
        bool ok_obj = vog_arrow_get_objective(&ox, &oy, &oz, lbl, sizeof(lbl));
        bool ok_way = vog_arrow_get_waypoint(&wx, &wy, &wz, &pdist, lbl, sizeof(lbl));
        float straight = hypotf(ox - sx, oz - sz);
        /* Real corridor path around the maze MUST be longer than straight-line through walls & point down hallway! */
        if (ok_obj && ok_way && pdist > straight + 10.0f && hypotf(wx - ox, wz - oz) > 5.0f) {
            printf("  [PASS] Stage 2 maze corridor pathfinder verified (straight=%.0fm, corridor_path=%.0fm, first_turn=(%.1f,%.1f))!\n",
                   straight, pdist, wx, wz);
        } else {
            printf("  [FAIL] Stage 2 maze pathfinder: ok=(%d,%d) straight=%.1f path=%.1f way=(%.1f,%.1f) exit=(%.1f,%.1f)\n",
                   ok_obj, ok_way, straight, pdist, wx, wz, ox, oz);
            fails++;
        }
    }
    _ffreegame();

    /* 13. Stage 4 Mine 3D multi-floor waypoint pathfinding test (Spawn -> Cart #1, Hub -> Cart #2, Lower -> Return) */
    __bbObjStore(&_vg_game, __bbObjNew(&_tgame_type));
    __bbObjStore(&_vg_controls, __bbObjNew(&_tcontrols_type));
    _fsetupcamera();
    (void)_floadresources();
    (void)_fsetupcollisions();
    __bbObjStore(&_vg_game->local_player, (BBObj *)_fgamecreateplayer(__bbStrConst("Selftest")));
    _fgamechangemap(__bbStrConst("gfx\\levels\\mine\\mine.glw"), 4);
    _vg_game->current_level = 4;
    for (int f = 0; f < 5; f++) {
        (void)_fupdateappnotween();
        (void)_fupdategame();
        _fupdateworld(_vg_fdeltatime);
    }
    {
        struct _tavatar *p = _vg_game->local_player->avatars[0];
        struct _tavatar *e = _vg_game->local_player->avatars[1];
        e->mana = 100.0f;
        float wx1 = 0, wy1 = 0, wz1 = 0, pd1 = 0;
        float wx2 = 0, wy2 = 0, wz2 = 0, pd2 = 0;
        float wx3 = 0, wy3 = 0, wz3 = 0, pd3 = 0;
        char lbl1[96] = "", lbl2[96] = "", lbl3[96] = "";
        /* From spawn (4.9, 6.7, -120.1) -> MUST point to Minecart #1 (~15.0, 6.4, -116.8), NOT straight at gear_door! */
        bool ok1 = vog_arrow_get_waypoint(&wx1, &wy1, &wz1, &pd1, lbl1, sizeof(lbl1));
        /* From Central Hub (2.0, -1.1, 6.0) -> MUST point North to Minecart #2 (~5.5, -1.1, 23.0) */
        _fpositionentity(p->entity, 2.0f, -0.5f, 6.0f, 1);
        bool ok2 = vog_arrow_get_waypoint(&wx2, &wy2, &wz2, &pd2, lbl2, sizeof(lbl2));
        /* From Gear Room (65.0, -132.0, 281.5) holding Spare Gear -> MUST route back West toward Falling Rocks (~44,-132,286) */
        (void)_ffunc_item_pick(p, 3);
        _fpositionentity(p->entity, 65.0f, -132.0f, 281.5f, 1);
        bool ok3 = vog_arrow_get_waypoint(&wx3, &wy3, &wz3, &pd3, lbl3, sizeof(lbl3));
        bool s1_ok = ok1 && fabsf(wx1 - 15.0f) < 1.0f && fabsf(wz1 - (-116.8f)) < 1.0f && pd1 > 600.0f;
        bool s2_ok = ok2 && fabsf(wx2 - 5.5f) < 1.0f && fabsf(wz2 - 23.0f) < 1.0f;
        bool s3_ok = ok3 && fabsf(wy3 - (-132.1f)) < 2.0f && wx3 < 62.0f && pd3 > 500.0f;
        if (s1_ok && s2_ok && s3_ok) {
            printf("  [PASS] Stage 4 3D mine pathfinder verified (spawn->cart1 (%.1f,%.1f,%.1f) %.0fm, hub->cart2 (%.1f,%.1f), gear->return (%.1f,%.1f,%.1f) %.0fm)!\n",
                   wx1, wy1, wz1, pd1, wx2, wz2, wx3, wy3, wz3, pd3);
        } else {
            printf("  [FAIL] Stage 4 mine pathfinder: s1=%d(%.1f,%.1f,%.1f %.0fm '%s') s2=%d(%.1f,%.1f,%.1f '%s') s3=%d(%.1f,%.1f,%.1f %.0fm '%s')\n",
                   s1_ok, wx1, wy1, wz1, pd1, lbl1, s2_ok, wx2, wy2, wz2, lbl2, s3_ok, wx3, wy3, wz3, pd3, lbl3);
            fails++;
        }
    }
    /* 14. Save / Load State roundtrip test (same-level instant restore + cross-level reload from disk!) */
    {
        /* Save current Stage 4 mid-mine state into temp slot 99 (Petru at 65,-132,281.5 holding Spare Gear) */
        struct _tavatar *p = _vg_game->local_player->avatars[0];
        struct _tavatar *e = _vg_game->local_player->avatars[1];
        struct _tgentity *gdoor = _ffindgentity(_vg_game->world, __bbStrConst("gear_door"));
        p->health = 77.0f;
        e->mana   = 42.0f;
        if (gdoor && gdoor->user_data) gdoor->user_data->health = 5.0f;
        bool saved_ok = vog_savestate_save(99);

        /* Mutate Stage 4 state heavily: move Petru away, drain HP/mana, kill gear_door */
        _fpositionentity(p->entity, 5.0f, 6.7f, -120.0f, 1);
        p->health = 12.0f;
        e->mana   = 0.0f;
        if (gdoor && gdoor->user_data) { gdoor->user_data->health = 0.0f; gdoor->user_data->killed = 1; }

        /* Same-level Load State -> must instantaneously restore exact pos, HP, mana, gear_door, Spare Gear! */
        bool loaded_same = vog_savestate_load(99);
        float px = _fentityx(p->entity, 1), py = _fentityy(p->entity, 1), pz = _fentityz(p->entity, 1);
        bool same_ok = saved_ok && loaded_same && _vg_game->current_level == 4 &&
                       fabsf(px - 65.0f) < 0.25f && fabsf(py - (-132.0f)) < 0.25f && fabsf(pz - 281.5f) < 0.25f &&
                       fabsf(p->health - 77.0f) < 1e-3f && fabsf(e->mana - 42.0f) < 1e-3f &&
                       (!gdoor || (gdoor->user_data->killed == 0 && fabsf(gdoor->user_data->health - 5.0f) < 1e-3f));

        /* Cross-level Load State: switch to Stage 1, then load Stage 4 slot 99 from disk! */
        _fgamechangemap(__bbStrConst("gfx\\levels\\city\\city.glw"), 1);
        _vg_game->current_level = 1;
        bool loaded_cross = vog_savestate_load(99);
        p = _vg_game->local_player->avatars[0];
        e = _vg_game->local_player->avatars[1];
        px = _fentityx(p->entity, 1); py = _fentityy(p->entity, 1); pz = _fentityz(p->entity, 1);
        bool cross_ok = loaded_cross && _vg_game->current_level == 4 &&
                        fabsf(px - 65.0f) < 0.25f && fabsf(py - (-132.0f)) < 0.25f && fabsf(pz - 281.5f) < 0.25f &&
                        fabsf(p->health - 77.0f) < 1e-3f && fabsf(e->mana - 42.0f) < 1e-3f &&
                        p->items[1] == 3;

        /* Clean up temporary selftest state file */
        {
            char rm_path[1100];
            snprintf(rm_path, sizeof(rm_path), "%s/savegame/state_slot99.vss", g_vog_cfg.game_dir);
            remove(rm_path);
        }
        if (same_ok && cross_ok) {
            printf("  [PASS] Save/Load State verified (same-level & cross-level Stage 1->4 restored pos=(%.1f,%.1f,%.1f) hp=%.0f mp=%.0f item=%d)!\n",
                   px, py, pz, p->health, e->mana, p->items[1]);
        } else {
            printf("  [FAIL] Save/Load State: saved=%d same=%d cross=%d lvl=%d pos=(%.1f,%.1f,%.1f) hp=%.1f mp=%.1f\n",
                   saved_ok, same_ok, cross_ok, _vg_game->current_level, px, py, pz, p->health, e->mana);
            fails++;
        }
    }
    /* 15. Stage 6 Cemetery: sprite proxy alpha preservation after Load State + Earth Crystal arrow guidance */
    {
        _fgamechangemap(__bbStrConst("gfx\\levels\\cemetery\\cemetery.glw"), 6);
        _vg_game->current_level = 6;
        struct _tglworld *w6 = _vg_game->world;
        struct _tgentity *tree = _ffindgentity(w6, __bbStrConst("deadtree_sprite"));
        struct _tgentity *cross = _ffindgentity(w6, __bbStrConst("cross_sprite"));
        float tree_a_before  = (tree  && tree->entity  > 0) ? g_entities[tree->entity].alpha  : -1.0f;
        float cross_a_before = (cross && cross->entity > 0) ? g_entities[cross->entity].alpha : -1.0f;

        bool s6_saved  = vog_savestate_save(98);
        bool s6_loaded = vog_savestate_load(98);
        float tree_a_after  = (tree  && tree->entity  > 0) ? g_entities[tree->entity].alpha  : -1.0f;
        float cross_a_after = (cross && cross->entity > 0) ? g_entities[cross->entity].alpha : -1.0f;
        int32_t tree_child  = (tree && tree->entity > 0) ? _fgetchild(tree->entity, 1) : 0;
        float child_a_after = (tree_child > 0) ? g_entities[tree_child].alpha : -1.0f;

        {
            char rm_path[1100];
            snprintf(rm_path, sizeof(rm_path), "%s/savegame/state_slot98.vss", g_vog_cfg.game_dir);
            remove(rm_path);
        }

        /* Verify Stage 6 arrow guidance across all Earth Crystal phases */
        struct _tavatar *p = _vg_game->local_player->avatars[0];
        struct _tavatar *e = _vg_game->local_player->avatars[1];
        struct _tgentity *wf = _ffindgentity(w6, __bbStrConst("waterstone"));
        struct _tgentity *ff = _ffindgentity(w6, __bbStrConst("firestone"));
        struct _tgentity *td = _ffindgentity(w6, __bbStrConst("templedoor"));
        float wx, wy, wz, pd;
        char lbl1[128] = "", lbl2[128] = "", lbl3[128] = "", lbl4[128] = "", lbl5[128] = "";

        /* Phase A: Standing West of Altar with Water placed & Fire unpicked & 0 mana -> prefer Fire before Mana Well! */
        if (wf && wf->user_data && wf->user_data->func_keyfit) wf->user_data->func_keyfit->locked = 0;
        e->mana = 0.0f;
        _fpositionentity(p->entity, 135.0f, 14.0f, 165.0f, 1);
        (void)vog_arrow_get_waypoint(&wx, &wy, &wz, &pd, lbl1, sizeof(lbl1));

        /* Phase B: Water + Fire placed (2/3), Ecaterina 0 mana -> MANA WELL -> EARTH CRYSTAL (2/3) */
        if (ff && ff->user_data && ff->user_data->func_keyfit) ff->user_data->func_keyfit->locked = 0;
        (void)vog_arrow_get_waypoint(&wx, &wy, &wz, &pd, lbl2, sizeof(lbl2));

        /* Phase C: Ecaterina 40 mana, templedoor closed -> MAUSOLEUM DOOR -> EARTH CRYSTAL (2/3) */
        e->mana = 40.0f;
        (void)vog_arrow_get_waypoint(&wx, &wy, &wz, &pd, lbl3, sizeof(lbl3));

        /* Phase D: templedoor open, hero outside -> ENTER MAUSOLEUM -> EARTH CRYSTAL (2/3) */
        if (td) td->anim_time = 5.0f;
        (void)vog_arrow_get_waypoint(&wx, &wy, &wz, &pd, lbl4, sizeof(lbl4));

        /* Phase E: Hero inside Mausoleum -> GET EARTH (GREEN) CRYSTAL (2/3) */
        _fpositionentity(p->entity, 37.2f, 10.5f, 145.0f, 1);
        (void)vog_arrow_get_waypoint(&wx, &wy, &wz, &pd, lbl5, sizeof(lbl5));

        bool alpha_ok = s6_saved && s6_loaded &&
                        tree_a_before == 0.0f && tree_a_after == 0.0f &&
                        cross_a_before == 0.0f && cross_a_after == 0.0f &&
                        child_a_after > 0.5f;
        bool arrow6_ok = strstr(lbl1, "FOGO") != NULL &&
                         strstr(lbl2, "FONTE DE MANA") != NULL && strstr(lbl2, "TERRA") != NULL &&
                         strstr(lbl3, "MAUSOL") != NULL && strstr(lbl3, "TERRA") != NULL &&
                         strstr(lbl4, "ENTRAR NO MAUSOL") != NULL &&
                         strstr(lbl5, "PEGAR CRISTAL DA TERRA") != NULL;
        if (alpha_ok && arrow6_ok) {
            printf("  [PASS] Stage 6 Load-State sprite proxy alpha (tree=%.1f->%.1f child=%.1f) & Earth Crystal arrow sequence verified!\n",
                   tree_a_before, tree_a_after, child_a_after);
        } else {
            printf("  [FAIL] Stage 6 check: alpha_ok=%d (tree %.2f->%.2f cross %.2f->%.2f child %.2f) arrow6_ok=%d ('%s' | '%s' | '%s' | '%s' | '%s')\n",
                   alpha_ok, tree_a_before, tree_a_after, cross_a_before, cross_a_after, child_a_after,
                   arrow6_ok, lbl1, lbl2, lbl3, lbl4, lbl5);
            fails++;
        }
    }
    /* 16. Stage 8 (bridges.glw): exact cooperative bridge-puzzle solver playthrough + safety guard! */
    {
        _fgamechangemap(__bbStrConst("gfx\\levels\\bridges\\bridges.glw"), 8);
        _vg_game->current_level = 8;
        struct _tglworld *w8 = _vg_game->world;
        struct _tavatar *h[3] = {
            _vg_game->local_player->avatars[0],
            _vg_game->local_player->avatars[1],
            _vg_game->local_player->avatars[2],
        };

        /* Check 1: Dark Portal active -> points to Mana Well / Destroy Dark Portal */
        float wx, wy, wz, pd;
        char lbl_portal[128] = "";
        h[1]->mana = 40.0f;
        (void)vog_arrow_get_waypoint(&wx, &wy, &wz, &pd, lbl_portal, sizeof(lbl_portal));
        bool portal_ok = (strstr(lbl_portal, "PORTAL") != NULL);

        /* Destroy Dark Portal and finish dropping Bridge 1 */
        struct _tgentity *portal = _ffindgentity(w8, __bbStrConst("pivot001"));
        struct _tgentity *b1 = _ffindgentity(w8, __bbStrConst("bridge1"));
        if (portal && portal->user_data && portal->user_data->func_portal) portal->user_data->func_portal->destroyed = 1;
        if (b1) { b1->anim_playing = 0; b1->anim_time = 45.0f; }

        /* Check 2: Follow ONLY the arrow's live recommendations from START to ALL 3 at EXIT! */
        const char *lev_names[6] = { "lever", "lever001", "lever002", "lever004", "lever005", "lever006" };
        int steps = 0, pulls = 0;
        bool reached_exit = false;
        bool hazard_guard_ok = false;

        /* Sub-check: test mid-bridge safety guard while Teodor is halfway on bridge2003 (T3<->T4) */
        {
            struct _tgentity *bs1 = _ffindgentity(w8, __bbStrConst("bridge2"));
            struct _tgentity *bs2 = _ffindgentity(w8, __bbStrConst("bridge2001"));
            struct _tgentity *bs3 = _ffindgentity(w8, __bbStrConst("bridge2003"));
            if (bs1) bs1->anim_forward = 1;
            if (bs2) bs2->anim_forward = 1;
            if (bs3) bs3->anim_forward = 1;
            _fpositionentity(h[0]->entity,   0.0f, 2.2f, 77.5f, 1); /* Petru on T3 */
            _fpositionentity(h[1]->entity, -36.2f, 2.2f, 77.5f, 1); /* Ecaterina on T4 */
            _fpositionentity(h[2]->entity, -24.0f, 2.2f, 77.5f, 1); /* Teodor MID-BRIDGE on bridge2003! */
            __bbObjStore(&_vg_curavatar, (BBObj *)h[0]);
            _vg_numselavatars = 1;
            char lbl_haz[128] = "";
            (void)vog_arrow_get_waypoint(&wx, &wy, &wz, &pd, lbl_haz, sizeof(lbl_haz));
            hazard_guard_ok = (strstr(lbl_haz, "DA PONTE") != NULL);
            /* Reset back to clean START state for full playthrough */
            if (bs1) bs1->anim_forward = 0;
            if (bs2) bs2->anim_forward = 0;
            if (bs3) bs3->anim_forward = 0;
            _fpositionentity(h[0]->entity, 22.9f, 3.1f, -32.5f, 1);
            _fpositionentity(h[1]->entity, 23.0f, 3.1f, -37.4f, 1);
            _fpositionentity(h[2]->entity, 24.3f, 3.1f, -35.0f, 1);
        }

        for (int iter = 0; iter < 50; iter++) {
            char lbl[128] = "";
            if (!vog_arrow_get_waypoint(&wx, &wy, &wz, &pd, lbl, sizeof(lbl))) break;
            if (strstr(lbl, "SALA DO TRONO") != NULL) {
                /* Move all 3 into the exit trigger at (wx, wy, wz) and tick changelevel! */
                for (int k = 0; k < 3; k++) _fpositionentity(h[k]->entity, wx, wy, wz, 1);
                struct _tgentity *ex = _ffindgentity(w8, __bbStrConst("bbox001"));
                if (ex) _ffunc_changelevel_loop(ex);
                reached_exit = (_vg_game->queued_level == 9);
                break;
            }
            if (strstr(lbl, "PUXAR ALAVANCA") != NULL) {
                /* Select hero if requested */
                if (strstr(lbl, "Petru"))          { __bbObjStore(&_vg_curavatar, (BBObj *)h[0]); _vg_numselavatars = 1; }
                else if (strstr(lbl, "Ecaterina")) { __bbObjStore(&_vg_curavatar, (BBObj *)h[1]); _vg_numselavatars = 1; }
                else if (strstr(lbl, "Teodor"))    { __bbObjStore(&_vg_curavatar, (BBObj *)h[2]); _vg_numselavatars = 1; }
                /* Parse lever number 1..6 and activate that actual lever entity in the world */
                const char *pnum = strstr(lbl, "ALAVANCA ");
                int lnum = pnum ? atoi(pnum + 9) : 0;
                if (lnum < 1 || lnum > 6) break;
                struct _tgentity *lev = _ffindgentity(w8, __bbStrConst(lev_names[lnum - 1]));
                if (!lev) break;
                lev->anim_playing = 0; /* instant lever reset for headless simulation */
                _ffunc_button_activate(lev);
                /* Complete bridge animation instantaneously so bridges finish moving */
                for (struct _tgentity *ge = w8->entities; ge; ge = ge->next_entity) {
                    if (ge->user_data && ge->user_data->class_id == 6 && ge->anim_playing != 0) {
                        ge->anim_time = ge->anim_forward ? ge->anim_length : 0.0f;
                        ge->anim_playing = 0;
                    }
                }
                pulls++;
                steps++;
            } else if (strstr(lbl, "(OS 3)") != NULL) {
                __bbObjStore(&_vg_curavatar, NULL);
                _vg_numselavatars = 3;
                for (int k = 0; k < 3; k++) _fpositionentity(h[k]->entity, wx, wy, wz, 1);
                steps++;
            } else if (strstr(lbl, "ATRAVESSAR PARA") != NULL) {
                int hi = 0;
                if (strstr(lbl, "Ecaterina")) hi = 1;
                else if (strstr(lbl, "Teodor")) hi = 2;
                __bbObjStore(&_vg_curavatar, (BBObj *)h[hi]);
                _vg_numselavatars = 1;
                _fpositionentity(h[hi]->entity, wx, wy, wz, 1);
                steps++;
            } else {
                break;
            }
        }
        if (portal_ok && hazard_guard_ok && reached_exit && pulls == 12 && steps <= 35) {
            printf("  [PASS] Stage 8 bridge-puzzle solver verified (full playthrough: %d steps, exact %d lever pulls, bridge hazard guard OK, queued Stage %d)!\n",
                   steps, pulls, _vg_game->queued_level);
        } else {
            printf("  [FAIL] Stage 8 bridge-puzzle solver: portal=%d hazard=%d exit=%d pulls=%d steps=%d queued=%d\n",
                   portal_ok, hazard_guard_ok, reached_exit, pulls, steps, _vg_game->queued_level);
            fails++;
        }
    }
    /* 17. Blitz3D loadSurface buildAlpha/buildMask semantics (gargoyle fireball smoke.png & fire.png!) */
    {
        int32_t spr_fire  = _fgetfiresprite1();
        int32_t spr_smoke = _fgetsmokesprite();
        int32_t t_fire  = (spr_fire  > 0) ? g_entities[spr_fire].tex[0]  : 0;
        int32_t t_smoke = (spr_smoke > 0) ? g_entities[spr_smoke].tex[0] : 0;
        int32_t t_clouds = _floadtexture(__bbStrConst("gfx\\levels\\city\\clouds.jpg"), 11);
        int32_t t_tree   = _floadtexture(__bbStrConst("gfx\\levels\\cemetery\\Tree1.png"), 13);

        bool fire_ok   = (spr_fire > 0 && t_fire > 0 && g_entities[spr_fire].blend == 1 &&
                          g_textures[t_fire].has_alpha && !g_textures[t_fire].has_binary_alpha);
        bool smoke_ok  = (spr_smoke > 0 && t_smoke > 0 && g_entities[spr_smoke].blend == 1 &&
                          g_textures[t_smoke].has_alpha && !g_textures[t_smoke].has_binary_alpha);
        bool clouds_ok = (t_clouds > 0 && g_textures[t_clouds].has_alpha && !g_textures[t_clouds].has_binary_alpha);
        bool tree_ok   = (t_tree > 0 && (g_textures[t_tree].flags & 4) != 0 &&
                          g_textures[t_tree].has_alpha && g_textures[t_tree].has_binary_alpha);

        if (t_clouds > 0) _ffreetexture(t_clouds);
        if (t_tree   > 0) _ffreetexture(t_tree);

        if (fire_ok && smoke_ok && clouds_ok && tree_ok) {
            printf("  [PASS] Blitz3D buildAlpha/buildMask verified (fire.png RGBA smooth, smoke.png & clouds.jpg lum->alpha, Tree1.png masked cutout)!\n");
        } else {
            printf("  [FAIL] Blitz3D texture alpha semantics: fire=%d smoke=%d clouds=%d tree=%d\n",
                   fire_ok, smoke_ok, clouds_ok, tree_ok);
            fails++;
        }
    }
    /* 18. PT-BR default + EN toggle (L), FreeCam (F11) input suspension/movement/ESC exit, Fullscreen stretch & ESC Origin reset */
    {
        /* 18a. UTF-8 -> Latin-1 accent conversion + PT-BR default + L toggle on Stage 10 */
        char lat[64] = "";
        vog_utf8_to_latin1("CÂMERA Saída çã", lat, sizeof(lat));
        bool lat_ok = ((uint8_t)lat[1] == 0xC2 && (uint8_t)lat[9] == 0xED &&
                       (uint8_t)lat[13] == 0xE7 && (uint8_t)lat[14] == 0xE3);

        _fgamechangemap(__bbStrConst("gfx\\levels\\endgame\\endgame.glw"), 10);
        _vg_game->current_level = 10;
        float ox, oy, oz;
        char lbl_pt[128] = "", lbl_en[128] = "", lbl_pt2[128] = "";
        bool def_pt = (!g_vog_cfg.tips_en);
        (void)vog_arrow_get_objective(&ox, &oy, &oz, lbl_pt, sizeof(lbl_pt));
        vog_input_on_key(SDL_SCANCODE_L, true, 'l');
        vog_lang_tick();
        vog_input_on_key(SDL_SCANCODE_L, false, 0);
        vog_lang_tick();
        (void)vog_arrow_get_objective(&ox, &oy, &oz, lbl_en, sizeof(lbl_en));
        vog_input_on_key(SDL_SCANCODE_L, true, 'l');
        vog_lang_tick();
        vog_input_on_key(SDL_SCANCODE_L, false, 0);
        vog_lang_tick();
        (void)vog_arrow_get_objective(&ox, &oy, &oz, lbl_pt2, sizeof(lbl_pt2));
        bool lang_ok = lat_ok && def_pt &&
                       strstr(lbl_pt, "FINAL") != NULL && strstr(lbl_pt, "SA") != NULL &&
                       strcmp(lbl_en, "FINAL EXIT") == 0 &&
                       strcmp(lbl_pt, lbl_pt2) == 0 && !g_vog_cfg.tips_en;

        /* 18b. FreeCam (C under --cheats; F11 preserved for original Show FPS debug): movement, mouse look, input suspension, ESC exit */
        bool saved_cheats = g_vog_cfg.cheats;
        g_vog_cfg.cheats = true;
        int32_t cam = _vg_game->world->camera;
        _fpositionentity(cam, 0.0f, 5.0f, 0.0f, 1);
        _frotateentity(cam, 0.0f, 0.0f, 0.0f, 1);
        /* Verify F11 still passes through to the game's Show FPS debug info when FreeCam is OFF */
        vog_input_on_key(SDL_SCANCODE_F11, true, 0);
        bool f11_passthrough = (_fkeyhit(87) > 0);
        vog_input_on_key(SDL_SCANCODE_F11, false, 0);
        vog_input_on_key(SDL_SCANCODE_C, true, 'c');
        vog_freecam_tick(false);
        vog_input_on_key(SDL_SCANCODE_C, false, 0);
        bool fc_on = vog_freecam_is_active() && f11_passthrough;
        /* Press W, Space, 1, Left Mouse, and mouse look delta while FreeCam is ON */
        vog_input_on_key(SDL_SCANCODE_W, true, 'w');
        vog_input_on_key(SDL_SCANCODE_SPACE, true, ' ');
        vog_input_on_key(SDL_SCANCODE_1, true, '1');
        vog_input_on_mouse_button(SDL_BUTTON_LEFT, true);
        vog_input_on_mouse_delta(100, -50);
        bool suspended_ok = (_fkeydown(17) == 0 && _fkeydown(57) == 0 && _fkeydown(2) == 0 &&
                             _fkeyhit(17) == 0 && _fmousehit(1) == 0 && _fgetkey() == 0);
        vog_freecam_tick(false);
        float fcx = 0, fcy = 0, fcz = 0, fcp = 0, fcyaw = 0;
        vog_freecam_get_pose(&fcx, &fcy, &fcz, &fcp, &fcyaw);
        vog_input_on_key(SDL_SCANCODE_W, false, 0);
        vog_input_on_key(SDL_SCANCODE_SPACE, false, 0);
        vog_input_on_key(SDL_SCANCODE_1, false, 0);
        vog_input_on_mouse_button(SDL_BUTTON_LEFT, false);
        bool moved_ok = (fcz > 0.2f && fcy > 5.2f && fcyaw < -10.0f && fcp < -5.0f);
        /* Press ESC: MUST immediately exit FreeCam AND pass ESC hit through to the game! */
        vog_input_on_key(SDL_SCANCODE_ESCAPE, true, 0);
        bool esc_exited = !vog_freecam_is_active();
        int32_t esc_hit = _fkeyhit(1);
        vog_input_on_key(SDL_SCANCODE_ESCAPE, false, 0);
        g_vog_cfg.cheats = saved_cheats;

        /* 18c. Fullscreen aspect-preserving scaling (4:3 art fills height w/ black pillarbox bars) + ESC Origin reset */
        bool saved_fs = g_vog_cfg.fullscreen;
        int saved_rw = g_vog_cfg.req_width, saved_rh = g_vog_cfg.req_height;
        g_vog_cfg.fullscreen = true;
        g_vog_cfg.req_width = 1920;
        g_vog_cfg.req_height = 1080;
        _fgraphics3d(1280, 720, 32, 0);
        int vx3d = -1, vy3d = -1, vw3d = -1, vh3d = -1;
        vog_gfx_get_viewport(&vx3d, &vy3d, &vw3d, &vh3d);
        /* 800x600 4:3 pause menu centered in 1920x1080 -> MUST fill full 1080px height at exact 4:3 (1440x1080)! */
        int pause_ox = (_fgraphicswidth() - 800) / 2, pause_oy = (_fgraphicsheight() - 600) / 2;
        _forigin(pause_ox, pause_oy);
        int ox1 = -1, oy1 = -1, ox2 = -1, oy2 = -1;
        int vx2d = -1, vy2d = -1, vw2d = -1, vh2d = -1;
        vog_gfx_get_origin(&ox1, &oy1);
        vog_gfx_get_2d_viewport(&vx2d, &vy2d, &vw2d, &vh2d);
        _fgraphics(800, 600, 16, 0); /* simulates leaving stage back to 800x600 4:3 main menu */
        vog_gfx_get_origin(&ox2, &oy2);
        int vx = -1, vy = -1, vw = -1, vh = -1;
        vog_gfx_get_viewport(&vx, &vy, &vw, &vh);
        g_vog_cfg.fullscreen = saved_fs;
        g_vog_cfg.req_width = saved_rw;
        g_vog_cfg.req_height = saved_rh;
        bool fs_origin_ok = (vx3d == 0 && vy3d == 0 && vw3d == 1920 && vh3d == 1080 &&
                             ox1 == pause_ox && oy1 == pause_oy &&
                             vx2d == 240 && vy2d == 0 && vw2d == 1440 && vh2d == 1080 &&
                             ox2 == 0 && oy2 == 0 &&
                             vx == 240 && vy == 0 && vw == 1440 && vh == 1080);

        if (lang_ok && fc_on && suspended_ok && moved_ok && esc_exited && esc_hit > 0 && fs_origin_ok) {
            printf("  [PASS] PT-BR/EN toggle (L), FreeCam (C: move=(%.1f,%.1f,%.1f) yaw=%.1f pitch=%.1f, keys suspended, ESC exits, F11 FPS preserved), Fullscreen 4:3 & Origin reset verified!\n",
                   fcx, fcy, fcz, fcyaw, fcp);
        } else {
            printf("  [FAIL] Test 18: lang=%d('%s'->'%s'->'%s') fc=(on=%d susp=%d mov=%d esc=%d/%d) fs_orig=%d(orig %d,%d->%d,%d vp=%d,%d %dx%d)\n",
                   lang_ok, lbl_pt, lbl_en, lbl_pt2, fc_on, suspended_ok, moved_ok, esc_exited, esc_hit,
                   fs_origin_ok, ox1, oy1, ox2, oy2, vx, vy, vw, vh);
            fails++;
        }

        /* 19. Walking character render-tween preservation (ResetEntity & EntityParent(...,1) MUST NOT wipe CaptureWorld!) */
        {
            struct _tavatar *p = _vg_game->local_player->avatars[0];
            int32_t ent = p->entity;
            int32_t bone0 = (g_entities[ent].bone_count > 0 && g_entities[ent].bone_list) ? g_entities[ent].bone_list[0] : 0;
            _fcaptureworld();
            bool capt_before = g_entities[ent].capt_valid && (bone0 > 0 && g_entities[bone0].capt_valid);
            /* Simulate what _favatarloop does every 30 Hz tick while walking */
            int32_t plat = _fcreatepivot(0);
            _fpositionentity(plat, 10.0f, 0.0f, 10.0f, 1);
            _fentityparent(ent, plat, 1);
            _fentityparent(ent, 0, 1);
            _fresetentity(ent);
            bool capt_after_walk = g_entities[ent].capt_valid && (bone0 > 0 && g_entities[bone0].capt_valid);
            /* Simulate HideEntity -> ShowEntity teleport (MUST clear capt_valid so teleports don't streak!) */
            _fhideentity(ent);
            _fshowentity(ent);
            bool capt_after_tp = g_entities[ent].capt_valid;
            _ffreeentity(plat);
            if (capt_before && capt_after_walk && !capt_after_tp) {
                printf("  [PASS] Walking character & bone render-tweening preserved across ResetEntity/EntityParent (Hide/Show clears cleanly)!\n");
            } else {
                printf("  [FAIL] Test 19 tween check: before=%d after_walk=%d after_hide_show=%d (want 1,1,0)\n",
                       capt_before, capt_after_walk, capt_after_tp);
                fails++;
            }
        }
        /* 20. Recovered dead debug code (--debug: FPS auto-ON, Wireframe M, Hitboxes H, BBox editor B+L, Speed -/=/0, VCR .vmnd) */
        {
            bool saved_dbg = g_vog_cfg.debug;
            g_vog_cfg.debug = true;
            _vg_bscrinfo = 0;
            _vg_bwire = 0;
            _fsetgamespeed(1.0f);
            vog_debug_tick();
            bool fps_auto_on = (_vg_bscrinfo == 1);

            /* Wireframe (M) & 3D Hitboxes (H) */
            vog_input_on_key(SDL_SCANCODE_M, true, 'm');
            vog_input_on_key(SDL_SCANCODE_H, true, 'h');
            vog_debug_tick();
            vog_input_on_key(SDL_SCANCODE_M, false, 0);
            vog_input_on_key(SDL_SCANCODE_H, false, 0);
            vog_debug_tick();
            bool wire_box_on = (_vg_bwire == 1 && vog_debug_hitboxes_enabled());
            /* Toggle back OFF */
            vog_input_on_key(SDL_SCANCODE_M, true, 'm');
            vog_input_on_key(SDL_SCANCODE_H, true, 'h');
            vog_debug_tick();
            vog_input_on_key(SDL_SCANCODE_M, false, 0);
            vog_input_on_key(SDL_SCANCODE_H, false, 0);
            vog_debug_tick();

            /* BBox editor (B -> _fsetupbbox + L -> _fupdatebbox moves _vg_bboxx WITHOUT toggling PT-BR/EN!) */
            vog_input_on_key(SDL_SCANCODE_B, true, 'b');
            vog_debug_tick();
            vog_input_on_key(SDL_SCANCODE_B, false, 0);
            vog_debug_tick();
            bool bbox_on = vog_debug_is_bbox_active();
            float bx0 = _vg_bboxx;
            vog_input_on_key(SDL_SCANCODE_L, true, 'l');
            vog_lang_tick();
            vog_debug_tick();
            vog_input_on_key(SDL_SCANCODE_L, false, 0);
            bool bbox_moved = (_vg_bboxx > bx0 + 0.001f && !g_vog_cfg.tips_en);
            vog_input_on_key(SDL_SCANCODE_B, true, 'b');
            vog_debug_tick();
            vog_input_on_key(SDL_SCANCODE_B, false, 0);
            vog_debug_tick();
            bool bbox_off = !vog_debug_is_bbox_active();

            /* Game speed (- / = / 0 -> lifted _fsetgamespeed) */
            vog_input_on_key(SDL_SCANCODE_MINUS, true, '-');
            vog_debug_tick();
            vog_input_on_key(SDL_SCANCODE_MINUS, false, 0);
            vog_debug_tick();
            float spd_slow = _vg_gameskeleton->game_speed;
            vog_input_on_key(SDL_SCANCODE_EQUALS, true, '=');
            vog_debug_tick();
            vog_input_on_key(SDL_SCANCODE_EQUALS, false, 0);
            vog_debug_tick();
            vog_input_on_key(SDL_SCANCODE_EQUALS, true, '=');
            vog_debug_tick();
            vog_input_on_key(SDL_SCANCODE_EQUALS, false, 0);
            vog_debug_tick();
            float spd_fast = _vg_gameskeleton->game_speed;
            vog_input_on_key(SDL_SCANCODE_0, true, '0');
            vog_debug_tick();
            vog_input_on_key(SDL_SCANCODE_0, false, 0);
            vog_debug_tick();
            float spd_rst = _vg_gameskeleton->game_speed;
            bool spd_ok = (fabsf(spd_slow - 0.5f) < 1e-3f && fabsf(spd_fast - 2.0f) < 1e-3f && fabsf(spd_rst - 1.0f) < 1e-3f);

            /* VCR demo record/stop/read-header round-trip using original _fvcr_record() / _fvcr_endframe() / _fvcr_stop() */
            const char *demo_rel = "savegame\\selftest_demo.vmnd";
            int32_t rec_ok = _fvcr_record(__bbStrConst(demo_rel), _vg_game->current_level, 12345, 1);
            (_vg_controls)->mouse_x = 321;
            (_vg_controls)->mouse_y = 234;
            (_vg_controls)->jump = 1;
            (void)_fvcr_endframe();
            _fvcr_stop();
            char demo_abs[1100];
            snprintf(demo_abs, sizeof(demo_abs), "%s/savegame/selftest_demo.vmnd", g_vog_cfg.game_dir);
            FILE *dfp = fopen(demo_abs, "rb");
            char hdr_magic[5] = "";
            int32_t hdr_ver = 0;
            size_t dsz = 0;
            if (dfp) {
                if (fread(hdr_magic, 1, 4, dfp) == 4) hdr_magic[4] = '\0';
                if (fread(&hdr_ver, 4, 1, dfp) != 1) hdr_ver = 0;
                fseek(dfp, 0, SEEK_END);
                dsz = (size_t)ftell(dfp);
                fclose(dfp);
            }
            remove(demo_abs);
            bool vcr_ok = (rec_ok == 1 && strcmp(hdr_magic, "VMND") == 0 && hdr_ver == 3 && dsz >= 48);

            g_vog_cfg.debug = saved_dbg;
            _vg_bscrinfo = 0;
            if (fps_auto_on && wire_box_on && bbox_on && bbox_moved && bbox_off && spd_ok && vcr_ok) {
                printf("  [PASS] --debug recovered dev tools verified (FPS auto, Wireframe M, Hitboxes H, BBox B+L, Speed 0.5x/2.0x/1.0x, VCR VMND v%d %zuB)!\n",
                       hdr_ver, dsz);
            } else {
                printf("  [FAIL] Test 20 --debug: fps=%d wire_box=%d bbox=(%d,%d,%d) spd=%d(%.2f,%.2f,%.2f) vcr=%d('%s' v%d %zuB)\n",
                       fps_auto_on, wire_box_on, bbox_on, bbox_moved, bbox_off, spd_ok, spd_slow, spd_fast, spd_rst,
                       vcr_ok, hdr_magic, hdr_ver, dsz);
                fails++;
            }
        }
        /* 21. HD 16:9 still override loader (--hd-dir / --no-hd) preserves 4:3 logical dims & hitboxes */
        {
            const char *saved_hd_dir = g_vog_cfg.hd_dir;
            bool saved_no_hd = g_vog_cfg.no_hd;
            const char *tmp_root = "/tmp/vog_hd_selftest";
            mkdir(tmp_root, 0755);
            mkdir("/tmp/vog_hd_selftest/gfx", 0755);
            mkdir("/tmp/vog_hd_selftest/gfx/menus", 0755);
            mkdir("/tmp/vog_hd_selftest/gfx/menus/main", 0755);
            const char *bmp_path = "/tmp/vog_hd_selftest/gfx/menus/main/bg_main_menu.bmp";
            /* Write minimal valid 64x36 (16:9) 24-bit BMP */
            const int bw = 64, bh = 36;
            const uint32_t pix_bytes = (uint32_t)(bw * bh * 3);
            const uint32_t file_sz = 54u + pix_bytes;
            uint8_t hdr[54];
            memset(hdr, 0, sizeof(hdr));
            hdr[0] = 'B'; hdr[1] = 'M';
            memcpy(hdr + 2, &file_sz, 4);
            uint32_t off = 54u, dib = 40u;
            uint16_t planes = 1, bpp = 24;
            memcpy(hdr + 10, &off, 4);
            memcpy(hdr + 14, &dib, 4);
            memcpy(hdr + 18, &bw, 4);
            memcpy(hdr + 22, &bh, 4);
            memcpy(hdr + 26, &planes, 2);
            memcpy(hdr + 28, &bpp, 2);
            FILE *bfp = fopen(bmp_path, "wb");
            if (bfp) {
                fwrite(hdr, 1, sizeof(hdr), bfp);
                uint8_t *zeros = (uint8_t *)calloc(pix_bytes, 1);
                if (zeros) { fwrite(zeros, 1, pix_bytes, bfp); free(zeros); }
                fclose(bfp);
            }
            g_vog_cfg.hd_dir = tmp_root;
            g_vog_cfg.no_hd = false;
            int32_t im_hd = _floadimage(__bbStrConst("gfx\\menus\\main\\bg_main_menu.jpg"));
            int lw = _fimagewidth(im_hd), lh = _fimageheight(im_hd);
            int hdw = 0, hdh = 0;
            bool got_hd = vog_gfx_image_get_hd_info(im_hd, &hdw, &hdh);
            _ffreeimage(im_hd);

            g_vog_cfg.no_hd = true;
            int32_t im_off = _floadimage(__bbStrConst("gfx\\menus\\main\\bg_main_menu.jpg"));
            bool got_off = vog_gfx_image_get_hd_info(im_off, NULL, NULL);
            _ffreeimage(im_off);

            /* Also verify F12 live HD <-> Classic toggle works strictly under --cheats */
            bool saved_cheats = g_vog_cfg.cheats;
            bool saved_classic = g_vog_cfg.hd_classic;
            g_vog_cfg.no_hd = false;
            g_vog_cfg.hd_classic = false;
            g_vog_cfg.cheats = false;
            vog_input_on_key(SDL_SCANCODE_F12, true, 0);
            vog_hd_toggle_tick();
            vog_input_on_key(SDL_SCANCODE_F12, false, 0);
            vog_hd_toggle_tick();
            bool f12_ignored_no_cheats = !g_vog_cfg.hd_classic;

            g_vog_cfg.cheats = true;
            vog_input_on_key(SDL_SCANCODE_F12, true, 0);
            vog_hd_toggle_tick();
            bool f12_to_classic = g_vog_cfg.hd_classic;
            vog_input_on_key(SDL_SCANCODE_F12, false, 0);
            vog_hd_toggle_tick();
            vog_input_on_key(SDL_SCANCODE_F12, true, 0);
            vog_hd_toggle_tick();
            bool f12_back_hd = !g_vog_cfg.hd_classic;
            vog_input_on_key(SDL_SCANCODE_F12, false, 0);
            vog_hd_toggle_tick();
            g_vog_cfg.cheats = saved_cheats;
            g_vog_cfg.hd_classic = saved_classic;

            remove(bmp_path);
            rmdir("/tmp/vog_hd_selftest/gfx/menus/main");
            rmdir("/tmp/vog_hd_selftest/gfx/menus");
            rmdir("/tmp/vog_hd_selftest/gfx");
            rmdir(tmp_root);
            g_vog_cfg.hd_dir = saved_hd_dir;
            g_vog_cfg.no_hd = saved_no_hd;

            if (im_hd > 0 && lw == 800 && lh == 600 && got_hd && hdw == bw && hdh == bh && !got_off &&
                f12_ignored_no_cheats && f12_to_classic && f12_back_hd) {
                printf("  [PASS] HD 16:9 still override loader & F12 HD/Classic toggle verified (logical=%dx%d, HD=%dx%d, --no-hd & F12 OK)!\n",
                       lw, lh, hdw, hdh);
            } else {
                printf("  [FAIL] Test 21 HD override: im=%d logical=%dx%d got_hd=%d hd=%dx%d got_off=%d f12=(%d,%d,%d)\n",
                       im_hd, lw, lh, got_hd, hdw, hdh, got_off,
                       f12_ignored_no_cheats, f12_to_classic, f12_back_hd);
                fails++;
            }
        }

        /* 22. Verify menu savegame write/delete persistence via _fcurrentdir() + "savegame"
         *     (matches _fmenu_initialize() -> del_game -> _fsavegame_putslot(slot, 0, 0)!) */
        {
            const char *test_sav = "vog_selftest_del.sav";
            (void)_fsavegame_initialize(__bbStrConcat(_fcurrentdir(), __bbStrConst("savegame")),
                                        __bbStrConst(test_sav));
            (void)_fsavegame_putslot(2, 7, 123450);
            (void)_fsavegame_finalize();

            /* Re-open via relative ".\\savegame" (gameplay path) and confirm slot 2 persisted */
            (void)_fsavegame_initialize(__bbStrConst(".\\savegame"), __bbStrConst(test_sav));
            (void)_fsavegame_getslot(2);
            bool wrote_ok = (_vg_savegame && _vg_savegame->level == 7 && _vg_savegame->game_time_ms == 123450);
            (void)_fsavegame_finalize();

            /* Now delete slot 2 via _fcurrentdir() + "savegame" (Start Menu del_game path!) */
            (void)_fsavegame_initialize(__bbStrConcat(_fcurrentdir(), __bbStrConst("savegame")),
                                        __bbStrConst(test_sav));
            (void)_fsavegame_putslot(2, 0, 0);
            (void)_fsavegame_finalize();

            /* Re-open fresh (simulating game restart) and confirm slot 2 stayed deleted! */
            (void)_fsavegame_initialize(__bbStrConcat(_fcurrentdir(), __bbStrConst("savegame")),
                                        __bbStrConst(test_sav));
            (void)_fsavegame_getslot(2);
            bool del_persisted = (_vg_savegame && _vg_savegame->level == 0 && _vg_savegame->game_time_ms == 0);
            (void)_fsavegame_finalize();

            _fdeletefile(__bbStrConcat(__bbStrConst("savegame\\"), __bbStrConst(test_sav)));
            if (wrote_ok && del_persisted) {
                printf("  [PASS] Menu savegame write/delete persistence via _fcurrentdir() verified (slot 2 saved & deleted cleanly on disk)!\n");
            } else {
                printf("  [FAIL] Test 22 savegame persistence: wrote_ok=%d del_persisted=%d\n", wrote_ok, del_persisted);
                fails++;
            }
        }

        /* 23. Verify ONLY CreatePlane marks is_plane (never Cube/Sphere/Cylinder!),
         *     preserves 2-triangle collision surface, and propagates through CopyEntity. */
        {
            int32_t pl = _fcreateplane(2, 0);
            int32_t cp = _fcopyentity(pl, 0);
            int32_t cb = _fcreatecube(0);
            int32_t sp = _fcreatesphere(8, 0);
            int32_t cy = _fcreatecylinder(8, 1, 0);
            bool pl_ok = (pl > 0 && g_entities[pl].is_plane &&
                          g_entities[pl].surf_count == 1 &&
                          g_surfaces[g_entities[pl].surfs[0]].i_count == 6);
            bool cp_ok = (cp > 0 && g_entities[cp].is_plane);
            bool others_ok = (cb > 0 && !g_entities[cb].is_plane &&
                              sp > 0 && !g_entities[sp].is_plane &&
                              cy > 0 && !g_entities[cy].is_plane);
            _ffreeentity(cy);
            _ffreeentity(sp);
            _ffreeentity(cb);
            _ffreeentity(cp);
            _ffreeentity(pl);
            if (pl_ok && cp_ok && others_ok) {
                printf("  [PASS] CreatePlane subdivided render flag (plane-only!) & CopyEntity propagation verified!\n");
            } else {
                printf("  [FAIL] Test 23 CreatePlane: pl_ok=%d cp_ok=%d others_ok=%d\n", pl_ok, cp_ok, others_ok);
                fails++;
            }
        }

        /* 24. Verify Key 4 selects all 3 heroes simultaneously (both plain 4 and Shift+4!) */
        if (_vg_game && _vg_game->local_player && _vg_game->local_player->avatar_count >= 3) {
            _vg_game->current_level = 1;
            _fflushkeys();
            /* Press 1 -> only Petru (0) selected */
            vog_input_on_key(SDL_SCANCODE_1, true, '1');
            (void)_fgrabcontrols();
            _fgameselavatars();
            vog_input_on_key(SDL_SCANCODE_1, false, 0);
            bool only1 = (_vg_game->local_player->avatars[0]->selected != 0 &&
                          _vg_game->local_player->avatars[1]->selected == 0 &&
                          _vg_game->local_player->avatars[2]->selected == 0 &&
                          _vg_numselavatars == 1);

            /* Press 4 -> all 3 heroes selected! */
            vog_input_on_key(SDL_SCANCODE_4, true, '4');
            (void)_fgrabcontrols();
            _fgameselavatars();
            vog_input_on_key(SDL_SCANCODE_4, false, 0);
            bool all3 = (_vg_game->local_player->avatars[0]->selected != 0 &&
                         _vg_game->local_player->avatars[1]->selected != 0 &&
                         _vg_game->local_player->avatars[2]->selected != 0 &&
                         _vg_numselavatars == 3);

            /* Hold Shift + press 4 -> STILL selects all 3 cleanly (no invert!) */
            vog_input_on_key(SDL_SCANCODE_LSHIFT, true, 0);
            vog_input_on_key(SDL_SCANCODE_4, true, '4');
            (void)_fgrabcontrols();
            _fgameselavatars();
            vog_input_on_key(SDL_SCANCODE_4, false, 0);
            vog_input_on_key(SDL_SCANCODE_LSHIFT, false, 0);
            bool shift4_all3 = (_vg_game->local_player->avatars[0]->selected != 0 &&
                                _vg_game->local_player->avatars[1]->selected != 0 &&
                                _vg_game->local_player->avatars[2]->selected != 0 &&
                                _vg_numselavatars == 3);

            if (only1 && all3 && shift4_all3) {
                printf("  [PASS] Key 4 select-all-3-heroes verified (1->Petru, 4->All3, Shift+4->All3)!\n");
            } else {
                printf("  [FAIL] Test 24 Key 4 select-all: only1=%d all3=%d shift4_all3=%d num=%d\n",
                       only1, all3, shift4_all3, _vg_numselavatars);
                fails++;
            }
        }

        /* 25. Verify projected ground cursor decal clipper (hugs sloped ridges, rejects walls/backfaces/far) */
        {
            const float c[3] = { 0.0f, 0.0f, 0.0f };
            const float u[3] = { 1.0f, 0.0f, 0.0f };
            const float v[3] = { 0.0f, 0.0f, 1.0f };
            const float n[3] = { 0.0f, 1.0f, 0.0f };
            float uv[12][2], pos[12][3], fade[12];
            /* Two sloped triangles forming a tent ridge at x=0 (left slopes down -X, right slopes down +X) */
            const float l0[3] = {-2.0f, -0.4f, -2.0f}, l1[3] = { 0.0f,  0.0f, 2.0f}, l2[3] = {0.0f, 0.0f, -2.0f};
            const float r0[3] = { 0.0f,  0.0f, -2.0f}, r1[3] = { 0.0f,  0.0f, 2.0f}, r2[3] = {2.0f, -0.4f, 2.0f};
            /* Vertical 90-deg wall and distant triangle should be rejected */
            const float w0[3] = { 0.1f, -1.0f, -1.0f}, w1[3] = { 0.1f,  1.0f, -1.0f}, w2[3] = {0.1f,  1.0f, 1.0f};
            const float f0[3] = {-1.0f,  5.0f, -1.0f}, f1[3] = {-1.0f,  5.0f,  1.0f}, f2[3] = {1.0f,  5.0f, 1.0f};
            int nl = vog_decal_clip_tri(l0, l1, l2, c, u, v, n, 0.5f, 0.5f, 0.7f, false, uv, pos, fade, 12);
            bool uv_ok = (nl >= 3);
            for (int k = 0; k < nl; k++) {
                if (uv[k][0] < -1e-4f || uv[k][0] > 1.0001f || uv[k][1] < -1e-4f || uv[k][1] > 1.0001f) uv_ok = false;
            }
            int nr = vog_decal_clip_tri(r0, r1, r2, c, u, v, n, 0.5f, 0.5f, 0.7f, false, uv, pos, fade, 12);
            int nw = vog_decal_clip_tri(w0, w1, w2, c, u, v, n, 0.5f, 0.5f, 0.7f, false, uv, pos, fade, 12);
            int nf = vog_decal_clip_tri(f0, f1, f2, c, u, v, n, 0.5f, 0.5f, 0.7f, false, uv, pos, fade, 12);
            if (uv_ok && nr >= 3 && nw == 0 && nf == 0) {
                printf("  [PASS] Projected ground cursor decal clipper verified (ridge L=%d R=%d verts, wall=0, far=0)!\n", nl, nr);
            } else {
                printf("  [FAIL] Test 25 cursor decal: nl=%d nr=%d nw=%d nf=%d uv_ok=%d\n", nl, nr, nw, nf, uv_ok);
                fails++;
            }
        }

        /* 26. Verify ordered Shift -> / -> Ctrl freeze easter egg (strict press order across
         *     US '/', Brazilian ABNT2 '/', and Numpad '/', embedded RGBA PNG art decode, and
         *     5 gentle non-strobe white pulses + brief crossfade locking to solid art_alpha=1) */
        {
            bool saved_cheats = g_vog_cfg.cheats;
            g_vog_cfg.cheats = false; /* Easter egg must work unconditionally without --cheats */
            vog_input_init();

            static const int wrong_orders[7][3] = {
                { SDL_SCANCODE_LSHIFT, SDL_SCANCODE_LCTRL, SDL_SCANCODE_SLASH },          /* Shift -> Ctrl -> / */
                { SDL_SCANCODE_SLASH,  SDL_SCANCODE_LSHIFT, SDL_SCANCODE_LCTRL },         /* / -> Shift -> Ctrl */
                { SDL_SCANCODE_SLASH,  SDL_SCANCODE_LCTRL,  SDL_SCANCODE_LSHIFT },        /* / -> Ctrl -> Shift */
                { SDL_SCANCODE_LCTRL,  SDL_SCANCODE_LSHIFT, SDL_SCANCODE_SLASH },         /* Ctrl -> Shift -> / */
                { SDL_SCANCODE_LCTRL,  SDL_SCANCODE_SLASH,  SDL_SCANCODE_LSHIFT },        /* Ctrl -> / -> Shift */
                { SDL_SCANCODE_RSHIFT, SDL_SCANCODE_RCTRL,  SDL_SCANCODE_INTERNATIONAL1 },/* RShift -> RCtrl -> ABNT2 / */
                { SDL_SCANCODE_KP_DIVIDE, SDL_SCANCODE_RSHIFT, SDL_SCANCODE_RCTRL },      /* KP/ -> RShift -> RCtrl */
            };
            bool wrong_rejected = true;
            for (int w = 0; w < 7; w++) {
                vog_input_on_key(wrong_orders[w][0], true, 0);
                vog_input_on_key(wrong_orders[w][1], true, 0);
                vog_input_on_key(wrong_orders[w][2], true, 0);
                if (vog_easter_egg_is_pending()) wrong_rejected = false;
                vog_input_on_key(wrong_orders[w][2], false, 0);
                vog_input_on_key(wrong_orders[w][1], false, 0);
                vog_input_on_key(wrong_orders[w][0], false, 0);
            }
            /* Broken chord (releasing Shift before Ctrl) MUST NOT trigger */
            vog_input_on_key(SDL_SCANCODE_LSHIFT, true, 0);
            vog_input_on_key(SDL_SCANCODE_SLASH, true, '/');
            vog_input_on_key(SDL_SCANCODE_LSHIFT, false, 0);
            vog_input_on_key(SDL_SCANCODE_LCTRL, true, 0);
            if (vog_easter_egg_is_pending()) wrong_rejected = false;
            vog_input_on_key(SDL_SCANCODE_LCTRL, false, 0);
            vog_input_on_key(SDL_SCANCODE_SLASH, false, 0);

            /* Valid ordered chords: US '/', Brazilian ABNT2 '/', and Numpad '/' */
            static const int valid_chords[3][3] = {
                { SDL_SCANCODE_LSHIFT, SDL_SCANCODE_SLASH,          SDL_SCANCODE_LCTRL },
                { SDL_SCANCODE_RSHIFT, SDL_SCANCODE_INTERNATIONAL1, SDL_SCANCODE_RCTRL },
                { SDL_SCANCODE_LSHIFT, SDL_SCANCODE_KP_DIVIDE,      SDL_SCANCODE_RCTRL },
            };
            bool all_valid_ok = true;
            for (int v = 0; v < 3; v++) {
                vog_input_on_key(valid_chords[v][0], true, 0);
                vog_input_on_key(valid_chords[v][1], true, '/');
                vog_input_on_key(valid_chords[v][2], true, 0);
                /* OS key-repeat while held must stay latched (not double-fire after consume) */
                if (!vog_easter_egg_consume_pending()) all_valid_ok = false;
                vog_input_on_key(valid_chords[v][2], true, 0);
                if (vog_easter_egg_is_pending()) all_valid_ok = false;
                vog_input_on_key(valid_chords[v][2], false, 0);
                vog_input_on_key(valid_chords[v][1], false, 0);
                vog_input_on_key(valid_chords[v][0], false, 0);
            }

            /* Verify reconstructed HD easter-egg RGBA graphic when hd_gfx/ is applied */
            int aw = 0, ah = 0;
            bool art_ok = true;
            char art_path[1200];
            if (vog_resolve_hd_asset("gfx/bg_book.jpg", art_path, sizeof(art_path))) {
                uint8_t *art = vog_img_load_rgba(art_path, &aw, &ah);
                int opaque_px = 0, transp_px = 0;
                if (art && aw > 0 && ah > 0) {
                    for (int k = 0; k < aw * ah; k++) {
                        uint8_t a = art[k * 4 + 3];
                        if (a > 200) opaque_px++;
                        else if (a == 0) transp_px++;
                    }
                }
                art_ok = (art != NULL && aw == 448 && ah == 448 &&
                          art[3] == 0 && opaque_px > 50000 && transp_px > 50000);
                vog_img_free(art);
            }

            /* Verify 5 gentle non-strobe white pulses (peak <= 0.55) & final locked state (w=0, art=1) */
            bool env_ok = true;
            float max_w = 0.0f;
            for (int p = 0; p < 5; p++) {
                float w_valley = -1.0f, a_valley = -1.0f;
                float w_peak = -1.0f, a_peak = -1.0f;
                vog_easter_egg_eval_phase((float)p * 0.80f + 0.001f, &w_valley, &a_valley);
                vog_easter_egg_eval_phase((float)p * 0.80f + 0.40f,  &w_peak,   &a_peak);
                if (w_valley > 0.02f || w_peak < 0.35f || w_peak > 0.56f || a_peak <= 0.10f) env_ok = false;
                if (w_peak > max_w) max_w = w_peak;
            }
            float w_end = 1.0f, a_end = 0.0f;
            vog_easter_egg_eval_phase(4.5f, &w_end, &a_end);
            if (w_end != 0.0f || a_end != 1.0f) env_ok = false;

            g_vog_cfg.cheats = saved_cheats;
            if (wrong_rejected && all_valid_ok && art_ok && env_ok) {
                printf("  [PASS] Shift -> / -> Ctrl freeze easter egg verified (7 wrong orders + broken chord rejected, US/ABNT2/KP/ OK, art=%dx%d RGBA, 5 non-strobe pulses max_w=%.2f -> locked)!\n",
                       aw, ah, max_w);
            } else {
                printf("  [FAIL] Test 26 easter egg: wrong_rejected=%d valid=%d art_ok=%d(%dx%d) env_ok=%d\n",
                       wrong_rejected, all_valid_ok, art_ok, aw, ah, env_ok);
                fails++;
            }
        }
    }
    _ffreegame();

    printf("=== Self-Test Result: %s (%d failures) ===\n", fails == 0 ? "ALL PASS" : "FAIL", fails);
    return fails == 0 ? 0 : 1;
}

int main(int argc, char **argv) {
    for (int i = 1; i < argc; i++) {
        if (strcmp(argv[i], "--game-dir") == 0 && i + 1 < argc) {
            g_vog_cfg.game_dir = argv[++i];
        } else if (strcmp(argv[i], "--hd-dir") == 0 && i + 1 < argc) {
            g_vog_cfg.hd_dir = argv[++i];
        } else if (strcmp(argv[i], "--no-hd") == 0) {
            g_vog_cfg.no_hd = true;
        } else if (strcmp(argv[i], "--width") == 0 && i + 1 < argc) {
            g_vog_cfg.req_width = atoi(argv[++i]);
        } else if (strcmp(argv[i], "--height") == 0 && i + 1 < argc) {
            g_vog_cfg.req_height = atoi(argv[++i]);
        } else if (strcmp(argv[i], "--16:9") == 0 || strcmp(argv[i], "--16-9") == 0 ||
                   strcmp(argv[i], "--widescreen") == 0) {
            g_vog_cfg.widescreen = true;
        } else if (strcmp(argv[i], "--aspect") == 0 && i + 1 < argc) {
            const char *a = argv[++i];
            if (strcmp(a, "16:9") == 0 || strcmp(a, "16-9") == 0 || strcmp(a, "wide") == 0) {
                g_vog_cfg.widescreen = true;
            } else if (strcmp(a, "4:3") == 0 || strcmp(a, "4-3") == 0) {
                g_vog_cfg.widescreen = false;
            } else {
                fprintf(stderr, "Unknown --aspect value: %s (expected 4:3 or 16:9)\n", a);
                return 2;
            }
        } else if (strcmp(argv[i], "--720p") == 0) {
            g_vog_cfg.req_width = 1280;
            g_vog_cfg.req_height = 720;
            g_vog_cfg.widescreen = true;
        } else if (strcmp(argv[i], "--1080p") == 0) {
            g_vog_cfg.req_width = 1920;
            g_vog_cfg.req_height = 1080;
            g_vog_cfg.widescreen = true;
        } else if (strcmp(argv[i], "--cheats") == 0) {
            g_vog_cfg.cheats = true;
        } else if (strcmp(argv[i], "--debug") == 0) {
            g_vog_cfg.debug = true;
        } else if (strcmp(argv[i], "--record") == 0 && i + 1 < argc) {
            g_vog_cfg.record_demo = argv[++i];
        } else if (strcmp(argv[i], "--play") == 0 && i + 1 < argc) {
            g_vog_cfg.play_demo = argv[++i];
        } else if (strcmp(argv[i], "--windowed") == 0) {
            g_vog_cfg.windowed = true;
            g_vog_cfg.fullscreen = false;
        } else if (strcmp(argv[i], "--fullscreen") == 0) {
            g_vog_cfg.fullscreen = true;
            g_vog_cfg.windowed = false;
        } else if (strcmp(argv[i], "--low-spec") == 0) {
            g_vog_cfg.low_spec = true;
            g_vog_cfg.no_mirrors = true;
            if (g_vog_cfg.max_tex_size == 0) g_vog_cfg.max_tex_size = 512;
        } else if (strcmp(argv[i], "--max-tex") == 0 && i + 1 < argc) {
            g_vog_cfg.max_tex_size = atoi(argv[++i]);
        } else if (strcmp(argv[i], "--no-mirrors") == 0) {
            g_vog_cfg.no_mirrors = true;
        } else if (strcmp(argv[i], "--no-fog") == 0) {
            g_vog_cfg.no_fog = true;
        } else if (strcmp(argv[i], "--skip-movies") == 0) {
            g_vog_cfg.skip_movies = true;
        } else if (strcmp(argv[i], "--no-audio") == 0) {
            g_vog_cfg.no_audio = true;
        } else if (strcmp(argv[i], "--smoke") == 0 && i + 1 < argc) {
            g_vog_cfg.smoke_frames = atoi(argv[++i]);
            g_vog_cfg.headless = true;
            g_vog_cfg.no_audio = true;
            g_vog_cfg.skip_movies = true;
            g_vog_cfg.det_clock = true;
        } else if (strcmp(argv[i], "--gl-smoke") == 0 && i + 1 < argc) {
            g_vog_cfg.smoke_frames = atoi(argv[++i]);
            g_vog_cfg.headless = false;
            g_vog_cfg.no_audio = true;
            if (!getenv("VOG_SMOKE_MOVIES")) g_vog_cfg.skip_movies = true;
            g_vog_cfg.det_clock = true;
        } else if (strcmp(argv[i], "--dump-frame") == 0 && i + 1 < argc) {
            g_vog_cfg.dump_frame = argv[++i];
        } else if (strcmp(argv[i], "--level") == 0 && i + 1 < argc) {
            g_vog_cfg.start_level = atoi(argv[++i]);
        } else if (strcmp(argv[i], "--det-clock") == 0) {
            g_vog_cfg.det_clock = true;
        } else if (strcmp(argv[i], "--selftest") == 0) {
            g_vog_cfg.selftest = true;
            g_vog_cfg.headless = true;
            g_vog_cfg.no_audio = true;
        } else if (strcmp(argv[i], "--verbose") == 0) {
            g_vog_cfg.verbose = true;
        } else if (strcmp(argv[i], "-h") == 0 || strcmp(argv[i], "--help") == 0) {
            print_usage(argv[0]);
            return 0;
        } else {
            fprintf(stderr, "Unknown option: %s\n", argv[i]);
            print_usage(argv[0]);
            return 2;
        }
    }

    /* Resolve partial --width / --height / --widescreen combinations cleanly */
    if (g_vog_cfg.widescreen) {
        if (g_vog_cfg.req_width <= 0 && g_vog_cfg.req_height <= 0) {
            g_vog_cfg.req_width = 1280;
            g_vog_cfg.req_height = 720;
        } else if (g_vog_cfg.req_width > 0 && g_vog_cfg.req_height <= 0) {
            g_vog_cfg.req_height = (g_vog_cfg.req_width * 9 + 8) / 16;
        } else if (g_vog_cfg.req_height > 0 && g_vog_cfg.req_width <= 0) {
            g_vog_cfg.req_width = (g_vog_cfg.req_height * 16 + 4) / 9;
        }
    } else if (g_vog_cfg.req_width > 0 && g_vog_cfg.req_height <= 0) {
        g_vog_cfg.req_height = (g_vog_cfg.req_width * 3 + 2) / 4;
    } else if (g_vog_cfg.req_height > 0 && g_vog_cfg.req_width <= 0) {
        g_vog_cfg.req_width = (g_vog_cfg.req_height * 4 + 1) / 3;
    }

    if (g_vog_cfg.cheats) {
        fprintf(stderr,
            "[Cheats] ENABLED (all toggles start OFF).\n"
            "[Cheats] Hotkeys: F3=HP | F4=MP | F5=Gear | F6=Heal | F7=TP | F8=Arrow | F9=Next | C=FreeCam | F12=HD/Orig | L=PT-BR/EN\n");
    }
    if (g_vog_cfg.debug) {
        fprintf(stderr,
            "[Debug] ENABLED (recovered original dev tools).\n"
            "[Debug] Hotkeys: F11=FPS | M=Wireframe | H=3D Hitboxes/Triggers | B=BBox Editor (J/L/I/K/U/O + RShift + 9) | -/=/0=Speed | R=VCR Record\n");
    }

    vog_core_init();
    vog_fs_init(g_vog_cfg.game_dir);
    vog_input_init();
    vog_font_init();
    vog_gfx_init();
    vog_audio_init();
    vog_scene_init();

    int rc = 0;
    if (g_vog_cfg.selftest) {
        rc = vog_run_selftest();
    } else if (g_vog_cfg.start_level > 0 || (g_vog_cfg.play_demo && g_vog_cfg.play_demo[0])) {
        /* Initialize globals just like __MAIN and launch directly into 3D level N or VCR demo playback */
        __bbRestore(BB_DATA_FILESIZE_CHECKLIST);
        __bbObjStore(&_vg_gameskeleton, __bbObjNew(&_tgameskeleton_type));
        __bbUndimArray(&_agparsedstr); _agparsedstr.scales[0] = 20; __bbDimArray(&_agparsedstr);
        __bbUndimArray(&_aglw_stack); _aglw_stack.scales[0] = 100; __bbDimArray(&_aglw_stack);
        __bbObjStore(&_vg_sound, __bbObjNew(&_tsoundparams_type));
        __bbStrStore(&_vsblitzsysdllnamea101b6, __bbStrConst("blitzsys"));
        __bbStrStore(&_vsblitzsysdllversiona101b6, __bbStrConst("1.05"));
        __bbObjStore(&_vg_interface, __bbObjNew(&_tinterface_type));
        __bbObjStore(&_vg_savegame, __bbObjNew(&_ttsavegame_type));
        __bbStrStore(&_vg_savegamepath, __bbStrConst(""));
        __bbStrStore(&_vg_savegamefilename, __bbStrConst(""));
        __bbStrStore(&_vg_drive_letter, __bbStrConst(""));
        __bbStrStore(&_vg_playername, __bbStrConst("Player"));
        _vg_savegamecurrentslot = 1;
        __bbUndimArray(&_amd5_x); _amd5_x.scales[0] = 0; __bbDimArray(&_amd5_x);
        _vg_fcamheight = 0.8f; _vg_fcamdist = 2.0f;
        __bbObjStore(&_vg_vcr, __bbObjNew(&_tvcr_type));
        _vg_bhwmultitex = 1; _vg_bdither = 1; _vg_mirror = g_vog_cfg.no_mirrors ? 0 : 1; _vg_detail = 1;
        _vg_hq_subtitle = 1; _vg_hq_sound = 1;
        (void)_floadlanguagefile(__bbStrConst("pt-br.lng"));
        (void)_finitializesoundsys(__bbStrConst("sfx\\test.wav"));
        if (g_vog_cfg.play_demo && g_vog_cfg.play_demo[0]) {
            if (_fvcr_play(__bbStrConst(g_vog_cfg.play_demo)) != 0) {
                fprintf(stderr, "[VCR] Playing demo <- %s\n", g_vog_cfg.play_demo);
                _frungame(30, 1, 1, 1);
                _fvcr_stop();
                _ffreegame();
            } else {
                fprintf(stderr, "[VCR] Failed to play demo (missing or invalid VMND v3): %s\n", g_vog_cfg.play_demo);
                rc = 1;
            }
        } else {
            (void)_freadpreferences();
            (void)_fapplypreferences();
            _fcreategame(g_vog_cfg.start_level, 0, 0);
            _frungame(30, 1, 1, 1);
            _fvcr_stop();
            _ffreegame();
        }
    } else {
        __MAIN();
    }

    vog_debug_shutdown();
    vog_movie_shutdown();
    vog_scene_shutdown();
    vog_audio_shutdown();
    vog_gfx_shutdown();
    vog_font_shutdown();
    vog_core_shutdown();
    return rc;
}
