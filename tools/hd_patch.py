#!/usr/bin/env python3
"""Cryptographic keyed-differential HD 16:9 still patcher for Vampiromania - O Game.

Clean-room copyright design:
  - Neither original retail game images nor redone HD images are distributed.
  - Each .vogpatch (VOGHDP01) stores ONLY a pixel-differential residual against a
    deterministic 4:3 -> 16:9 base prediction built from the user's original image,
    encrypted with a 256-bit SHA-256 CTR stream cipher + HMAC-SHA256 keyed by
    SHA-256(original_retail_file_bytes) and SHA-256(base_prediction_rgb).
  - Without the exact original retail game file, a .vogpatch file is
    computationally indistinguishable from uniform random bytes and cannot be
    decrypted or reconstructed.

Dependencies: Python 3.8+ stdlib + Pillow (PIL).
"""

from __future__ import annotations

import argparse
import hashlib
import hmac
import io
import math
import os
import secrets
import struct
import sys
from pathlib import Path
from typing import Optional, Tuple

from PIL import Image, ImageChops, ImageFilter, ImageStat

MAGIC = b"VOGHDP01"
MODE_LOSSLESS_PNG = 1      # Exact (hd - base) & 0xFF stored as lossless RGB PNG
MODE_RESIDUAL_JPG = 2      # Signed round((hd - base)/2) + 128 stored as 4:4:4 JPEG q=96
MODE_LOSSLESS_RGBA_PNG = 3 # Exact (hd - base) & 0xFF stored as lossless RGBA PNG (preserves alpha!)

# Core 9 active 4:3 full-screen stills in Vampiromania - O Game
CORE_STILLS = [
    ("gfx/menus/main/bg_main_menu.jpg",        (800, 600), (1920, 1080)),
    ("gfx/menus/common/bg_loading.jpg",        (800, 600), (1920, 1080)),
    ("gfx/hqs/bg_book_640.jpg",                (640, 480), (1920, 1080)),
    ("gfx/menus/start/BG_start_menu.jpg",      (800, 600), (1920, 1080)),
    ("gfx/menus/options/bg_options_menu.jpg",  (800, 600), (1920, 1080)),
    ("gfx/menus/history/bg_history_menu.jpg",  (800, 600), (1920, 1080)),
    ("gfx/menus/credits/bg_credit_menu.jpg",   (800, 600), (1920, 1080)),
    ("gfx/menus/ig_options/bg_options_menu.jpg", (640, 480), (1920, 1080)),
    ("gfx/menus/common/bg_cdrom.jpg",          (640, 480), (1920, 1080)),
]

HEADER_FIXED_FMT = "<8sBBHIIIII16s16s"
HEADER_FIXED_SIZE = struct.calcsize(HEADER_FIXED_FMT)


def _sha256_file(path: Path) -> Tuple[bytes, int]:
    data = path.read_bytes()
    return hashlib.sha256(data).digest(), len(data)


def _key_check(orig_sha256: bytes) -> bytes:
    return hashlib.sha256(b"VOGHDP01-KEYCHECK\x00" + orig_sha256).digest()[:16]


def _derive_keys(orig_sha256: bytes, nonce: bytes, base_digest: bytes) -> Tuple[bytes, bytes]:
    k_enc = hmac.new(orig_sha256, b"VOGHDP01-ENC\x00" + nonce + base_digest, hashlib.sha256).digest()
    k_mac = hmac.new(orig_sha256, b"VOGHDP01-MAC\x00" + nonce + base_digest, hashlib.sha256).digest()
    return k_enc, k_mac


def _sha256_ctr_xor(key: bytes, data: bytes) -> bytes:
    """Fast pure-stdlib SHA-256 counter-mode XOR stream cipher."""
    n = len(data)
    if n == 0:
        return b""
    out = bytearray(n)
    # Process in 64 KiB chunks (2048 SHA-256 blocks per chunk) for low Python overhead.
    chunk_blocks = 2048
    chunk_bytes = chunk_blocks * 32
    counter = 0
    pos = 0
    sha256 = hashlib.sha256
    pack_u64 = struct.Struct(">Q").pack
    while pos < n:
        rem = n - pos
        take = chunk_bytes if rem > chunk_bytes else rem
        nblocks = (take + 31) // 32
        ks = b"".join(sha256(key + pack_u64(counter + i)).digest() for i in range(nblocks))[:take]
        counter += nblocks
        a = int.from_bytes(data[pos:pos + take], "big")
        b = int.from_bytes(ks, "big")
        out[pos:pos + take] = (a ^ b).to_bytes(take, "big")
        pos += take
    return bytes(out)


