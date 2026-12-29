#ifdef BOBC_WASM_FREESTANDING

#include "core/internal.h"

/* =========================================================================
 * Explicit Freestanding WebAssembly ABI (identical for Scalar & SIMD128)
 * ========================================================================= */

static bobc_ctx_t *g_ctx = NULL;
static bobc_doc_t *g_doc = NULL;
static bobc_buf_t g_report_buf = {0};
static bobc_buf_t g_export_buf = {0};
static uint8_t *g_fb_rgba = NULL;
static size_t g_fb_cap = 0;
static float *g_hdr_accum = NULL;
static size_t g_hdr_cap = 0;

static bobc_status_t buf_writer_cb(void *ud, const uint8_t *data, size_t len) {
    bobc_buf_t *b = (bobc_buf_t *)ud;
    return bobc_buf_append(b, data, len) ? BOBC_OK : BOBC_ERR_OOM;
}

static void buf_append_json_str(bobc_buf_t *b, const char *s) {
    char q = '"';
    bobc_buf_append(b, &q, 1);
    if (s) {
        for (const char *p = s; *p; ++p) {
            if (*p == '"' || *p == '\\') {
                char esc[2] = { '\\', *p };
                bobc_buf_append(b, esc, 2);
            } else if (*p == '\n') {
                bobc_buf_append(b, "\\n", 2);
            } else if (*p == '\r') {
                bobc_buf_append(b, "\\r", 2);
            } else if (*p == '\t') {
                bobc_buf_append(b, "\\t", 2);
            } else if ((unsigned char)*p >= 0x20u) {
                bobc_buf_append(b, p, 1);
            }
        }
    }
    bobc_buf_append(b, &q, 1);
}

__attribute__((export_name("bobc_wasm_init")))
int bobc_wasm_init(uint32_t budget_mb) {
    bobc_buf_free(&g_report_buf);
    bobc_buf_free(&g_export_buf);
    if (g_doc) { bobc_doc_destroy(g_doc); g_doc = NULL; }
    if (g_ctx) { bobc_ctx_destroy(g_ctx); g_ctx = NULL; }
    bobc_budget_t b = bobc_budget_default();
    if (budget_mb >= 16 && budget_mb <= 1024) {
        b.max_memory_bytes = (size_t)budget_mb * 1024u * 1024u;
    }
    g_ctx = bobc_ctx_create(NULL, &b);
    if (!g_ctx) return (int)BOBC_ERR_OOM;
    g_doc = bobc_doc_create(g_ctx);
    return g_doc ? 0 : (int)BOBC_ERR_OOM;
}

__attribute__((export_name("bobc_wasm_alloc")))
void *bobc_wasm_alloc(uint32_t n) {
    return bobc_w_malloc(n);
}

__attribute__((export_name("bobc_wasm_free")))
void bobc_wasm_free(void *p) {
    bobc_w_free(p);
}

__attribute__((export_name("bobc_wasm_set_source")))
int bobc_wasm_set_source(const char *src, uint32_t len) {
    if (!g_doc) bobc_wasm_init(256);
    if (!g_doc) return (int)BOBC_ERR_OOM;
    return (int)bobc_doc_set_source(g_doc, src, len);
}

__attribute__((export_name("bobc_wasm_apply_edit")))
int bobc_wasm_apply_edit(const char *old_s, const char *new_s) {
    if (!g_doc) return (int)BOBC_ERR_INVALID_HANDLE;
    return (int)bobc_doc_apply_edit(g_doc, old_s, new_s);
}

