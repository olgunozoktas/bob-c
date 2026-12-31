#ifndef BOBC_INTERNAL_H
#define BOBC_INTERNAL_H

#include "bobc/bobc.h"
#include "core/checked.h"
#include "core/platform.h"

/* =========================================================================
 * Vector & Matrix Math (double precision for geometry, float for preview)
 * ========================================================================= */

typedef struct { double x, y; } bobc_v2;
typedef struct { double x, y, z; } bobc_v3;
typedef struct { double m[16]; } bobc_mat4;

static inline bobc_v3 v3(double x, double y, double z) { return (bobc_v3){x, y, z}; }
static inline bobc_v3 v3_add(bobc_v3 a, bobc_v3 b) { return v3(a.x + b.x, a.y + b.y, a.z + b.z); }
static inline bobc_v3 v3_sub(bobc_v3 a, bobc_v3 b) { return v3(a.x - b.x, a.y - b.y, a.z - b.z); }
static inline bobc_v3 v3_mul(bobc_v3 a, double s) { return v3(a.x * s, a.y * s, a.z * s); }
static inline bobc_v3 v3_neg(bobc_v3 a) { return v3(-a.x, -a.y, -a.z); }
static inline double v3_dot(bobc_v3 a, bobc_v3 b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
static inline bobc_v3 v3_cross(bobc_v3 a, bobc_v3 b) {
    return v3(a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x);
}
static inline double v3_len2(bobc_v3 a) { return v3_dot(a, a); }
static inline double v3_len(bobc_v3 a) { return sqrt(v3_len2(a)); }
static inline bobc_v3 v3_norm(bobc_v3 a) {
    double l = v3_len(a);
    return l > 1e-18 ? v3_mul(a, 1.0 / l) : v3(0.0, 0.0, 1.0);
}
static inline bobc_v3 v3_lerp(bobc_v3 a, bobc_v3 b, double t) {
    return v3(a.x + (b.x - a.x) * t, a.y + (b.y - a.y) * t, a.z + (b.z - a.z) * t);
}
static inline bobc_v3 v3_min(bobc_v3 a, bobc_v3 b) {
    return v3(a.x < b.x ? a.x : b.x, a.y < b.y ? a.y : b.y, a.z < b.z ? a.z : b.z);
}
static inline bobc_v3 v3_max(bobc_v3 a, bobc_v3 b) {
    return v3(a.x > b.x ? a.x : b.x, a.y > b.y ? a.y : b.y, a.z > b.z ? a.z : b.z);
}

/* =========================================================================
 * Context, Budget-Tracked Allocator & Pure-Op Content Cache
 * ========================================================================= */

typedef struct bobc_cache_entry bobc_cache_entry_t;
typedef struct bobc_texture bobc_texture_t;

struct bobc_ctx {
    bobc_allocator_t alloc;
    bobc_budget_t budget;
    bobc_asset_loader_t assets;
    bool has_assets;
    bobc_simd_tier_t simd_tier;

    size_t current_bytes;
    size_t peak_bytes;
    uint64_t alloc_count;
    uint64_t free_count;

    /* Incremental pure-op mesh cache (LRU bounded by budget.max_cache_bytes) */
    bobc_cache_entry_t *cache_head;
    bobc_cache_entry_t *cache_tail;
    size_t cache_bytes;
    uint64_t cache_hits;
    uint64_t cache_misses;

    /* Context-owned interned decoded image textures (deduplicated by content hash) */
    bobc_texture_t **textures;
    size_t tex_count;
    size_t tex_cap;

#ifdef BOBC_STATIC_MUSL
    void *bin_head[12];
    void *slab_head;
    uint8_t *slab_cur;
    size_t slab_rem;
    uint32_t slab_count;
    size_t pool_bytes;
    bool using_musl_pool;
#endif
};

void *bobc_alloc(bobc_ctx_t *ctx, size_t size);
void *bobc_calloc(bobc_ctx_t *ctx, size_t count, size_t elem_size);
void *bobc_realloc(bobc_ctx_t *ctx, void *ptr, size_t old_size, size_t new_size);
void bobc_free(bobc_ctx_t *ctx, void *ptr, size_t size);
char *bobc_strdup(bobc_ctx_t *ctx, const char *s);

/* Dynamic byte buffer */
typedef struct {
    uint8_t *data;
    size_t len;
    size_t cap;
    bobc_ctx_t *ctx;
} bobc_buf_t;

bool bobc_buf_init(bobc_buf_t *b, bobc_ctx_t *ctx, size_t initial_cap);
void bobc_buf_free(bobc_buf_t *b);
bool bobc_buf_reserve(bobc_buf_t *b, size_t extra);
bool bobc_buf_append(bobc_buf_t *b, const void *src, size_t n);
bool bobc_buf_printf(bobc_buf_t *b, const char *fmt, ...);
bobc_status_t bobc_writer_write_all(bobc_writer_t *w, const uint8_t *data, size_t len);
bobc_status_t bobc_writer_printf(bobc_writer_t *w, const char *fmt, ...);

/* =========================================================================
 * SIMD Dispatch Operations
 * ========================================================================= */

void bobc_simd_transform_verts(
    bobc_simd_tier_t tier,
    double *vx, double *vy, double *vz, uint32_t count,
    const double m[12]); /* 3x4 affine matrix row-major */

void bobc_simd_compute_bbox(
    bobc_simd_tier_t tier,
    const double *vx, const double *vy, const double *vz, uint32_t count,
    double out_min[3], double out_max[3]);

void bobc_simd_tonemap_rgba8(
    bobc_simd_tier_t tier,
    const float *hdr_rgba, uint8_t *out_rgba8, uint32_t pixel_count,
    float exposure, int tonemap_mode);

/* Intersect 1 ray against `count` contiguous SoA triangles; returns hit index [0..count-1] or -1.
 * Updates *io_best_t, *out_u, *out_v on closer hit in (1e-4f, *io_best_t). */
int32_t bobc_simd_intersect_tris_f32(
    bobc_simd_tier_t tier,
    const float ro[3], const float rd[3],
    const float *v0x, const float *v0y, const float *v0z,
    const float *e1x, const float *e1y, const float *e1z,
    const float *e2x, const float *e2y, const float *e2z,
    uint32_t count,
    float *io_best_t, float *out_u, float *out_v, bool any_hit);

/* =========================================================================
 * Material, Light, World, Rig & Mesh Representation (SoA + RefCounted CoW)
 * ========================================================================= */

typedef enum {
    BOBC_SHADER_NONE = 0,
    BOBC_SHADER_CHECKER,
    BOBC_SHADER_NOISE,
    BOBC_SHADER_MARBLE,
    BOBC_SHADER_WOOD,
    BOBC_SHADER_GRADIENT,
    BOBC_SHADER_BRICK,
    BOBC_SHADER_VORONOI,
    BOBC_SHADER_WAVE,
    BOBC_SHADER_STRIPES,
    BOBC_SHADER_ALPINE,
    BOBC_SHADER_WINDOWS,
    BOBC_SHADER_RIPPLE
} bobc_shader_t;

struct bobc_texture {
    bobc_ctx_t *ctx;
    uint32_t refcount;
    uint32_t width;
    uint32_t height;
    uint8_t *rgba;       /* width * height * 4 bytes, sRGB RGBA8 */
    uint8_t *png_bytes;  /* optional original PNG or JPEG bytes for direct GLB embedding */
    size_t png_len;
    bool is_jpeg;
    uint64_t hash;
};

void bobc_textures_clear(bobc_ctx_t *ctx);

typedef struct bobc_material {
    char name[64];
    float color[4];      /* sRGB 0..1 */
    float color2[4];
    float emissive[3];
    float emission;
    float metallic;
    float roughness;
    float transmission;
    float ior;
    float thickness;         /* KHR_materials_volume thicknessFactor (meters) */
    float atten_dist;        /* KHR_materials_volume attenuationDistance (meters) */
    float atten_color[3];    /* KHR_materials_volume attenuationColor (sRGB 0..1) */
    float iridescence;       /* KHR_materials_iridescence iridescenceFactor (0..1) */
    float irid_ior;          /* KHR_materials_iridescence iridescenceIor (default 1.3) */
    float irid_thickness;    /* KHR_materials_iridescence iridescenceThicknessMaximum (nm) */
    float dispersion;        /* KHR_materials_dispersion (20 / Abbe_number, >= 0) */
    float spec_factor;       /* KHR_materials_specular specularFactor (default 1.0) */
    float spec_color[3];     /* KHR_materials_specular specularColorFactor (sRGB 0..1, default 1,1,1) */
    float diffuse_trans;     /* KHR_materials_diffuse_transmission factor (0..1, backlit translucency) */
    float diffuse_trans_color[3]; /* KHR_materials_diffuse_transmission color (sRGB 0..1) */
    bool has_diffuse_trans_color;
    bool unlit;              /* KHR_materials_unlit (bypass PBR lighting attenuation) */
    float uv_offset[2];      /* KHR_texture_transform offset [u, v] */
    float uv_scale[2];       /* KHR_texture_transform scale [su, sv] (default 1, 1) */
    float uv_rot_deg;        /* KHR_texture_transform rotation in degrees */
    float clearcoat;
    float clearcoat_roughness; /* <0 = auto (clamp(roughness*0.25, 0.03, 0.25)) */
    float sheen;
    float sheen_roughness;     /* <0 = auto (0.45) */
    float sheen_color[3];      /* sRGB 0..1 when has_sheen_color */
    bool has_sheen_color;
    float subsurface;
    float sss_radius;
    float wear;
    float dirt;
    float grime;
    float aniso;
    float aniso_rot_deg;       /* KHR_materials_anisotropy rotation in degrees */
    float round_r;
    float scale;
    float bump;
    float lit;
    float snow_z;
    bobc_shader_t shader;
    bool has_fur;
    float fur_length;
    float fur_density;
    float fur_thick;
    float fur_curl;
    float fur_tip[3];
    bobc_texture_t *tex;
    bobc_texture_t *bump_tex;
    bool is_set;
} bobc_material_t;

void bobc_material_default(bobc_material_t *m);
void bobc_material_apply_preset(bobc_material_t *m, const char *preset_name);
double bobc_material_density_g_cm3(const bobc_material_t *m);

typedef enum {
    BOBC_LIGHT_AREA = 0,
    BOBC_LIGHT_POINT,
    BOBC_LIGHT_SPOT,
    BOBC_LIGHT_SUN
} bobc_light_kind_t;

typedef struct bobc_light {
    bobc_light_kind_t kind;
    double at[3];
    double dir[3];
    double look[3];
    bool has_look;
    float color[3];
    double power;
    double size_w;
    double size_h;
    double radius;
    double angle_deg;
    double blend;
} bobc_light_t;

typedef struct bobc_world {
    float top[3];
    float horizon[3];
    float bottom[3];
    float sun_dir[3];
    float sun_color[3];
    float sun_strength;
    float sun_size_deg;
    float fog_density;
    float fog_height;
    float fog_color[3];
    float snow_amount;
    float rain_amount;
    float wind[3];
    float physical_haze;
    bool has_sun;
    bool has_custom;
    bool photo_mode;
    bool studio_softbox;
} bobc_world_t;

/* Skeleton & Rigging */
#define BOBC_MAX_BONES 64

typedef struct bobc_bone {
    char name[32];
    int32_t parent; /* -1 for root */
    double head[3];
    double tail[3];
    double posed_head[3];
    double posed_tail[3];
    double rot_deg[3];
    double shift[3];
    double posed_mat[9];
    bool is_socket;
} bobc_bone_t;

typedef struct bobc_rig {
    uint32_t bone_count;
    bobc_bone_t bones[BOBC_MAX_BONES];
    char kind[24];
    double size;
    double root_move[3];
} bobc_rig_t;

/* Hardware GPU Instancing Transform (glTF 2.0 EXT_mesh_gpu_instancing) */
typedef struct bobc_instance {
    float pos[3];     /* Z-up translation offset */
    float rot_deg[3]; /* Z-up Euler XYZ degrees */
    float scale[3];   /* Z-up non-uniform scale */
} bobc_instance_t;

#define BOBC_MAX_MORPH_TARGETS 16u
#define BOBC_MAX_MAT_VARIANTS  8u

/* glTF 2.0 KHR_materials_variants entry */
typedef struct bobc_mat_variant {
    char name[48];
    bobc_material_t mat;
} bobc_mat_variant_t;

/* glTF 2.0 Morph Target / Blend Shape (deltas in Bob-C Z-up coords, arrays length vert_cap) */
typedef struct bobc_morph_target {
    char name[48];
    float *dx;
    float *dy;
    float *dz;
    float default_weight;
} bobc_morph_target_t;

/* Reference-counted SoA Mesh */
struct bobc_mesh {
    bobc_ctx_t *ctx;
    uint32_t refcount;
    uint64_t content_hash;

    /* Structure-of-Arrays vertices (double precision) */
    double *vx;
    double *vy;
    double *vz;
    float *uv_u;
    float *uv_v;
    float *vc_r;         /* optional linear vertex color R (glTF COLOR_0) */
    float *vc_g;         /* optional linear vertex color G */
    float *vc_b;         /* optional linear vertex color B */
    uint32_t vert_count;
    uint32_t vert_cap;

    /* Triangles (SoA indices + face tags) */
    uint32_t *i0;
    uint32_t *i1;
    uint32_t *i2;
    uint8_t *face_tag; /* semantic tag: 0=side, 1=top, 2=bottom, 3=bevel, 4=hole */
    uint32_t tri_count;
    uint32_t tri_cap;

    /* Optional skinning weights (4 bones per vertex) */
    uint16_t *bone_idx;   /* vert_count * 4 */
    float *bone_weight;   /* vert_count * 4 */
    bool has_skin;
    bobc_rig_t *bound_rig;

    /* Optional GPU instancing array (EXT_mesh_gpu_instancing) */
    bobc_instance_t *instances;
    uint32_t instance_count;

    /* Optional glTF 2.0 Morph Targets / Blend Shapes (deltas in Bob-C Z-up coords, length vert_cap) */
    struct bobc_morph_target *morphs;
    uint32_t morph_count;

    /* Optional glTF 2.0 KHR_materials_variants switchable materials */
    bobc_mat_variant_t *mat_variants;
    uint32_t mat_variant_count;

    /* Cached bounding box & invariants */
    double bbox_min[3];
    double bbox_max[3];
    bool bbox_valid;

    bool smooth_shading;
    double smooth_angle_deg;
    bobc_material_t mat;

    /* Metadata for GLB hierarchy / pivot */
    char group_path[128];
    char node_parent[128];
    bobc_pivot_mode_t pivot_mode;
    double custom_pivot[3];
    double node_rot_deg[3];
    bool has_custom_pivot;
    bool is_anchor;
    bool has_uvs;
    bool has_vcol;
};

/* Mesh lifecycle */
bobc_mesh_t *bobc_mesh_new(bobc_ctx_t *ctx, uint32_t vcap, uint32_t tcap);
bobc_mesh_t *bobc_mesh_retain(bobc_mesh_t *m);
void bobc_mesh_release(bobc_mesh_t *m);
bobc_mesh_t *bobc_mesh_clone(const bobc_mesh_t *m);
void bobc_instance_matrix(const bobc_instance_t *inst, double out_mat[12]);
bool bobc_mesh_reserve_verts(bobc_mesh_t *m, uint32_t need);
bool bobc_mesh_reserve_tris(bobc_mesh_t *m, uint32_t need);
uint32_t bobc_mesh_add_vert(bobc_mesh_t *m, double x, double y, double z);
bool bobc_mesh_add_tri(bobc_mesh_t *m, uint32_t a, uint32_t b, uint32_t c, uint8_t tag);
bool bobc_mesh_add_quad(bobc_mesh_t *m, uint32_t a, uint32_t b, uint32_t c, uint32_t d, uint8_t tag);
void bobc_mesh_update_bbox(bobc_mesh_t *m);
void bobc_mesh_rehash(bobc_mesh_t *m);
void bobc_mesh_weld(bobc_mesh_t *m, double tol);
void bobc_mesh_flip_winding(bobc_mesh_t *m);
void bobc_mesh_transform(bobc_mesh_t *m, const double mat[12]);
bobc_v3 *bobc_mesh_compute_corner_normals(bobc_ctx_t *ctx, const bobc_mesh_t *m, bool gltf_yup);

/* Cache lookup/store for incremental evaluation */
bobc_mesh_t *bobc_cache_get(bobc_ctx_t *ctx, uint64_t key);
void bobc_cache_put(bobc_ctx_t *ctx, uint64_t key, bobc_mesh_t *mesh);
void bobc_cache_clear(bobc_ctx_t *ctx);

/* =========================================================================
 * Formally Contracted Kernel (src/kernel/)
 * ========================================================================= */

typedef struct {
    bool in_range;
    bool closed;
    uint32_t boundary_edges;
    uint32_t non_manifold_edges;
    uint32_t degenerate_tris;
    uint32_t open_edge_v0;
    uint32_t open_edge_v1;
    bool has_open_edge;
} bobc_closed_result_t;

bobc_closed_result_t bobc_kernel_check_closed(
    bobc_ctx_t *ctx,
    const uint32_t *i0, const uint32_t *i1, const uint32_t *i2,
    uint32_t tri_count, uint32_t vert_count);

/* Exact glTF 2.0 binary container layout matching Bndrwe/bob/kernel/specs/Lib.antt */
bobc_status_t bobc_kernel_pack_glb(
    const uint8_t *json, uint32_t json_len,
    const uint8_t *bin, uint32_t bin_len,
    bobc_writer_t *writer);

/* Full topological + geometric + craftsmanship report */
bobc_status_t bobc_kernel_compute_invariants(
    bobc_ctx_t *ctx,
    const bobc_mesh_t *mesh,
    const char *name,
    bobc_part_report_t *out);

/* =========================================================================
 * 2D Sketch representation
 * ========================================================================= */

typedef struct {
    bobc_v2 *pts;
    uint32_t count;
    uint32_t cap;
} bobc_loop2d_t;

typedef struct {
    bobc_ctx_t *ctx;
    bobc_loop2d_t *loops;
    uint32_t loop_count;
    uint32_t loop_cap;
} bobc_sketch2d_t;

bobc_sketch2d_t *bobc_sketch_new(bobc_ctx_t *ctx);
bobc_sketch2d_t *bobc_sketch_clone(const bobc_sketch2d_t *s);
void bobc_sketch_free(bobc_sketch2d_t *s);
bool bobc_sketch_add_loop(bobc_sketch2d_t *s, const bobc_v2 *pts, uint32_t n);
bobc_sketch2d_t *bobc_sketch_rect(bobc_ctx_t *ctx, double w, double h, double cx, double cy, double r, int segs);
bobc_sketch2d_t *bobc_sketch_circle(bobc_ctx_t *ctx, double r, double cx, double cy, int segs);
bobc_sketch2d_t *bobc_sketch_ellipse(bobc_ctx_t *ctx, double rx, double ry, double cx, double cy, int segs);
bobc_sketch2d_t *bobc_sketch_slot(bobc_ctx_t *ctx, double len, double width, double cx, double cy, int segs);
bobc_sketch2d_t *bobc_sketch_regpoly(bobc_ctx_t *ctx, int n, double r, double cx, double cy, double rot_deg);
bobc_sketch2d_t *bobc_sketch_fillet(const bobc_sketch2d_t *s, double r, int segs);
bobc_sketch2d_t *bobc_sketch_chamfer(const bobc_sketch2d_t *s, double d);
bobc_sketch2d_t *bobc_sketch_offset(const bobc_sketch2d_t *s, double d);
bobc_sketch2d_t *bobc_sketch_bool(const bobc_sketch2d_t *a, const bobc_sketch2d_t *b, int op); /* 0=union,1=cut,2=inter */
bool bobc_triangulate_indexed_loops_2d(
    bobc_ctx_t *ctx,
    const bobc_v2 *pts,
    const uint32_t *loop_vids,
    const uint32_t *loop_offs,
    const uint32_t *loop_lens,
    uint32_t nloops,
    uint32_t **out_tris,
    uint32_t *out_tri_count,
    size_t *out_tris_bytes);

/* =========================================================================
 * Geometry Primitives, CSG, Modifiers & Spatial Queries (src/geom/)
 * ========================================================================= */

bobc_mesh_t *bobc_prim_box(bobc_ctx_t *ctx, double sx, double sy, double sz);
bobc_mesh_t *bobc_prim_cyl(bobc_ctx_t *ctx, double r, double h, int segs, int axis);
bobc_mesh_t *bobc_prim_cone(bobc_ctx_t *ctx, double r0, double r1, double h, int segs, int axis);
bobc_mesh_t *bobc_prim_sphere(bobc_ctx_t *ctx, double r, int segs, int rings);
bobc_mesh_t *bobc_prim_icosphere(bobc_ctx_t *ctx, double r, int subdiv);
bobc_mesh_t *bobc_prim_torus(bobc_ctx_t *ctx, double R, double r, int segs, int rings);
bobc_mesh_t *bobc_prim_pipe(bobc_ctx_t *ctx, double ro, double ri, double h, int segs, int axis);
bobc_mesh_t *bobc_prim_plane(bobc_ctx_t *ctx, double sx, double sy);
bobc_mesh_t *bobc_prim_extrude2d(bobc_ctx_t *ctx, const bobc_sketch2d_t *sk, double z0, double z1, int plane_axis);
bobc_mesh_t *bobc_prim_extrude2d_ex(bobc_ctx_t *ctx, const bobc_sketch2d_t *sk, double z0, double z1, int plane_axis, double twist_deg, double scale_top, int divs);
bobc_mesh_t *bobc_prim_revolve(bobc_ctx_t *ctx, const bobc_v2 *rz_pts, uint32_t n, int segs);
bobc_mesh_t *bobc_prim_tube(bobc_ctx_t *ctx, const bobc_v3 *pts, uint32_t n, const double *radii, int segs, bool closed);
bobc_mesh_t *bobc_prim_arc_tube(bobc_ctx_t *ctx, bobc_v3 center, double rx, double rz, double start_deg, double end_deg, double r, int segs, int ring_segs);
bobc_mesh_t *bobc_prim_sweep(bobc_ctx_t *ctx, const bobc_v2 *prof, uint32_t prof_n, const bobc_v3 *path, uint32_t path_n, const double *scales, double twist_deg, bool closed, bool has_up, bobc_v3 up);
bobc_mesh_t *bobc_prim_loft(bobc_ctx_t *ctx, const bobc_v3 *const *profiles, const uint32_t *counts, uint32_t n_sec, int segs);
bobc_mesh_t *bobc_prim_sheet(bobc_ctx_t *ctx, const bobc_v3 *grid, uint32_t rows, uint32_t cols, double thickness, bool wrap_u);
bobc_mesh_t *bobc_prim_gear(bobc_ctx_t *ctx, int teeth, double module, double h, double pressure_deg, double bore);
bobc_mesh_t *bobc_prim_thread(bobc_ctx_t *ctx, double r_minor, double r_major, double pitch, double turns, int segs);
bobc_mesh_t *bobc_prim_text3d(bobc_ctx_t *ctx, const char *text, double size, double depth);
bobc_mesh_t *bobc_prim_terrain(bobc_ctx_t *ctx, double sx, double sy, double height, int res, uint32_t seed, int octaves, bool ridged);
bobc_mesh_t *bobc_prim_ellipsoid(bobc_ctx_t *ctx, double rx, double ry, double rz, int segs, int rings);
bobc_mesh_t *bobc_prim_capsule(bobc_ctx_t *ctx, double r, double h, int segs, int rings);
bobc_mesh_t *bobc_prim_convex_hull(bobc_ctx_t *ctx, const bobc_v3 *pts, uint32_t count);
bobc_mesh_t *bobc_prim_counterbore(bobc_ctx_t *ctx, double r, double depth, double cb_r, double cb_depth, int segs);
bobc_mesh_t *bobc_prim_countersink(bobc_ctx_t *ctx, double r, double depth, double cs_r, double angle_deg, int segs);
bobc_mesh_t *bobc_prim_rib(bobc_ctx_t *ctx, double len, double height, double thick);

/* CSG Booleans (Localized patch + exact fallback + perturbation retry) */
typedef enum {
    BOBC_CSG_UNION = 0,
    BOBC_CSG_CUT = 1,
    BOBC_CSG_INTERSECT = 2
} bobc_csg_op_t;

bobc_mesh_t *bobc_csg_boolean(bobc_ctx_t *ctx, const bobc_mesh_t *a, const bobc_mesh_t *b, bobc_csg_op_t op);
bobc_mesh_t *bobc_csg_batch(bobc_ctx_t *ctx, const bobc_mesh_t *base, bobc_mesh_t *const *tools, uint32_t count, bobc_csg_op_t op);
bobc_mesh_t *bobc_csg_smooth(bobc_ctx_t *ctx, const bobc_mesh_t *a, const bobc_mesh_t *b, bobc_csg_op_t op, double r, double voxel_size);

/* Modifiers */
bobc_mesh_t *bobc_op_join(bobc_ctx_t *ctx, bobc_mesh_t *const *meshes, uint32_t count);
bobc_mesh_t *bobc_op_mirror(bobc_ctx_t *ctx, const bobc_mesh_t *m, int axis, bool keep_original);
bobc_mesh_t *bobc_op_bevel(bobc_ctx_t *ctx, const bobc_mesh_t *m, const char *selector, double width, int segs);
bobc_mesh_t *bobc_op_shell(bobc_ctx_t *ctx, const bobc_mesh_t *m, double thickness, bool open_top);
bobc_mesh_t *bobc_op_offset(bobc_ctx_t *ctx, const bobc_mesh_t *m, double d);
bobc_mesh_t *bobc_op_inset(bobc_ctx_t *ctx, const bobc_mesh_t *m, const char *selector, double amt, double depth);
bobc_mesh_t *bobc_op_subsurf(bobc_ctx_t *ctx, const bobc_mesh_t *m, int levels);
bobc_mesh_t *bobc_op_bisect(bobc_ctx_t *ctx, const bobc_mesh_t *m, bobc_v3 normal, double offset);
bobc_mesh_t *bobc_op_decimate(bobc_ctx_t *ctx, const bobc_mesh_t *m, double ratio, uint32_t target_faces);
bobc_mesh_t *bobc_op_remesh(bobc_ctx_t *ctx, const bobc_mesh_t *m, double voxel_size);
bobc_mesh_t *bobc_op_unwrap(bobc_ctx_t *ctx, const bobc_mesh_t *m, double angle_deg, double margin);
bobc_mesh_t *bobc_op_unwrap_ex(bobc_ctx_t *ctx, const bobc_mesh_t *m, const char *mode, int axis, double scale);
bobc_mesh_t *bobc_op_bake_ao(bobc_ctx_t *ctx, const bobc_mesh_t *m, uint32_t samples, double radius, double strength, double bias);
bobc_mesh_t *bobc_op_vcol_gradient(bobc_ctx_t *ctx, const bobc_mesh_t *m, int axis, const float c_low[3], const float c_high[3], double contrast);
bobc_mesh_t *bobc_op_repair(bobc_ctx_t *ctx, const bobc_mesh_t *m, double weld_tol);
bobc_mesh_t *bobc_op_deform(bobc_ctx_t *ctx, const bobc_mesh_t *m, const char *kind, int axis, double angle_deg, double factor, double amount, double scale, uint32_t seed);
bobc_mesh_t *bobc_op_displace(bobc_ctx_t *ctx, const bobc_mesh_t *m, double amp, double freq, uint32_t seed);
bobc_sketch2d_t *bobc_op_slice_sketch(bobc_ctx_t *ctx, const bobc_mesh_t *m, double z);
bool bobc_op_split_components(bobc_ctx_t *ctx, const bobc_mesh_t *m, bobc_mesh_t ***out_parts, uint32_t *out_count);
bobc_mesh_t *bobc_op_move(bobc_ctx_t *ctx, const bobc_mesh_t *m, double dx, double dy, double dz);
bobc_mesh_t *bobc_op_rot(bobc_ctx_t *ctx, const bobc_mesh_t *m, double rx, double ry, double rz, bobc_v3 origin);
bobc_mesh_t *bobc_op_scale(bobc_ctx_t *ctx, const bobc_mesh_t *m, double sx, double sy, double sz);

/* Beyond-Blender Procedural Generators & Modifiers (src/geom/beyond_blender.c) */
bool bobc_op_voronoi_fracture(
    bobc_ctx_t *ctx, const bobc_mesh_t *m, int cells, uint32_t seed,
    double gap, double explode, bobc_mesh_t ***out_shards, uint32_t *out_count);
bobc_mesh_t *bobc_op_wireframe_solid(
    bobc_ctx_t *ctx, const bobc_mesh_t *m, double radius, int segs, bool keep_diagonals);
bobc_mesh_t *bobc_op_array_curve(
    bobc_ctx_t *ctx, const bobc_mesh_t *part, const bobc_v3 *path, uint32_t path_n,
    int count, bool align, double scale_end, double twist_deg);
bobc_mesh_t *bobc_prim_screw(
    bobc_ctx_t *ctx, const bobc_v2 *prof, uint32_t prof_n,
    double turns, double pitch, int segs, double scale_end);
bool bobc_prim_tree(
    bobc_ctx_t *ctx, double height, uint32_t seed, int depth,
    double spread, double leaf_scale, double trunk_r,
    bobc_mesh_t **out_trunk, bobc_mesh_t **out_canopy);
bobc_mesh_t *bobc_prim_stairs(
    bobc_ctx_t *ctx, double width, double height, int steps,
    int style, bool rail, double inner_r);
bool bobc_prim_window_frame(
    bobc_ctx_t *ctx, double w, double h, double depth,
    int mx, int my, bool sill,
    bobc_mesh_t **out_frame, bobc_mesh_t **out_glass);
bool bobc_prim_door_frame(
    bobc_ctx_t *ctx, double w, double h, double depth,
    double open_deg, int panels,
    bobc_mesh_t **out_frame, bobc_mesh_t **out_leaf, bobc_mesh_t **out_handle);

/* Spatial queries */
double bobc_query_volume(const bobc_mesh_t *m);
double bobc_query_clearance(const bobc_mesh_t *a, const bobc_mesh_t *b);
void bobc_query_section(const bobc_mesh_t *m, double z, uint32_t *out_loops, double *out_area, double *out_perim);
void bobc_query_center_of_mass(const bobc_mesh_t *m, double out_com[3]);
double bobc_query_overhang_ratio(const bobc_mesh_t *m, double max_angle_deg);
double bobc_query_noise3(double x, double y, double z, uint32_t seed);

/* Animation & Rigging (src/anim/anim.c) */
double bobc_anim_ease(double x, const char *mode);
void bobc_rig_init_preset(bobc_rig_t *rig, const char *kind, double size);
void bobc_rig_apply_pose_bone(bobc_rig_t *rig, const char *bone_name, double rx, double ry, double rz);
void bobc_rig_apply_cycle(bobc_rig_t *rig, const char *motion, double cycles, double style);
void bobc_rig_solve_fk(bobc_rig_t *rig);
void bobc_rig_reach_ik(bobc_rig_t *rig, const char *bone_name, bobc_v3 target, bobc_v3 bend);
void bobc_rig_rebind_weights(bobc_ctx_t *ctx, bobc_mesh_t *m, const bobc_rig_t *rig, int single_bone_idx);
bobc_mesh_t *bobc_rig_bind_mesh(bobc_ctx_t *ctx, const bobc_mesh_t *m, const bobc_rig_t *rig, const char *single_bone);

/* =========================================================================
 * Scene, Document & Job Internal Structures
 * ========================================================================= */

typedef struct bobc_scene_part {
    char name[128];
    bobc_mesh_t *mesh;
    bobc_part_report_t report;
    bool report_valid;
} bobc_scene_part_t;

typedef struct bobc_drop_spec {
    char target[128];
    double speed[3];
    double spin[3];
    double bounce;
    double friction;
    double density;
    double mass;
    double gravity;
    double floor_z;
    bool has_floor;
} bobc_drop_spec_t;

typedef enum {
    BOBC_ANIM_PATH_TRANSLATION = 0,
    BOBC_ANIM_PATH_ROTATION    = 1,
    BOBC_ANIM_PATH_SCALE       = 2,
    BOBC_ANIM_PATH_WEIGHTS     = 3
} bobc_anim_path_t;

typedef enum {
    BOBC_ANIM_INTERP_LINEAR      = 0,
    BOBC_ANIM_INTERP_STEP        = 1,
    BOBC_ANIM_INTERP_CUBICSPLINE = 2
} bobc_anim_interp_t;

typedef struct bobc_anim_track {
    char clip[64];
    char target[128];
    bobc_anim_path_t path;
    bobc_anim_interp_t interp;
    float *times;
    double *vals;      /* count * val_stride doubles (3 for TRS, n_weights for WEIGHTS) */
    uint32_t count;
    uint32_t val_stride;
    bool relative;
} bobc_anim_track_t;

#define BOBC_MAX_CAMERAS 16u

typedef struct bobc_named_camera {
    char name[48];
    bobc_camera_t cam;
} bobc_named_camera_t;

typedef struct bobc_asset_meta {
    char title[128];
    char creator[128];
    char copyright[128];
    char description[256];
    char license[128];
} bobc_asset_meta_t;

struct bobc_scene {
    bobc_ctx_t *ctx;
    uint64_t revision;
    bobc_unit_t unit;
    bobc_pivot_mode_t pivot;
    double eval_ms;

    bobc_scene_part_t *parts;
    size_t part_count;
    size_t part_cap;
    size_t last_part_idx;

    bobc_light_t *lights;
    size_t light_count;
    size_t light_cap;

    bobc_drop_spec_t *drops;
    size_t drop_count;
    size_t drop_cap;

    bobc_anim_track_t *anim_tracks;
    size_t anim_track_count;
    size_t anim_track_cap;

    bobc_camera_t camera;
    bobc_named_camera_t extra_cameras[BOBC_MAX_CAMERAS];
    uint32_t extra_camera_count;
    bobc_world_t world;
    bobc_material_t ground_mat;
    bool has_ground_mat;
    bobc_render_opts_t render_cfg;
    bool has_render_cfg;
    bool quantize_glb;
    bobc_asset_meta_t meta;
    bool has_meta;

    uint32_t anim_frames;
    double anim_fps;
    double anim_shutter;

    char **warnings;
    size_t warning_count;
    char **logs;
    size_t log_count;
};

bobc_scene_t *bobc_scene_new(bobc_ctx_t *ctx, uint64_t revision);
void bobc_scene_destroy(bobc_scene_t *s);
bool bobc_scene_add_warning(bobc_scene_t *s, const char *msg);
bool bobc_scene_add_log(bobc_scene_t *s, const char *msg);
bool bobc_scene_set_part(bobc_scene_t *s, const char *name, bobc_mesh_t *mesh, double eval_ms);
bool bobc_scene_del_part(bobc_scene_t *s, const char *name);
bool bobc_scene_add_drop(bobc_scene_t *s, const bobc_drop_spec_t *spec);
bool bobc_scene_add_anim_track(
    bobc_scene_t *s, const char *clip, const char *target, bobc_anim_path_t path,
    const float *times, const double *vals3, uint32_t count, bool relative);
bool bobc_scene_add_anim_track_ex(
    bobc_scene_t *s, const char *clip, const char *target, bobc_anim_path_t path,
    const float *times, const double *vals, uint32_t count, uint32_t val_stride, bool relative,
    bobc_anim_interp_t interp);
bool bobc_scene_add_camera(bobc_scene_t *s, const char *name, const bobc_camera_t *cam);
void bobc_scene_solve_physics(bobc_scene_t *s, double sim_t, bool settle_still);
bool bobc_scene_autofix(
    bobc_ctx_t *ctx, bobc_scene_t *s, double ground_tol,
    uint32_t *out_repaired, double *out_ground_shift);

typedef struct bobc_override {
    char name[64];
    char expr[256];
} bobc_override_t;

typedef struct bobc_checkpoint {
    char tag[64];
    char *source;
    size_t source_len;
    uint64_t revision;
} bobc_checkpoint_t;

struct bobc_doc {
    bobc_ctx_t *ctx;
    char *source;
    size_t source_len;
    uint64_t revision;
    uint64_t valid_revision;

    bobc_override_t *overrides;
    size_t override_count;

    bobc_checkpoint_t *checkpoints;
    size_t checkpoint_count;
    size_t checkpoint_cap;

    bobc_scene_t *committed_scene;

    bobc_diag_t *diags;
    size_t diag_count;
    size_t diag_cap;
};

struct bobc_job {
    bobc_ctx_t *ctx;
    uint64_t expected_revision;
    int canceled;
    uint32_t progress_bits;
    bobc_progress_fn cb;
    void *cb_user;
};

bool bobc_doc_push_diag(bobc_doc_t *doc, bobc_status_t code, uint32_t line, uint32_t col,
                        bool is_warning, const char *msg, const char *hint);

/* Language front-end evaluation entry point */
bobc_status_t bobc_lang_eval_doc(bobc_doc_t *doc, const bobc_eval_opts_t *opts, bobc_job_t *job, bobc_scene_t **out_scene);

/* Rendering & Export internals */
typedef struct bobc_part_visibility {
    uint32_t pixels;
    uint32_t min_x, min_y, max_x, max_y;
} bobc_part_visibility_t;

bobc_status_t bobc_scene_visibility(bobc_ctx_t *ctx, const bobc_scene_t *scene, bobc_view_preset_t view, uint32_t w, uint32_t h, bobc_part_visibility_t *out_vis);
bobc_mesh_t **bobc_scene_apply_anim_pose(bobc_ctx_t *ctx, bobc_scene_t *scene, const char *clip_name, double t_sec);
void bobc_scene_restore_anim_pose(bobc_ctx_t *ctx, bobc_scene_t *scene, bobc_mesh_t **saved_meshes);
double bobc_scene_clip_duration(const bobc_scene_t *scene, const char *clip_name);
bobc_status_t bobc_render_draft_rgba8(bobc_ctx_t *ctx, const bobc_scene_t *scene, const bobc_render_opts_t *opts, bobc_job_t *job, uint8_t *out_rgba8);
bobc_status_t bobc_render_pathtrace_rgba8(bobc_ctx_t *ctx, const bobc_scene_t *scene, const bobc_render_opts_t *opts, bobc_job_t *job, uint8_t *out_rgba8);
bobc_status_t bobc_export_svg_blueprint(bobc_ctx_t *ctx, const bobc_scene_t *scene, const bobc_export_opts_t *opts, bobc_writer_t *writer);
bobc_status_t bobc_encode_png_rgba8(bobc_ctx_t *ctx, const uint8_t *rgba, uint32_t w, uint32_t h, bobc_writer_t *writer);
bobc_status_t bobc_encode_gif_rgba8(bobc_ctx_t *ctx, const uint8_t *const *frames, uint32_t n_frames, uint32_t w, uint32_t h, uint32_t delay_cs, bobc_writer_t *writer);
bobc_status_t bobc_encode_y4m_rgba8(bobc_ctx_t *ctx, const uint8_t *const *frames, uint32_t n_frames, uint32_t w, uint32_t h, double fps, bobc_writer_t *writer);
bobc_status_t bobc_import_mesh_bytes(bobc_ctx_t *ctx, const uint8_t *data, size_t len, bobc_format_t hint, bobc_mesh_t **out_mesh);

/* Pure-C23 Zero-Dependency Image Decoder (PNG/PPM/BMP) & Watertight Image-to-3D */
bobc_texture_t *bobc_texture_decode_bytes(bobc_ctx_t *ctx, const uint8_t *data, size_t len);
bobc_texture_t *bobc_texture_retain(bobc_texture_t *t);
void bobc_texture_release(bobc_texture_t *t);
void bobc_texture_sample_bilinear(const bobc_texture_t *t, double u, double v, float out_rgba[4]);
bobc_mesh_t *bobc_prim_relief(bobc_ctx_t *ctx, const bobc_texture_t *img, const bobc_texture_t *depth_img, double w, double d, double max_h, double base_h, int res, bool invert, bool depth_mode);
bobc_mesh_t *bobc_prim_silhouette(bobc_ctx_t *ctx, const bobc_texture_t *img, double w, double h_extrude, double thresh, bool invert, int res);
bobc_mesh_t *bobc_prim_image_revolve(bobc_ctx_t *ctx, const bobc_texture_t *img, double h, int segs, double thresh, bool invert);
bobc_mesh_t *bobc_prim_visual_hull(bobc_ctx_t *ctx, const bobc_texture_t *front, const bobc_texture_t *side, double w, double d, double h, double thresh, bool invert, int res);

#endif /* BOBC_INTERNAL_H */
