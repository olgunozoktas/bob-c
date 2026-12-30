#!/usr/bin/env python3
"""
Head-to-head Real-World 3D Scene Benchmark:
  Bob-C Static (musl) vs Bob-C AVX2 (glibc) vs Bob v1.3.3 (musl) vs Sculta v0.6.0 (musl)

Generates 3 identical-geometry portable .pipe scenes (compatible with ALL THREE engines):
  1. modern_villa_portable.pipe  (2-story glass/concrete villa, pool basin cut, balcony, pergola, solar roof, trees)
  2. aframe_cabin_portable.pipe  (Hollow A-frame roof shell, glazed gable, stone chimney, firepit, layered Nordic pines)
  3. farm_game_pack_portable.pipe (Red gambrel barn with door/window cuts, steel silo + dome + bands, windmill, tractor, hay bales, pumpkins, fence)

Measures 10 balanced paired trials per engine:
  - Cold CLI P50 / P95 elapsed time (ms)
  - Peak RSS memory via Linux os.wait4(2) ru_maxrss (KB / MiB)
  - Watertightness / exit status
"""
from __future__ import annotations

import json
import os
import statistics
import subprocess
import time
from pathlib import Path

ROOT = Path("/home/antigravity/bob-c")
OUT_DIR = ROOT / "bench" / "fixtures" / "scenes_portable"
OUT_JSON = ROOT / "bench" / "results" / "realworld_scenes_results.json"

