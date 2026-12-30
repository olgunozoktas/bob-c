#include "core/internal.h"

/* =========================================================================
 * Budget-Tracked Allocator, Dynamic Byte Buffer & Pure-Op LRU Mesh Cache
 * ========================================================================= */

static void *default_alloc(void *ud, size_t size, size_t align) {
    (void)ud;
    (void)align;
    return malloc(size ? size : 1);
}

static void *default_realloc(void *ud, void *ptr, size_t old_size, size_t new_size, size_t align) {
    (void)ud;
    (void)old_size;
    (void)align;
    return realloc(ptr, new_size ? new_size : 1);
}

static void default_free(void *ud, void *ptr, size_t size) {
    (void)ud;
    (void)size;
    free(ptr);
}

#if defined(BOBC_STATIC_MUSL) && !defined(__SANITIZE_ADDRESS__) && !defined(__SANITIZE_THREAD__)
#define BOBC_MUSL_POOL_ACTIVE 1
typedef struct musl_slab {
    struct musl_slab *next;
    uint64_t _align_pad;
} musl_slab_t;

static inline uint32_t musl_pool_bin(size_t need, size_t *out_total) {
    /* Bins 0..11 cover total block sizes 256 B .. 512 KiB (power of 2) */
    size_t sz = 256u;
    for (uint32_t b = 0; b < 12u; ++b) {
        if (need <= sz) { *out_total = sz; return b; }
        sz <<= 1u;
    }
    *out_total = need;
    return 0xFFu;
}

static void *musl_pool_alloc(void *ud, size_t size, size_t align) {
    (void)align;
    bobc_ctx_t *ctx = (bobc_ctx_t *)ud;
    size_t req = size ? size : 1u;
    if (req > SIZE_MAX - 16u) return NULL;
    size_t total = 0;
    uint32_t b = musl_pool_bin(req + 16u, &total);
    if (b < 12u && ctx && ctx->bin_head[b]) {
        void *ptr = ctx->bin_head[b];
        ctx->bin_head[b] = *(void **)ptr;
        uint64_t *raw = ((uint64_t *)ptr) - 2;
        if (!(raw[0] & 0x100ULL)) {
            ctx->pool_bytes = (ctx->pool_bytes >= total) ? (ctx->pool_bytes - total) : 0;
        }
        return ptr;
    }
    /* Carve <= 64 KiB blocks from demand-paged 256 KiB bump slabs (eliminates 30+ mmap/munmap syscalls!) */
    if (b <= 8u && ctx && ctx->slab_count < 16u) {
        if (ctx->slab_rem < total) {
            size_t slab_sz = 262144u;
            if (ctx->budget.max_memory_bytes > 0 && ctx->budget.max_memory_bytes < 512u * 1024u) {
                slab_sz = 0;
            }
            if (slab_sz >= total) {
                musl_slab_t *sl = (musl_slab_t *)malloc(sizeof(musl_slab_t) + slab_sz);
                if (sl) {
                    sl->next = (musl_slab_t *)ctx->slab_head;
                    sl->_align_pad = 0;
                    ctx->slab_head = sl;
                    ctx->slab_count++;
                    ctx->slab_cur = (uint8_t *)(sl + 1);
                    ctx->slab_rem = slab_sz;
                }
            }
        }
        if (ctx->slab_rem >= total) {
            uint64_t *raw = (uint64_t *)ctx->slab_cur;
            ctx->slab_cur += total;
            ctx->slab_rem -= total;
            raw[0] = (uint64_t)b | 0x100ULL;
            raw[1] = (uint64_t)(total - 16u);
            return (void *)(raw + 2);
        }
    }
    uint64_t *raw = (uint64_t *)malloc(total);
    if (!raw) return NULL;
    raw[0] = (uint64_t)b;
    raw[1] = (uint64_t)(total - 16u);
    return (void *)(raw + 2);
}

static void musl_pool_free(void *ud, void *ptr, size_t size) {
    (void)size;
    if (!ptr) return;
    bobc_ctx_t *ctx = (bobc_ctx_t *)ud;
    uint64_t *raw = ((uint64_t *)ptr) - 2;
    uint32_t b = (uint32_t)(raw[0] & 0xFFULL);
    bool from_slab = (raw[0] & 0x100ULL) != 0;
    if (from_slab && b < 12u && ctx) {
        *(void **)ptr = ctx->bin_head[b];
        ctx->bin_head[b] = ptr;
        return;
    }
    if (b < 12u && ctx) {
        size_t total = (size_t)256u << b;
        if (ctx->pool_bytes + total <= 2u * 1024u * 1024u) {
            *(void **)ptr = ctx->bin_head[b];
            ctx->bin_head[b] = ptr;
            ctx->pool_bytes += total;
            return;
        }
    }
    free(raw);
}

