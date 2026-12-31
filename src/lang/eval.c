#include "lang/lang.h"

/* =========================================================================
 * Runtime Values, Lexical Scopes & Content-Hashed Pure-Op Evaluator
 * ========================================================================= */

typedef enum {
    VAL_NONE = 0,
    VAL_NUM,
    VAL_BOOL,
    VAL_STR,
    VAL_LIST,
    VAL_MESH,
    VAL_SKETCH,
    VAL_RIG
} val_kind_t;

typedef struct val_s val_t;

typedef struct {
    val_t *items;
    uint32_t count;
    uint32_t cap;
} val_list_t;

struct val_s {
    val_kind_t kind;
    uint64_t hash;
    union {
        double num;
        bool bval;
        char *str;
        val_list_t list;
        bobc_mesh_t *mesh;
        bobc_sketch2d_t *sketch;
        bobc_rig_t *rig;
    } u;
};

typedef struct {
    char *name;
    val_t val;
    bool is_part;
    bool consumed;
    double eval_ms;
} binding_t;

typedef struct {
    char *name;
    const bobc_ast_t *def_node;
} func_def_t;

typedef struct {
    bobc_ctx_t *ctx;
    bobc_doc_t *doc;
    bobc_scene_t *scene;
    const bobc_eval_opts_t *opts;
    bobc_job_t *job;

    binding_t *vars;
    uint32_t var_count;
    uint32_t var_cap;

    func_def_t *funcs;
    uint32_t func_count;
    uint32_t func_cap;

    uint32_t rec_depth;
    uint32_t loop_iters;
    bobc_status_t err;
    bobc_drop_spec_t pending_drop;
    bool has_pending_drop;
} eval_t;

/* Value lifecycle */
static val_t val_none(void) { val_t v; memset(&v, 0, sizeof(v)); v.kind = VAL_NONE; v.hash = 0x101ULL; return v; }
static val_t val_num(double x) {
    val_t v; memset(&v, 0, sizeof(v)); v.kind = VAL_NUM; v.u.num = x;
    uint64_t bits = 0; memcpy(&bits, &x, sizeof(bits));
    v.hash = bobc_hash_mix64(0x202ULL, bits);
    return v;
}
static val_t val_bool(bool b) {
    val_t v; memset(&v, 0, sizeof(v)); v.kind = VAL_BOOL; v.u.bval = b;
    v.hash = b ? 0x303ULL : 0x304ULL;
    return v;
}
static val_t val_str(bobc_ctx_t *ctx, const char *s) {
    val_t v; memset(&v, 0, sizeof(v)); v.kind = VAL_STR;
    v.u.str = bobc_strdup(ctx, s ? s : "");
    v.hash = bobc_fnv1a64(s ? s : "", s ? strlen(s) : 0);
    return v;
}
static val_t val_mesh(bobc_mesh_t *m) {
    val_t v; memset(&v, 0, sizeof(v)); v.kind = VAL_MESH; v.u.mesh = m;
    if (m) {
        if (m->content_hash == 0) bobc_mesh_rehash(m);
        v.hash = m->content_hash;
    }
    return v;
}
static val_t val_sketch(bobc_sketch2d_t *sk) {
    val_t v; memset(&v, 0, sizeof(v)); v.kind = VAL_SKETCH; v.u.sketch = sk;
    v.hash = (uint64_t)(uintptr_t)sk;
    return v;
}
static val_t val_rig(bobc_rig_t *r) {
    val_t v; memset(&v, 0, sizeof(v)); v.kind = VAL_RIG; v.u.rig = r;
    v.hash = (uint64_t)(uintptr_t)r;
    return v;
}

static void val_free(bobc_ctx_t *ctx, val_t *v) {
    if (!v) return;
    switch (v->kind) {
        case VAL_STR:
            if (v->u.str) bobc_free(ctx, v->u.str, strlen(v->u.str) + 1);
            break;
        case VAL_LIST:
            for (uint32_t i = 0; i < v->u.list.count; ++i) val_free(ctx, &v->u.list.items[i]);
            if (v->u.list.items) bobc_free(ctx, v->u.list.items, (size_t)v->u.list.cap * sizeof(val_t));
            break;
        case VAL_MESH:
            bobc_mesh_release(v->u.mesh);
            break;
        case VAL_SKETCH:
            bobc_sketch_free(v->u.sketch);
            break;
        case VAL_RIG:
            if (v->u.rig) bobc_free(ctx, v->u.rig, sizeof(bobc_rig_t));
            break;
        default: break;
    }
    memset(v, 0, sizeof(*v));
}

static val_t val_clone(bobc_ctx_t *ctx, const val_t *v) {
    if (!v) return val_none();
    switch (v->kind) {
        case VAL_NONE: return val_none();
        case VAL_NUM:  return val_num(v->u.num);
        case VAL_BOOL: return val_bool(v->u.bval);
        case VAL_STR:  return val_str(ctx, v->u.str);
        case VAL_MESH: return val_mesh(bobc_mesh_retain(v->u.mesh));
        case VAL_SKETCH: return val_sketch(bobc_sketch_clone(v->u.sketch));
        case VAL_RIG: {
            bobc_rig_t *r = (bobc_rig_t *)bobc_alloc(ctx, sizeof(bobc_rig_t));
            if (r && v->u.rig) *r = *v->u.rig;
            return val_rig(r);
        }
        case VAL_LIST: {
            val_t out; memset(&out, 0, sizeof(out)); out.kind = VAL_LIST;
            out.hash = v->hash;
            if (v->u.list.count > 0) {
                out.u.list.items = (val_t *)bobc_alloc(ctx, (size_t)v->u.list.count * sizeof(val_t));
                if (!out.u.list.items) return val_none();
                out.u.list.cap = v->u.list.count;
                for (uint32_t i = 0; i < v->u.list.count; ++i) {
                    out.u.list.items[i] = val_clone(ctx, &v->u.list.items[i]);
                }
                out.u.list.count = v->u.list.count;
            }
            return out;
        }
    }
    return val_none();
}

static bool val_list_push(bobc_ctx_t *ctx, val_t *list, val_t item) {
    if (list->u.list.count == list->u.list.cap) {
        uint32_t nc = list->u.list.cap ? list->u.list.cap * 2u : 8u;
        val_t *ni = (val_t *)bobc_realloc(ctx, list->u.list.items,
                                          (size_t)list->u.list.cap * sizeof(val_t),
                                          (size_t)nc * sizeof(val_t));
        if (!ni) { val_free(ctx, &item); return false; }
        list->u.list.items = ni;
        list->u.list.cap = nc;
    }
    list->hash = bobc_hash_mix64(list->hash, item.hash);
    list->u.list.items[list->u.list.count++] = item;
    return true;
}

static bool val_truthy(const val_t *v) {
    if (!v) return false;
    switch (v->kind) {
        case VAL_NONE: return false;
        case VAL_BOOL: return v->u.bval;
        case VAL_NUM:  return fabs(v->u.num) > 0.0;
        case VAL_STR:  return v->u.str && v->u.str[0] != '\0';
        case VAL_LIST: return v->u.list.count > 0;
        case VAL_MESH: return v->u.mesh != NULL;
        default: return true;
    }
}

static double val_as_num(const val_t *v, double def) {
    if (!v) return def;
    if (v->kind == VAL_NUM) return v->u.num;
    if (v->kind == VAL_BOOL) return v->u.bval ? 1.0 : 0.0;
    return def;
}

static bool val_as_v3(const val_t *v, bobc_v3 *out) {
    if (!v || v->kind != VAL_LIST || v->u.list.count < 2) return false;
    if (v->u.list.items[0].kind != VAL_NUM) return false;
    out->x = val_as_num(&v->u.list.items[0], 0.0);
    out->y = val_as_num(&v->u.list.items[1], 0.0);
    out->z = (v->u.list.count >= 3) ? val_as_num(&v->u.list.items[2], 0.0) : 0.0;
    return true;
}

static bool val_as_v2(const val_t *v, bobc_v2 *out) {
    if (!v || v->kind != VAL_LIST || v->u.list.count < 2) return false;
    if (v->u.list.items[0].kind != VAL_NUM) return false;
    out->x = val_as_num(&v->u.list.items[0], 0.0);
    out->y = val_as_num(&v->u.list.items[1], 0.0);
    return true;
}

static int parse_axis_val(const val_t *v, int def) {
    if (!v) return def;
    if (v->kind == VAL_STR && v->u.str) {
        if (strcmp(v->u.str, "x") == 0 || strcmp(v->u.str, "X") == 0) return 0;
        if (strcmp(v->u.str, "y") == 0 || strcmp(v->u.str, "Y") == 0) return 1;
        if (strcmp(v->u.str, "z") == 0 || strcmp(v->u.str, "Z") == 0) return 2;
    }
    return def;
}

static void eval_fail(eval_t *ev, bobc_status_t st, uint32_t line, uint32_t col, const char *msg, const char *hint) {
    if (ev->err == BOBC_OK) {
        ev->err = st;
        if (ev->doc) bobc_doc_push_diag(ev->doc, st, line, col, false, msg, hint);
    }
}

/* Variable scope helpers */
static void env_set(eval_t *ev, const char *name, val_t val, bool is_part) {
    for (uint32_t i = ev->var_count; i > 0; --i) {
        if (strcmp(ev->vars[i - 1].name, name) == 0) {
            val_free(ev->ctx, &ev->vars[i - 1].val);
            ev->vars[i - 1].val = val;
            ev->vars[i - 1].is_part = is_part;
            ev->vars[i - 1].consumed = false;
            ev->vars[i - 1].eval_ms = 0.0;
            return;
        }
    }
    if (ev->var_count == ev->var_cap) {
        uint32_t nc = ev->var_cap ? ev->var_cap * 2u : 32u;
        binding_t *nb = (binding_t *)bobc_realloc(ev->ctx, ev->vars, ev->var_cap * sizeof(binding_t), nc * sizeof(binding_t));
        if (!nb) { val_free(ev->ctx, &val); eval_fail(ev, BOBC_ERR_OOM, 1, 1, "out of memory binding variable", NULL); return; }
        ev->vars = nb; ev->var_cap = nc;
    }
    char *nm = bobc_strdup(ev->ctx, name);
    if (!nm) { val_free(ev->ctx, &val); eval_fail(ev, BOBC_ERR_OOM, 1, 1, "out of memory binding variable", NULL); return; }
    ev->vars[ev->var_count].name = nm;
    ev->vars[ev->var_count].val = val;
    ev->vars[ev->var_count].is_part = is_part;
    ev->vars[ev->var_count].consumed = false;
    ev->vars[ev->var_count].eval_ms = 0.0;
    ev->var_count++;
}

static void env_push(eval_t *ev, const char *name, val_t val) {
    if (ev->var_count == ev->var_cap) {
        uint32_t nc = ev->var_cap ? ev->var_cap * 2u : 32u;
        binding_t *nb = (binding_t *)bobc_realloc(ev->ctx, ev->vars, ev->var_cap * sizeof(binding_t), nc * sizeof(binding_t));
        if (!nb) { val_free(ev->ctx, &val); eval_fail(ev, BOBC_ERR_OOM, 1, 1, "out of memory pushing variable", NULL); return; }
        ev->vars = nb; ev->var_cap = nc;
    }
    char *nm = bobc_strdup(ev->ctx, name);
    if (!nm) { val_free(ev->ctx, &val); eval_fail(ev, BOBC_ERR_OOM, 1, 1, "out of memory pushing variable", NULL); return; }
    ev->vars[ev->var_count].name = nm;
    ev->vars[ev->var_count].val = val;
    ev->vars[ev->var_count].is_part = false;
    ev->vars[ev->var_count].consumed = false;
    ev->vars[ev->var_count].eval_ms = 0.0;
    ev->var_count++;
}

static void env_pop_to(eval_t *ev, uint32_t mark) {
    while (ev->var_count > mark) {
        ev->var_count--;
        bobc_free(ev->ctx, ev->vars[ev->var_count].name, strlen(ev->vars[ev->var_count].name) + 1);
        val_free(ev->ctx, &ev->vars[ev->var_count].val);
    }
}

static const val_t *env_get(eval_t *ev, const char *name) {
    for (uint32_t i = ev->var_count; i > 0; --i) {
        if (strcmp(ev->vars[i - 1].name, name) == 0) {
            return &ev->vars[i - 1].val;
        }
    }
    return NULL;
}

static const bobc_ast_t *env_get_func(const eval_t *ev, const char *name) {
    for (uint32_t i = ev->func_count; i > 0; --i) {
        if (strcmp(ev->funcs[i - 1].name, name) == 0) return ev->funcs[i - 1].def_node;
    }
    return NULL;
}

/* Argument pack for function & operator calls */
typedef struct {
    val_t pos[32];
    uint32_t npos;
    const char *kw_names[32];
    val_t kw_vals[32];
    uint32_t nkw;
    uint64_t hash;
} call_args_t;

static const val_t *arg_kw(const call_args_t *a, const char *k1, const char *k2) {
    for (uint32_t i = 0; i < a->nkw; ++i) {
        if (strcmp(a->kw_names[i], k1) == 0 || (k2 && strcmp(a->kw_names[i], k2) == 0)) {
            return &a->kw_vals[i];
        }
    }
    return NULL;
}

static const val_t *arg_get(const call_args_t *a, uint32_t idx, const char *kw1, const char *kw2) {
    const val_t *k = kw1 ? arg_kw(a, kw1, kw2) : NULL;
    if (k) return k;
    if (idx < a->npos) return &a->pos[idx];
    return NULL;
}

static void call_args_free(bobc_ctx_t *ctx, call_args_t *a) {
    for (uint32_t i = 0; i < a->npos; ++i) val_free(ctx, &a->pos[i]);
    for (uint32_t i = 0; i < a->nkw; ++i) val_free(ctx, &a->kw_vals[i]);
}

/* Apply common primitive placement kwargs: rot=, z0=, at=(x,y,z)|[(x,y,z),...] */
static val_t apply_placement(eval_t *ev, bobc_mesh_t *m, const call_args_t *args) {
    if (!m) return val_none();

    const val_t *rv = arg_kw(args, "rot", NULL);
    if (rv) {
        bobc_v3 r;
        if (val_as_v3(rv, &r)) {
            bobc_mesh_t *rm = bobc_op_rot(ev->ctx, m, r.x, r.y, r.z, v3(0, 0, 0));
            bobc_mesh_release(m);
            m = rm;
        }
    }

    const val_t *z0v = arg_kw(args, "z0", NULL);
    if (z0v && z0v->kind == VAL_NUM && m) {
        bobc_mesh_update_bbox(m);
        double dz = z0v->u.num - m->bbox_min[2];
        if (fabs(dz) > 1e-12) {
            bobc_mesh_t *mm = bobc_op_move(ev->ctx, m, 0.0, 0.0, dz);
            bobc_mesh_release(m);
            m = mm;
        }
    }

    const val_t *atv = arg_kw(args, "at", NULL);
    if (atv && m) {
        bobc_v3 pt;
        if (val_as_v3(atv, &pt)) {
            bobc_mesh_t *mm = bobc_op_move(ev->ctx, m, pt.x, pt.y, pt.z);
            bobc_mesh_release(m);
            return val_mesh(mm);
        }
        if (atv->kind == VAL_LIST && atv->u.list.count > 0 && atv->u.list.items[0].kind == VAL_LIST) {
            /* Return a list of translated copies! */
            val_t lst; memset(&lst, 0, sizeof(lst)); lst.kind = VAL_LIST; lst.hash = 0x555ULL;
            for (uint32_t i = 0; i < atv->u.list.count; ++i) {
                bobc_v3 p;
                if (val_as_v3(&atv->u.list.items[i], &p)) {
                    bobc_mesh_t *cp = bobc_op_move(ev->ctx, m, p.x, p.y, p.z);
                    val_list_push(ev->ctx, &lst, val_mesh(cp));
                }
            }
            bobc_mesh_release(m);
            return lst;
        }
    }
    return val_mesh(m);
}

/* Collect all meshes from a value (single mesh or nested list of meshes) */
static void collect_meshes(bobc_ctx_t *ctx, const val_t *v, const bobc_v3 *offset,
                           bobc_mesh_t ***arr, uint32_t *cnt, uint32_t *cap) {
    if (!v) return;
    if (v->kind == VAL_MESH && v->u.mesh) {
        if (*cnt == *cap) {
            uint32_t nc = *cap ? *cap * 2u : 16u;
            bobc_mesh_t **na = (bobc_mesh_t **)bobc_realloc(ctx, *arr, *cap * sizeof(bobc_mesh_t *), nc * sizeof(bobc_mesh_t *));
            if (!na) return;
            *arr = na;
            *cap = nc;
        }
        bobc_mesh_t *item = NULL;
        if (offset && (fabs(offset->x) > 1e-12 || fabs(offset->y) > 1e-12 || fabs(offset->z) > 1e-12)) {
            item = bobc_op_move(ctx, v->u.mesh, offset->x, offset->y, offset->z);
        } else {
            item = bobc_mesh_retain(v->u.mesh);
        }
        if (item) (*arr)[(*cnt)++] = item;
    } else if (v->kind == VAL_LIST) {
        for (uint32_t i = 0; i < v->u.list.count; ++i) {
            collect_meshes(ctx, &v->u.list.items[i], offset, arr, cnt, cap);
        }
    }
}

static unsigned int hex_nibble(char c) {
    if (c >= '0' && c <= '9') return (unsigned int)(c - '0');
    if (c >= 'a' && c <= 'f') return (unsigned int)(c - 'a' + 10);
    if (c >= 'A' && c <= 'F') return (unsigned int)(c - 'A' + 10);
    return 0u;
}

/* Parse hex color "#rrggbb" or rgb tuple */
static bool parse_color_val(const val_t *v, float out[4]) {
    if (!v) return false;
    if (v->kind == VAL_STR && v->u.str && v->u.str[0] == '#' && strlen(v->u.str) >= 7) {
        const char *s = v->u.str + 1;
        unsigned int r = (hex_nibble(s[0]) << 4) | hex_nibble(s[1]);
        unsigned int g = (hex_nibble(s[2]) << 4) | hex_nibble(s[3]);
        unsigned int b = (hex_nibble(s[4]) << 4) | hex_nibble(s[5]);
        out[0] = (float)r / 255.0f; out[1] = (float)g / 255.0f; out[2] = (float)b / 255.0f; out[3] = 1.0f;
        return true;
    }
    if (v->kind == VAL_LIST && v->u.list.count >= 3) {
        out[0] = (float)val_as_num(&v->u.list.items[0], 0.7);
        out[1] = (float)val_as_num(&v->u.list.items[1], 0.7);
        out[2] = (float)val_as_num(&v->u.list.items[2], 0.7);
        out[3] = (v->u.list.count >= 4) ? (float)val_as_num(&v->u.list.items[3], 1.0) : 1.0f;
        return true;
    }
    return false;
}

static val_t eval_expr(eval_t *ev, const bobc_ast_t *n);

/* Convert a list of 2D points or a sketch into a bobc_sketch2d_t */
static bobc_sketch2d_t *val_to_sketch(bobc_ctx_t *ctx, const val_t *v) {
    if (!v) return NULL;
    if (v->kind == VAL_SKETCH) return bobc_sketch_clone(v->u.sketch);
    if (v->kind == VAL_LIST && v->u.list.count >= 1) {
        /* Check if list of loops [[(x,y),...], ...] or single loop [(x,y), ...] */
        if (v->u.list.items[0].kind == VAL_LIST && v->u.list.items[0].u.list.count > 0 &&
            v->u.list.items[0].u.list.items[0].kind == VAL_LIST) {
            bobc_sketch2d_t *sk = bobc_sketch_new(ctx);
            if (!sk) return NULL;
            for (uint32_t li = 0; li < v->u.list.count; ++li) {
                const val_t *lv = &v->u.list.items[li];
                if (lv->kind != VAL_LIST || lv->u.list.count < 3) continue;
                bobc_v2 *pts = (bobc_v2 *)bobc_alloc(ctx, lv->u.list.count * sizeof(bobc_v2));
                if (!pts) { bobc_sketch_free(sk); return NULL; }
                for (uint32_t i = 0; i < lv->u.list.count; ++i) val_as_v2(&lv->u.list.items[i], &pts[i]);
                bobc_sketch_add_loop(sk, pts, lv->u.list.count);
                bobc_free(ctx, pts, lv->u.list.count * sizeof(bobc_v2));
            }
            return sk;
        }
        if (v->u.list.count >= 3) {
            bobc_sketch2d_t *sk = bobc_sketch_new(ctx);
            if (!sk) return NULL;
            bobc_v2 *pts = (bobc_v2 *)bobc_alloc(ctx, v->u.list.count * sizeof(bobc_v2));
            if (!pts) { bobc_sketch_free(sk); return NULL; }
            for (uint32_t i = 0; i < v->u.list.count; ++i) val_as_v2(&v->u.list.items[i], &pts[i]);
            bobc_sketch_add_loop(sk, pts, v->u.list.count);
            bobc_free(ctx, pts, v->u.list.count * sizeof(bobc_v2));
            return sk;
        }
    }
    return NULL;
}

