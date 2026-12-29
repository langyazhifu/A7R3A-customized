#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""Host verification for a7r3_aspect_crop_core.c (freestanding Win32 + PIL).

Builds test_aspect_crop_host.exe without libc (linked only to kernel32.dll, just
like tools/run_sa_host_tests.py, avoiding zig libc cache reads outside workspace)
and verifies JPEG crop geometry, bitstream continuity across 8-row batches,
EXIF orientation handling and EXIF pixel-dimension tag patching.

Usage (from expanded-menu/): python tools/run_aspect_crop_tests.py
"""
import hashlib
import math
import os
import subprocess
import sys
from pathlib import Path

from PIL import Image, ImageChops

ROOT = Path(__file__).resolve().parents[1]
BUILD = ROOT / "build"
OUT_DIR = BUILD / "ar_tests"


def build_exe() -> Path:
    cache_g = BUILD / "zig-cache" / "global"
    cache_l = BUILD / "zig-cache" / "local"
    for d in (OUT_DIR, cache_g, cache_l):
        d.mkdir(parents=True, exist_ok=True)
    exe = OUT_DIR / "test_aspect_crop_host.exe"
    kernel32 = Path(os.environ.get("SystemRoot", r"C:\Windows")) / "System32" / "kernel32.dll"
    cmd = [
        sys.executable, "-m", "ziglang", "cc",
        "-target", "x86_64-windows-gnu", "-O2", "-Wall", "-Wextra",
        "-nostdlib", "-ffreestanding", "-fno-builtin",
        "-fno-stack-protector", "-fno-asynchronous-unwind-tables",
        "-Wl,-e,mainCRTStartup",
        str(ROOT / "local/modules/a7r3_sw_jpeg.c"),
        str(ROOT / "local/modules/a7r3_aspect_crop_core.c"),
        str(ROOT / "tests/test_aspect_crop_host.c"),
        str(kernel32),
        "-o", str(exe),
    ]
    env = dict(os.environ)
    env["ZIG_GLOBAL_CACHE_DIR"] = str(cache_g)
    env["ZIG_LOCAL_CACHE_DIR"] = str(cache_l)
    env["PYTHONIOENCODING"] = "utf-8"
    subprocess.check_call(cmd, cwd=str(ROOT), env=env)
    return exe


def make_test_image(w, h, gray=False):
    sw, sh = max(64, w // 8), max(64, h // 8)
    im = Image.new("RGB", (sw, sh))
    px = im.load()
    band_w = max(1, sw // 16)
    palette = [
        (220, 30, 30), (30, 180, 40), (30, 60, 220), (230, 210, 30),
        (30, 200, 210), (200, 40, 200), (40, 40, 40), (235, 235, 235),
    ]
    for y in range(sh):
        row_col = palette[(y // max(1, sh // 32)) % len(palette)]
        for x in range(sw):
            p = palette[(x // band_w) % len(palette)]
            g = (x * 255) // max(1, sw - 1)
            px[x, y] = (
                (p[0] + row_col[0] + g) // 3,
                (p[1] + row_col[1] + g // 2) // 3,
                (p[2] + row_col[2]) // 3,
            )
    im = im.resize((w, h), Image.NEAREST)
    return im.convert("L") if gray else im


def save_exif_jpeg(im, path, orient, w, h, subsampling=2, progressive=False):
    ex = Image.Exif()
    ex[0x0112] = orient
    ex[0x0100] = w
    ex[0x0101] = h
    ex.get_ifd(0x8769)[0xA002] = w
    ex.get_ifd(0x8769)[0xA003] = h
    im.save(str(path), format="JPEG", quality=94, subsampling=subsampling,
            progressive=progressive, exif=ex)


def mae(a, b):
    hist = ImageChops.difference(a, b).histogram()
    total_px = a.size[0] * a.size[1]
    channels = len(a.getbands())
    s = 0
    for ci in range(channels):
        for v in range(256):
            s += v * hist[ci * 256 + v]
    return s / max(1, total_px * channels)


def main() -> int:
    exe = build_exe()
    env = dict(os.environ)
    env["PYTHONIOENCODING"] = "utf-8"

    unit = subprocess.run([str(exe), "unit"], capture_output=True, text=True, env=env)
    print(unit.stdout.strip())
    if unit.stderr.strip():
        print(unit.stderr.strip())
    if unit.returncode != 0:
        print("Unit test FAILED")
        return 1

    presets = {
        1: (4, 3), 2: (1, 1), 3: (65, 24), 4: (5, 4), 5: (7, 6),
        6: (2, 1), 7: (16, 9), 8: (2.35, 1.0), 9: (math.sqrt(2), 1.0),
    }
    cases = [
        ("full_o1_420", 7952, 5304, 1, 2, [1, 2, 3, 4, 5, 6, 7, 8, 9], False),
        ("full_o6_420", 7952, 5304, 6, 2, [1, 2, 3, 4, 6], False),
        ("full_o8_422", 7952, 5304, 8, 1, [1, 3], False),
        ("nonalign_o3_444", 6013, 4013, 3, 0, [1, 2, 3], False),
        ("gray_o1", 4000, 3000, 1, 0, [1, 3, 6], True),
        ("reencode_src422_q100", 4000, 2667, 1, 1, [2, 3, 8], False),
    ]
    manifest_lines = []
    job_meta = []
    src_hashes = {}
    src_cache = {}

    def add_job(src_path, out_path, rid, quality, tag, expect_rc=0):
        idx = len(job_meta)
        manifest_lines.append(f"{rid} {quality} {src_path.resolve()} {out_path.resolve()}\n")
        job_meta.append((idx, tag, rid, src_path, out_path, expect_rc))

    for ci, (name, w, h, orient, subs, ratios, gray) in enumerate(cases):
        src_path = OUT_DIR / f"case_{ci:02d}_{name}.jpg"
        im = make_test_image(w, h, gray)
        save_exif_jpeg(im, src_path, orient, w, h, subsampling=subs)
        src_hashes[src_path] = hashlib.sha256(src_path.read_bytes()).hexdigest()
        for rid in ratios:
            out_path = OUT_DIR / f"out_{ci:02d}_r{rid:02d}.jpg"
            add_job(src_path, out_path, rid, 95, f"{name} r{rid}")

    # Progressive must fail with -3 (SWJ_ERR_UNSUP)
    p_src = OUT_DIR / "prog_src.jpg"
    make_test_image(1200, 800).save(str(p_src), format="JPEG", quality=90, progressive=True)
    add_job(p_src, OUT_DIR / "prog_out.jpg", 2, 95, "progressive_unsup", expect_rc=-3)
    # ratio_id 0 (OFF) must refuse with -4 (SWJ_ERR_DIM)
    add_job(cases_src0 := OUT_DIR / "case_00_full_o1_420.jpg",
            OUT_DIR / "off_out.jpg", 0, 95, "ratio_off_refused", expect_rc=-4)

    manifest = OUT_DIR / "manifest.txt"
    manifest.write_text("".join(manifest_lines), encoding="ascii")
    r = subprocess.run([str(exe), "batch", str(manifest)], capture_output=True, text=True, env=env)
    if r.stderr.strip():
        print("EXE stderr:", r.stderr)
    if r.returncode != 0:
        print(r.stdout)
        print("Batch runner FAILED rc=", r.returncode)
        return 1

    results = {}
    for line in r.stdout.splitlines():
        if line.startswith("RESULT "):
            _, idx, rc, cw, ch, x0, y0 = line.split()
            results[int(idx)] = (int(rc), int(cw), int(ch), int(x0), int(y0))
        elif line.startswith("BATCH_DONE"):
            print(line)

    passed, failed = 0, 0
    for idx, tag, rid, src_path, out_path, expect_rc in job_meta:
        rc, cw, ch, x0, y0 = results.get(idx, (-9999, 0, 0, 0, 0))
        ok = rc == expect_rc
        detail = f"rc={rc} (expect {expect_rc})"
        if expect_rc == 0 and rc == 0:
            raw = out_path.read_bytes()
            has_eoi = raw[-2:] == b"\xff\xd9"
            oim = Image.open(out_path)
            oim.load()
            ex = oim.getexif()
            ex_o = ex.get(0x0112, 1)
            sub = ex.get_ifd(0x8769)
            xw, xh = sub.get(0xA002), sub.get(0xA003)
            src_im = Image.open(src_path)
            sw, sh = src_im.size
            src_orient = src_im.getexif().get(0x0112, 1)
            src_rgb = src_im.convert("RGB")
            ref = src_rgb.crop((x0, y0, x0 + cw, y0 + ch))
            img_mae = mae(oim.convert("RGB"), ref)
            rw, rh = presets[rid]
            disp_rw, disp_rh = (rh, rw) if src_orient in (5, 6, 7, 8) else (rw, rh)
            ratio_err = abs((cw / ch) / (disp_rw / disp_rh) - 1.0)
            ok = (
                has_eoi
                and oim.size == (cw, ch)
                and cw % 16 == 0 and ch % 8 == 0
                and ratio_err < 0.003
                and ex_o == src_orient
                and xw == cw and xh == ch
                and img_mae < 4.0
            )
            detail = (f"{cw}x{ch} ratio_err={ratio_err:.5f} MAE={img_mae:.3f} "
                      f"eoi={has_eoi} exif_orient={ex_o} exif_wh={xw}x{xh}")
        if ok:
            passed += 1
            print(f"  [PASS] {tag}: {detail}")
        else:
            failed += 1
            print(f"  [FAIL] {tag}: {detail}")

    # Original files untouched
    untouched = all(hashlib.sha256(p.read_bytes()).hexdigest() == h for p, h in src_hashes.items())
    print(f"Original sources SHA256 unchanged: {untouched}")
    print(f"Summary: {passed} passed, {failed} failed")
    return 1 if (failed or not untouched) else 0


if __name__ == "__main__":
    raise SystemExit(main())