static void *musl_pool_realloc(void *ud, void *ptr, size_t old_size, size_t new_size, size_t align) {
    if (!ptr) return musl_pool_alloc(ud, new_size, align);
    uint64_t *raw = ((uint64_t *)ptr) - 2;
    size_t old_cap = (size_t)raw[1];
    size_t req = new_size ? new_size : 1u;
    if (req <= old_cap) return ptr;
    void *np = musl_pool_alloc(ud, req, align);
    if (!np) return NULL;
    size_t copy_n = old_size < old_cap ? old_size : old_cap;
    if (copy_n == 0) copy_n = old_cap;
    if (copy_n > req) copy_n = req;
    memcpy(np, ptr, copy_n);
    musl_pool_free(ud, ptr, old_size);
    return np;
}

static void musl_pool_drain(bobc_ctx_t *ctx) {
    for (uint32_t b = 0; b < 12u; ++b) {
        void *p = ctx->bin_head[b];
        while (p) {
            void *nxt = *(void **)p;
            uint64_t *raw = ((uint64_t *)p) - 2;
            if (!(raw[0] & 0x100ULL)) free(raw);
            p = nxt;
        }
        ctx->bin_head[b] = NULL;
    }
    musl_slab_t *sl = (musl_slab_t *)ctx->slab_head;
    while (sl) {
        musl_slab_t *nxt = sl->next;
        free(sl);
        sl = nxt;
    }
    ctx->slab_head = NULL;
    ctx->slab_cur = NULL;
    ctx->slab_rem = 0;
    ctx->slab_count = 0;
    ctx->pool_bytes = 0;
}
#endif

bobc_budget_t bobc_budget_default(void) {
    bobc_budget_t b = {0};
    b.max_memory_bytes = 256ULL * 1024ULL * 1024ULL;
    b.max_cache_bytes = 64ULL * 1024ULL * 1024ULL;
    b.max_statements = 8192u;
    b.max_loop_iters = 100000u;
    b.max_recursion = 64u;
    b.max_triangles = 2000000u;
    b.max_output_bytes = 512ULL * 1024ULL * 1024ULL;
    b.max_job_ms = 120000u;
    b.max_threads = 0u;
    b.force_scalar = false;
    return b;
}

bobc_eval_opts_t bobc_eval_opts_default(void) {
    bobc_eval_opts_t o = {0};
    o.strict = true;
    o.critique = false;
    o.report_disjoint = false;
    o.scene_mode = false;
    o.merge_mode = false;
    o.contact_tolerance = 0.0;
    o.time_sec = 0.0;
    o.frame = 0u;
    o.total_frames = 1u;
    o.fps = 30.0;
    o.default_unit = BOBC_UNIT_M;
    o.pivot = BOBC_PIVOT_ORIGIN;
    o.clip_name = NULL;
    return o;
}

bobc_render_opts_t bobc_render_opts_default(void) {
    bobc_render_opts_t o = {0};
    o.width = 640u;
    o.height = 360u;
    o.spp = 16u;
    o.max_bounces = 6u;
    o.seed = 42u;
    o.threads = 0u;
    o.mode = BOBC_RENDER_DRAFT;
    o.view = BOBC_VIEW_SCENE;
    o.denoise = true;
    o.transparent = false;
    o.ground = true;
    o.aa_2x = false;
    o.exposure = 0.0;
    o.section_z = 0.0;
    o.has_section_z = false;
    o.tile_size = 32u;
    return o;
}

bobc_export_opts_t bobc_export_opts_default(void) {
    bobc_export_opts_t o = {0};
    o.format = BOBC_FMT_GLB;
    o.scene_all = false;
    o.merge_single_mesh = false;
    o.ascii = false;
    o.callouts = false;
    o.fit_spec = NULL;
    o.pivot = BOBC_PIVOT_ORIGIN;
    o.unit_override = BOBC_UNIT_M;
    o.has_unit_override = false;
    o.frames = 1u;
    o.fps = 30.0;
    return o;
}