/* Dispatch built-in functions, primitives, operators, and user-defined functions */
static val_t eval_call_name(eval_t *ev, const char *name, const call_args_t *args,
                            const val_t *piped_lhs, uint32_t line, uint32_t col)
{
    if (ev->err != BOBC_OK) return val_none();
    if (ev->job && bobc_job_is_canceled(ev->job)) { ev->err = BOBC_ERR_CANCELED; return val_none(); }

    /* Prepare effective argument view: if piped_lhs != NULL, prepend it for ops/user funcs */
    call_args_t eff = *args;
    if (piped_lhs) {
        if (eff.npos < 31) {
            memmove(&eff.pos[1], &eff.pos[0], eff.npos * sizeof(val_t));
            eff.pos[0] = *piped_lhs; /* borrowed shallow view; never freed via eff! */
            eff.npos++;
            eff.hash = bobc_hash_mix64(piped_lhs->hash, eff.hash);
        }
    }

    /* Check user-defined function first */
    const bobc_ast_t *udef = env_get_func(ev, name);
    if (udef) {
        if (++ev->rec_depth > ev->ctx->budget.max_recursion) {
            eval_fail(ev, BOBC_ERR_BUDGET, line, col, "recursion depth exceeded", NULL);
            ev->rec_depth--;
            return val_none();
        }
        uint32_t mark = ev->var_count;
        for (uint32_t pi = 0; pi < udef->u.def.param_count; ++pi) {
            const char *pname = udef->u.def.params[pi];
            const val_t *av = arg_get(&eff, pi, pname, NULL);
            val_t bound;
            if (av) bound = val_clone(ev->ctx, av);
            else if (udef->u.def.defaults[pi]) bound = eval_expr(ev, udef->u.def.defaults[pi]);
            else bound = val_none();
            env_push(ev, pname, bound);
        }
        val_t r = eval_expr(ev, udef->u.def.body);
        env_pop_to(ev, mark);
        ev->rec_depth--;
        return r;
    }

    /* Compute pure-op cache key for geometry operations */
    uint64_t op_key = bobc_fnv1a64(name, strlen(name));
    op_key = bobc_hash_mix64(op_key, eff.hash);
    op_key = bobc_hash_mix64(op_key, (uint64_t)ev->scene->unit);

    /* ==================== MATH & LIST BUILTINS ==================== */
    if (strcmp(name, "sqrt") == 0)    return val_num(sqrt(val_as_num(arg_get(&eff, 0, NULL, NULL), 0.0)));
    if (strcmp(name, "sin") == 0)     return val_num(sin(val_as_num(arg_get(&eff, 0, NULL, NULL), 0.0)));
    if (strcmp(name, "cos") == 0)     return val_num(cos(val_as_num(arg_get(&eff, 0, NULL, NULL), 0.0)));
    if (strcmp(name, "tan") == 0)     return val_num(tan(val_as_num(arg_get(&eff, 0, NULL, NULL), 0.0)));
    if (strcmp(name, "asin") == 0)    return val_num(asin(bobc_clamp(val_as_num(arg_get(&eff, 0, NULL, NULL), 0.0), -1.0, 1.0)));
    if (strcmp(name, "acos") == 0)    return val_num(acos(bobc_clamp(val_as_num(arg_get(&eff, 0, NULL, NULL), 0.0), -1.0, 1.0)));
    if (strcmp(name, "atan") == 0)    return val_num(atan(val_as_num(arg_get(&eff, 0, NULL, NULL), 0.0)));
    if (strcmp(name, "atan2") == 0)   return val_num(atan2(val_as_num(arg_get(&eff, 0, NULL, NULL), 0.0), val_as_num(arg_get(&eff, 1, NULL, NULL), 1.0)));
    if (strcmp(name, "exp") == 0)     return val_num(exp(val_as_num(arg_get(&eff, 0, NULL, NULL), 0.0)));
    if (strcmp(name, "log") == 0)     return val_num(log(val_as_num(arg_get(&eff, 0, NULL, NULL), 1.0)));
    if (strcmp(name, "pow") == 0)     return val_num(pow(val_as_num(arg_get(&eff, 0, NULL, NULL), 0.0), val_as_num(arg_get(&eff, 1, NULL, NULL), 1.0)));
    if (strcmp(name, "abs") == 0)     return val_num(fabs(val_as_num(arg_get(&eff, 0, NULL, NULL), 0.0)));
    if (strcmp(name, "floor") == 0)   return val_num(floor(val_as_num(arg_get(&eff, 0, NULL, NULL), 0.0)));
    if (strcmp(name, "ceil") == 0)    return val_num(ceil(val_as_num(arg_get(&eff, 0, NULL, NULL), 0.0)));
    if (strcmp(name, "round") == 0)   return val_num(round(val_as_num(arg_get(&eff, 0, NULL, NULL), 0.0)));
    if (strcmp(name, "int") == 0)     return val_num((double)(int64_t)val_as_num(arg_get(&eff, 0, NULL, NULL), 0.0));
    if (strcmp(name, "float") == 0)   return val_num(val_as_num(arg_get(&eff, 0, NULL, NULL), 0.0));
    if (strcmp(name, "radians") == 0 || strcmp(name, "rad") == 0) return val_num(bobc_deg2rad(val_as_num(arg_get(&eff, 0, NULL, NULL), 0.0)));
    if (strcmp(name, "degrees") == 0 || strcmp(name, "deg") == 0) return val_num(bobc_rad2deg(val_as_num(arg_get(&eff, 0, NULL, NULL), 0.0)));
    if (strcmp(name, "clamp") == 0)   return val_num(bobc_clamp(val_as_num(arg_get(&eff, 0, NULL, NULL), 0.0), val_as_num(arg_get(&eff, 1, NULL, NULL), 0.0), val_as_num(arg_get(&eff, 2, NULL, NULL), 1.0)));
    if (strcmp(name, "min") == 0) {
        double best = 1e300;
        for (uint32_t i = 0; i < eff.npos; ++i) {
            if (eff.pos[i].kind == VAL_LIST) {
                for (uint32_t j = 0; j < eff.pos[i].u.list.count; ++j) {
                    double x = val_as_num(&eff.pos[i].u.list.items[j], best);
                    if (x < best) best = x;
                }
            } else {
                double x = val_as_num(&eff.pos[i], best);
                if (x < best) best = x;
            }
        }
        return val_num(best);
    }
    if (strcmp(name, "max") == 0) {
        double best = -1e300;
        for (uint32_t i = 0; i < eff.npos; ++i) {
            if (eff.pos[i].kind == VAL_LIST) {
                for (uint32_t j = 0; j < eff.pos[i].u.list.count; ++j) {
                    double x = val_as_num(&eff.pos[i].u.list.items[j], best);
                    if (x > best) best = x;
                }
            } else {
                double x = val_as_num(&eff.pos[i], best);
                if (x > best) best = x;
            }
        }
        return val_num(best);
    }
    if (strcmp(name, "len") == 0) {
        const val_t *a0 = arg_get(&eff, 0, NULL, NULL);
        if (a0 && a0->kind == VAL_LIST) return val_num((double)a0->u.list.count);
        if (a0 && a0->kind == VAL_STR && a0->u.str) return val_num((double)strlen(a0->u.str));
        return val_num(0.0);
    }
    if (strcmp(name, "sum") == 0) {
        const val_t *a0 = arg_get(&eff, 0, NULL, NULL);
        double s = 0.0;
        if (a0 && a0->kind == VAL_LIST) {
            for (uint32_t i = 0; i < a0->u.list.count; ++i) s += val_as_num(&a0->u.list.items[i], 0.0);
        }
        return val_num(s);
    }
    if (strcmp(name, "rand") == 0) {
        uint32_t idx = (uint32_t)(int64_t)val_as_num(arg_get(&eff, 0, NULL, NULL), 0.0);
        uint32_t seed = (uint32_t)(int64_t)val_as_num(arg_get(&eff, 1, "seed", NULL), 0.0);
        uint32_t h = idx * 747796405u + seed * 2891336453u + 277803737u;
        h = ((h >> ((h >> 28u) + 4u)) ^ h) * 277803737u;
        h ^= (h >> 22u);
        return val_num((double)(h & 0xFFFFFFu) / (double)0x1000000u);
    }
    if (strcmp(name, "noise") == 0) {
        double x = val_as_num(arg_get(&eff, 0, NULL, NULL), 0.0);
        double y = val_as_num(arg_get(&eff, 1, NULL, NULL), 0.0);
        double z = val_as_num(arg_get(&eff, 2, NULL, NULL), 0.0);
        uint32_t seed = (uint32_t)val_as_num(arg_get(&eff, 3, "seed", NULL), 0.0);
        return val_num(bobc_query_noise3(x, y, z, seed));
    }
    if (strcmp(name, "range") == 0) {
        double start = 0.0, stop = 0.0, step = 1.0;
        if (eff.npos == 1) { stop = val_as_num(&eff.pos[0], 0.0); }
        else if (eff.npos >= 2) {
            start = val_as_num(&eff.pos[0], 0.0);
            stop  = val_as_num(&eff.pos[1], 0.0);
            if (eff.npos >= 3) step = val_as_num(&eff.pos[2], 1.0);
        }
        if (fabs(step) < 1e-12) step = 1.0;
        val_t lst; memset(&lst, 0, sizeof(lst)); lst.kind = VAL_LIST; lst.hash = 0x777ULL;
        uint32_t lim = 0;
        for (double x = start; (step > 0 ? x < stop - 1e-12 : x > stop + 1e-12) && lim < 10000u; x += step, ++lim) {
            val_list_push(ev->ctx, &lst, val_num(x));
        }
        return lst;
    }
    if (strcmp(name, "linspace") == 0) {
        double a = val_as_num(arg_get(&eff, 0, NULL, NULL), 0.0);
        double b = val_as_num(arg_get(&eff, 1, NULL, NULL), 1.0);
        int n = (int)val_as_num(arg_get(&eff, 2, NULL, NULL), 10.0);
        if (n < 1) n = 1;
        if (n > 10000) n = 10000;
        val_t lst; memset(&lst, 0, sizeof(lst)); lst.kind = VAL_LIST; lst.hash = 0x778ULL;
        for (int i = 0; i < n; ++i) {
            double t = (n == 1) ? 0.0 : ((double)i / (double)(n - 1));
            val_list_push(ev->ctx, &lst, val_num(a + (b - a) * t));
        }
        return lst;
    }
    if (strcmp(name, "str") == 0) {
        const val_t *v = arg_get(&eff, 0, NULL, NULL);
        char buf[128] = "";
        if (v) {
            if (v->kind == VAL_STR && v->u.str) return val_str(ev->ctx, v->u.str);
            else if (v->kind == VAL_NUM) snprintf(buf, sizeof(buf), "%.9g", v->u.num);
            else if (v->kind == VAL_BOOL) snprintf(buf, sizeof(buf), "%s", v->u.bval ? "true" : "false");
        }
        return val_str(ev->ctx, buf);
    }
    if (strcmp(name, "zip") == 0) {
        val_t lst; memset(&lst, 0, sizeof(lst)); lst.kind = VAL_LIST; lst.hash = 0x77BULL;
        if (eff.npos == 0) return lst;
        uint32_t min_len = UINT32_MAX;
        for (uint32_t a = 0; a < eff.npos; ++a) {
            if (eff.pos[a].kind != VAL_LIST) return lst;
            if (eff.pos[a].u.list.count < min_len) min_len = eff.pos[a].u.list.count;
        }
        for (uint32_t i = 0; i < min_len && ev->err == BOBC_OK; ++i) {
            val_t tup; memset(&tup, 0, sizeof(tup)); tup.kind = VAL_LIST; tup.hash = 0x77CULL;
            for (uint32_t a = 0; a < eff.npos; ++a) {
                val_list_push(ev->ctx, &tup, val_clone(ev->ctx, &eff.pos[a].u.list.items[i]));
            }
            val_list_push(ev->ctx, &lst, tup);
        }
        return lst;
    }
    if (strcmp(name, "spline") == 0 || strcmp(name, "bezier") == 0 || strcmp(name, "nurbs") == 0 || strcmp(name, "resample") == 0) {
        const val_t *pl = arg_get(&eff, 0, NULL, NULL);
        val_t out; memset(&out, 0, sizeof(out)); out.kind = VAL_LIST; out.hash = 0x77DULL;
        if (!pl || pl->kind != VAL_LIST || pl->u.list.count < 2) return out;
        uint32_t np = pl->u.list.count;
        /* Detect dimensionality (2D or 3D) from first point */
        uint32_t dim = 3;
        if (pl->u.list.items[0].kind == VAL_LIST && pl->u.list.items[0].u.list.count == 2) dim = 2;
        bobc_v3 *cp = (bobc_v3 *)bobc_calloc(ev->ctx, np, sizeof(bobc_v3));
        if (!cp) { eval_fail(ev, BOBC_ERR_OOM, line, col, "out of memory in curve generator", NULL); return out; }
        for (uint32_t i = 0; i < np; ++i) {
            if (dim == 2) {
                bobc_v2 p2 = {0, 0};
                val_as_v2(&pl->u.list.items[i], &p2);
                cp[i] = v3(p2.x, p2.y, 0.0);
            } else {
                val_as_v3(&pl->u.list.items[i], &cp[i]);
            }
        }
        if (strcmp(name, "spline") == 0) {
            int sub = (int)val_as_num(arg_get(&eff, 1, "n", "segs"), 8.0);
            if (sub < 1) sub = 1;
            if (sub > 128) sub = 128;
            bool closed = val_truthy(arg_kw(&eff, "closed", NULL));
            uint32_t nseg = closed ? np : (np - 1u);
            for (uint32_t s = 0; s < nseg; ++s) {
                uint32_t i1 = s;
                uint32_t i2 = (s + 1u) % np;
                uint32_t i0 = (s == 0) ? (closed ? np - 1u : 0u) : (s - 1u);
                uint32_t i3 = (s + 2u < np) ? (s + 2u) : (closed ? (s + 2u) % np : np - 1u);
                bobc_v3 p0 = cp[i0], p1 = cp[i1], p2 = cp[i2], p3 = cp[i3];
                int k_end = (s + 1u == nseg && !closed) ? sub : (sub - 1);
                for (int k = 0; k <= k_end; ++k) {
                    double t = (double)k / (double)sub;
                    double t2 = t * t, t3 = t2 * t;
                    double c0 = -0.5*t3 + t2 - 0.5*t;
                    double c1 =  1.5*t3 - 2.5*t2 + 1.0;
                    double c2 = -1.5*t3 + 2.0*t2 + 0.5*t;
                    double c3 =  0.5*t3 - 0.5*t2;
                    val_t pt; memset(&pt, 0, sizeof(pt)); pt.kind = VAL_LIST; pt.hash = 0x77EULL;
                    val_list_push(ev->ctx, &pt, val_num(c0*p0.x + c1*p1.x + c2*p2.x + c3*p3.x));
                    val_list_push(ev->ctx, &pt, val_num(c0*p0.y + c1*p1.y + c2*p2.y + c3*p3.y));
                    if (dim == 3) val_list_push(ev->ctx, &pt, val_num(c0*p0.z + c1*p1.z + c2*p2.z + c3*p3.z));
                    val_list_push(ev->ctx, &out, pt);
                }
            }
        } else if (strcmp(name, "bezier") == 0) {
            int segs = (int)val_as_num(arg_get(&eff, 1, "segs", "n"), 24.0);
            if (segs < 2) segs = 2;
            if (segs > 512) segs = 512;
            bobc_v3 *tmp = (bobc_v3 *)bobc_alloc(ev->ctx, np * sizeof(bobc_v3));
            if (tmp) {
                for (int k = 0; k <= segs; ++k) {
                    double t = (double)k / (double)segs;
                    memcpy(tmp, cp, np * sizeof(bobc_v3));
                    for (uint32_t r = 1; r < np; ++r) {
                        for (uint32_t i = 0; i < np - r; ++i) {
                            tmp[i].x = tmp[i].x * (1.0 - t) + tmp[i + 1].x * t;
                            tmp[i].y = tmp[i].y * (1.0 - t) + tmp[i + 1].y * t;
                            tmp[i].z = tmp[i].z * (1.0 - t) + tmp[i + 1].z * t;
                        }
                    }
                    val_t pt; memset(&pt, 0, sizeof(pt)); pt.kind = VAL_LIST; pt.hash = 0x77EULL;
                    val_list_push(ev->ctx, &pt, val_num(tmp[0].x));
                    val_list_push(ev->ctx, &pt, val_num(tmp[0].y));
                    if (dim == 3) val_list_push(ev->ctx, &pt, val_num(tmp[0].z));
                    val_list_push(ev->ctx, &out, pt);
                }
                bobc_free(ev->ctx, tmp, np * sizeof(bobc_v3));
            }
        } else if (strcmp(name, "nurbs") == 0) {
            int deg = (int)val_as_num(arg_kw(&eff, "degree", NULL), 3.0);
            int segs = (int)val_as_num(arg_get(&eff, 1, "segs", "n"), 32.0);
            if (deg < 1) deg = 1;
            if ((uint32_t)deg >= np) deg = (int)np - 1;
            if (segs < 2) segs = 2;
            if (segs > 512) segs = 512;
            uint32_t nknots = np + (uint32_t)deg + 1u;
            double *knots = (double *)bobc_alloc(ev->ctx, nknots * sizeof(double));
            double *wts = (double *)bobc_alloc(ev->ctx, np * sizeof(double));
            double *N = (double *)bobc_alloc(ev->ctx, (size_t)(deg + 1) * sizeof(double));
            const val_t *wv = arg_kw(&eff, "weights", NULL);
            if (knots && wts && N) {
                for (uint32_t i = 0; i < np; ++i)
                    wts[i] = (wv && wv->kind == VAL_LIST && i < wv->u.list.count) ? val_as_num(&wv->u.list.items[i], 1.0) : 1.0;
                uint32_t internal = np - (uint32_t)deg;
                for (uint32_t i = 0; i < nknots; ++i) {
                    if (i <= (uint32_t)deg) knots[i] = 0.0;
                    else if (i >= np) knots[i] = 1.0;
                    else knots[i] = (double)(i - (uint32_t)deg) / (double)internal;
                }
                for (int k = 0; k <= segs; ++k) {
                    double u = (double)k / (double)segs;
                    if (u >= 1.0) u = 1.0 - 1e-12;
                    uint32_t span = (uint32_t)deg;
                    while (span + 1u < np && u >= knots[span + 1u]) span++;
                    for (int j = 0; j <= deg; ++j) N[j] = 0.0;
                    N[0] = 1.0;
                    for (int p = 1; p <= deg; ++p) {
                        double saved = 0.0;
                        for (int r = 0; r < p; ++r) {
                            double left = u - knots[span + 1u - (uint32_t)p + (uint32_t)r];
                            double right = knots[span + 1u + (uint32_t)r] - u;
                            double denom = left + right;
                            double temp = (denom > 1e-15) ? (N[r] / denom) : 0.0;
                            N[r] = saved + right * temp;
                            saved = left * temp;
                        }
                        N[p] = saved;
                    }
                    double sx = 0, sy = 0, sz = 0, sw = 0;
                    for (int r = 0; r <= deg; ++r) {
                        uint32_t idx = span - (uint32_t)deg + (uint32_t)r;
                        double w = N[r] * wts[idx];
                        sx += w * cp[idx].x; sy += w * cp[idx].y; sz += w * cp[idx].z; sw += w;
                    }
                    if (sw > 1e-15) { sx /= sw; sy /= sw; sz /= sw; }
                    val_t pt; memset(&pt, 0, sizeof(pt)); pt.kind = VAL_LIST; pt.hash = 0x77EULL;
                    val_list_push(ev->ctx, &pt, val_num(sx));
                    val_list_push(ev->ctx, &pt, val_num(sy));
                    if (dim == 3) val_list_push(ev->ctx, &pt, val_num(sz));
                    val_list_push(ev->ctx, &out, pt);
                }
            }
            if (knots) bobc_free(ev->ctx, knots, nknots * sizeof(double));
            if (wts) bobc_free(ev->ctx, wts, np * sizeof(double));
            if (N) bobc_free(ev->ctx, N, (size_t)(deg + 1) * sizeof(double));
        } else { /* resample(pts, n) */
            int target = (int)val_as_num(arg_get(&eff, 1, "n", NULL), (double)np);
            if (target < 2) target = 2;
            if (target > 1024) target = 1024;
            double *cum = (double *)bobc_alloc(ev->ctx, np * sizeof(double));
            if (cum) {
                cum[0] = 0.0;
                for (uint32_t i = 1; i < np; ++i) cum[i] = cum[i - 1] + v3_len(v3_sub(cp[i], cp[i - 1]));
                double total = cum[np - 1];
                for (int k = 0; k < target; ++k) {
                    double d = total * ((double)k / (double)(target - 1));
                    uint32_t seg = 0;
                    while (seg + 2u < np && cum[seg + 1u] < d) seg++;
                    double sl = cum[seg + 1u] - cum[seg];
                    double f = (sl > 1e-12) ? ((d - cum[seg]) / sl) : 0.0;
                    if (f < 0.0) f = 0.0;
                    if (f > 1.0) f = 1.0;
                    bobc_v3 p = v3_add(v3_mul(cp[seg], 1.0 - f), v3_mul(cp[seg + 1u], f));
                    val_t pt; memset(&pt, 0, sizeof(pt)); pt.kind = VAL_LIST; pt.hash = 0x77EULL;
                    val_list_push(ev->ctx, &pt, val_num(p.x));
                    val_list_push(ev->ctx, &pt, val_num(p.y));
                    if (dim == 3) val_list_push(ev->ctx, &pt, val_num(p.z));
                    val_list_push(ev->ctx, &out, pt);
                }
                bobc_free(ev->ctx, cum, np * sizeof(double));
            }
        }
        bobc_free(ev->ctx, cp, np * sizeof(bobc_v3));
        return out;
    }
    if (strcmp(name, "follow") == 0) {
        const val_t *wl = arg_get(&eff, 0, NULL, NULL);
        double s = val_as_num(arg_get(&eff, 1, NULL, NULL), 0.0);
        val_t res; memset(&res, 0, sizeof(res)); res.kind = VAL_LIST; res.hash = 0x77FULL;
        bobc_v3 pos = v3(0, 0, 0);
        double yaw_deg = 0.0, total = 0.0;
        if (wl && wl->kind == VAL_LIST && wl->u.list.count >= 2) {
            uint32_t np = wl->u.list.count;
            bobc_v3 *cp = (bobc_v3 *)bobc_calloc(ev->ctx, np, sizeof(bobc_v3));
            double *cum = (double *)bobc_calloc(ev->ctx, np, sizeof(double));
            if (cp && cum) {
                for (uint32_t i = 0; i < np; ++i) val_as_v3(&wl->u.list.items[i], &cp[i]);
                for (uint32_t i = 1; i < np; ++i) cum[i] = cum[i - 1] + v3_len(v3_sub(cp[i], cp[i - 1]));
                total = cum[np - 1];
                double d = (total > 1e-12) ? fmod(fmod(s, total) + total, total) : 0.0;
                uint32_t seg = 0;
                while (seg + 2u < np && cum[seg + 1u] < d) seg++;
                double sl = cum[seg + 1u] - cum[seg];
                double f = (sl > 1e-12) ? ((d - cum[seg]) / sl) : 0.0;
                pos = v3_add(v3_mul(cp[seg], 1.0 - f), v3_mul(cp[seg + 1u], f));
                bobc_v3 dir = v3_sub(cp[seg + 1u], cp[seg]);
                yaw_deg = atan2(dir.y, dir.x) * (180.0 / BOBC_PI);
            }
            if (cp) bobc_free(ev->ctx, cp, np * sizeof(bobc_v3));
            if (cum) bobc_free(ev->ctx, cum, np * sizeof(double));
        }
        val_t pt; memset(&pt, 0, sizeof(pt)); pt.kind = VAL_LIST; pt.hash = 0x77EULL;
        val_list_push(ev->ctx, &pt, val_num(pos.x));
        val_list_push(ev->ctx, &pt, val_num(pos.y));
        val_list_push(ev->ctx, &pt, val_num(pos.z));
        val_list_push(ev->ctx, &res, pt);
        val_list_push(ev->ctx, &res, val_num(yaw_deg));
        val_list_push(ev->ctx, &res, val_num(total));
        return res;
    }
    if (strcmp(name, "clips") == 0) {
        return val_none();
    }
    if (strcmp(name, "anim_track") == 0 || strcmp(name, "keyframe_track") == 0) {
        const val_t *tv = arg_get(&eff, 0, "target", "node");
        if (!tv || tv->kind != VAL_STR || !tv->u.str || !tv->u.str[0]) return val_none();
        const val_t *cv = arg_kw(&eff, "clip", "name");
        const char *clip = (cv && cv->kind == VAL_STR && cv->u.str && cv->u.str[0]) ? cv->u.str : "default";
        const val_t *absv = arg_kw(&eff, "abs", "absolute");
        bool relative = !(absv && val_truthy(absv));
        bobc_anim_interp_t interp = BOBC_ANIM_INTERP_LINEAR;
        const val_t *iv = arg_kw(&eff, "interp", "interpolation");
        if (iv && iv->kind == VAL_STR && iv->u.str) {
            if (strcmp(iv->u.str, "step") == 0 || strcmp(iv->u.str, "STEP") == 0) {
                interp = BOBC_ANIM_INTERP_STEP;
            } else if (strcmp(iv->u.str, "cubic") == 0 || strcmp(iv->u.str, "cubicspline") == 0 ||
                       strcmp(iv->u.str, "CUBICSPLINE") == 0 || strcmp(iv->u.str, "spline") == 0) {
                interp = BOBC_ANIM_INTERP_CUBICSPLINE;
            }
        }

        const val_t *ch_vals[3] = {
            arg_kw(&eff, "pos", "translation"),
            arg_kw(&eff, "rot", "rotation"),
            arg_kw(&eff, "scale", NULL)
        };
        const bobc_anim_path_t ch_paths[3] = {
            BOBC_ANIM_PATH_TRANSLATION, BOBC_ANIM_PATH_ROTATION, BOBC_ANIM_PATH_SCALE
        };
        for (int ch = 0; ch < 3; ++ch) {
            const val_t *lst = ch_vals[ch];
            if (!lst || lst->kind != VAL_LIST || lst->u.list.count < 2u) continue;
            uint32_t kc = (uint32_t)lst->u.list.count;
            float *ts = (float *)bobc_alloc(ev->ctx, (size_t)kc * sizeof(float));
            double *vs = (double *)bobc_alloc(ev->ctx, (size_t)kc * 3u * sizeof(double));
            if (ts && vs) {
                uint32_t valid_n = 0u;
                for (uint32_t k = 0; k < kc; ++k) {
                    const val_t *item = &lst->u.list.items[k];
                    if (item->kind != VAL_LIST || item->u.list.count < 2u) continue;
                    double t_sec = val_as_num(&item->u.list.items[0], 0.0);
                    bobc_v3 vec = (ch == 2) ? v3(1.0, 1.0, 1.0) : v3(0.0, 0.0, 0.0);
                    if (item->u.list.count == 2u) {
                        if (!val_as_v3(&item->u.list.items[1], &vec)) {
                            double s = val_as_num(&item->u.list.items[1], (ch == 2) ? 1.0 : 0.0);
                            vec = v3(s, s, s);
                        }
                    } else if (item->u.list.count >= 4u) {
                        vec.x = val_as_num(&item->u.list.items[1], 0.0);
                        vec.y = val_as_num(&item->u.list.items[2], 0.0);
                        vec.z = val_as_num(&item->u.list.items[3], 0.0);
                    }
                    ts[valid_n] = (float)(t_sec < 0.0 ? 0.0 : t_sec);
                    vs[valid_n * 3u + 0u] = vec.x;
                    vs[valid_n * 3u + 1u] = vec.y;
                    vs[valid_n * 3u + 2u] = vec.z;
                    valid_n++;
                }
                if (valid_n >= 2u) {
                    bobc_scene_add_anim_track_ex(ev->scene, clip, tv->u.str, ch_paths[ch],
                                                 ts, vs, valid_n, 3u, relative, interp);
                }
            }
            if (ts) bobc_free(ev->ctx, ts, (size_t)kc * sizeof(float));
            if (vs) bobc_free(ev->ctx, vs, (size_t)kc * 3u * sizeof(double));
        }
        /* Optional glTF 2.0 morph target weights channel: weights=[(t0, w0_or_list), ...] */
        const val_t *wlst = arg_kw(&eff, "weights", "morph_weights");
        if (wlst && wlst->kind == VAL_LIST && wlst->u.list.count >= 2u) {
            uint32_t kc = (uint32_t)wlst->u.list.count;
            uint32_t stride = 1u;
            for (uint32_t k = 0; k < kc; ++k) {
                const val_t *item = &wlst->u.list.items[k];
                if (item->kind != VAL_LIST || item->u.list.count < 2u) continue;
                if (item->u.list.count == 2u && item->u.list.items[1].kind == VAL_LIST) {
                    uint32_t n = (uint32_t)item->u.list.items[1].u.list.count;
                    if (n > stride) stride = n;
                } else if (item->u.list.count > 2u) {
                    uint32_t n = (uint32_t)(item->u.list.count - 1u);
                    if (n > stride) stride = n;
                }
            }
            if (stride > BOBC_MAX_MORPH_TARGETS) stride = BOBC_MAX_MORPH_TARGETS;
            float *ts = (float *)bobc_alloc(ev->ctx, (size_t)kc * sizeof(float));
            double *vs = (double *)bobc_calloc(ev->ctx, (size_t)kc * (size_t)stride, sizeof(double));
            if (ts && vs) {
                uint32_t valid_n = 0u;
                for (uint32_t k = 0; k < kc; ++k) {
                    const val_t *item = &wlst->u.list.items[k];
                    if (item->kind != VAL_LIST || item->u.list.count < 2u) continue;
                    double t_sec = val_as_num(&item->u.list.items[0], 0.0);
                    ts[valid_n] = (float)(t_sec < 0.0 ? 0.0 : t_sec);
                    if (item->u.list.count == 2u && item->u.list.items[1].kind == VAL_LIST) {
                        const val_t *wl = &item->u.list.items[1];
                        for (uint32_t j = 0; j < stride && j < wl->u.list.count; ++j) {
                            vs[(size_t)valid_n * stride + j] = val_as_num(&wl->u.list.items[j], 0.0);
                        }
                    } else {
                        for (uint32_t j = 0; j < stride && (j + 1u) < item->u.list.count; ++j) {
                            vs[(size_t)valid_n * stride + j] = val_as_num(&item->u.list.items[j + 1u], 0.0);
                        }
                    }
                    valid_n++;
                }
                if (valid_n >= 2u) {
                    bobc_scene_add_anim_track_ex(ev->scene, clip, tv->u.str, BOBC_ANIM_PATH_WEIGHTS,
                                                 ts, vs, valid_n, stride, false, interp);
                }
            }
            if (ts) bobc_free(ev->ctx, ts, (size_t)kc * sizeof(float));
            if (vs) bobc_free(ev->ctx, vs, (size_t)kc * (size_t)stride * sizeof(double));
        }
        return val_none();
    }
    if (strcmp(name, "ground") == 0) {
        bobc_material_default(&ev->scene->ground_mat);
        const val_t *pv = arg_get(&eff, 0, "name", NULL);
        if (pv && pv->kind == VAL_STR) bobc_material_apply_preset(&ev->scene->ground_mat, pv->u.str);
        float col4[4];
        if (parse_color_val(arg_kw(&eff, "color", NULL), col4)) {
            for (int k = 0; k < 4; ++k) ev->scene->ground_mat.color[k] = col4[k];
        }
        if (parse_color_val(arg_kw(&eff, "color2", NULL), col4)) {
            for (int k = 0; k < 4; ++k) ev->scene->ground_mat.color2[k] = col4[k];
        }
        const val_t *kv;
        if ((kv = arg_kw(&eff, "roughness", NULL))) ev->scene->ground_mat.roughness = (float)val_as_num(kv, 0.5);
        if ((kv = arg_kw(&eff, "metallic", NULL)))  ev->scene->ground_mat.metallic  = (float)val_as_num(kv, 0.0);
        if ((kv = arg_kw(&eff, "scale", NULL)))     ev->scene->ground_mat.scale     = (float)val_as_num(kv, 1.0);
        if ((kv = arg_kw(&eff, "shader", NULL)) && kv->kind == VAL_STR) {
            if (strcmp(kv->u.str, "checker") == 0) ev->scene->ground_mat.shader = BOBC_SHADER_CHECKER;
            else if (strcmp(kv->u.str, "noise") == 0) ev->scene->ground_mat.shader = BOBC_SHADER_NOISE;
            else if (strcmp(kv->u.str, "marble") == 0) ev->scene->ground_mat.shader = BOBC_SHADER_MARBLE;
            else if (strcmp(kv->u.str, "wood") == 0) ev->scene->ground_mat.shader = BOBC_SHADER_WOOD;
        }
        ev->scene->ground_mat.is_set = true;
        ev->scene->has_ground_mat = true;
        return val_none();
    }
    if (strcmp(name, "ease") == 0) {
        double x = val_as_num(arg_get(&eff, 0, NULL, NULL), 0.0);
        const val_t *mv = arg_get(&eff, 1, NULL, NULL);
        return val_num(bobc_anim_ease(x, (mv && mv->kind == VAL_STR) ? mv->u.str : "smooth"));
    }
    if (strcmp(name, "lerp") == 0) {
        const val_t *a = arg_get(&eff, 0, NULL, NULL);
        const val_t *b = arg_get(&eff, 1, NULL, NULL);
        double x = val_as_num(arg_get(&eff, 2, NULL, NULL), 0.0);
        if (a && b && a->kind == VAL_LIST && b->kind == VAL_LIST && a->u.list.count == b->u.list.count) {
            val_t lst; memset(&lst, 0, sizeof(lst)); lst.kind = VAL_LIST; lst.hash = 0x779ULL;
            for (uint32_t i = 0; i < a->u.list.count; ++i) {
                double va = val_as_num(&a->u.list.items[i], 0.0);
                double vb = val_as_num(&b->u.list.items[i], 0.0);
                val_list_push(ev->ctx, &lst, val_num(va + (vb - va) * x));
            }
            return lst;
        }
        double va = val_as_num(a, 0.0), vb = val_as_num(b, 0.0);
        return val_num(va + (vb - va) * x);
    }
    if (strcmp(name, "keys") == 0) {
        double t = val_as_num(arg_get(&eff, 0, NULL, NULL), 0.0);
        const val_t *kl = arg_get(&eff, 1, NULL, NULL);
        const val_t *ev_ease = arg_kw(&eff, "ease", NULL);
        const char *def_ease = (ev_ease && ev_ease->kind == VAL_STR) ? ev_ease->u.str : "smooth";
        if (!kl || kl->kind != VAL_LIST || kl->u.list.count == 0) return val_num(0.0);
        uint32_t nk = kl->u.list.count;
        for (uint32_t i = 0; i < nk; ++i) {
            if (kl->u.list.items[i].kind != VAL_LIST || kl->u.list.items[i].u.list.count < 2) {
                eval_fail(ev, BOBC_ERR_EVAL, line, col, "keys() requires a list of [t, value] keyframes", "example: keys(t, [(0, 0), (1, 10)])");
                return val_none();
            }
        }
        if (nk == 1) return val_clone(ev->ctx, &kl->u.list.items[0].u.list.items[1]);
        double t_first = val_as_num(&kl->u.list.items[0].u.list.items[0], 0.0);
        double t_last  = val_as_num(&kl->u.list.items[nk - 1].u.list.items[0], 1.0);
        if (t <= t_first) return val_clone(ev->ctx, &kl->u.list.items[0].u.list.items[1]);
        if (t >= t_last)  return val_clone(ev->ctx, &kl->u.list.items[nk - 1].u.list.items[1]);
        for (uint32_t i = 0; i + 1 < nk; ++i) {
            double t0 = val_as_num(&kl->u.list.items[i].u.list.items[0], 0.0);
            double t1 = val_as_num(&kl->u.list.items[i + 1].u.list.items[0], 1.0);
            if (t >= t0 && t <= t1) {
                double u = (t1 > t0) ? ((t - t0) / (t1 - t0)) : 0.0;
                const char *emode = def_ease;
                if (kl->u.list.items[i + 1].u.list.count >= 3 && kl->u.list.items[i + 1].u.list.items[2].kind == VAL_STR) {
                    emode = kl->u.list.items[i + 1].u.list.items[2].u.str;
                }
                double f = bobc_anim_ease(u, emode);
                const val_t *v0 = &kl->u.list.items[i].u.list.items[1];
                const val_t *v1 = &kl->u.list.items[i + 1].u.list.items[1];
                if (v0->kind == VAL_LIST && v1->kind == VAL_LIST && v0->u.list.count == v1->u.list.count) {
                    val_t lst; memset(&lst, 0, sizeof(lst)); lst.kind = VAL_LIST; lst.hash = 0x77AULL;
                    for (uint32_t j = 0; j < v0->u.list.count; ++j) {
                        double a = val_as_num(&v0->u.list.items[j], 0.0);
                        double b = val_as_num(&v1->u.list.items[j], 0.0);
                        val_list_push(ev->ctx, &lst, val_num(a + (b - a) * f));
                    }
                    return lst;
                }
                double a = val_as_num(v0, 0.0), b = val_as_num(v1, 0.0);
                return val_num(a + (b - a) * f);
            }
        }
        return val_num(0.0);
    }

    /* ==================== UNITS / DEL / PRINT / QUERIES ==================== */
    if (strcmp(name, "units") == 0 || strcmp(name, "unit") == 0) {
        const val_t *u = arg_get(&eff, 0, NULL, NULL);
        if (u && u->kind == VAL_STR && u->u.str) {
            if (strcmp(u->u.str, "mm") == 0) ev->scene->unit = BOBC_UNIT_MM;
            else if (strcmp(u->u.str, "cm") == 0) ev->scene->unit = BOBC_UNIT_CM;
            else if (strcmp(u->u.str, "um") == 0) ev->scene->unit = BOBC_UNIT_UM;
            else if (strcmp(u->u.str, "in") == 0) ev->scene->unit = BOBC_UNIT_IN;
            else if (strcmp(u->u.str, "ft") == 0) ev->scene->unit = BOBC_UNIT_FT;
            else ev->scene->unit = BOBC_UNIT_M;
        }
        return val_none();
    }
    if (strcmp(name, "del") == 0 || strcmp(name, "remove") == 0) {
        const val_t *n = arg_get(&eff, 0, NULL, NULL);
        if (n && n->kind == VAL_STR && n->u.str) {
            for (uint32_t i = 0; i < ev->var_count; ++i) {
                if (strcmp(ev->vars[i].name, n->u.str) == 0) {
                    ev->vars[i].is_part = false;
                }
            }
            bobc_scene_del_part(ev->scene, n->u.str);
        }
        return val_none();
    }
    if (strcmp(name, "print") == 0) {
        char buf[256] = {0};
        for (uint32_t i = 0; i < eff.npos; ++i) {
            char tmp[64];
            if (eff.pos[i].kind == VAL_NUM) snprintf(tmp, sizeof(tmp), "%.6g", eff.pos[i].u.num);
            else if (eff.pos[i].kind == VAL_STR) snprintf(tmp, sizeof(tmp), "%s", eff.pos[i].u.str);
            else if (eff.pos[i].kind == VAL_BOOL) snprintf(tmp, sizeof(tmp), "%s", eff.pos[i].u.bval ? "true" : "false");
            else snprintf(tmp, sizeof(tmp), "<obj>");
            if (i > 0 && strlen(buf) + 2 < sizeof(buf)) strcat(buf, " ");
            if (strlen(buf) + strlen(tmp) + 1 < sizeof(buf)) strcat(buf, tmp);
        }
        bobc_scene_add_log(ev->scene, buf);
        return val_none();
    }
    if (strcmp(name, "volume") == 0) {
        const val_t *m = arg_get(&eff, 0, NULL, NULL);
        return val_num((m && m->kind == VAL_MESH && m->u.mesh) ? fabs(bobc_query_volume(m->u.mesh)) : 0.0);
    }
    if (strcmp(name, "size_x") == 0 || strcmp(name, "size_y") == 0 || strcmp(name, "size_z") == 0) {
        const val_t *m = arg_get(&eff, 0, NULL, NULL);
        if (m && m->kind == VAL_MESH && m->u.mesh) {
            bobc_mesh_update_bbox(m->u.mesh);
            int ax = (name[5] == 'x') ? 0 : (name[5] == 'y' ? 1 : 2);
            return val_num(m->u.mesh->bbox_max[ax] - m->u.mesh->bbox_min[ax]);
        }
        return val_num(0.0);
    }
    if (strcmp(name, "bbox") == 0) {
        const val_t *m = arg_get(&eff, 0, NULL, NULL);
        val_t lst; memset(&lst, 0, sizeof(lst)); lst.kind = VAL_LIST; lst.hash = 0x801ULL;
        if (m && m->kind == VAL_MESH && m->u.mesh) {
            bobc_mesh_update_bbox(m->u.mesh);
            for (int k = 0; k < 3; ++k) val_list_push(ev->ctx, &lst, val_num(m->u.mesh->bbox_min[k]));
            for (int k = 0; k < 3; ++k) val_list_push(ev->ctx, &lst, val_num(m->u.mesh->bbox_max[k]));
        }
        return lst;
    }
    if (strcmp(name, "clearance") == 0) {
        const val_t *a = arg_get(&eff, 0, NULL, NULL);
        const val_t *b = arg_get(&eff, 1, NULL, NULL);
        double d = (a && b && a->kind == VAL_MESH && b->kind == VAL_MESH) ? bobc_query_clearance(a->u.mesh, b->u.mesh) : 0.0;
        char logbuf[96];
        snprintf(logbuf, sizeof(logbuf), "clearance=%.6f", d);
        bobc_scene_add_log(ev->scene, logbuf);
        return val_num(d);
    }
    if (strcmp(name, "swing_clear") == 0) {
        const val_t *a = arg_get(&eff, 0, NULL, NULL);
        const val_t *b = arg_get(&eff, 1, NULL, NULL);
        if (!a || !b || a->kind != VAL_MESH || b->kind != VAL_MESH || !a->u.mesh || !b->u.mesh) return val_num(0.0);
        bobc_v3 orig = v3(0, 0, 0);
        val_as_v3(arg_kw(&eff, "origin", NULL), &orig);
        int ax = parse_axis_val(arg_kw(&eff, "axis", NULL), 2);
        double deg = val_as_num(arg_kw(&eff, "deg", "angle"), 90.0);
        int steps = (int)val_as_num(arg_kw(&eff, "steps", NULL), 24.0);
        if (steps < 1) steps = 1;
        if (steps > 128) steps = 128;
        double min_gap = 1e30;
        for (int s = 0; s <= steps; ++s) {
            double ang = deg * ((double)s / (double)steps);
            double rx = (ax == 0) ? ang : 0.0;
            double ry = (ax == 1) ? ang : 0.0;
            double rz = (ax == 2) ? ang : 0.0;
            bobc_mesh_t *rotm = bobc_op_rot(ev->ctx, a->u.mesh, rx, ry, rz, orig);
            if (!rotm) { min_gap = 0.0; break; }
            double d = bobc_query_clearance(rotm, b->u.mesh);
            bobc_mesh_release(rotm);
            if (d <= 0.0) { min_gap = 0.0; break; }
            if (d < min_gap) min_gap = d;
        }
        if (min_gap > 1e29) min_gap = 0.0;
        return val_num(min_gap);
    }
    if (strcmp(name, "slide_clear") == 0) {
        const val_t *a = arg_get(&eff, 0, NULL, NULL);
        const val_t *b = arg_get(&eff, 1, NULL, NULL);
        if (!a || !b || a->kind != VAL_MESH || b->kind != VAL_MESH || !a->u.mesh || !b->u.mesh) return val_num(0.0);
        bobc_v3 dir = v3(1, 0, 0);
        const val_t *dv = arg_kw(&eff, "dir", NULL);
        if (dv) {
            if (dv->kind == VAL_STR && dv->u.str) {
                if (strcmp(dv->u.str, "-x") == 0) dir = v3(-1, 0, 0);
                else if (strcmp(dv->u.str, "y") == 0) dir = v3(0, 1, 0);
                else if (strcmp(dv->u.str, "-y") == 0) dir = v3(0, -1, 0);
                else if (strcmp(dv->u.str, "z") == 0) dir = v3(0, 0, 1);
                else if (strcmp(dv->u.str, "-z") == 0) dir = v3(0, 0, -1);
                else dir = v3(1, 0, 0);
            } else if (val_as_v3(dv, &dir)) {
                double dl = v3_len(dir);
                if (dl > 1e-12) dir = v3_mul(dir, 1.0 / dl);
            }
        }
        double dist = val_as_num(arg_kw(&eff, "dist", NULL), 1.0);
        int steps = (int)val_as_num(arg_kw(&eff, "steps", NULL), 16.0);
        if (steps < 1) steps = 1;
        if (steps > 128) steps = 128;
        double min_gap = 1e30;
        for (int s = 0; s <= steps; ++s) {
            double f = dist * ((double)s / (double)steps);
            bobc_mesh_t *mv = bobc_op_move(ev->ctx, a->u.mesh, dir.x * f, dir.y * f, dir.z * f);
            if (!mv) { min_gap = 0.0; break; }
            double d = bobc_query_clearance(mv, b->u.mesh);
            bobc_mesh_release(mv);
            if (d <= 0.0) { min_gap = 0.0; break; }
            if (d < min_gap) min_gap = d;
        }
        if (min_gap > 1e29) min_gap = 0.0;
        return val_num(min_gap);
    }
    if (strcmp(name, "scatter") == 0) {
        const val_t *mv = arg_get(&eff, 0, NULL, NULL);
        int count = (int)val_as_num(arg_get(&eff, 1, "count", "n"), 16.0);
        uint32_t seed = (uint32_t)(int64_t)val_as_num(arg_get(&eff, 2, "seed", NULL), 0.0);
        const val_t *fv = arg_kw(&eff, "faces", NULL);
        const char *faces_sel = (fv && fv->kind == VAL_STR) ? fv->u.str : "all";
        val_t out; memset(&out, 0, sizeof(out)); out.kind = VAL_LIST; out.hash = 0x780ULL;
        if (!mv || mv->kind != VAL_MESH || !mv->u.mesh || mv->u.mesh->tri_count == 0 || count <= 0) return out;
        if (count > 2048) count = 2048;
        const bobc_mesh_t *m = mv->u.mesh;
        double *cdf = (double *)bobc_alloc(ev->ctx, m->tri_count * sizeof(double));
        if (!cdf) return out;
        double tot = 0.0;
        for (uint32_t t = 0; t < m->tri_count; ++t) {
            bobc_v3 a = v3(m->vx[m->i0[t]], m->vy[m->i0[t]], m->vz[m->i0[t]]);
            bobc_v3 b = v3(m->vx[m->i1[t]], m->vy[m->i1[t]], m->vz[m->i1[t]]);
            bobc_v3 c = v3(m->vx[m->i2[t]], m->vy[m->i2[t]], m->vz[m->i2[t]]);
            bobc_v3 cr = v3_cross(v3_sub(b, a), v3_sub(c, a));
            double area = 0.5 * v3_len(cr);
            bool keep = true;
            if (area > 1e-15 && strcmp(faces_sel, "all") != 0) {
                bobc_v3 n = v3_mul(cr, 0.5 / area);
                if (strcmp(faces_sel, "top") == 0) keep = (n.z > 0.5);
                else if (strcmp(faces_sel, "bottom") == 0) keep = (n.z < -0.5);
                else if (strcmp(faces_sel, "sides") == 0) keep = (fabs(n.z) < 0.5);
            }
            if (keep) tot += area;
            cdf[t] = tot;
        }
        if (tot > 1e-15) {
            uint64_t rng = ((uint64_t)seed * 6364136223846793005ULL) ^ 0x9E3779B97F4A7C15ULL;
            for (int k = 0; k < count; ++k) {
                rng = rng * 6364136223846793005ULL + 1442695040888963407ULL;
                double r0 = (double)((rng >> 11) & 0x1FFFFFFFFFFFFFULL) / (double)(1ULL << 53);
                rng = rng * 6364136223846793005ULL + 1442695040888963407ULL;
                double r1 = (double)((rng >> 11) & 0x1FFFFFFFFFFFFFULL) / (double)(1ULL << 53);
                rng = rng * 6364136223846793005ULL + 1442695040888963407ULL;
                double r2 = (double)((rng >> 11) & 0x1FFFFFFFFFFFFFULL) / (double)(1ULL << 53);
                double target = r0 * tot;
                uint32_t lo = 0, hi = m->tri_count - 1u;
                while (lo < hi) {
                    uint32_t mid = lo + ((hi - lo) >> 1);
                    if (cdf[mid] < target) lo = mid + 1u; else hi = mid;
                }
                double sr1 = sqrt(r1);
                double u = 1.0 - sr1, v = sr1 * (1.0 - r2), w = sr1 * r2;
                uint32_t i0 = m->i0[lo], i1 = m->i1[lo], i2 = m->i2[lo];
                val_t pt; memset(&pt, 0, sizeof(pt)); pt.kind = VAL_LIST; pt.hash = 0x77EULL;
                val_list_push(ev->ctx, &pt, val_num(u*m->vx[i0] + v*m->vx[i1] + w*m->vx[i2]));
                val_list_push(ev->ctx, &pt, val_num(u*m->vy[i0] + v*m->vy[i1] + w*m->vy[i2]));
                val_list_push(ev->ctx, &pt, val_num(u*m->vz[i0] + v*m->vz[i1] + w*m->vz[i2]));
                val_list_push(ev->ctx, &out, pt);
            }
        }
        bobc_free(ev->ctx, cdf, m->tri_count * sizeof(double));
        return out;
    }
    if (strcmp(name, "ellipsoid") == 0) {
        double rx = val_as_num(arg_get(&eff, 0, "rx", NULL), 0.5);
        double ry = val_as_num(arg_get(&eff, 1, "ry", NULL), rx);
        double rz = val_as_num(arg_get(&eff, 2, "rz", NULL), ry);
        int segs = (int)val_as_num(arg_kw(&eff, "segs", "segments"), 32.0);
        int rings = (int)val_as_num(arg_kw(&eff, "rings", NULL), 16.0);
        return apply_placement(ev, bobc_prim_ellipsoid(ev->ctx, rx, ry, rz, segs, rings), &eff);
    }
    if (strcmp(name, "capsule") == 0) {
        double r = val_as_num(arg_get(&eff, 0, "r", "radius"), 0.25);
        double h = val_as_num(arg_get(&eff, 1, "h", "height"), 1.0);
        int segs = (int)val_as_num(arg_kw(&eff, "segs", "segments"), 32.0);
        int rings = (int)val_as_num(arg_kw(&eff, "rings", NULL), 12.0);
        return apply_placement(ev, bobc_prim_capsule(ev->ctx, r, h, segs, rings), &eff);
    }
    if (strcmp(name, "hull") == 0) {
        uint32_t cap = 64, cnt = 0;
        bobc_v3 *pts = (bobc_v3 *)bobc_alloc(ev->ctx, cap * sizeof(bobc_v3));
        if (!pts) { eval_fail(ev, BOBC_ERR_OOM, line, col, "out of memory in hull()", NULL); return val_none(); }
        for (uint32_t ai = 0; ai < eff.npos; ++ai) {
            const val_t *v = &eff.pos[ai];
            if (v->kind == VAL_MESH && v->u.mesh) {
                const bobc_mesh_t *m = v->u.mesh;
                if (cnt + m->vert_count > cap) {
                    uint32_t nc = cap; while (nc < cnt + m->vert_count) nc *= 2u;
                    bobc_v3 *np = (bobc_v3 *)bobc_realloc(ev->ctx, pts, cap * sizeof(bobc_v3), nc * sizeof(bobc_v3));
                    if (!np) { bobc_free(ev->ctx, pts, cap * sizeof(bobc_v3)); return val_none(); }
                    pts = np; cap = nc;
                }
                for (uint32_t i = 0; i < m->vert_count; ++i) pts[cnt++] = v3(m->vx[i], m->vy[i], m->vz[i]);
            } else if (v->kind == VAL_LIST) {
                for (uint32_t j = 0; j < v->u.list.count; ++j) {
                    const val_t *it = &v->u.list.items[j];
                    if (it->kind == VAL_MESH && it->u.mesh) {
                        const bobc_mesh_t *m = it->u.mesh;
                        if (cnt + m->vert_count > cap) {
                            uint32_t nc = cap; while (nc < cnt + m->vert_count) nc *= 2u;
                            bobc_v3 *np = (bobc_v3 *)bobc_realloc(ev->ctx, pts, cap * sizeof(bobc_v3), nc * sizeof(bobc_v3));
                            if (!np) { bobc_free(ev->ctx, pts, cap * sizeof(bobc_v3)); return val_none(); }
                            pts = np; cap = nc;
                        }
                        for (uint32_t i = 0; i < m->vert_count; ++i) pts[cnt++] = v3(m->vx[i], m->vy[i], m->vz[i]);
                    } else {
                        bobc_v3 p;
                        if (val_as_v3(it, &p)) {
                            if (cnt == cap) {
                                uint32_t nc = cap * 2u;
                                bobc_v3 *np = (bobc_v3 *)bobc_realloc(ev->ctx, pts, cap * sizeof(bobc_v3), nc * sizeof(bobc_v3));
                                if (!np) { bobc_free(ev->ctx, pts, cap * sizeof(bobc_v3)); return val_none(); }
                                pts = np; cap = nc;
                            }
                            pts[cnt++] = p;
                        }
                    }
                }
            }
        }
        bobc_mesh_t *hm = bobc_prim_convex_hull(ev->ctx, pts, cnt);
        bobc_free(ev->ctx, pts, cap * sizeof(bobc_v3));
        return apply_placement(ev, hm, &eff);
    }
    if (strcmp(name, "section") == 0 || strcmp(name, "section_area") == 0 || strcmp(name, "section_loops") == 0) {
        const val_t *m = arg_get(&eff, 0, NULL, NULL);
        double z = val_as_num(arg_get(&eff, 1, "z", NULL), 0.0);
        uint32_t loops = 0; double area = 0.0, perim = 0.0;
        if (m && m->kind == VAL_MESH && m->u.mesh) bobc_query_section(m->u.mesh, z, &loops, &area, &perim);
        if (strcmp(name, "section_area") == 0) return val_num(area);
        if (strcmp(name, "section_loops") == 0) return val_num((double)loops);
        char logbuf[128];
        snprintf(logbuf, sizeof(logbuf), "section(z=%.4g): loops=%u area=%.6f perim=%.6f", z, loops, area, perim);
        bobc_scene_add_log(ev->scene, logbuf);
        return val_num(area);
    }
    if (strcmp(name, "grounded") == 0) {
        const val_t *m = arg_get(&eff, 0, NULL, NULL);
        double z = val_as_num(arg_get(&eff, 1, "z", NULL), 0.0);
        if (m && m->kind == VAL_MESH && m->u.mesh) {
            bobc_mesh_update_bbox(m->u.mesh);
            return val_bool(fabs(m->u.mesh->bbox_min[2] - z) < 1e-3);
        }
        return val_bool(false);
    }
    if (strcmp(name, "connected") == 0) {
        const val_t *m = arg_get(&eff, 0, NULL, NULL);
        if (m && m->kind == VAL_MESH && m->u.mesh) {
            bobc_part_report_t rep;
            bobc_kernel_compute_invariants(ev->ctx, m->u.mesh, "part", &rep);
            return val_bool(rep.components == 1);
        }
        return val_bool(false);
    }
    if (strcmp(name, "features") == 0 || strcmp(name, "facts") == 0) {
        const val_t *m = arg_get(&eff, 0, NULL, NULL);
        if (m && m->kind == VAL_MESH && m->u.mesh) {
            bobc_part_report_t rep;
            bobc_kernel_compute_invariants(ev->ctx, m->u.mesh, "part", &rep);
            char logbuf[160];
            snprintf(logbuf, sizeof(logbuf), "features: planes=%u bores=%u wall~%.4f wt=%s",
                     rep.planar_faces, rep.bore_count, rep.min_wall_thickness, rep.watertight ? "ok" : "NO");
            bobc_scene_add_log(ev->scene, logbuf);
        }
        return val_none();
    }

    /* ==================== SCENE / CAMERA / LIGHT / RENDER ==================== */
    if (strcmp(name, "camera") == 0 || strcmp(name, "add_camera") == 0) {
        bobc_v3 eye, look;
        if (val_as_v3(arg_get(&eff, 0, "at", "eye"), &eye) && val_as_v3(arg_get(&eff, 1, "look", "target"), &look)) {
            bobc_camera_t cm;
            memset(&cm, 0, sizeof(cm));
            cm.eye[0] = eye.x; cm.eye[1] = eye.y; cm.eye[2] = eye.z;
            cm.look[0] = look.x; cm.look[1] = look.y; cm.look[2] = look.z;
            cm.up[0] = 0.0; cm.up[1] = 0.0; cm.up[2] = 1.0;
            cm.fov_deg = val_as_num(arg_get(&eff, 2, "fov", NULL), 40.0);
            cm.aperture = val_as_num(arg_kw(&eff, "aperture", NULL), 0.0);
            cm.focus_dist = val_as_num(arg_kw(&eff, "focus", NULL), 0.0);
            const val_t *ov = arg_kw(&eff, "ortho", NULL);
            cm.ortho = ov ? val_truthy(ov) : false;
            cm.valid = true;
            const val_t *nv = arg_kw(&eff, "name", "id");
            const val_t *av = arg_kw(&eff, "active", "primary");
            bool is_add_cam = (strcmp(name, "add_camera") == 0);
            if (nv && nv->kind == VAL_STR && nv->u.str && nv->u.str[0]) {
                bobc_scene_add_camera(ev->scene, nv->u.str, &cm);
                if (!ev->scene->camera.valid || (av && val_truthy(av))) {
                    ev->scene->camera = cm;
                }
            } else if (is_add_cam) {
                char cname[48];
                snprintf(cname, sizeof(cname), "camera_%u", ev->scene->extra_camera_count + 1u);
                bobc_scene_add_camera(ev->scene, cname, &cm);
                if (!ev->scene->camera.valid || (av && val_truthy(av))) {
                    ev->scene->camera = cm;
                }
            } else {
                ev->scene->camera = cm;
            }
        }
        return val_none();
    }
    if (strcmp(name, "quantize") == 0) {
        const val_t *qv = arg_get(&eff, 0, "enable", "enabled");
        if (ev->scene) ev->scene->quantize_glb = qv ? val_truthy(qv) : true;
        return val_none();
    }
    if (strcmp(name, "meta") == 0) {
        if (ev->scene) {
            const val_t *tv = arg_get(&eff, 0, "title", NULL);
            const val_t *cv = arg_kw(&eff, "creator", "author");
            const val_t *cr = arg_kw(&eff, "copyright", "rights");
            const val_t *dv = arg_kw(&eff, "description", "desc");
            const val_t *lv = arg_kw(&eff, "license", NULL);
            if (tv && tv->kind == VAL_STR) snprintf(ev->scene->meta.title, sizeof(ev->scene->meta.title), "%s", tv->u.str);
            if (cv && cv->kind == VAL_STR) snprintf(ev->scene->meta.creator, sizeof(ev->scene->meta.creator), "%s", cv->u.str);
            if (cr && cr->kind == VAL_STR) snprintf(ev->scene->meta.copyright, sizeof(ev->scene->meta.copyright), "%s", cr->u.str);
            if (dv && dv->kind == VAL_STR) snprintf(ev->scene->meta.description, sizeof(ev->scene->meta.description), "%s", dv->u.str);
            if (lv && lv->kind == VAL_STR) snprintf(ev->scene->meta.license, sizeof(ev->scene->meta.license), "%s", lv->u.str);
            ev->scene->has_meta = true;
        }
        return val_none();
    }
    if (strcmp(name, "light") == 0 || strcmp(name, "lamp") == 0 || strcmp(name, "sun") == 0) {
        bobc_light_t lt;
        memset(&lt, 0, sizeof(lt));
        lt.color[0] = lt.color[1] = lt.color[2] = 1.0f;
        lt.power = val_as_num(arg_kw(&eff, "power", "strength"), 400.0);
        lt.size_w = lt.size_h = val_as_num(arg_kw(&eff, "size", NULL), 1.0);
        lt.angle_deg = val_as_num(arg_kw(&eff, "angle", NULL), 45.0);
        if (strcmp(name, "sun") == 0) {
            lt.kind = BOBC_LIGHT_SUN;
            bobc_v3 d = v3(0.4, -0.5, 0.8);
            val_as_v3(arg_get(&eff, 0, "dir", NULL), &d);
            lt.dir[0] = d.x; lt.dir[1] = d.y; lt.dir[2] = d.z;
        } else {
            const val_t *kv = arg_get(&eff, 0, "kind", NULL);
            if (kv && kv->kind == VAL_STR) {
                if (strcmp(kv->u.str, "point") == 0) lt.kind = BOBC_LIGHT_POINT;
                else if (strcmp(kv->u.str, "spot") == 0) lt.kind = BOBC_LIGHT_SPOT;
                else if (strcmp(kv->u.str, "sun") == 0) lt.kind = BOBC_LIGHT_SUN;
                else lt.kind = BOBC_LIGHT_AREA;
            }
            bobc_v3 p = v3(-3, -4, 5), lk = v3(0, 0, 0);
            val_as_v3(arg_kw(&eff, "at", NULL), &p);
            lt.at[0] = p.x; lt.at[1] = p.y; lt.at[2] = p.z;
            if (val_as_v3(arg_kw(&eff, "look", NULL), &lk)) {
                lt.look[0] = lk.x; lt.look[1] = lk.y; lt.look[2] = lk.z;
                lt.has_look = true;
            }
            bobc_v3 dr;
            if (val_as_v3(arg_kw(&eff, "dir", NULL), &dr)) {
                lt.dir[0] = dr.x; lt.dir[1] = dr.y; lt.dir[2] = dr.z;
            }
        }
        float col4[4];
        if (parse_color_val(arg_kw(&eff, "color", NULL), col4)) {
            lt.color[0] = col4[0]; lt.color[1] = col4[1]; lt.color[2] = col4[2];
        }
        if (ev->scene->light_count == ev->scene->light_cap) {
            size_t nc = ev->scene->light_cap ? ev->scene->light_cap * 2u : 8u;
            bobc_light_t *nl = (bobc_light_t *)bobc_realloc(ev->ctx, ev->scene->lights, ev->scene->light_cap * sizeof(bobc_light_t), nc * sizeof(bobc_light_t));
            if (!nl) { eval_fail(ev, BOBC_ERR_OOM, line, col, "out of memory allocating light", NULL); return val_none(); }
            ev->scene->lights = nl;
            ev->scene->light_cap = nc;
        }
        ev->scene->lights[ev->scene->light_count++] = lt;
        return val_none();
    }
    if (strcmp(name, "world") == 0 || strcmp(name, "sky") == 0) {
        ev->scene->world.has_custom = true;
        float col4[4];
        if (parse_color_val(arg_kw(&eff, "top", "color"), col4)) { for (int k=0;k<3;++k) ev->scene->world.top[k]=col4[k]; }
        if (parse_color_val(arg_kw(&eff, "horizon", NULL), col4)) { for (int k=0;k<3;++k) ev->scene->world.horizon[k]=col4[k]; }
        if (parse_color_val(arg_kw(&eff, "bottom", NULL), col4)) { for (int k=0;k<3;++k) ev->scene->world.bottom[k]=col4[k]; }
        bobc_v3 sd;
        if (val_as_v3(arg_kw(&eff, "sun", NULL), &sd)) {
            ev->scene->world.sun_dir[0]=(float)sd.x; ev->scene->world.sun_dir[1]=(float)sd.y; ev->scene->world.sun_dir[2]=(float)sd.z;
            ev->scene->world.has_sun = true;
        }
        const val_t *fv = arg_kw(&eff, "fog", NULL);
        if (fv) ev->scene->world.fog_density = (float)val_as_num(fv, 0.0);
        const val_t *pv = arg_kw(&eff, "physical", NULL);
        if (pv) ev->scene->world.physical_haze = (float)val_as_num(pv, 2.0);
        const val_t *sv = arg_kw(&eff, "studio", "softbox");
        if (sv) ev->scene->world.studio_softbox = val_truthy(sv);
        return val_none();
    }
    if (strcmp(name, "fog") == 0) {
        ev->scene->world.fog_density = (float)val_as_num(arg_get(&eff, 0, "density", NULL), 0.02);
        ev->scene->world.fog_height = (float)val_as_num(arg_kw(&eff, "height", NULL), 20.0);
        return val_none();
    }
    if (strcmp(name, "snow") == 0) { ev->scene->world.snow_amount = (float)val_as_num(arg_get(&eff, 0, "amount", NULL), 1.0); return val_none(); }
    if (strcmp(name, "rain") == 0) { ev->scene->world.rain_amount = (float)val_as_num(arg_get(&eff, 0, "amount", NULL), 1.0); return val_none(); }
    if (strcmp(name, "wind") == 0) {
        bobc_v3 w = v3(2, 0, 0);
        val_as_v3(arg_get(&eff, 0, NULL, NULL), &w);
        ev->scene->world.wind[0]=(float)w.x; ev->scene->world.wind[1]=(float)w.y; ev->scene->world.wind[2]=(float)w.z;
        return val_none();
    }
    if (strcmp(name, "render") == 0 || strcmp(name, "photo") == 0 || strcmp(name, "settings") == 0) {
        if (!ev->scene->has_render_cfg) {
            ev->scene->render_cfg = bobc_render_opts_default();
            ev->scene->has_render_cfg = true;
        }
        if (strcmp(name, "photo") == 0) {
            ev->scene->world.photo_mode = true;
            ev->scene->render_cfg.spp = 64u;
            ev->scene->render_cfg.mode = BOBC_RENDER_PATHTRACE;
        }
        const val_t *sz = arg_kw(&eff, "size", NULL);
        if (sz && sz->kind == VAL_LIST && sz->u.list.count >= 2) {
            ev->scene->render_cfg.width = (uint32_t)val_as_num(&sz->u.list.items[0], 640);
            ev->scene->render_cfg.height = (uint32_t)val_as_num(&sz->u.list.items[1], 360);
        }
        const val_t *spp = arg_kw(&eff, "spp", NULL);
        if (spp) ev->scene->render_cfg.spp = (uint32_t)val_as_num(spp, 32);
        const val_t *bnc = arg_kw(&eff, "bounces", NULL);
        if (bnc) ev->scene->render_cfg.max_bounces = (uint32_t)val_as_num(bnc, 6);
        const val_t *fst = arg_kw(&eff, "fast", NULL);
        if (fst) ev->scene->render_cfg.mode = val_truthy(fst) ? BOBC_RENDER_DRAFT : BOBC_RENDER_PATHTRACE;
        const val_t *gnd = arg_kw(&eff, "ground", NULL);
        if (gnd) ev->scene->render_cfg.ground = val_truthy(gnd);
        const val_t *tr = arg_kw(&eff, "transparent", NULL);
        if (tr) ev->scene->render_cfg.transparent = val_truthy(tr);
        const val_t *fr = arg_kw(&eff, "frames", NULL);
        if (fr) ev->scene->anim_frames = (uint32_t)val_as_num(fr, 1);
        const val_t *fps = arg_kw(&eff, "fps", NULL);
        if (fps) ev->scene->anim_fps = val_as_num(fps, 30.0);
        return val_none();
    }

    /* ==================== 2D SKETCHES ==================== */
    if (strcmp(name, "rect2d") == 0) {
        double w = val_as_num(arg_get(&eff, 0, "w", "width"), 1.0);
        double h = val_as_num(arg_get(&eff, 1, "h", "height"), w);
        double cx = 0, cy = 0;
        bobc_v2 at2; if (val_as_v2(arg_kw(&eff, "at", NULL), &at2)) { cx = at2.x; cy = at2.y; }
        double r = val_as_num(arg_kw(&eff, "r", "radius"), 0.0);
        int segs = (int)val_as_num(arg_kw(&eff, "segs", "segments"), 8.0);
        return val_sketch(bobc_sketch_rect(ev->ctx, w, h, cx, cy, r, segs));
    }
    if (strcmp(name, "circle2d") == 0) {
        double r = val_as_num(arg_get(&eff, 0, "r", "radius"), 1.0);
        double cx = 0, cy = 0;
        bobc_v2 at2; if (val_as_v2(arg_kw(&eff, "at", NULL), &at2)) { cx = at2.x; cy = at2.y; }
        int segs = (int)val_as_num(arg_kw(&eff, "segs", "segments"), 32.0);
        return val_sketch(bobc_sketch_circle(ev->ctx, r, cx, cy, segs));
    }
    if (strcmp(name, "ellipse2d") == 0) {
        double rx = val_as_num(arg_get(&eff, 0, "rx", NULL), 1.0);
        double ry = val_as_num(arg_get(&eff, 1, "ry", NULL), rx);
        double cx = 0, cy = 0;
        bobc_v2 at2; if (val_as_v2(arg_kw(&eff, "at", NULL), &at2)) { cx = at2.x; cy = at2.y; }
        int segs = (int)val_as_num(arg_kw(&eff, "segs", "segments"), 32.0);
        return val_sketch(bobc_sketch_ellipse(ev->ctx, rx, ry, cx, cy, segs));
    }
    if (strcmp(name, "slot2d") == 0) {
        double l = val_as_num(arg_get(&eff, 0, "length", NULL), 2.0);
        double w = val_as_num(arg_get(&eff, 1, "width", NULL), 0.5);
        double cx = 0, cy = 0;
        bobc_v2 at2; if (val_as_v2(arg_kw(&eff, "at", NULL), &at2)) { cx = at2.x; cy = at2.y; }
        int segs = (int)val_as_num(arg_kw(&eff, "segs", "segments"), 16.0);
        return val_sketch(bobc_sketch_slot(ev->ctx, l, w, cx, cy, segs));
    }
    if (strcmp(name, "regpoly2d") == 0) {
        int n = (int)val_as_num(arg_get(&eff, 0, "n", NULL), 6.0);
        double r = val_as_num(arg_get(&eff, 1, "r", "radius"), 1.0);
        double cx = 0, cy = 0;
        bobc_v2 at2; if (val_as_v2(arg_kw(&eff, "at", NULL), &at2)) { cx = at2.x; cy = at2.y; }
        double rot = val_as_num(arg_kw(&eff, "rot", NULL), 0.0);
        return val_sketch(bobc_sketch_regpoly(ev->ctx, n, r, cx, cy, rot));
    }
    if (strcmp(name, "fillet2d") == 0) {
        bobc_sketch2d_t *sk = val_to_sketch(ev->ctx, arg_get(&eff, 0, NULL, NULL));
        double r = val_as_num(arg_get(&eff, 1, "r", "radius"), 0.1);
        int segs = (int)val_as_num(arg_get(&eff, 2, "segs", "segments"), 6.0);
        bobc_sketch2d_t *res = bobc_sketch_fillet(sk, r, segs);
        bobc_sketch_free(sk);
        return val_sketch(res);
    }
    if (strcmp(name, "chamfer2d") == 0) {
        bobc_sketch2d_t *sk = val_to_sketch(ev->ctx, arg_get(&eff, 0, NULL, NULL));
        double d = val_as_num(arg_get(&eff, 1, "d", NULL), 0.1);
        bobc_sketch2d_t *res = bobc_sketch_chamfer(sk, d);
        bobc_sketch_free(sk);
        return val_sketch(res);
    }
    if (strcmp(name, "offset2d") == 0) {
        bobc_sketch2d_t *sk = val_to_sketch(ev->ctx, arg_get(&eff, 0, NULL, NULL));
        double d = val_as_num(arg_get(&eff, 1, "d", NULL), 0.1);
        bobc_sketch2d_t *res = bobc_sketch_offset(sk, d);
        bobc_sketch_free(sk);
        return val_sketch(res);
    }
    if (strcmp(name, "cut2d") == 0 || strcmp(name, "union2d") == 0 || strcmp(name, "intersect2d") == 0) {
        bobc_sketch2d_t *sa = val_to_sketch(ev->ctx, arg_get(&eff, 0, NULL, NULL));
        bobc_sketch2d_t *sb = val_to_sketch(ev->ctx, arg_get(&eff, 1, NULL, NULL));
        int op = (strcmp(name, "cut2d") == 0) ? 1 : (strcmp(name, "union2d") == 0 ? 0 : 2);
        bobc_sketch2d_t *res = bobc_sketch_bool(sa, sb, op);
        bobc_sketch_free(sa); bobc_sketch_free(sb);
        return val_sketch(res);
    }

    /* ==================== 3D PRIMITIVES (with pure-op cache!) ==================== */
    if (strcmp(name, "box") == 0 || strcmp(name, "cube") == 0) {
        double sx = val_as_num(arg_get(&eff, 0, "sx", "width"), 1.0);
        double sy = val_as_num(arg_get(&eff, 1, "sy", "depth"), sx);
        double sz = val_as_num(arg_get(&eff, 2, "sz", "height"), sy);
        bobc_mesh_t *m = bobc_prim_box(ev->ctx, sx, sy, sz);
        return apply_placement(ev, m, &eff);
    }
    if (strcmp(name, "cyl") == 0 || strcmp(name, "cylinder") == 0) {
        double r = val_as_num(arg_get(&eff, 0, "r", "radius"), 0.5);
        double h = val_as_num(arg_get(&eff, 1, "h", "height"), 1.0);
        int segs = (int)val_as_num(arg_kw(&eff, "segs", "segments"), 32.0);
        int axis = parse_axis_val(arg_kw(&eff, "axis", NULL), 2);
        bobc_mesh_t *m = bobc_prim_cyl(ev->ctx, r, h, segs, axis);
        return apply_placement(ev, m, &eff);
    }
    if (strcmp(name, "cone") == 0) {
        double r0 = val_as_num(arg_get(&eff, 0, "r0", "r1"), 0.5);
        double r1 = val_as_num(arg_get(&eff, 1, "r1", "r2"), 0.0);
        double h  = val_as_num(arg_get(&eff, 2, "h", "height"), 1.0);
        int segs = (int)val_as_num(arg_kw(&eff, "segs", "segments"), 32.0);
        int axis = parse_axis_val(arg_kw(&eff, "axis", NULL), 2);
        bobc_mesh_t *m = bobc_prim_cone(ev->ctx, r0, r1, h, segs, axis);
        return apply_placement(ev, m, &eff);
    }
    if (strcmp(name, "sphere") == 0 || strcmp(name, "uvsphere") == 0) {
        double r = val_as_num(arg_get(&eff, 0, "r", "radius"), 0.5);
        int segs = (int)val_as_num(arg_kw(&eff, "segs", "segments"), 32.0);
        int rings = (int)val_as_num(arg_kw(&eff, "rings", NULL), (double)(segs / 2));
        bobc_mesh_t *m = bobc_prim_sphere(ev->ctx, r, segs, rings);
        return apply_placement(ev, m, &eff);
    }
    if (strcmp(name, "icosphere") == 0) {
        double r = val_as_num(arg_get(&eff, 0, "r", "radius"), 0.5);
        int subdiv = (int)val_as_num(arg_get(&eff, 1, "subdiv", NULL), 1.0);
        bobc_mesh_t *m = bobc_prim_icosphere(ev->ctx, r, subdiv);
        return apply_placement(ev, m, &eff);
    }
    if (strcmp(name, "torus") == 0) {
        double R = val_as_num(arg_get(&eff, 0, "R", "major"), 1.0);
        double r = val_as_num(arg_get(&eff, 1, "r", "minor"), 0.25);
        int segs = (int)val_as_num(arg_kw(&eff, "segs", "segments"), 32.0);
        int rings = (int)val_as_num(arg_kw(&eff, "rings", NULL), (double)(segs / 2 > 12 ? segs / 2 : 12));
        bobc_mesh_t *m = bobc_prim_torus(ev->ctx, R, r, segs, rings);
        return apply_placement(ev, m, &eff);
    }
    if (strcmp(name, "pipe") == 0 || strcmp(name, "tube_cyl") == 0) {
        double ro = val_as_num(arg_get(&eff, 0, "ro", "r_out"), 0.5);
        double ri = val_as_num(arg_get(&eff, 1, "ri", "r_in"), 0.3);
        double h  = val_as_num(arg_get(&eff, 2, "h", "height"), 1.0);
        int segs = (int)val_as_num(arg_kw(&eff, "segs", "segments"), 32.0);
        int axis = parse_axis_val(arg_kw(&eff, "axis", NULL), 2);
        bobc_mesh_t *m = bobc_prim_pipe(ev->ctx, ro, ri, h, segs, axis);
        return apply_placement(ev, m, &eff);
    }
    if (strcmp(name, "polygon") == 0 || strcmp(name, "prism") == 0 || strcmp(name, "ngon") == 0) {
        const val_t *a0 = arg_get(&eff, 0, "pts", "points");
        if (a0 && (a0->kind == VAL_LIST || a0->kind == VAL_SKETCH)) {
            bobc_sketch2d_t *sk = val_to_sketch(ev->ctx, a0);
            if (!sk) return val_none();
            double h = val_as_num(arg_get(&eff, 1, "h", "height"), 1.0);
            double z0 = -0.5 * fabs(h), z1 = 0.5 * fabs(h);
            const val_t *d0v = arg_kw(&eff, "z0", "d0");
            const val_t *d1v = arg_kw(&eff, "z1", "d1");
            if (d0v || d1v) {
                z0 = d0v ? val_as_num(d0v, 0.0) : 0.0;
                z1 = d1v ? val_as_num(d1v, z0 + fabs(h)) : (z0 + fabs(h));
            }
            const val_t *holes = arg_kw(&eff, "holes", NULL);
            if (holes) {
                bobc_sketch2d_t *hsk = val_to_sketch(ev->ctx, holes);
                if (hsk) {
                    bobc_sketch2d_t *comb = bobc_sketch_bool(sk, hsk, 1);
                    bobc_sketch_free(sk); bobc_sketch_free(hsk); sk = comb;
                }
            }
            int pl = 0;
            const val_t *pv = arg_kw(&eff, "plane", NULL);
            if (pv && pv->kind == VAL_STR) {
                if (strcmp(pv->u.str, "xz") == 0) pl = 1;
                else if (strcmp(pv->u.str, "yz") == 0) pl = 2;
            }
            double twist = val_as_num(arg_kw(&eff, "twist", "twist_deg"), 0.0);
            double scale_top = val_as_num(arg_kw(&eff, "scale_top", "taper"), 1.0);
            int divs = (int)val_as_num(arg_kw(&eff, "divs", "slices"), 0.0);
            bobc_mesh_t *m = bobc_prim_extrude2d_ex(ev->ctx, sk, z0, z1, pl, twist, scale_top, divs);
            bobc_sketch_free(sk);
            return apply_placement(ev, m, &eff);
        }
        int n = (int)val_as_num(arg_get(&eff, 0, "n", "sides"), 6.0);
        double r = val_as_num(arg_get(&eff, 1, "r", "radius"), 0.5);
        double h = val_as_num(arg_get(&eff, 2, "h", "height"), 1.0);
        bobc_mesh_t *m = bobc_prim_cyl(ev->ctx, r, h, n, 2);
        return apply_placement(ev, m, &eff);
    }
    if (strcmp(name, "plane") == 0) {
        double sx = val_as_num(arg_get(&eff, 0, "sx", "width"), 1.0);
        double sy = val_as_num(arg_get(&eff, 1, "sy", "depth"), sx);
        double t = val_as_num(arg_get(&eff, 2, "t", "thickness"), 0.0);
        bobc_mesh_t *m = (t > 1e-6) ? bobc_prim_box(ev->ctx, sx, sy, t) : bobc_prim_plane(ev->ctx, sx, sy);
        return apply_placement(ev, m, &eff);
    }
    if (strcmp(name, "mesh") == 0) {
        const val_t *vv = arg_get(&eff, 0, "verts", "vertices");
        const val_t *fv = arg_get(&eff, 1, "faces", "tris");
        const val_t *uvv = arg_kw(&eff, "uvs", "uv");
        if (!vv || vv->kind != VAL_LIST || !fv || fv->kind != VAL_LIST || vv->u.list.count < 3) return val_none();
        uint32_t nv = vv->u.list.count;
        bobc_mesh_t *m = bobc_mesh_new(ev->ctx, nv, fv->u.list.count * 2u);
        if (!m) return val_none();
        for (uint32_t i = 0; i < nv; ++i) {
            bobc_v3 p = v3(0, 0, 0);
            val_as_v3(&vv->u.list.items[i], &p);
            bobc_mesh_add_vert(m, p.x, p.y, p.z);
        }
        if (uvv && uvv->kind == VAL_LIST && uvv->u.list.count >= nv) {
            m->uv_u = (float *)bobc_calloc(ev->ctx, nv, sizeof(float));
            m->uv_v = (float *)bobc_calloc(ev->ctx, nv, sizeof(float));
            if (m->uv_u && m->uv_v) {
                for (uint32_t i = 0; i < nv; ++i) {
                    bobc_v2 uv = { 0.0, 0.0 };
                    val_as_v2(&uvv->u.list.items[i], &uv);
                    m->uv_u[i] = (float)uv.x;
                    m->uv_v[i] = (float)uv.y;
                }
                m->has_uvs = true;
            }
        }
        for (uint32_t fi = 0; fi < fv->u.list.count; ++fi) {
            const val_t *poly = &fv->u.list.items[fi];
            if (poly->kind != VAL_LIST || poly->u.list.count < 3) continue;
            uint32_t i0 = (uint32_t)val_as_num(&poly->u.list.items[0], 0.0);
            for (uint32_t k = 1; k + 1 < poly->u.list.count; ++k) {
                uint32_t i1 = (uint32_t)val_as_num(&poly->u.list.items[k], 0.0);
                uint32_t i2 = (uint32_t)val_as_num(&poly->u.list.items[k + 1], 0.0);
                if (i0 < nv && i1 < nv && i2 < nv) bobc_mesh_add_tri(m, i0, i1, i2, 0u);
            }
        }
        bobc_mesh_update_bbox(m);
        return apply_placement(ev, m, &eff);
    }
    if (strcmp(name, "flip") == 0) {
        const val_t *mv = arg_get(&eff, 0, NULL, NULL);
        if (!mv || mv->kind != VAL_MESH || !mv->u.mesh) return val_none();
        bobc_mesh_t *c = bobc_mesh_clone(mv->u.mesh);
        if (c) bobc_mesh_flip_winding(c);
        return val_mesh(c);
    }
    if (strcmp(name, "drop") == 0) {
        bobc_drop_spec_t sp;
        memset(&sp, 0, sizeof(sp));
        sp.bounce = val_as_num(arg_kw(&eff, "bounce", "restitution"), 0.2);
        sp.friction = val_as_num(arg_kw(&eff, "friction", NULL), 0.5);
        sp.density = val_as_num(arg_kw(&eff, "density", NULL), 1000.0);
        sp.mass = val_as_num(arg_kw(&eff, "mass", NULL), 0.0);
        sp.gravity = val_as_num(arg_kw(&eff, "gravity", "g"), 9.81);
        const val_t *fl = arg_kw(&eff, "floor", NULL);
        if (fl) { sp.floor_z = val_as_num(fl, 0.0); sp.has_floor = true; }
        bobc_v3 spd = v3(0, 0, 0), spn = v3(0, 0, 0);
        if (val_as_v3(arg_kw(&eff, "speed", "vel"), &spd)) { sp.speed[0] = spd.x; sp.speed[1] = spd.y; sp.speed[2] = spd.z; }
        if (val_as_v3(arg_kw(&eff, "spin", "omega"), &spn)) { sp.spin[0] = spn.x; sp.spin[1] = spn.y; sp.spin[2] = spn.z; }

        const val_t *tgt = arg_get(&eff, 0, "parts", "part");
        if (!tgt) return val_none();
        if (tgt->kind == VAL_STR && tgt->u.str && tgt->u.str[0]) {
            snprintf(sp.target, sizeof(sp.target), "%s", tgt->u.str);
            bobc_scene_add_drop(ev->scene, &sp);
            return val_none();
        }
        if (tgt->kind == VAL_LIST) {
            for (uint32_t i = 0; i < tgt->u.list.count; ++i) {
                const val_t *it = &tgt->u.list.items[i];
                if (it->kind == VAL_STR && it->u.str && it->u.str[0]) {
                    snprintf(sp.target, sizeof(sp.target), "%s", it->u.str);
                    bobc_scene_add_drop(ev->scene, &sp);
                } else if (it->kind == VAL_MESH && it->u.mesh) {
                    bool bound = false;
                    for (uint32_t vi = ev->var_count; vi > 0 && !bound; --vi) {
                        const binding_t *vv = &ev->vars[vi - 1];
                        if (vv->val.kind == VAL_MESH && vv->val.u.mesh == it->u.mesh) {
                            snprintf(sp.target, sizeof(sp.target), "%s", vv->name);
                            bobc_scene_add_drop(ev->scene, &sp);
                            bound = true;
                        } else if (vv->val.kind == VAL_LIST && vv->is_part && !vv->consumed) {
                            uint32_t midx = 0;
                            for (uint32_t li = 0; li < vv->val.u.list.count; ++li) {
                                const val_t *lit = &vv->val.u.list.items[li];
                                if (lit->kind == VAL_MESH && lit->u.mesh) {
                                    if (lit->u.mesh == it->u.mesh) {
                                        snprintf(sp.target, sizeof(sp.target), "%s_%u", vv->name, midx);
                                        bobc_scene_add_drop(ev->scene, &sp);
                                        bound = true;
                                        break;
                                    }
                                    midx++;
                                }
                            }
                        }
                    }
                    if (!bound) {
                        char auto_name[64];
                        snprintf(auto_name, sizeof(auto_name), "drop_shard_%zu", ev->scene->part_count);
                        bobc_scene_set_part(ev->scene, auto_name, it->u.mesh, 0.0);
                        snprintf(sp.target, sizeof(sp.target), "%s", auto_name);
                        bobc_scene_add_drop(ev->scene, &sp);
                    }
                }
            }
            return val_none();
        }
        if (tgt->kind == VAL_MESH && tgt->u.mesh) {
            bool bound = false;
            for (uint32_t vi = ev->var_count; vi > 0; --vi) {
                if (ev->vars[vi - 1].val.kind == VAL_MESH && ev->vars[vi - 1].val.u.mesh == tgt->u.mesh) {
                    snprintf(sp.target, sizeof(sp.target), "%s", ev->vars[vi - 1].name);
                    bobc_scene_add_drop(ev->scene, &sp);
                    bound = true;
                    break;
                }
            }
            if (!bound) {
                ev->pending_drop = sp;
                ev->has_pending_drop = true;
            }
            return val_mesh(bobc_mesh_retain(tgt->u.mesh));
        }
        return val_none();
    }
    if (strcmp(name, "extrude2d") == 0) {
        bobc_sketch2d_t *sk = val_to_sketch(ev->ctx, arg_get(&eff, 0, NULL, NULL));
        if (!sk) return val_none();
        double z0 = 0.0, z1 = 1.0;
        if (eff.npos >= 3) {
            z0 = val_as_num(&eff.pos[1], 0.0);
            z1 = val_as_num(&eff.pos[2], 1.0);
        } else if (eff.npos == 2) {
            z0 = 0.0;
            z1 = val_as_num(&eff.pos[1], 1.0);
        }
        const val_t *d0v = arg_kw(&eff, "z0", "d0"); if (d0v) z0 = val_as_num(d0v, z0);
        const val_t *d1v = arg_kw(&eff, "z1", "d1"); if (d1v) z1 = val_as_num(d1v, z1);
        const val_t *hv = arg_kw(&eff, "h", "height"); if (hv) z1 = z0 + val_as_num(hv, 1.0);
        const val_t *holes = arg_kw(&eff, "holes", NULL);
        if (holes) {
            bobc_sketch2d_t *hsk = val_to_sketch(ev->ctx, holes);
            if (hsk) {
                bobc_sketch2d_t *comb = bobc_sketch_bool(sk, hsk, 1);
                bobc_sketch_free(sk); bobc_sketch_free(hsk); sk = comb;
            }
        }
        int pl = 0;
        const val_t *pv = arg_kw(&eff, "plane", NULL);
        if (pv && pv->kind == VAL_STR) {
            if (strcmp(pv->u.str, "xz") == 0) pl = 1;
            else if (strcmp(pv->u.str, "yz") == 0) pl = 2;
        }
        double twist = val_as_num(arg_kw(&eff, "twist", "twist_deg"), 0.0);
        double scale_top = val_as_num(arg_kw(&eff, "scale_top", "taper"), 1.0);
        int divs = (int)val_as_num(arg_kw(&eff, "divs", "slices"), 0.0);
        bobc_mesh_t *m = bobc_prim_extrude2d_ex(ev->ctx, sk, z0, z1, pl, twist, scale_top, divs);
        bobc_sketch_free(sk);
        return apply_placement(ev, m, &eff);
    }
    if (strcmp(name, "counterbore") == 0) {
        double r = val_as_num(arg_get(&eff, 0, "r", "radius"), 0.12);
        double depth = val_as_num(arg_get(&eff, 1, "depth", "h"), 0.6);
        double cb_r = val_as_num(arg_get(&eff, 2, "cb_r", "head_r"), r * 1.65);
        double cb_depth = val_as_num(arg_get(&eff, 3, "cb_depth", "head_depth"), depth * 0.35);
        int segs = (int)val_as_num(arg_kw(&eff, "segs", "segments"), 32.0);
        return apply_placement(ev, bobc_prim_counterbore(ev->ctx, r, depth, cb_r, cb_depth, segs), &eff);
    }
    if (strcmp(name, "countersink") == 0) {
        double r = val_as_num(arg_get(&eff, 0, "r", "radius"), 0.12);
        double depth = val_as_num(arg_get(&eff, 1, "depth", "h"), 0.6);
        double cs_r = val_as_num(arg_get(&eff, 2, "cs_r", "head_r"), r * 1.85);
        double ang = val_as_num(arg_get(&eff, 3, "angle", "cs_angle"), 90.0);
        int segs = (int)val_as_num(arg_kw(&eff, "segs", "segments"), 32.0);
        return apply_placement(ev, bobc_prim_countersink(ev->ctx, r, depth, cs_r, ang, segs), &eff);
    }
    if (strcmp(name, "rib") == 0 || strcmp(name, "gusset") == 0) {
        double len = val_as_num(arg_get(&eff, 0, "len", "w"), 1.0);
        double h = val_as_num(arg_get(&eff, 1, "h", "height"), 1.0);
        double th = val_as_num(arg_get(&eff, 2, "thick", "t"), 0.15);
        return apply_placement(ev, bobc_prim_rib(ev->ctx, len, h, th), &eff);
    }
    if (strcmp(name, "revolve") == 0 || strcmp(name, "lathe") == 0) {
        const val_t *pl = arg_get(&eff, 0, NULL, NULL);
        int segs = (int)val_as_num(arg_get(&eff, 1, "segs", "segments"), 32.0);
        if (!pl || pl->kind != VAL_LIST || pl->u.list.count < 2) return val_none();
        bobc_v2 *pts = (bobc_v2 *)bobc_alloc(ev->ctx, pl->u.list.count * sizeof(bobc_v2));
        if (!pts) { eval_fail(ev, BOBC_ERR_OOM, line, col, "out of memory in revolve()", NULL); return val_none(); }
        for (uint32_t i = 0; i < pl->u.list.count; ++i) val_as_v2(&pl->u.list.items[i], &pts[i]);
        bobc_mesh_t *m = bobc_prim_revolve(ev->ctx, pts, pl->u.list.count, segs);
        bobc_free(ev->ctx, pts, pl->u.list.count * sizeof(bobc_v2));
        return apply_placement(ev, m, &eff);
    }
    if (strcmp(name, "arc_tube") == 0) {
        bobc_v3 cen = v3(0, 0, 0);
        val_as_v3(arg_get(&eff, 0, "center", NULL), &cen);
        double rx = val_as_num(arg_get(&eff, 1, "rx", NULL), 0.5);
        double rz = val_as_num(arg_get(&eff, 2, "rz", NULL), rx);
        double sdeg = val_as_num(arg_get(&eff, 3, "start", NULL), -90.0);
        double edeg = val_as_num(arg_get(&eff, 4, "end", NULL), 90.0);
        double r = val_as_num(arg_get(&eff, 5, "r", "radius"), 0.08);
        int segs = (int)val_as_num(arg_kw(&eff, "segs", "segments"), 24.0);
        bobc_mesh_t *m = bobc_prim_arc_tube(ev->ctx, cen, rx, rz, sdeg, edeg, r, segs, 16);
        return apply_placement(ev, m, &eff);
    }
    if (strcmp(name, "tube") == 0) {
        const val_t *pl = arg_get(&eff, 0, NULL, NULL);
        if (!pl || pl->kind != VAL_LIST || pl->u.list.count < 2) return val_none();
        uint32_t n = pl->u.list.count;
        bobc_v3 *pts = (bobc_v3 *)bobc_alloc(ev->ctx, n * sizeof(bobc_v3));
        double *rads = (double *)bobc_alloc(ev->ctx, n * sizeof(double));
        if (!pts || !rads) {
            if (pts) bobc_free(ev->ctx, pts, n * sizeof(bobc_v3));
            if (rads) bobc_free(ev->ctx, rads, n * sizeof(double));
            eval_fail(ev, BOBC_ERR_OOM, line, col, "out of memory in tube()", NULL);
            return val_none();
        }
        const val_t *rv = arg_get(&eff, 1, "r", "radius");
        for (uint32_t i = 0; i < n; ++i) {
            val_as_v3(&pl->u.list.items[i], &pts[i]);
            if (rv && rv->kind == VAL_LIST && rv->u.list.count > 0) {
                uint32_t rc = rv->u.list.count;
                if (rc == 1) rads[i] = val_as_num(&rv->u.list.items[0], 0.08);
                else if (rc == n) rads[i] = val_as_num(&rv->u.list.items[i], 0.08);
                else {
                    double u = ((double)i / (double)(n - 1u)) * (double)(rc - 1u);
                    uint32_t idx = (uint32_t)floor(u);
                    if (idx + 1u >= rc) rads[i] = val_as_num(&rv->u.list.items[rc - 1u], 0.08);
                    else {
                        double frac = u - (double)idx;
                        double r0 = val_as_num(&rv->u.list.items[idx], 0.08);
                        double r1 = val_as_num(&rv->u.list.items[idx + 1u], 0.08);
                        rads[i] = r0 + (r1 - r0) * frac;
                    }
                }
            } else {
                rads[i] = val_as_num(rv, 0.08);
            }
        }
        int segs = (int)val_as_num(arg_kw(&eff, "segs", "segments"), 12.0);
        const val_t *clv = arg_kw(&eff, "closed", NULL);
        bobc_mesh_t *m = bobc_prim_tube(ev->ctx, pts, n, rads, segs, clv ? val_truthy(clv) : false);
        bobc_free(ev->ctx, pts, n * sizeof(bobc_v3));
        bobc_free(ev->ctx, rads, n * sizeof(double));
        return apply_placement(ev, m, &eff);
    }
    if (strcmp(name, "sweep") == 0) {
        const val_t *pr = arg_get(&eff, 0, NULL, NULL);
        const val_t *pa = arg_get(&eff, 1, NULL, NULL);
        if (!pr || !pa || pr->kind != VAL_LIST || pa->kind != VAL_LIST) return val_none();
        uint32_t pn = pr->u.list.count, path_n = pa->u.list.count;
        if (pn < 3 || path_n < 2) return val_none();
        bobc_v2 *p2 = (bobc_v2 *)bobc_alloc(ev->ctx, pn * sizeof(bobc_v2));
        bobc_v3 *p3 = (bobc_v3 *)bobc_alloc(ev->ctx, path_n * sizeof(bobc_v3));
        if (!p2 || !p3) {
            if (p2) bobc_free(ev->ctx, p2, pn * sizeof(bobc_v2));
            if (p3) bobc_free(ev->ctx, p3, path_n * sizeof(bobc_v3));
            eval_fail(ev, BOBC_ERR_OOM, line, col, "out of memory in sweep()", NULL);
            return val_none();
        }
        for (uint32_t i = 0; i < pn; ++i) val_as_v2(&pr->u.list.items[i], &p2[i]);
        for (uint32_t i = 0; i < path_n; ++i) val_as_v3(&pa->u.list.items[i], &p3[i]);
        double tw = val_as_num(arg_kw(&eff, "twist", NULL), 0.0);
        const val_t *cl = arg_kw(&eff, "closed", NULL);
        bobc_v3 upv = v3(0, 0, 1);
        bool has_up = val_as_v3(arg_kw(&eff, "up", NULL), &upv);
        bobc_mesh_t *m = bobc_prim_sweep(ev->ctx, p2, pn, p3, path_n, NULL, tw, cl ? val_truthy(cl) : false, has_up, upv);
        bobc_free(ev->ctx, p2, pn * sizeof(bobc_v2));
        bobc_free(ev->ctx, p3, path_n * sizeof(bobc_v3));
        return apply_placement(ev, m, &eff);
    }
    if (strcmp(name, "loft") == 0) {
        const val_t *secs = arg_get(&eff, 0, NULL, NULL);
        const val_t *sv = arg_kw(&eff, "segs", "segments");
        int segs = sv ? (int)val_as_num(sv, 24.0) : 0;
        if (!secs || secs->kind != VAL_LIST || secs->u.list.count < 2) return val_none();
        uint32_t nsec = secs->u.list.count;
        bobc_v3 **profs = (bobc_v3 **)bobc_calloc(ev->ctx, nsec, sizeof(bobc_v3 *));
        uint32_t *counts = (uint32_t *)bobc_calloc(ev->ctx, nsec, sizeof(uint32_t));
        if (!profs || !counts) {
            if (profs) bobc_free(ev->ctx, profs, nsec * sizeof(bobc_v3 *));
            if (counts) bobc_free(ev->ctx, counts, nsec * sizeof(uint32_t));
            eval_fail(ev, BOBC_ERR_OOM, line, col, "out of memory in loft()", NULL);
            return val_none();
        }
        bool ok = true;
        for (uint32_t si = 0; si < nsec && ok; ++si) {
            const val_t *sec = &secs->u.list.items[si];
            const val_t *loop = sec;
            double def_z = (double)si;
            bool explicit_z = false;
            if (sec->kind == VAL_LIST && sec->u.list.count == 2 && sec->u.list.items[0].kind == VAL_NUM &&
                (sec->u.list.items[1].kind == VAL_LIST || sec->u.list.items[1].kind == VAL_SKETCH)) {
                def_z = sec->u.list.items[0].u.num;
                explicit_z = true;
                loop = &sec->u.list.items[1];
            }
            if (loop->kind == VAL_SKETCH && loop->u.sketch && loop->u.sketch->loop_count > 0) {
                uint32_t pn = loop->u.sketch->loops[0].count;
                if (pn < 3) { ok = false; break; }
                profs[si] = (bobc_v3 *)bobc_alloc(ev->ctx, pn * sizeof(bobc_v3));
                if (!profs[si]) { ok = false; break; }
                for (uint32_t k = 0; k < pn; ++k) {
                    profs[si][k] = v3(loop->u.sketch->loops[0].pts[k].x,
                                      loop->u.sketch->loops[0].pts[k].y, def_z);
                }
                counts[si] = pn;
            } else if (loop->kind == VAL_LIST && loop->u.list.count >= 3) {
                uint32_t pn = loop->u.list.count;
                profs[si] = (bobc_v3 *)bobc_alloc(ev->ctx, pn * sizeof(bobc_v3));
                if (!profs[si]) { ok = false; break; }
                for (uint32_t k = 0; k < pn; ++k) {
                    bobc_v3 p3 = v3(0, 0, def_z);
                    if (!explicit_z && val_as_v3(&loop->u.list.items[k], &p3) &&
                        loop->u.list.items[k].kind == VAL_LIST && loop->u.list.items[k].u.list.count >= 3) {
                        profs[si][k] = p3;
                    } else {
                        bobc_v2 p2 = {0, 0};
                        val_as_v2(&loop->u.list.items[k], &p2);
                        profs[si][k] = v3(p2.x, p2.y, def_z);
                    }
                }
                counts[si] = pn;
            } else {
                ok = false;
            }
        }
        bobc_mesh_t *m = ok ? bobc_prim_loft(ev->ctx, (const bobc_v3 *const *)profs, counts, nsec, segs) : NULL;
        for (uint32_t si = 0; si < nsec; ++si) {
            if (profs[si]) bobc_free(ev->ctx, profs[si], counts[si] * sizeof(bobc_v3));
        }
        bobc_free(ev->ctx, profs, nsec * sizeof(bobc_v3 *));
        bobc_free(ev->ctx, counts, nsec * sizeof(uint32_t));
        return apply_placement(ev, m, &eff);
    }
    if (strcmp(name, "sheet") == 0) {
        const val_t *gv = arg_get(&eff, 0, "rows", "grid");
        double thick = val_as_num(arg_get(&eff, 1, "thickness", "t"), 0.05);
        const val_t *wv = arg_kw(&eff, "wrap", "wrap_u");
        bool wrap_u = wv ? val_truthy(wv) : false;
        if (!gv || gv->kind != VAL_LIST || gv->u.list.count < 2) return val_none();
        uint32_t rows = gv->u.list.count;
        if (gv->u.list.items[0].kind != VAL_LIST || gv->u.list.items[0].u.list.count < 2) return val_none();
        uint32_t cols = gv->u.list.items[0].u.list.count;
        bobc_v3 *grid = (bobc_v3 *)bobc_alloc(ev->ctx, (size_t)rows * (size_t)cols * sizeof(bobc_v3));
        if (!grid) { eval_fail(ev, BOBC_ERR_OOM, line, col, "out of memory in sheet()", NULL); return val_none(); }
        for (uint32_t r = 0; r < rows; ++r) {
            const val_t *rv = &gv->u.list.items[r];
            for (uint32_t c = 0; c < cols; ++c) {
                bobc_v3 p = v3(0, 0, 0);
                if (rv->kind == VAL_LIST && c < rv->u.list.count) val_as_v3(&rv->u.list.items[c], &p);
                grid[r * cols + c] = p;
            }
        }
        bobc_mesh_t *m = bobc_prim_sheet(ev->ctx, grid, rows, cols, thick, wrap_u);
        bobc_free(ev->ctx, grid, (size_t)rows * (size_t)cols * sizeof(bobc_v3));
        return apply_placement(ev, m, &eff);
    }
    if (strcmp(name, "gear") == 0) {
        int teeth = (int)val_as_num(arg_get(&eff, 0, "teeth", NULL), 16.0);
        double mod = val_as_num(arg_get(&eff, 1, "module", NULL), 1.0);
        double h = val_as_num(arg_get(&eff, 2, "h", "height"), 1.0);
        double pa = val_as_num(arg_kw(&eff, "pressure_angle", NULL), 20.0);
        double bore = val_as_num(arg_kw(&eff, "bore", NULL), 0.0);
        bobc_mesh_t *m = bobc_prim_gear(ev->ctx, teeth, mod, h, pa, bore);
        return apply_placement(ev, m, &eff);
    }
    if (strcmp(name, "thread") == 0 || strcmp(name, "helix") == 0) {
        double rmin = val_as_num(arg_get(&eff, 0, "r_minor", NULL), 0.4);
        double rmaj = val_as_num(arg_get(&eff, 1, "r_major", NULL), rmin * 1.15);
        double pitch = val_as_num(arg_get(&eff, 2, "pitch", NULL), rmin * 0.3);
        double turns = val_as_num(arg_get(&eff, 3, "turns", NULL), 4.0);
        int segs = (int)val_as_num(arg_kw(&eff, "segs", "segments"), 28.0);
        bobc_mesh_t *m = bobc_prim_thread(ev->ctx, rmin, rmaj, pitch, turns, segs);
        return apply_placement(ev, m, &eff);
    }
    if (strcmp(name, "text3d") == 0 || strcmp(name, "text") == 0) {
        const val_t *tv = arg_get(&eff, 0, NULL, NULL);
        double sz = val_as_num(arg_get(&eff, 1, "size", "height"), 0.5);
        double dp = val_as_num(arg_get(&eff, 2, "depth", NULL), 0.1);
        bobc_mesh_t *m = bobc_prim_text3d(ev->ctx, (tv && tv->kind == VAL_STR) ? tv->u.str : "BOB", sz, dp);
        return apply_placement(ev, m, &eff);
    }
    if (strcmp(name, "terrain") == 0) {
        double sx = val_as_num(arg_get(&eff, 0, "sx", NULL), 10.0);
        double sy = val_as_num(arg_get(&eff, 1, "sy", NULL), sx);
        double h  = val_as_num(arg_get(&eff, 2, "height", "h"), 2.0);
        int res = (int)val_as_num(arg_kw(&eff, "res", NULL), 48.0);
        uint32_t seed = (uint32_t)val_as_num(arg_kw(&eff, "seed", NULL), 0.0);
        int oct = (int)val_as_num(arg_kw(&eff, "octaves", NULL), 5.0);
        const val_t *rg = arg_kw(&eff, "ridged", NULL);
        bobc_mesh_t *m = bobc_prim_terrain(ev->ctx, sx, sy, h, res, seed, oct, rg ? val_truthy(rg) : false);
        return apply_placement(ev, m, &eff);
    }
    if (strcmp(name, "relief") == 0 || strcmp(name, "silhouette") == 0 ||
        strcmp(name, "image_revolve") == 0 || strcmp(name, "visual_hull") == 0) {
        if (!ev->ctx->has_assets) {
            eval_fail(ev, BOBC_ERR_IO, line, col, "image-to-3d blocked: no asset loader configured", "configure workspace asset loader");
            return val_none();
        }
        const val_t *p0 = arg_get(&eff, 0, "path", "src");
        if (!p0 || p0->kind != VAL_STR || !p0->u.str) {
            eval_fail(ev, BOBC_ERR_INVALID_ARG, line, col, "expected image path string as first argument", "e.g. relief(\"photo.png\", w=1.0)");
            return val_none();
        }
        uint8_t *raw0 = NULL; size_t len0 = 0;
        if (ev->ctx->assets.load(ev->ctx->assets.user_data, p0->u.str, &raw0, &len0) != BOBC_OK || !raw0) {
            eval_fail(ev, BOBC_ERR_IO, line, col, "failed to load image asset", p0->u.str);
            return val_none();
        }
        bobc_texture_t *tex0 = bobc_texture_decode_bytes(ev->ctx, raw0, len0);
        if (ev->ctx->assets.release) ev->ctx->assets.release(ev->ctx->assets.user_data, raw0, len0);
        if (!tex0) {
            eval_fail(ev, BOBC_ERR_IO, line, col, "unsupported or corrupt image (PNG/PPM/BMP required)", p0->u.str);
            return val_none();
        }
        const val_t *invv = arg_kw(&eff, "invert", NULL);
        bool inv = invv ? val_truthy(invv) : false;
        bobc_mesh_t *m = NULL;
        if (strcmp(name, "relief") == 0) {
            double w = val_as_num(arg_get(&eff, 1, "w", "width"), 1.0);
            double d = val_as_num(arg_get(&eff, 2, "d", "depth_y"), 0.0);
            double max_h = val_as_num(arg_get(&eff, 3, "max_h", "h"), 0.12 * w);
            double base_h = val_as_num(arg_kw(&eff, "base_h", "base"), 0.02 * w);
            int res = (int)val_as_num(arg_kw(&eff, "res", NULL), 64.0);
            const val_t *dmv = arg_kw(&eff, "depth", "depth_map");
            bobc_texture_t *dtex = NULL;
            if (dmv && dmv->kind == VAL_STR && dmv->u.str && dmv->u.str[0]) {
                uint8_t *raw_d = NULL; size_t len_d = 0;
                if (ev->ctx->assets.load(ev->ctx->assets.user_data, dmv->u.str, &raw_d, &len_d) == BOBC_OK && raw_d) {
                    dtex = bobc_texture_decode_bytes(ev->ctx, raw_d, len_d);
                    if (ev->ctx->assets.release) ev->ctx->assets.release(ev->ctx->assets.user_data, raw_d, len_d);
                }
                if (!dtex) {
                    eval_fail(ev, BOBC_ERR_IO, line, col, "failed to load/decode relief depth map", dmv->u.str);
                    return val_none();
                }
            }
            const val_t *mv = arg_kw(&eff, "mode", NULL);
            bool depth_mode = (mv && mv->kind == VAL_STR && strcmp(mv->u.str, "depth") == 0);
            m = bobc_prim_relief(ev->ctx, tex0, dtex, w, d, max_h, base_h, res, inv, depth_mode);
            const val_t *txv = arg_kw(&eff, "textured", NULL);
            if (m && (!txv || val_truthy(txv))) {
                m->mat.tex = tex0;
                m->mat.color[0] = m->mat.color[1] = m->mat.color[2] = m->mat.color[3] = 1.0f;
                m->mat.roughness = 0.55f;
                m->mat.is_set = true;
            }
        } else if (strcmp(name, "silhouette") == 0) {
            double w = val_as_num(arg_get(&eff, 1, "w", "width"), 1.0);
            double h = val_as_num(arg_get(&eff, 2, "h", "height"), 0.2 * w);
            double thr = val_as_num(arg_kw(&eff, "thresh", "threshold"), 0.5);
            int res = (int)val_as_num(arg_kw(&eff, "res", NULL), 64.0);
            m = bobc_prim_silhouette(ev->ctx, tex0, w, h, thr, inv, res);
        } else if (strcmp(name, "image_revolve") == 0) {
            double h = val_as_num(arg_get(&eff, 1, "h", "height"), 1.0);
            int segs = (int)val_as_num(arg_kw(&eff, "segs", NULL), 32.0);
            double thr = val_as_num(arg_kw(&eff, "thresh", "threshold"), 0.5);
            m = bobc_prim_image_revolve(ev->ctx, tex0, h, segs, thr, inv);
        } else {
            const val_t *p1 = arg_get(&eff, 1, "side", NULL);
            if (!p1 || p1->kind != VAL_STR || !p1->u.str) {
                eval_fail(ev, BOBC_ERR_INVALID_ARG, line, col, "visual_hull() requires front and side image paths", "visual_hull(\"front.png\", \"side.png\")");
                return val_none();
            }
            uint8_t *raw1 = NULL; size_t len1 = 0;
            if (ev->ctx->assets.load(ev->ctx->assets.user_data, p1->u.str, &raw1, &len1) != BOBC_OK || !raw1) {
                eval_fail(ev, BOBC_ERR_IO, line, col, "failed to load side image asset", p1->u.str);
                return val_none();
            }
            bobc_texture_t *tex1 = bobc_texture_decode_bytes(ev->ctx, raw1, len1);
            if (ev->ctx->assets.release) ev->ctx->assets.release(ev->ctx->assets.user_data, raw1, len1);
            if (!tex1) {
                eval_fail(ev, BOBC_ERR_IO, line, col, "unsupported or corrupt side image", p1->u.str);
                return val_none();
            }
            double w = val_as_num(arg_get(&eff, 2, "w", "size"), 1.0);
            double d = val_as_num(arg_get(&eff, 3, "d", NULL), w);
            double h = val_as_num(arg_get(&eff, 4, "h", NULL), w);
            double thr = val_as_num(arg_kw(&eff, "thresh", "threshold"), 0.5);
            int res = (int)val_as_num(arg_kw(&eff, "res", NULL), 32.0);
            m = bobc_prim_visual_hull(ev->ctx, tex0, tex1, w, d, h, thr, inv, res);
        }
        if (!m) {
            eval_fail(ev, BOBC_ERR_GEOM, line, col, "image-to-3d reconstruction failed", p0->u.str);
            return val_none();
        }
        return apply_placement(ev, m, &eff);
    }

    /* ==================== CSG BOOLEANS (CACHED!) ==================== */
    if (strcmp(name, "add") == 0 || strcmp(name, "union") == 0 ||
        strcmp(name, "cut") == 0 || strcmp(name, "subtract") == 0 || strcmp(name, "difference") == 0 ||
        strcmp(name, "intersect") == 0) {
        const val_t *av = arg_get(&eff, 0, NULL, NULL);
        const val_t *bv = arg_get(&eff, 1, NULL, NULL);
        bobc_csg_op_t op = BOBC_CSG_UNION;
        if (strcmp(name, "cut") == 0 || strcmp(name, "subtract") == 0 || strcmp(name, "difference") == 0) op = BOBC_CSG_CUT;
        else if (strcmp(name, "intersect") == 0) op = BOBC_CSG_INTERSECT;

        if (op == BOBC_CSG_UNION && av && av->kind == VAL_LIST && !bv) {
            bobc_mesh_t *cached = bobc_cache_get(ev->ctx, op_key);
            if (cached) return val_mesh(cached);
            bobc_mesh_t **all = NULL;
            uint32_t ac = 0, acap = 0;
            collect_meshes(ev->ctx, av, NULL, &all, &ac, &acap);
            bobc_mesh_t *res = NULL;
            if (ac == 1u) res = bobc_mesh_clone(all[0]);
            else if (ac > 1u) res = bobc_csg_batch(ev->ctx, all[0], &all[1], ac - 1u, BOBC_CSG_UNION);
            for (uint32_t i = 0; i < ac; ++i) bobc_mesh_release(all[i]);
            if (all) bobc_free(ev->ctx, all, (size_t)acap * sizeof(bobc_mesh_t *));
            if (res) bobc_cache_put(ev->ctx, op_key, res);
            return val_mesh(res);
        }

        if (!av || av->kind != VAL_MESH || !av->u.mesh) return val_none();

        bobc_mesh_t *cached = bobc_cache_get(ev->ctx, op_key);
        if (cached) return val_mesh(cached);

        bobc_mesh_t **tools = NULL;
        uint32_t tc = 0, tcap = 0;
        const val_t *atv = arg_kw(&eff, "at", NULL);
        if (atv) {
            bobc_v3 pt;
            if (val_as_v3(atv, &pt)) {
                collect_meshes(ev->ctx, bv, &pt, &tools, &tc, &tcap);
            } else if (atv->kind == VAL_LIST) {
                for (uint32_t i = 0; i < atv->u.list.count; ++i) {
                    bobc_v3 p;
                    if (val_as_v3(&atv->u.list.items[i], &p)) {
                        collect_meshes(ev->ctx, bv, &p, &tools, &tc, &tcap);
                    }
                }
            }
        } else {
            collect_meshes(ev->ctx, bv, NULL, &tools, &tc, &tcap);
        }

        bobc_mesh_t *res = bobc_csg_batch(ev->ctx, av->u.mesh, tools, tc, op);
        for (uint32_t i = 0; i < tc; ++i) bobc_mesh_release(tools[i]);
        if (tools) bobc_free(ev->ctx, tools, tcap * sizeof(bobc_mesh_t *));
        if (res) {
            res->content_hash = op_key;
            bobc_cache_put(ev->ctx, op_key, res);
        }
        return val_mesh(res);
    }
    if (strcmp(name, "smooth_add") == 0 || strcmp(name, "sadd") == 0 ||
        strcmp(name, "smooth_cut") == 0 || strcmp(name, "scut") == 0 ||
        strcmp(name, "smooth_intersect") == 0 || strcmp(name, "sintersect") == 0) {
        const val_t *av = arg_get(&eff, 0, NULL, NULL);
        const val_t *bv = arg_get(&eff, 1, NULL, NULL);
        double r = val_as_num(arg_get(&eff, 2, "r", NULL), 0.1);
        double vs = val_as_num(arg_kw(&eff, "voxel_size", NULL), 0.0);
        if (!av || av->kind != VAL_MESH || !bv || bv->kind != VAL_MESH) return val_none();
        bobc_csg_op_t op = (name[0] == 's' && strstr(name, "cut")) ? BOBC_CSG_CUT :
                           (strstr(name, "inter") ? BOBC_CSG_INTERSECT : BOBC_CSG_UNION);
        return val_mesh(bobc_csg_smooth(ev->ctx, av->u.mesh, bv->u.mesh, op, r, vs));
    }

    /* ==================== TRANSFORMS & PATTERNS ==================== */
    if (strcmp(name, "move") == 0 || strcmp(name, "translate") == 0) {
        const val_t *mv = arg_get(&eff, 0, NULL, NULL);
        if (!mv || mv->kind != VAL_MESH) return val_none();
        double dx = 0, dy = 0, dz = 0;
        bobc_v3 d;
        if (val_as_v3(arg_get(&eff, 1, NULL, NULL), &d)) { dx = d.x; dy = d.y; dz = d.z; }
        else {
            dx = val_as_num(arg_get(&eff, 1, "x", NULL), 0.0);
            dy = val_as_num(arg_get(&eff, 2, "y", NULL), 0.0);
            dz = val_as_num(arg_get(&eff, 3, "z", NULL), 0.0);
        }
        return val_mesh(bobc_op_move(ev->ctx, mv->u.mesh, dx, dy, dz));
    }
    if (strcmp(name, "rot") == 0 || strcmp(name, "rotate") == 0) {
        const val_t *mv = arg_get(&eff, 0, NULL, NULL);
        if (!mv || mv->kind != VAL_MESH) return val_none();
        double rx = 0, ry = 0, rz = 0;
        bobc_v3 d;
        if (val_as_v3(arg_get(&eff, 1, NULL, NULL), &d)) { rx = d.x; ry = d.y; rz = d.z; }
        else {
            rx = val_as_num(arg_get(&eff, 1, "rx", NULL), 0.0);
            ry = val_as_num(arg_get(&eff, 2, "ry", NULL), 0.0);
            rz = val_as_num(arg_get(&eff, 3, "rz", NULL), 0.0);
        }
        bobc_v3 orig = v3(0, 0, 0);
        val_as_v3(arg_kw(&eff, "origin", NULL), &orig);
        return val_mesh(bobc_op_rot(ev->ctx, mv->u.mesh, rx, ry, rz, orig));
    }
    if (strcmp(name, "scale") == 0) {
        const val_t *mv = arg_get(&eff, 0, NULL, NULL);
        if (!mv || mv->kind != VAL_MESH) return val_none();
        double sx = val_as_num(arg_get(&eff, 1, "sx", NULL), 1.0);
        double sy = val_as_num(arg_get(&eff, 2, "sy", NULL), sx);
        double sz = val_as_num(arg_get(&eff, 3, "sz", NULL), (eff.npos >= 3 ? sy : sx));
        return val_mesh(bobc_op_scale(ev->ctx, mv->u.mesh, sx, sy, sz));
    }
    if (strcmp(name, "align_z0") == 0) {
        const val_t *mv = arg_get(&eff, 0, NULL, NULL);
        if (!mv || mv->kind != VAL_MESH) return val_none();
        double z = val_as_num(arg_get(&eff, 1, "z", NULL), 0.0);
        bobc_mesh_update_bbox(mv->u.mesh);
        return val_mesh(bobc_op_move(ev->ctx, mv->u.mesh, 0.0, 0.0, z - mv->u.mesh->bbox_min[2]));
    }
    if (strcmp(name, "on") == 0) {
        const val_t *mv = arg_get(&eff, 0, NULL, NULL);
        const val_t *bv = arg_get(&eff, 1, "base", NULL);
        double gap = val_as_num(arg_kw(&eff, "gap", NULL), 0.0);
        if (!mv || mv->kind != VAL_MESH || !bv || bv->kind != VAL_MESH) return val_none();
        bobc_mesh_update_bbox(mv->u.mesh);
        bobc_mesh_update_bbox(bv->u.mesh);
        double dz = (bv->u.mesh->bbox_max[2] + gap) - mv->u.mesh->bbox_min[2];
        return val_mesh(bobc_op_move(ev->ctx, mv->u.mesh, 0.0, 0.0, dz));
    }
    if (strcmp(name, "align") == 0) {
        const val_t *mv = arg_get(&eff, 0, NULL, NULL);
        if (!mv || mv->kind != VAL_MESH) return val_none();
        int ax = parse_axis_val(arg_get(&eff, 1, "axis", NULL), 2);
        const val_t *modev = arg_get(&eff, 2, NULL, NULL);
        double target = val_as_num(arg_get(&eff, 3, NULL, NULL), 0.0);
        bobc_mesh_update_bbox(mv->u.mesh);
        double cur = mv->u.mesh->bbox_min[ax];
        if (modev && modev->kind == VAL_STR) {
            if (strcmp(modev->u.str, "max") == 0) cur = mv->u.mesh->bbox_max[ax];
            else if (strcmp(modev->u.str, "center") == 0) cur = 0.5 * (mv->u.mesh->bbox_min[ax] + mv->u.mesh->bbox_max[ax]);
        }
        double d[3] = {0, 0, 0}; d[ax] = target - cur;
        return val_mesh(bobc_op_move(ev->ctx, mv->u.mesh, d[0], d[1], d[2]));
    }
    if (strcmp(name, "mirror") == 0) {
        const val_t *mv = arg_get(&eff, 0, NULL, NULL);
        if (!mv || mv->kind != VAL_MESH) return val_none();
        int ax = parse_axis_val(arg_get(&eff, 1, "axis", NULL), 0);
        return val_mesh(bobc_op_mirror(ev->ctx, mv->u.mesh, ax, true));
    }
    if (strcmp(name, "array") == 0 || strcmp(name, "pattern_linear") == 0) {
        const val_t *mv = arg_get(&eff, 0, NULL, NULL);
        if (!mv || mv->kind != VAL_MESH) return val_none();
        int n = (int)val_as_num(arg_get(&eff, 1, "n", NULL), 2.0);
        bobc_v3 step = v3(1, 0, 0);
        val_as_v3(arg_get(&eff, 2, "step", NULL), &step);
        if (n < 1) n = 1;
        if (n > 2000) n = 2000;
        bobc_mesh_t **arr = (bobc_mesh_t **)bobc_alloc(ev->ctx, (size_t)n * sizeof(bobc_mesh_t *));
        if (!arr) { eval_fail(ev, BOBC_ERR_OOM, line, col, "out of memory in array()", NULL); return val_none(); }
        for (int i = 0; i < n; ++i) {
            arr[i] = bobc_op_move(ev->ctx, mv->u.mesh, step.x * i, step.y * i, step.z * i);
        }
        bobc_mesh_t *res = bobc_op_join(ev->ctx, arr, (uint32_t)n);
        for (int i = 0; i < n; ++i) bobc_mesh_release(arr[i]);
        bobc_free(ev->ctx, arr, (size_t)n * sizeof(bobc_mesh_t *));
        return val_mesh(res);
    }
    if (strcmp(name, "radial") == 0 || strcmp(name, "pattern_radial") == 0) {
        const val_t *mv = arg_get(&eff, 0, NULL, NULL);
        if (!mv || mv->kind != VAL_MESH) return val_none();
        int n = (int)val_as_num(arg_get(&eff, 1, "n", NULL), 6.0);
        double r = val_as_num(arg_kw(&eff, "r", "radius"), 0.0);
        int ax = parse_axis_val(arg_kw(&eff, "axis", NULL), 2);
        if (n < 1) n = 1;
        if (n > 1000) n = 1000;
        bobc_mesh_t **arr = (bobc_mesh_t **)bobc_alloc(ev->ctx, (size_t)n * sizeof(bobc_mesh_t *));
        if (!arr) { eval_fail(ev, BOBC_ERR_OOM, line, col, "out of memory in radial()", NULL); return val_none(); }
        for (int i = 0; i < n; ++i) {
            double ang = (360.0 * (double)i) / (double)n;
            bobc_mesh_t *base = (r > 1e-9) ? bobc_op_move(ev->ctx, mv->u.mesh, r, 0, 0) : bobc_mesh_retain(mv->u.mesh);
            double rx = ax == 0 ? ang : 0.0, ry = ax == 1 ? ang : 0.0, rz = ax == 2 ? ang : 0.0;
            arr[i] = bobc_op_rot(ev->ctx, base, rx, ry, rz, v3(0, 0, 0));
            bobc_mesh_release(base);
        }
        bobc_mesh_t *res = bobc_op_join(ev->ctx, arr, (uint32_t)n);
        for (int i = 0; i < n; ++i) bobc_mesh_release(arr[i]);
        bobc_free(ev->ctx, arr, (size_t)n * sizeof(bobc_mesh_t *));
        return val_mesh(res);
    }
    if (strcmp(name, "join") == 0) {
        bobc_mesh_t **arr = NULL; uint32_t cnt = 0, cap = 0;
        for (uint32_t i = 0; i < eff.npos; ++i) collect_meshes(ev->ctx, &eff.pos[i], NULL, &arr, &cnt, &cap);
        bobc_mesh_t *res = bobc_op_join(ev->ctx, arr, cnt);
        for (uint32_t i = 0; i < cnt; ++i) bobc_mesh_release(arr[i]);
        if (arr) bobc_free(ev->ctx, arr, cap * sizeof(bobc_mesh_t *));
        return val_mesh(res);
    }

    /* ==================== MODELING MODIFIERS ==================== */
    if (strcmp(name, "bevel") == 0 || strcmp(name, "fillet") == 0 || strcmp(name, "chamfer") == 0) {
        const val_t *mv = arg_get(&eff, 0, NULL, NULL);
        if (!mv || mv->kind != VAL_MESH) return val_none();
        bobc_mesh_t *cached = bobc_cache_get(ev->ctx, op_key);
        if (cached) return val_mesh(cached);

        const char *sel = "all";
        double w = 0.05;
        int def_segs = (strcmp(name, "fillet") == 0) ? 4 : 1;
        if (eff.npos >= 2 && eff.pos[1].kind == VAL_STR) {
            sel = eff.pos[1].u.str;
            w = val_as_num(arg_get(&eff, 2, "w", "width"), 0.05);
            def_segs = (int)val_as_num(arg_get(&eff, 3, "segs", "segments"), (double)def_segs);
        } else {
            w = val_as_num(arg_get(&eff, 1, "w", "width"), 0.05);
            def_segs = (int)val_as_num(arg_get(&eff, 2, "segs", "segments"), (double)def_segs);
        }
        bobc_mesh_t *res = bobc_op_bevel(ev->ctx, mv->u.mesh, sel, w, def_segs);
        if (res) { res->content_hash = op_key; bobc_cache_put(ev->ctx, op_key, res); }
        return val_mesh(res);
    }
    if (strcmp(name, "shell") == 0 || strcmp(name, "solidify") == 0 || strcmp(name, "hollow") == 0) {
        const val_t *mv = arg_get(&eff, 0, NULL, NULL);
        if (!mv || mv->kind != VAL_MESH) return val_none();
        double t = val_as_num(arg_get(&eff, 1, "t", "thickness"), 0.1);
        const val_t *ot = arg_kw(&eff, "open_top", NULL);
        bool open_top = ot ? val_truthy(ot) : (strcmp(name, "solidify") != 0);
        return val_mesh(bobc_op_shell(ev->ctx, mv->u.mesh, t, open_top));
    }
    if (strcmp(name, "offset") == 0) {
        const val_t *mv = arg_get(&eff, 0, NULL, NULL);
        if (!mv || mv->kind != VAL_MESH) return val_none();
        return val_mesh(bobc_op_offset(ev->ctx, mv->u.mesh, val_as_num(arg_get(&eff, 1, "t", "d"), 0.05)));
    }
    if (strcmp(name, "inset") == 0) {
        const val_t *mv = arg_get(&eff, 0, NULL, NULL);
        if (!mv || mv->kind != VAL_MESH) return val_none();
        const val_t *sv = arg_get(&eff, 1, NULL, NULL);
        const char *sel = (sv && sv->kind == VAL_STR) ? sv->u.str : "top";
        double amt = val_as_num(arg_get(&eff, 2, "amt", NULL), 0.1);
        double depth = val_as_num(arg_get(&eff, 3, "depth", NULL), 0.0);
        return val_mesh(bobc_op_inset(ev->ctx, mv->u.mesh, sel, amt, depth));
    }
    if (strcmp(name, "subsurf") == 0 || strcmp(name, "subdivide") == 0) {
        const val_t *mv = arg_get(&eff, 0, NULL, NULL);
        if (!mv || mv->kind != VAL_MESH) return val_none();
        int lv = (int)val_as_num(arg_get(&eff, 1, "levels", NULL), 1.0);
        return val_mesh(bobc_op_subsurf(ev->ctx, mv->u.mesh, lv));
    }
    if (strcmp(name, "bisect") == 0) {
        const val_t *mv = arg_get(&eff, 0, NULL, NULL);
        if (!mv || mv->kind != VAL_MESH) return val_none();
        bobc_v3 nrm = v3(0, 0, 1);
        val_as_v3(arg_get(&eff, 1, "normal", NULL), &nrm);
        double off = val_as_num(arg_get(&eff, 2, "offset", NULL), 0.0);
        return val_mesh(bobc_op_bisect(ev->ctx, mv->u.mesh, nrm, off));
    }
    if (strcmp(name, "decimate") == 0) {
        const val_t *mv = arg_get(&eff, 0, NULL, NULL);
        if (!mv || mv->kind != VAL_MESH) return val_none();
        double ratio = val_as_num(arg_get(&eff, 1, "ratio", NULL), 0.5);
        uint32_t faces = (uint32_t)val_as_num(arg_kw(&eff, "faces", NULL), 0.0);
        return val_mesh(bobc_op_decimate(ev->ctx, mv->u.mesh, ratio, faces));
    }
    if (strcmp(name, "remesh") == 0) {
        const val_t *mv = arg_get(&eff, 0, NULL, NULL);
        if (!mv || mv->kind != VAL_MESH) return val_none();
        return val_mesh(bobc_op_remesh(ev->ctx, mv->u.mesh, val_as_num(arg_get(&eff, 1, "voxel_size", NULL), 0.0)));
    }
    if (strcmp(name, "unwrap") == 0) {
        const val_t *mv = arg_get(&eff, 0, NULL, NULL);
        if (!mv || mv->kind != VAL_MESH) return val_none();
        const val_t *mdv = arg_get(&eff, 1, "mode", NULL);
        const char *mode = (mdv && mdv->kind == VAL_STR) ? mdv->u.str : "box";
        const val_t *axv = arg_kw(&eff, "axis", NULL);
        int ax = 2;
        if (axv && axv->kind == VAL_STR && axv->u.str) {
            if (axv->u.str[0] == 'x' || axv->u.str[0] == 'X') ax = 0;
            else if (axv->u.str[0] == 'y' || axv->u.str[0] == 'Y') ax = 1;
        }
        double sc = val_as_num(arg_kw(&eff, "scale", NULL), 1.0);
        return val_mesh(bobc_op_unwrap_ex(ev->ctx, mv->u.mesh, mode, ax, sc));
    }
    if (strcmp(name, "bake_ao") == 0) {
        const val_t *mv = arg_get(&eff, 0, NULL, NULL);
        if (!mv || mv->kind != VAL_MESH || !mv->u.mesh) return val_none();
        uint32_t samples = (uint32_t)val_as_num(arg_get(&eff, 1, "samples", "n"), 32.0);
        double radius   = val_as_num(arg_get(&eff, 2, "radius", "r"), 0.0);
        double strength = val_as_num(arg_get(&eff, 3, "strength", "amount"), 0.72);
        double bias     = val_as_num(arg_kw(&eff, "bias", NULL), 0.0);
        return val_mesh(bobc_op_bake_ao(ev->ctx, mv->u.mesh, samples, radius, strength, bias));
    }
    if (strcmp(name, "vcol_grad") == 0 || strcmp(name, "vertex_gradient") == 0) {
        const val_t *mv = arg_get(&eff, 0, NULL, NULL);
        if (!mv || mv->kind != VAL_MESH || !mv->u.mesh) return val_none();
        int ax = parse_axis_val(arg_get(&eff, 1, "axis", NULL), 2);
        float c_lo[4] = { 0.45f, 0.45f, 0.45f, 1.0f };
        float c_hi[4] = { 1.00f, 1.00f, 1.00f, 1.0f };
        if (parse_color_val(arg_kw(&eff, "low", "from"), c_lo)) {
            for (int k = 0; k < 3; ++k) c_lo[k] = (float)pow(c_lo[k] > 0.0f ? (double)c_lo[k] : 0.0, 2.2);
        }
        if (parse_color_val(arg_kw(&eff, "high", "to"), c_hi)) {
            for (int k = 0; k < 3; ++k) c_hi[k] = (float)pow(c_hi[k] > 0.0f ? (double)c_hi[k] : 0.0, 2.2);
        }
        double contrast = val_as_num(arg_kw(&eff, "contrast", "gamma"), 1.0);
        return val_mesh(bobc_op_vcol_gradient(ev->ctx, mv->u.mesh, ax, c_lo, c_hi, contrast));
    }
    if (strcmp(name, "morph_target") == 0 || strcmp(name, "blend_shape") == 0) {
        const val_t *bv = arg_get(&eff, 0, NULL, NULL);
        const val_t *tv = arg_get(&eff, 1, "target", "shape");
        if (!bv || bv->kind != VAL_MESH || !bv->u.mesh) return val_none();
        bobc_mesh_t *out = bobc_mesh_clone(bv->u.mesh);
        if (!out) return val_none();
        if (!tv || tv->kind != VAL_MESH || !tv->u.mesh) return val_mesh(out);
        const bobc_mesh_t *tgt = tv->u.mesh;
        if (tgt->vert_count != out->vert_count || out->vert_count == 0u) {
            char wmsg[160];
            snprintf(wmsg, sizeof(wmsg), "morph_target skipped: vertex count mismatch (%u vs %u)",
                     out->vert_count, tgt->vert_count);
            bobc_scene_add_warning(ev->scene, wmsg);
            return val_mesh(out);
        }
        if (out->morph_count >= BOBC_MAX_MORPH_TARGETS) {
            bobc_scene_add_warning(ev->scene, "morph_target skipped: max 16 morph targets per mesh");
            return val_mesh(out);
        }
        const val_t *nv = arg_get(&eff, 2, "name", NULL);
        double def_w = val_as_num(arg_kw(&eff, "weight", "default_weight"), 0.0);
        uint32_t new_n = out->morph_count + 1u;
        bobc_morph_target_t *nm = (bobc_morph_target_t *)bobc_realloc(
            ev->ctx, out->morphs,
            (size_t)out->morph_count * sizeof(bobc_morph_target_t),
            (size_t)new_n * sizeof(bobc_morph_target_t));
        if (!nm) return val_mesh(out);
        out->morphs = nm;
        bobc_morph_target_t *mt = &out->morphs[out->morph_count];
        memset(mt, 0, sizeof(*mt));
        if (nv && nv->kind == VAL_STR && nv->u.str && nv->u.str[0]) {
            snprintf(mt->name, sizeof(mt->name), "%s", nv->u.str);
        } else {
            snprintf(mt->name, sizeof(mt->name), "morph_%u", out->morph_count);
        }
        mt->default_weight = (float)def_w;
        mt->dx = (float *)bobc_calloc(ev->ctx, out->vert_cap, sizeof(float));
        mt->dy = (float *)bobc_calloc(ev->ctx, out->vert_cap, sizeof(float));
        mt->dz = (float *)bobc_calloc(ev->ctx, out->vert_cap, sizeof(float));
        if (mt->dx && mt->dy && mt->dz) {
            for (uint32_t vi = 0; vi < out->vert_count; ++vi) {
                mt->dx[vi] = (float)(tgt->vx[vi] - out->vx[vi]);
                mt->dy[vi] = (float)(tgt->vy[vi] - out->vy[vi]);
                mt->dz[vi] = (float)(tgt->vz[vi] - out->vz[vi]);
            }
            out->morph_count = new_n;
            out->content_hash = 0;
        } else {
            if (mt->dx) bobc_free(ev->ctx, mt->dx, (size_t)out->vert_cap * sizeof(float));
            if (mt->dy) bobc_free(ev->ctx, mt->dy, (size_t)out->vert_cap * sizeof(float));
            if (mt->dz) bobc_free(ev->ctx, mt->dz, (size_t)out->vert_cap * sizeof(float));
        }
        return val_mesh(out);
    }
    if (strcmp(name, "gpu_scatter") == 0) {
        const val_t *pv = arg_get(&eff, 0, NULL, NULL);
        const val_t *sv = arg_get(&eff, 1, "surface", "on");
        if (!pv || pv->kind != VAL_MESH || !pv->u.mesh || !sv || sv->kind != VAL_MESH || !sv->u.mesh) {
            return val_none();
        }
        int want = (int)val_as_num(arg_get(&eff, 2, "n", "count"), 24.0);
        if (want < 1) want = 1;
        if (want > 4096) want = 4096;
        uint32_t seed = (uint32_t)(int64_t)val_as_num(arg_get(&eff, 3, "seed", NULL), 1.0);
        double s_min = val_as_num(arg_kw(&eff, "scale_min", "smin"), 0.80);
        double s_max = val_as_num(arg_kw(&eff, "scale_max", "smax"), 1.25);
        if (s_min < 0.01) s_min = 0.01;
        if (s_max < s_min) s_max = s_min;
        double min_dist = val_as_num(arg_kw(&eff, "min_dist", "spacing"), 0.0);
        double min_z = val_as_num(arg_kw(&eff, "min_z", NULL), -1e9);
        double max_z = val_as_num(arg_kw(&eff, "max_z", NULL),  1e9);
        double max_slope = val_as_num(arg_kw(&eff, "max_slope", NULL), 38.0);
        double cos_slope = cos(bobc_deg2rad(bobc_clamp(max_slope, 0.0, 90.0)));
        double tilt_deg = val_as_num(arg_kw(&eff, "tilt", NULL), 4.0);
        double sink = val_as_num(arg_kw(&eff, "sink", NULL), 0.0);
        const val_t *yrv = arg_kw(&eff, "yaw_rand", NULL);
        bool yaw_rand = yrv ? val_truthy(yrv) : true;
        const val_t *anv = arg_kw(&eff, "align_normal", NULL);
        bool align_n = anv ? val_truthy(anv) : false;
        const val_t *cbv = arg_kw(&eff, "center_base", NULL);
        bool center_base = cbv ? val_truthy(cbv) : true;
        double ex_r = val_as_num(arg_kw(&eff, "exclude_r", NULL), 0.0);
        bobc_v3 ex_at = v3(0.0, 0.0, 0.0);
        val_as_v3(arg_kw(&eff, "exclude_at", NULL), &ex_at);
        double min_x = val_as_num(arg_kw(&eff, "min_x", NULL), -1e9);
        double max_x = val_as_num(arg_kw(&eff, "max_x", NULL),  1e9);
        double min_y = val_as_num(arg_kw(&eff, "min_y", NULL), -1e9);
        double max_y = val_as_num(arg_kw(&eff, "max_y", NULL),  1e9);

        bobc_mesh_t *out = bobc_mesh_clone(pv->u.mesh);
        if (!out) return val_none();
        if (center_base && out->vert_count > 0u) {
            bobc_mesh_update_bbox(out);
            double cx = 0.5 * (out->bbox_min[0] + out->bbox_max[0]);
            double cy = 0.5 * (out->bbox_min[1] + out->bbox_max[1]);
            double z0 = out->bbox_min[2];
            for (uint32_t v = 0; v < out->vert_count; ++v) {
                out->vx[v] -= cx;
                out->vy[v] -= cy;
                out->vz[v] -= z0;
            }
            out->bbox_valid = false;
            bobc_mesh_update_bbox(out);
        }

        const bobc_mesh_t *sm = sv->u.mesh;
        if (sm->tri_count == 0u) return val_mesh(out);
        double *cdf = (double *)bobc_alloc(ev->ctx, (size_t)sm->tri_count * sizeof(double));
        bobc_v3 *fnorms = (bobc_v3 *)bobc_alloc(ev->ctx, (size_t)sm->tri_count * sizeof(bobc_v3));
        if (!cdf || !fnorms) {
            if (cdf) bobc_free(ev->ctx, cdf, (size_t)sm->tri_count * sizeof(double));
            if (fnorms) bobc_free(ev->ctx, fnorms, (size_t)sm->tri_count * sizeof(bobc_v3));
            bobc_mesh_release(out);
            return val_none();
        }
        double tot = 0.0;
        for (uint32_t t = 0; t < sm->tri_count; ++t) {
            bobc_v3 a = v3(sm->vx[sm->i0[t]], sm->vy[sm->i0[t]], sm->vz[sm->i0[t]]);
            bobc_v3 b = v3(sm->vx[sm->i1[t]], sm->vy[sm->i1[t]], sm->vz[sm->i1[t]]);
            bobc_v3 c = v3(sm->vx[sm->i2[t]], sm->vy[sm->i2[t]], sm->vz[sm->i2[t]]);
            bobc_v3 cr = v3_cross(v3_sub(b, a), v3_sub(c, a));
            double area = 0.5 * v3_len(cr);
            bobc_v3 fn = (area > 1e-15) ? v3_mul(cr, 0.5 / area) : v3(0.0, 0.0, 1.0);
            fnorms[t] = fn;
            double cz = (a.z + b.z + c.z) * (1.0 / 3.0);
            double cx = (a.x + b.x + c.x) * (1.0 / 3.0);
            double cy = (a.y + b.y + c.y) * (1.0 / 3.0);
            if (area > 1e-15 && fn.z >= cos_slope &&
                cz >= min_z && cz <= max_z &&
                cx >= min_x && cx <= max_x &&
                cy >= min_y && cy <= max_y) {
                tot += area;
            }
            cdf[t] = tot;
        }
        bobc_instance_t *insts = (bobc_instance_t *)bobc_alloc(ev->ctx, (size_t)want * sizeof(bobc_instance_t));
        uint32_t placed = 0u;
        if (insts && tot > 1e-15) {
            uint64_t rng = ((uint64_t)seed * 6364136223846793005ULL) ^ 0x9E3779B97F4A7C15ULL;
            int max_tries = want * 48;
            double md2 = min_dist * min_dist;
            double ex2 = ex_r * ex_r;
            for (int tries = 0; tries < max_tries && (int)placed < want; ++tries) {
                rng = rng * 6364136223846793005ULL + 1442695040888963407ULL;
                double r0 = (double)((rng >> 11) & 0x1FFFFFFFFFFFFFULL) / (double)(1ULL << 53);
                rng = rng * 6364136223846793005ULL + 1442695040888963407ULL;
                double r1 = (double)((rng >> 11) & 0x1FFFFFFFFFFFFFULL) / (double)(1ULL << 53);
                rng = rng * 6364136223846793005ULL + 1442695040888963407ULL;
                double r2 = (double)((rng >> 11) & 0x1FFFFFFFFFFFFFULL) / (double)(1ULL << 53);
                rng = rng * 6364136223846793005ULL + 1442695040888963407ULL;
                double r3 = (double)((rng >> 11) & 0x1FFFFFFFFFFFFFULL) / (double)(1ULL << 53);
                rng = rng * 6364136223846793005ULL + 1442695040888963407ULL;
                double r4 = (double)((rng >> 11) & 0x1FFFFFFFFFFFFFULL) / (double)(1ULL << 53);
                rng = rng * 6364136223846793005ULL + 1442695040888963407ULL;
                double r5 = (double)((rng >> 11) & 0x1FFFFFFFFFFFFFULL) / (double)(1ULL << 53);

                double target = r0 * tot;
                uint32_t lo = 0, hi = sm->tri_count - 1u;
                while (lo < hi) {
                    uint32_t mid = lo + ((hi - lo) >> 1);
                    if (cdf[mid] < target) lo = mid + 1u; else hi = mid;
                }
                double sr1 = sqrt(r1);
                double bu = 1.0 - sr1, bv = sr1 * (1.0 - r2), bw = sr1 * r2;
                uint32_t i0 = sm->i0[lo], i1 = sm->i1[lo], i2 = sm->i2[lo];
                double px = bu * sm->vx[i0] + bv * sm->vx[i1] + bw * sm->vx[i2];
                double py = bu * sm->vy[i0] + bv * sm->vy[i1] + bw * sm->vy[i2];
                double pz = bu * sm->vz[i0] + bv * sm->vz[i1] + bw * sm->vz[i2];

                if (pz < min_z || pz > max_z || px < min_x || px > max_x || py < min_y || py > max_y) continue;
                if (ex_r > 0.0) {
                    double dx = px - ex_at.x, dy = py - ex_at.y;
                    if (dx * dx + dy * dy < ex2) continue;
                }
                if (min_dist > 0.0) {
                    bool clash = false;
                    for (uint32_t k = 0; k < placed; ++k) {
                        double dx = px - (double)insts[k].pos[0];
                        double dy = py - (double)insts[k].pos[1];
                        if (dx * dx + dy * dy < md2) { clash = true; break; }
                    }
                    if (clash) continue;
                }
                bobc_instance_t *in = &insts[placed++];
                in->pos[0] = (float)px;
                in->pos[1] = (float)py;
                in->pos[2] = (float)(pz - sink);
                double rx = (r4 * 2.0 - 1.0) * tilt_deg;
                double ry = (r5 * 2.0 - 1.0) * tilt_deg;
                if (align_n) {
                    bobc_v3 fn = fnorms[lo];
                    rx += atan2(fn.y, fn.z) * (180.0 / BOBC_PI);
                    ry += atan2(-fn.x, fn.z) * (180.0 / BOBC_PI);
                }
                double rz = yaw_rand ? (r3 * 360.0) : 0.0;
                in->rot_deg[0] = (float)rx;
                in->rot_deg[1] = (float)ry;
                in->rot_deg[2] = (float)rz;
                double sc = s_min + (s_max - s_min) * ((r3 + r4) * 0.5);
                double sz_m = sc * (0.92 + 0.16 * r5);
                in->scale[0] = (float)sc;
                in->scale[1] = (float)sc;
                in->scale[2] = (float)sz_m;
            }
        }
        bobc_free(ev->ctx, cdf, (size_t)sm->tri_count * sizeof(double));
        bobc_free(ev->ctx, fnorms, (size_t)sm->tri_count * sizeof(bobc_v3));
        if (out->instances) {
            bobc_free(ev->ctx, out->instances, (size_t)out->instance_count * sizeof(bobc_instance_t));
            out->instances = NULL;
            out->instance_count = 0u;
        }
        if (insts && placed > 0u) {
            if (placed < (uint32_t)want) {
                bobc_instance_t *shrunk = (bobc_instance_t *)bobc_alloc(ev->ctx, (size_t)placed * sizeof(bobc_instance_t));
                if (shrunk) {
                    memcpy(shrunk, insts, (size_t)placed * sizeof(bobc_instance_t));
                    bobc_free(ev->ctx, insts, (size_t)want * sizeof(bobc_instance_t));
                    insts = shrunk;
                }
            }
            out->instances = insts;
            out->instance_count = placed;
        } else if (insts) {
            bobc_free(ev->ctx, insts, (size_t)want * sizeof(bobc_instance_t));
        }
        out->content_hash = 0;
        return val_mesh(out);
    }
    if (strcmp(name, "gpu_instances") == 0) {
        const val_t *pv = arg_get(&eff, 0, NULL, NULL);
        const val_t *lv = arg_get(&eff, 1, "transforms", "list");
        if (!pv || pv->kind != VAL_MESH || !pv->u.mesh || !lv || lv->kind != VAL_LIST || lv->u.list.count == 0u) {
            return val_none();
        }
        const val_t *cbv = arg_kw(&eff, "center_base", NULL);
        bool center_base = cbv ? val_truthy(cbv) : false;
        bobc_mesh_t *out = bobc_mesh_clone(pv->u.mesh);
        if (!out) return val_none();
        if (center_base && out->vert_count > 0u) {
            bobc_mesh_update_bbox(out);
            double cx = 0.5 * (out->bbox_min[0] + out->bbox_max[0]);
            double cy = 0.5 * (out->bbox_min[1] + out->bbox_max[1]);
            double z0 = out->bbox_min[2];
            for (uint32_t v = 0; v < out->vert_count; ++v) {
                out->vx[v] -= cx;
                out->vy[v] -= cy;
                out->vz[v] -= z0;
            }
            out->bbox_valid = false;
            bobc_mesh_update_bbox(out);
        }
        uint32_t n = lv->u.list.count > 4096u ? 4096u : lv->u.list.count;
        bobc_instance_t *insts = (bobc_instance_t *)bobc_alloc(ev->ctx, (size_t)n * sizeof(bobc_instance_t));
        if (!insts) { bobc_mesh_release(out); return val_none(); }
        uint32_t placed = 0u;
        for (uint32_t k = 0; k < n; ++k) {
            const val_t *it = &lv->u.list.items[k];
            if (it->kind != VAL_LIST || it->u.list.count < 3u) continue;
            bobc_instance_t *in = &insts[placed++];
            in->pos[0] = in->pos[1] = in->pos[2] = 0.0f;
            in->rot_deg[0] = in->rot_deg[1] = in->rot_deg[2] = 0.0f;
            in->scale[0] = in->scale[1] = in->scale[2] = 1.0f;
            if (it->u.list.items[0].kind == VAL_LIST) {
                bobc_v3 p3 = v3(0.0, 0.0, 0.0), r3 = v3(0.0, 0.0, 0.0), s3 = v3(1.0, 1.0, 1.0);
                val_as_v3(&it->u.list.items[0], &p3);
                if (it->u.list.count >= 2u) val_as_v3(&it->u.list.items[1], &r3);
                if (it->u.list.count >= 3u) val_as_v3(&it->u.list.items[2], &s3);
                in->pos[0] = (float)p3.x; in->pos[1] = (float)p3.y; in->pos[2] = (float)p3.z;
                in->rot_deg[0] = (float)r3.x; in->rot_deg[1] = (float)r3.y; in->rot_deg[2] = (float)r3.z;
                in->scale[0] = (float)s3.x; in->scale[1] = (float)s3.y; in->scale[2] = (float)s3.z;
            } else {
                in->pos[0] = (float)val_as_num(&it->u.list.items[0], 0.0);
                in->pos[1] = (float)val_as_num(&it->u.list.items[1], 0.0);
                in->pos[2] = (float)val_as_num(&it->u.list.items[2], 0.0);
                if (it->u.list.count == 4u) {
                    in->rot_deg[2] = (float)val_as_num(&it->u.list.items[3], 0.0);
                } else if (it->u.list.count == 5u) {
                    in->rot_deg[2] = (float)val_as_num(&it->u.list.items[3], 0.0);
                    float sc = (float)val_as_num(&it->u.list.items[4], 1.0);
                    in->scale[0] = in->scale[1] = in->scale[2] = sc;
                } else if (it->u.list.count >= 6u) {
                    in->rot_deg[0] = (float)val_as_num(&it->u.list.items[3], 0.0);
                    in->rot_deg[1] = (float)val_as_num(&it->u.list.items[4], 0.0);
                    in->rot_deg[2] = (float)val_as_num(&it->u.list.items[5], 0.0);
                    if (it->u.list.count >= 9u) {
                        in->scale[0] = (float)val_as_num(&it->u.list.items[6], 1.0);
                        in->scale[1] = (float)val_as_num(&it->u.list.items[7], 1.0);
                        in->scale[2] = (float)val_as_num(&it->u.list.items[8], 1.0);
                    }
                }
            }
        }
        if (out->instances) {
            bobc_free(ev->ctx, out->instances, (size_t)out->instance_count * sizeof(bobc_instance_t));
            out->instances = NULL;
            out->instance_count = 0u;
        }
        if (placed > 0u) {
            if (placed < n) {
                bobc_instance_t *shrunk = (bobc_instance_t *)bobc_alloc(ev->ctx, (size_t)placed * sizeof(bobc_instance_t));
                if (shrunk) {
                    memcpy(shrunk, insts, (size_t)placed * sizeof(bobc_instance_t));
                    bobc_free(ev->ctx, insts, (size_t)n * sizeof(bobc_instance_t));
                    insts = shrunk;
                }
            }
            out->instances = insts;
            out->instance_count = placed;
        } else {
            bobc_free(ev->ctx, insts, (size_t)n * sizeof(bobc_instance_t));
        }
        out->content_hash = 0;
        return val_mesh(out);
    }
    if (strcmp(name, "repair") == 0) {
        const val_t *mv = arg_get(&eff, 0, NULL, NULL);
        if (!mv || mv->kind != VAL_MESH) return val_none();
        return val_mesh(bobc_op_repair(ev->ctx, mv->u.mesh, val_as_num(arg_kw(&eff, "weld_tol", NULL), 1e-7)));
    }
    if (strcmp(name, "deform") == 0) {
        const val_t *mv = arg_get(&eff, 0, NULL, NULL);
        if (!mv || mv->kind != VAL_MESH) return val_none();
        const val_t *kv = arg_get(&eff, 1, "kind", NULL);
        const char *kind = (kv && kv->kind == VAL_STR) ? kv->u.str : "twist";
        int ax = parse_axis_val(arg_kw(&eff, "axis", NULL), 2);
        double ang = val_as_num(arg_kw(&eff, "angle", NULL), 45.0);
        double fac = val_as_num(arg_kw(&eff, "factor", NULL), 0.5);
        double amt = val_as_num(arg_kw(&eff, "amount", NULL), 0.2);
        double sc  = val_as_num(arg_kw(&eff, "scale", NULL), 1.0);
        uint32_t seed = (uint32_t)val_as_num(arg_kw(&eff, "seed", NULL), 0.0);
        return val_mesh(bobc_op_deform(ev->ctx, mv->u.mesh, kind, ax, ang, fac, amt, sc, seed));
    }
    if (strcmp(name, "displace") == 0) {
        const val_t *mv = arg_get(&eff, 0, NULL, NULL);
        if (!mv || mv->kind != VAL_MESH || !mv->u.mesh) return val_none();
        double amp = val_as_num(arg_get(&eff, 1, "amp", "amount"), 0.05);
        double freq = val_as_num(arg_get(&eff, 2, "freq", "scale"), 3.0);
        uint32_t seed = (uint32_t)val_as_num(arg_kw(&eff, "seed", NULL), 1.0);
        return val_mesh(bobc_op_displace(ev->ctx, mv->u.mesh, amp, freq, seed));
    }
    if (strcmp(name, "slice") == 0) {
        const val_t *mv = arg_get(&eff, 0, NULL, NULL);
        if (!mv || mv->kind != VAL_MESH || !mv->u.mesh) return val_none();
        double z = val_as_num(arg_get(&eff, 1, "z", NULL), 0.0);
        return val_sketch(bobc_op_slice_sketch(ev->ctx, mv->u.mesh, z));
    }
    if (strcmp(name, "split_parts") == 0 || strcmp(name, "decompose") == 0) {
        const val_t *mv = arg_get(&eff, 0, NULL, NULL);
        if (!mv || mv->kind != VAL_MESH || !mv->u.mesh) return val_none();
        bobc_mesh_t **parts = NULL;
        uint32_t count = 0;
        if (!bobc_op_split_components(ev->ctx, mv->u.mesh, &parts, &count)) return val_none();
        val_t lst; memset(&lst, 0, sizeof(lst)); lst.kind = VAL_LIST;
        for (uint32_t i = 0; i < count; ++i) {
            if (parts[i]) val_list_push(ev->ctx, &lst, val_mesh(parts[i]));
        }
        if (parts) bobc_free(ev->ctx, parts, (size_t)count * sizeof(bobc_mesh_t *));
        return lst;
    }
    if (strcmp(name, "voronoi_fracture") == 0 || strcmp(name, "fracture") == 0) {
        const val_t *mv = arg_get(&eff, 0, NULL, NULL);
        if (!mv || mv->kind != VAL_MESH || !mv->u.mesh) return val_none();
        int cells = (int)val_as_num(arg_get(&eff, 1, "cells", "n"), 12.0);
        uint32_t seed = (uint32_t)val_as_num(arg_kw(&eff, "seed", NULL), 0.0);
        double gap = val_as_num(arg_kw(&eff, "gap", NULL), 0.004);
        double explode = val_as_num(arg_kw(&eff, "explode", NULL), 0.0);
        bobc_mesh_t **shards = NULL;
        uint32_t count = 0;
        if (!bobc_op_voronoi_fracture(ev->ctx, mv->u.mesh, cells, seed, gap, explode, &shards, &count)) {
            return val_none();
        }
        val_t lst; memset(&lst, 0, sizeof(lst)); lst.kind = VAL_LIST;
        for (uint32_t i = 0; i < count; ++i) {
            if (shards[i]) val_list_push(ev->ctx, &lst, val_mesh(shards[i]));
        }
        if (shards) bobc_free(ev->ctx, shards, (size_t)count * sizeof(bobc_mesh_t *));
        return lst;
    }
    if (strcmp(name, "wireframe_solid") == 0 || strcmp(name, "wireframe") == 0) {
        const val_t *mv = arg_get(&eff, 0, NULL, NULL);
        if (!mv || mv->kind != VAL_MESH || !mv->u.mesh) return val_none();
        double r = val_as_num(arg_get(&eff, 1, "r", "radius"), 0.02);
        int segs = (int)val_as_num(arg_kw(&eff, "segs", NULL), 8.0);
        const val_t *dv = arg_kw(&eff, "diagonals", "all_edges");
        bool keep_diag = dv ? val_truthy(dv) : false;
        return val_mesh(bobc_op_wireframe_solid(ev->ctx, mv->u.mesh, r, segs, keep_diag));
    }
    if (strcmp(name, "array_curve") == 0) {
        const val_t *mv = arg_get(&eff, 0, NULL, NULL);
        const val_t *pv = arg_get(&eff, 1, "path", "curve");
        if (!mv || mv->kind != VAL_MESH || !mv->u.mesh || !pv || pv->kind != VAL_LIST || pv->u.list.count < 2) {
            return val_none();
        }
        uint32_t pn = pv->u.list.count;
        bobc_v3 *pts = (bobc_v3 *)bobc_alloc(ev->ctx, (size_t)pn * sizeof(bobc_v3));
        if (!pts) return val_none();
        uint32_t vn = 0;
        for (uint32_t i = 0; i < pn; ++i) {
            bobc_v3 p;
            if (val_as_v3(&pv->u.list.items[i], &p)) pts[vn++] = p;
        }
        int count = (int)val_as_num(arg_get(&eff, 2, "count", "n"), 8.0);
        const val_t *av = arg_kw(&eff, "align", NULL);
        bool align = av ? val_truthy(av) : true;
        double sc_end = val_as_num(arg_kw(&eff, "scale_end", NULL), 1.0);
        double twist = val_as_num(arg_kw(&eff, "twist", "twist_deg"), 0.0);
        bobc_mesh_t *res = (vn >= 2)
            ? bobc_op_array_curve(ev->ctx, mv->u.mesh, pts, vn, count, align, sc_end, twist)
            : NULL;
        bobc_free(ev->ctx, pts, (size_t)pn * sizeof(bobc_v3));
        return val_mesh(res);
    }
    if (strcmp(name, "screw") == 0) {
        const val_t *pv = arg_get(&eff, 0, "profile", NULL);
        if (!pv) return val_none();
        double turns = val_as_num(arg_get(&eff, 1, "turns", NULL), 2.0);
        double pitch = val_as_num(arg_get(&eff, 2, "pitch", NULL), 0.5);
        int segs = (int)val_as_num(arg_kw(&eff, "segs", NULL), 32.0);
        double sc_end = val_as_num(arg_kw(&eff, "scale_end", NULL), 1.0);
        bobc_mesh_t *res = NULL;
        if (pv->kind == VAL_SKETCH && pv->u.sketch && pv->u.sketch->loop_count > 0 && pv->u.sketch->loops[0].count >= 3) {
            res = bobc_prim_screw(ev->ctx, pv->u.sketch->loops[0].pts, pv->u.sketch->loops[0].count, turns, pitch, segs, sc_end);
        } else if (pv->kind == VAL_LIST && pv->u.list.count >= 3) {
            uint32_t pn = pv->u.list.count;
            bobc_v2 *pts = (bobc_v2 *)bobc_alloc(ev->ctx, (size_t)pn * sizeof(bobc_v2));
            if (pts) {
                uint32_t vn = 0;
                for (uint32_t i = 0; i < pn; ++i) {
                    const val_t *it = &pv->u.list.items[i];
                    if (it->kind == VAL_LIST && it->u.list.count >= 2) {
                        pts[vn++] = (bobc_v2){ val_as_num(&it->u.list.items[0], 0.0), val_as_num(&it->u.list.items[1], 0.0) };
                    }
                }
                if (vn >= 3) res = bobc_prim_screw(ev->ctx, pts, vn, turns, pitch, segs, sc_end);
                bobc_free(ev->ctx, pts, (size_t)pn * sizeof(bobc_v2));
            }
        }
        return apply_placement(ev, res, &eff);
    }
    if (strcmp(name, "tree") == 0) {
        double h = val_as_num(arg_get(&eff, 0, "height", "h"), 4.0);
        uint32_t seed = (uint32_t)val_as_num(arg_kw(&eff, "seed", NULL), 1.0);
        int depth = (int)val_as_num(arg_kw(&eff, "depth", NULL), 3.0);
        double spread = val_as_num(arg_kw(&eff, "spread", NULL), 0.65);
        double lsc = val_as_num(arg_kw(&eff, "leaf_scale", NULL), 0.36);
        double tr = val_as_num(arg_kw(&eff, "trunk_r", NULL), 0.0);
        const val_t *spv = arg_kw(&eff, "split", NULL);
        bool do_split = spv ? val_truthy(spv) : false;
        const val_t *ptv = arg_kw(&eff, "part", NULL);
        const char *part_s = (ptv && ptv->kind == VAL_STR && ptv->u.str) ? ptv->u.str : "all";
        bobc_mesh_t *trunk = NULL, *canopy = NULL;
        if (!bobc_prim_tree(ev->ctx, h, seed, depth, spread, lsc, tr, &trunk, &canopy)) return val_none();
        if (do_split) {
            val_t lst; memset(&lst, 0, sizeof(lst)); lst.kind = VAL_LIST;
            val_list_push(ev->ctx, &lst, apply_placement(ev, trunk, &eff));
            val_list_push(ev->ctx, &lst, apply_placement(ev, canopy, &eff));
            return lst;
        }
        if (strcmp(part_s, "trunk") == 0) {
            bobc_mesh_release(canopy);
            return apply_placement(ev, trunk, &eff);
        }
        if (strcmp(part_s, "canopy") == 0 || strcmp(part_s, "leaves") == 0) {
            bobc_mesh_release(trunk);
            return apply_placement(ev, canopy, &eff);
        }
        bobc_mesh_t *pair[2] = { trunk, canopy };
        bobc_mesh_t *joined = bobc_op_join(ev->ctx, pair, 2u);
        bobc_mesh_release(trunk);
        bobc_mesh_release(canopy);
        return apply_placement(ev, joined, &eff);
    }
    if (strcmp(name, "stairs") == 0) {
        double w = val_as_num(arg_get(&eff, 0, "width", "w"), 1.2);
        double h = val_as_num(arg_get(&eff, 1, "height", "h"), 3.0);
        int steps = (int)val_as_num(arg_get(&eff, 2, "steps", "n"), 14.0);
        const val_t *stv = arg_kw(&eff, "style", NULL);
        int style = 0;
        if (stv && stv->kind == VAL_STR && stv->u.str) {
            if (strcmp(stv->u.str, "spiral") == 0) style = 1;
            else if (strcmp(stv->u.str, "L") == 0 || strcmp(stv->u.str, "l") == 0) style = 2;
        }
        const val_t *rv = arg_kw(&eff, "rail", "railing");
        bool rail = rv ? val_truthy(rv) : true;
        double ir = val_as_num(arg_kw(&eff, "inner_r", NULL), 0.22);
        return apply_placement(ev, bobc_prim_stairs(ev->ctx, w, h, steps, style, rail, ir), &eff);
    }
    if (strcmp(name, "window_frame") == 0) {
        double w = val_as_num(arg_get(&eff, 0, "w", "width"), 1.2);
        double h = val_as_num(arg_get(&eff, 1, "h", "height"), 1.5);
        double d = val_as_num(arg_get(&eff, 2, "depth", "d"), 0.14);
        int mx = (int)val_as_num(arg_kw(&eff, "mullions_x", "mx"), 2.0);
        int my = (int)val_as_num(arg_kw(&eff, "mullions_y", "my"), 2.0);
        const val_t *slv = arg_kw(&eff, "sill", NULL);
        bool sill = slv ? val_truthy(slv) : true;
        const val_t *spv = arg_kw(&eff, "split", NULL);
        bool do_split = spv ? val_truthy(spv) : false;
        const val_t *ptv = arg_kw(&eff, "part", NULL);
        const char *part_s = (ptv && ptv->kind == VAL_STR && ptv->u.str) ? ptv->u.str : "all";
        bobc_mesh_t *fr = NULL, *gl = NULL;
        if (!bobc_prim_window_frame(ev->ctx, w, h, d, mx, my, sill, &fr, &gl)) return val_none();
        if (do_split) {
            val_t lst; memset(&lst, 0, sizeof(lst)); lst.kind = VAL_LIST;
            val_list_push(ev->ctx, &lst, apply_placement(ev, fr, &eff));
            val_list_push(ev->ctx, &lst, apply_placement(ev, gl, &eff));
            return lst;
        }
        if (strcmp(part_s, "glass") == 0) { bobc_mesh_release(fr); return apply_placement(ev, gl, &eff); }
        if (strcmp(part_s, "frame") == 0) { bobc_mesh_release(gl); return apply_placement(ev, fr, &eff); }
        bobc_mesh_t *pair[2] = { fr, gl };
        bobc_mesh_t *joined = bobc_op_join(ev->ctx, pair, 2u);
        bobc_mesh_release(fr);
        bobc_mesh_release(gl);
        return apply_placement(ev, joined, &eff);
    }
    if (strcmp(name, "door_frame") == 0) {
        double w = val_as_num(arg_get(&eff, 0, "w", "width"), 0.95);
        double h = val_as_num(arg_get(&eff, 1, "h", "height"), 2.1);
        double d = val_as_num(arg_get(&eff, 2, "depth", "d"), 0.14);
        double odeg = val_as_num(arg_kw(&eff, "open_deg", "open"), 0.0);
        int panels = (int)val_as_num(arg_kw(&eff, "panels", NULL), 2.0);
        const val_t *spv = arg_kw(&eff, "split", NULL);
        bool do_split = spv ? val_truthy(spv) : false;
        const val_t *ptv = arg_kw(&eff, "part", NULL);
        const char *part_s = (ptv && ptv->kind == VAL_STR && ptv->u.str) ? ptv->u.str : "all";
        bobc_mesh_t *fr = NULL, *lf = NULL, *hd = NULL;
        if (!bobc_prim_door_frame(ev->ctx, w, h, d, odeg, panels, &fr, &lf, &hd)) return val_none();
        if (do_split) {
            val_t lst; memset(&lst, 0, sizeof(lst)); lst.kind = VAL_LIST;
            val_list_push(ev->ctx, &lst, apply_placement(ev, fr, &eff));
            val_list_push(ev->ctx, &lst, apply_placement(ev, lf, &eff));
            val_list_push(ev->ctx, &lst, apply_placement(ev, hd, &eff));
            return lst;
        }
        if (strcmp(part_s, "frame") == 0) { bobc_mesh_release(lf); bobc_mesh_release(hd); return apply_placement(ev, fr, &eff); }
        if (strcmp(part_s, "leaf") == 0) { bobc_mesh_release(fr); bobc_mesh_release(hd); return apply_placement(ev, lf, &eff); }
        if (strcmp(part_s, "handle") == 0) { bobc_mesh_release(fr); bobc_mesh_release(lf); return apply_placement(ev, hd, &eff); }
        bobc_mesh_t *tri[3] = { fr, lf, hd };
        bobc_mesh_t *joined = bobc_op_join(ev->ctx, tri, 3u);
        bobc_mesh_release(fr);
        bobc_mesh_release(lf);
        bobc_mesh_release(hd);
        return apply_placement(ev, joined, &eff);
    }
    if (strcmp(name, "smooth") == 0 || strcmp(name, "flat") == 0) {
        const val_t *mv = arg_get(&eff, 0, NULL, NULL);
        bobc_mesh_t *c = NULL;
        if (mv && mv->kind == VAL_MESH && mv->u.mesh) {
            c = bobc_mesh_clone(mv->u.mesh);
        } else if (mv && mv->kind == VAL_LIST) {
            bobc_mesh_t **arr = NULL; uint32_t ac = 0, acap = 0;
            collect_meshes(ev->ctx, mv, NULL, &arr, &ac, &acap);
            if (ac == 1u) c = bobc_mesh_clone(arr[0]);
            else if (ac > 1u) c = bobc_op_join(ev->ctx, arr, ac);
            for (uint32_t i = 0; i < ac; ++i) bobc_mesh_release(arr[i]);
            if (arr) bobc_free(ev->ctx, arr, (size_t)acap * sizeof(bobc_mesh_t *));
        }
        if (!c) return val_none();
        c->smooth_shading = (strcmp(name, "smooth") == 0);
        c->smooth_angle_deg = val_as_num(arg_get(&eff, 1, "angle", NULL), 35.0);
        return val_mesh(c);
    }

    /* ==================== MATERIALS, VARIANTS, FUR, GROUPS, PIVOT ==================== */
    if (strcmp(name, "mat") == 0 || strcmp(name, "material") == 0 || strcmp(name, "color") == 0 ||
        strcmp(name, "mat_variant") == 0 || strcmp(name, "variant") == 0) {
        bool is_variant = (strcmp(name, "mat_variant") == 0 || strcmp(name, "variant") == 0);
        const val_t *mv = arg_get(&eff, 0, NULL, NULL);
        bobc_mesh_t *c = NULL;
        if (mv && mv->kind == VAL_MESH && mv->u.mesh) {
            c = bobc_mesh_clone(mv->u.mesh);
        } else if (mv && mv->kind == VAL_LIST) {
            bobc_mesh_t **arr = NULL; uint32_t ac = 0, acap = 0;
            collect_meshes(ev->ctx, mv, NULL, &arr, &ac, &acap);
            if (ac == 1u) c = bobc_mesh_clone(arr[0]);
            else if (ac > 1u) c = bobc_op_join(ev->ctx, arr, ac);
            for (uint32_t i = 0; i < ac; ++i) bobc_mesh_release(arr[i]);
            if (arr) bobc_free(ev->ctx, arr, (size_t)acap * sizeof(bobc_mesh_t *));
        }
        if (!c) return val_none();
        if (strcmp(name, "color") == 0) {
            c->mat.color[0] = (float)val_as_num(arg_get(&eff, 1, NULL, NULL), 0.7);
            c->mat.color[1] = (float)val_as_num(arg_get(&eff, 2, NULL, NULL), 0.7);
            c->mat.color[2] = (float)val_as_num(arg_get(&eff, 3, NULL, NULL), 0.7);
            c->mat.color[3] = (float)val_as_num(arg_get(&eff, 4, NULL, NULL), 1.0);
            c->mat.is_set = true;
            return val_mesh(c);
        }
        bobc_material_t *dm = &c->mat;
        if (is_variant) {
            const val_t *vn = arg_get(&eff, 1, "variant", "name");
            if (!vn || vn->kind != VAL_STR || !vn->u.str || !vn->u.str[0]) {
                return val_mesh(c);
            }
            int32_t found_vi = -1;
            for (uint32_t vi = 0; vi < c->mat_variant_count; ++vi) {
                if (strcmp(c->mat_variants[vi].name, vn->u.str) == 0) {
                    found_vi = (int32_t)vi;
                    break;
                }
            }
            if (found_vi < 0) {
                if (c->mat_variant_count >= BOBC_MAX_MAT_VARIANTS) return val_mesh(c);
                bobc_mat_variant_t *nv = (bobc_mat_variant_t *)bobc_realloc(
                    ev->ctx, c->mat_variants,
                    (size_t)c->mat_variant_count * sizeof(bobc_mat_variant_t),
                    (size_t)(c->mat_variant_count + 1u) * sizeof(bobc_mat_variant_t));
                if (!nv) return val_mesh(c);
                c->mat_variants = nv;
                found_vi = (int32_t)c->mat_variant_count++;
                memset(&c->mat_variants[found_vi], 0, sizeof(bobc_mat_variant_t));
                snprintf(c->mat_variants[found_vi].name, sizeof(c->mat_variants[found_vi].name), "%s", vn->u.str);
                c->mat_variants[found_vi].mat = c->mat;
            }
            dm = &c->mat_variants[found_vi].mat;
            const val_t *pv = arg_get(&eff, 2, "preset", NULL);
            if (pv && pv->kind == VAL_STR) bobc_material_apply_preset(dm, pv->u.str);
            else if (vn->u.str[0]) snprintf(dm->name, sizeof(dm->name), "%s", vn->u.str);
        } else {
            const val_t *pv = arg_get(&eff, 1, "name", NULL);
            if (pv && pv->kind == VAL_STR) bobc_material_apply_preset(dm, pv->u.str);
        }
        float col4[4];
        if (parse_color_val(arg_kw(&eff, "color", NULL), col4)) {
            for (int k = 0; k < 4; ++k) dm->color[k] = col4[k];
            dm->is_set = true;
        }
        if (parse_color_val(arg_kw(&eff, "color2", NULL), col4)) {
            for (int k = 0; k < 4; ++k) dm->color2[k] = col4[k];
        }
        const val_t *emv = arg_kw(&eff, "emissive", NULL);
        if (emv) {
            if (emv->kind == VAL_NUM) {
                dm->emission = (float)emv->u.num;
                dm->emissive[0] = dm->color[0];
                dm->emissive[1] = dm->color[1];
                dm->emissive[2] = dm->color[2];
            } else if (parse_color_val(emv, col4)) {
                for (int k = 0; k < 3; ++k) dm->emissive[k] = col4[k];
                if (dm->emission <= 0.0f) dm->emission = 4.0f;
            }
        }
        const val_t *kv;
        if ((kv = arg_kw(&eff, "metallic", "metal")))  dm->metallic = (float)val_as_num(kv, 0.0);
        if ((kv = arg_kw(&eff, "roughness", "rough"))) dm->roughness = (float)val_as_num(kv, 0.4);
        if ((kv = arg_kw(&eff, "transmission", NULL))) dm->transmission = (float)val_as_num(kv, 0.0);
        if ((kv = arg_kw(&eff, "ior", NULL)))          dm->ior = (float)val_as_num(kv, 1.5);
        if ((kv = arg_kw(&eff, "thickness", NULL)))    dm->thickness = (float)val_as_num(kv, 0.0);
        if ((kv = arg_kw(&eff, "atten_dist", "attenuation_distance"))) dm->atten_dist = (float)val_as_num(kv, 0.0);
        if (parse_color_val(arg_kw(&eff, "atten_color", "attenuation_color"), col4)) {
            for (int k = 0; k < 3; ++k) dm->atten_color[k] = col4[k];
            if (dm->thickness <= 0.0f) dm->thickness = 0.02f;
            if (dm->atten_dist <= 0.0f) dm->atten_dist = 0.08f;
        }
        if ((kv = arg_kw(&eff, "iridescence", "irid"))) dm->iridescence = (float)val_as_num(kv, 0.0);
        if ((kv = arg_kw(&eff, "irid_ior", NULL)))      dm->irid_ior = (float)val_as_num(kv, 1.3);
        if ((kv = arg_kw(&eff, "irid_thickness", "irid_nm"))) dm->irid_thickness = (float)val_as_num(kv, 380.0);
        if ((kv = arg_kw(&eff, "dispersion", "abbe"))) {
            double dv = val_as_num(kv, 0.0);
            dm->dispersion = (float)(dv > 0.0 ? dv : 0.0);
        }
        if ((kv = arg_kw(&eff, "spec_factor", "specular"))) {
            dm->spec_factor = (float)bobc_clamp(val_as_num(kv, 1.0), 0.0, 1.0);
        }
        if (parse_color_val(arg_kw(&eff, "spec_color", "specular_color"), col4)) {
            for (int k = 0; k < 3; ++k) dm->spec_color[k] = col4[k];
        }
        if ((kv = arg_kw(&eff, "diffuse_trans", "diffuse_transmission"))) dm->diffuse_trans = (float)bobc_clamp(val_as_num(kv, 0.0), 0.0, 1.0);
        if ((kv = arg_kw(&eff, "translucency", NULL))) dm->diffuse_trans = (float)bobc_clamp(val_as_num(kv, 0.0), 0.0, 1.0);
        if (parse_color_val(arg_kw(&eff, "diffuse_trans_color", "translucency_color"), col4)) {
            for (int k = 0; k < 3; ++k) dm->diffuse_trans_color[k] = col4[k];
            dm->has_diffuse_trans_color = true;
            if (dm->diffuse_trans <= 0.0f) dm->diffuse_trans = 0.65f;
        }
        if ((kv = arg_kw(&eff, "unlit", "shadeless"))) {
            dm->unlit = val_truthy(kv);
        }
        if ((kv = arg_kw(&eff, "uv_scale", "tex_scale"))) {
            if (kv->kind == VAL_LIST && kv->u.list.count >= 2u) {
                dm->uv_scale[0] = (float)val_as_num(&kv->u.list.items[0], 1.0);
                dm->uv_scale[1] = (float)val_as_num(&kv->u.list.items[1], 1.0);
            } else {
                float s = (float)val_as_num(kv, 1.0);
                dm->uv_scale[0] = s;
                dm->uv_scale[1] = s;
            }
        }
        if ((kv = arg_kw(&eff, "uv_offset", "tex_offset"))) {
            if (kv->kind == VAL_LIST && kv->u.list.count >= 2u) {
                dm->uv_offset[0] = (float)val_as_num(&kv->u.list.items[0], 0.0);
                dm->uv_offset[1] = (float)val_as_num(&kv->u.list.items[1], 0.0);
            }
        }
        if ((kv = arg_kw(&eff, "uv_rot", "uv_rotation"))) {
            dm->uv_rot_deg = (float)val_as_num(kv, 0.0);
        }
        if ((kv = arg_kw(&eff, "clearcoat", NULL)))    dm->clearcoat = (float)val_as_num(kv, 0.0);
        if ((kv = arg_kw(&eff, "clearcoat_roughness", "cc_roughness"))) dm->clearcoat_roughness = (float)bobc_clamp(val_as_num(kv, 0.05), 0.0, 1.0);
        if ((kv = arg_kw(&eff, "sheen", NULL)))        dm->sheen = (float)val_as_num(kv, 0.0);
        if ((kv = arg_kw(&eff, "sheen_roughness", NULL))) dm->sheen_roughness = (float)bobc_clamp(val_as_num(kv, 0.45), 0.0, 1.0);
        if (parse_color_val(arg_kw(&eff, "sheen_color", NULL), col4)) {
            for (int k = 0; k < 3; ++k) dm->sheen_color[k] = col4[k];
            dm->has_sheen_color = true;
            if (dm->sheen <= 0.0f) dm->sheen = 1.0f;
        }
        if ((kv = arg_kw(&eff, "aniso", "anisotropy"))) dm->aniso = (float)val_as_num(kv, 0.0);
        if ((kv = arg_kw(&eff, "aniso_rot", "anisotropy_rotation"))) dm->aniso_rot_deg = (float)val_as_num(kv, 0.0);
        if ((kv = arg_kw(&eff, "wear", NULL)))         dm->wear = (float)val_as_num(kv, 0.0);
        if ((kv = arg_kw(&eff, "dirt", NULL)))         dm->dirt = (float)val_as_num(kv, 0.0);
        if ((kv = arg_kw(&eff, "grime", NULL)))        dm->grime = (float)val_as_num(kv, 0.0);
        if ((kv = arg_kw(&eff, "subsurface", NULL)))   dm->subsurface = (float)val_as_num(kv, 0.0);
        if ((kv = arg_kw(&eff, "emission", NULL))) {
            dm->emission = (float)val_as_num(kv, 0.0);
            if (dm->emission > 0.0f &&
                dm->emissive[0] == 0.0f && dm->emissive[1] == 0.0f && dm->emissive[2] == 0.0f) {
                dm->emissive[0] = dm->color[0];
                dm->emissive[1] = dm->color[1];
                dm->emissive[2] = dm->color[2];
            }
        }
        if ((kv = arg_kw(&eff, "alpha", NULL)))        dm->color[3] = (float)val_as_num(kv, 1.0);
        if ((kv = arg_kw(&eff, "scale", NULL)))        dm->scale = (float)val_as_num(kv, 1.0);
        if ((kv = arg_kw(&eff, "texture", "tex")) && kv->kind == VAL_STR && kv->u.str && kv->u.str[0]) {
            if (!ev->ctx->has_assets) {
                eval_fail(ev, BOBC_ERR_IO, line, col, "mat(texture=...) blocked: no asset loader configured", kv->u.str);
            } else {
                uint8_t *raw = NULL; size_t rlen = 0;
                if (ev->ctx->assets.load(ev->ctx->assets.user_data, kv->u.str, &raw, &rlen) == BOBC_OK && raw) {
                    bobc_texture_t *t = bobc_texture_decode_bytes(ev->ctx, raw, rlen);
                    if (ev->ctx->assets.release) ev->ctx->assets.release(ev->ctx->assets.user_data, raw, rlen);
                    if (t) {
                        dm->tex = t;
                        if (!arg_kw(&eff, "color", NULL)) {
                            dm->color[0] = dm->color[1] = dm->color[2] = 1.0f;
                        }
                    } else {
                        eval_fail(ev, BOBC_ERR_IO, line, col, "failed to decode texture image (PNG/PPM/BMP)", kv->u.str);
                    }
                } else {
                    eval_fail(ev, BOBC_ERR_IO, line, col, "failed to load texture image", kv->u.str);
                }
            }
        }
        if ((kv = arg_kw(&eff, "bump_strength", NULL))) {
            dm->bump = (float)val_as_num(kv, 0.25);
        }
        if ((kv = arg_kw(&eff, "bump", "normal_map"))) {
            if (kv->kind == VAL_STR && kv->u.str && kv->u.str[0]) {
                if (!ev->ctx->has_assets) {
                    eval_fail(ev, BOBC_ERR_IO, line, col, "mat(bump=...) blocked: no asset loader configured", kv->u.str);
                } else {
                    uint8_t *raw = NULL; size_t rlen = 0;
                    if (ev->ctx->assets.load(ev->ctx->assets.user_data, kv->u.str, &raw, &rlen) == BOBC_OK && raw) {
                        bobc_texture_t *bt = bobc_texture_decode_bytes(ev->ctx, raw, rlen);
                        if (ev->ctx->assets.release) ev->ctx->assets.release(ev->ctx->assets.user_data, raw, rlen);
                        if (bt) {
                            dm->bump_tex = bt;
                            if (dm->bump <= 0.0f) dm->bump = 0.25f;
                        } else {
                            eval_fail(ev, BOBC_ERR_IO, line, col, "failed to decode bump map image", kv->u.str);
                        }
                    } else {
                        eval_fail(ev, BOBC_ERR_IO, line, col, "failed to load bump map image", kv->u.str);
                    }
                }
            } else if (kv->kind == VAL_NUM || kv->kind == VAL_BOOL) {
                double bv = (kv->kind == VAL_BOOL) ? (val_truthy(kv) ? 0.25 : 0.0) : kv->u.num;
                dm->bump = (float)bv;
                if (bv > 0.0 && dm->tex && !dm->bump_tex) dm->bump_tex = dm->tex;
            }
        }
        if ((kv = arg_kw(&eff, "shader", NULL)) && kv->kind == VAL_STR) {
            if (strcmp(kv->u.str, "checker") == 0) dm->shader = BOBC_SHADER_CHECKER;
            else if (strcmp(kv->u.str, "noise") == 0) dm->shader = BOBC_SHADER_NOISE;
            else if (strcmp(kv->u.str, "marble") == 0) dm->shader = BOBC_SHADER_MARBLE;
            else if (strcmp(kv->u.str, "wood") == 0) dm->shader = BOBC_SHADER_WOOD;
            else if (strcmp(kv->u.str, "brick") == 0) dm->shader = BOBC_SHADER_BRICK;
            else if (strcmp(kv->u.str, "stripes") == 0) dm->shader = BOBC_SHADER_STRIPES;
            else if (strcmp(kv->u.str, "wave") == 0) dm->shader = BOBC_SHADER_WAVE;
            else if (strcmp(kv->u.str, "windows") == 0) dm->shader = BOBC_SHADER_WINDOWS;
            else if (strcmp(kv->u.str, "ripple") == 0) dm->shader = BOBC_SHADER_RIPPLE;
            else if (strcmp(kv->u.str, "gradient") == 0) dm->shader = BOBC_SHADER_GRADIENT;
            else if (strcmp(kv->u.str, "voronoi") == 0) dm->shader = BOBC_SHADER_VORONOI;
        }
        dm->is_set = true;
        return val_mesh(c);
    }
    if (strcmp(name, "fur") == 0) {
        const val_t *mv = arg_get(&eff, 0, NULL, NULL);
        if (!mv || mv->kind != VAL_MESH) return val_none();
        bobc_mesh_t *c = bobc_mesh_clone(mv->u.mesh);
        if (c) {
            c->mat.has_fur = true;
            c->mat.fur_length = (float)val_as_num(arg_kw(&eff, "length", NULL), 0.04);
            c->mat.fur_density = (float)val_as_num(arg_kw(&eff, "density", NULL), 1.0);
        }
        return val_mesh(c);
    }
    if (strcmp(name, "group") == 0) {
        const val_t *a0 = arg_get(&eff, 0, NULL, NULL);
        if (a0 && a0->kind == VAL_MESH) {
            bobc_mesh_t *c = bobc_mesh_clone(a0->u.mesh);
            const val_t *gv = arg_get(&eff, 1, NULL, NULL);
            if (c && gv && gv->kind == VAL_STR) snprintf(c->group_path, sizeof(c->group_path), "%s", gv->u.str);
            return val_mesh(c);
        }
        return val_none();
    }
    if (strcmp(name, "pivot") == 0) {
        const val_t *a0 = arg_get(&eff, 0, NULL, NULL);
        if (a0 && a0->kind == VAL_MESH) {
            bobc_mesh_t *c = bobc_mesh_clone(a0->u.mesh);
            const val_t *pv = arg_get(&eff, 1, "at", NULL);
            if (c && pv) {
                bobc_v3 pt;
                if (pv->kind == VAL_STR) {
                    c->has_custom_pivot = false;
                    if (strcmp(pv->u.str, "center") == 0) c->pivot_mode = BOBC_PIVOT_CENTER;
                    else if (strcmp(pv->u.str, "base") == 0) c->pivot_mode = BOBC_PIVOT_BASE;
                    else c->pivot_mode = BOBC_PIVOT_ORIGIN;
                } else if (val_as_v3(pv, &pt)) {
                    c->has_custom_pivot = true;
                    c->custom_pivot[0] = pt.x; c->custom_pivot[1] = pt.y; c->custom_pivot[2] = pt.z;
                } else if (eff.npos >= 4) {
                    c->has_custom_pivot = true;
                    c->custom_pivot[0] = val_as_num(&eff.pos[1], 0.0);
                    c->custom_pivot[1] = val_as_num(&eff.pos[2], 0.0);
                    c->custom_pivot[2] = val_as_num(&eff.pos[3], 0.0);
                }
            }
            return val_mesh(c);
        }
        if (a0 && a0->kind == VAL_STR) {
            if (strcmp(a0->u.str, "center") == 0) ev->scene->pivot = BOBC_PIVOT_CENTER;
            else if (strcmp(a0->u.str, "base") == 0) ev->scene->pivot = BOBC_PIVOT_BASE;
            else ev->scene->pivot = BOBC_PIVOT_ORIGIN;
        }
        return val_none();
    }
    if (strcmp(name, "parent") == 0) {
        const val_t *a0 = arg_get(&eff, 0, NULL, NULL);
        if (a0 && a0->kind == VAL_MESH && a0->u.mesh) {
            bobc_mesh_t *c = bobc_mesh_clone(a0->u.mesh);
            const val_t *pn = arg_get(&eff, 1, "name", "to");
            if (c && pn && pn->kind == VAL_STR && pn->u.str) {
                snprintf(c->node_parent, sizeof(c->node_parent), "%s", pn->u.str);
            }
            return val_mesh(c);
        }
        return val_none();
    }
    if (strcmp(name, "node_rot") == 0) {
        const val_t *a0 = arg_get(&eff, 0, NULL, NULL);
        if (a0 && a0->kind == VAL_MESH && a0->u.mesh) {
            bobc_mesh_t *c = bobc_mesh_clone(a0->u.mesh);
            if (c) {
                bobc_v3 rv = v3(0, 0, 0);
                const val_t *a1 = arg_get(&eff, 1, "rot", NULL);
                if (a1 && val_as_v3(a1, &rv)) {
                    c->node_rot_deg[0] = rv.x; c->node_rot_deg[1] = rv.y; c->node_rot_deg[2] = rv.z;
                } else {
                    c->node_rot_deg[0] = val_as_num(arg_get(&eff, 1, "rx", "x"), 0.0);
                    c->node_rot_deg[1] = val_as_num(arg_get(&eff, 2, "ry", "y"), 0.0);
                    c->node_rot_deg[2] = val_as_num(arg_get(&eff, 3, "rz", "z"), 0.0);
                }
            }
            return val_mesh(c);
        }
        return val_none();
    }
    if (strcmp(name, "anchor") == 0) {
        bobc_mesh_t *m = bobc_mesh_new(ev->ctx, 0u, 0u);
        if (!m) return val_none();
        m->is_anchor = true;
        m->has_custom_pivot = true;
        bobc_v3 pt = v3(0, 0, 0);
        const val_t *atv = arg_get(&eff, 0, "at", "pos");
        if (atv && val_as_v3(atv, &pt)) {
            m->custom_pivot[0] = pt.x; m->custom_pivot[1] = pt.y; m->custom_pivot[2] = pt.z;
        } else if (eff.npos >= 3) {
            m->custom_pivot[0] = val_as_num(&eff.pos[0], 0.0);
            m->custom_pivot[1] = val_as_num(&eff.pos[1], 0.0);
            m->custom_pivot[2] = val_as_num(&eff.pos[2], 0.0);
        }
        const val_t *pn = arg_kw(&eff, "parent", NULL);
        if (pn && pn->kind == VAL_STR && pn->u.str) {
            snprintf(m->node_parent, sizeof(m->node_parent), "%s", pn->u.str);
        }
        bobc_v3 rv = v3(0, 0, 0);
        const val_t *rotv = arg_kw(&eff, "rot", "rotate");
        if (rotv && val_as_v3(rotv, &rv)) {
            m->node_rot_deg[0] = rv.x; m->node_rot_deg[1] = rv.y; m->node_rot_deg[2] = rv.z;
        }
        return val_mesh(m);
    }
    if (strcmp(name, "inst") == 0 || strcmp(name, "instance") == 0) {
        const val_t *mv = arg_get(&eff, 0, NULL, NULL);
        const val_t *atv = arg_kw(&eff, "at", NULL);
        const val_t *rotv = arg_kw(&eff, "rot", "rotate");
        const val_t *nv = arg_kw(&eff, "name", NULL);
        const char *base_name = (nv && nv->kind == VAL_STR) ? nv->u.str : "inst";
        bobc_v3 rv = v3(0, 0, 0);
        bool has_rot = rotv && val_as_v3(rotv, &rv);
        if (mv && mv->kind == VAL_MESH && mv->u.mesh) {
            if (!atv) {
                bobc_mesh_t *cp = has_rot ? bobc_op_rot(ev->ctx, mv->u.mesh, rv.x, rv.y, rv.z, v3(0,0,0)) : bobc_mesh_clone(mv->u.mesh);
                if (cp) { bobc_scene_set_part(ev->scene, base_name, cp, 0.0); bobc_mesh_release(cp); }
            } else if (atv->kind == VAL_LIST && atv->u.list.count > 0 && atv->u.list.items[0].kind == VAL_NUM) {
                bobc_v3 p = v3(0, 0, 0);
                if (val_as_v3(atv, &p)) {
                    bobc_mesh_t *t = has_rot ? bobc_op_rot(ev->ctx, mv->u.mesh, rv.x, rv.y, rv.z, v3(0,0,0)) : bobc_mesh_clone(mv->u.mesh);
                    bobc_mesh_t *cp = t ? bobc_op_move(ev->ctx, t, p.x, p.y, p.z) : NULL;
                    bobc_mesh_release(t);
                    if (cp) { bobc_scene_set_part(ev->scene, base_name, cp, 0.0); bobc_mesh_release(cp); }
                }
            } else if (atv->kind == VAL_LIST) {
                for (uint32_t i = 0; i < atv->u.list.count; ++i) {
                    bobc_v3 p;
                    if (val_as_v3(&atv->u.list.items[i], &p)) {
                        bobc_mesh_t *t = has_rot ? bobc_op_rot(ev->ctx, mv->u.mesh, rv.x, rv.y, rv.z, v3(0,0,0)) : bobc_mesh_clone(mv->u.mesh);
                        bobc_mesh_t *cp = t ? bobc_op_move(ev->ctx, t, p.x, p.y, p.z) : NULL;
                        bobc_mesh_release(t);
                        if (cp) {
                            char pname[128];
                            snprintf(pname, sizeof(pname), "%s_%u", base_name, i);
                            bobc_scene_set_part(ev->scene, pname, cp, 0.0);
                            bobc_mesh_release(cp);
                        }
                    }
                }
            }
        }
        return val_none();
    }

    /* ==================== RIGGING & SKINNING ==================== */
    if (strcmp(name, "skeleton") == 0) {
        const val_t *kv = arg_get(&eff, 0, NULL, NULL);
        double sz = val_as_num(arg_get(&eff, 1, "size", NULL), 1.7);
        bobc_rig_t *r = (bobc_rig_t *)bobc_alloc(ev->ctx, sizeof(bobc_rig_t));
        if (!r) return val_none();
        bobc_rig_init_preset(r, (kv && kv->kind == VAL_STR) ? kv->u.str : "biped", sz);
        return val_rig(r);
    }
    if (strcmp(name, "pose") == 0) {
        const val_t *rv = arg_get(&eff, 0, NULL, NULL);
        if (!rv || rv->kind != VAL_RIG || !rv->u.rig) return val_none();
        bobc_rig_t *r = (bobc_rig_t *)bobc_alloc(ev->ctx, sizeof(bobc_rig_t));
        if (!r) { eval_fail(ev, BOBC_ERR_OOM, line, col, "out of memory in pose()", NULL); return val_none(); }
        *r = *rv->u.rig;
        for (uint32_t i = 0; i < eff.nkw; ++i) {
            if (strcmp(eff.kw_names[i], "move") == 0) {
                bobc_v3 mv;
                if (val_as_v3(&eff.kw_vals[i], &mv)) {
                    r->root_move[0] += mv.x; r->root_move[1] += mv.y; r->root_move[2] += mv.z;
                }
            } else {
                bobc_v3 ang = v3(0, 0, 0);
                if (val_as_v3(&eff.kw_vals[i], &ang)) {
                    bobc_rig_apply_pose_bone(r, eff.kw_names[i], ang.x, ang.y, ang.z);
                } else if (eff.kw_vals[i].kind == VAL_NUM) {
                    bobc_rig_apply_pose_bone(r, eff.kw_names[i], eff.kw_vals[i].u.num, 0, 0);
                }
            }
        }
        bobc_rig_solve_fk(r);
        return val_rig(r);
    }
    if (strcmp(name, "cycle") == 0) {
        const val_t *rv = arg_get(&eff, 0, NULL, NULL);
        if (!rv || rv->kind != VAL_RIG || !rv->u.rig) return val_none();
        const val_t *mv = arg_get(&eff, 1, NULL, NULL);
        double cyc = val_as_num(arg_get(&eff, 2, NULL, NULL), ev->opts->time_sec);
        double sty = val_as_num(arg_kw(&eff, "style", NULL), 1.0);
        bobc_rig_t *r = (bobc_rig_t *)bobc_alloc(ev->ctx, sizeof(bobc_rig_t));
        if (!r) { eval_fail(ev, BOBC_ERR_OOM, line, col, "out of memory in cycle()", NULL); return val_none(); }
        *r = *rv->u.rig;
        bobc_rig_apply_cycle(r, (mv && mv->kind == VAL_STR) ? mv->u.str : "walk", cyc, sty);
        bobc_rig_solve_fk(r);
        return val_rig(r);
    }
    if (strcmp(name, "reach") == 0) {
        const val_t *rv = arg_get(&eff, 0, NULL, NULL);
        const val_t *bn = arg_get(&eff, 1, NULL, NULL);
        bobc_v3 tgt = v3(0, 0, 0), bnd = v3(0, -1, 0);
        val_as_v3(arg_get(&eff, 2, NULL, NULL), &tgt);
        val_as_v3(arg_kw(&eff, "bend", NULL), &bnd);
        if (!rv || rv->kind != VAL_RIG || !rv->u.rig || !bn || bn->kind != VAL_STR) return val_none();
        bobc_rig_t *r = (bobc_rig_t *)bobc_alloc(ev->ctx, sizeof(bobc_rig_t));
        if (!r) { eval_fail(ev, BOBC_ERR_OOM, line, col, "out of memory in reach()", NULL); return val_none(); }
        *r = *rv->u.rig;
        bobc_rig_reach_ik(r, bn->u.str, tgt, bnd);
        return val_rig(r);
    }
    if (strcmp(name, "jiggle") == 0) {
        const val_t *rv = arg_get(&eff, 0, NULL, NULL);
        if (rv && rv->kind == VAL_RIG && rv->u.rig) {
            bobc_rig_t *r = (bobc_rig_t *)bobc_alloc(ev->ctx, sizeof(bobc_rig_t));
            if (!r) { eval_fail(ev, BOBC_ERR_OOM, line, col, "out of memory in jiggle()", NULL); return val_none(); }
            *r = *rv->u.rig;
            return val_rig(r);
        }
        return val_none();
    }
    if (strcmp(name, "bind") == 0) {
        const val_t *mv = arg_get(&eff, 0, NULL, NULL);
        const val_t *rv = arg_get(&eff, 1, NULL, NULL);
        const val_t *bn = arg_get(&eff, 2, NULL, NULL);
        if (!mv || mv->kind != VAL_MESH || !rv || rv->kind != VAL_RIG) return val_none();
        return val_mesh(bobc_rig_bind_mesh(ev->ctx, mv->u.mesh, rv->u.rig, (bn && bn->kind == VAL_STR) ? bn->u.str : NULL));
    }
    if (strcmp(name, "rig_clip") == 0) {
        const val_t *rv = arg_get(&eff, 0, NULL, NULL);
        const val_t *mv = arg_get(&eff, 1, "motion", NULL);
        if (!rv || rv->kind != VAL_RIG || !rv->u.rig) return val_none();
        const char *motion = (mv && mv->kind == VAL_STR && mv->u.str[0]) ? mv->u.str : "walk";
        const val_t *cv = arg_kw(&eff, "clip", "name");
        const char *clip = (cv && cv->kind == VAL_STR && cv->u.str[0]) ? cv->u.str : motion;
        double dur = val_as_num(arg_kw(&eff, "duration", "dur"), 1.2);
        if (dur <= 1e-4) dur = 1.2;
        double sty = val_as_num(arg_kw(&eff, "style", NULL), 1.0);
        int nsamp = (int)val_as_num(arg_kw(&eff, "samples", "steps"), 16.0);
        if (nsamp < 4) nsamp = 4;
        if (nsamp > 64) nsamp = 64;
        uint32_t kc = (uint32_t)nsamp + 1u;
        uint32_t bc = rv->u.rig->bone_count;
        float *ts = (float *)bobc_alloc(ev->ctx, (size_t)kc * sizeof(float));
        double *vs = (double *)bobc_alloc(ev->ctx, (size_t)kc * 3u * sizeof(double));
        if (ts && vs) {
            for (uint32_t k = 0; k < kc; ++k) ts[k] = (float)(dur * ((double)k / (double)nsamp));
            /* Emit rotation track for every bone that moves during the cycle */
            for (uint32_t bi = 0; bi < bc; ++bi) {
                double max_a = 0.0;
                for (uint32_t k = 0; k < kc; ++k) {
                    bobc_rig_t tmp = *rv->u.rig;
                    bobc_rig_apply_cycle(&tmp, motion, (double)k / (double)nsamp, sty);
                    double rx = tmp.bones[bi].rot_deg[0];
                    double ry = tmp.bones[bi].rot_deg[1];
                    double rz = tmp.bones[bi].rot_deg[2];
                    vs[k * 3u + 0u] = rx;
                    vs[k * 3u + 1u] = ry;
                    vs[k * 3u + 2u] = rz;
                    if (fabs(rx) > max_a) max_a = fabs(rx);
                    if (fabs(ry) > max_a) max_a = fabs(ry);
                    if (fabs(rz) > max_a) max_a = fabs(rz);
                }
                if (max_a > 1e-4) {
                    bobc_scene_add_anim_track(ev->scene, clip, rv->u.rig->bones[bi].name,
                                              BOBC_ANIM_PATH_ROTATION, ts, vs, kc, false);
                }
            }
            /* Emit root bone translation track when cycle includes vertical/root bounce */
            if (bc > 0u) {
                double max_m = 0.0;
                for (uint32_t k = 0; k < kc; ++k) {
                    bobc_rig_t tmp = *rv->u.rig;
                    bobc_rig_apply_cycle(&tmp, motion, (double)k / (double)nsamp, sty);
                    vs[k * 3u + 0u] = tmp.root_move[0];
                    vs[k * 3u + 1u] = tmp.root_move[1];
                    vs[k * 3u + 2u] = tmp.root_move[2];
                    for (int c = 0; c < 3; ++c) if (fabs(tmp.root_move[c]) > max_m) max_m = fabs(tmp.root_move[c]);
                }
                if (max_m > 1e-5) {
                    bobc_scene_add_anim_track(ev->scene, clip, rv->u.rig->bones[0].name,
                                              BOBC_ANIM_PATH_TRANSLATION, ts, vs, kc, true);
                }
            }
        }
        if (ts) bobc_free(ev->ctx, ts, (size_t)kc * sizeof(float));
        if (vs) bobc_free(ev->ctx, vs, (size_t)kc * 3u * sizeof(double));
        return val_none();
    }
    if (strcmp(name, "load") == 0 || strcmp(name, "import") == 0) {
        const val_t *pv = arg_get(&eff, 0, NULL, NULL);
        if (!pv || pv->kind != VAL_STR || !pv->u.str) return val_none();
        if (!ev->ctx->has_assets) {
            eval_fail(ev, BOBC_ERR_IO, line, col, "load() blocked: no asset loader configured", "provide a workspace asset map");
            return val_none();
        }
        uint8_t *data = NULL; size_t len = 0;
        bobc_status_t st = ev->ctx->assets.load(ev->ctx->assets.user_data, pv->u.str, &data, &len);
        if (st != BOBC_OK || !data) {
            eval_fail(ev, BOBC_ERR_IO, line, col, "failed to load external mesh asset", pv->u.str);
            return val_none();
        }
        bobc_mesh_t *m = NULL;
        st = bobc_import_mesh_bytes(ev->ctx, data, len, BOBC_FMT_AUTO, &m);
        if (ev->ctx->assets.release) ev->ctx->assets.release(ev->ctx->assets.user_data, data, len);
        if (st != BOBC_OK || !m) {
            eval_fail(ev, BOBC_ERR_IO, line, col, "unsupported or invalid mesh asset format", pv->u.str);
            return val_none();
        }
        return apply_placement(ev, m, &eff);
    }

    char msg[160];
    snprintf(msg, sizeof(msg), "unknown function or operator '%s'", name);
    eval_fail(ev, BOBC_ERR_EVAL, line, col, msg, "run `bobc spec` to list supported operators");
    return val_none();
}

