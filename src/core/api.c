#include "core/internal.h"

/* =========================================================================
 * Scene, Document, Checkpoint, Job & Top-Level Public API Implementation
 * ========================================================================= */

bobc_scene_t *bobc_scene_new(bobc_ctx_t *ctx, uint64_t revision) {
    bobc_scene_t *s = (bobc_scene_t *)bobc_calloc(ctx, 1, sizeof(bobc_scene_t));
    if (!s) return NULL;
    s->ctx = ctx;
    s->revision = revision;
    s->unit = BOBC_UNIT_M;
    s->pivot = BOBC_PIVOT_ORIGIN;
    s->anim_frames = 1u;
    s->anim_fps = 30.0;
    s->world.top[0] = 0.55f; s->world.top[1] = 0.72f; s->world.top[2] = 0.92f;
    s->world.horizon[0] = 0.85f; s->world.horizon[1] = 0.88f; s->world.horizon[2] = 0.92f;
    s->world.bottom[0] = 0.25f; s->world.bottom[1] = 0.27f; s->world.bottom[2] = 0.30f;
    s->world.fog_color[0] = 0.8f; s->world.fog_color[1] = 0.85f; s->world.fog_color[2] = 0.9f;
    s->world.sun_color[0] = 1.0f; s->world.sun_color[1] = 0.95f; s->world.sun_color[2] = 0.88f;
    s->world.sun_strength = 3.0f;
    s->world.sun_size_deg = 1.5f;
    return s;
}

void bobc_scene_destroy(bobc_scene_t *s) {
    if (!s) return;
    bobc_ctx_t *ctx = s->ctx;
    for (size_t i = 0; i < s->part_count; ++i) {
        bobc_mesh_release(s->parts[i].mesh);
    }
    if (s->parts) bobc_free(ctx, s->parts, s->part_cap * sizeof(bobc_scene_part_t));
    if (s->lights) bobc_free(ctx, s->lights, s->light_cap * sizeof(bobc_light_t));
    if (s->drops) bobc_free(ctx, s->drops, s->drop_cap * sizeof(bobc_drop_spec_t));
    for (size_t i = 0; i < s->anim_track_count; ++i) {
        bobc_anim_track_t *tr = &s->anim_tracks[i];
        uint32_t stride = tr->val_stride ? tr->val_stride : 3u;
        if (tr->times) bobc_free(ctx, tr->times, (size_t)tr->count * sizeof(float));
        if (tr->vals) bobc_free(ctx, tr->vals, (size_t)tr->count * (size_t)stride * sizeof(double));
    }
    if (s->anim_tracks) bobc_free(ctx, s->anim_tracks, s->anim_track_cap * sizeof(bobc_anim_track_t));
    for (size_t i = 0; i < s->warning_count; ++i) {
        bobc_free(ctx, s->warnings[i], strlen(s->warnings[i]) + 1);
    }
    if (s->warnings) bobc_free(ctx, s->warnings, s->warning_count * sizeof(char *));
    for (size_t i = 0; i < s->log_count; ++i) {
        bobc_free(ctx, s->logs[i], strlen(s->logs[i]) + 1);
    }
    if (s->logs) bobc_free(ctx, s->logs, s->log_count * sizeof(char *));
    bobc_free(ctx, s, sizeof(bobc_scene_t));
}

bool bobc_scene_add_anim_track_ex(
    bobc_scene_t *s, const char *clip, const char *target, bobc_anim_path_t path,
    const float *times, const double *vals, uint32_t count, uint32_t val_stride, bool relative,
    bobc_anim_interp_t interp)
{
    if (!s || !target || !target[0] || !times || !vals || count < 2u || val_stride == 0u || val_stride > BOBC_MAX_MORPH_TARGETS) {
        return false;
    }
    if (s->anim_track_count == s->anim_track_cap) {
        size_t ncap = s->anim_track_cap ? s->anim_track_cap * 2u : 8u;
        bobc_anim_track_t *nt = (bobc_anim_track_t *)bobc_realloc(
            s->ctx, s->anim_tracks, s->anim_track_cap * sizeof(bobc_anim_track_t), ncap * sizeof(bobc_anim_track_t));
        if (!nt) return false;
        s->anim_tracks = nt;
        s->anim_track_cap = ncap;
    }
    float *ts = (float *)bobc_alloc(s->ctx, (size_t)count * sizeof(float));
    double *vs = (double *)bobc_alloc(s->ctx, (size_t)count * (size_t)val_stride * sizeof(double));
    if (!ts || !vs) {
        if (ts) bobc_free(s->ctx, ts, (size_t)count * sizeof(float));
        if (vs) bobc_free(s->ctx, vs, (size_t)count * (size_t)val_stride * sizeof(double));
        return false;
    }
    memcpy(ts, times, (size_t)count * sizeof(float));
    memcpy(vs, vals, (size_t)count * (size_t)val_stride * sizeof(double));
    /* Sort keyframes by time and enforce strict monotonicity for glTF 2.0 spec compliance */
    double kv[BOBC_MAX_MORPH_TARGETS];
    for (uint32_t i = 1u; i < count; ++i) {
        float kt = ts[i];
        for (uint32_t c = 0u; c < val_stride; ++c) kv[c] = vs[(size_t)i * val_stride + c];
        uint32_t j = i;
        while (j > 0u && ts[j - 1u] > kt) {
            ts[j] = ts[j - 1u];
            for (uint32_t c = 0u; c < val_stride; ++c) {
                vs[(size_t)j * val_stride + c] = vs[(size_t)(j - 1u) * val_stride + c];
            }
            j--;
        }
        ts[j] = kt;
        for (uint32_t c = 0u; c < val_stride; ++c) vs[(size_t)j * val_stride + c] = kv[c];
    }
    for (uint32_t i = 1u; i < count; ++i) {
        if (ts[i] <= ts[i - 1u]) ts[i] = ts[i - 1u] + 1e-4f;
    }
    bobc_anim_track_t *tr = &s->anim_tracks[s->anim_track_count++];
    memset(tr, 0, sizeof(*tr));
    snprintf(tr->clip, sizeof(tr->clip), "%s", (clip && clip[0]) ? clip : "default");
    snprintf(tr->target, sizeof(tr->target), "%s", target);
    tr->path = path;
    tr->interp = interp;
    tr->times = ts;
    tr->vals = vs;
    tr->count = count;
    tr->val_stride = val_stride;
    tr->relative = relative;
    return true;
}