/* =========================================================================
 * LRU Pure-Op Mesh Cache
 * ========================================================================= */

struct bobc_cache_entry {
    uint64_t key;
    bobc_mesh_t *mesh;
    size_t approx_bytes;
    struct bobc_cache_entry *prev;
    struct bobc_cache_entry *next;
};

static size_t mesh_approx_bytes(const bobc_mesh_t *m) {
    if (!m) return 0;
    size_t vb = (size_t)m->vert_cap * (3u * sizeof(double) + 2u * sizeof(float));
    size_t tb = (size_t)m->tri_cap * (3u * sizeof(uint32_t) + sizeof(uint8_t));
    return sizeof(bobc_mesh_t) + vb + tb;
}

static void cache_unlink(bobc_ctx_t *ctx, bobc_cache_entry_t *e) {
    if (e->prev) e->prev->next = e->next;
    else ctx->cache_head = e->next;
    if (e->next) e->next->prev = e->prev;
    else ctx->cache_tail = e->prev;
    e->prev = e->next = NULL;
}

static void cache_push_front(bobc_ctx_t *ctx, bobc_cache_entry_t *e) {
    e->prev = NULL;
    e->next = ctx->cache_head;
    if (ctx->cache_head) ctx->cache_head->prev = e;
    else ctx->cache_tail = e;
    ctx->cache_head = e;
}

static void cache_evict_tail(bobc_ctx_t *ctx) {
    bobc_cache_entry_t *e = ctx->cache_tail;
    if (!e) return;
    cache_unlink(ctx, e);
    if (ctx->cache_bytes >= e->approx_bytes) ctx->cache_bytes -= e->approx_bytes;
    else ctx->cache_bytes = 0;
    bobc_mesh_release(e->mesh);
    ctx->alloc.free_fn(ctx->alloc.user_data, e, sizeof(*e));
}

void bobc_cache_clear(bobc_ctx_t *ctx) {
    if (!ctx) return;
    while (ctx->cache_tail) {
        cache_evict_tail(ctx);
    }
}

bobc_mesh_t *bobc_cache_get(bobc_ctx_t *ctx, uint64_t key) {
    if (!ctx || key == 0 || ctx->budget.max_cache_bytes == 0) return NULL;
    for (bobc_cache_entry_t *e = ctx->cache_head; e; e = e->next) {
        if (e->key == key) {
            if (e != ctx->cache_head) {
                cache_unlink(ctx, e);
                cache_push_front(ctx, e);
            }
            ctx->cache_hits++;
            return bobc_mesh_retain(e->mesh);
        }
    }
    ctx->cache_misses++;
    return NULL;
}

void bobc_cache_put(bobc_ctx_t *ctx, uint64_t key, bobc_mesh_t *mesh) {
    if (!ctx || !mesh || key == 0 || ctx->budget.max_cache_bytes == 0) return;
    size_t sz = mesh_approx_bytes(mesh);
    if (sz > ctx->budget.max_cache_bytes) return;

    for (bobc_cache_entry_t *e = ctx->cache_head; e; e = e->next) {
        if (e->key == key) {
            if (e != ctx->cache_head) {
                cache_unlink(ctx, e);
                cache_push_front(ctx, e);
            }
            return;
        }
    }
    while (ctx->cache_bytes + sz > ctx->budget.max_cache_bytes && ctx->cache_tail) {
        cache_evict_tail(ctx);
    }
    bobc_cache_entry_t *e = (bobc_cache_entry_t *)ctx->alloc.alloc(ctx->alloc.user_data, sizeof(*e), _Alignof(bobc_cache_entry_t));
    if (!e) return;
    e->key = key;
    e->mesh = bobc_mesh_retain(mesh);
    e->approx_bytes = sz;
    e->prev = e->next = NULL;
    cache_push_front(ctx, e);
    ctx->cache_bytes += sz;
}

/* =========================================================================
 * Context & Budget-Checked Allocation
 * ========================================================================= */

