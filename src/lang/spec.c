#include "core/internal.h"

/* =========================================================================
 * Built-in Language Reference (`bobc spec [topic]`) & Formal GBNF Grammar
 * ========================================================================= */

static const char SPEC_CORE[] =
"Bob-C (.pipe, Bob v1.3.3 & Sculta-Pipe compatible): Z-up, metres, degrees, # comments.\n"
"Topics: bobc spec materials|scene|anim|rig|sculta|agent|cli|all|gbnf\n"
"  name = shape(...) | op(...) | ...  (leading | continues; _name is private/not exported)\n"
"  x = 0.5; def f(a, b=a*2) = expr; [e for a, b in zip(xs, ys) if c]; a if c else b; L[-1] L[1:3]\n"
"  Math & Curves: + - * / // % ** sqrt sin cos tan asin acos atan atan2 exp log pow int float str abs floor ceil round min max len sum zip range linspace clamp rand noise pi radians degrees spline bezier nurbs resample follow\n"
"Shapes (centered at origin; take at=(x,y,z)|[pts], z0=, rot=(rx,ry,rz)):\n"
  "  box(sx,sy=sx,sz=sy) cyl(r,h,segs=32,axis=z) cone(r0,r1,h,segs=32) sphere(r,segs=32,rings=16) ellipsoid(rx,ry,rz) capsule(r,h)\n"
  "  icosphere(r,subdiv=1) torus(R,r,segs=32,rings=16) pipe(ro,ri,h,segs=32) plane(sx,sy,t=0) mesh(verts,faces,uvs=) hull(a,b,...)\n"
  "  extrude2d(sketch,z0,z1,plane=xy,twist=0,scale_top=1,divs=0) revolve([(r,z),...],segs=32) tube(pts,r=0.08) arc_tube(center,rx,rz,start,end,r)\n"
  "  sweep(prof2d,path3d) loft([(z,prof),...]) sheet(grid,t=0.05) gear(teeth,module,h,bore=) thread(r_min,r_maj,pitch,turns) text3d(s,size,depth) terrain(sx,sy,h,res=)\n"
  "  Image-to-3D (zero-dep PNG/JPEG/PPM/BMP): relief(path,depth=,mode=\"luma\"|\"depth\",w=,d=,max_h=,base_h=,res=,invert=,textured=) silhouette(path,w=,h=,thresh=,invert=,res=) image_revolve(path,h=,segs=,thresh=) visual_hull(front,side,w=,d=,h=,res=)\n"
  "  counterbore(r,depth,cb_r,cb_depth,segs=32) countersink(r,depth,cs_r,angle=90,segs=32) rib(len,h,thick) / gusset(w,h,thick)\n"
  "Ops:\n"
  "  add(b,at=) cut(b,at=) intersect(b) (or + - *) mirror(x|y|z) array(n,(dx,dy,dz)) radial(n,r=,axis=)\n"
  "  move(x,y,z) rot(rx,ry,rz,origin=) scale(s|sx,sy,sz) align(x|y|z,min|center|max,val) on(base) align_z0(z) flip()\n"
  "  bevel(vertical|horizontal|top_rim|bottom_rim|outer_rim|rim|convex|all,w,segs=1) fillet(same,segs=4)\n"
  "  shell(t,open_top=true) solidify(t,open_top=false) offset(t) inset(top,amt,depth=) subsurf(levels) smooth(angle=35) flat() bisect(normal,offset)\n"
  "  voronoi_fracture(cells=12,seed=0,gap=0.004,explode=0) wireframe_solid(r=0.02,segs=8,diagonals=false) array_curve(path3d,count=8,align=true,scale_end=1,twist=0)\n"
  "  screw(prof2d,turns=2,pitch=0.5,segs=32,scale_end=1) tree(height=4,seed=1,depth=3,spread=0.65,split=false) stairs(width=1.2,height=3,steps=14,style=\"straight\"|\"spiral\"|\"L\",rail=true)\n"
  "  window_frame(w=1.2,h=1.5,depth=0.14,mullions_x=2,mullions_y=2,split=false) door_frame(w=0.95,h=2.1,depth=0.14,open_deg=0,panels=2,split=false)\n"
  "  remesh(voxel_size=) decimate(ratio|faces=) unwrap() bake_ao(samples=32,radius=,strength=0.72) vcol_grad(axis=\"z\",low=,high=,contrast=) morph_target(target,name=,weight=0) repair() deform(bend|twist|taper|shear|noise,...) displace(amp=,freq=,seed=) slice(z) split_parts() join(...) scatter(part,n,seed=,faces=) gpu_scatter(surface,n=24,seed=1,scale_min=,scale_max=,min_dist=,max_slope=,exclude_r=) gpu_instances(list) units(\"mm\") del(\"name\")\n"
  "Hierarchy: pivot(\"center\"|\"base\"|(x,y,z)) parent(\"name\") node_rot(rx,ry,rz) anchor(at=(x,y,z),parent=,rot=)\n"
  "Animation: anim_track(target, clip=\"name\", interp=\"linear\"|\"step\"|\"cubic\", rot=[(t,(rx,ry,rz)),...], pos=[(t,(dx,dy,dz)),...], scale=[(t,(sx,sy,sz)),...], weights=[(t,[w0,w1]),...]) rig_clip(rig, \"walk\"|\"run\"|\"wave\"|\"idle\"|\"flap\", clip=, duration=, samples=)\n"
  "2D sketches: rect2d circle2d ellipse2d slot2d regpoly2d | fillet2d chamfer2d offset2d union2d cut2d\n"
  "Look: mat(\"preset\"|color=(r,g,b),texture=\"img.png|.jpg\",bump=,metallic=,roughness=,transmission=,ior=,thickness=,atten_dist=,atten_color=,iridescence=,irid_ior=,irid_thickness=,dispersion=,spec_factor=,spec_color=,diffuse_trans=,diffuse_trans_color=,unlit=,uv_scale=,uv_offset=,uv_rot=,clearcoat=,clearcoat_roughness=,sheen=,sheen_color=,sheen_roughness=,aniso=,aniso_rot=,wear=,dirt=,grime=,emissive=) mat_variant(\"name\", ...) ground(...) light(...) camera(at,look,fov=,name=) add_camera(at,look,fov=,name=) render(size=(w,h),spp=) clips(...)\n"
  "Checks & Kinematics: volume(p) bbox(p) clearance(a,b) swing_clear(a,b,origin=,axis=,deg=) slide_clear(a,b,dir=,dist=) section(p,z) features(p) assert <cond>[, \"msg\"]\n";