bool bobc_scene_add_anim_track(
    bobc_scene_t *s, const char *clip, const char *target, bobc_anim_path_t path,
    const float *times, const double *vals3, uint32_t count, bool relative)
{
    return bobc_scene_add_anim_track_ex(s, clip, target, path, times, vals3, count, 3u, relative, BOBC_ANIM_INTERP_LINEAR);
}

bool bobc_scene_add_camera(bobc_scene_t *s, const char *name, const bobc_camera_t *cam) {
    if (!s || !cam || !cam->valid) return false;
    const char *cname = (name && name[0]) ? name : "camera";
    for (uint32_t i = 0; i < s->extra_camera_count; ++i) {
        if (strcmp(s->extra_cameras[i].name, cname) == 0) {
            s->extra_cameras[i].cam = *cam;
            return true;
        }
    }
    if (s->extra_camera_count >= BOBC_MAX_CAMERAS) return false;
    bobc_named_camera_t *nc = &s->extra_cameras[s->extra_camera_count++];
    memset(nc, 0, sizeof(*nc));
    snprintf(nc->name, sizeof(nc->name), "%s", cname);
    nc->cam = *cam;
    return true;
}

bool bobc_scene_add_drop(bobc_scene_t *s, const bobc_drop_spec_t *spec) {
    if (!s || !spec || !spec->target[0]) return false;
    if (s->drop_count == s->drop_cap) {
        size_t ncap = s->drop_cap ? s->drop_cap * 2u : 8u;
        bobc_drop_spec_t *nd = (bobc_drop_spec_t *)bobc_realloc(
            s->ctx, s->drops, s->drop_cap * sizeof(bobc_drop_spec_t), ncap * sizeof(bobc_drop_spec_t));
        if (!nd) return false;
        s->drops = nd;
        s->drop_cap = ncap;
    }
    s->drops[s->drop_count++] = *spec;
    return true;
}

bool bobc_scene_add_warning(bobc_scene_t *s, const char *msg) {
    if (!s || !msg) return false;
    char *copy = bobc_strdup(s->ctx, msg);
    if (!copy) return false;
    char **nw = (char **)bobc_realloc(s->ctx, s->warnings,
                                      s->warning_count * sizeof(char *),
                                      (s->warning_count + 1) * sizeof(char *));
    if (!nw) { bobc_free(s->ctx, copy, strlen(copy) + 1); return false; }
    s->warnings = nw;
    s->warnings[s->warning_count++] = copy;
    return true;
}

bool bobc_scene_add_log(bobc_scene_t *s, const char *msg) {
    if (!s || !msg) return false;
    char *copy = bobc_strdup(s->ctx, msg);
    if (!copy) return false;
    char **nl = (char **)bobc_realloc(s->ctx, s->logs,
                                      s->log_count * sizeof(char *),
                                      (s->log_count + 1) * sizeof(char *));
    if (!nl) { bobc_free(s->ctx, copy, strlen(copy) + 1); return false; }
    s->logs = nl;
    s->logs[s->log_count++] = copy;
    return true;
}

bool bobc_scene_set_part(bobc_scene_t *s, const char *name, bobc_mesh_t *mesh, double eval_ms) {
    if (!s || !name || !mesh) return false;
    for (size_t i = 0; i < s->part_count; ++i) {
        if (strcmp(s->parts[i].name, name) == 0) {
            bobc_mesh_t *old = s->parts[i].mesh;
            s->parts[i].mesh = bobc_mesh_retain(mesh);
            bobc_mesh_release(old);
            s->parts[i].report_valid = false;
            s->parts[i].report.eval_ms = eval_ms;
            s->last_part_idx = i;
            return true;
        }
    }
    if (s->part_count == s->part_cap) {
        size_t ncap = s->part_cap ? s->part_cap * 2u : 16u;
        bobc_scene_part_t *np = (bobc_scene_part_t *)bobc_realloc(
            s->ctx, s->parts, s->part_cap * sizeof(bobc_scene_part_t),
            ncap * sizeof(bobc_scene_part_t));
        if (!np) return false;
        s->parts = np;
        s->part_cap = ncap;
    }
    bobc_scene_part_t *p = &s->parts[s->part_count];
    memset(p, 0, sizeof(*p));
    size_t nlen = strlen(name);
    if (nlen >= sizeof(p->name)) nlen = sizeof(p->name) - 1;
    memcpy(p->name, name, nlen);
    p->name[nlen] = '\0';
    p->mesh = bobc_mesh_retain(mesh);
    p->report_valid = false;
    p->report.eval_ms = eval_ms;
    s->last_part_idx = s->part_count;
    s->part_count++;
    return true;
}

bool bobc_scene_del_part(bobc_scene_t *s, const char *name) {
    if (!s || !name) return false;
    for (size_t i = 0; i < s->part_count; ++i) {
        if (strcmp(s->parts[i].name, name) == 0) {
            bobc_mesh_release(s->parts[i].mesh);
            if (i + 1 < s->part_count) {
                memmove(&s->parts[i], &s->parts[i + 1], (s->part_count - i - 1) * sizeof(bobc_scene_part_t));
            }
            s->part_count--;
            if (s->last_part_idx >= s->part_count && s->part_count > 0) {
                s->last_part_idx = s->part_count - 1;
            }
            return true;
        }
    }
    return false;
}