bobc_ctx_t *bobc_ctx_create(const bobc_allocator_t *alloc, const bobc_budget_t *budget) {
    bool use_custom = (alloc && alloc->alloc && alloc->free_fn);
    bobc_allocator_t a;
    if (use_custom) {
        a = *alloc;
    } else {
        a.user_data = NULL;
        a.alloc = default_alloc;
        a.realloc_fn = default_realloc;
        a.free_fn = default_free;
    }
    bobc_ctx_t *ctx = (bobc_ctx_t *)a.alloc(a.user_data, sizeof(bobc_ctx_t), _Alignof(bobc_ctx_t));
    if (!ctx) return NULL;
    memset(ctx, 0, sizeof(*ctx));
    ctx->alloc = a;
#ifdef BOBC_MUSL_POOL_ACTIVE
    if (!use_custom) {
        ctx->alloc.user_data = ctx;
        ctx->alloc.alloc = musl_pool_alloc;
        ctx->alloc.realloc_fn = musl_pool_realloc;
        ctx->alloc.free_fn = musl_pool_free;
        ctx->using_musl_pool = true;
    }
#endif
    ctx->budget = budget ? *budget : bobc_budget_default();
    ctx->simd_tier = ctx->budget.force_scalar ? BOBC_SIMD_SCALAR : bobc_detect_simd();
#ifndef BOBC_WASM_FREESTANDING
    const char *env_scalar = getenv("BOBC_FORCE_SCALAR");
    if (env_scalar && env_scalar[0] == '1') {
        ctx->simd_tier = BOBC_SIMD_SCALAR;
    }
#endif
    return ctx;
}

void bobc_ctx_destroy(bobc_ctx_t *ctx) {
    if (!ctx) return;
    bobc_cache_clear(ctx);
    bobc_textures_clear(ctx);
#ifdef BOBC_MUSL_POOL_ACTIVE
    if (ctx->using_musl_pool) {
        musl_pool_drain(ctx);
        free(ctx);
        return;
    }
#endif
    bobc_allocator_t a = ctx->alloc;
    a.free_fn(a.user_data, ctx, sizeof(bobc_ctx_t));
}

void bobc_ctx_set_asset_loader(bobc_ctx_t *ctx, const bobc_asset_loader_t *loader) {
    if (!ctx) return;
    if (loader && loader->load) {
        ctx->assets = *loader;
        ctx->has_assets = true;
    } else {
        memset(&ctx->assets, 0, sizeof(ctx->assets));
        ctx->has_assets = false;
    }
}

bobc_status_t bobc_ctx_get_stats(const bobc_ctx_t *ctx, bobc_stats_t *out_stats) {
    if (!ctx || !out_stats) return BOBC_ERR_INVALID_ARG;
    out_stats->current_bytes = ctx->current_bytes;
    out_stats->peak_bytes = ctx->peak_bytes;
    out_stats->cache_bytes = ctx->cache_bytes;
    out_stats->cache_hits = ctx->cache_hits;
    out_stats->cache_misses = ctx->cache_misses;
    out_stats->alloc_count = ctx->alloc_count;
    out_stats->free_count = ctx->free_count;
    out_stats->active_simd = ctx->simd_tier;
    return BOBC_OK;
}

void *bobc_alloc(bobc_ctx_t *ctx, size_t size) {
    if (!ctx) return malloc(size ? size : 1);
    size_t next_bytes = 0;
    if (!bobc_checked_add_sz(ctx->current_bytes, size, &next_bytes)) return NULL;
    if (ctx->budget.max_memory_bytes > 0 && next_bytes > ctx->budget.max_memory_bytes) {
        /* Try evicting pure-op cache under budget pressure */
        while (ctx->cache_tail && ctx->current_bytes + size > ctx->budget.max_memory_bytes) {
            cache_evict_tail(ctx);
        }
        if (ctx->current_bytes + size > ctx->budget.max_memory_bytes) return NULL;
        next_bytes = ctx->current_bytes + size;
    }
    void *p = ctx->alloc.alloc(ctx->alloc.user_data, size ? size : 1, 16);
    if (!p) return NULL;
    ctx->current_bytes = next_bytes;
    if (ctx->current_bytes > ctx->peak_bytes) ctx->peak_bytes = ctx->current_bytes;
    ctx->alloc_count++;
    return p;
}

void *bobc_calloc(bobc_ctx_t *ctx, size_t count, size_t elem_size) {
    size_t total = 0;
    if (!bobc_checked_mul_sz(count, elem_size, &total)) return NULL;
    void *p = bobc_alloc(ctx, total);
    if (p && total > 0) memset(p, 0, total);
    return p;
}