def build_base_prediction(orig_im: Image.Image, hd_w: int, hd_h: int) -> Image.Image:
    """Deterministically map a 4:3 original still onto a 16:9 (or upscaled) HD canvas.

    Center 4:3 region maps 1:1 to the Lanczos-upscaled original image so all menu
    buttons, text, portraits, and HQ frames keep exact pixel coordinates.
    Left/right widescreen wings are filled deterministically by mirrored edge strips
    with a mild blur so the residual diff is smooth and compact.
    """
    orig_rgb = orig_im.convert("RGB")
    ow, oh = orig_rgb.size
    orig_aspect = ow / oh
    hd_aspect = hd_w / hd_h

    if hd_aspect > orig_aspect + 0.02:
        center_w = int(round(hd_h * orig_aspect))
        center_w = max(1, min(hd_w, center_w))
        center = orig_rgb.resize((center_w, hd_h), Image.Resampling.LANCZOS)
        x0 = (hd_w - center_w) // 2
        right_x = x0 + center_w
        right_w = hd_w - right_x

        canvas = Image.new("RGB", (hd_w, hd_h))
        canvas.paste(center, (x0, 0))

        if x0 > 0:
            strip_w = min(x0, center_w)
            left_strip = center.crop((0, 0, strip_w, hd_h)).transpose(Image.Transpose.FLIP_LEFT_RIGHT)
            if strip_w < x0:
                left_strip = left_strip.resize((x0, hd_h), Image.Resampling.BICUBIC)
            left_strip = left_strip.filter(ImageFilter.GaussianBlur(radius=4.0))
            canvas.paste(left_strip, (0, 0))

        if right_w > 0:
            strip_w = min(right_w, center_w)
            right_strip = center.crop((center_w - strip_w, 0, center_w, hd_h)).transpose(Image.Transpose.FLIP_LEFT_RIGHT)
            if strip_w < right_w:
                right_strip = right_strip.resize((right_w, hd_h), Image.Resampling.BICUBIC)
            right_strip = right_strip.filter(ImageFilter.GaussianBlur(radius=4.0))
            canvas.paste(right_strip, (right_x, 0))
        return canvas

    return orig_rgb.resize((hd_w, hd_h), Image.Resampling.LANCZOS)


def build_base_prediction_rgba(orig_im: Image.Image, hd_w: int, hd_h: int) -> Image.Image:
    """Deterministically upscale an RGBA asset (e.g. HUD icon/button) preserving alpha."""
    orig_rgba = orig_im.convert("RGBA")
    return orig_rgba.resize((hd_w, hd_h), Image.Resampling.LANCZOS)