bool bobc_scene_autofix(
    bobc_ctx_t *ctx, bobc_scene_t *s, double ground_tol,
    uint32_t *out_repaired, double *out_ground_shift)
{
    if (out_repaired) *out_repaired = 0u;
    if (out_ground_shift) *out_ground_shift = 0.0;
    if (!ctx || !s || s->part_count == 0u) return false;

    uint32_t repaired = 0u;
    bobc_part_report_t rep;

    /* Pass 1: repair any non-watertight mesh parts in place */
    for (size_t i = 0; i < s->part_count; ++i) {
        bobc_scene_part_t *pt = &s->parts[i];
        bobc_mesh_t *m = pt->mesh;
        if (!m || m->tri_count == 0u) continue;
        bobc_scene_part_report(s, i, &rep);
        if (!pt->report.watertight) {
            bobc_mesh_t *fixed = bobc_op_repair(ctx, m, 1e-6);
            if (fixed) {
                bobc_mesh_release(m);
                pt->mesh = fixed;
                pt->report_valid = false;
                bobc_scene_part_report(s, i, &rep);
                repaired++;
            }
        }
    }

    /* Pass 2: compute exact solid ground contact min_z and seat to z=0 if outside tolerance */
    uint32_t mesh_parts = 0u;
    double min_z = 1e30;
    for (size_t i = 0; i < s->part_count; ++i) {
        bobc_scene_part_t *pt = &s->parts[i];
        const bobc_mesh_t *m = pt->mesh;
        if (!m || m->tri_count == 0u) continue;
        bobc_scene_part_report(s, i, &rep);
        mesh_parts++;
        if (m->mat.color[3] > 0.01f && pt->report.bbox_min[2] < min_z) {
            min_z = pt->report.bbox_min[2];
        }
    }

    double dz = 0.0;
    if (mesh_parts > 0u && min_z < 1e29 && fabs(min_z) > ground_tol) {
        dz = -min_z;
        bobc_rig_t *shifted_rigs[64];
        size_t shifted_rig_count = 0u;

        for (size_t i = 0; i < s->part_count; ++i) {
            bobc_scene_part_t *pt = &s->parts[i];
            bobc_mesh_t *m = pt->mesh;
            if (!m) continue;
            if (m->refcount > 1u) {
                bobc_mesh_t *cp = bobc_mesh_clone(m);
                if (!cp) continue;
                bobc_mesh_release(m);
                pt->mesh = cp;
                m = cp;
            }
            if (m->instance_count > 0u && m->instances) {
                for (uint32_t ii = 0; ii < m->instance_count; ++ii) {
                    m->instances[ii].pos[2] += (float)dz;
                }
            } else {
                for (uint32_t v = 0; v < m->vert_count; ++v) {
                    m->vz[v] += dz;
                }
            }
            if (m->has_custom_pivot || m->is_anchor) {
                m->custom_pivot[2] += dz;
            }
            if (m->bound_rig) {
                bool seen = false;
                for (size_t r = 0; r < shifted_rig_count; ++r) {
                    if (shifted_rigs[r] == m->bound_rig) { seen = true; break; }
                }
                if (!seen) {
                    if (shifted_rig_count < 64u) shifted_rigs[shifted_rig_count++] = m->bound_rig;
                    for (uint32_t b = 0; b < m->bound_rig->bone_count; ++b) {
                        m->bound_rig->bones[b].head[2] += dz;
                        m->bound_rig->bones[b].tail[2] += dz;
                        m->bound_rig->bones[b].posed_head[2] += dz;
                        m->bound_rig->bones[b].posed_tail[2] += dz;
                    }
                    m->bound_rig->root_move[2] += dz;
                }
            }
            bobc_mesh_update_bbox(m);
            pt->report_valid = false;
            bobc_scene_part_report(s, i, &rep);
        }

        for (size_t ai = 0; ai < s->anim_track_count; ++ai) {
            bobc_anim_track_t *tr = &s->anim_tracks[ai];
            if (!tr->relative && tr->path == BOBC_ANIM_PATH_TRANSLATION && tr->vals) {
                for (uint32_t k = 0; k < tr->count; ++k) {
                    tr->vals[(size_t)k * 3u + 2u] += dz;
                }
            }
        }
    }

    if (out_repaired) *out_repaired = repaired;
    if (out_ground_shift) *out_ground_shift = dz;
    return (repaired > 0u || fabs(dz) > 0.0);
}

/* =========================================================================
 * Document Lifecycle & Revisioned Edits
 * ========================================================================= */

bobc_doc_t *bobc_doc_create(bobc_ctx_t *ctx) {
    if (!ctx) return NULL;
    bobc_doc_t *d = (bobc_doc_t *)bobc_calloc(ctx, 1, sizeof(bobc_doc_t));
    if (!d) return NULL;
    d->ctx = ctx;
    return d;
}

void bobc_doc_destroy(bobc_doc_t *doc) {
    if (!doc) return;
    bobc_ctx_t *ctx = doc->ctx;
    if (doc->source) bobc_free(ctx, doc->source, doc->source_len + 1);
    if (doc->overrides) bobc_free(ctx, doc->overrides, doc->override_count * sizeof(bobc_override_t));
    for (size_t i = 0; i < doc->checkpoint_count; ++i) {
        if (doc->checkpoints[i].source) {
            bobc_free(ctx, doc->checkpoints[i].source, doc->checkpoints[i].source_len + 1);
        }
    }
    if (doc->checkpoints) bobc_free(ctx, doc->checkpoints, doc->checkpoint_cap * sizeof(bobc_checkpoint_t));
    if (doc->committed_scene) bobc_scene_destroy(doc->committed_scene);
    if (doc->diags) bobc_free(ctx, doc->diags, doc->diag_cap * sizeof(bobc_diag_t));
    bobc_free(ctx, doc, sizeof(bobc_doc_t));
}

bool bobc_doc_push_diag(bobc_doc_t *doc, bobc_status_t code, uint32_t line, uint32_t col,
                        bool is_warning, const char *msg, const char *hint) {
    if (!doc) return false;
    if (doc->diag_count == doc->diag_cap) {
        size_t ncap = doc->diag_cap ? doc->diag_cap * 2u : 8u;
        bobc_diag_t *nd = (bobc_diag_t *)bobc_realloc(
            doc->ctx, doc->diags, doc->diag_cap * sizeof(bobc_diag_t), ncap * sizeof(bobc_diag_t));
        if (!nd) return false;
        doc->diags = nd;
        doc->diag_cap = ncap;
    }
    bobc_diag_t *dg = &doc->diags[doc->diag_count++];
    memset(dg, 0, sizeof(*dg));
    dg->code = code;
    dg->line = line;
    dg->col = col;
    dg->end_line = line;
    dg->end_col = col + 1;
    dg->is_warning = is_warning;
    if (msg) {
        size_t n = strlen(msg);
        if (n >= sizeof(dg->message)) n = sizeof(dg->message) - 1;
        memcpy(dg->message, msg, n);
    }
    if (hint) {
        size_t n = strlen(hint);
        if (n >= sizeof(dg->hint)) n = sizeof(dg->hint) - 1;
        memcpy(dg->hint, hint, n);
    }
    return true;
}