void *bobc_realloc(bobc_ctx_t *ctx, void *ptr, size_t old_size, size_t new_size) {
    if (!ptr) return bobc_alloc(ctx, new_size);
    if (!ctx) return realloc(ptr, new_size ? new_size : 1);
    if (new_size > old_size) {
        size_t delta = new_size - old_size;
        size_t next_bytes = 0;
        if (!bobc_checked_add_sz(ctx->current_bytes, delta, &next_bytes)) return NULL;
        if (ctx->budget.max_memory_bytes > 0 && next_bytes > ctx->budget.max_memory_bytes) {
            while (ctx->cache_tail && ctx->current_bytes + delta > ctx->budget.max_memory_bytes) {
                cache_evict_tail(ctx);
            }
            if (ctx->current_bytes + delta > ctx->budget.max_memory_bytes) return NULL;
        }
    }
    void *p = NULL;
    if (ctx->alloc.realloc_fn) {
        p = ctx->alloc.realloc_fn(ctx->alloc.user_data, ptr, old_size, new_size ? new_size : 1, 16);
    } else {
        p = ctx->alloc.alloc(ctx->alloc.user_data, new_size ? new_size : 1, 16);
        if (p) {
            size_t copy_n = old_size < new_size ? old_size : new_size;
            if (copy_n > 0) memcpy(p, ptr, copy_n);
            ctx->alloc.free_fn(ctx->alloc.user_data, ptr, old_size);
        }
    }
    if (!p) return NULL;
    if (new_size >= old_size) {
        ctx->current_bytes += (new_size - old_size);
        if (ctx->current_bytes > ctx->peak_bytes) ctx->peak_bytes = ctx->current_bytes;
    } else {
        size_t diff = old_size - new_size;
        ctx->current_bytes = (ctx->current_bytes >= diff) ? (ctx->current_bytes - diff) : 0;
    }
    return p;
}

void bobc_free(bobc_ctx_t *ctx, void *ptr, size_t size) {
    if (!ptr) return;
    if (!ctx) { free(ptr); return; }
    ctx->alloc.free_fn(ctx->alloc.user_data, ptr, size);
    ctx->current_bytes = (ctx->current_bytes >= size) ? (ctx->current_bytes - size) : 0;
    ctx->free_count++;
}

char *bobc_strdup(bobc_ctx_t *ctx, const char *s) {
    if (!s) return NULL;
    size_t n = strlen(s);
    char *copy = (char *)bobc_alloc(ctx, n + 1);
    if (!copy) return NULL;
    memcpy(copy, s, n + 1);
    return copy;
}

/* =========================================================================
 * Dynamic Buffer & Streaming Writer Helpers
 * ========================================================================= */

bool bobc_buf_init(bobc_buf_t *b, bobc_ctx_t *ctx, size_t initial_cap) {
    memset(b, 0, sizeof(*b));
    b->ctx = ctx;
    if (initial_cap > 0) {
        b->data = (uint8_t *)bobc_alloc(ctx, initial_cap);
        if (!b->data) return false;
        b->cap = initial_cap;
    }
    return true;
}

void bobc_buf_free(bobc_buf_t *b) {
    if (!b) return;
    if (b->data) bobc_free(b->ctx, b->data, b->cap);
    b->data = NULL;
    b->len = 0;
    b->cap = 0;
}

bool bobc_buf_reserve(bobc_buf_t *b, size_t extra) {
    size_t need = 0;
    if (!bobc_checked_add_sz(b->len, extra, &need)) return false;
    if (need <= b->cap) return true;
    size_t ncap = b->cap ? b->cap : 256u;
    while (ncap < need) {
        if (ncap > SIZE_MAX / 2) { ncap = need; break; }
        ncap *= 2;
    }
    uint8_t *nd = (uint8_t *)bobc_realloc(b->ctx, b->data, b->cap, ncap);
    if (!nd) return false;
    b->data = nd;
    b->cap = ncap;
    return true;
}

bool bobc_buf_append(bobc_buf_t *b, const void *src, size_t n) {
    if (n == 0) return true;
    if (!bobc_buf_reserve(b, n)) return false;
    memcpy(b->data + b->len, src, n);
    b->len += n;
    return true;
}

