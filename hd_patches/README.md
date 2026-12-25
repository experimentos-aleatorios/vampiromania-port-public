# Keyed-Differential HD Texture & 16:9 Still Patches (`VOGHDP01`)

This directory stores `200` clean-room `.vogpatch` files covering:

- **9 full-screen 16:9 widescreen stills (`1920x1080`)** — main menu, start menu, options, in-game options, history, credits, loading screen, CD-ROM screen, and the story-book frame (`bg_book_640`), keeping all original 4:3 UI hitboxes and overlays pixel-aligned.
- **191 HD 2D UI, ground-cursor & 3D avatar textures** — main-menu hero portraits, HUD icons/bars/portraits, mouse cursor, ground selection ring (`mvtarget.png`) & click anchor (`anchor.png`), popup frames, all menu buttons/save slots/checkboxes/arrows, history thumbnails, credits art/logos, and all 18 3D character/enemy/shield skin textures.

## Copyright & Clean-Room Design

- **No original retail game images** and **no standalone remastered images** are stored or distributed in this repository.
- Each `.vogpatch` file stores only a differential residual relative to a deterministic base prediction built from your own original retail asset, encrypted with a 256-bit SHA-256 CTR stream cipher + HMAC-SHA256 keyed by `SHA-256(original_retail_file_bytes)` and `SHA-256(base_prediction_rgb)`.
- Without your own legal copy of the retail `game/` files, `.vogpatch` files are computationally indistinguishable from random bytes and cannot be decrypted or reconstructed.

## Applying Patches Locally

Requires Python 3.8+ and Pillow (`pip install pillow` or `sudo apt install python3-pil`).

```sh
# 1. Reconstruct all 200 local HD assets into hd_gfx/ (gitignored)
make hd-apply GAME_DIR=/path/to/game

# 2. Verify all 200 patches round-trip and reject mismatched source files
make hd-verify GAME_DIR=/path/to/game

# 3. Check patch & applied status
make hd-status GAME_DIR=/path/to/game

# 4. Run the port (automatically discovers ./hd_gfx and <game_dir>/hd_gfx)
./vog --game-dir /path/to/game --720p          # or --1080p / --fullscreen
./vog --game-dir /path/to/game --720p --no-hd  # disable HD overrides
```

With `--cheats` enabled, press `F12` at any time (menus, story book, or 3D gameplay) to live-swap between HD and original retail textures.