bobc_status_t bobc_doc_set_source(bobc_doc_t *doc, const char *source, size_t len) {
    if (!doc || (!source && len > 0)) return BOBC_ERR_INVALID_ARG;
    char *copy = (char *)bobc_alloc(doc->ctx, len + 1);
    if (!copy) return BOBC_ERR_OOM;
    if (len > 0) memcpy(copy, source, len);
    copy[len] = '\0';
    if (doc->source) bobc_free(doc->ctx, doc->source, doc->source_len + 1);
    doc->source = copy;
    doc->source_len = len;
    doc->revision++;
    return BOBC_OK;
}

bobc_status_t bobc_doc_apply_edit(bobc_doc_t *doc, const char *old_text, const char *new_text) {
    if (!doc || !old_text || !new_text || !doc->source) return BOBC_ERR_INVALID_ARG;
    size_t old_len = strlen(old_text);
    size_t new_len = strlen(new_text);
    if (old_len == 0) return BOBC_ERR_INVALID_ARG;

    const char *first = strstr(doc->source, old_text);
    if (!first) {
        bobc_doc_push_diag(doc, BOBC_ERR_EVAL, 1, 1, false, "edit old_text not found in document", "ensure old_text appears exactly once");
        return BOBC_ERR_EVAL;
    }
    if (strstr(first + old_len, old_text) != NULL) {
        bobc_doc_push_diag(doc, BOBC_ERR_EVAL, 1, 1, false, "edit old_text matches multiple times", "provide more surrounding context");
        return BOBC_ERR_EVAL;
    }

    size_t prefix = (size_t)(first - doc->source);
    size_t suffix = doc->source_len - prefix - old_len;
    size_t total = prefix + new_len + suffix;
    char *buf = (char *)bobc_alloc(doc->ctx, total + 1);
    if (!buf) return BOBC_ERR_OOM;
    if (prefix) memcpy(buf, doc->source, prefix);
    if (new_len) memcpy(buf + prefix, new_text, new_len);
    if (suffix) memcpy(buf + prefix + new_len, first + old_len, suffix);
    buf[total] = '\0';

    bobc_free(doc->ctx, doc->source, doc->source_len + 1);
    doc->source = buf;
    doc->source_len = total;
    doc->revision++;
    return BOBC_OK;
}

bobc_status_t bobc_doc_set_override(bobc_doc_t *doc, const char *name, const char *expr) {
    if (!doc || !name || !expr) return BOBC_ERR_INVALID_ARG;
    for (size_t i = 0; i < doc->override_count; ++i) {
        if (strcmp(doc->overrides[i].name, name) == 0) {
            snprintf(doc->overrides[i].expr, sizeof(doc->overrides[i].expr), "%s", expr);
            doc->revision++;
            return BOBC_OK;
        }
    }
    bobc_override_t *no = (bobc_override_t *)bobc_realloc(
        doc->ctx, doc->overrides,
        doc->override_count * sizeof(bobc_override_t),
        (doc->override_count + 1) * sizeof(bobc_override_t));
    if (!no) return BOBC_ERR_OOM;
    doc->overrides = no;
    memset(&doc->overrides[doc->override_count], 0, sizeof(bobc_override_t));
    snprintf(doc->overrides[doc->override_count].name, sizeof(doc->overrides[doc->override_count].name), "%s", name);
    snprintf(doc->overrides[doc->override_count].expr, sizeof(doc->overrides[doc->override_count].expr), "%s", expr);
    doc->override_count++;
    doc->revision++;
    return BOBC_OK;
}

void bobc_doc_clear_overrides(bobc_doc_t *doc) {
    if (!doc) return;
    if (doc->overrides) {
        bobc_free(doc->ctx, doc->overrides, doc->override_count * sizeof(bobc_override_t));
        doc->overrides = NULL;
        doc->override_count = 0;
        doc->revision++;
    }
}

uint64_t bobc_doc_revision(const bobc_doc_t *doc) { return doc ? doc->revision : 0; }
uint64_t bobc_doc_valid_revision(const bobc_doc_t *doc) { return doc ? doc->valid_revision : 0; }

bobc_status_t bobc_doc_checkpoint(bobc_doc_t *doc, const char *tag) {
    if (!doc) return BOBC_ERR_INVALID_ARG;
    if (doc->checkpoint_count == doc->checkpoint_cap) {
        size_t ncap = doc->checkpoint_cap ? doc->checkpoint_cap * 2u : 8u;
        bobc_checkpoint_t *nc = (bobc_checkpoint_t *)bobc_realloc(
            doc->ctx, doc->checkpoints,
            doc->checkpoint_cap * sizeof(bobc_checkpoint_t),
            ncap * sizeof(bobc_checkpoint_t));
        if (!nc) return BOBC_ERR_OOM;
        doc->checkpoints = nc;
        doc->checkpoint_cap = ncap;
    }
    bobc_checkpoint_t *cp = &doc->checkpoints[doc->checkpoint_count];
    memset(cp, 0, sizeof(*cp));
    if (tag) snprintf(cp->tag, sizeof(cp->tag), "%s", tag);
    if (doc->source) {
        cp->source = (char *)bobc_alloc(doc->ctx, doc->source_len + 1);
        if (!cp->source) return BOBC_ERR_OOM;
        memcpy(cp->source, doc->source, doc->source_len + 1);
        cp->source_len = doc->source_len;
    }
    cp->revision = doc->revision;
    doc->checkpoint_count++;
    return BOBC_OK;
}

