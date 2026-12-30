#ifndef BOBC_H
#define BOBC_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* =========================================================================
 * Bob-C Public C23 ABI (Version 1.0.0)
 * Portable local 3D modeling, validation, rendering, animation & export.
 * ========================================================================= */

#define BOBC_ABI_MAJOR 1u
#define BOBC_ABI_MINOR 0u
#define BOBC_ABI_PATCH 0u
#define BOBC_VERSION_STRING "1.0.0"

#ifndef BOBC_API
#  if defined(_WIN32) && defined(BOBC_BUILD_SHARED)
#    define BOBC_API __declspec(dllexport)
#  elif defined(_WIN32) && defined(BOBC_USE_SHARED)
#    define BOBC_API __declspec(dllimport)
#  elif (defined(__GNUC__) || defined(__clang__)) && !defined(__wasm__)
#    define BOBC_API __attribute__((visibility("default")))
#  else
#    define BOBC_API
#  endif
#endif

typedef enum bobc_status {
    BOBC_OK = 0,
    BOBC_ERR_INVALID_ARG = 1,
    BOBC_ERR_INVALID_HANDLE = 2,
    BOBC_ERR_OOM = 3,
    BOBC_ERR_BUDGET = 4,
    BOBC_ERR_SYNTAX = 5,
    BOBC_ERR_EVAL = 6,
    BOBC_ERR_GEOM = 7,
    BOBC_ERR_NON_MANIFOLD = 8,
    BOBC_ERR_UNSUPPORTED = 9,
    BOBC_ERR_IO = 10,
    BOBC_ERR_CANCELED = 11,
    BOBC_ERR_ASSERT = 12,
    BOBC_ERR_OVERFLOW = 13
} bobc_status_t;

typedef enum bobc_unit {
    BOBC_UNIT_M = 0,
    BOBC_UNIT_CM = 1,
    BOBC_UNIT_MM = 2,
    BOBC_UNIT_UM = 3,
    BOBC_UNIT_IN = 4,
    BOBC_UNIT_FT = 5
} bobc_unit_t;

typedef enum bobc_format {
    BOBC_FMT_AUTO = 0,
    BOBC_FMT_GLB,
    BOBC_FMT_GLTF,
    BOBC_FMT_STL,
    BOBC_FMT_STL_ASCII,
    BOBC_FMT_OBJ,
    BOBC_FMT_3MF,
    BOBC_FMT_STEP,
    BOBC_FMT_USDZ,
    BOBC_FMT_USDA,
    BOBC_FMT_PLY,
    BOBC_FMT_OFF,
    BOBC_FMT_AMF,
    BOBC_FMT_DAE,
    BOBC_FMT_X3D,
    BOBC_FMT_WRL,
    BOBC_FMT_FBX,
    BOBC_FMT_SVG,
    BOBC_FMT_PNG,
    BOBC_FMT_GIF,
    BOBC_FMT_Y4M
} bobc_format_t;

typedef enum bobc_render_mode {
    BOBC_RENDER_DRAFT = 0,      /* Fast tiled CPU rasterizer (--fast) */
    BOBC_RENDER_PATHTRACE = 1,  /* Physically based CPU path tracer */
    BOBC_RENDER_WIRE = 2,       /* Wireframe overlay mode (Sculta-inspired) */
    BOBC_RENDER_SECTION = 3,    /* Cross-section cut mode */
    BOBC_RENDER_SCALE = 4,      /* Metric scale grid mode */
    BOBC_RENDER_MASK = 5,       /* Part-ID color mask diagnostic pass */
    BOBC_RENDER_NORMAL = 6,     /* World-space normal diagnostic pass */
    BOBC_RENDER_DEPTH = 7       /* Linear normalized depth diagnostic pass */
} bobc_render_mode_t;

typedef enum bobc_view_preset {
    BOBC_VIEW_SCENE = 0,        /* Use script camera or default framing */
    BOBC_VIEW_ISO,
    BOBC_VIEW_FRONT,
    BOBC_VIEW_BACK,
    BOBC_VIEW_LEFT,
    BOBC_VIEW_RIGHT,
    BOBC_VIEW_TOP,
    BOBC_VIEW_QUAD              /* 2x2 quad view: front, right, top, iso */
} bobc_view_preset_t;

typedef enum bobc_simd_tier {
    BOBC_SIMD_SCALAR = 0,
    BOBC_SIMD_SSE42 = 1,
    BOBC_SIMD_AVX2 = 2,
    BOBC_SIMD_AVX512 = 3,
    BOBC_SIMD_NEON = 4,
    BOBC_SIMD_WASM128 = 5
} bobc_simd_tier_t;