static const char SPEC_MATERIALS[] =
"Materials:\n"
"  mat(name, color=(r,g,b[,a]), texture=\"file.png|.jpg\" (PNG alpha cuts holes in leaves/fences), bump=\"file.png|.jpg\"|strength, bump_strength=, metallic=, roughness=, transmission=, ior=, thickness=, atten_dist=, atten_color=, iridescence=, irid_ior=, irid_thickness=, dispersion=, spec_factor=, spec_color=, diffuse_trans=, diffuse_trans_color=, unlit=, uv_scale=, uv_offset=, uv_rot=, clearcoat=, clearcoat_roughness=, sheen=, sheen_color=, sheen_roughness=, aniso=, aniso_rot=, wear=, dirt=, grime=, subsurface=, emissive=, emission=, shader=, color2=, scale=)\n"
"  mat_variant(\"VariantName\", [preset,] color=..., ...) attaches switchable glTF 2.0 KHR_materials_variants & OpenUSD variantSet liveries (preserved across QEM LOD0/1/2).\n"
"  Presets: steel brushed_steel chrome aluminum gold brass copper glass water plastic rubber ceramic wood walnut marble concrete fabric neon leather skin brick clay leaf windows alpine\n"
"  Color words tint presets (e.g. red_plastic, dark_walnut); CSS hex strings \"#cc2222\" supported.\n"
"  Shaders: checker noise marble wood gradient brick voronoi wave stripes alpine windows ripple\n";

static const char SPEC_SCENE[] =
"Scene & Lighting:\n"
"  light(\"area\"|\"point\"|\"spot\"|\"sun\", at=, look=|dir=, color=, power=W, size=)\n"
"  camera(at, look, fov=40, aperture=, focus=, ortho=false, name=, active=) / add_camera(at, look, fov=40, name=)\n"
"  world(top=, horizon=, bottom=, sun=, sun_strength=, fog=, physical=)\n"
"  ground(preset|color=, color2=, roughness=, metallic=, shader=, scale=)\n"
"  render(size=(w,h), spp=32, bounces=6, denoise=true, ground=true, transparent=false, fast=false, view=iso|quad|front|right|top)\n"
"  photo(...) sets warm studio window lighting and filmic tone mapping.\n";