bobc_status_t bobc_doc_rollback(bobc_doc_t *doc, const char *tag) {
    if (!doc || doc->checkpoint_count == 0) return BOBC_ERR_INVALID_ARG;
    size_t idx = doc->checkpoint_count - 1;
    if (tag && tag[0]) {
        bool found = false;
        for (size_t i = doc->checkpoint_count; i > 0; --i) {
            if (strcmp(doc->checkpoints[i - 1].tag, tag) == 0) {
                idx = i - 1;
                found = true;
                break;
            }
        }
        if (!found) return BOBC_ERR_INVALID_ARG;
    }
    bobc_checkpoint_t cp = doc->checkpoints[idx];
    bobc_status_t st = bobc_doc_set_source(doc, cp.source ? cp.source : "", cp.source_len);
    if (st != BOBC_OK) return st;
    for (size_t i = idx; i < doc->checkpoint_count; ++i) {
        if (doc->checkpoints[i].source) {
            bobc_free(doc->ctx, doc->checkpoints[i].source, doc->checkpoints[i].source_len + 1);
        }
    }
    doc->checkpoint_count = idx;
    return BOBC_OK;
}

bobc_status_t bobc_doc_eval(bobc_doc_t *doc, const bobc_eval_opts_t *opts, bobc_job_t *job) {
    if (!doc) return BOBC_ERR_INVALID_ARG;
    uint64_t eval_rev = doc->revision;

    if (job && (bobc_job_is_canceled(job) || (job->expected_revision != 0 && job->expected_revision != eval_rev))) {
        return BOBC_ERR_CANCELED;
    }
    doc->diag_count = 0;

    bobc_eval_opts_t local_opts = opts ? *opts : bobc_eval_opts_default();
    bobc_scene_t *candidate = NULL;
    bobc_status_t st = bobc_lang_eval_doc(doc, &local_opts, job, &candidate);

    if (doc->revision != eval_rev ||
        (job && (bobc_job_is_canceled(job) || (job->expected_revision != 0 && job->expected_revision != doc->revision)))) {
        if (candidate) bobc_scene_destroy(candidate);
        return BOBC_ERR_CANCELED;
    }

    if (st != BOBC_OK || !candidate) {
        /* Transactional guarantee: preserve doc->committed_scene untouched! */
        if (candidate) bobc_scene_destroy(candidate);
        return st != BOBC_OK ? st : BOBC_ERR_EVAL;
    }

    /* Commit candidate scene atomically */
    if (doc->committed_scene) bobc_scene_destroy(doc->committed_scene);
    doc->committed_scene = candidate;
    doc->valid_revision = eval_rev;
    return BOBC_OK;
}

const bobc_scene_t *bobc_doc_scene(const bobc_doc_t *doc) {
    return doc ? doc->committed_scene : NULL;
}

size_t bobc_doc_diag_count(const bobc_doc_t *doc) { return doc ? doc->diag_count : 0; }
const bobc_diag_t *bobc_doc_diag_at(const bobc_doc_t *doc, size_t idx) {
    if (!doc || idx >= doc->diag_count) return NULL;
    return &doc->diags[idx];
}

/* =========================================================================
 * Scene Inspection & Queries
 * ========================================================================= */

size_t bobc_scene_part_count(const bobc_scene_t *scene) { return scene ? scene->part_count : 0; }

bobc_status_t bobc_scene_part_report(const bobc_scene_t *scene, size_t idx, bobc_part_report_t *out) {
    if (!scene || !out || idx >= scene->part_count) return BOBC_ERR_INVALID_ARG;
    bobc_scene_part_t *p = &((bobc_scene_t *)scene)->parts[idx];
    if (!p->report_valid) {
        double saved_ms = p->report.eval_ms;
        bobc_status_t st = bobc_kernel_compute_invariants(scene->ctx, p->mesh, p->name, &p->report);
        if (st != BOBC_OK) return st;
        if (p->mesh && p->mesh->instance_count > 0u && p->mesh->instances && p->mesh->vert_count > 0u) {
            bobc_mesh_update_bbox(p->mesh);
            double imn[3] = { 1e30, 1e30, 1e30 };
            double imx[3] = { -1e30, -1e30, -1e30 };
            for (uint32_t ii = 0; ii < p->mesh->instance_count; ++ii) {
                double mat[12];
                bobc_instance_matrix(&p->mesh->instances[ii], mat);
                for (int c = 0; c < 8; ++c) {
                    double x = (c & 1) ? p->mesh->bbox_max[0] : p->mesh->bbox_min[0];
                    double y = (c & 2) ? p->mesh->bbox_max[1] : p->mesh->bbox_min[1];
                    double z = (c & 4) ? p->mesh->bbox_max[2] : p->mesh->bbox_min[2];
                    double wx = mat[0]*x + mat[1]*y + mat[2]*z + mat[3];
                    double wy = mat[4]*x + mat[5]*y + mat[6]*z + mat[7];
                    double wz = mat[8]*x + mat[9]*y + mat[10]*z + mat[11];
                    if (wx < imn[0]) imn[0] = wx;
                    if (wy < imn[1]) imn[1] = wy;
                    if (wz < imn[2]) imn[2] = wz;
                    if (wx > imx[0]) imx[0] = wx;
                    if (wy > imx[1]) imx[1] = wy;
                    if (wz > imx[2]) imx[2] = wz;
                }
            }
            for (int k = 0; k < 3; ++k) {
                p->report.bbox_min[k] = imn[k];
                p->report.bbox_max[k] = imx[k];
            }
        }
        p->report.eval_ms = saved_ms;
        p->report_valid = true;
    }
    *out = p->report;
    return BOBC_OK;
}

bobc_status_t bobc_scene_find_part(const bobc_scene_t *scene, const char *name, size_t *out_idx) {
    if (!scene || !name || !out_idx) return BOBC_ERR_INVALID_ARG;
    for (size_t i = 0; i < scene->part_count; ++i) {
        if (strcmp(scene->parts[i].name, name) == 0) {
            *out_idx = i;
            return BOBC_OK;
        }
    }
    return BOBC_ERR_INVALID_HANDLE;
}

size_t bobc_scene_last_part_index(const bobc_scene_t *scene) { return scene ? scene->last_part_idx : 0; }
bobc_unit_t bobc_scene_unit(const bobc_scene_t *scene) { return scene ? scene->unit : BOBC_UNIT_M; }
double bobc_scene_eval_ms(const bobc_scene_t *scene) { return scene ? scene->eval_ms : 0.0; }
size_t bobc_scene_warning_count(const bobc_scene_t *scene) { return scene ? scene->warning_count : 0; }
const char *bobc_scene_warning_at(const bobc_scene_t *scene, size_t idx) {
    return (scene && idx < scene->warning_count) ? scene->warnings[idx] : NULL;
}
size_t bobc_scene_log_count(const bobc_scene_t *scene) { return scene ? scene->log_count : 0; }
const char *bobc_scene_log_at(const bobc_scene_t *scene, size_t idx) {
    return (scene && idx < scene->log_count) ? scene->logs[idx] : NULL;
}