bool bobc_buf_printf(bobc_buf_t *b, const char *fmt, ...) {
    char tmp[1024];
    va_list ap;
    va_start(ap, fmt);
#ifdef BOBC_WASM_FREESTANDING
    /* Simple fallback in freestanding builds handled via snprintf */
    int n = 0;
    (void)ap;
    (void)fmt;
    (void)tmp;
    return false;
#else
    int n = vsnprintf(tmp, sizeof(tmp), fmt, ap);
    va_end(ap);
    if (n < 0) return false;
    if ((size_t)n < sizeof(tmp)) {
        return bobc_buf_append(b, tmp, (size_t)n);
    }
    char *heap = (char *)bobc_alloc(b->ctx, (size_t)n + 1);
    if (!heap) return false;
    va_start(ap, fmt);
    vsnprintf(heap, (size_t)n + 1, fmt, ap);
    va_end(ap);
    bool ok = bobc_buf_append(b, heap, (size_t)n);
    bobc_free(b->ctx, heap, (size_t)n + 1);
    return ok;
#endif
}

bobc_status_t bobc_writer_write_all(bobc_writer_t *w, const uint8_t *data, size_t len) {
    if (!w || !w->write) return BOBC_ERR_INVALID_ARG;
    if (len == 0) return BOBC_OK;
    uint64_t next = 0;
    if (!bobc_checked_add_u64(w->bytes_written, (uint64_t)len, &next)) return BOBC_ERR_OVERFLOW;
    if (w->max_bytes > 0 && next > w->max_bytes) return BOBC_ERR_BUDGET;
    bobc_status_t st = w->write(w->user_data, data, len);
    if (st == BOBC_OK) w->bytes_written = next;
    return st;
}

bobc_status_t bobc_writer_printf(bobc_writer_t *w, const char *fmt, ...) {
#ifdef BOBC_WASM_FREESTANDING
    (void)w; (void)fmt;
    return BOBC_ERR_UNSUPPORTED;
#else
    char tmp[1024];
    va_list ap;
    va_start(ap, fmt);
    int n = vsnprintf(tmp, sizeof(tmp), fmt, ap);
    va_end(ap);
    if (n < 0) return BOBC_ERR_IO;
    if ((size_t)n < sizeof(tmp)) {
        return bobc_writer_write_all(w, (const uint8_t *)tmp, (size_t)n);
    }
    char *heap = (char *)malloc((size_t)n + 1);
    if (!heap) return BOBC_ERR_OOM;
    va_start(ap, fmt);
    vsnprintf(heap, (size_t)n + 1, fmt, ap);
    va_end(ap);
    bobc_status_t st = bobc_writer_write_all(w, (const uint8_t *)heap, (size_t)n);
    free(heap);
    return st;
#endif
}

double bobc_unit_to_meters(bobc_unit_t u) {
    switch (u) {
        case BOBC_UNIT_M:  return 1.0;
        case BOBC_UNIT_CM: return 0.01;
        case BOBC_UNIT_MM: return 0.001;
        case BOBC_UNIT_UM: return 1e-6;
        case BOBC_UNIT_IN: return 0.0254;
        case BOBC_UNIT_FT: return 0.3048;
    }
    return 1.0;
}

const char *bobc_unit_name(bobc_unit_t u) {
    switch (u) {
        case BOBC_UNIT_M:  return "m";
        case BOBC_UNIT_CM: return "cm";
        case BOBC_UNIT_MM: return "mm";
        case BOBC_UNIT_UM: return "um";
        case BOBC_UNIT_IN: return "in";
        case BOBC_UNIT_FT: return "ft";
    }
    return "m";
}

const char *bobc_status_str(bobc_status_t st) {
    switch (st) {
        case BOBC_OK: return "ok";
        case BOBC_ERR_INVALID_ARG: return "invalid_arg";
        case BOBC_ERR_INVALID_HANDLE: return "invalid_handle";
        case BOBC_ERR_OOM: return "out_of_memory";
        case BOBC_ERR_BUDGET: return "budget_exceeded";
        case BOBC_ERR_SYNTAX: return "syntax_error";
        case BOBC_ERR_EVAL: return "eval_error";
        case BOBC_ERR_GEOM: return "geometry_error";
        case BOBC_ERR_NON_MANIFOLD: return "non_manifold";
        case BOBC_ERR_UNSUPPORTED: return "unsupported";
        case BOBC_ERR_IO: return "io_error";
        case BOBC_ERR_CANCELED: return "canceled";
        case BOBC_ERR_ASSERT: return "assertion_failed";
        case BOBC_ERR_OVERFLOW: return "overflow";
    }
    return "unknown";
}
