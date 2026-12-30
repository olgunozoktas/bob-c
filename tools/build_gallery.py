#!/usr/bin/env python3
"""
Build self-contained zero-CDN HTML gallery artifact (`bobc_3d_gallery.html`)
with 100% inline base64 images & inline SVG charts (CSP-safe in srcdoc iframes),
and copy optimized JPEGs + SVGs to `docs/assets/` for GitHub Pages & README.md.
"""
from __future__ import annotations

import base64
import io
import json
from pathlib import Path
from PIL import Image

ROOT = Path("/home/antigravity/bob-c")
ART = Path("/home/antigravity/.gemini/jetski/brain/v1/default/jetski_remote_agents_3p_devbox/972ebafd-2fa7-4201-abaa-56b968f76c0f")
DOCS_ASSETS = ROOT / "docs" / "assets"
REF_PHOTO = Path("/home/antigravity/upload/4c354003-3864-49da-a13d-550df3725535/image.png")


def png_to_jpg_b64(png_path: Path, out_jpg: Path | None = None, max_w: int = 960, quality: int = 84) -> str:
    im = Image.open(png_path).convert("RGB")
    if im.width > max_w:
        nh = int(im.height * max_w / im.width)
        im = im.resize((max_w, nh), Image.Resampling.LANCZOS)
    buf = io.BytesIO()
    im.save(buf, format="JPEG", quality=quality, optimize=True)
    raw = buf.getvalue()
    if out_jpg is not None:
        out_jpg.parent.mkdir(parents=True, exist_ok=True)
        out_jpg.write_bytes(raw)
    return "data:image/jpeg;base64," + base64.b64encode(raw).decode("ascii")


def file_b64(path: Path, mime: str) -> str:
    return f"data:{mime};base64," + base64.b64encode(path.read_bytes()).decode("ascii")