bobc_status_t bobc_scene_bounds(const bobc_scene_t *scene, double out_min[3], double out_max[3]) {
    if (!scene || !out_min || !out_max) return BOBC_ERR_INVALID_ARG;
    if (scene->part_count == 0) {
        out_min[0] = out_min[1] = out_min[2] = -0.5;
        out_max[0] = out_max[1] = out_max[2] = 0.5;
        return BOBC_OK;
    }
    bool first = true;
    for (size_t i = 0; i < scene->part_count; ++i) {
        bobc_mesh_t *m = scene->parts[i].mesh;
        if (!m || m->vert_count == 0) continue;
        bobc_mesh_update_bbox(m);
        if (m->instance_count > 0u && m->instances) {
            for (uint32_t ii = 0; ii < m->instance_count; ++ii) {
                double mat[12];
                bobc_instance_matrix(&m->instances[ii], mat);
                for (int c = 0; c < 8; ++c) {
                    double x = (c & 1) ? m->bbox_max[0] : m->bbox_min[0];
                    double y = (c & 2) ? m->bbox_max[1] : m->bbox_min[1];
                    double z = (c & 4) ? m->bbox_max[2] : m->bbox_min[2];
                    double wx = mat[0]*x + mat[1]*y + mat[2]*z + mat[3];
                    double wy = mat[4]*x + mat[5]*y + mat[6]*z + mat[7];
                    double wz = mat[8]*x + mat[9]*y + mat[10]*z + mat[11];
                    if (first) {
                        out_min[0] = out_max[0] = wx;
                        out_min[1] = out_max[1] = wy;
                        out_min[2] = out_max[2] = wz;
                        first = false;
                    } else {
                        if (wx < out_min[0]) out_min[0] = wx;
                        if (wx > out_max[0]) out_max[0] = wx;
                        if (wy < out_min[1]) out_min[1] = wy;
                        if (wy > out_max[1]) out_max[1] = wy;
                        if (wz < out_min[2]) out_min[2] = wz;
                        if (wz > out_max[2]) out_max[2] = wz;
                    }
                }
            }
        } else if (first) {
            for (int k = 0; k < 3; ++k) { out_min[k] = m->bbox_min[k]; out_max[k] = m->bbox_max[k]; }
            first = false;
        } else {
            for (int k = 0; k < 3; ++k) {
                if (m->bbox_min[k] < out_min[k]) out_min[k] = m->bbox_min[k];
                if (m->bbox_max[k] > out_max[k]) out_max[k] = m->bbox_max[k];
            }
        }
    }
    if (first) {
        out_min[0] = out_min[1] = out_min[2] = -0.5;
        out_max[0] = out_max[1] = out_max[2] = 0.5;
    }
    return BOBC_OK;
}

bobc_status_t bobc_scene_default_camera(const bobc_scene_t *scene, bobc_camera_t *out_cam) {
    if (!scene || !out_cam) return BOBC_ERR_INVALID_ARG;
    if (scene->camera.valid) {
        *out_cam = scene->camera;
        return BOBC_OK;
    }
    double lo[3], hi[3];
    bobc_scene_bounds(scene, lo, hi);
    double cx = 0.5 * (lo[0] + hi[0]);
    double cy = 0.5 * (lo[1] + hi[1]);
    double cz = 0.5 * (lo[2] + hi[2]);
    double dx = hi[0] - lo[0], dy = hi[1] - lo[1], dz = hi[2] - lo[2];
    double diag = sqrt(dx * dx + dy * dy + dz * dz);
    if (diag < 1e-4) diag = 1.0;
    double dist = diag * 1.12;

    memset(out_cam, 0, sizeof(*out_cam));
    out_cam->look[0] = cx; out_cam->look[1] = cy; out_cam->look[2] = cz;
    out_cam->eye[0] = cx + dist * 0.62;
    out_cam->eye[1] = cy - dist * 0.88;
    out_cam->eye[2] = cz + dist * 0.56;
    out_cam->up[0] = 0.0; out_cam->up[1] = 0.0; out_cam->up[2] = 1.0;
    out_cam->fov_deg = 36.0;
    out_cam->valid = true;
    return BOBC_OK;
}

bobc_status_t bobc_scene_part_mesh_view(const bobc_scene_t *scene, size_t idx, bobc_mesh_view_t *out) {
    if (!scene || !out || idx >= scene->part_count) return BOBC_ERR_INVALID_ARG;
    const bobc_mesh_t *m = scene->parts[idx].mesh;
    if (!m) return BOBC_ERR_INVALID_HANDLE;
    out->vx = m->vx;
    out->vy = m->vy;
    out->vz = m->vz;
    out->tri_i0 = m->i0;
    out->tri_i1 = m->i1;
    out->tri_i2 = m->i2;
    out->uv_u = m->uv_u;
    out->uv_v = m->uv_v;
    out->vert_count = m->vert_count;
    out->tri_count = m->tri_count;
    for (int k = 0; k < 4; ++k) out->base_color[k] = m->mat.color[k];
    out->metallic = m->mat.metallic;
    out->roughness = m->mat.roughness;
    return BOBC_OK;
}

/* =========================================================================
 * Job Management
 * ========================================================================= */

bobc_job_t *bobc_job_create(bobc_ctx_t *ctx, uint64_t expected_revision) {
    bobc_job_t *j = (bobc_job_t *)bobc_calloc(ctx, 1, sizeof(bobc_job_t));
    if (!j) return NULL;
    j->ctx = ctx;
    j->expected_revision = expected_revision;
    return j;
}

void bobc_job_destroy(bobc_job_t *job) {
    if (!job) return;
    bobc_free(job->ctx, job, sizeof(bobc_job_t));
}

void bobc_job_cancel(bobc_job_t *job) {
    if (job) BOBC_ATOMIC_STORE_I32(&job->canceled, 1);
}