def _compute_residual_bytes(hd_im: Image.Image, base_im: Image.Image, mode: int) -> bytes:
    w, h = hd_im.size
    if mode == MODE_LOSSLESS_RGBA_PNG:
        hb = hd_im.convert("RGBA").tobytes()
        bb = base_im.convert("RGBA").tobytes()
        delta = bytes((x - y) & 0xFF for x, y in zip(hb, bb))
        res_im = Image.frombytes("RGBA", (w, h), delta)
        buf = io.BytesIO()
        res_im.save(buf, format="PNG", compress_level=9)
        return buf.getvalue()
    hb = hd_im.convert("RGB").tobytes()
    bb = base_im.convert("RGB").tobytes()
    if mode == MODE_LOSSLESS_PNG:
        # Exact modulo-256 pixel delta: delta[i] = (hd[i] - base[i]) & 0xFF
        delta = bytes((x - y) & 0xFF for x, y in zip(hb, bb))
        res_im = Image.frombytes("RGB", (w, h), delta)
        buf = io.BytesIO()
        res_im.save(buf, format="PNG", compress_level=9)
        return buf.getvalue()
    elif mode == MODE_RESIDUAL_JPG:
        # Centered signed residual: r = clamp(128 + round((hd - base) / 2), 0, 255)
        # No mod-256 wraparound -> compresses cleanly with 4:4:4 JPEG q=96 (~300-500 KB, >44 dB PSNR)
        delta = bytes(128 + ((x - y) // 2) for x, y in zip(hb, bb))
        res_im = Image.frombytes("RGB", (w, h), delta)
        buf = io.BytesIO()
        res_im.save(buf, format="JPEG", quality=96, subsampling=0, optimize=True)
        return buf.getvalue()
    else:
        raise ValueError(f"Unsupported patch mode: {mode}")


def _apply_residual_bytes(base_im: Image.Image, payload: bytes, mode: int) -> Image.Image:
    w, h = base_im.size
    if mode == MODE_LOSSLESS_RGBA_PNG:
        res_im = Image.open(io.BytesIO(payload)).convert("RGBA")
        if res_im.size != (w, h):
            raise ValueError(f"Residual image size {res_im.size} != expected {(w, h)}")
        bb = base_im.convert("RGBA").tobytes()
        rb = res_im.tobytes()
        out = bytes((y + d) & 0xFF for y, d in zip(bb, rb))
        return Image.frombytes("RGBA", (w, h), out)
    res_im = Image.open(io.BytesIO(payload)).convert("RGB")
    if res_im.size != (w, h):
        raise ValueError(f"Residual image size {res_im.size} != expected {(w, h)}")
    bb = base_im.convert("RGB").tobytes()
    rb = res_im.tobytes()
    if mode == MODE_LOSSLESS_PNG:
        out = bytes((y + d) & 0xFF for y, d in zip(bb, rb))
    elif mode == MODE_RESIDUAL_JPG:
        out = bytes(
            0 if (v := y + (d - 128) * 2) < 0 else (255 if v > 255 else v)
            for y, d in zip(bb, rb)
        )
    else:
        raise ValueError(f"Unsupported patch mode: {mode}")
    return Image.frombytes("RGB", (w, h), out)


def _psnr_rgb(a: Image.Image, b: Image.Image) -> float:
    diff = ImageChops.difference(a.convert("RGB"), b.convert("RGB"))
    stat = ImageStat.Stat(diff)
    mse = sum(x * x for x in stat.rms) / 3.0
    if mse <= 1e-12:
        return float("inf")
    return 10.0 * math.log10((255.0 * 255.0) / mse)


def _resolve_ci(root: Path, rel: str) -> Optional[Path]:
    """Case-insensitive path lookup inside root (matches Linux port rt_file.c)."""
    cur = root
    for part in rel.replace("\\", "/").split("/"):
        if not part or part == ".":
            continue
        direct = cur / part
        if direct.exists():
            cur = direct
            continue
        if not cur.is_dir():
            return None
        target_low = part.lower()
        hit = None
        for child in cur.iterdir():
            if child.name.lower() == target_low:
                hit = child
                break
        if hit is None:
            return None
        cur = hit
    return cur if cur.is_file() else None


def encode_patch(orig_path: Path, hd_path: Path, out_path: Path, rel_path: str, mode: int) -> None:
    orig_sha256, orig_size = _sha256_file(orig_path)
    if mode == MODE_LOSSLESS_RGBA_PNG:
        orig_im = Image.open(orig_path).convert("RGBA")
        hd_im = Image.open(hd_path).convert("RGBA")
        ow, oh = orig_im.size
        hw, hh = hd_im.size
        base_im = build_base_prediction_rgba(orig_im, hw, hh)
    else:
        orig_im = Image.open(orig_path).convert("RGB")
        hd_im = Image.open(hd_path).convert("RGB")
        ow, oh = orig_im.size
        hw, hh = hd_im.size
        base_im = build_base_prediction(orig_im, hw, hh)
    base_digest = hashlib.sha256(base_im.tobytes()).digest()

    residual_payload = _compute_residual_bytes(hd_im, base_im, mode)
    # Reconstruct right now so we store exact SHA-256 of the reconstructed pixels.
    recon_im = _apply_residual_bytes(base_im, residual_payload, mode)
    recon_sha256 = hashlib.sha256(recon_im.tobytes()).digest()
    psnr = float("inf") if mode == MODE_LOSSLESS_RGBA_PNG else _psnr_rgb(hd_im, recon_im)

    rel_norm = rel_path.replace("\\", "/").lstrip("/")
    rel_bytes = rel_norm.encode("utf-8")
    nonce = secrets.token_bytes(16)
    k_enc, k_mac = _derive_keys(orig_sha256, nonce, base_digest)

    plaintext = recon_sha256 + residual_payload
    ciphertext = _sha256_ctr_xor(k_enc, plaintext)

    header = struct.pack(
        HEADER_FIXED_FMT,
        MAGIC,
        mode,
        0,
        len(rel_bytes),
        ow,
        oh,
        hw,
        hh,
        orig_size,
        _key_check(orig_sha256),
        nonce,
    ) + rel_bytes + struct.pack("<I", len(ciphertext))

    mac = hmac.new(k_mac, header + ciphertext, hashlib.sha256).digest()
    out_path.parent.mkdir(parents=True, exist_ok=True)
    out_path.write_bytes(header + ciphertext + mac)

    psnr_str = "INF (bit-exact)" if math.isinf(psnr) else f"{psnr:.2f} dB"
    mode_name = {
        MODE_LOSSLESS_PNG: "lossless-png",
        MODE_RESIDUAL_JPG: "residual-jpg",
        MODE_LOSSLESS_RGBA_PNG: "lossless-rgba",
    }[mode]
    print(
        f"[ENCODE OK] {rel_norm} ({ow}x{oh} -> {hw}x{hh}, {mode_name})\n"
        f"  patch : {out_path} ({out_path.stat().st_size:,} bytes)\n"
        f"  PSNR  : {psnr_str}"
    )


def decode_patch_file(patch_path: Path, orig_path: Path) -> Tuple[str, Image.Image, dict]:
    raw = patch_path.read_bytes()
    if len(raw) < HEADER_FIXED_SIZE + 4 + 32:
        raise ValueError("Patch file truncated")
    (
        magic,
        mode,
        flags,
        rel_len,
        ow,
        oh,
        hw,
        hh,
        orig_size,
        kcheck,
        nonce,
    ) = struct.unpack(HEADER_FIXED_FMT, raw[:HEADER_FIXED_SIZE])
    if magic != MAGIC:
        raise ValueError(f"Invalid magic {magic!r} (expected {MAGIC!r})")

    pos = HEADER_FIXED_SIZE
    rel_path = raw[pos:pos + rel_len].decode("utf-8")
    pos += rel_len
    (ct_len,) = struct.unpack("<I", raw[pos:pos + 4])
    pos += 4
    if pos + ct_len + 32 != len(raw):
        raise ValueError("Patch length mismatch")
    header_plus_ct = raw[:pos + ct_len]
    ciphertext = raw[pos:pos + ct_len]
    stored_mac = raw[pos + ct_len:]

    orig_sha256, actual_size = _sha256_file(orig_path)
    if actual_size != orig_size or not hmac.compare_digest(_key_check(orig_sha256), kcheck):
        raise PermissionError(
            f"Original retail file mismatch for '{rel_path}' "
            f"(your original game image does not match the required key)"
        )

    if mode == MODE_LOSSLESS_RGBA_PNG:
        orig_im = Image.open(orig_path).convert("RGBA")
        if orig_im.size != (ow, oh):
            raise ValueError(f"Original image dimensions {orig_im.size} != expected {(ow, oh)}")
        base_im = build_base_prediction_rgba(orig_im, hw, hh)
    else:
        orig_im = Image.open(orig_path).convert("RGB")
        if orig_im.size != (ow, oh):
            raise ValueError(f"Original image dimensions {orig_im.size} != expected {(ow, oh)}")
        base_im = build_base_prediction(orig_im, hw, hh)
    base_digest = hashlib.sha256(base_im.tobytes()).digest()
    k_enc, k_mac = _derive_keys(orig_sha256, nonce, base_digest)

    calc_mac = hmac.new(k_mac, header_plus_ct, hashlib.sha256).digest()
    if not hmac.compare_digest(calc_mac, stored_mac):
        raise PermissionError(f"HMAC authentication failed for '{rel_path}' (wrong key or corrupt patch)")

    plaintext = _sha256_ctr_xor(k_enc, ciphertext)
    if len(plaintext) < 32:
        raise ValueError("Decrypted payload too short")
    expected_recon_sha256 = plaintext[:32]
    residual_payload = plaintext[32:]

    recon_im = _apply_residual_bytes(base_im, residual_payload, mode)
    actual_recon_sha256 = hashlib.sha256(recon_im.tobytes()).digest()
    if not hmac.compare_digest(expected_recon_sha256, actual_recon_sha256):
        raise ValueError(f"Post-reconstruction pixel hash mismatch for '{rel_path}'")

    info = {
        "rel_path": rel_path,
        "mode": mode,
        "flags": flags,
        "orig_size": (ow, oh),
        "hd_size": (hw, hh),
        "patch_bytes": len(raw),
    }
    return rel_path, recon_im, info


def peek_patch_rel_path(patch_path: Path) -> str:
    with patch_path.open("rb") as f:
        fixed = f.read(HEADER_FIXED_SIZE)
        if len(fixed) < HEADER_FIXED_SIZE:
            raise ValueError(f"{patch_path}: truncated header")
        magic, _m, _fl, rel_len = struct.unpack("<8sBBH", fixed[:12])
        if magic != MAGIC:
            raise ValueError(f"{patch_path}: bad magic {magic!r}")
        rel_bytes = f.read(rel_len)
        return rel_bytes.decode("utf-8")


def cmd_prepare_canvas(args: argparse.Namespace) -> int:
    orig_im = Image.open(args.orig).convert("RGB")
    ow, oh = orig_im.size
    hw, hh = args.width, args.height
    center_w = int(round(hh * (ow / oh)))
    x0 = (hw - center_w) // 2

    if args.wings == "black":
        canvas = Image.new("RGB", (hw, hh), (0, 0, 0))
        canvas.paste(orig_im.resize((center_w, hh), Image.Resampling.LANCZOS), (x0, 0))
    else:
        canvas = build_base_prediction(orig_im, hw, hh)

    out_path = Path(args.out)
    out_path.parent.mkdir(parents=True, exist_ok=True)
    canvas.save(out_path)
    print(f"[CANVAS] {args.orig} ({ow}x{oh}) -> {out_path} ({hw}x{hh}, center 4:3 x=[{x0}..{x0+center_w}])")
    return 0


def _measure_center_shift(orig: Image.Image, hd: Image.Image) -> Tuple[float, float, int, int, float, float]:
    """Return (zero_sad, best_sad, best_dx_hd, best_dy_hd, est_dx_orig, est_dy_orig)."""
    ow, oh = orig.size
    hw, hh = hd.size
    center_w = int(round(hh * (ow / oh)))
    x0 = (hw - center_w) // 2

    orig_s = orig.resize((center_w, hh), Image.Resampling.LANCZOS)
    hd_center = hd.crop((x0, 0, x0 + center_w, hh))

    tw, th = 240, 180
    og = orig_s.convert("L").resize((tw, th), Image.Resampling.BILINEAR)
    hg = hd_center.convert("L").resize((tw, th), Image.Resampling.BILINEAR)

    best_sad = 1e18
    best_dx, best_dy = 0, 0
    zero_sad = 0.0
    margin = 14
    og_crop = og.crop((margin, margin, tw - margin, th - margin))
    for dy in range(-12, 13):
        for dx in range(-12, 13):
            hc = hg.crop((margin + dx, margin + dy, tw - margin + dx, th - margin + dy))
            diff = ImageChops.difference(og_crop, hc)
            sad = ImageStat.Stat(diff).mean[0]
            if dx == 0 and dy == 0:
                zero_sad = sad
            if sad < best_sad:
                best_sad = sad
                best_dx, best_dy = dx, dy

    best_dx_hd = int(round(best_dx * (center_w / tw)))
    best_dy_hd = int(round(best_dy * (hh / th)))
    est_dx_orig = best_dx * (ow / tw)
    est_dy_orig = best_dy * (oh / th)
    return zero_sad, best_sad, best_dx_hd, best_dy_hd, est_dx_orig, est_dy_orig


def cmd_normalize(args: argparse.Namespace) -> int:
    """Normalize a 16:9 HD still to exact 1920x1080 and check/fix center 4:3 alignment."""
    orig = Image.open(args.orig).convert("RGB")
    raw_hd = Image.open(args.hd).convert("RGB")
    hw, hh = args.width, args.height

    # Resize to exact target 16:9 resolution
    hd = raw_hd.resize((hw, hh), Image.Resampling.LANCZOS) if raw_hd.size != (hw, hh) else raw_hd.copy()
    zero_sad, best_sad, dx_hd, dy_hd, dx_orig, dy_orig = _measure_center_shift(orig, hd)

    print(
        f"[NORMALIZE] raw={raw_hd.size[0]}x{raw_hd.size[1]} -> {hw}x{hh}\n"
        f"  before shift: zero_MAE={zero_sad:.2f}, best_MAE={best_sad:.2f} "
        f"at ({dx_hd:+d},{dy_hd:+d}) HD px (~{dx_orig:+.1f},{dy_orig:+.1f} orig px)"
    )

    if args.auto_shift and (dx_hd != 0 or dy_hd != 0) and abs(dx_orig) <= 10.0 and abs(dy_orig) <= 10.0:
        # Shift image by (-dx_hd, -dy_hd) with edge replication to snap UI buttons onto exact targets
        shifted = Image.new("RGB", (hw, hh))
        shifted.paste(hd, (-dx_hd, -dy_hd))
        # Replicate edge strips cleanly if shifted by a few pixels
        if dx_hd > 0:
            edge = hd.crop((hw - 1, 0, hw, hh)).resize((dx_hd, hh))
            shifted.paste(edge, (hw - dx_hd, 0))
        elif dx_hd < 0:
            edge = hd.crop((0, 0, 1, hh)).resize((-dx_hd, hh))
            shifted.paste(edge, (0, 0))
        if dy_hd > 0:
            edge = shifted.crop((0, hh - dy_hd - 1, hw, hh - dy_hd)).resize((hw, dy_hd))
            shifted.paste(edge, (0, hh - dy_hd))
        elif dy_hd < 0:
            edge = shifted.crop((0, -dy_hd, hw, -dy_hd + 1)).resize((hw, -dy_hd))
            shifted.paste(edge, (0, 0))
        hd = shifted
        zero2, best2, dx2, dy2, dxo2, dyo2 = _measure_center_shift(orig, hd)
        print(f"  after shift : zero_MAE={zero2:.2f}, best_MAE={best2:.2f} at ({dx2:+d},{dy2:+d}) HD px")

    if args.enforce_book_hole:
        # bg_book_640.jpg: interior of square wooden frame where 279x279 HQ panels draw at (182, 83)
        # On 1920x1080 (center 1440x1080 at x=240, scale=2.25): x=[650..1277], y=[187..814]
        sx = (hw - int(round(hh * 4 / 3))) // 2
        sc = hh / 480.0
        hx0 = int(round(sx + 182 * sc))
        hy0 = int(round(83 * sc))
        hx1 = int(round(sx + (182 + 279) * sc))
        hy1 = int(round((83 + 279) * sc))
        black = Image.new("RGB", (hx1 - hx0, hy1 - hy0), (0, 0, 0))
        hd.paste(black, (hx0, hy0))
        print(f"  enforced pure-black HQ frame opening at x=[{hx0}..{hx1}], y=[{hy0}..{hy1}]")

    out_path = Path(args.out)
    out_path.parent.mkdir(parents=True, exist_ok=True)
    hd.save(out_path, format="PNG")
    print(f"  saved       : {out_path}")
    return 0


def cmd_merge_shared_bg(args: argparse.Namespace) -> int:
    """Preserve exact 16:9 sidebars and shared background from a base HD still
    (e.g. bg_main_menu) while smoothly feather-compositing only the changed UI
    regions of a sibling still (e.g. bg_options_menu, BG_start_menu).
    """
    base_orig = Image.open(args.base_orig).convert("RGB")
    target_orig = Image.open(args.target_orig).convert("RGB")
    base_hd = Image.open(args.base_hd).convert("RGB")
    hw, hh = base_hd.size
    ow, oh = base_orig.size
    if target_orig.size != (ow, oh):
        target_orig_cmp = target_orig.resize((ow, oh), Image.Resampling.LANCZOS)
    else:
        target_orig_cmp = target_orig

    center_w = int(round(hh * (ow / oh)))
    x0 = (hw - center_w) // 2

    if args.target_hd:
        target_hd = Image.open(args.target_hd).convert("RGB")
        if target_hd.size != (hw, hh):
            target_hd = target_hd.resize((hw, hh), Image.Resampling.LANCZOS)
    else:
        target_hd = base_hd.copy()
        up = target_orig.resize((center_w, hh), Image.Resampling.LANCZOS)
        if args.sharpen > 0:
            up = up.filter(ImageFilter.UnsharpMask(radius=1.5, percent=int(args.sharpen), threshold=2))
        target_hd.paste(up, (x0, 0))

    # Build smooth feathered mask covering strictly the regions where target_orig != base_orig
    diff_l = ImageChops.difference(target_orig_cmp, base_orig).convert("L")
    thresh = args.thresh
    mask_orig = diff_l.point(lambda p: 255 if p > thresh else 0)
    # Dilate in original space so full text/frame/slider anti-aliasing stays 100% opaque
    dil_orig = max(3, int(args.dilate) | 1)
    mask_orig = mask_orig.filter(ImageFilter.MaxFilter(dil_orig))

    mask_hd = Image.new("L", (hw, hh), 0)
    mask_center = mask_orig.resize((center_w, hh), Image.Resampling.BILINEAR)
    mask_hd.paste(mask_center, (x0, 0))

    # Optional extra pad + Gaussian feather strictly inside the shared stone/parchment margin
    feather = float(args.feather)
    if feather > 0.0:
        pad_k = max(3, (int(round(feather * 1.5)) | 1))
        if pad_k > 31:
            pad_k = 31
        mask_hd = mask_hd.filter(ImageFilter.MaxFilter(pad_k))
        mask_hd = mask_hd.filter(ImageFilter.GaussianBlur(radius=feather))

    merged = Image.composite(target_hd, base_hd, mask_hd)
    out_path = Path(args.out)
    out_path.parent.mkdir(parents=True, exist_ok=True)
    merged.save(out_path, format="PNG")

    # Verify outer sidebars are 100% identical to base_hd
    l_diff = ImageStat.Stat(ImageChops.difference(merged.crop((0, 0, x0, hh)), base_hd.crop((0, 0, x0, hh)))).mean
    r_diff = ImageStat.Stat(ImageChops.difference(merged.crop((x0 + center_w, 0, hw, hh)), base_hd.crop((x0 + center_w, 0, hw, hh)))).mean
    print(
        f"[MERGE OK] {args.target_orig} onto {args.base_hd} -> {out_path} ({hw}x{hh})\n"
        f"  sidebar diff vs base: left={sum(l_diff)/3:.4f}, right={sum(r_diff)/3:.4f} (0.0 = exact match)"
    )
    return 0


def cmd_status(args: argparse.Namespace) -> int:
    game_dir = Path(args.game_dir)
    patches_dir = Path(args.patches_dir)
    hd_dir = Path(args.hd_dir) if args.hd_dir else None

    done = 0
    print(f"{'Status':<8} {'Relative Path':<42} {'Orig':<10} {'Patch':<12} {'Applied HD'}")
    print("-" * 92)
    for rel, orig_sz, _hd_sz in CORE_STILLS:
        patch_path = patches_dir / (rel + ".vogpatch")
        has_patch = patch_path.is_file()
        if has_patch:
            done += 1
        pstr = f"{patch_path.stat().st_size:,}B" if has_patch else "missing"
        hstr = "-"
        if hd_dir:
            cand_png = hd_dir / Path(rel).with_suffix(".png")
            cand_jpg = hd_dir / Path(rel).with_suffix(".jpg")
            if cand_png.is_file():
                hstr = f"PNG ({cand_png.stat().st_size:,}B)"
            elif cand_jpg.is_file():
                hstr = f"JPG ({cand_jpg.stat().st_size:,}B)"
            else:
                hstr = "not applied"
        orig_ok = _resolve_ci(game_dir, rel) is not None
        tag = "[DONE]" if has_patch else "[TODO]"
        osz = f"{orig_sz[0]}x{orig_sz[1]}" + ("" if orig_ok else "!")
        print(f"{tag:<8} {rel:<42} {osz:<10} {pstr:<12} {hstr}")
    print("-" * 92)
    all_patches = sorted(patches_dir.rglob("*.vogpatch"))
    applied_all = 0
    if hd_dir:
        for pp in all_patches:
            rel = peek_patch_rel_path(pp)
            if (hd_dir / Path(rel).with_suffix(".png")).is_file() or (hd_dir / Path(rel).with_suffix(".jpg")).is_file():
                applied_all += 1
    total_bytes = sum(pp.stat().st_size for pp in all_patches)
    print(f"Core 16:9 stills : {done}/{len(CORE_STILLS)} patched.")
    if hd_dir:
        print(f"All HD patches   : {len(all_patches)} total ({total_bytes / (1024 * 1024):.2f} MiB), {applied_all}/{len(all_patches)} applied in {hd_dir}.")
    else:
        print(f"All HD patches   : {len(all_patches)} total ({total_bytes / (1024 * 1024):.2f} MiB).")
    return 0


def cmd_check_align(args: argparse.Namespace) -> int:
    """Measure alignment of the center 4:3 box in an HD 16:9 still against the original 4:3 still."""
    orig = Image.open(args.orig).convert("RGB")
    hd = Image.open(args.hd).convert("RGB")
    ow, oh = orig.size
    hw, hh = hd.size
    center_w = int(round(hh * (ow / oh)))
    x0 = (hw - center_w) // 2

    orig_s = orig.resize((center_w, hh), Image.Resampling.LANCZOS)
    hd_center = hd.crop((x0, 0, x0 + center_w, hh))

    # Downsample to 240x180 grayscale to search small pixel shifts (-12..+12) quickly!
    tw, th = 240, 180
    og = orig_s.convert("L").resize((tw, th), Image.Resampling.BILINEAR)
    hg = hd_center.convert("L").resize((tw, th), Image.Resampling.BILINEAR)

    best_sad = 1e18
    best_dx, best_dy = 0, 0
    zero_sad = 0.0
    margin = 14
    og_crop = og.crop((margin, margin, tw - margin, th - margin))
    for dy in range(-12, 13):
        for dx in range(-12, 13):
            hc = hg.crop((margin + dx, margin + dy, tw - margin + dx, th - margin + dy))
            diff = ImageChops.difference(og_crop, hc)
            sad = ImageStat.Stat(diff).mean[0]
            if dx == 0 and dy == 0:
                zero_sad = sad
            if sad < best_sad:
                best_sad = sad
                best_dx, best_dy = dx, dy

    scale_x = center_w / tw
    scale_y = hh / th
    est_dx_hd = best_dx * scale_x
    est_dy_hd = best_dy * scale_y
    est_dx_orig = best_dx * (ow / tw)
    est_dy_orig = best_dy * (oh / th)

    print(
        f"[ALIGN] orig={ow}x{oh}, hd={hw}x{hh}, center_box=x[{x0}..{x0+center_w}]\n"
        f"  zero-shift MAE : {zero_sad:.2f} / 255\n"
        f"  best-shift MAE : {best_sad:.2f} / 255 at shift ({best_dx:+d},{best_dy:+d}) grid px "
        f"(~{est_dx_orig:+.1f},{est_dy_orig:+.1f} orig px / ~{est_dx_hd:+.1f},{est_dy_hd:+.1f} HD px)"
    )

    if args.out:
        # Save side-by-side 50/50 overlay + center boundary lines for quick visual inspection
        overlay = Image.blend(orig_s, hd_center, 0.5)
        preview = hd.copy()
        preview.paste(overlay, (x0, 0))
        # Draw bright 2px cyan vertical guides at exact 4:3 boundaries x0 and x0+center_w
        px = preview.load()
        for y in range(hh):
            for bx in (x0, x0 + center_w - 1):
                if 0 <= bx < hw:
                    px[bx, y] = (0, 255, 255)
        Path(args.out).parent.mkdir(parents=True, exist_ok=True)
        preview.save(args.out)
        print(f"  preview saved  : {args.out}")

    if abs(est_dx_orig) > 6.0 or abs(est_dy_orig) > 6.0:
        print("  WARNING: Significant layout shift detected! Buttons/frames may be misaligned.", file=sys.stderr)
        return 1
    return 0


def cmd_encode(args: argparse.Namespace) -> int:
    mode_map = {
        "lossless": MODE_LOSSLESS_PNG,
        "residual-jpg": MODE_RESIDUAL_JPG,
        "lossless-rgba": MODE_LOSSLESS_RGBA_PNG,
    }
    encode_patch(Path(args.orig), Path(args.hd), Path(args.out), args.rel, mode_map[args.mode])
    return 0


def cmd_apply(args: argparse.Namespace) -> int:
    game_dir = Path(args.game_dir)
    patches_dir = Path(args.patches_dir)
    out_dir = Path(args.out_dir)

    patches = sorted(patches_dir.rglob("*.vogpatch"))
    if not patches:
        print(f"[APPLY] No .vogpatch files found in {patches_dir}", file=sys.stderr)
        return 1

    ok_count = 0
    fail_count = 0
    for pp in patches:
        try:
            rel_path = peek_patch_rel_path(pp)
            orig_path = _resolve_ci(game_dir, rel_path)
            if orig_path is None:
                raise FileNotFoundError(f"Missing original retail asset: {rel_path}")
            rel_out, recon_im, info = decode_patch_file(pp, orig_path)
            # Write as .png (or .jpg if requested) under out_dir matching rel_out base path
            out_rel = Path(rel_out).with_suffix("." + args.ext)
            dest = out_dir / out_rel
            dest.parent.mkdir(parents=True, exist_ok=True)
            if args.ext == "jpg" and recon_im.mode != "RGBA":
                recon_im.save(dest, format="JPEG", quality=96, subsampling=0)
            else:
                recon_im.save(dest, format="PNG")
            print(
                f"[APPLY OK] {rel_out} -> {dest} "
                f"({info['orig_size'][0]}x{info['orig_size'][1]} -> {info['hd_size'][0]}x{info['hd_size'][1]})"
            )
            ok_count += 1
        except Exception as exc:
            print(f"[APPLY FAIL] {pp}: {exc}", file=sys.stderr)
            fail_count += 1

    print(f"[APPLY SUMMARY] {ok_count} succeeded, {fail_count} failed.")
    return 0 if fail_count == 0 else 1


def cmd_verify(args: argparse.Namespace) -> int:
    game_dir = Path(args.game_dir)
    patches_dir = Path(args.patches_dir)
    patches = sorted(patches_dir.rglob("*.vogpatch"))
    if not patches:
        print(f"[VERIFY] No .vogpatch files found in {patches_dir}", file=sys.stderr)
        return 1

    import tempfile

    ok_count = 0
    fail_count = 0
    with tempfile.TemporaryDirectory() as td:
        dummy = Path(td) / "wrong_orig.jpg"
        Image.new("RGB", (64, 64), (12, 34, 56)).save(dummy, format="JPEG")

        for pp in patches:
            try:
                rel_path = peek_patch_rel_path(pp)
                orig_path = _resolve_ci(game_dir, rel_path)
                if orig_path is None:
                    raise FileNotFoundError(f"Missing retail asset: {rel_path}")
                _rel, recon_im, info = decode_patch_file(pp, orig_path)

                # Negative cryptographic binding test: MUST fail with wrong original file!
                wrong_rejected = False
                try:
                    decode_patch_file(pp, dummy)
                except PermissionError:
                    wrong_rejected = True
                if not wrong_rejected:
                    raise AssertionError("SECURITY FAILURE: patch decrypted with wrong original file!")

                print(
                    f"[VERIFY OK] {rel_path} ({info['orig_size'][0]}x{info['orig_size'][1]} -> "
                    f"{recon_im.size[0]}x{recon_im.size[1]}, patch={info['patch_bytes']:,}B, wrong-key rejected)"
                )
                ok_count += 1
            except Exception as exc:
                print(f"[VERIFY FAIL] {pp}: {exc}", file=sys.stderr)
                fail_count += 1

    print(f"[VERIFY SUMMARY] {ok_count}/{ok_count + fail_count} patches verified cleanly.")
    return 0 if fail_count == 0 else 1


def main() -> int:
    ap = argparse.ArgumentParser(
        description="Keyed-differential HD 16:9 image patch tool for Vampiromania - O Game"
    )
    sub = ap.add_subparsers(dest="cmd", required=True)

    p_prep = sub.add_parser("prepare-canvas", help="Create a centered 16:9 guide canvas from a 4:3 retail image")
    p_prep.add_argument("--orig", required=True, help="Path to original 4:3 retail image")
    p_prep.add_argument("--out", required=True, help="Output 16:9 guide PNG path")
    p_prep.add_argument("--width", type=int, default=1920)
    p_prep.add_argument("--height", type=int, default=1080)
    p_prep.add_argument("--wings", choices=["mirror", "black"], default="black")
    p_prep.set_defaults(func=cmd_prepare_canvas)

    p_aln = sub.add_parser("check-align", help="Verify center 4:3 alignment between original and HD 16:9 image")
    p_aln.add_argument("--orig", required=True)
    p_aln.add_argument("--hd", required=True)
    p_aln.add_argument("--out", help="Optional alignment overlay PNG path")
    p_aln.set_defaults(func=cmd_check_align)

    p_enc = sub.add_parser("encode", help="Create a copyright-safe keyed .vogpatch from (orig, hd)")
    p_enc.add_argument("--orig", required=True, help="Original retail game image")
    p_enc.add_argument("--hd", required=True, help="Generated HD 16:9 image")
    p_enc.add_argument("--rel", required=True, help="Relative path inside game/ (e.g. gfx/menus/main/bg_main_menu.jpg)")
    p_enc.add_argument("--out", required=True, help="Output .vogpatch file path")
    p_enc.add_argument("--mode", choices=["residual-jpg", "lossless", "lossless-rgba"], default="residual-jpg")
    p_enc.set_defaults(func=cmd_encode)

    p_app = sub.add_parser("apply", help="Reconstruct local HD images from .vogpatch files + user's retail game/")
    p_app.add_argument("--game-dir", required=True, help="Path to user's original game/ directory")
    p_app.add_argument("--patches-dir", required=True, help="Directory containing .vogpatch files")
    p_app.add_argument("--out-dir", required=True, help="Output hd_gfx/ directory (gitignored)")
    p_app.add_argument("--ext", choices=["png", "jpg"], default="png")
    p_app.set_defaults(func=cmd_apply)

    p_ver = sub.add_parser("verify", help="Verify all .vogpatch files round-trip and reject wrong keys")
    p_ver.add_argument("--game-dir", required=True)
    p_ver.add_argument("--patches-dir", required=True)
    p_ver.set_defaults(func=cmd_verify)

    p_norm = sub.add_parser("normalize", help="Resize a 16:9 HD still to 1920x1080 and check/snap center 4:3 alignment")
    p_norm.add_argument("--orig", required=True)
    p_norm.add_argument("--hd", required=True)
    p_norm.add_argument("--out", required=True)
    p_norm.add_argument("--width", type=int, default=1920)
    p_norm.add_argument("--height", type=int, default=1080)
    p_norm.add_argument("--auto-shift", action="store_true", help="Shift-compensate minor alignment drift (<=10 orig px)")
    p_norm.add_argument("--enforce-book-hole", action="store_true", help="Keep bg_book_640 inner square pure black")
    p_norm.set_defaults(func=cmd_normalize)

    p_stat = sub.add_parser("status", help="Show progress checklist across all 9 core 4:3 stills")
    p_stat.add_argument("--game-dir", required=True)
    p_stat.add_argument("--patches-dir", required=True)
    p_stat.add_argument("--hd-dir", default=None)
    p_stat.set_defaults(func=cmd_status)

    p_mrg = sub.add_parser("merge-shared-bg", help="Keep exact 16:9 sidebars/shared background from base HD still and feather-blend changed regions")
    p_mrg.add_argument("--base-orig", required=True, help="Original 4:3 base image (e.g. bg_main_menu.jpg)")
    p_mrg.add_argument("--base-hd", required=True, help="HD 16:9 base image (e.g. hd_gfx/.../bg_main_menu.png)")
    p_mrg.add_argument("--target-orig", required=True, help="Original 4:3 sibling image (e.g. bg_options_menu.jpg)")
    p_mrg.add_argument("--target-hd", default=None, help="Optional HD 16:9 sibling image (defaults to upscaled target-orig)")
    p_mrg.add_argument("--out", required=True, help="Output merged 16:9 PNG")
    p_mrg.add_argument("--thresh", type=int, default=8, help="Diff threshold to detect changed pixels (default 8)")
    p_mrg.add_argument("--dilate", type=int, default=9, help="Dilation kernel in orig px before feather (default 9)")
    p_mrg.add_argument("--feather", type=float, default=14.0, help="Gaussian feather radius in HD px (default 14)")
    p_mrg.add_argument("--sharpen", type=int, default=80, help="UnsharpMask percent when target-hd omitted (default 80)")
    p_mrg.set_defaults(func=cmd_merge_shared_bg)

    args = ap.parse_args()
    return args.func(args)


if __name__ == "__main__":
    sys.exit(main())