static const char SPEC_ANIM[] =
"Animation, Physics & Rigging:\n"
"  render(frames=N, fps=30) sets t, frame, frames, fps per frame; clips(\"idle\",\"walk\",...) registers named clips.\n"
"  drop(parts, speed=(x,y,z), spin=(rx,ry,rz), bounce=0.2, friction=0.5, density=1000|mass=kg, gravity=9.81, floor=z): 6-DOF rigid-body physics (stills settle at rest; films animate from t=0; supports inst prefixes & pipe form).\n"
"  keys(t, [(t0,v0),(t1,v1,\"ease\")], ease=\"smooth\", loop=false|true|\"pingpong\"), follow(path3d, dist) -> (pos, yaw_deg, total_len)\n"
"  ease(x, \"smooth\"|\"linear\"|\"hold\"|\"in\"|\"out\"|\"bounce\"|\"spring\"), lerp(a,b,x)\n"
"  skeleton(\"biped\"|\"bird\"|\"quadruped\", size=1.7) pose(rig, bone=(rx,ry,rz)) cycle(rig, \"walk\"|\"run\"|\"idle\"|\"wave\"|\"flap\", n)\n"
"  reach(pose, \"foot_l\", target) part | bind(rig[, \"bone\"]) rig_clip(rig, \"walk\", clip=\"walk_cycle\", duration=1.2) -> glTF 2.0 skins[] + animations[]\n";

static const char SPEC_SCULTA[] =
"Sculta-Pipe Compatibility:\n"
"  Aliases: cube cylinder uvsphere tube_cyl lathe prism ngon helix text translate rotate chamfer hollow subdivide union subtract difference material instance remove unit\n"
"  Sculta primitives & ops: ellipsoid(rx,ry,rz), capsule(r,h), hull(a,b,...), solidify(t), bezier(pts), nurbs(pts), features(p), --critique, --view quad, --mode wire|section, --callouts, --fit H7/g6\n";

static const char SPEC_CLI[] =
"CLI & Agent-First MCP:\n"
"  bobc eval [--json|--full] [--visibility] [--strict|--no-strict] [--critique] [--out f.TYPE]... [--quantize] [--lod 0.5,0.25] [--out-dir DIR] [--ext EXT]...\n"
"            [--draw f.svg] [--callouts] [--fit SPEC] [--render f.png|.gif|.y4m] [--camera NAME] [--mat-variant NAME] [--anim-time SEC] [--anim-clip NAME] [--animate] [--fast] [--aa] [--transparent] [--turntable] [--preview]\n"
"            [--view quad|iso|front|right|top] [--mode draft|wire|section|pbr] [--scene] [--merge] [--spp N] [--size WxH] [--frames N] [--fps F]\n"
"            [--max-mem MB] [--set k=v]... [--variant \"a=1;b=2\"]... [file|-]\n"
"  bobc verify [--min-wall W] [--max-size XxYxZ] [--no-overlap] [--require-visible] [--max-overhang PCT] [--min-vol V] [--max-vol V] [--json] [file|-]\n"
"  bobc audit [--fix] [--out FILE] [--lod R1,R2] [--max-tris N] [--max-parts N] [--ground-tol M] [--json] [file|-] (0-100 craftsmanship & auto-fix gate)\n"
"  bobc bom [--unit m|cm|mm|in|ft] [--density D] [--json] [file|-]\n"
"  bobc diff [--json] OLD.pipe NEW.pipe\n"
"  bobc sweep --param NAME --range MIN:MAX[:STEPS] [--target-vol V] [--part NAME] [--json] [file|-]\n"
"  bobc serve FILE.pipe [--port 8080] [--view iso|quad|front|top|right] [--mode draft|wire|section|pbr]\n"
"  bobc render --out f.png|.gif|.y4m [--camera NAME] [--mat-variant NAME] [--anim-time SEC] [--anim-clip NAME] [--animate] [--fast] [--aa] [--transparent] [--turntable] [--frames N] [--fps F] [options] [file|-]\n"
"  bobc draw --out f.svg [--callouts] [--fit H7] [file|-]\n"
"  bobc lint [--critique] [--json] [file|-]\n"
"  bobc inspect [--json] FILE.(glb|gltf|stl|obj|3mf|ply|off)\n"
"  bobc convert IN [-o OUT1[,OUT2...]] [OUT...] [--repair] [--scale S] [--center] [--lod 0.5,0.25] [--json]\n"
"  bobc serve FILE [--port 8765] [--view quad] (live hot-reload browser UI + warm loopback HTTP REST API: POST /api/eval, POST /api/verify, GET /api/bom)\n"
"  bobc batch [--root DIR] [--max-mem MB] (ultra-fast persistent Shell NDJSON runner: 1 JSON command per line, zero JSON-RPC boilerplate, warm LRU cache)\n"
"  bobc doctor [--json] (native runtime diagnostics: ABI, SIMD tier, build mode, MCP tools, batch/REST APIs, export codecs)\n"
"  bobc mcp [--root DIR] [--max-mem MB] (Node-free sandboxed dual-framing stdio MCP server with 12 Agent-First tools including single-turn `batch`)\n"
"  bobc spec [topic] (topics: materials, scene, anim, rig, sculta, agent, cli, all, gbnf)\n";