bool bobc_job_is_canceled(const bobc_job_t *job) {
    return job ? (BOBC_ATOMIC_LOAD_I32((int *)&job->canceled) != 0) : false;
}

float bobc_job_progress(const bobc_job_t *job) {
    if (!job) return 0.0f;
    uint32_t bits = BOBC_ATOMIC_LOAD_U32((uint32_t *)&job->progress_bits);
    float f = 0.0f;
    memcpy(&f, &bits, sizeof(f));
    return f;
}

void bobc_job_set_progress_cb(bobc_job_t *job, bobc_progress_fn cb, void *user_data) {
    if (!job) return;
    job->cb = cb;
    job->cb_user = user_data;
}

/* =========================================================================
 * Report Formatting (Bob + Sculta compatible JSON & compact agent text)
 * ========================================================================= */

static bobc_status_t write_str(bobc_writer_t *w, const char *s) {
    return bobc_writer_write_all(w, (const uint8_t *)s, strlen(s));
}

static bobc_status_t write_json_str(bobc_writer_t *w, const char *s) {
    bobc_status_t st = write_str(w, "\"");
    if (st != BOBC_OK) return st;
    for (const char *p = s; *p; ++p) {
        if (*p == '"' || *p == '\\') {
            uint8_t esc[2] = { '\\', (uint8_t)*p };
            st = bobc_writer_write_all(w, esc, 2);
        } else if (*p == '\n') {
            st = write_str(w, "\\n");
        } else if (*p == '\r') {
            st = write_str(w, "\\r");
        } else if (*p == '\t') {
            st = write_str(w, "\\t");
        } else {
            uint8_t ch = (uint8_t)*p;
            st = bobc_writer_write_all(w, &ch, 1);
        }
        if (st != BOBC_OK) return st;
    }
    return write_str(w, "\"");
}