SCENES = {
    "modern_villa": '''# Portable Modern Villa (100% compatible with Bob-C, Bob v1.3.3 & Sculta v0.6.0)
w = 10.0
d = 7.2
h1 = 3.1
h2 = 2.9
wall = 0.28

lawn = box(18.0, 14.5, 0.20, at=(0.5, -1.2, -0.10)) | mat("pine", color=(0.24, 0.44, 0.20), roughness=0.88)
_pool_cut = box(6.6, 3.0, 1.4, at=(2.6, -4.6, 0.10))
terrace = box(14.0, 10.8, 0.36, at=(0.5, -1.5, 0.18)) | cut(_pool_cut) | mat("stone")
pool_water = box(6.48, 2.88, 0.24, at=(2.6, -4.6, 0.16)) | mat("glass", color=(0.08, 0.72, 0.88), roughness=0.04)

step0 = box(2.2, 0.52, 0.14, at=(-2.8, -5.80, 0.07)) | mat("marble")
step1 = box(2.2, 0.52, 0.14, at=(-2.8, -6.48, 0.07)) | mat("marble")
step2 = box(2.2, 0.52, 0.14, at=(-2.8, -7.16, 0.07)) | mat("marble")

_gf_outer = box(w, d, h1, at=(0, 0.6, 0.36 + h1 / 2))
_gf_inner = box(w - 2 * wall, d - 2 * wall, h1 - 0.16, at=(0, 0.6, 0.36 + h1 / 2))
ground_walls = (
    _gf_outer
    | cut(_gf_inner)
    | cut(box(3.4, 1.2, 2.35, at=(-2.4, -3.0, 0.36 + 1.32)))
    | cut(box(3.8, 1.2, 2.45, at=(2.2, -3.0, 0.36 + 1.32)))
    | cut(box(1.2, 3.4, 2.35, at=(5.0, 0.6, 0.36 + 1.32)))
    | cut(box(1.2, 2.2, 1.50, at=(-5.0, 0.8, 0.36 + 1.65)))
    | cut(box(4.6, 1.2, 2.10, at=(0.4, 4.2, 0.36 + 1.35)))
) | mat("ceramic", color=(0.93, 0.91, 0.87), roughness=0.62)

glass_gf_1 = box(3.38, 0.04, 2.30, at=(-2.4, -2.96, 0.36 + 1.32)) | mat("glass", color=(0.70, 0.86, 0.94), roughness=0.06)
glass_gf_2 = box(3.78, 0.04, 2.40, at=(2.2, -2.96, 0.36 + 1.32)) | mat("glass", color=(0.70, 0.86, 0.94), roughness=0.06)
glass_gf_3 = box(0.04, 3.38, 2.30, at=(4.96, 0.6, 0.36 + 1.32)) | mat("glass", color=(0.70, 0.86, 0.94), roughness=0.06)
wood_accent = box(1.35, 0.14, h1 - 0.06, at=(-0.15, -3.02, 0.36 + h1 / 2)) | mat("walnut")
front_door = box(1.15, 0.10, 2.35, at=(-3.35, -2.98, 0.36 + 1.18)) | mat("oak")
door_handle = cyl(0.025, 1.10, at=(-2.92, -3.06, 0.36 + 1.25)) | mat("brass")

z_slab = 0.36 + h1
mid_slab = box(w + 1.4, d + 2.0, 0.34, at=(0.2, 0.1, z_slab + 0.17)) | mat("stone", color=(0.82, 0.81, 0.78), roughness=0.55)
z_f2 = z_slab + 0.34
balcony_glass_f = box(6.4, 0.04, 1.05, at=(2.5, -4.42, z_f2 + 0.54)) | mat("glass", color=(0.74, 0.88, 0.96), roughness=0.05)
balcony_glass_s = box(0.04, 2.2, 1.05, at=(5.70, -3.32, z_f2 + 0.54)) | mat("glass", color=(0.74, 0.88, 0.96), roughness=0.05)
balcony_rail_f = box(6.44, 0.07, 0.05, at=(2.5, -4.42, z_f2 + 1.08)) | mat("steel", color=(0.14, 0.15, 0.17), roughness=0.30)

_uf_outer = box(8.8, 6.2, h2, at=(-0.8, 0.8, z_f2 + h2 / 2))
_uf_inner = box(8.8 - 2 * wall, 6.2 - 2 * wall, h2 - 0.16, at=(-0.8, 0.8, z_f2 + h2 / 2))
upper_walls = (
    _uf_outer
    | cut(_uf_inner)
    | cut(box(5.4, 1.2, 2.15, at=(-0.8, -2.3, z_f2 + 1.28)))
    | cut(box(1.2, 3.0, 2.15, at=(3.6, 0.8, z_f2 + 1.28)))
    | cut(box(1.2, 2.4, 1.35, at=(-5.2, 0.8, z_f2 + 1.55)))
) | mat("ceramic", color=(0.95, 0.94, 0.91), roughness=0.58)

glass_uf_1 = box(5.32, 0.04, 2.10, at=(-0.8, -2.26, z_f2 + 1.28)) | mat("glass", color=(0.68, 0.84, 0.94), roughness=0.06)
glass_uf_2 = box(0.04, 2.92, 2.10, at=(3.56, 0.8, z_f2 + 1.28)) | mat("glass", color=(0.68, 0.84, 0.94), roughness=0.06)

z_roof = z_f2 + h2
roof_slab = box(10.6, 8.0, 0.36, at=(-0.7, 0.7, z_roof + 0.18)) | mat("steel", color=(0.18, 0.19, 0.22), roughness=0.38)
roof_soffit = box(10.2, 7.6, 0.06, at=(-0.7, 0.7, z_roof - 0.03)) | mat("oak")
solar_row = box(6.8, 2.5, 0.06, at=(-0.7, 0.9, z_roof + 0.48)) | mat("steel", color=(0.06, 0.12, 0.28), roughness=0.18)

pergola_p1 = box(0.16, 0.16, h1, at=(5.65, -2.85, 0.36 + h1 / 2)) | mat("steel")
pergola_p2 = box(0.16, 0.16, h1, at=(5.65, -5.85, 0.36 + h1 / 2)) | mat("steel")
pergola_p3 = box(0.16, 0.16, h1, at=(1.25, -5.85, 0.36 + h1 / 2)) | mat("steel")
pergola_b1 = box(4.65, 0.18, 0.20, at=(3.45, -5.85, z_slab - 0.10)) | mat("steel")
pergola_b2 = box(0.18, 3.20, 0.20, at=(5.65, -4.35, z_slab - 0.10)) | mat("steel")
pergola_slat = box(4.40, 2.40, 0.12, at=(3.45, -4.45, z_slab - 0.04)) | mat("oak")

sunbed_1 = box(0.75, 1.85, 0.26, at=(-1.1, -4.7, 0.49)) | mat("walnut")
sunbed_2 = box(0.75, 1.85, 0.26, at=(0.1, -4.7, 0.49)) | mat("walnut")

trunk_1 = cyl(0.16, 2.2, at=(-6.8, -3.5, 1.1)) | mat("walnut")
trunk_2 = cyl(0.15, 2.0, at=(7.0, 2.6, 1.0)) | mat("walnut")
canopy_1 = icosphere(1.25, subdiv=2, at=(-6.8, -3.5, 2.75)) | mat("pine", color=(0.18, 0.40, 0.17), roughness=0.85)
canopy_2 = icosphere(1.15, subdiv=2, at=(7.0, 2.6, 2.55)) | mat("pine", color=(0.18, 0.40, 0.17), roughness=0.85)
''',

    "aframe_cabin": '''# Portable Nordic A-Frame Cabin (100% compatible with Bob-C, Bob v1.3.3 & Sculta v0.6.0)
span = 7.6
length = 9.4
roof_h = 6.2

ground_snow = box(16.0, 16.0, 0.25, at=(0, 0, -0.125)) | mat("ceramic", color=(0.90, 0.93, 0.97), roughness=0.84)
timber_deck = box(span + 2.4, length + 3.6, 0.34, at=(0, -0.6, 0.17)) | mat("oak")
step1 = box(3.4, 0.42, 0.12, at=(0, -7.25, 0.26)) | mat("oak")
step2 = box(3.4, 0.42, 0.12, at=(0, -7.67, 0.16)) | mat("oak")

# Sloped A-Frame roof panels via rotated boxes
roof_l = box(0.32, length + 1.2, 7.6, at=(-2.15, 0, 3.65)) | rot(0, 31, 0) | mat("steel", color=(0.13, 0.15, 0.19), roughness=0.34)
roof_r = box(0.32, length + 1.2, 7.6, at=( 2.15, 0, 3.65)) | rot(0, -31, 0) | mat("steel", color=(0.13, 0.15, 0.19), roughness=0.34)
cabin_floor = box(span - 0.5, length - 0.4, 0.16, at=(0, 0, 0.42)) | mat("walnut")

# Glazed front wall & mullions
gable_glass = box(6.2, 0.08, 4.8, at=(0, -length / 2 + 0.14, 2.85)) | mat("glass", color=(1.0, 0.80, 0.48), roughness=0.08)
mullion_h = box(6.4, 0.22, 0.22, at=(0, -length / 2 + 0.08, 3.19)) | mat("walnut")
mullion_v = box(0.18, 0.22, 5.4, at=(0, -length / 2 + 0.08, 3.10)) | mat("walnut")
back_wall = box(6.2, 0.26, 4.8, at=(0, length / 2 - 0.10, 2.85)) | mat("walnut")

chimney = box(1.15, 1.15, roof_h + 1.15, at=(2.35, 1.4, 0.34 + (roof_h + 1.15) / 2)) | mat("stone", color=(0.45, 0.44, 0.43), roughness=0.80)
chimney_cap = box(1.32, 1.32, 0.14, at=(2.35, 1.4, 0.34 + roof_h + 1.22)) | mat("steel")

firepit_ring = (cyl(0.65, 0.38, at=(0, -5.8, 0.53)) | cut(cyl(0.46, 0.50, at=(0, -5.8, 0.62)))) | mat("stone")
fire_glow = sphere(0.32, segs=16, rings=10, at=(0, -5.8, 0.56)) | mat("glass", color=(1.0, 0.48, 0.10), roughness=0.2)

pine_t1 = cyl(0.18, 1.8, at=(-5.8, -2.0, 0.9)) | mat("walnut")
pine_f1 = cone(1.5, 0.1, 2.4, at=(-5.8, -2.0, 2.7)) | add(cone(1.1, 0.05, 2.1, at=(-5.8, -2.0, 4.0))) | mat("pine")
pine_t2 = cyl(0.18, 1.8, at=(5.8, -1.5, 0.9)) | mat("walnut")
pine_f2 = cone(1.4, 0.1, 2.3, at=(5.8, -1.5, 2.6)) | add(cone(1.0, 0.05, 2.0, at=(5.8, -1.5, 3.9))) | mat("pine")
pine_t3 = cyl(0.20, 2.0, at=(6.1, 3.8, 1.0)) | mat("walnut")
pine_f3 = cone(1.6, 0.1, 2.6, at=(6.1, 3.8, 2.9)) | add(cone(1.2, 0.05, 2.2, at=(6.1, 3.8, 4.3))) | mat("pine")
''',

    "farm_game_pack": '''# Portable Farm Game 3D Asset Pack (100% compatible with Bob-C, Bob v1.3.3 & Sculta v0.6.0)
meadow = box(22.0, 18.0, 0.24, at=(0, 0, -0.12)) | mat("pine", color=(0.30, 0.56, 0.22), roughness=0.88)
dirt_path = box(2.8, 12.0, 0.04, at=(0.4, -2.5, 0.02)) | mat("clay", color=(0.56, 0.42, 0.28), roughness=0.92)

soil_1 = box(5.6, 0.55, 0.14, at=(5.6, -2.40, 0.07)) | mat("clay")
soil_2 = box(5.6, 0.55, 0.14, at=(5.6, -3.35, 0.07)) | mat("clay")
soil_3 = box(5.6, 0.55, 0.14, at=(5.6, -4.30, 0.07)) | mat("clay")
wheat_1 = box(5.2, 0.22, 0.58, at=(5.6, -5.25, 0.38)) | mat("oak")
wheat_2 = box(5.2, 0.22, 0.58, at=(5.6, -6.20, 0.38)) | mat("oak")

p1 = sphere(0.28, segs=16, rings=10, at=(3.6, -2.40, 0.26)) | mat("plastic", color=(0.94, 0.44, 0.06), roughness=0.52)
p2 = sphere(0.28, segs=16, rings=10, at=(4.65, -2.40, 0.26)) | mat("plastic", color=(0.94, 0.44, 0.06), roughness=0.52)
p3 = sphere(0.28, segs=16, rings=10, at=(5.70, -2.40, 0.26)) | mat("plastic", color=(0.94, 0.44, 0.06), roughness=0.52)
p4 = sphere(0.28, segs=16, rings=10, at=(3.6, -3.35, 0.26)) | mat("plastic", color=(0.94, 0.44, 0.06), roughness=0.52)
p5 = sphere(0.28, segs=16, rings=10, at=(4.65, -3.35, 0.26)) | mat("plastic", color=(0.94, 0.44, 0.06), roughness=0.52)
p6 = sphere(0.28, segs=16, rings=10, at=(5.70, -3.35, 0.26)) | mat("plastic", color=(0.94, 0.44, 0.06), roughness=0.52)

barn_base = box(6.8, 8.2, 0.28, at=(-4.2, 2.2, 0.14)) | mat("stone")
barn_walls = (
    box(6.4, 7.8, 3.6, at=(-4.2, 2.2, 2.08))
    | cut(box(2.4, 0.8, 2.55, at=(-4.2, -1.7, 1.56)))
    | cut(box(1.1, 0.8, 1.05, at=(-4.2, -1.7, 3.33)))
) | mat("plastic", color=(0.72, 0.14, 0.12), roughness=0.66)

barn_roof_l = box(3.8, 8.6, 0.26, at=(-5.7, 2.2, 5.15)) | rot(0, 34, 0) | mat("steel")
barn_roof_r = box(3.8, 8.6, 0.26, at=(-2.7, 2.2, 5.15)) | rot(0, -34, 0) | mat("steel")
barn_cupola = box(1.1, 1.1, 0.85, at=(-4.2, 2.2, 6.45)) | mat("ceramic")
barn_door = box(2.2, 0.16, 2.42, at=(-4.2, -1.72, 1.56)) | mat("plastic", color=(0.66, 0.12, 0.10), roughness=0.65)

silo_body = cyl(1.65, 6.8, segs=24, at=(-8.9, 3.2, 3.40)) | mat("aluminum")
silo_dome = (
    sphere(1.68, segs=24, rings=12, at=(-8.9, 3.2, 6.75))
    | intersect(box(4.0, 4.0, 2.5, at=(-8.9, 3.2, 7.95)))
) | mat("aluminum")
silo_band1 = torus(1.66, 0.055, segs=24, rings=8, at=(-8.9, 3.2, 2.0)) | mat("steel")
silo_band2 = torus(1.66, 0.055, segs=24, rings=8, at=(-8.9, 3.2, 4.2)) | mat("steel")

wm_tower = cone(1.35, 0.62, 6.2, segs=8, at=(5.8, 3.8, 3.10)) | mat("oak")
wm_cap = cone(0.76, 0.05, 0.95, segs=8, at=(5.8, 3.8, 6.65)) | mat("plastic")
wm_hub = cyl(0.24, 0.75, segs=16) | rot(90, 0, 0) | move(5.8, 2.95, 5.75) | mat("steel")
wm_b1 = box(0.46, 0.07, 2.55, at=(0, 0, 1.42)) | rot(0, 25, 0) | move(5.8, 2.58, 5.75) | mat("ceramic")
wm_b2 = box(0.46, 0.07, 2.55, at=(0, 0, 1.42)) | rot(0, 115, 0) | move(5.8, 2.58, 5.75) | mat("ceramic")
wm_b3 = box(0.46, 0.07, 2.55, at=(0, 0, 1.42)) | rot(0, 205, 0) | move(5.8, 2.58, 5.75) | mat("ceramic")
wm_b4 = box(0.46, 0.07, 2.55, at=(0, 0, 1.42)) | rot(0, 295, 0) | move(5.8, 2.58, 5.75) | mat("ceramic")

tractor_hood = box(1.15, 2.25, 0.78, at=(0.2, -3.65, 0.92)) | mat("plastic", color=(0.14, 0.54, 0.22), roughness=0.34)
tractor_cab = box(1.22, 0.95, 0.65, at=(0.2, -2.95, 1.55)) | mat("plastic", color=(0.14, 0.54, 0.22), roughness=0.34)
tractor_roof = box(1.32, 1.05, 0.12, at=(0.2, -2.95, 2.52)) | mat("ceramic")
tire_rl = cyl(0.68, 0.42, segs=20) | rot(0, 90, 0) | move(-0.58, -3.02, 0.68) | mat("rubber")
tire_rr = cyl(0.68, 0.42, segs=20) | rot(0, 90, 0) | move( 0.98, -3.02, 0.68) | mat("rubber")
tire_fl = cyl(0.42, 0.30, segs=18) | rot(0, 90, 0) | move(-0.48, -4.58, 0.42) | mat("rubber")
tire_fr = cyl(0.42, 0.30, segs=18) | rot(0, 90, 0) | move( 0.88, -4.58, 0.42) | mat("rubber")

hay_1 = cyl(0.55, 0.92, segs=18) | rot(0, 90, 0) | move(-4.8, -5.0, 0.55) | mat("oak")
hay_2 = cyl(0.55, 0.92, segs=18) | rot(0, 90, 18) | move(-6.0, -5.3, 0.55) | mat("oak")
hay_3 = cyl(0.55, 0.92, segs=18) | rot(0, 90, -10) | move(-5.3, -5.1, 1.48) | mat("oak")
fence_l = box(6.4, 0.08, 0.12, at=(-6.25, -7.4, 0.82)) | mat("oak")
fence_r = box(6.4, 0.08, 0.12, at=( 5.75, -7.4, 0.82)) | mat("oak")
''',

    "mac_studio_desk": '''# Portable Apple Mac Studio + Studio Display Workstation (100% compatible with Bob-C, Bob v1.3.3 & Sculta v0.6.0)
desk_top = box(1.26, 0.72, 0.042, at=(0.04, -0.04, -0.021)) | mat("walnut")
desk_apron = box(1.16, 0.62, 0.036, at=(0.04, -0.04, -0.060)) | mat("walnut")
runner_base = box(1.265, 0.44, 0.0035, at=(0.04, -0.05, 0.00175)) | mat("clay", color=(0.56, 0.16, 0.14), roughness=0.88)
stripe_1 = box(1.266, 0.022, 0.0040, at=(0.04, -0.23, 0.0020)) | mat("oak", color=(0.74, 0.56, 0.24), roughness=0.88)
stripe_2 = box(1.266, 0.020, 0.0040, at=(0.04, -0.07, 0.0020)) | mat("pine", color=(0.30, 0.36, 0.24), roughness=0.90)
stripe_3 = box(1.266, 0.024, 0.0040, at=(0.04,  0.08, 0.0020)) | mat("oak", color=(0.74, 0.56, 0.24), roughness=0.88)

# Apple Studio Display 27" + L-stand
stand_foot = box(0.116, 0.148, 0.005, at=(-0.06, -0.04, 0.0065)) | mat("aluminum")
stand_neck = box(0.114, 0.007, 0.215, at=(0, 0, 0.1075)) | rot(-6, 0, 0) | move(-0.06, 0.018, 0.008) | mat("aluminum")
stand_hinge = box(0.112, 0.022, 0.042, at=(-0.06, 0.010, 0.225)) | mat("aluminum")

disp_body = (
    box(0.624, 0.017, 0.364, at=(-0.06, -0.013, 0.296))
    | cut(box(0.616, 0.006, 0.356, at=(-0.06, -0.021, 0.296)))
) | mat("aluminum")
disp_bezel = box(0.618, 0.004, 0.358, at=(-0.06, -0.020, 0.296)) | mat("glass", color=(0.04, 0.04, 0.05), roughness=0.05)
disp_screen = box(0.594, 0.002, 0.334, at=(-0.06, -0.0222, 0.296)) | mat("pine", color=(0.24, 0.36, 0.18), roughness=0.35)
disp_tree1 = box(0.040, 0.0024, 0.314, at=(-0.29, -0.0230, 0.300)) | mat("walnut", color=(0.44, 0.22, 0.10), roughness=0.55)
disp_tree2 = box(0.064, 0.0024, 0.318, at=( 0.01, -0.0230, 0.298)) | mat("walnut", color=(0.44, 0.22, 0.10), roughness=0.55)
disp_tree3 = box(0.044, 0.0024, 0.310, at=( 0.17, -0.0230, 0.300)) | mat("walnut", color=(0.44, 0.22, 0.10), roughness=0.55)
disp_ferns = box(0.588, 0.0026, 0.056, at=(-0.06, -0.0234, 0.161)) | mat("pine", color=(0.14, 0.44, 0.12), roughness=0.60)
disp_dock = box(0.410, 0.0028, 0.020, at=(-0.05, -0.0238, 0.145)) | mat("ceramic", color=(0.82, 0.86, 0.90), roughness=0.25)

# Apple Mac Studio unibody with real CSG front USB-C & SDXC cutouts
ms_x = 0.215
ms_y = -0.022
ms_plinth = box(0.168, 0.168, 0.005, at=(ms_x, ms_y, 0.0065)) | mat("rubber")
_ms_core = (
    box(0.197, 0.145, 0.094, at=(ms_x, ms_y, 0.056))
    | add(box(0.145, 0.197, 0.094, at=(ms_x, ms_y, 0.056)))
    | add(cyl(0.026, 0.094, segs=20, at=(ms_x - 0.0725, ms_y - 0.0725, 0.056)))
    | add(cyl(0.026, 0.094, segs=20, at=(ms_x + 0.0725, ms_y - 0.0725, 0.056)))
    | add(cyl(0.026, 0.094, segs=20, at=(ms_x - 0.0725, ms_y + 0.0725, 0.056)))
    | add(cyl(0.026, 0.094, segs=20, at=(ms_x + 0.0725, ms_y + 0.0725, 0.056)))
)
mac_studio = (
    _ms_core
    | cut(box(0.0036, 0.016, 0.0105, at=(ms_x - 0.056, ms_y - 0.0985, 0.026)))
    | cut(box(0.0036, 0.016, 0.0105, at=(ms_x - 0.041, ms_y - 0.0985, 0.026)))
    | cut(box(0.0260, 0.016, 0.0032, at=(ms_x - 0.012, ms_y - 0.0985, 0.026)))
) | mat("aluminum")
mac_led = sphere(0.0020, segs=12, rings=8, at=(ms_x + 0.072, ms_y - 0.0985, 0.026)) | mat("ceramic", color=(1.0, 1.0, 1.0), roughness=0.10)
mac_logo = cyl(0.017, 0.001, segs=20, at=(ms_x, ms_y, 0.1035)) | mat("chrome")

# Apple Magic Keyboard + Numeric Keypad
kb_chassis = box(0.418, 0.114, 0.0075, at=(0, 0, 0.00375)) | rot(3.2, 0, 0) | move(-0.035, -0.215, 0.0045) | mat("aluminum")
kb_row1 = box(0.240, 0.0155, 0.0032, at=(-0.118, -0.253, 0.0100)) | mat("ceramic")
kb_row2 = box(0.240, 0.0155, 0.0032, at=(-0.118, -0.234, 0.0110)) | mat("ceramic")
kb_row3 = box(0.240, 0.0155, 0.0032, at=(-0.118, -0.215, 0.0121)) | mat("ceramic")
kb_row4 = box(0.240, 0.0155, 0.0032, at=(-0.118, -0.196, 0.0131)) | mat("ceramic")
kb_row5 = box(0.240, 0.0155, 0.0032, at=(-0.118, -0.177, 0.0142)) | mat("ceramic")
kb_nav  = box(0.052, 0.088,  0.0032, at=( 0.037, -0.215, 0.0120)) | mat("ceramic")
kb_num  = box(0.074, 0.088,  0.0032, at=( 0.118, -0.215, 0.0120)) | mat("ceramic")

# Mousepad & Apple Magic Mouse
mousepad = box(0.235, 0.195, 0.0032, at=(0.305, -0.215, 0.0056)) | mat("rubber")
mouse_dome = (
    sphere(0.052, segs=24, rings=12, at=(0, 0, -0.028))
    | intersect(box(0.056, 0.112, 0.022, at=(0, 0, 0.011)))
    | rot(0, 0, -14)
    | move(0.325, -0.210, 0.0075)
) | mat("ceramic")
'''
}