typedef enum bobc_pivot_mode {
    BOBC_PIVOT_ORIGIN = 0,
    BOBC_PIVOT_CENTER = 1,
    BOBC_PIVOT_BASE = 2
} bobc_pivot_mode_t;

/* Opaque generation-checked handles */
typedef struct bobc_ctx bobc_ctx_t;
typedef struct bobc_doc bobc_doc_t;
typedef struct bobc_scene bobc_scene_t;
typedef struct bobc_mesh bobc_mesh_t;
typedef struct bobc_job bobc_job_t;

typedef struct bobc_handle {
    uint32_t index;
    uint32_t generation;
} bobc_handle_t;

/* Caller-provided allocator */
typedef struct bobc_allocator {
    void *user_data;
    void *(*alloc)(void *user_data, size_t size, size_t align);
    void *(*realloc_fn)(void *user_data, void *ptr, size_t old_size, size_t new_size, size_t align);
    void (*free_fn)(void *user_data, void *ptr, size_t size);
} bobc_allocator_t;

/* Streaming writer callback (zero filesystem coupling in core) */
typedef struct bobc_writer {
    void *user_data;
    bobc_status_t (*write)(void *user_data, const uint8_t *data, size_t len);
    uint64_t bytes_written;
    uint64_t max_bytes; /* 0 = unlimited */
} bobc_writer_t;

/* Virtual asset loader callback (browser / sandbox safe) */
typedef struct bobc_asset_loader {
    void *user_data;
    bobc_status_t (*load)(void *user_data, const char *path, uint8_t **out_data, size_t *out_len);
    void (*release)(void *user_data, uint8_t *data, size_t len);
} bobc_asset_loader_t;

/* Resource and execution budgets */
typedef struct bobc_budget {
    size_t max_memory_bytes;      /* default: 256 MiB */
    size_t max_cache_bytes;       /* default: 64 MiB */
    uint32_t max_statements;      /* default: 8192 */
    uint32_t max_loop_iters;      /* default: 100000 */
    uint32_t max_recursion;       /* default: 64 */
    uint32_t max_triangles;       /* default: 2000000 */
    uint64_t max_output_bytes;    /* default: 512 MiB */
    uint32_t max_job_ms;          /* default: 120000 */
    uint32_t max_threads;         /* 0 = auto */
    bool force_scalar;            /* force scalar math for testing */
} bobc_budget_t;

/* Structured diagnostic with source span */
typedef struct bobc_diag {
    bobc_status_t code;
    uint32_t line;
    uint32_t col;
    uint32_t end_line;
    uint32_t end_col;
    bool is_warning;
    char message[256];
    char hint[192];
} bobc_diag_t;

/* Geometric invariants & craftsmanship checks for one part */
typedef struct bobc_part_report {
    char name[128];
    uint32_t verts;
    uint32_t faces;
    uint32_t tris;
    bool watertight;
    uint32_t boundary_edges;
    uint32_t non_manifold_edges;
    uint32_t degenerate_tris;
    uint32_t components;
    int32_t genus;
    double signed_volume;
    double volume;
    double surface_area;
    double bbox_min[3];
    double bbox_max[3];
    double open_at[3];
    bool has_open_at;
    double min_wall_thickness; /* Sculta-inspired craftsmanship metric */
    uint32_t bore_count;       /* Detected cylindrical bores */
    uint32_t planar_faces;     /* Detected planar mounting regions */
    char material[64];
    double eval_ms;
} bobc_part_report_t;

/* Memory & cache telemetry */
typedef struct bobc_stats {
    size_t current_bytes;
    size_t peak_bytes;
    size_t cache_bytes;
    uint64_t cache_hits;
    uint64_t cache_misses;
    uint64_t alloc_count;
    uint64_t free_count;
    bobc_simd_tier_t active_simd;
} bobc_stats_t;

/* Evaluation options */
typedef struct bobc_eval_opts {
    bool strict;
    bool critique;
    bool report_disjoint;
    bool scene_mode;
    bool merge_mode;
    double contact_tolerance;
    double time_sec;
    uint32_t frame;
    uint32_t total_frames;
    double fps;
    bobc_unit_t default_unit;
    bobc_pivot_mode_t pivot;
    const char *clip_name;
} bobc_eval_opts_t;

/* Camera parameters */
typedef struct bobc_camera {
    double eye[3];
    double look[3];
    double up[3];
    double fov_deg;
    double aperture;
    double focus_dist;
    bool ortho;
    bool valid;
} bobc_camera_t;

/* Render options */
typedef struct bobc_render_opts {
    uint32_t width;
    uint32_t height;
    uint32_t spp;
    uint32_t max_bounces;
    uint32_t seed;
    uint32_t threads;
    bobc_render_mode_t mode;
    bobc_view_preset_t view;
    bool denoise;
    bool transparent;
    bool ground;
    bool aa_2x;
    double exposure;
    double section_z;
    bool has_section_z;
    bobc_camera_t camera_override;
    uint32_t tile_size; /* default 32 */
} bobc_render_opts_t;