bobc_status_t bobc_scene_format_report(
    const bobc_scene_t *scene,
    bool json,
    bool full,
    bool critique,
    bobc_writer_t *writer)
{
    if (!scene || !writer) return BOBC_ERR_INVALID_ARG;
    char buf[512];
    bobc_status_t st;

    if (json || full) {
        snprintf(buf, sizeof(buf), "{\"ok\":true,\"elapsed_ms\":%.4f,\"unit\":\"%s\",\"parts\":{",
                 scene->eval_ms, bobc_unit_name(scene->unit));
        if ((st = write_str(writer, buf)) != BOBC_OK) return st;

        for (size_t i = 0; i < scene->part_count; ++i) {
            const bobc_mesh_t *pm = scene->parts[i].mesh;
            if (pm && pm->is_anchor && pm->tri_count == 0) {
                if (i > 0) { if ((st = write_str(writer, ",")) != BOBC_OK) return st; }
                if ((st = write_json_str(writer, scene->parts[i].name)) != BOBC_OK) return st;
                snprintf(buf, sizeof(buf),
                    ":{\"anchor\":true,\"faces\":0,\"watertight\":true,"
                    "\"pivot\":[%.6g,%.6g,%.6g],\"node_rot_deg\":[%.6g,%.6g,%.6g]",
                    pm->custom_pivot[0], pm->custom_pivot[1], pm->custom_pivot[2],
                    pm->node_rot_deg[0], pm->node_rot_deg[1], pm->node_rot_deg[2]);
                if ((st = write_str(writer, buf)) != BOBC_OK) return st;
                if (pm->node_parent[0]) {
                    if ((st = write_str(writer, ",\"parent\":")) != BOBC_OK) return st;
                    if ((st = write_json_str(writer, pm->node_parent)) != BOBC_OK) return st;
                }
                if ((st = write_str(writer, "}")) != BOBC_OK) return st;
                continue;
            }
            bobc_part_report_t r;
            if ((st = bobc_scene_part_report(scene, i, &r)) != BOBC_OK) return st;
            if (i > 0) { if ((st = write_str(writer, ",")) != BOBC_OK) return st; }
            if ((st = write_json_str(writer, r.name)) != BOBC_OK) return st;
            if (full) {
                snprintf(buf, sizeof(buf),
                    ":{\"verts\":%u,\"faces\":%u,\"tris\":%u,\"watertight\":%s,"
                    "\"components\":%u,\"genus\":%d,\"volume\":%.12g,\"signed_volume\":%.12g,"
                    "\"surface_area\":%.12g,\"boundary_edges\":%u,\"non_manifold_edges\":%u,"
                    "\"bbox_min\":[%.12g,%.12g,%.12g],\"bbox_max\":[%.12g,%.12g,%.12g],"
                    "\"eval_ms\":%.4f",
                    r.verts, r.faces, r.tris, r.watertight ? "true" : "false",
                    r.components, r.genus, r.volume, r.signed_volume,
                    r.surface_area, r.boundary_edges, r.non_manifold_edges,
                    r.bbox_min[0], r.bbox_min[1], r.bbox_min[2],
                    r.bbox_max[0], r.bbox_max[1], r.bbox_max[2], r.eval_ms);
            } else {
                snprintf(buf, sizeof(buf),
                    ":{\"faces\":%u,\"watertight\":%s,\"components\":%u,\"genus\":%d,"
                    "\"volume\":%.4f,\"bbox_min\":[%.4f,%.4f,%.4f],\"bbox_max\":[%.4f,%.4f,%.4f]",
                    r.faces, r.watertight ? "true" : "false", r.components, r.genus,
                    r.volume, r.bbox_min[0], r.bbox_min[1], r.bbox_min[2],
                    r.bbox_max[0], r.bbox_max[1], r.bbox_max[2]);
            }
            if ((st = write_str(writer, buf)) != BOBC_OK) return st;
            if (!r.watertight) {
                snprintf(buf, sizeof(buf), ",\"boundary_edges\":%u,\"non_manifold_edges\":%u",
                         r.boundary_edges, r.non_manifold_edges);
                if ((st = write_str(writer, buf)) != BOBC_OK) return st;
                if (r.has_open_at) {
                    snprintf(buf, sizeof(buf), ",\"open_at\":[%.4f,%.4f,%.4f]",
                             r.open_at[0], r.open_at[1], r.open_at[2]);
                    if ((st = write_str(writer, buf)) != BOBC_OK) return st;
                }
            }
            if (r.material[0]) {
                if ((st = write_str(writer, ",\"material\":")) != BOBC_OK) return st;
                if ((st = write_json_str(writer, r.material)) != BOBC_OK) return st;
            }
            if (pm && pm->node_parent[0]) {
                if ((st = write_str(writer, ",\"parent\":")) != BOBC_OK) return st;
                if ((st = write_json_str(writer, pm->node_parent)) != BOBC_OK) return st;
            }
            if (pm && pm->has_custom_pivot) {
                snprintf(buf, sizeof(buf), ",\"pivot\":[%.6g,%.6g,%.6g]",
                         pm->custom_pivot[0], pm->custom_pivot[1], pm->custom_pivot[2]);
                if ((st = write_str(writer, buf)) != BOBC_OK) return st;
            }
            if (critique) {
                snprintf(buf, sizeof(buf), ",\"min_wall_thickness\":%.4f,\"bores\":%u,\"planar_faces\":%u",
                         r.min_wall_thickness, r.bore_count, r.planar_faces);
                if ((st = write_str(writer, buf)) != BOBC_OK) return st;
            }
            if ((st = write_str(writer, "}")) != BOBC_OK) return st;
        }
        if ((st = write_str(writer, "}")) != BOBC_OK) return st;

        if (scene->warning_count > 0) {
            if ((st = write_str(writer, ",\"warnings\":[")) != BOBC_OK) return st;
            for (size_t i = 0; i < scene->warning_count; ++i) {
                if (i > 0) { if ((st = write_str(writer, ",")) != BOBC_OK) return st; }
                if ((st = write_json_str(writer, scene->warnings[i])) != BOBC_OK) return st;
            }
            if ((st = write_str(writer, "]")) != BOBC_OK) return st;
        }
        if (scene->log_count > 0) {
            if ((st = write_str(writer, ",\"log\":[")) != BOBC_OK) return st;
            for (size_t i = 0; i < scene->log_count; ++i) {
                if (i > 0) { if ((st = write_str(writer, ",")) != BOBC_OK) return st; }
                if ((st = write_json_str(writer, scene->logs[i])) != BOBC_OK) return st;
            }
            if ((st = write_str(writer, "]")) != BOBC_OK) return st;
        }
        return write_str(writer, "}\n");
    }

    /* Compact human/agent text report matching Bob's format */
    for (size_t i = 0; i < scene->warning_count; ++i) {
        snprintf(buf, sizeof(buf), "warning: %s\n", scene->warnings[i]);
        if ((st = write_str(writer, buf)) != BOBC_OK) return st;
    }
    for (size_t i = 0; i < scene->log_count; ++i) {
        snprintf(buf, sizeof(buf), "%s\n", scene->logs[i]);
        if ((st = write_str(writer, buf)) != BOBC_OK) return st;
    }
    for (size_t i = 0; i < scene->part_count; ++i) {
        const bobc_mesh_t *pm = scene->parts[i].mesh;
        if (pm && pm->is_anchor && pm->tri_count == 0) {
            snprintf(buf, sizeof(buf), "- %s: ANCHOR pivot=[%.4g,%.4g,%.4g]",
                     scene->parts[i].name,
                     pm->custom_pivot[0], pm->custom_pivot[1], pm->custom_pivot[2]);
            if ((st = write_str(writer, buf)) != BOBC_OK) return st;
            if (pm->node_parent[0]) {
                snprintf(buf, sizeof(buf), " parent=%s", pm->node_parent);
                if ((st = write_str(writer, buf)) != BOBC_OK) return st;
            }
            if ((st = write_str(writer, "\n")) != BOBC_OK) return st;
            continue;
        }
        bobc_part_report_t r;
        if ((st = bobc_scene_part_report(scene, i, &r)) != BOBC_OK) return st;
        snprintf(buf, sizeof(buf), "- %s: F=%u WT=%s", r.name, r.faces, r.watertight ? "ok" : "NO");
        if ((st = write_str(writer, buf)) != BOBC_OK) return st;
        if (!r.watertight) {
            snprintf(buf, sizeof(buf), " NM=%u B=%u", r.non_manifold_edges, r.boundary_edges);
            if ((st = write_str(writer, buf)) != BOBC_OK) return st;
        }
        if (r.components != 1) {
            snprintf(buf, sizeof(buf), " pieces=%u", r.components);
            if ((st = write_str(writer, buf)) != BOBC_OK) return st;
        }
        if (r.genus != 0) {
            snprintf(buf, sizeof(buf), " g=%d", r.genus);
            if ((st = write_str(writer, buf)) != BOBC_OK) return st;
        }
        snprintf(buf, sizeof(buf), " vol=%.4f bbox=[%.4g,%.4g,%.4g]..[%.4g,%.4g,%.4g]",
                 r.volume, r.bbox_min[0], r.bbox_min[1], r.bbox_min[2],
                 r.bbox_max[0], r.bbox_max[1], r.bbox_max[2]);
        if ((st = write_str(writer, buf)) != BOBC_OK) return st;
        if (critique) {
            snprintf(buf, sizeof(buf), " wall~%.3g bores=%u planes=%u",
                     r.min_wall_thickness, r.bore_count, r.planar_faces);
            if ((st = write_str(writer, buf)) != BOBC_OK) return st;
        }
        if ((st = write_str(writer, "\n")) != BOBC_OK) return st;
    }
    return BOBC_OK;
}

bobc_status_t bobc_render_rgba8(
    bobc_ctx_t *ctx,
    const bobc_scene_t *scene,
    const bobc_render_opts_t *opts,
    bobc_job_t *job,
    uint8_t *out_rgba8)
{
    if (!ctx || !scene || !out_rgba8) return BOBC_ERR_INVALID_ARG;
    bobc_render_opts_t o = opts ? *opts : bobc_render_opts_default();
    if (o.width == 0 || o.height == 0 || o.width > 8192 || o.height > 4096) return BOBC_ERR_INVALID_ARG;
    if (o.mode == BOBC_RENDER_PATHTRACE) {
        return bobc_render_pathtrace_rgba8(ctx, scene, &o, job, out_rgba8);
    }
    return bobc_render_draft_rgba8(ctx, scene, &o, job, out_rgba8);
}