ENGINES = [
    ("bobc_static", [str(ROOT / "build/release-static/bobc"), "eval"]),
    ("bobc_avx2",   [str(ROOT / "build/release/bobc"), "eval"]),
    ("bob_v133",    ["/home/antigravity/refs/bin/bob-linux-x86_64", "eval"]),
    ("sculta_v060", ["/home/antigravity/refs/bin/sculta", "eval"]),
]

RSS_PROBE = "/tmp/bobc_rss_probe"


def ensure_rss_probe() -> None:
    if os.path.isfile(RSS_PROBE) and os.access(RSS_PROBE, os.X_OK):
        return
    src = r'''
#include <fcntl.h>
#include <spawn.h>
#include <stdio.h>
#include <sys/resource.h>
#include <sys/wait.h>
extern char **environ;
int main(int argc, char **argv) {
    if (argc < 2) return 2;
    posix_spawn_file_actions_t fa;
    posix_spawn_file_actions_init(&fa);
    posix_spawn_file_actions_addopen(&fa, 1, "/dev/null", O_WRONLY, 0);
    posix_spawn_file_actions_addopen(&fa, 2, "/dev/null", O_WRONLY, 0);
    pid_t pid = 0;
    if (posix_spawnp(&pid, argv[1], &fa, NULL, &argv[1], environ) != 0) return 3;
    posix_spawn_file_actions_destroy(&fa);
    int st = 0; struct rusage ru;
    if (wait4(pid, &st, 0, &ru) < 0) return 4;
    if (!WIFEXITED(st) || WEXITSTATUS(st) != 0) return 5;
    printf("%ld\n", ru.ru_maxrss);
    return 0;
}
'''
    Path("/tmp/bobc_rss_probe.c").write_text(src)
    subprocess.run(["cc", "-O2", "/tmp/bobc_rss_probe.c", "-o", RSS_PROBE], check=True)