/* Export options */
typedef struct bobc_export_opts {
    bobc_format_t format;
    bool scene_all;
    bool merge_single_mesh;
    bool ascii;
    bool callouts;       /* SVG Ø bore callouts (Sculta-inspired) */
    const char *fit_spec;/* e.g. "H7" or "20=H7" */
    bobc_pivot_mode_t pivot;
    bobc_unit_t unit_override;
    bool has_unit_override;
    uint32_t frames;
    double fps;
} bobc_export_opts_t;

/* Progress callback: return false to cancel */
typedef bool (*bobc_progress_fn)(void *user_data, float fraction, const char *stage);

/* =========================================================================
 * Context, Budget & Lifecycle
 * ========================================================================= */

BOBC_API bobc_budget_t bobc_budget_default(void);
BOBC_API bobc_eval_opts_t bobc_eval_opts_default(void);
BOBC_API bobc_render_opts_t bobc_render_opts_default(void);
BOBC_API bobc_export_opts_t bobc_export_opts_default(void);

BOBC_API bobc_ctx_t *bobc_ctx_create(const bobc_allocator_t *alloc, const bobc_budget_t *budget);
BOBC_API void bobc_ctx_destroy(bobc_ctx_t *ctx);
BOBC_API void bobc_ctx_set_asset_loader(bobc_ctx_t *ctx, const bobc_asset_loader_t *loader);
BOBC_API bobc_status_t bobc_ctx_get_stats(const bobc_ctx_t *ctx, bobc_stats_t *out_stats);
BOBC_API bobc_simd_tier_t bobc_detect_simd(void);
BOBC_API const char *bobc_simd_name(bobc_simd_tier_t tier);
BOBC_API const char *bobc_status_str(bobc_status_t st);
BOBC_API double bobc_unit_to_meters(bobc_unit_t u);
BOBC_API const char *bobc_unit_name(bobc_unit_t u);

/* =========================================================================
 * Document, Revisioned Edits, Checkpoints & Incremental Evaluation
 * ========================================================================= */

BOBC_API bobc_doc_t *bobc_doc_create(bobc_ctx_t *ctx);
BOBC_API void bobc_doc_destroy(bobc_doc_t *doc);

/* Load or replace full .pipe source; increments revision */
BOBC_API bobc_status_t bobc_doc_set_source(bobc_doc_t *doc, const char *source, size_t len);
/* Apply a single targeted [old_text -> new_text] edit (must match exactly once) */
BOBC_API bobc_status_t bobc_doc_apply_edit(bobc_doc_t *doc, const char *old_text, const char *new_text);
/* Override a top-level variable assignment (e.g. --set r=0.5) */
BOBC_API bobc_status_t bobc_doc_set_override(bobc_doc_t *doc, const char *name, const char *expr);
BOBC_API void bobc_doc_clear_overrides(bobc_doc_t *doc);

BOBC_API uint64_t bobc_doc_revision(const bobc_doc_t *doc);
BOBC_API uint64_t bobc_doc_valid_revision(const bobc_doc_t *doc);

/* Copy-on-write checkpoints (Sculta-inspired O(1) snapshot/rollback) */
BOBC_API bobc_status_t bobc_doc_checkpoint(bobc_doc_t *doc, const char *tag);
BOBC_API bobc_status_t bobc_doc_rollback(bobc_doc_t *doc, const char *tag); /* NULL = undo last */

/* Evaluate document transactionally. On failure, previous committed scene stays intact! */
BOBC_API bobc_status_t bobc_doc_eval(bobc_doc_t *doc, const bobc_eval_opts_t *opts, bobc_job_t *job);

/* Access last committed immutable scene (valid until next eval commit or doc_destroy) */
BOBC_API const bobc_scene_t *bobc_doc_scene(const bobc_doc_t *doc);

/* Diagnostics from the most recent eval attempt */
BOBC_API size_t bobc_doc_diag_count(const bobc_doc_t *doc);
BOBC_API const bobc_diag_t *bobc_doc_diag_at(const bobc_doc_t *doc, size_t idx);

/* =========================================================================
 * Scene Inspection & Queries
 * ========================================================================= */