__attribute__((export_name("bobc_wasm_eval")))
int bobc_wasm_eval(int strict, int critique) {
    if (!g_doc) return (int)BOBC_ERR_INVALID_HANDLE;
    bobc_eval_opts_t eo = bobc_eval_opts_default();
    eo.strict = strict != 0;
    eo.critique = critique != 0;
    bobc_status_t st = bobc_doc_eval(g_doc, &eo, NULL);

    bobc_buf_free(&g_report_buf);
    bobc_buf_init(&g_report_buf, g_ctx, 512);
    if (st != BOBC_OK) {
        const bobc_diag_t *dg = bobc_doc_diag_count(g_doc) ? bobc_doc_diag_at(g_doc, 0) : NULL;
        char hdr[128];
        if (dg) {
            snprintf(hdr, sizeof(hdr), "{\"ok\":false,\"line\":%u,\"col\":%u,\"error\":", dg->line, dg->col);
            bobc_buf_append(&g_report_buf, hdr, strlen(hdr));
            buf_append_json_str(&g_report_buf, dg->message);
            bobc_buf_append(&g_report_buf, ",\"hint\":", 8);
            buf_append_json_str(&g_report_buf, dg->hint);
            bobc_buf_append(&g_report_buf, "}", 1);
        } else {
            snprintf(hdr, sizeof(hdr), "{\"ok\":false,\"line\":1,\"col\":1,\"error\":");
            bobc_buf_append(&g_report_buf, hdr, strlen(hdr));
            buf_append_json_str(&g_report_buf, bobc_status_str(st));
            bobc_buf_append(&g_report_buf, "}", 1);
        }
        uint8_t nul = 0;
        bobc_buf_append(&g_report_buf, &nul, 1);
    } else {
        bobc_writer_t w = { &g_report_buf, buf_writer_cb, 0, 0 };
        bobc_scene_format_report(bobc_doc_scene(g_doc), true, false, critique != 0, &w);
        uint8_t nul = 0;
        bobc_buf_append(&g_report_buf, &nul, 1);
    }
    return (int)st;
}

__attribute__((export_name("bobc_wasm_report_ptr")))
const uint8_t *bobc_wasm_report_ptr(void) { return g_report_buf.data; }

__attribute__((export_name("bobc_wasm_report_len")))
uint32_t bobc_wasm_report_len(void) { return g_report_buf.len > 0 ? (uint32_t)(g_report_buf.len - 1) : 0u; }

__attribute__((export_name("bobc_wasm_render_draft")))
const uint8_t *bobc_wasm_render_draft(
    uint32_t w, uint32_t h, int view, int mode,
    double eye_x, double eye_y, double eye_z,
    double look_x, double look_y, double look_z, int use_cam)
{
    if (!g_doc || !bobc_doc_scene(g_doc) || w == 0 || h == 0) return NULL;
    size_t need = (size_t)w * h * 4u;
    if (need > g_fb_cap) {
        if (g_fb_rgba) bobc_w_free(g_fb_rgba);
        g_fb_rgba = (uint8_t *)bobc_w_malloc(need);
        g_fb_cap = g_fb_rgba ? need : 0;
    }
    if (!g_fb_rgba) return NULL;
    bobc_render_opts_t ro = bobc_render_opts_default();
    ro.width = w; ro.height = h;
    ro.view = (bobc_view_preset_t)view;
    ro.mode = (bobc_render_mode_t)mode;
    if (use_cam) {
        ro.camera_override.valid = true;
        ro.camera_override.eye[0] = eye_x; ro.camera_override.eye[1] = eye_y; ro.camera_override.eye[2] = eye_z;
        ro.camera_override.look[0] = look_x; ro.camera_override.look[1] = look_y; ro.camera_override.look[2] = look_z;
        ro.camera_override.up[0] = 0; ro.camera_override.up[1] = 0; ro.camera_override.up[2] = 1;
        ro.camera_override.fov_deg = 38.0;
    }
    if (bobc_render_rgba8(g_ctx, bobc_doc_scene(g_doc), &ro, NULL, g_fb_rgba) != BOBC_OK) return NULL;
    return g_fb_rgba;
}