/* Helper: coerce a VAL_LIST of meshes into a single joined mesh if all elements are meshes */
static bobc_mesh_t *coerce_mesh_list(bobc_ctx_t *ctx, const val_t *v) {
    if (!v) return NULL;
    if (v->kind == VAL_MESH && v->u.mesh) return bobc_mesh_retain(v->u.mesh);
    if (v->kind != VAL_LIST || v->u.list.count == 0) return NULL;
    uint32_t mc = 0;
    for (uint32_t i = 0; i < v->u.list.count; ++i) {
        if (v->u.list.items[i].kind == VAL_MESH && v->u.list.items[i].u.mesh) mc++;
    }
    if (mc == 0) return NULL;
    bobc_mesh_t **arr = (bobc_mesh_t **)bobc_alloc(ctx, mc * sizeof(bobc_mesh_t *));
    if (!arr) return NULL;
    uint32_t w = 0;
    for (uint32_t i = 0; i < v->u.list.count; ++i) {
        if (v->u.list.items[i].kind == VAL_MESH && v->u.list.items[i].u.mesh) arr[w++] = v->u.list.items[i].u.mesh;
    }
    bobc_mesh_t *joined = bobc_op_join(ctx, arr, w);
    bobc_free(ctx, arr, mc * sizeof(bobc_mesh_t *));
    return joined;
}