BOBC_API size_t bobc_scene_part_count(const bobc_scene_t *scene);
BOBC_API bobc_status_t bobc_scene_part_report(const bobc_scene_t *scene, size_t idx, bobc_part_report_t *out);
BOBC_API bobc_status_t bobc_scene_find_part(const bobc_scene_t *scene, const char *name, size_t *out_idx);
BOBC_API size_t bobc_scene_last_part_index(const bobc_scene_t *scene);
BOBC_API bobc_unit_t bobc_scene_unit(const bobc_scene_t *scene);
BOBC_API double bobc_scene_eval_ms(const bobc_scene_t *scene);
BOBC_API size_t bobc_scene_warning_count(const bobc_scene_t *scene);
BOBC_API const char *bobc_scene_warning_at(const bobc_scene_t *scene, size_t idx);
BOBC_API size_t bobc_scene_log_count(const bobc_scene_t *scene);
BOBC_API const char *bobc_scene_log_at(const bobc_scene_t *scene, size_t idx);
BOBC_API bobc_status_t bobc_scene_bounds(const bobc_scene_t *scene, double out_min[3], double out_max[3]);
BOBC_API bobc_status_t bobc_scene_default_camera(const bobc_scene_t *scene, bobc_camera_t *out_cam);

/* Borrowed read-only mesh view (zero-copy preview access) */
typedef struct bobc_mesh_view {
    const double *vx;
    const double *vy;
    const double *vz;
    const uint32_t *tri_i0;
    const uint32_t *tri_i1;
    const uint32_t *tri_i2;
    const float *uv_u;
    const float *uv_v;
    uint32_t vert_count;
    uint32_t tri_count;
    float base_color[4];
    float metallic;
    float roughness;
} bobc_mesh_view_t;

BOBC_API bobc_status_t bobc_scene_part_mesh_view(const bobc_scene_t *scene, size_t idx, bobc_mesh_view_t *out);

/* =========================================================================
 * Cancellable Jobs & Progressive Rendering
 * ========================================================================= */

BOBC_API bobc_job_t *bobc_job_create(bobc_ctx_t *ctx, uint64_t expected_revision);
BOBC_API void bobc_job_destroy(bobc_job_t *job);
BOBC_API void bobc_job_cancel(bobc_job_t *job);
BOBC_API bool bobc_job_is_canceled(const bobc_job_t *job);
BOBC_API float bobc_job_progress(const bobc_job_t *job);
BOBC_API void bobc_job_set_progress_cb(bobc_job_t *job, bobc_progress_fn cb, void *user_data);

/* Render full frame into caller-owned RGBA8 buffer (width * height * 4 bytes) */
BOBC_API bobc_status_t bobc_render_rgba8(
    bobc_ctx_t *ctx,
    const bobc_scene_t *scene,
    const bobc_render_opts_t *opts,
    bobc_job_t *job,
    uint8_t *out_rgba8);

/* Resumable tile rendering (ideal for non-blocking WASM Web Workers!) */
BOBC_API bobc_status_t bobc_render_tile_rgba8(
    bobc_ctx_t *ctx,
    const bobc_scene_t *scene,
    const bobc_render_opts_t *opts,
    uint32_t tile_x,
    uint32_t tile_y,
    uint32_t tile_w,
    uint32_t tile_h,
    uint32_t sample_start,
    uint32_t sample_count,
    float *accum_rgba_f32, /* width * height * 4 linear HDR accumulation buffer */
    uint8_t *out_rgba8);   /* width * height * 4 tonemapped display buffer */

/* =========================================================================
 * Export, Import & Format Codecs
 * ========================================================================= */

BOBC_API bobc_status_t bobc_scene_export(
    bobc_ctx_t *ctx,
    const bobc_scene_t *scene,
    const bobc_export_opts_t *opts,
    bobc_writer_t *writer);

BOBC_API bobc_status_t bobc_scene_render_to_writer(
    bobc_ctx_t *ctx,
    const bobc_scene_t *scene,
    const bobc_render_opts_t *ropts,
    bobc_format_t img_format, /* PNG, GIF, Y4M */
    bobc_job_t *job,
    bobc_writer_t *writer);

/* Inspect an external mesh buffer (GLB, glTF, STL, OBJ, 3MF, PLY, OFF) */
BOBC_API bobc_status_t bobc_inspect_bytes(
    bobc_ctx_t *ctx,
    const uint8_t *data,
    size_t len,
    bobc_format_t hint_fmt,
    bobc_part_report_t *out_report);

/* Serialize scene report as compact Bob-compatible JSON or text */
BOBC_API bobc_status_t bobc_scene_format_report(
    const bobc_scene_t *scene,
    bool json,
    bool full,
    bool critique,
    bobc_writer_t *writer);

/* Language spec & GBNF grammar (zero allocations, static strings) */
BOBC_API const char *bobc_spec_text(const char *topic);
BOBC_API const char *bobc_gbnf_grammar(void);

#ifdef __cplusplus
}
#endif

#endif /* BOBC_H */