__attribute__((export_name("bobc_wasm_render_pt_tile")))
const uint8_t *bobc_wasm_render_pt_tile(
    uint32_t w, uint32_t h, uint32_t tx, uint32_t ty, uint32_t tw, uint32_t th,
    uint32_t s_start, uint32_t s_count,
    double eye_x, double eye_y, double eye_z,
    double look_x, double look_y, double look_z, int use_cam)
{
    if (!g_doc || !bobc_doc_scene(g_doc) || w == 0 || h == 0) return NULL;
    size_t need_fb = (size_t)w * h * 4u;
    size_t need_hdr = need_fb * sizeof(float);
    if (need_fb > g_fb_cap) {
        if (g_fb_rgba) bobc_w_free(g_fb_rgba);
        g_fb_rgba = (uint8_t *)bobc_w_malloc(need_fb);
        g_fb_cap = g_fb_rgba ? need_fb : 0;
    }
    if (need_hdr > g_hdr_cap) {
        if (g_hdr_accum) bobc_w_free(g_hdr_accum);
        g_hdr_accum = (float *)bobc_w_malloc(need_hdr);
        g_hdr_cap = g_hdr_accum ? need_hdr : 0;
    }
    if (!g_fb_rgba || !g_hdr_accum) return NULL;
    if (tx == 0 && ty == 0 && s_start == 0) {
        memset(g_hdr_accum, 0, need_hdr);
        memset(g_fb_rgba, 0, need_fb);
    }

    bobc_render_opts_t ro = bobc_render_opts_default();
    ro.width = w; ro.height = h; ro.mode = BOBC_RENDER_PATHTRACE; ro.spp = s_start + s_count;
    if (use_cam) {
        ro.camera_override.valid = true;
        ro.camera_override.eye[0] = eye_x; ro.camera_override.eye[1] = eye_y; ro.camera_override.eye[2] = eye_z;
        ro.camera_override.look[0] = look_x; ro.camera_override.look[1] = look_y; ro.camera_override.look[2] = look_z;
        ro.camera_override.up[0] = 0; ro.camera_override.up[1] = 0; ro.camera_override.up[2] = 1;
        ro.camera_override.fov_deg = 38.0;
    }
    if (bobc_render_tile_rgba8(g_ctx, bobc_doc_scene(g_doc), &ro, tx, ty, tw, th, s_start, s_count, g_hdr_accum, g_fb_rgba) != BOBC_OK) {
        return NULL;
    }
    return g_fb_rgba;
}

__attribute__((export_name("bobc_wasm_export")))
const uint8_t *bobc_wasm_export(int fmt, int scene_all, int callouts) {
    if (!g_doc || !bobc_doc_scene(g_doc)) return NULL;
    bobc_buf_free(&g_export_buf);
    bobc_buf_init(&g_export_buf, g_ctx, 4096);
    bobc_writer_t w = { &g_export_buf, buf_writer_cb, 0, 0 };
    if ((bobc_format_t)fmt == BOBC_FMT_PNG) {
        bobc_render_opts_t ro = bobc_render_opts_default();
        ro.width = 640; ro.height = 360;
        if (bobc_scene_render_to_writer(g_ctx, bobc_doc_scene(g_doc), &ro, BOBC_FMT_PNG, NULL, &w) != BOBC_OK) return NULL;
    } else {
        bobc_export_opts_t eo = bobc_export_opts_default();
        eo.format = (bobc_format_t)fmt;
        eo.scene_all = scene_all != 0;
        eo.callouts = callouts != 0;
        if (bobc_scene_export(g_ctx, bobc_doc_scene(g_doc), &eo, &w) != BOBC_OK) return NULL;
    }
    return g_export_buf.data;
}

__attribute__((export_name("bobc_wasm_export_len")))
uint32_t bobc_wasm_export_len(void) { return (uint32_t)g_export_buf.len; }

__attribute__((export_name("bobc_wasm_simd_tier")))
int bobc_wasm_simd_tier(void) { return (int)(g_ctx ? g_ctx->simd_tier : bobc_detect_simd()); }

__attribute__((export_name("bobc_wasm_peak_bytes")))
uint32_t bobc_wasm_peak_bytes(void) { return g_ctx ? (uint32_t)g_ctx->peak_bytes : 0u; }

__attribute__((export_name("bobc_wasm_cache_hits")))
uint32_t bobc_wasm_cache_hits(void) { return g_ctx ? (uint32_t)g_ctx->cache_hits : 0u; }

__attribute__((export_name("bobc_wasm_valid_rev")))
uint32_t bobc_wasm_valid_rev(void) { return g_doc ? (uint32_t)bobc_doc_valid_revision(g_doc) : 0u; }

__attribute__((export_name("bobc_wasm_spec_ptr")))
const char *bobc_wasm_spec_ptr(void) { return bobc_spec_text(NULL); }

#endif /* BOBC_WASM_FREESTANDING */