/* Recursive comprehension evaluation (supports single & tuple-unpacked variables) */
static void eval_comp_rec(eval_t *ev, const bobc_ast_t *n, uint32_t ci, val_t *out_list) {
    if (ev->err != BOBC_OK) return;
    if (ci == n->u.comp.clause_count) {
        if (++ev->loop_iters > ev->ctx->budget.max_loop_iters) {
            eval_fail(ev, BOBC_ERR_BUDGET, n->line, n->col, "loop iteration budget exceeded", NULL);
            return;
        }
        if (n->u.comp.cond) {
            val_t cv = eval_expr(ev, n->u.comp.cond);
            bool ok = val_truthy(&cv);
            val_free(ev->ctx, &cv);
            if (!ok) return;
        }
        val_t item = eval_expr(ev, n->u.comp.elem);
        if (ev->err == BOBC_OK) val_list_push(ev->ctx, out_list, item);
        else val_free(ev->ctx, &item);
        return;
    }
    val_t iter = eval_expr(ev, n->u.comp.clauses[ci].iter);
    if (iter.kind != VAL_LIST) { val_free(ev->ctx, &iter); return; }
    const bobc_comp_clause_t *cl = &n->u.comp.clauses[ci];
    for (uint32_t i = 0; i < iter.u.list.count && ev->err == BOBC_OK; ++i) {
        uint32_t mark = ev->var_count;
        const val_t *it = &iter.u.list.items[i];
        if (cl->var_count == 1) {
            env_push(ev, cl->var_names[0], val_clone(ev->ctx, it));
        } else {
            for (uint32_t k = 0; k < cl->var_count; ++k) {
                val_t sub = (it->kind == VAL_LIST && k < it->u.list.count)
                            ? val_clone(ev->ctx, &it->u.list.items[k]) : val_none();
                env_push(ev, cl->var_names[k], sub);
            }
        }
        eval_comp_rec(ev, n, ci + 1u, out_list);
        env_pop_to(ev, mark);
    }
    val_free(ev->ctx, &iter);
}

