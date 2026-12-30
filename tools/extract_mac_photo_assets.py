#!/usr/bin/env python3
"""
Extract crisp PNG textures & Apple logo silhouette from the user's Mac Studio photograph
into examples/assets/ so Bob-C's native zero-dependency C23 PNG decoder can reconstruct
the full textured 3D Mac Studio + Studio Display scene + raw Photo-to-3D relief.
"""
from __future__ import annotations

import math
from pathlib import Path
from PIL import Image, ImageDraw

ROOT = Path("/home/antigravity/bob-c")
SRC = Path("/home/antigravity/upload/4c354003-3864-49da-a13d-550df3725535/image.png")
OUT = ROOT / "examples" / "assets"


def main() -> None:
    OUT.mkdir(parents=True, exist_ok=True)
    im = Image.open(SRC).convert("RGB")
    w, h = im.size

    # 1. Full reference photo resized cleanly for pure automatic relief() Photo-to-3D
    im.resize((520, 332), Image.Resampling.LANCZOS).save(OUT / "mac_photo_full.png", optimize=True)

    # 2. Active 5K Studio Display screen (Sequoia redwood forest + menu bar + folders + macOS Dock)
    screen = im.crop((int(w * 0.128), int(h * 0.074), int(w * 0.740), int(h * 0.616)))
    screen = screen.resize((512, 288), Image.Resampling.LANCZOS)
    screen.save(OUT / "mac_screen.png", optimize=True)

    # 3. Woven striped table runner swatch (rich woven crimson/ochre/sage stripes only)
    runner = im.crop((int(w * 0.005), int(h * 0.725), int(w * 0.215), int(h * 0.935)))
    runner = runner.resize((384, 256), Image.Resampling.LANCZOS)
    runner.save(OUT / "mac_runner.png", optimize=True)

    # 4. Patterned dark charcoal mousepad swatch (clean interior away from runner & mouse)
    mp = im.crop((int(w * 0.725), int(h * 0.848), int(w * 0.805), int(h * 0.922)))
    mp = mp.resize((192, 160), Image.Resampling.LANCZOS)
    mp.save(OUT / "mac_mousepad.png", optimize=True)

    # 5. Clean Apple logo silhouette (alpha PNG) for Bob-C native silhouette() 3D extrusion
    logo = Image.new("RGBA", (128, 128), (0, 0, 0, 0))
    dr = ImageDraw.Draw(logo)
    # Main twin-lobed apple body
    dr.ellipse((24, 38, 76, 108), fill=(255, 255, 255, 255))
    dr.ellipse((52, 38, 104, 108), fill=(255, 255, 255, 255))
    dr.ellipse((34, 46, 94, 112), fill=(255, 255, 255, 255))
    # Characteristic right bite cutout
    dr.ellipse((86, 48, 122, 86), fill=(0, 0, 0, 0))
    # Top stem leaf
    dr.polygon([(64, 34), (72, 16), (82, 18), (74, 34)], fill=(255, 255, 255, 255))
    logo.save(OUT / "mac_apple_logo.png", optimize=True)

    # 6. Front + Side Mac Studio silhouette masks for visual_hull() 2-view 3D benchmark & demo
    for fname, aspect in [("mac_front_mask.png", 2.08), ("mac_side_mask.png", 2.08)]:
        mask = Image.new("RGBA", (128, 128), (0, 0, 0, 0))
        md = ImageDraw.Draw(mask)
        # Rounded rectangle Mac Studio body + recessed dark plinth
        md.rounded_rectangle((12, 24, 116, 106), radius=14, fill=(255, 255, 255, 255))
        md.rectangle((22, 104, 106, 114), fill=(255, 255, 255, 255))
        mask.save(OUT / fname, optimize=True)

    # 7. Vase/Lamp silhouette for image_revolve() benchmark & demo
    vase = Image.new("RGBA", (128, 128), (0, 0, 0, 0))
    vd = ImageDraw.Draw(vase)
    for y in range(12, 118):
        t = (y - 12) / 106.0
        r = 18 + 26 * math.sin(t * math.pi) - 8 * math.sin(t * 2.5 * math.pi)
        vd.line([(64 - r, y), (64 + r, y)], fill=(255, 255, 255, 255))
    vase.save(OUT / "vase_profile.png", optimize=True)

    # 8. Physically accurate smooth 3D depth map for mac_photo_full.png (520x332 grayscale PNG)
    from PIL import ImageFilter
    dw, dh = 520, 332
    dm = Image.new("L", (dw, dh), 24)
    dd = ImageDraw.Draw(dm)
    # Smooth perspective ramp from far window (top) down to back edge of desk (eliminates horizon cliff)
    desk_y0 = int(dh * 0.57)
    for y in range(0, desk_y0):
        t = y / max(1, desk_y0 - 1)
        val = int(24 + (t * t) * 72)  # 24 -> 96 smoothly
        dd.line([(0, y), (dw, y)], fill=val)
    # Smoothly sloping desk plane (y=0.57 -> 96, y=1.0 -> 216)
    for y in range(desk_y0, dh):
        t = (y - desk_y0) / max(1, dh - desk_y0 - 1)
        val = int(96 + t * 120)
        dd.line([(0, y), (dw, y)], fill=val)
    # Flat Studio Display 5K bezel + screen plane (tightly fitted inside black bezel, zero wallpaper bleed!)
    dd.polygon([
        (int(dw * 0.132), int(dh * 0.062)),
        (int(dw * 0.722), int(dh * 0.052)),
        (int(dw * 0.726), int(dh * 0.598)),
        (int(dw * 0.138), int(dh * 0.614)),
    ], fill=136)
    # Studio Display L-stand neck & base foot
    dd.rectangle((int(dw * 0.366), int(dh * 0.602), int(dw * 0.502), int(dh * 0.764)), fill=146)
    for y in range(int(dh * 0.752), int(dh * 0.834)):
        t = (y - int(dh * 0.752)) / max(1, int(dh * 0.082))
        dd.line([(int(dw * 0.366), y), (int(dw * 0.518), y)], fill=int(148 + t * 30))
    # Protruding 3D Apple Mac Studio (top lid + front vertical aluminum face)
    dd.rounded_rectangle((int(dw * 0.590), int(dh * 0.612), int(dw * 0.796), int(dh * 0.812)), radius=14, fill=186)
    dd.rounded_rectangle((int(dw * 0.596), int(dh * 0.668), int(dw * 0.796), int(dh * 0.812)), radius=10, fill=204)
    # Raised Apple Magic Keyboard wedge (clean subtle height above desk)
    dd.polygon([
        (int(dw * 0.236), int(dh * 0.832)),
        (int(dw * 0.670), int(dh * 0.828)),
        (int(dw * 0.688), int(dh * 0.926)),
        (int(dw * 0.232), int(dh * 0.932)),
    ], fill=226)
    # Mousepad & smoothly arched Magic Mouse dome
    dd.polygon([
        (int(dw * 0.696), int(dh * 0.830)),
        (int(dw * 0.918), int(dh * 0.828)),
        (int(dw * 0.966), int(dh * 0.942)),
        (int(dw * 0.722), int(dh * 0.946)),
    ], fill=216)
    mx0, my0, mx1, my1 = int(dw * 0.808), int(dh * 0.834), int(dw * 0.892), int(dh * 0.908)
    for k in range(6):
        ins = k * 2
        dd.ellipse((mx0 + ins, my0 + ins, mx1 - ins, my1 - ins), fill=min(252, 224 + k * 5))
    dm = dm.filter(ImageFilter.GaussianBlur(radius=7.5))
    dm.save(OUT / "mac_photo_depth.png", optimize=True)

    for p in sorted(OUT.glob("*.png")):
        print(f"  {p.name:22s}: {p.stat().st_size // 1024:4d} KB")


if __name__ == "__main__":
    main()
