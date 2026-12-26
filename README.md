# Vampiromania - O Game (Native 64-bit Linux Port)

Native 64-bit Linux port of ***Vampiromania - O Game*** (PC, 2002, Green Land Studios / Brasoft Studios), built with SDL2, SDL2_mixer, and an OpenGL 2.1 Compatibility Profile renderer compiling directly against the unmodified lifted C11 game modules in [`vampiromania-decomp-public`](https://github.com/experimentos-aleatorios/vampiromania-decomp-public).

> **Playtest Status:** Playtested from start to finish across all 10 stages (opening intro, comic cutscenes, Stage 1 through Count Vlad's throne hall in Stage 9, Stage 10 endgame, and credits) and verified by 26 built-in C11 semantic and regression self-tests (`--selftest`).

---

## About the Game

*Vampiromania - O Game* is a 2002 Brazilian 3D real-time party action-adventure game originally developed in Blitz3D for Windows. You guide three siblings working together to rescue their sister Andreea and confront Count Vlad across 10 atmospheric stages — from a haunted village, hedge maze, subterranean river, and mine shafts to a snowy canyon, cursed cemetery, catacombs, magma bridge puzzle, and castle throne hall:

- **Petru (`1`)** — Fast scout armed with a crossbow to hit switches, enemies, and stained-glass windows.
- **Ecaterina (`2`)** — Spellcaster who channels mana from fountains to fire magic bolts and break enchanted seals.
- **Teodor (`3`)** — Heavy shield-bearer who blocks hazards and deflects enemy projectiles.

Between stages, the story unfolds through voiced Brazilian Portuguese comic-book pages with optional subtitles.

---

## Copyright Notice

This repository contains **no original retail game files, executables, audio, movies, screenshots, or standalone remastered images**. No images from the game are included in this README or repository to respect copyright.

You must supply your own legal retail PC copy of *Vampiromania - O Game* (extracted `game/` directory from your disc/installation; verified retail `vampiromania.iso` SHA-256: `305d43881e7d4cc8f9ac313aab4765512c8aac2a6ad38301a70b72030bbb72f8`).

The optional `hd_patches/` directory stores **only cryptographic keyed-differential patches (`.vogpatch`)**: each patch contains a pixel residual encrypted with a 256-bit SHA-256 CTR stream cipher and HMAC-SHA256 keyed by `SHA-256(original_retail_file_bytes)`. Without your own retail `game/` files, `.vogpatch` files are indistinguishable from random bytes and cannot be decrypted or reconstructed.

---

## Renderer & Compatibility Highlights

- **OpenGL 2.1 Compatibility Profile** with automatic hardware capability probing (works on modern GPUs as well as older/integrated Intel GPUs and software renderers via `--low-spec`).
- **Exact per-pixel linear fog** via a fragment-only GLSL 1.20 shader (matching Direct3D 7 table fog with automatic fixed-function fallback on pre-GL 2.0 GPUs) plus camera-snapped subdivided plane grids.
- **True 16:9 Hor+ widescreen** (`--720p`, `--1080p`, `--16:9`, `--fullscreen`, `Alt+Enter`), static VBOs, NPOT trilinear mipmaps, and high-DPI vector rendering of `Flora.ttf`.
- **Full audio & video:** OGG/WAV and 3D positional audio via SDL2_mixer, plus native Cinepak `.avi` playback.

---

## Prerequisites (Ubuntu / Debian)

```sh
sudo apt install build-essential pkg-config libsdl2-dev libsdl2-mixer-dev libgl-dev zlib1g-dev

# Optional — only required to apply the HD texture patches in hd_patches/:
sudo apt install python3-pil
```

---

## Building

Clone both public repositories side by side and build:

```sh
git clone https://github.com/experimentos-aleatorios/vampiromania-decomp-public.git
git clone https://github.com/experimentos-aleatorios/vampiromania-port-public.git
cd vampiromania-port-public
make -j4
```

You can point the build at custom locations with `DECOMP_DIR=/path/to/vampiromania-decomp-public` and `GAME_DIR=/path/to/game`.

---

## Generating & Running with Remastered HD Textures

The port includes `tools/hd_patch.py` and `201` keyed-differential `.vogpatch` files covering:

- **9 full-screen 16:9 widescreen stills (`1920x1080`)** — main menu, start/save menu, options, in-game options, history, credits, loading screen, CD-ROM prompt, and the comic story-book background (`bg_book_640`), keeping all 4:3 hitboxes and overlays pixel-aligned.
- **191 HD 2D UI, ground-cursor & 3D avatar textures** — main-menu portraits, HUD portraits/bars/icons, mouse cursor, ground selection ring (`mvtarget.png`) & click anchor (`anchor.png`), popup frames, menu buttons, save slots, checkboxes/arrows, history thumbnails, credits art/logos, and all 18 3D character, enemy, and shield textures.
- **1 cryptographic easter-egg overlay (`hd_patches/gfx/bg_book.jpg.vogpatch`)** — keyed to the unused retail `gfx/bg_book.jpg` file, reconstructing the glowing green-aura sorceress graphic for the `shift + / + control!!!` port easter egg below.

To reconstruct all 201 HD textures locally from your own retail `game/` directory:

```sh
# 1. Reconstruct all 201 HD textures into ./hd_gfx/ (gitignored)
make hd-apply GAME_DIR=/path/to/game

# 2. (Optional) Verify every patch round-trips and rejects mismatched source files
make hd-verify GAME_DIR=/path/to/game

# 3. (Optional) Inspect patch & applied status
make hd-status GAME_DIR=/path/to/game
```

Or invoke the tool directly:

```sh
python3 tools/hd_patch.py apply \
  --game-dir /path/to/game \
  --patches-dir hd_patches \
  --out-dir hd_gfx
```

Once generated, `./vog` automatically discovers `./hd_gfx` and `<game_dir>/hd_gfx` at startup (or pass `--hd-dir /custom/path`). Pass `--no-hd` to disable HD overrides, or run with `--cheats` and press **`F12`** at any time (menus, story book, or 3D gameplay) to swap live between HD and original retail textures.

---

## Running & Controls

```sh
./vog --game-dir /path/to/game --720p
./vog --game-dir /path/to/game --1080p --fullscreen
./vog --game-dir /path/to/game --720p --cheats
./vog --game-dir /path/to/game --720p --debug
```

### Standard & Always-On Port Controls

| Key | Action |
|---|---|
| `1` / `2` / `3` | Select Petru, Ecaterina, or Teodor (`Delete` / `End` / `PageDown` also supported) |
| `4` | Select all 3 heroes simultaneously (`Shift+4` also selects all 3) |
| `Shift` + `1`/`2`/`3` or portrait click | Toggle multi-selection |
| `Tab` | Cycle to next hero |
| Left Click / Right Click | Walk/interact / Character special ability |
| `Space` | Jump |
| Arrow keys / screen edge | Rotate camera (`A`/`Z` zoom, `S`/`X` height) |
| `Alt+Enter` | Toggle windowed / fullscreen |
| `F1` / `F2` / `F10` | Quick Save State / Quick Load State (supports cross-level restore) / Cycle slot (`1..5`) |
| `L` | Switch port overlay tips between Brazilian Portuguese (`PT-BR`) and English (`EN`) |

---

## Optional Modes

### Cheats, Objective Arrow & Free-Flying Camera (`--cheats`)

All cheat toggles start **OFF** until manually activated in-game:

| Key | Mode / Action |
|---|---|
| `F3` | Toggle **Infinite Health & Stamina** (god mode + zero fatigue; lethal pits still kill and respawn) |
| `F4` | Toggle **Infinite Mana** (Ecaterina stays at 100 mana) |
| `F5` | **Give Gear** (Petru's crossbow, Teodor's shield, and puzzle items) |
| `F6` | **Heal & Revive** all heroes and refill mana |
| `F7` | Toggle **Click-to-Teleport** (instantly teleport selected hero(es) to clicked ground) |
| `F8` | Toggle **3D Objective Arrow Mode** (see below) |
| `F9` | **Skip** to the next stage |
| `C` | Toggle **Free-Flying Camera (Fly Cam)** (see below) |
| `F12` | Toggle **HD ↔ Classic** original retail textures live for side-by-side comparison |

#### 3D Objective Arrow Mode (`F8` under `--cheats`)
A Crazy Taxi-style floating 3D guide arrow plus a bilingual (`PT-BR`/`EN`, toggle with `L`) step-by-step stage HUD that dynamically inspects live world state across all 10 stages:

- **Color-coded targets:** Emerald green = exit/destination, golden yellow = weapon/item/crystal/pedestal, cyan = magic door/mana well/lever, orange-red = boss/portal/stained-glass combat target.
- **Corridor & puzzle pathfinding:** Uses 8-connected Dijkstra corridor pathfinding with wall-clearance weighting through the hedge maze (Stage 2) and dungeon catacombs (Stage 7), 3D mine-rail pathfinding on Stage 4, and an exact 12-lever optimal puzzle solver for the magma bridges on Stage 8.

#### Free-Flying Camera / Fly Cam (`C` under `--cheats`)
Detaches the camera from gameplay so you can freely inspect any stage while suspending character input:

- `W` / `A` / `S` / `D` — Fly forward, left, back, right
- `Mouse` — Free look
- `Space` / `E` — Fly up; `Ctrl` / `Q` — Fly down
- `Shift` — Hold for 3× flight speed boost
- `C` or `ESC` — Exit Fly Cam and restore the exact simulation camera seamlessly

### Recovered Developer / Debug Mode (`--debug`)

Restores the original 2002 developer tools still embedded in the lifted retail game code without modifying any decompiled game source:

| Key / Flag | Recovered Tool |
|---|---|
| `F11` | Original FPS / triangle count / video memory overlay (enabled automatically under `--debug`) |
| `M` | Original 3D **Wireframe** rendering toggle |
| `H` | **3D Hitboxes & Triggers** wireframe overlay (triggers, exits, collision spheres & OBBs) |
| `B` | Original interactive **Bounding-Box Editor** (`J`/`L` X, `I`/`K` Y, `U`/`O` Z; hold `Right-Shift` to resize; `9` to log) |
| `-` / `=` / `0` | Game speed control (`0.25x`, `0.5x`, `1.0x`, `2.0x`, `4.0x`; `0` resets to `1.0x`) |
| `R` | Original **VCR Demo Recorder** (`savegame/demo_NNN.vmnd`) |
| `--record <file.vmnd>` / `--play <file.vmnd>` | Record or deterministically replay VCR input demos from the command line |

---

## Original Retail Cheat Codes

The original 2002 game includes **7 hidden text cheat codes** built directly into `_fvcr_startframe()`. During active 3D gameplay on any stage, type a code straight on the keyboard starting with backslash (`\`) — no console to open and no `Enter` key needed (case-insensitive; typos auto-reset the buffer):

| Command | Effect |
|---|---|
| `\soumuitotanga` | Skip immediately to the next stage (stages 1–9) |
| `\mulhersuperpoderosa` | Refill Ecaterina's mana to 100% |
| `\aimeucalo` | Restore selected hero(es) to 100% health |
| `\ajudapapainoel` | Grant Petru's crossbow, Teodor's shield, and all puzzle items to selected hero(es) |
| `\pipocosnaomeafetam` | Enable invulnerability on selected hero(es) |
| `\querotomarpipocos` | Disable invulnerability on selected hero(es) |
| `\jesusmeacuda` | Freeze the screen and play the hidden 62-second Cinepak AVI easter-egg trailer stored on the CD as `setup.glp` (press `ESC` to close and resume) |

> **Tip:** Run **without `--cheats`** when typing codes that contain the letter `c` (such as `\jesusmeacuda`, `\aimeucalo`, or `\pipocosnaomeafetam`), since `--cheats` binds `C` to FreeCam and suspends text input. Do not pass `--skip-movies` if you want to watch `\jesusmeacuda`.

---

## Port Easter Egg: `shift + / + control!!!`

As a nod to the ***O Beijo do Vampiro*** soap opera (**Episode 2, around the 16-minute mark**), where the characters trigger a supernatural takeover while playing *Vampiromania*, this port adds a tribute easter egg:

- **Command:** Press **`shift + / + control!!!`** in strict order (`Shift`, then `/` while holding `Shift`, then `Ctrl` while holding `Shift + /`). Works anytime without `--cheats` or `--debug`, and supports Left/Right `Shift`, US `/`, Brazilian ABNT2 `/`, Numpad `/`, and Left/Right `Ctrl`.
- **Effect:** Immediately freezes the live game frame and cuts audio, plays **5 slow, gentle non-strobe white pulses** that briefly crossfade in the recreated glowing green-energy sorceress graphic over the frozen screen, and locks the display in place — the only way out is pressing **`ESC`** or **`Alt+F4`** to exit the application.
- **Cryptographic asset barrier:** The sorceress graphic is distributed strictly as a keyed-differential patch (`hd_patches/gfx/bg_book.jpg.vogpatch`, diffed and encrypted against the unused retail `gfx/bg_book.jpg`) and unlocked locally when you run `make hd-apply`. If `hd_gfx/` has not been generated yet, a procedural glowing green portal fallback is rendered instead.

---

## Cut Content & Hidden Relics in the Retail Release

Auditing the lifted 2002 executable, `.glw` level data, 3D meshes, scripts, and audio on the retail CD reveals several unused features and curiosities left behind by Green Land Studios:

- **Hidden CD-ROM movie (`setup.glp`):** The 32.8 MB file checked by the disc-presence routine is actually a disguised 62.7-second `320x213` Cinepak AVI trailer for the 2001 film *Jesus Christ Vampire Hunter*, triggered by `\jesusmeacuda`.
- **Cut Stage 8 comic panel (`gfx/hqs/fase08_10.jpg`):** A finished storybook frame showing Petru, Ecaterina, and Teodor running toward a glowing stone doorway that is never referenced by any `story.s*` script.
- **Unfinished Stage 10 script TODO (`story.s10`):** Line 42 still contains the comment `! <<< PICTURE DO BATDEMON!!!`, and the script skips `fase09_10.jpg` directly from `fase09_09.jpg` to `fase09_11.jpg`.
- **Unused high-res storybook frame (`gfx/bg_book.jpg`):** An `800x600` version of `gfx/hqs/bg_book_640.jpg` left unused in `gfx/`.
- **Cut forest hazard & terrain assets:** `gfx/levels/forest/quicksand.b3d`, `gfx/levels/forest/mine.b3d`, and `gfx/levels/forest/highmap_fase2.png` exist on disc without being referenced by any stage.
- **Unused splash helper & heartbeat audio:** An uncalled function `_fshowimage()` loads a fullscreen splash image alongside `sfx/shared/BeatIt.wav` (a 1.85-second heartbeat loop).
- **Silent BatDemon attacks (retail filename typo) & unused SFX:** The executable attempts to load `sfx/batdemon/attack_1.wav` and `attack_2.wav` (two `t`s), whereas the files on disc are named `atack_1.wav` and `atack_2.wav` (one `t`), leaving BatDemon attack/idle cries silent in retail. `sfx/batdemon/flying.wav`, `sfx/spitplant/prepare.wav`, `sfx/teodor/Idle.wav`, and `sfx/shared/bridge_bow.wav` are also unused.
- **Leftover source meshes & billboard foliage:** Unexported `house_01.3DS`–`house_08.3DS`, `moinho.3ds`, `moinho.b3d`, `besta.b3d`, and `sprites/bush1.tga`–`bush4.tga` remain in the `city` and `forest` folders.
- **Planned multiplayer / co-op remnants:** Unused functions `_fgetplayerbyid()` and `_fgetuniqueplayername()`, a linked `player_list` alongside `local_player`, and `host_start=Iniciando jogo...` in `pt-br.lng`.
- **Unused engine tools & exporter quirks:** Beyond the developer BBox editor and `VMND` v3 input VCR recovered by `--debug`, the binary retains an uncalled mesh-flexing module (`_fcreateflex` / `_fflexupdate`), and several prop meshes (`gear.b3d`, `bigminecar.b3d`, `smallminecar.b3d`, `platform.b3d`, `towerbridge.b3d`, `acess2.b3d`) still carry Teodor's full humanoid skeleton inside them from being modeled to scale.
- **Bonus credits postscript:** Waiting until the very end of the credits reveals a tongue-in-cheek extra thank-you block (`"Ah! Espera!!! Tem esse ainda..."`) thanking caffeine, Winamp, *Akira*, the building janitor, and ICQ.

---

## Command-Line Flags Reference

| Flag | Description |
|---|---|
| `--game-dir <path>` | Path to extracted retail `game/` directory (default: `./game`) |
| `--hd-dir <path>` | Custom directory of reconstructed HD textures (auto-detects `./hd_gfx` and `<game_dir>/hd_gfx`) |
| `--no-hd` | Disable HD texture and 16:9 still overrides |
| `--width <px>` / `--height <px>` | Override 3D render resolution |
| `--16:9`, `--widescreen` | Enable 16:9 Hor+ widescreen mode (defaults to `1280x720`) |
| `--aspect <4:3\|16:9>` | Explicitly set aspect ratio |
| `--720p` / `--1080p` | Render at `1280x720` or `1920x1080` (16:9 Hor+) |
| `--windowed` / `--fullscreen` | Start windowed (default) or fullscreen (`Alt+Enter` toggles live) |
| `--cheats` | Enable cheat hotkeys, Objective Arrow (`F8`), Fly Cam (`C`), and live HD/Classic toggle (`F12`) |
| `--debug` | Enable recovered original developer tools (`F11`, `M`, `H`, `B`, `-`/`=`/`0`, `R`) |
| `--record <file>` / `--play <file>` | Record or replay deterministic VCR input demos (`.vmnd`) |
| `--level <1..10>` | Jump directly into stage `1..10`, skipping the main menu |
| `--low-spec` | Compatibility preset for older/low-end GPUs (caps textures to `512px`, disables mirrors) |
| `--max-tex <px>` | Cap uploaded texture dimension (power of two, e.g. `256`, `512`, `1024`) |
| `--no-mirrors` | Disable planar mirror stencil pass |
| `--no-fog` | Disable OpenGL fog |
| `--skip-movies` | Skip intro and cutscene AVI movies |
| `--no-audio` | Disable audio output |
| `--det-clock` | Deterministic virtual millisecond clock |
| `--smoke <frames>` | Headless smoke test for `N` `Flip()` frames |
| `--gl-smoke <frames>` | Real OpenGL 2.1 smoke test for `N` `Flip()` frames |
| `--dump-frame <ppm>` | Save OpenGL framebuffer to a `.ppm` image on smoke exit |
| `--selftest` | Run all 26 built-in lifted-C11 semantic & regression self-tests and exit |
| `--verbose` | Verbose runtime logging |
| `-h`, `--help` | Show CLI usage |
