#!/usr/bin/env python3
"""Make hue-rotated copies of diffuse textures for the Werewolf / Vampire Lord body step.

Usage:  python make_hue_variants.py --step 15 werewolf_body.png vampirelord_body.png

Export the DIFFUSE maps only (not _n / _m / _g / _s) from the game's .dds files to PNG first.
Writes name_h015.png, name_h030.png, ... and converts each to .dds with texconv
(https://github.com/microsoft/DirectXTex) if it is on PATH. --step must match hue::kTexStepDeg in
src/Hue.h. Keep the original folder structure when copying results into the mod.
"""
import argparse, colorsys, shutil, subprocess
from pathlib import Path
from PIL import Image


def rotate(img, deg):
    img = img.convert("RGBA")
    px = img.load()
    for y in range(img.height):
        for x in range(img.width):
            r, g, b, a = px[x, y]
            h, s, v = colorsys.rgb_to_hsv(r / 255, g / 255, b / 255)
            r, g, b = colorsys.hsv_to_rgb((h + deg / 360) % 1, s, v)
            px[x, y] = (int(r * 255), int(g * 255), int(b * 255), a)
    return img


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--step", type=int, default=15)
    ap.add_argument("--format", default="BC7_UNORM")
    ap.add_argument("files", nargs="+")
    args = ap.parse_args()
    texconv = shutil.which("texconv")
    for f in args.files:
        src = Path(f)
        base = Image.open(src)
        for deg in range(args.step, 360, args.step):
            out = src.with_name(f"{src.stem}_h{deg:03d}.png")
            rotate(base, deg).save(out)
            if texconv:
                subprocess.run([texconv, "-f", args.format, "-y", "-o", str(out.parent), str(out)], check=True)
            print("wrote", out)
    if not texconv:
        print("texconv not found on PATH: convert the PNGs to .dds yourself (BC7 or BC1).")


if __name__ == "__main__":
    main()