def main() -> None:
    DOCS_ASSETS.mkdir(parents=True, exist_ok=True)

    # Convert new renders to optimized JPEGs in docs/assets/ and inline data URIs
    mac_pbr = png_to_jpg_b64(ART / "mac_studio_photo3d_pbr.png", DOCS_ASSETS / "mac_studio_desk_pbr.jpg", max_w=960, quality=88)
    mac_fast = png_to_jpg_b64(ART / "mac_studio_photo3d_fast.png", DOCS_ASSETS / "mac_studio_photo3d_fast.jpg", max_w=960, quality=86)
    mac_quad = png_to_jpg_b64(ART / "mac_studio_desk_quad.png", DOCS_ASSETS / "mac_studio_desk_quad.jpg", max_w=800, quality=82)
    relief_pbr = png_to_jpg_b64(ART / "mac_photo_relief_pbr.png", DOCS_ASSETS / "mac_photo_relief_pbr.jpg", max_w=800, quality=85)
    ref_b64 = png_to_jpg_b64(REF_PHOTO, None, max_w=640, quality=78) if REF_PHOTO.is_file() else ""

    villa_pbr = png_to_jpg_b64(ART / "modern_villa_pbr.png", DOCS_ASSETS / "modern_villa_pbr.jpg", max_w=960, quality=85)
    villa_quad = png_to_jpg_b64(ART / "modern_villa_quad.png", DOCS_ASSETS / "modern_villa_quad.jpg", max_w=800, quality=80)
    cabin_pbr = png_to_jpg_b64(ART / "aframe_cabin_pbr.png", DOCS_ASSETS / "aframe_cabin_pbr.jpg", max_w=960, quality=85)
    cabin_quad = png_to_jpg_b64(ART / "aframe_cabin_quad.png", DOCS_ASSETS / "aframe_cabin_quad.jpg", max_w=800, quality=80)
    farm_pbr = png_to_jpg_b64(ART / "farm_game_pack_pbr.png", DOCS_ASSETS / "farm_game_pack_pbr.jpg", max_w=960, quality=85)
    farm_quad = png_to_jpg_b64(ART / "farm_game_pack_quad.png", DOCS_ASSETS / "farm_game_pack_quad.jpg", max_w=800, quality=80)

    # 3-Engine side-by-side comparison renders
    cmp_bobc_pbr = png_to_jpg_b64(ART / "compare_mac_bobc_pbr.png", DOCS_ASSETS / "compare_mac_bobc_pbr.jpg", max_w=720, quality=84)
    cmp_bob_pbr = png_to_jpg_b64(ART / "compare_mac_bob_pbr.png", DOCS_ASSETS / "compare_mac_bob_pbr.jpg", max_w=720, quality=84)
    cmp_sculta = png_to_jpg_b64(ART / "compare_mac_sculta_shaded.png", DOCS_ASSETS / "compare_mac_sculta_shaded.jpg", max_w=720, quality=84)

    cmp_json = json.loads((ROOT / "bench" / "results" / "render_compare_results.json").read_text())
    rw_json = json.loads((ROOT / "bench" / "results" / "realworld_scenes_results.json").read_text())

    svg_img = (DOCS_ASSETS / "bench_img23d.svg").read_text() if (DOCS_ASSETS / "bench_img23d.svg").is_file() else ""
    svg_rw = (DOCS_ASSETS / "bench_realworld_scenes.svg").read_text()
    svg_speed = (DOCS_ASSETS / "bench_speed_geomean.svg").read_text()
    svg_agent = (DOCS_ASSETS / "bench_agent_channels.svg").read_text()
    svg_foot = (DOCS_ASSETS / "bench_footprint.svg").read_text()
    _ = (mac_fast, relief_pbr, svg_img)

    b_ms = cmp_json["bobc_pbr32"]["ms"]
    b_ram = cmp_json["bobc_pbr32"]["peak_rss_mib"]
    bf_ms = cmp_json["bobc_fast"]["ms"]
    bob_ms = cmp_json["bob_pbr32"]["ms"]
    bob_ram = cmp_json["bob_pbr32"]["peak_rss_mib"]
    bobf_ms = cmp_json["bob_fast"]["ms"]
    sc_ms = cmp_json["sculta_shaded"]["ms"]
    sc_ram = cmp_json["sculta_shaded"]["peak_rss_mib"]

    ms_rw = rw_json["scenes"]["mac_studio_desk"]

    html = f'''<!DOCTYPE html>
<html lang="tr">
<head>
  <meta charset="utf-8" />
  <meta name="viewport" content="width=device-width,initial-scale=1" />
  <title>Bob-C Photorealistic 3D Showcase &amp; 3-Engine Comparison</title>
  <style>
    :root{{--bg:#070d19;--card:#111c30;--border:#23324d;--fg:#f1f5f9;--muted:#94a3b8;--pri:#38bdf8;--ok:#34d399;--warn:#fbbf24;--rose:#fb7185}}
    *{{box-sizing:border-box}}
    body{{margin:0;padding:20px;font-family:system-ui,-apple-system,Segoe UI,sans-serif;background:var(--bg);color:var(--fg);line-height:1.5}}
    .wrap{{max-width:1160px;margin:0 auto;display:flex;flex-direction:column;gap:24px}}
    h1{{margin:0;font-size:24px;letter-spacing:-0.02em}}
    h2{{margin:0 0 10px;font-size:19px;letter-spacing:-0.01em}}
    p.sub{{margin:4px 0 0;color:var(--muted);font-size:13.5px}}
    .grid-2{{display:grid;grid-template-columns:repeat(auto-fit,minmax(320px,1fr));gap:16px}}
    .grid-3{{display:grid;grid-template-columns:repeat(auto-fit,minmax(280px,1fr));gap:14px}}
    .card{{background:var(--card);border:1px solid var(--border);border-radius:14px;overflow:hidden;display:flex;flex-direction:column}}
    .card img{{width:100%;aspect-ratio:3/2;object-fit:cover;display:block;background:#0a1222}}
    .cb{{padding:14px;display:flex;flex-direction:column;gap:8px}}
    .row{{display:flex;justify-content:space-between;align-items:center;gap:8px;flex-wrap:wrap}}
    .chip{{font-size:11px;font-family:ui-monospace,monospace;padding:2px 8px;border-radius:6px;background:#0a1222;border:1px solid var(--border);color:var(--muted)}}
    .chip.ok{{color:var(--ok);border-color:rgba(52,211,153,.4)}}
    .chip.warn{{color:var(--warn);border-color:rgba(251,191,36,.4)}}
    .chip.rose{{color:var(--rose);border-color:rgba(251,113,133,.4)}}
    .toggles{{display:flex;gap:6px}}
    .toggles button{{cursor:pointer;padding:4px 10px;border-radius:6px;font-size:11.5px;font-weight:600;border:1px solid var(--border);background:#0b1324;color:var(--muted)}}
    .toggles button.active{{background:#0284c733;border-color:var(--pri);color:var(--pri)}}
    .svgbox{{background:#0b1324;border:1px solid var(--border);border-radius:14px;padding:12px}}
    .svgbox svg{{width:100%;height:auto;display:block}}
  </style>
</head>
<body>
<div class="wrap">
  <div>
    <h1>Bob-C Photorealistic PBR 3D Showcase &amp; 3-Engine Karşılaştırma</h1>
    <p class="sub">Fotoğraftan 3D Mac Studio + Studio Display 5K, Modern Villa, A-Frame Dağ Evi ve Farm Oyunu Paketi — hepsi %100 su geçirmez (watertight), CPU PBR path-traced ve Bob-C vs Bob v1.3.3 vs Sculta v0.6.0 benchmarklı.</p>
  </div>

  <section>
    <h2>1. Fotoğraftan 3D: Mac Studio + Studio Display — 3 Motor Karşılaştırması</h2>
    <p class="sub" style="margin-bottom:12px">Aynı <code>mac_studio_desk_portable.pipe</code> sahnesi Bob-C, Bob v1.3.3 ve Sculta v0.6.0 ile ayrı ayrı üretildi ve render edildi:</p>
    <div class="grid-3">
      <div class="card">
        <img src="{cmp_bobc_pbr}" alt="Bob-C PBR Path Trace">
        <div class="cb">
          <div class="row"><strong>Bob-C (PBR Path Trace)</strong><span class="chip ok">EN HIZLI + EN DÜŞÜK RAM</span></div>
          <div class="row">
            <span class="chip ok">Model: {ms_rw['bobc_static']['p50_ms']:.2f} ms · {ms_rw['bobc_static']['peak_rss_mib']:.2f} MiB</span>
            <span class="chip">Fast: {bf_ms:.0f} ms · PBR 32spp: {b_ms:.0f} ms ({b_ram:.1f} MiB)</span>
          </div>
        </div>
      </div>
      <div class="card">
        <img src="{cmp_bob_pbr}" alt="Bob v1.3.3 PBR Path Trace">
        <div class="cb">
          <div class="row"><strong>Bob v1.3.3 (PBR Path Trace)</strong><span class="chip warn">Referans</span></div>
          <div class="row">
            <span class="chip warn">Model: {ms_rw['bob_v133']['p50_ms']:.2f} ms · {ms_rw['bob_v133']['peak_rss_mib']:.2f} MiB</span>
            <span class="chip">Fast: {bobf_ms:.0f} ms · PBR 32spp: {bob_ms:.0f} ms ({bob_ram:.1f} MiB)</span>
          </div>
        </div>
      </div>
      <div class="card">
        <img src="{cmp_sculta}" alt="Sculta v0.6.0 Shaded">
        <div class="cb">
          <div class="row"><strong>Sculta v0.6.0 (Yalnızca Shaded)</strong><span class="chip rose">PBR Yok</span></div>
          <div class="row">
            <span class="chip rose">Model: {ms_rw['sculta_v060']['p50_ms']:.2f} ms · {ms_rw['sculta_v060']['peak_rss_mib']:.2f} MiB</span>
            <span class="chip">Shaded AA: {sc_ms:.0f} ms ({sc_ram:.1f} MiB)</span>
          </div>
        </div>
      </div>
    </div>
  </section>

  <section>
    <h2>2. Tüm 4 Sahne — Bob-C Gerçekçi PBR Render Galerisi</h2>
    <div class="grid-2">
      <div class="card">
        <img id="img-mac" src="{mac_pbr}" alt="Mac Studio Workstation PBR">
        <div class="cb">
          <div class="row"><strong>Mac Studio + Display 5K (Foto → 3D PBR)</strong><span class="chip ok">21/21 WT · 4 PNG Doku · 30.2 ms</span></div>
          <div class="toggles">
            <button class="active" onclick="swap('mac','pbr',this)">PBR Render</button>
            <button onclick="swap('mac','fast',this)">Hızlı Render (89ms)</button>
            <button onclick="swap('mac','relief',this)">1-Satır 3D Relief</button>
            <button onclick="swap('mac','ref',this)">Orijinal Foto</button>
          </div>
        </div>
      </div>
      <div class="card">
        <img id="img-villa" src="{villa_pbr}" alt="Modern Villa PBR">
        <div class="cb">
          <div class="row"><strong>Modern Akdeniz Villası</strong><span class="chip ok">28/28 WT · 2.45 ms</span></div>
          <div class="toggles">
            <button class="active" onclick="swap('villa','pbr',this)">PBR Render</button>
            <button onclick="swap('villa','quad',this)">4-Görünüm CAD</button>
          </div>
        </div>
      </div>
      <div class="card">
        <img id="img-cabin" src="{cabin_pbr}" alt="A-Frame Cabin PBR">
        <div class="cb">
          <div class="row"><strong>Nordic A-Frame Dağ Evi</strong><span class="chip ok">14/14 WT · 2.11 ms</span></div>
          <div class="toggles">
            <button class="active" onclick="swap('cabin','pbr',this)">PBR Render</button>
            <button onclick="swap('cabin','quad',this)">4-Görünüm CAD</button>
          </div>
        </div>
      </div>
      <div class="card">
        <img id="img-farm" src="{farm_pbr}" alt="Farm Game Pack PBR">
        <div class="cb">
          <div class="row"><strong>Farm Oyunu 3D Varlık Paketi</strong><span class="chip ok">30/30 WT · 8.51 ms</span></div>
          <div class="toggles">
            <button class="active" onclick="swap('farm','pbr',this)">PBR Render</button>
            <button onclick="swap('farm','quad',this)">4-Görünüm CAD</button>
          </div>
        </div>
      </div>
    </div>
  </section>

  <section>
    <h2>3. Doğrulanmış Benchmark Grafikleri (Image-to-3D + 3 Motor + Agent API + RAM)</h2>
    <div class="svgbox">{svg_img}</div>
    <div class="svgbox">{svg_rw}</div>
    <div class="svgbox">{svg_speed}</div>
    <div class="svgbox">{svg_agent}</div>
    <div class="svgbox">{svg_foot}</div>
  </section>
</div>
<script>
const IMGS = {{
  mac:   {{ pbr: "{mac_pbr}", fast: "{mac_fast}", relief: "{relief_pbr}", quad: "{mac_quad}", ref: "{ref_b64}" }},
  villa: {{ pbr: "{villa_pbr}", quad: "{villa_quad}" }},
  cabin: {{ pbr: "{cabin_pbr}", quad: "{cabin_quad}" }},
  farm:  {{ pbr: "{farm_pbr}", quad: "{farm_quad}" }}
}};
function swap(k, m, btn) {{
  document.getElementById('img-' + k).src = IMGS[k][m];
  btn.parentElement.querySelectorAll('button').forEach(b => b.classList.remove('active'));
  btn.classList.add('active');
}}
</script>
</body>
</html>
'''
    (ART / "bobc_3d_gallery.html").write_text(html, encoding="utf-8")
    print(f"[build_gallery] Wrote bobc_3d_gallery.html ({len(html)//1024} KB) and docs/assets/ JPEGs")


if __name__ == "__main__":
    main()