def run_timed(cmd: list[str]) -> tuple[int, float, str]:
    t0 = time.perf_counter()
    p = subprocess.run(cmd, capture_output=True, text=True)
    dt_ms = (time.perf_counter() - t0) * 1000.0
    return p.returncode, dt_ms, (p.stderr or p.stdout)[:200]


def probe_rss_kb(cmd: list[str]) -> int:
    out = subprocess.check_output([RSS_PROBE] + cmd, text=True).strip()
    return int(out)


def pct(vals: list[float], p: float) -> float:
    s = sorted(vals)
    k = (len(s) - 1) * (p / 100.0)
    f = int(k); c = min(f + 1, len(s) - 1)
    return s[f] + (s[c] - s[f]) * (k - f)


def main() -> None:
    ensure_rss_probe()
    OUT_DIR.mkdir(parents=True, exist_ok=True)
    OUT_JSON.parent.mkdir(parents=True, exist_ok=True)
    trials = 20
    warmup = 3
    results = {"trials": trials, "warmup": warmup, "scenes": {}}

    for sname, src in SCENES.items():
        fpath = OUT_DIR / f"{sname}_portable.pipe"
        fpath.write_text(src)
        results["scenes"][sname] = {}
        ok_engines = []
        for ename, base_cmd in ENGINES:
            rc, dt, msg = run_timed(base_cmd + [str(fpath)])
            if rc == 0:
                ok_engines.append((ename, base_cmd))
            else:
                results["scenes"][sname][ename] = {"ok": False, "error": msg.strip()}
                print(f"[FAIL] {sname} on {ename}: {msg.strip()}")
        times = {e: [] for e, _ in ok_engines}
        for ti in range(warmup + trials):
            order = ok_engines if (ti % 2 == 0) else list(reversed(ok_engines))
            for ename, base_cmd in order:
                rc, dt, _ = run_timed(base_cmd + [str(fpath)])
                assert rc == 0
                if ti >= warmup:
                    times[ename].append(dt)
        for ename, base_cmd in ok_engines:
            rss_kb = max(probe_rss_kb(base_cmd + [str(fpath)]) for _ in range(3))
            results["scenes"][sname][ename] = {
                "ok": True,
                "p50_ms": round(pct(times[ename], 50.0), 3),
                "p95_ms": round(pct(times[ename], 95.0), 3),
                "peak_rss_kb": rss_kb,
                "peak_rss_mib": round(rss_kb / 1024.0, 2),
            }

    OUT_JSON.write_text(json.dumps(results, indent=2) + "\n")
    print(f"[bench_realworld_scenes] Wrote {OUT_JSON}")
    for sname, d in results["scenes"].items():
        print(f"\n=== {sname} (20 paired trials) ===")
        for ename, v in d.items():
            if v["ok"]:
                print(f"  {ename:12s}: P50={v['p50_ms']:7.2f} ms | P95={v['p95_ms']:7.2f} ms | Peak RAM={v['peak_rss_mib']:5.2f} MiB ({v['peak_rss_kb']} KB)")
            else:
                print(f"  {ename:12s}: FAILED ({v['error']})")

if __name__ == "__main__":
    main()