static const char SPEC_AGENT[] =
"Agent-First CAD Workflow (4 Ultra-Fast Control Channels):\n"
"  - Channel A (Fastest IPC — Shell NDJSON): `bobc batch --root ./project --max-mem 256` reads 1 JSON line per op (`{\"cmd\":\"eval\",\"script\":\"...\"}`, `verify`, `bom`, `export`, `render`, `sweep`) in one warm process with zero JSON-RPC boilerplate.\n"
"  - Channel B (Single-Turn MCP): `bobc mcp --root ./project --max-mem 256` exposes 12 tools including `batch(calls=[...], stop_on_error=true)` to execute an entire eval->verify->bom->export pipeline in ONE MCP round-trip.\n"
"  - Channel C (Warm Loopback HTTP REST + Live Preview): `bobc serve model.pipe --port 8765` accepts raw `.pipe` scripts via `POST /api/eval`, `POST /api/verify?no_overlap=1&require_visible=1`, `GET /api/bom?unit=mm`, `GET /api/model.glb`, updating the browser preview simultaneously.\n"
"  - Channel D (Zero-IPC Shared Library FFI): Link or ctypes/P/Invoke `libbobc.so` / `libbobc.dylib` / `bobc.dll` directly (see `examples/blender_bridge.py`, `examples/unity_bobc.cs`, `examples/godot_bobc.gd`, `examples/defold_bobc.lua`).\n"
"  Workflow:\n"
"  1. Discover grammar/ops: `spec` (topic=\"gbnf\" for constrained decoding, or \"materials\"/\"scene\"/\"sculta\"/\"agent\").\n"
"  2. Checkpoint before risky edits: `tx(action=\"checkpoint\", tag=\"v1\")`; undo/rollback in O(1) if needed.\n"
"  3. Iterate cheaply: `eval(old_text=..., new_text=..., set={...})` returns semantic diff (dVol, dTris) & preserves last valid scene on error.\n"
"  4. Verify DFM contract: `verify(require_watertight=true, min_wall=0.05, max_size=[1,1,1], no_overlap=true, require_visible=true, max_overhang_pct=20)` -> checks + repair hints.\n"
"  5. Spatial metrology & kinematics: `measure(part_a=..., part_b=...)`, `measure(all_pairs=true)`, `swing_clear(...)`, `slide_clear(...)`.\n"
"  6. Engineering BOM & mass: `bom(unit=\"mm\", density_g_cm3=...)` -> per-part mass_g, volume_cm3, surface_area_cm2, assembly COM.\n"
"  7. Parametric optimization: `sweep(param=\"r\", min=0.2, max=0.8, target_volume=1.5, apply=true)` solves exact parameter by bisection.\n"
"  8. Multimodal vision & visibility: `inspect(visibility=true, view=\"all\"|\"iso\")` reports per-part visible pixel % across 4 views (zero vision tokens); `render(view=\"quad\", mode=\"draft\", aa=true, transparent=true, inline_image=true)` returns crisp 2x SSAA inline MCP base64 PNG.\n"
"  9. Game/video/CAD delivery: GLB exports shared vertices, smooth crease normals, TEXCOORD_0 UVs, 16-bit indices, PBR emissive/blend for Blender/Unity/Unreal/Godot/Defold; `--lod 0.5,0.25` emits LOD chains; `--turntable` renders 360-deg GIF/Y4M.\n";