static val_t eval_expr(eval_t *ev, const bobc_ast_t *n) {
    if (!n || ev->err != BOBC_OK) return val_none();
    if (ev->job && bobc_job_is_canceled(ev->job)) { ev->err = BOBC_ERR_CANCELED; return val_none(); }

    switch (n->kind) {
        case AST_NUM:  return val_num(n->u.num);
        case AST_BOOL: return val_bool(n->u.bval);
        case AST_STR:  return val_str(ev->ctx, n->u.str);
        case AST_IDENT: {
            const val_t *v = env_get(ev, n->u.str);
            if (v) return val_clone(ev->ctx, v);
            if (strcmp(n->u.str, "pi") == 0) return val_num(BOBC_PI);
            /* Known symbolic keywords (axes, edge/face selectors, deform kinds) */
            static const char *SYMS[] = {
                "x","y","z","xy","xz","yz","top","bottom","left","right","front","back","sides",
                "vertical","horizontal","top_rim","bottom_rim","outer_rim","rim","convex","sharp","all",
                "min","center","max","origin","base","bend","twist","taper","shear","noise",
                "iso","quad","wire","shaded","section",NULL
            };
            for (int k = 0; SYMS[k]; ++k) {
                if (strcmp(n->u.str, SYMS[k]) == 0) return val_str(ev->ctx, n->u.str);
            }
            char msg[160];
            snprintf(msg, sizeof(msg), "undefined identifier '%s'", n->u.str);
            eval_fail(ev, BOBC_ERR_EVAL, n->line, n->col, msg, "assign the variable before use");
            return val_none();
        }
        case AST_UNARY: {
            val_t o = eval_expr(ev, n->u.unary.operand);
            if (n->u.unary.op == TOK_MINUS) { double x = -val_as_num(&o, 0.0); val_free(ev->ctx, &o); return val_num(x); }
            if (n->u.unary.op == TOK_PLUS)  { double x =  val_as_num(&o, 0.0); val_free(ev->ctx, &o); return val_num(x); }
            if (n->u.unary.op == TOK_KW_NOT){ bool b = !val_truthy(&o); val_free(ev->ctx, &o); return val_bool(b); }
            val_free(ev->ctx, &o);
            return val_none();
        }
        case AST_BINOP: {
            val_t l = eval_expr(ev, n->u.bin.left);
            if (ev->err != BOBC_OK) { val_free(ev->ctx, &l); return val_none(); }
            if (n->u.bin.op == TOK_KW_AND && !val_truthy(&l)) { val_free(ev->ctx, &l); return val_bool(false); }
            if (n->u.bin.op == TOK_KW_OR  &&  val_truthy(&l)) { val_free(ev->ctx, &l); return val_bool(true); }
            val_t r = eval_expr(ev, n->u.bin.right);
            if (ev->err != BOBC_OK) { val_free(ev->ctx, &l); val_free(ev->ctx, &r); return val_none(); }

            /* Mesh shorthand operators: a + b (add), a - b (cut), a * b (intersect), incl. mesh lists */
            if ((l.kind == VAL_MESH || r.kind == VAL_MESH) &&
                (n->u.bin.op == TOK_PLUS || n->u.bin.op == TOK_MINUS || n->u.bin.op == TOK_STAR)) {
                bobc_mesh_t *lm = coerce_mesh_list(ev->ctx, &l);
                bobc_mesh_t *rm = coerce_mesh_list(ev->ctx, &r);
                if (lm && rm) {
                    bobc_csg_op_t op = (n->u.bin.op == TOK_PLUS) ? BOBC_CSG_UNION :
                                       (n->u.bin.op == TOK_MINUS ? BOBC_CSG_CUT : BOBC_CSG_INTERSECT);
                    bobc_mesh_t *res = bobc_csg_boolean(ev->ctx, lm, rm, op);
                    bobc_mesh_release(lm); bobc_mesh_release(rm);
                    val_free(ev->ctx, &l); val_free(ev->ctx, &r);
                    return val_mesh(res);
                }
                if (lm && !rm && n->u.bin.op == TOK_MINUS) {
                    bobc_mesh_release(rm);
                    val_free(ev->ctx, &l); val_free(ev->ctx, &r);
                    return val_mesh(lm);
                }
                bobc_mesh_release(lm); bobc_mesh_release(rm);
            }
            /* List concatenation */
            if (l.kind == VAL_LIST && r.kind == VAL_LIST && n->u.bin.op == TOK_PLUS) {
                for (uint32_t i = 0; i < r.u.list.count; ++i) val_list_push(ev->ctx, &l, val_clone(ev->ctx, &r.u.list.items[i]));
                val_free(ev->ctx, &r);
                return l;
            }
            /* String concatenation (including str + num / num + str per Bob & Sculta) */
            if ((l.kind == VAL_STR || r.kind == VAL_STR) && n->u.bin.op == TOK_PLUS) {
                char nb1[64] = "", nb2[64] = "";
                const char *s1 = (l.kind == VAL_STR) ? (l.u.str ? l.u.str : "") :
                                 (l.kind == VAL_NUM ? (snprintf(nb1, sizeof(nb1), "%.9g", l.u.num), nb1) : "");
                const char *s2 = (r.kind == VAL_STR) ? (r.u.str ? r.u.str : "") :
                                 (r.kind == VAL_NUM ? (snprintf(nb2, sizeof(nb2), "%.9g", r.u.num), nb2) : "");
                size_t l1 = strlen(s1), l2 = strlen(s2);
                char *cat = (char *)bobc_alloc(ev->ctx, l1 + l2 + 1);
                if (!cat) {
                    val_free(ev->ctx, &l); val_free(ev->ctx, &r);
                    eval_fail(ev, BOBC_ERR_OOM, n->line, n->col, "out of memory concatenating strings", NULL);
                    return val_none();
                }
                if (l1) memcpy(cat, s1, l1);
                if (l2) memcpy(cat + l1, s2, l2);
                cat[l1 + l2] = '\0';
                val_free(ev->ctx, &l); val_free(ev->ctx, &r);
                val_t out; memset(&out, 0, sizeof(out));
                out.kind = VAL_STR; out.u.str = cat;
                out.hash = bobc_fnv1a64(cat, l1 + l2);
                return out;
            }
            /* Strict equality across types */
            if (n->u.bin.op == TOK_EQEQ || n->u.bin.op == TOK_NEQ) {
                bool eq = false;
                if (l.kind == VAL_STR && r.kind == VAL_STR) {
                    eq = strcmp(l.u.str ? l.u.str : "", r.u.str ? r.u.str : "") == 0;
                } else if ((l.kind == VAL_NUM || l.kind == VAL_BOOL) && (r.kind == VAL_NUM || r.kind == VAL_BOOL)) {
                    double a = val_as_num(&l, 0.0), b = val_as_num(&r, 0.0);
                    eq = fabs(a - b) < 1e-12;
                } else if (l.kind == VAL_NONE && r.kind == VAL_NONE) {
                    eq = true;
                } else if (l.kind == VAL_MESH && r.kind == VAL_MESH) {
                    eq = (l.u.mesh == r.u.mesh);
                } else {
                    eq = false;
                }
                val_free(ev->ctx, &l); val_free(ev->ctx, &r);
                return val_bool(n->u.bin.op == TOK_EQEQ ? eq : !eq);
            }
            double a = val_as_num(&l, 0.0), b = val_as_num(&r, 0.0);
            bool bl = val_truthy(&l), br = val_truthy(&r);
            val_free(ev->ctx, &l); val_free(ev->ctx, &r);
            switch (n->u.bin.op) {
                case TOK_PLUS:    return val_num(a + b);
                case TOK_MINUS:   return val_num(a - b);
                case TOK_STAR:    return val_num(a * b);
                case TOK_SLASH:   if (fabs(b) < 1e-18) { eval_fail(ev, BOBC_ERR_EVAL, n->line, n->col, "division by zero", NULL); return val_none(); } return val_num(a / b);
                case TOK_DSLASH:  if (fabs(b) < 1e-18) { eval_fail(ev, BOBC_ERR_EVAL, n->line, n->col, "division by zero", NULL); return val_none(); } return val_num(floor(a / b));
                case TOK_PERCENT: if (fabs(b) < 1e-18) { eval_fail(ev, BOBC_ERR_EVAL, n->line, n->col, "modulo by zero", NULL); return val_none(); } return val_num(a - floor(a / b) * b);
                case TOK_DSTAR:   return val_num(pow(a, b));
                case TOK_LT:      return val_bool(a < b);
                case TOK_LE:      return val_bool(a <= b);
                case TOK_GT:      return val_bool(a > b);
                case TOK_GE:      return val_bool(a >= b);
                case TOK_KW_AND:  return val_bool(bl && br);
                case TOK_KW_OR:   return val_bool(bl || br);
                default:          return val_none();
            }
        }
        case AST_TERNARY: {
            val_t c = eval_expr(ev, n->u.ternary.cond);
            bool ok = val_truthy(&c);
            val_free(ev->ctx, &c);
            return eval_expr(ev, ok ? n->u.ternary.then_e : n->u.ternary.else_e);
        }
        case AST_LIST:
        case AST_TUPLE: {
            val_t lst; memset(&lst, 0, sizeof(lst)); lst.kind = VAL_LIST; lst.hash = 0x404ULL;
            for (uint32_t i = 0; i < n->u.list.count && ev->err == BOBC_OK; ++i) {
                val_list_push(ev->ctx, &lst, eval_expr(ev, n->u.list.items[i]));
            }
            return lst;
        }
        case AST_COMP: {
            val_t lst; memset(&lst, 0, sizeof(lst)); lst.kind = VAL_LIST; lst.hash = 0x405ULL;
            eval_comp_rec(ev, n, 0, &lst);
            return lst;
        }
        case AST_INDEX:
        case AST_SLICE: {
            val_t obj = eval_expr(ev, n->u.index.obj);
            if (obj.kind != VAL_LIST) { val_free(ev->ctx, &obj); return val_none(); }
            int len = (int)obj.u.list.count;
            if (n->kind == AST_INDEX) {
                val_t iv = eval_expr(ev, n->u.index.idx);
                int idx = (int)val_as_num(&iv, 0.0);
                val_free(ev->ctx, &iv);
                if (idx < 0) idx += len;
                val_t res = (idx >= 0 && idx < len) ? val_clone(ev->ctx, &obj.u.list.items[idx]) : val_none();
                val_free(ev->ctx, &obj);
                return res;
            }
            int s = 0, e = len;
            if (n->u.index.has_start) { val_t sv = eval_expr(ev, n->u.index.idx); s = (int)val_as_num(&sv, 0.0); val_free(ev->ctx, &sv); if (s < 0) s += len; }
            if (n->u.index.has_end)   { val_t evv = eval_expr(ev, n->u.index.end_idx); e = (int)val_as_num(&evv, (double)len); val_free(ev->ctx, &evv); if (e < 0) e += len; }
            if (s < 0) s = 0;
            if (e > len) e = len;
            val_t res; memset(&res, 0, sizeof(res)); res.kind = VAL_LIST; res.hash = 0x406ULL;
            for (int i = s; i < e; ++i) val_list_push(ev->ctx, &res, val_clone(ev->ctx, &obj.u.list.items[i]));
            val_free(ev->ctx, &obj);
            return res;
        }
        case AST_CALL: {
            call_args_t a; memset(&a, 0, sizeof(a)); a.hash = 0x909ULL;
            for (uint32_t i = 0; i < n->u.call.arg_count && ev->err == BOBC_OK; ++i) {
                val_t v = eval_expr(ev, n->u.call.args[i].val);
                if (n->u.call.args[i].name) {
                    if (a.nkw < 32) {
                        a.kw_names[a.nkw] = n->u.call.args[i].name;
                        a.kw_vals[a.nkw] = v;
                        a.hash = bobc_hash_mix64(a.hash, bobc_fnv1a64(a.kw_names[a.nkw], strlen(a.kw_names[a.nkw])));
                        a.hash = bobc_hash_mix64(a.hash, v.hash);
                        a.nkw++;
                    } else val_free(ev->ctx, &v);
                } else {
                    if (a.npos < 32) {
                        a.pos[a.npos] = v;
                        a.hash = bobc_hash_mix64(a.hash, v.hash);
                        a.npos++;
                    } else val_free(ev->ctx, &v);
                }
            }
            val_t r = eval_call_name(ev, n->u.call.name, &a, NULL, n->line, n->col);
            call_args_free(ev->ctx, &a);
            return r;
        }
        case AST_PIPE: {
            val_t lhs = eval_expr(ev, n->u.pipe.left);
            if (ev->err != BOBC_OK) { val_free(ev->ctx, &lhs); return val_none(); }
            const bobc_ast_t *rhs = n->u.pipe.right;
            if (rhs->kind == AST_CALL) {
                call_args_t a; memset(&a, 0, sizeof(a)); a.hash = 0x90AULL;
                for (uint32_t i = 0; i < rhs->u.call.arg_count && ev->err == BOBC_OK; ++i) {
                    val_t v = eval_expr(ev, rhs->u.call.args[i].val);
                    if (rhs->u.call.args[i].name) {
                        if (a.nkw < 32) {
                            a.kw_names[a.nkw] = rhs->u.call.args[i].name;
                            a.kw_vals[a.nkw] = v;
                            a.hash = bobc_hash_mix64(a.hash, bobc_fnv1a64(a.kw_names[a.nkw], strlen(a.kw_names[a.nkw])));
                            a.hash = bobc_hash_mix64(a.hash, v.hash);
                            a.nkw++;
                        } else val_free(ev->ctx, &v);
                    } else {
                        if (a.npos < 32) {
                            a.pos[a.npos] = v;
                            a.hash = bobc_hash_mix64(a.hash, v.hash);
                            a.npos++;
                        } else val_free(ev->ctx, &v);
                    }
                }
                val_t r = eval_call_name(ev, rhs->u.call.name, &a, &lhs, rhs->line, rhs->col);
                call_args_free(ev->ctx, &a);
                val_free(ev->ctx, &lhs);
                return r;
            }
            eval_fail(ev, BOBC_ERR_SYNTAX, rhs->line, rhs->col, "right-hand side of '|' must be an operator call", "example: box(1) | bevel(all, 0.1)");
            val_free(ev->ctx, &lhs);
            return val_none();
        }
        default:
            return val_none();
    }
}

/* Post-eval scene warnings: near-touching parts + craftsmanship critique */
static void run_scene_diagnostics(bobc_scene_t *scene, const bobc_eval_opts_t *opts) {
    if (!scene || scene->part_count < 2) return;
    if (!opts->critique && !opts->report_disjoint && opts->contact_tolerance <= 0.0 && scene->part_count > 16) return;
    for (size_t i = 0; i < scene->part_count; ++i) {
        for (size_t j = i + 1; j < scene->part_count; ++j) {
            bobc_mesh_t *a = scene->parts[i].mesh;
            bobc_mesh_t *b = scene->parts[j].mesh;
            if (!a || !b || a->vert_count == 0 || b->vert_count == 0) continue;
            bobc_mesh_update_bbox(a);
            bobc_mesh_update_bbox(b);
            double lo[3], hi[3];
            double gx = 0.0, gy = 0.0, gz = 0.0;
            for (int k = 0; k < 3; ++k) {
                lo[k] = a->bbox_min[k] < b->bbox_min[k] ? a->bbox_min[k] : b->bbox_min[k];
                hi[k] = a->bbox_max[k] > b->bbox_max[k] ? a->bbox_max[k] : b->bbox_max[k];
            }
            if (a->bbox_max[0] < b->bbox_min[0]) gx = b->bbox_min[0] - a->bbox_max[0];
            else if (b->bbox_max[0] < a->bbox_min[0]) gx = a->bbox_min[0] - b->bbox_max[0];
            if (a->bbox_max[1] < b->bbox_min[1]) gy = b->bbox_min[1] - a->bbox_max[1];
            else if (b->bbox_max[1] < a->bbox_min[1]) gy = a->bbox_min[1] - b->bbox_max[1];
            if (a->bbox_max[2] < b->bbox_min[2]) gz = b->bbox_min[2] - a->bbox_max[2];
            else if (b->bbox_max[2] < a->bbox_min[2]) gz = a->bbox_min[2] - b->bbox_max[2];
            double aabb_gap = sqrt(gx * gx + gy * gy + gz * gz);
            double diag = sqrt((hi[0]-lo[0])*(hi[0]-lo[0]) + (hi[1]-lo[1])*(hi[1]-lo[1]) + (hi[2]-lo[2])*(hi[2]-lo[2]));
            double near_tol = opts->contact_tolerance > 0.0 ? opts->contact_tolerance : (diag * 0.015);
            if (!opts->report_disjoint && aabb_gap >= near_tol) continue;
            bool need_exact = opts->critique || opts->report_disjoint || opts->contact_tolerance > 0.0;
            /* Overlapping AABBs (aabb_gap == 0) cannot be "almost touching" unless explicitly auditing via --critique */
            if (!need_exact && aabb_gap <= 1e-9) continue;
            bool exact_allowed = need_exact || ((uint64_t)a->vert_count * (uint64_t)b->vert_count <= 200000ULL);
            double gap = (aabb_gap >= near_tol || !exact_allowed) ? aabb_gap : bobc_query_clearance(a, b);
            if (opts->critique && gap < -1e-6) {
                char msg[384];
                snprintf(msg, sizeof(msg),
                    "parts \"%s\" and \"%s\" overlap (penetration %.4f); move() apart or boolean cut() clearance",
                    scene->parts[i].name, scene->parts[j].name, -gap);
                bobc_scene_add_warning(scene, msg);
            } else if (gap > 1e-6 && gap < near_tol) {
                char msg[384];
                snprintf(msg, sizeof(msg),
                    "parts \"%s\" and \"%s\" almost touch (gap %.4f); join them with add() or move one",
                    scene->parts[i].name, scene->parts[j].name, gap);
                bobc_scene_add_warning(scene, msg);
            } else if (opts->report_disjoint && gap >= near_tol) {
                char msg[384];
                snprintf(msg, sizeof(msg), "disjoint parts \"%s\" and \"%s\" (gap %.4f)",
                         scene->parts[i].name, scene->parts[j].name, gap);
                bobc_scene_add_warning(scene, msg);
            }
        }
    }
}