static const char GBNF_GRAMMAR[] =
"# Bob-C / Sculta-Pipe Formal GBNF Grammar (for constrained LLM decoding)\n"
"root        ::= stmt*\n"
"stmt        ::= ws (def-stmt | assert-stmt | assign-stmt | expr) ws (\"\\n\" | \";\" | \"\")\n"
"def-stmt    ::= \"def\" ws ident \"(\" ws param-list? ws \")\" ws \"=\" ws expr\n"
"assert-stmt ::= \"assert\" ws expr (ws \",\" ws string)?\n"
"assign-stmt ::= ident ws \"=\" ws expr\n"
"param-list  ::= param (ws \",\" ws param)*\n"
"param       ::= ident (ws \"=\" ws expr)?\n"
"expr        ::= pipe-expr (ws \"if\" ws or-expr ws \"else\" ws expr)?\n"
"pipe-expr   ::= or-expr (ws \"|\" ws or-expr)*\n"
"or-expr     ::= and-expr (ws \"or\" ws and-expr)*\n"
"and-expr    ::= not-expr (ws \"and\" ws not-expr)*\n"
"not-expr    ::= \"not\" ws not-expr | cmp-expr\n"
"cmp-expr    ::= add-expr (ws (\"==\" | \"!=\" | \"<=\" | \">=\" | \"<\" | \">\") ws add-expr)*\n"
"add-expr    ::= mul-expr (ws (\"+\" | \"-\") ws mul-expr)*\n"
"mul-expr    ::= unary-expr (ws (\"*\" | \"//\" | \"/\" | \"%\") ws unary-expr)*\n"
"unary-expr  ::= (\"-\" | \"+\") unary-expr | pow-expr\n"
"pow-expr    ::= primary (ws \"**\" ws unary-expr)?\n"
"primary     ::= (number | string | \"true\" | \"false\" | call | ident | list-or-comp | tuple) subscript*\n"
"call        ::= ident \"(\" ws arg-list? ws \")\"\n"
"arg-list    ::= arg (ws \",\" ws arg)*\n"
"arg         ::= (ident ws \"=\" ws)? expr\n"
"comp-vars   ::= ident (ws \",\" ws ident)* | \"(\" ws ident (ws \",\" ws ident)* ws \")\"\n"
"comp-clause ::= \"for\" ws comp-vars ws \"in\" ws pipe-expr\n"
"list-or-comp ::= \"[\" ws (expr (ws comp-clause (ws comp-clause)* (ws \"if\" ws expr)? | (ws \",\" ws expr)*) )? ws \"]\"\n"
"tuple       ::= \"(\" ws (expr (ws \",\" ws expr)*)? ws \")\"\n"
"subscript   ::= \"[\" ws expr? (ws \":\" ws expr?)? ws \"]\"\n"
"ident       ::= [a-zA-Z_] [a-zA-Z0-9_]*\n"
"number      ::= [0-9]+ (\".\" [0-9]+)? ([eE] [+-]? [0-9]+)?\n"
"string      ::= \"\\\"\" [^\"\\\\\\n]* \"\\\"\" | \"'\" [^'\\\\\\n]* \"'\"\n"
"ws          ::= ([ \\t] | \"#\" [^\\n]*)*\n";

const char *bobc_spec_text(const char *topic) {
    if (!topic || !topic[0]) return SPEC_CORE;
    if (strcmp(topic, "gbnf") == 0) return GBNF_GRAMMAR;
    if (strcmp(topic, "materials") == 0 || strcmp(topic, "mat") == 0) return SPEC_MATERIALS;
    if (strcmp(topic, "scene") == 0 || strcmp(topic, "light") == 0 || strcmp(topic, "camera") == 0) return SPEC_SCENE;
    if (strcmp(topic, "anim") == 0 || strcmp(topic, "rig") == 0) return SPEC_ANIM;
    if (strcmp(topic, "sculta") == 0) return SPEC_SCULTA;
    if (strcmp(topic, "cli") == 0) return SPEC_CLI;
    if (strcmp(topic, "agent") == 0 || strcmp(topic, "mcp") == 0) return SPEC_AGENT;
    if (strcmp(topic, "gear") == 0) return "gear(teeth, module=1, h=1, pressure_angle=20, bore=0): involute spur gear centered at z=0, tooth 0 on +X.\n";
    if (strcmp(topic, "thread") == 0) return "thread(r_minor, r_major=1.15*r_minor, pitch=0.3*r_minor, turns=4, segs=28): helical screw thread z=0..pitch*turns.\n";
    if (strcmp(topic, "bevel") == 0 || strcmp(topic, "fillet") == 0) return "bevel(vertical|horizontal|top_rim|bottom_rim|outer_rim|rim|convex|all, w, segs=1); fillet defaults segs=4.\n";
    return SPEC_CORE;
}

const char *bobc_gbnf_grammar(void) {
    return GBNF_GRAMMAR;
}