bobc_status_t bobc_lang_eval_doc(
    bobc_doc_t *doc, const bobc_eval_opts_t *opts, bobc_job_t *job, bobc_scene_t **out_scene)
{
    *out_scene = NULL;
    double t_start = BOBC_NOW_MS();
    bobc_ctx_t *ctx = doc->ctx;
    const char *src = doc->source ? doc->source : "";
    size_t slen = doc->source_len;

    bobc_tok_list_t toks;
    bobc_status_t st = bobc_lex(ctx, src, slen, &toks, doc);
    if (st != BOBC_OK) return st;

    bobc_program_t prog;
    st = bobc_parse_program(ctx, &toks, &prog, doc);
    bobc_tok_list_free(ctx, &toks);
    if (st != BOBC_OK) return st;

    /* Apply --set variable overrides to first matching top-level assignment */
    for (size_t oi = 0; oi < doc->override_count; ++oi) {
        bool matched = false;
        for (uint32_t si = 0; si < prog.count; ++si) {
            bobc_ast_t *s = prog.stmts[si];
            if (s->kind == AST_STMT_ASSIGN && strcmp(s->u.assign.name, doc->overrides[oi].name) == 0) {
                bobc_ast_t *new_e = NULL;
                st = bobc_parse_expr_str(ctx, doc->overrides[oi].expr, &new_e, doc);
                if (st != BOBC_OK) { bobc_program_free(ctx, &prog); return st; }
                bobc_ast_free(ctx, s->u.assign.expr);
                s->u.assign.expr = new_e;
                matched = true;
                break;
            }
        }
        if (!matched) {
            char msg[160];
            snprintf(msg, sizeof(msg), "--set variable '%s' not found in script", doc->overrides[oi].name);
            bobc_doc_push_diag(doc, BOBC_ERR_EVAL, 1, 1, false, msg, NULL);
            bobc_program_free(ctx, &prog);
            return BOBC_ERR_EVAL;
        }
    }

    bobc_scene_t *scene = bobc_scene_new(ctx, doc->revision);
    if (!scene) { bobc_program_free(ctx, &prog); return BOBC_ERR_OOM; }
    scene->unit = opts->default_unit;
    scene->pivot = opts->pivot;

    eval_t ev;
    memset(&ev, 0, sizeof(ev));
    ev.ctx = ctx;
    ev.doc = doc;
    ev.scene = scene;
    ev.opts = opts;
    ev.job = job;

    /* Seed animation & time builtins */
    env_set(&ev, "t",      val_num(opts->time_sec), false);
    env_set(&ev, "frame",  val_num((double)opts->frame), false);
    env_set(&ev, "frames", val_num((double)(opts->total_frames ? opts->total_frames : 1u)), false);
    env_set(&ev, "fps",    val_num(opts->fps > 0.0 ? opts->fps : 30.0), false);
    env_set(&ev, "clip",   val_str(ctx, opts->clip_name ? opts->clip_name : ""), false);

    for (uint32_t si = 0; si < prog.count && ev.err == BOBC_OK; ++si) {
        if (job && bobc_job_is_canceled(job)) { ev.err = BOBC_ERR_CANCELED; break; }
        bobc_ast_t *s = prog.stmts[si];
        double st_t0 = BOBC_NOW_MS();

        if (s->kind == AST_STMT_DEF) {
            if (ev.func_count == ev.func_cap) {
                uint32_t nc = ev.func_cap ? ev.func_cap * 2u : 8u;
                func_def_t *nf = (func_def_t *)bobc_realloc(ctx, ev.funcs, ev.func_cap * sizeof(func_def_t), nc * sizeof(func_def_t));
                if (!nf) { eval_fail(&ev, BOBC_ERR_OOM, s->line, s->col, "out of memory registering function", NULL); break; }
                ev.funcs = nf;
                ev.func_cap = nc;
            }
            char *fnm = bobc_strdup(ctx, s->u.def.name);
            if (!fnm) { eval_fail(&ev, BOBC_ERR_OOM, s->line, s->col, "out of memory registering function", NULL); break; }
            ev.funcs[ev.func_count].name = fnm;
            ev.funcs[ev.func_count].def_node = s;
            ev.func_count++;
        } else if (s->kind == AST_STMT_ASSERT) {
            val_t cv = eval_expr(&ev, s->u.assert_s.cond);
            bool ok = val_truthy(&cv);
            val_free(ctx, &cv);
            if (!ok && ev.err == BOBC_OK) {
                char msg[192] = "assertion failed";
                if (s->u.assert_s.msg) {
                    val_t mv = eval_expr(&ev, s->u.assert_s.msg);
                    if (mv.kind == VAL_STR && mv.u.str) snprintf(msg, sizeof(msg), "assertion failed: %s", mv.u.str);
                    val_free(ctx, &mv);
                }
                eval_fail(&ev, BOBC_ERR_ASSERT, s->line, s->col, msg, NULL);
            }
        } else if (s->kind == AST_STMT_ASSIGN) {
            ev.has_pending_drop = false;
            val_t v = eval_expr(&ev, s->u.assign.expr);
            double st_ms = BOBC_NOW_MS() - st_t0;
            if (ev.err == BOBC_OK) {
                bool is_pub = (s->u.assign.name[0] != '_');
                bool has_mesh_list = false;
                if (is_pub && v.kind == VAL_LIST) {
                    for (uint32_t li = 0; li < v.u.list.count; ++li) {
                        if (v.u.list.items[li].kind == VAL_MESH && v.u.list.items[li].u.mesh) { has_mesh_list = true; break; }
                    }
                }
                env_set(&ev, s->u.assign.name, v, is_pub && (v.kind == VAL_MESH || has_mesh_list));
                if (ev.var_count > 0) ev.vars[ev.var_count - 1].eval_ms = st_ms;
                if (ev.has_pending_drop) {
                    snprintf(ev.pending_drop.target, sizeof(ev.pending_drop.target), "%s", s->u.assign.name);
                    bobc_scene_add_drop(scene, &ev.pending_drop);
                    ev.has_pending_drop = false;
                }
            } else {
                val_free(ctx, &v);
                ev.has_pending_drop = false;
            }
        } else if (s->kind == AST_STMT_EXPR) {
            val_t v = eval_expr(&ev, s->u.expr_s.expr);
            val_free(ctx, &v);
        }
    }

    if (ev.err == BOBC_OK) {
        for (uint32_t i = 0; i < ev.var_count; ++i) {
            if (!ev.vars[i].is_part || ev.vars[i].consumed) continue;
            if (ev.vars[i].val.kind == VAL_MESH && ev.vars[i].val.u.mesh) {
                bobc_scene_set_part(scene, ev.vars[i].name, ev.vars[i].val.u.mesh, ev.vars[i].eval_ms);
            } else if (ev.vars[i].val.kind == VAL_LIST) {
                uint32_t idx = 0;
                for (uint32_t li = 0; li < ev.vars[i].val.u.list.count; ++li) {
                    const val_t *it = &ev.vars[i].val.u.list.items[li];
                    if (it->kind == VAL_MESH && it->u.mesh) {
                        char pname[128];
                        snprintf(pname, sizeof(pname), "%s_%u", ev.vars[i].name, idx++);
                        bobc_scene_set_part(scene, pname, it->u.mesh, li == 0 ? ev.vars[i].eval_ms : 0.0);
                    }
                }
            }
        }
        if (scene->part_count == 0) {
            for (uint32_t i = 0; i < ev.var_count; ++i) {
                if (ev.vars[i].is_part && ev.vars[i].val.kind == VAL_MESH && ev.vars[i].val.u.mesh) {
                    bobc_scene_set_part(scene, ev.vars[i].name, ev.vars[i].val.u.mesh, ev.vars[i].eval_ms);
                }
            }
        }
        if (scene->drop_count > 0) {
            double sim_t = (opts && opts->time_sec > 0.0) ? opts->time_sec : 0.0;
            bool settle_still = (scene->anim_frames <= 1u && sim_t <= 0.0);
            bobc_scene_solve_physics(scene, sim_t, settle_still);
        }
    }

    /* Cleanup evaluator scope */
    env_pop_to(&ev, 0);
    if (ev.vars) bobc_free(ctx, ev.vars, ev.var_cap * sizeof(binding_t));
    for (uint32_t i = 0; i < ev.func_count; ++i) bobc_free(ctx, ev.funcs[i].name, strlen(ev.funcs[i].name) + 1);
    if (ev.funcs) bobc_free(ctx, ev.funcs, ev.func_cap * sizeof(func_def_t));
    bobc_program_free(ctx, &prog);

    if (ev.err != BOBC_OK) {
        bobc_scene_destroy(scene);
        return ev.err;
    }

    run_scene_diagnostics(scene, opts);
    scene->eval_ms = BOBC_NOW_MS() - t_start;

    /* Compute invariants for all parts */
    for (size_t i = 0; i < scene->part_count; ++i) {
        bobc_part_report_t rep;
        bobc_scene_part_report(scene, i, &rep);
        if (opts->critique && rep.min_wall_thickness > 0.0 && rep.min_wall_thickness < 0.002) {
            char msg[256];
            snprintf(msg, sizeof(msg), "critique: part \"%s\" has thin wall (~%.4f)", rep.name, rep.min_wall_thickness);
            bobc_scene_add_warning(scene, msg);
        }
    }

    *out_scene = scene;
    return BOBC_OK;
}
