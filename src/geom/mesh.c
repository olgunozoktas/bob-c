#include "core/internal.h"

/* =========================================================================
 * Material Presets (Bob v1.3.3 compatible + CSS hex & colour-word tinting)
 * ========================================================================= */

void bobc_material_default(bobc_material_t *m) {
    memset(m, 0, sizeof(*m));
    m->color[0] = 0.72f; m->color[1] = 0.74f; m->color[2] = 0.78f; m->color[3] = 1.0f;
    m->color2[0] = 0.35f; m->color2[1] = 0.37f; m->color2[2] = 0.40f; m->color2[3] = 1.0f;
    m->metallic = 0.0f;
    m->roughness = 0.45f;
    m->ior = 1.5f;
    m->atten_color[0] = 1.0f; m->atten_color[1] = 1.0f; m->atten_color[2] = 1.0f;
    m->irid_ior = 1.3f;
    m->irid_thickness = 380.0f;
    m->dispersion = 0.0f;
    m->spec_factor = 1.0f;
    m->spec_color[0] = 1.0f; m->spec_color[1] = 1.0f; m->spec_color[2] = 1.0f;
    m->diffuse_trans = 0.0f;
    m->diffuse_trans_color[0] = 1.0f; m->diffuse_trans_color[1] = 1.0f; m->diffuse_trans_color[2] = 1.0f;
    m->has_diffuse_trans_color = false;
    m->unlit = false;
    m->uv_offset[0] = 0.0f; m->uv_offset[1] = 0.0f;
    m->uv_scale[0] = 1.0f; m->uv_scale[1] = 1.0f;
    m->uv_rot_deg = 0.0f;
    m->clearcoat_roughness = -1.0f;
    m->sheen_roughness = -1.0f;
    m->sheen_color[0] = 1.0f; m->sheen_color[1] = 1.0f; m->sheen_color[2] = 1.0f;
    m->has_sheen_color = false;
    m->aniso_rot_deg = 0.0f;
    m->scale = 1.0f;
    m->is_set = false;
}

static bool is_mat_word_ch(char c) {
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9');
}

static bool str_contains_ci(const char *hay, const char *needle) {
    size_t nlen = strlen(needle);
    if (nlen == 0) return true;
    for (const char *p = hay; *p; ++p) {
        if (p > hay && is_mat_word_ch(p[-1])) continue;
        size_t i = 0;
        while (i < nlen && p[i]) {
            char a = p[i], b = needle[i];
            if (a >= 'A' && a <= 'Z') a = (char)(a + 32);
            if (b >= 'A' && b <= 'Z') b = (char)(b + 32);
            if (a != b) break;
            ++i;
        }
        if (i == nlen && !is_mat_word_ch(p[i])) return true;
    }
    return false;
}

void bobc_material_apply_preset(bobc_material_t *m, const char *name) {
    if (!m || !name) return;
    bobc_material_default(m);
    size_t n = strlen(name);
    if (n >= sizeof(m->name)) n = sizeof(m->name) - 1;
    memcpy(m->name, name, n);
    m->name[n] = '\0';
    m->is_set = true;

    if (str_contains_ci(name, "brushed_steel")) {
        m->color[0] = 0.76f; m->color[1] = 0.78f; m->color[2] = 0.80f;
        m->metallic = 1.0f; m->roughness = 0.28f; m->aniso = 0.75f;
    } else if (str_contains_ci(name, "steel")) {
        m->color[0] = 0.72f; m->color[1] = 0.74f; m->color[2] = 0.77f;
        m->metallic = 1.0f; m->roughness = 0.26f;
    } else if (str_contains_ci(name, "chrome")) {
        m->color[0] = 0.90f; m->color[1] = 0.92f; m->color[2] = 0.94f;
        m->metallic = 1.0f; m->roughness = 0.06f;
    } else if (str_contains_ci(name, "aluminum") || str_contains_ci(name, "aluminium")) {
        m->color[0] = 0.85f; m->color[1] = 0.87f; m->color[2] = 0.89f;
        m->metallic = 1.0f; m->roughness = 0.22f;
    } else if (str_contains_ci(name, "gold")) {
        m->color[0] = 0.95f; m->color[1] = 0.77f; m->color[2] = 0.34f;
        m->metallic = 1.0f; m->roughness = 0.18f;
    } else if (str_contains_ci(name, "brass")) {
        m->color[0] = 0.85f; m->color[1] = 0.68f; m->color[2] = 0.30f;
        m->metallic = 1.0f; m->roughness = 0.24f;
    } else if (str_contains_ci(name, "copper")) {
        m->color[0] = 0.88f; m->color[1] = 0.50f; m->color[2] = 0.36f;
        m->metallic = 1.0f; m->roughness = 0.22f;
    } else if (str_contains_ci(name, "glass")) {
        m->color[0] = 0.94f; m->color[1] = 0.98f; m->color[2] = 0.97f; m->color[3] = 0.25f;
        m->metallic = 0.0f; m->roughness = 0.03f; m->transmission = 0.92f; m->ior = 1.52f;
    } else if (str_contains_ci(name, "water")) {
        m->color[0] = 0.35f; m->color[1] = 0.68f; m->color[2] = 0.78f; m->color[3] = 0.35f;
        m->metallic = 0.0f; m->roughness = 0.02f; m->transmission = 0.90f; m->ior = 1.333f;
    } else if (str_contains_ci(name, "plastic")) {
        m->color[0] = 0.75f; m->color[1] = 0.75f; m->color[2] = 0.78f;
        m->metallic = 0.0f; m->roughness = 0.32f; m->clearcoat = 0.2f;
    } else if (str_contains_ci(name, "rubber")) {
        m->color[0] = 0.14f; m->color[1] = 0.14f; m->color[2] = 0.15f;
        m->metallic = 0.0f; m->roughness = 0.85f;
    } else if (str_contains_ci(name, "ceramic") || str_contains_ci(name, "porcelain")) {
        m->color[0] = 0.92f; m->color[1] = 0.91f; m->color[2] = 0.88f;
        m->metallic = 0.0f; m->roughness = 0.12f; m->clearcoat = 0.6f; m->subsurface = 0.15f;
    } else if (str_contains_ci(name, "walnut")) {
        m->color[0] = 0.36f; m->color[1] = 0.22f; m->color[2] = 0.13f;
        m->color2[0] = 0.24f; m->color2[1] = 0.14f; m->color2[2] = 0.08f;
        m->roughness = 0.42f; m->shader = BOBC_SHADER_WOOD;
    } else if (str_contains_ci(name, "wood") || str_contains_ci(name, "oak")) {
        m->color[0] = 0.62f; m->color[1] = 0.43f; m->color[2] = 0.24f;
        m->color2[0] = 0.44f; m->color2[1] = 0.28f; m->color2[2] = 0.14f;
        m->roughness = 0.50f; m->shader = BOBC_SHADER_WOOD;
    } else if (str_contains_ci(name, "marble")) {
        m->color[0] = 0.90f; m->color[1] = 0.89f; m->color[2] = 0.86f;
        m->color2[0] = 0.48f; m->color2[1] = 0.50f; m->color2[2] = 0.54f;
        m->roughness = 0.18f; m->subsurface = 0.25f; m->shader = BOBC_SHADER_MARBLE;
    } else if (str_contains_ci(name, "concrete") || str_contains_ci(name, "stone")) {
        m->color[0] = 0.55f; m->color[1] = 0.54f; m->color[2] = 0.52f;
        m->roughness = 0.88f; m->shader = BOBC_SHADER_NOISE;
    } else if (str_contains_ci(name, "fabric") || str_contains_ci(name, "cloth")) {
        m->color[0] = 0.45f; m->color[1] = 0.48f; m->color[2] = 0.55f;
        m->roughness = 0.92f; m->sheen = 0.6f;
    } else if (str_contains_ci(name, "neon")) {
        m->color[0] = 0.2f; m->color[1] = 0.95f; m->color[2] = 1.0f;
        m->emissive[0] = 0.2f; m->emissive[1] = 0.95f; m->emissive[2] = 1.0f;
        m->emission = 8.0f; m->roughness = 0.2f;
    } else if (str_contains_ci(name, "leather")) {
        m->color[0] = 0.34f; m->color[1] = 0.18f; m->color[2] = 0.11f;
        m->roughness = 0.55f; m->clearcoat = 0.15f;
    } else if (str_contains_ci(name, "skin")) {
        m->color[0] = 0.82f; m->color[1] = 0.60f; m->color[2] = 0.48f;
        m->roughness = 0.48f; m->subsurface = 0.5f;
    } else if (str_contains_ci(name, "brick")) {
        m->color[0] = 0.62f; m->color[1] = 0.25f; m->color[2] = 0.18f;
        m->color2[0] = 0.72f; m->color2[1] = 0.70f; m->color2[2] = 0.66f;
        m->roughness = 0.85f; m->shader = BOBC_SHADER_BRICK;
    } else if (str_contains_ci(name, "clay")) {
        m->color[0] = 0.72f; m->color[1] = 0.40f; m->color[2] = 0.28f;
        m->roughness = 0.80f;
    } else if (str_contains_ci(name, "leaf") || str_contains_ci(name, "grass")) {
        m->color[0] = 0.24f; m->color[1] = 0.52f; m->color[2] = 0.18f;
        m->roughness = 0.62f; m->subsurface = 0.3f;
    } else if (str_contains_ci(name, "windows")) {
        m->color[0] = 0.25f; m->color[1] = 0.28f; m->color[2] = 0.32f;
        m->color2[0] = 0.12f; m->color2[1] = 0.18f; m->color2[2] = 0.25f;
        m->roughness = 0.12f; m->shader = BOBC_SHADER_WINDOWS; m->lit = 0.5f;
    } else if (str_contains_ci(name, "alpine")) {
        m->color[0] = 0.26f; m->color[1] = 0.48f; m->color[2] = 0.22f;
        m->color2[0] = 0.42f; m->color2[1] = 0.40f; m->color2[2] = 0.38f;
        m->roughness = 0.85f; m->shader = BOBC_SHADER_ALPINE;
    }

    /* Colour-word tinting (e.g. red_plastic, dark_blue, navy_fabric) */
    bool tinted = false;
    float tc[3] = { m->color[0], m->color[1], m->color[2] };
    if (str_contains_ci(name, "red"))         { tc[0]=0.78f; tc[1]=0.14f; tc[2]=0.14f; tinted=true; }
    else if (str_contains_ci(name, "green"))  { tc[0]=0.18f; tc[1]=0.62f; tc[2]=0.26f; tinted=true; }
    else if (str_contains_ci(name, "blue"))   { tc[0]=0.16f; tc[1]=0.40f; tc[2]=0.82f; tinted=true; }
    else if (str_contains_ci(name, "navy"))   { tc[0]=0.10f; tc[1]=0.16f; tc[2]=0.38f; tinted=true; }
    else if (str_contains_ci(name, "yellow")) { tc[0]=0.92f; tc[1]=0.78f; tc[2]=0.16f; tinted=true; }
    else if (str_contains_ci(name, "orange")) { tc[0]=0.92f; tc[1]=0.44f; tc[2]=0.12f; tinted=true; }
    else if (str_contains_ci(name, "purple")) { tc[0]=0.52f; tc[1]=0.22f; tc[2]=0.72f; tinted=true; }
    else if (str_contains_ci(name, "pink"))   { tc[0]=0.92f; tc[1]=0.48f; tc[2]=0.62f; tinted=true; }
    else if (str_contains_ci(name, "cyan"))   { tc[0]=0.14f; tc[1]=0.78f; tc[2]=0.84f; tinted=true; }
    else if (str_contains_ci(name, "white"))  { tc[0]=0.92f; tc[1]=0.92f; tc[2]=0.92f; tinted=true; }
    else if (str_contains_ci(name, "black"))  { tc[0]=0.08f; tc[1]=0.08f; tc[2]=0.09f; tinted=true; }
    else if (str_contains_ci(name, "gray") || str_contains_ci(name, "grey")) {
        tc[0]=0.48f; tc[1]=0.49f; tc[2]=0.51f; tinted=true;
    } else if (str_contains_ci(name, "beige")) {
        tc[0]=0.84f; tc[1]=0.78f; tc[2]=0.65f; tinted=true;
    } else if (str_contains_ci(name, "brown")) {
        tc[0]=0.42f; tc[1]=0.25f; tc[2]=0.14f; tinted=true;
    }

    if (tinted) {
        float mul = 1.0f;
        if (str_contains_ci(name, "dark")) mul = 0.55f;
        else if (str_contains_ci(name, "light")) mul = 1.25f;
        for (int k = 0; k < 3; ++k) {
            float v = tc[k] * mul;
            m->color[k] = v > 1.0f ? 1.0f : v;
        }
    }
}

double bobc_material_density_g_cm3(const bobc_material_t *m) {
    if (!m || !m->name[0]) return 1.24; /* default PLA / engineering polymer */
    const char *n = m->name;
    if (str_contains_ci(n, "platinum"))  return 21.45;
    if (str_contains_ci(n, "gold"))      return 19.32;
    if (str_contains_ci(n, "copper"))    return 8.96;
    if (str_contains_ci(n, "brass"))     return 8.50;
    if (str_contains_ci(n, "bronze"))    return 8.80;
    if (str_contains_ci(n, "steel") || str_contains_ci(n, "iron") || str_contains_ci(n, "chrome")) return 7.85;
    if (str_contains_ci(n, "titanium"))  return 4.50;
    if (str_contains_ci(n, "aluminum") || str_contains_ci(n, "aluminium")) return 2.70;
    if (str_contains_ci(n, "marble"))    return 2.71;
    if (str_contains_ci(n, "glass"))     return 2.50;
    if (str_contains_ci(n, "ceramic") || str_contains_ci(n, "porcelain") || str_contains_ci(n, "concrete") || str_contains_ci(n, "stone")) return 2.40;
    if (str_contains_ci(n, "brick") || str_contains_ci(n, "clay")) return 1.90;
    if (str_contains_ci(n, "plastic") || str_contains_ci(n, "pla") || str_contains_ci(n, "abs")) return 1.24;
    if (str_contains_ci(n, "rubber"))    return 1.15;
    if (str_contains_ci(n, "water"))     return 1.00;
    if (str_contains_ci(n, "wood") || str_contains_ci(n, "walnut") || str_contains_ci(n, "oak")) return 0.65;
    return (m->metallic > 0.5f) ? 7.85 : 1.24;
}

/* =========================================================================
 * Reference-Counted SoA Mesh Allocation & Operations
 * ========================================================================= */

bobc_mesh_t *bobc_mesh_new(bobc_ctx_t *ctx, uint32_t vcap, uint32_t tcap) {
    bobc_mesh_t *m = (bobc_mesh_t *)bobc_calloc(ctx, 1, sizeof(bobc_mesh_t));
    if (!m) return NULL;
    m->ctx = ctx;
    m->refcount = 1u;
    bobc_material_default(&m->mat);
    if (vcap > 0 && !bobc_mesh_reserve_verts(m, vcap)) {
        bobc_mesh_release(m);
        return NULL;
    }
    if (tcap > 0 && !bobc_mesh_reserve_tris(m, tcap)) {
        bobc_mesh_release(m);
        return NULL;
    }
    return m;
}

bobc_mesh_t *bobc_mesh_retain(bobc_mesh_t *m) {
    if (m) m->refcount++;
    return m;
}

void bobc_mesh_release(bobc_mesh_t *m) {
    if (!m) return;
    if (m->refcount > 1u) { m->refcount--; return; }
    bobc_ctx_t *ctx = m->ctx;
    if (m->vx) bobc_free(ctx, m->vx, (size_t)m->vert_cap * sizeof(double));
    if (m->vy) bobc_free(ctx, m->vy, (size_t)m->vert_cap * sizeof(double));
    if (m->vz) bobc_free(ctx, m->vz, (size_t)m->vert_cap * sizeof(double));
    if (m->uv_u) bobc_free(ctx, m->uv_u, (size_t)m->vert_cap * sizeof(float));
    if (m->uv_v) bobc_free(ctx, m->uv_v, (size_t)m->vert_cap * sizeof(float));
    if (m->vc_r) bobc_free(ctx, m->vc_r, (size_t)m->vert_cap * sizeof(float));
    if (m->vc_g) bobc_free(ctx, m->vc_g, (size_t)m->vert_cap * sizeof(float));
    if (m->vc_b) bobc_free(ctx, m->vc_b, (size_t)m->vert_cap * sizeof(float));
    if (m->i0) bobc_free(ctx, m->i0, (size_t)m->tri_cap * sizeof(uint32_t));
    if (m->i1) bobc_free(ctx, m->i1, (size_t)m->tri_cap * sizeof(uint32_t));
    if (m->i2) bobc_free(ctx, m->i2, (size_t)m->tri_cap * sizeof(uint32_t));
    if (m->face_tag) bobc_free(ctx, m->face_tag, (size_t)m->tri_cap * sizeof(uint8_t));
    if (m->bone_idx) bobc_free(ctx, m->bone_idx, (size_t)m->vert_count * 4u * sizeof(uint16_t));
    if (m->bone_weight) bobc_free(ctx, m->bone_weight, (size_t)m->vert_count * 4u * sizeof(float));
    if (m->bound_rig) bobc_free(ctx, m->bound_rig, sizeof(bobc_rig_t));
    if (m->instances) bobc_free(ctx, m->instances, (size_t)m->instance_count * sizeof(bobc_instance_t));
    if (m->morphs) {
        for (uint32_t k = 0; k < m->morph_count; ++k) {
            if (m->morphs[k].dx) bobc_free(ctx, m->morphs[k].dx, (size_t)m->vert_cap * sizeof(float));
            if (m->morphs[k].dy) bobc_free(ctx, m->morphs[k].dy, (size_t)m->vert_cap * sizeof(float));
            if (m->morphs[k].dz) bobc_free(ctx, m->morphs[k].dz, (size_t)m->vert_cap * sizeof(float));
        }
        bobc_free(ctx, m->morphs, (size_t)m->morph_count * sizeof(bobc_morph_target_t));
    }
    if (m->mat_variants) {
        bobc_free(ctx, m->mat_variants, (size_t)m->mat_variant_count * sizeof(bobc_mat_variant_t));
    }
    bobc_free(ctx, m, sizeof(bobc_mesh_t));
}

void bobc_instance_matrix(const bobc_instance_t *inst, double out[12]) {
    double rx = (double)inst->rot_deg[0] * (BOBC_PI / 180.0);
    double ry = (double)inst->rot_deg[1] * (BOBC_PI / 180.0);
    double rz = (double)inst->rot_deg[2] * (BOBC_PI / 180.0);
    double cx = cos(rx), sx = sin(rx);
    double cy = cos(ry), sy = sin(ry);
    double cz = cos(rz), sz = sin(rz);
    /* R = Rz * Ry * Rx, then post-multiply by diag(scx, scy, scz) */
    double r00 = cz * cy,                  r01 = cz * sy * sx - sz * cx, r02 = cz * sy * cx + sz * sx;
    double r10 = sz * cy,                  r11 = sz * sy * sx + cz * cx, r12 = sz * sy * cx - cz * sx;
    double r20 = -sy,                      r21 = cy * sx,                r22 = cy * cx;
    double scx = (double)inst->scale[0], scy = (double)inst->scale[1], scz = (double)inst->scale[2];
    out[0] = r00 * scx; out[1] = r01 * scy; out[2]  = r02 * scz; out[3]  = (double)inst->pos[0];
    out[4] = r10 * scx; out[5] = r11 * scy; out[6]  = r12 * scz; out[7]  = (double)inst->pos[1];
    out[8] = r20 * scx; out[9] = r21 * scy; out[10] = r22 * scz; out[11] = (double)inst->pos[2];
}

bobc_mesh_t *bobc_mesh_clone(const bobc_mesh_t *m) {
    if (!m) return NULL;
    bobc_mesh_t *c = bobc_mesh_new(m->ctx, m->vert_count, m->tri_count);
    if (!c) return NULL;
    if (m->vert_count > 0) {
        memcpy(c->vx, m->vx, (size_t)m->vert_count * sizeof(double));
        memcpy(c->vy, m->vy, (size_t)m->vert_count * sizeof(double));
        memcpy(c->vz, m->vz, (size_t)m->vert_count * sizeof(double));
        if (m->has_uvs && m->uv_u && m->uv_v) {
            c->uv_u = (float *)bobc_alloc(c->ctx, (size_t)c->vert_cap * sizeof(float));
            c->uv_v = (float *)bobc_alloc(c->ctx, (size_t)c->vert_cap * sizeof(float));
            if (c->uv_u && c->uv_v) {
                memcpy(c->uv_u, m->uv_u, (size_t)m->vert_count * sizeof(float));
                memcpy(c->uv_v, m->uv_v, (size_t)m->vert_count * sizeof(float));
                c->has_uvs = true;
            }
        }
        if (m->has_vcol && m->vc_r && m->vc_g && m->vc_b) {
            c->vc_r = (float *)bobc_alloc(c->ctx, (size_t)c->vert_cap * sizeof(float));
            c->vc_g = (float *)bobc_alloc(c->ctx, (size_t)c->vert_cap * sizeof(float));
            c->vc_b = (float *)bobc_alloc(c->ctx, (size_t)c->vert_cap * sizeof(float));
            if (c->vc_r && c->vc_g && c->vc_b) {
                memcpy(c->vc_r, m->vc_r, (size_t)m->vert_count * sizeof(float));
                memcpy(c->vc_g, m->vc_g, (size_t)m->vert_count * sizeof(float));
                memcpy(c->vc_b, m->vc_b, (size_t)m->vert_count * sizeof(float));
                c->has_vcol = true;
            }
        }
        c->vert_count = m->vert_count;
    }
    if (m->tri_count > 0) {
        memcpy(c->i0, m->i0, (size_t)m->tri_count * sizeof(uint32_t));
        memcpy(c->i1, m->i1, (size_t)m->tri_count * sizeof(uint32_t));
        memcpy(c->i2, m->i2, (size_t)m->tri_count * sizeof(uint32_t));
        memcpy(c->face_tag, m->face_tag, (size_t)m->tri_count * sizeof(uint8_t));
        c->tri_count = m->tri_count;
    }
    if (m->has_skin && m->bone_idx && m->bone_weight && m->bound_rig) {
        c->bone_idx = (uint16_t *)bobc_alloc(c->ctx, (size_t)m->vert_count * 4u * sizeof(uint16_t));
        c->bone_weight = (float *)bobc_alloc(c->ctx, (size_t)m->vert_count * 4u * sizeof(float));
        c->bound_rig = (bobc_rig_t *)bobc_alloc(c->ctx, sizeof(bobc_rig_t));
        if (c->bone_idx && c->bone_weight && c->bound_rig) {
            memcpy(c->bone_idx, m->bone_idx, (size_t)m->vert_count * 4u * sizeof(uint16_t));
            memcpy(c->bone_weight, m->bone_weight, (size_t)m->vert_count * 4u * sizeof(float));
            *c->bound_rig = *m->bound_rig;
            c->has_skin = true;
        }
    }
    if (m->instance_count > 0u && m->instances) {
        c->instances = (bobc_instance_t *)bobc_alloc(c->ctx, (size_t)m->instance_count * sizeof(bobc_instance_t));
        if (c->instances) {
            memcpy(c->instances, m->instances, (size_t)m->instance_count * sizeof(bobc_instance_t));
            c->instance_count = m->instance_count;
        }
    }
    if (m->morph_count > 0u && m->morphs && c->vert_cap > 0u) {
        c->morphs = (bobc_morph_target_t *)bobc_calloc(c->ctx, m->morph_count, sizeof(bobc_morph_target_t));
        if (c->morphs) {
            c->morph_count = m->morph_count;
            for (uint32_t k = 0; k < m->morph_count; ++k) {
                memcpy(c->morphs[k].name, m->morphs[k].name, sizeof(c->morphs[k].name));
                c->morphs[k].default_weight = m->morphs[k].default_weight;
                c->morphs[k].dx = (float *)bobc_calloc(c->ctx, c->vert_cap, sizeof(float));
                c->morphs[k].dy = (float *)bobc_calloc(c->ctx, c->vert_cap, sizeof(float));
                c->morphs[k].dz = (float *)bobc_calloc(c->ctx, c->vert_cap, sizeof(float));
                if (c->morphs[k].dx && c->morphs[k].dy && c->morphs[k].dz && m->vert_count > 0u &&
                    m->morphs[k].dx && m->morphs[k].dy && m->morphs[k].dz) {
                    memcpy(c->morphs[k].dx, m->morphs[k].dx, (size_t)m->vert_count * sizeof(float));
                    memcpy(c->morphs[k].dy, m->morphs[k].dy, (size_t)m->vert_count * sizeof(float));
                    memcpy(c->morphs[k].dz, m->morphs[k].dz, (size_t)m->vert_count * sizeof(float));
                }
            }
        }
    }
    if (m->mat_variant_count > 0u && m->mat_variants) {
        c->mat_variants = (bobc_mat_variant_t *)bobc_alloc(c->ctx, (size_t)m->mat_variant_count * sizeof(bobc_mat_variant_t));
        if (c->mat_variants) {
            memcpy(c->mat_variants, m->mat_variants, (size_t)m->mat_variant_count * sizeof(bobc_mat_variant_t));
            c->mat_variant_count = m->mat_variant_count;
        }
    }
    c->mat = m->mat;
    c->smooth_shading = m->smooth_shading;
    c->smooth_angle_deg = m->smooth_angle_deg;
    memcpy(c->group_path, m->group_path, sizeof(c->group_path));
    memcpy(c->node_parent, m->node_parent, sizeof(c->node_parent));
    c->pivot_mode = m->pivot_mode;
    memcpy(c->custom_pivot, m->custom_pivot, sizeof(c->custom_pivot));
    memcpy(c->node_rot_deg, m->node_rot_deg, sizeof(c->node_rot_deg));
    c->has_custom_pivot = m->has_custom_pivot;
    c->is_anchor = m->is_anchor;
    memcpy(c->bbox_min, m->bbox_min, sizeof(c->bbox_min));
    memcpy(c->bbox_max, m->bbox_max, sizeof(c->bbox_max));
    c->bbox_valid = m->bbox_valid;
    c->content_hash = m->content_hash;
    return c;
}

bool bobc_mesh_reserve_verts(bobc_mesh_t *m, uint32_t need) {
    if (need <= m->vert_cap) return true;
    uint32_t ncap = m->vert_cap ? m->vert_cap : 32u;
    while (ncap < need) {
        if (ncap > UINT32_MAX / 2u) { ncap = need; break; }
        ncap *= 2u;
    }
    size_t old_d = (size_t)m->vert_cap * sizeof(double);
    size_t new_d = (size_t)ncap * sizeof(double);
    double *nx = (double *)bobc_alloc(m->ctx, new_d);
    double *ny = nx ? (double *)bobc_alloc(m->ctx, new_d) : NULL;
    double *nz = ny ? (double *)bobc_alloc(m->ctx, new_d) : NULL;
    float *nu = NULL, *nv = NULL;
    float *ncr = NULL, *ncg = NULL, *ncb = NULL;
    bool has_uv = (m->uv_u && m->uv_v);
    bool has_vc = (m->vc_r && m->vc_g && m->vc_b);
    size_t old_f = (size_t)m->vert_cap * sizeof(float);
    size_t new_f = (size_t)ncap * sizeof(float);
    if (nz && has_uv) {
        nu = (float *)bobc_alloc(m->ctx, new_f);
        nv = nu ? (float *)bobc_alloc(m->ctx, new_f) : NULL;
    }
    if (nz && has_vc) {
        ncr = (float *)bobc_alloc(m->ctx, new_f);
        ncg = ncr ? (float *)bobc_alloc(m->ctx, new_f) : NULL;
        ncb = ncg ? (float *)bobc_alloc(m->ctx, new_f) : NULL;
    }
    if (!nx || !ny || !nz || (has_uv && (!nu || !nv)) || (has_vc && (!ncr || !ncg || !ncb))) {
        if (nx) bobc_free(m->ctx, nx, new_d);
        if (ny) bobc_free(m->ctx, ny, new_d);
        if (nz) bobc_free(m->ctx, nz, new_d);
        if (nu) bobc_free(m->ctx, nu, new_f);
        if (nv) bobc_free(m->ctx, nv, new_f);
        if (ncr) bobc_free(m->ctx, ncr, new_f);
        if (ncg) bobc_free(m->ctx, ncg, new_f);
        if (ncb) bobc_free(m->ctx, ncb, new_f);
        return false;
    }
    if (m->vert_count > 0) {
        size_t cp_d = (size_t)m->vert_count * sizeof(double);
        memcpy(nx, m->vx, cp_d);
        memcpy(ny, m->vy, cp_d);
        memcpy(nz, m->vz, cp_d);
        size_t cp_f = (size_t)m->vert_count * sizeof(float);
        if (has_uv) {
            memcpy(nu, m->uv_u, cp_f);
            memcpy(nv, m->uv_v, cp_f);
        }
        if (has_vc) {
            memcpy(ncr, m->vc_r, cp_f);
            memcpy(ncg, m->vc_g, cp_f);
            memcpy(ncb, m->vc_b, cp_f);
        }
    }
    if (m->vx) bobc_free(m->ctx, m->vx, old_d);
    if (m->vy) bobc_free(m->ctx, m->vy, old_d);
    if (m->vz) bobc_free(m->ctx, m->vz, old_d);
    if (has_uv) {
        bobc_free(m->ctx, m->uv_u, old_f);
        bobc_free(m->ctx, m->uv_v, old_f);
        m->uv_u = nu; m->uv_v = nv;
    }
    if (has_vc) {
        bobc_free(m->ctx, m->vc_r, old_f);
        bobc_free(m->ctx, m->vc_g, old_f);
        bobc_free(m->ctx, m->vc_b, old_f);
        m->vc_r = ncr; m->vc_g = ncg; m->vc_b = ncb;
    }
    if (m->morph_count > 0u && m->morphs) {
        for (uint32_t k = 0; k < m->morph_count; ++k) {
            float *ndx = (float *)bobc_calloc(m->ctx, ncap, sizeof(float));
            float *ndy = ndx ? (float *)bobc_calloc(m->ctx, ncap, sizeof(float)) : NULL;
            float *ndz = ndy ? (float *)bobc_calloc(m->ctx, ncap, sizeof(float)) : NULL;
            if (ndx && ndy && ndz) {
                if (m->vert_count > 0u && m->morphs[k].dx && m->morphs[k].dy && m->morphs[k].dz) {
                    size_t cp_f = (size_t)m->vert_count * sizeof(float);
                    memcpy(ndx, m->morphs[k].dx, cp_f);
                    memcpy(ndy, m->morphs[k].dy, cp_f);
                    memcpy(ndz, m->morphs[k].dz, cp_f);
                }
                if (m->morphs[k].dx) bobc_free(m->ctx, m->morphs[k].dx, old_f);
                if (m->morphs[k].dy) bobc_free(m->ctx, m->morphs[k].dy, old_f);
                if (m->morphs[k].dz) bobc_free(m->ctx, m->morphs[k].dz, old_f);
                m->morphs[k].dx = ndx;
                m->morphs[k].dy = ndy;
                m->morphs[k].dz = ndz;
            } else {
                if (ndx) bobc_free(m->ctx, ndx, new_f);
                if (ndy) bobc_free(m->ctx, ndy, new_f);
                if (ndz) bobc_free(m->ctx, ndz, new_f);
            }
        }
    }
    m->vx = nx; m->vy = ny; m->vz = nz;
    m->vert_cap = ncap;
    return true;
}

bool bobc_mesh_reserve_tris(bobc_mesh_t *m, uint32_t need) {
    if (m->ctx && m->ctx->budget.max_triangles > 0 && need > m->ctx->budget.max_triangles) {
        return false;
    }
    if (need <= m->tri_cap) return true;
    uint32_t ncap = m->tri_cap ? m->tri_cap : 64u;
    while (ncap < need) {
        if (ncap > UINT32_MAX / 2u) { ncap = need; break; }
        ncap *= 2u;
    }
    size_t old_i = (size_t)m->tri_cap * sizeof(uint32_t);
    size_t new_i = (size_t)ncap * sizeof(uint32_t);
    size_t old_t = (size_t)m->tri_cap * sizeof(uint8_t);
    size_t new_t = (size_t)ncap * sizeof(uint8_t);
    uint32_t *n0 = (uint32_t *)bobc_alloc(m->ctx, new_i);
    uint32_t *n1 = n0 ? (uint32_t *)bobc_alloc(m->ctx, new_i) : NULL;
    uint32_t *n2 = n1 ? (uint32_t *)bobc_alloc(m->ctx, new_i) : NULL;
    uint8_t *nt  = n2 ? (uint8_t *)bobc_alloc(m->ctx, new_t) : NULL;
    if (!n0 || !n1 || !n2 || !nt) {
        if (n0) bobc_free(m->ctx, n0, new_i);
        if (n1) bobc_free(m->ctx, n1, new_i);
        if (n2) bobc_free(m->ctx, n2, new_i);
        if (nt) bobc_free(m->ctx, nt, new_t);
        return false;
    }
    if (m->tri_count > 0) {
        size_t cp_i = (size_t)m->tri_count * sizeof(uint32_t);
        memcpy(n0, m->i0, cp_i);
        memcpy(n1, m->i1, cp_i);
        memcpy(n2, m->i2, cp_i);
        memcpy(nt, m->face_tag, (size_t)m->tri_count * sizeof(uint8_t));
    }
    if (m->i0) bobc_free(m->ctx, m->i0, old_i);
    if (m->i1) bobc_free(m->ctx, m->i1, old_i);
    if (m->i2) bobc_free(m->ctx, m->i2, old_i);
    if (m->face_tag) bobc_free(m->ctx, m->face_tag, old_t);
    m->i0 = n0; m->i1 = n1; m->i2 = n2; m->face_tag = nt;
    m->tri_cap = ncap;
    return true;
}

uint32_t bobc_mesh_add_vert(bobc_mesh_t *m, double x, double y, double z) {
    if (!bobc_mesh_reserve_verts(m, m->vert_count + 1u)) return UINT32_MAX;
    uint32_t idx = m->vert_count++;
    m->vx[idx] = x;
    m->vy[idx] = y;
    m->vz[idx] = z;
    if (m->uv_u && m->uv_v) { m->uv_u[idx] = 0.0f; m->uv_v[idx] = 0.0f; }
    if (m->vc_r && m->vc_g && m->vc_b) { m->vc_r[idx] = 1.0f; m->vc_g[idx] = 1.0f; m->vc_b[idx] = 1.0f; }
    if (m->morph_count > 0u && m->morphs) {
        for (uint32_t k = 0; k < m->morph_count; ++k) {
            if (m->morphs[k].dx) m->morphs[k].dx[idx] = 0.0f;
            if (m->morphs[k].dy) m->morphs[k].dy[idx] = 0.0f;
            if (m->morphs[k].dz) m->morphs[k].dz[idx] = 0.0f;
        }
    }
    m->bbox_valid = false;
    m->content_hash = 0;
    return idx;
}

bool bobc_mesh_add_tri(bobc_mesh_t *m, uint32_t a, uint32_t b, uint32_t c, uint8_t tag) {
    if (a >= m->vert_count || b >= m->vert_count || c >= m->vert_count) return false;
    if (a == b || b == c || c == a) return true; /* skip degenerate */
    if (!bobc_mesh_reserve_tris(m, m->tri_count + 1u)) return false;
    uint32_t t = m->tri_count++;
    m->i0[t] = a;
    m->i1[t] = b;
    m->i2[t] = c;
    m->face_tag[t] = tag;
    m->content_hash = 0;
    return true;
}

bool bobc_mesh_add_quad(bobc_mesh_t *m, uint32_t a, uint32_t b, uint32_t c, uint32_t d, uint8_t tag) {
    return bobc_mesh_add_tri(m, a, b, c, tag) && bobc_mesh_add_tri(m, a, c, d, tag);
}

void bobc_mesh_update_bbox(bobc_mesh_t *m) {
    if (!m || m->bbox_valid) return;
    bobc_simd_compute_bbox(
        m->ctx ? m->ctx->simd_tier : BOBC_SIMD_SCALAR,
        m->vx, m->vy, m->vz, m->vert_count,
        m->bbox_min, m->bbox_max);
    m->bbox_valid = true;
}

void bobc_mesh_rehash(bobc_mesh_t *m) {
    if (!m) return;
    uint64_t h = 14695981039346656037ULL;
    h = bobc_hash_mix64(h, m->vert_count);
    h = bobc_hash_mix64(h, m->tri_count);
    if (m->vert_count > 0) {
        h = bobc_hash_mix64(h, bobc_fnv1a64(m->vx, m->vert_count * sizeof(double)));
        h = bobc_hash_mix64(h, bobc_fnv1a64(m->vy, m->vert_count * sizeof(double)));
        h = bobc_hash_mix64(h, bobc_fnv1a64(m->vz, m->vert_count * sizeof(double)));
        if (m->has_vcol && m->vc_r && m->vc_g && m->vc_b) {
            h = bobc_hash_mix64(h, bobc_fnv1a64(m->vc_r, m->vert_count * sizeof(float)));
            h = bobc_hash_mix64(h, bobc_fnv1a64(m->vc_g, m->vert_count * sizeof(float)));
            h = bobc_hash_mix64(h, bobc_fnv1a64(m->vc_b, m->vert_count * sizeof(float)));
        }
    }
    if (m->tri_count > 0) {
        h = bobc_hash_mix64(h, bobc_fnv1a64(m->i0, m->tri_count * sizeof(uint32_t)));
        h = bobc_hash_mix64(h, bobc_fnv1a64(m->i1, m->tri_count * sizeof(uint32_t)));
        h = bobc_hash_mix64(h, bobc_fnv1a64(m->i2, m->tri_count * sizeof(uint32_t)));
    }
    if (m->instance_count > 0u && m->instances) {
        h = bobc_hash_mix64(h, m->instance_count);
        h = bobc_hash_mix64(h, bobc_fnv1a64(m->instances, (size_t)m->instance_count * sizeof(bobc_instance_t)));
    }
    if (m->morph_count > 0u && m->morphs) {
        h = bobc_hash_mix64(h, m->morph_count);
        for (uint32_t k = 0; k < m->morph_count; ++k) {
            h = bobc_hash_mix64(h, bobc_fnv1a64(m->morphs[k].name, strlen(m->morphs[k].name)));
            h = bobc_hash_mix64(h, bobc_fnv1a64(&m->morphs[k].default_weight, sizeof(float)));
            if (m->vert_count > 0u && m->morphs[k].dx && m->morphs[k].dy && m->morphs[k].dz) {
                h = bobc_hash_mix64(h, bobc_fnv1a64(m->morphs[k].dx, (size_t)m->vert_count * sizeof(float)));
                h = bobc_hash_mix64(h, bobc_fnv1a64(m->morphs[k].dy, (size_t)m->vert_count * sizeof(float)));
                h = bobc_hash_mix64(h, bobc_fnv1a64(m->morphs[k].dz, (size_t)m->vert_count * sizeof(float)));
            }
        }
    }
    m->content_hash = h ? h : 1ULL;
}

void bobc_mesh_flip_winding(bobc_mesh_t *m) {
    if (!m) return;
    for (uint32_t t = 0; t < m->tri_count; ++t) {
        uint32_t tmp = m->i1[t];
        m->i1[t] = m->i2[t];
        m->i2[t] = tmp;
    }
    m->content_hash = 0;
}

void bobc_mesh_transform(bobc_mesh_t *m, const double mat[12]) {
    if (!m || m->vert_count == 0) return;
    bobc_simd_transform_verts(
        m->ctx ? m->ctx->simd_tier : BOBC_SIMD_SCALAR,
        m->vx, m->vy, m->vz, m->vert_count, mat);
    if (m->morph_count > 0u && m->morphs) {
        for (uint32_t k = 0; k < m->morph_count; ++k) {
            if (!m->morphs[k].dx || !m->morphs[k].dy || !m->morphs[k].dz) continue;
            for (uint32_t v = 0; v < m->vert_count; ++v) {
                double dx = (double)m->morphs[k].dx[v];
                double dy = (double)m->morphs[k].dy[v];
                double dz = (double)m->morphs[k].dz[v];
                m->morphs[k].dx[v] = (float)(mat[0] * dx + mat[1] * dy + mat[2]  * dz);
                m->morphs[k].dy[v] = (float)(mat[4] * dx + mat[5] * dy + mat[6]  * dz);
                m->morphs[k].dz[v] = (float)(mat[8] * dx + mat[9] * dy + mat[10] * dz);
            }
        }
    }
    double det = mat[0] * (mat[5] * mat[10] - mat[6] * mat[9])
               - mat[1] * (mat[4] * mat[10] - mat[6] * mat[8])
               + mat[2] * (mat[4] * mat[9]  - mat[5] * mat[8]);
    if (det < 0.0) {
        bobc_mesh_flip_winding(m);
    }
    m->bbox_valid = false;
    m->content_hash = 0;
}

/* =========================================================================
 * Fast Quantized Spatial-Hash Vertex Welding (O(V) average)
 * ========================================================================= */

typedef struct {
    int64_t kx, ky, kz;
    uint32_t new_id;
    uint8_t used;
} weld_slot_t;

static inline uint64_t hash_i64_3(int64_t a, int64_t b, int64_t c) {
    uint64_t h = (uint64_t)a * 73856093ULL ^ (uint64_t)b * 19349663ULL ^ (uint64_t)c * 83492791ULL;
    h ^= h >> 33;
    h *= 0xff51afd7ed558ccdULL;
    h ^= h >> 33;
    return h;
}

void bobc_mesh_weld(bobc_mesh_t *m, double tol) {
    if (!m || m->vert_count == 0) return;
    if (tol <= 0.0) tol = 1e-8;
    /* Cell width h = tol / 0.249 (> 4*tol), search radius r = 2*tol < 0.5*h strictly
     * with IEEE-754 rounding margin => ball of radius r intersects AT MOST 2x2x2 = 8 cells! */
    double inv = 0.249 / tol;

    uint32_t vc = m->vert_count;
    uint32_t cap = 64u;
    while (cap < vc * 2u) cap <<= 1u;
    uint32_t mask = cap - 1u;

    weld_slot_t *table = (weld_slot_t *)bobc_calloc(m->ctx, cap, sizeof(weld_slot_t));
    uint32_t *remap = (uint32_t *)bobc_alloc(m->ctx, (size_t)vc * sizeof(uint32_t));
    if (!table || !remap) {
        if (table) bobc_free(m->ctx, table, cap * sizeof(weld_slot_t));
        if (remap) bobc_free(m->ctx, remap, (size_t)vc * sizeof(uint32_t));
        return;
    }

    uint32_t new_vc = 0u;
    double tol2 = tol * tol * 4.0;
    for (uint32_t i = 0; i < vc; ++i) {
        double x = m->vx[i], y = m->vy[i], z = m->vz[i];
        double sx = x * inv, sy = y * inv, sz = z * inv;
        int64_t gx = (int64_t)floor(sx);
        int64_t gy = (int64_t)floor(sy);
        int64_t gz = (int64_t)floor(sz);
        int64_t ox[2] = { gx, gx + ((sx - (double)gx) < 0.5 ? -1 : 1) };
        int64_t oy[2] = { gy, gy + ((sy - (double)gy) < 0.5 ? -1 : 1) };
        int64_t oz[2] = { gz, gz + ((sz - (double)gz) < 0.5 ? -1 : 1) };

        uint32_t found = UINT32_MAX;
        for (int ix = 0; ix < 2 && found == UINT32_MAX; ++ix) {
            for (int iy = 0; iy < 2 && found == UINT32_MAX; ++iy) {
                for (int iz = 0; iz < 2; ++iz) {
                    int64_t nx = ox[ix], ny = oy[iy], nz = oz[iz];
                    uint32_t slot = (uint32_t)(hash_i64_3(nx, ny, nz) & mask);
                    while (table[slot].used) {
                        if (table[slot].kx == nx && table[slot].ky == ny && table[slot].kz == nz) {
                            uint32_t cand = table[slot].new_id;
                            double ex = m->vx[cand] - x, ey = m->vy[cand] - y, ez = m->vz[cand] - z;
                            if (ex * ex + ey * ey + ez * ez <= tol2) {
                                found = cand;
                                break;
                            }
                        }
                        slot = (slot + 1u) & mask;
                    }
                    if (found != UINT32_MAX) break;
                }
            }
        }

        if (found != UINT32_MAX) {
            remap[i] = found;
        } else {
            uint32_t nid = new_vc++;
            m->vx[nid] = x; m->vy[nid] = y; m->vz[nid] = z;
            if (m->uv_u && m->uv_v) { m->uv_u[nid] = m->uv_u[i]; m->uv_v[nid] = m->uv_v[i]; }
            if (m->vc_r && m->vc_g && m->vc_b) {
                m->vc_r[nid] = m->vc_r[i]; m->vc_g[nid] = m->vc_g[i]; m->vc_b[nid] = m->vc_b[i];
            }
            if (m->morph_count > 0u && m->morphs) {
                for (uint32_t k = 0; k < m->morph_count; ++k) {
                    if (m->morphs[k].dx && m->morphs[k].dy && m->morphs[k].dz) {
                        m->morphs[k].dx[nid] = m->morphs[k].dx[i];
                        m->morphs[k].dy[nid] = m->morphs[k].dy[i];
                        m->morphs[k].dz[nid] = m->morphs[k].dz[i];
                    }
                }
            }
            remap[i] = nid;
            uint32_t slot = (uint32_t)(hash_i64_3(gx, gy, gz) & mask);
            while (table[slot].used) slot = (slot + 1u) & mask;
            table[slot].kx = gx; table[slot].ky = gy; table[slot].kz = gz;
            table[slot].new_id = nid;
            table[slot].used = 1u;
        }
    }

    m->vert_count = new_vc;

    /* Compact triangles & remove degenerates */
    uint32_t new_tc = 0u;
    for (uint32_t t = 0; t < m->tri_count; ++t) {
        uint32_t a = remap[m->i0[t]];
        uint32_t b = remap[m->i1[t]];
        uint32_t c = remap[m->i2[t]];
        if (a == b || b == c || c == a) continue;
        m->i0[new_tc] = a;
        m->i1[new_tc] = b;
        m->i2[new_tc] = c;
        m->face_tag[new_tc] = m->face_tag[t];
        new_tc++;
    }
    m->tri_count = new_tc;
    m->bbox_valid = false;
    m->content_hash = 0;

    bobc_free(m->ctx, table, cap * sizeof(weld_slot_t));
    bobc_free(m->ctx, remap, (size_t)vc * sizeof(uint32_t));
}

/* =========================================================================
 * True O(V+T) Crease-Angle Split Corner Normals (Auto-Smooth)
 * Builds CSR vertex->incident-triangle adjacency once and averages ONLY
 * neighbor faces whose angle to the current face is <= smooth_angle_deg.
 * Returns 3 * tri_count unit normals (caller frees with bobc_free), or NULL.
 * ========================================================================= */
bobc_v3 *bobc_mesh_compute_corner_normals(bobc_ctx_t *ctx, const bobc_mesh_t *m, bool gltf_yup) {
    if (!ctx || !m || !m->smooth_shading || m->vert_count == 0u || m->tri_count == 0u) return NULL;
    uint32_t vc = m->vert_count;
    uint32_t tc = m->tri_count;
    double deg = (m->smooth_angle_deg > 0.0f) ? (double)m->smooth_angle_deg : 35.0;
    if (deg > 180.0) deg = 180.0;
    double cos_thresh = cos(bobc_deg2rad(deg)) - 1e-6;

    uint32_t *v_cnt = (uint32_t *)bobc_calloc(ctx, (size_t)vc + 1u, sizeof(uint32_t));
    uint32_t *v_tris = (uint32_t *)bobc_alloc(ctx, (size_t)tc * 3u * sizeof(uint32_t));
    bobc_v3 *fn_raw = (bobc_v3 *)bobc_alloc(ctx, (size_t)tc * sizeof(bobc_v3));
    bobc_v3 *fn_unit = (bobc_v3 *)bobc_alloc(ctx, (size_t)tc * sizeof(bobc_v3));
    bobc_v3 *out = (bobc_v3 *)bobc_alloc(ctx, (size_t)tc * 3u * sizeof(bobc_v3));
    if (!v_cnt || !v_tris || !fn_raw || !fn_unit || !out) {
        if (v_cnt) bobc_free(ctx, v_cnt, ((size_t)vc + 1u) * sizeof(uint32_t));
        if (v_tris) bobc_free(ctx, v_tris, (size_t)tc * 3u * sizeof(uint32_t));
        if (fn_raw) bobc_free(ctx, fn_raw, (size_t)tc * sizeof(bobc_v3));
        if (fn_unit) bobc_free(ctx, fn_unit, (size_t)tc * sizeof(bobc_v3));
        if (out) bobc_free(ctx, out, (size_t)tc * 3u * sizeof(bobc_v3));
        return NULL;
    }

    /* Pass 1: count incident faces per vertex & compute area-weighted + unit face normals */
    for (uint32_t t = 0; t < tc; ++t) {
        uint32_t a = m->i0[t], b = m->i1[t], c = m->i2[t];
        if (a < vc) v_cnt[a + 1u]++;
        if (b < vc) v_cnt[b + 1u]++;
        if (c < vc) v_cnt[c + 1u]++;
        bobc_v3 pa = gltf_yup ? v3(m->vx[a], m->vz[a], -m->vy[a]) : v3(m->vx[a], m->vy[a], m->vz[a]);
        bobc_v3 pb = gltf_yup ? v3(m->vx[b], m->vz[b], -m->vy[b]) : v3(m->vx[b], m->vy[b], m->vz[b]);
        bobc_v3 pc = gltf_yup ? v3(m->vx[c], m->vz[c], -m->vy[c]) : v3(m->vx[c], m->vy[c], m->vz[c]);
        bobc_v3 cr = v3_cross(v3_sub(pb, pa), v3_sub(pc, pa));
        fn_raw[t] = cr;
        fn_unit[t] = v3_norm(cr);
    }

    /* Prefix sum into CSR offsets */
    for (uint32_t v = 0; v < vc; ++v) v_cnt[v + 1u] += v_cnt[v];

    uint32_t *v_cur = (uint32_t *)bobc_alloc(ctx, (size_t)vc * sizeof(uint32_t));
    if (!v_cur) {
        bobc_free(ctx, v_cnt, ((size_t)vc + 1u) * sizeof(uint32_t));
        bobc_free(ctx, v_tris, (size_t)tc * 3u * sizeof(uint32_t));
        bobc_free(ctx, fn_raw, (size_t)tc * sizeof(bobc_v3));
        bobc_free(ctx, fn_unit, (size_t)tc * sizeof(bobc_v3));
        bobc_free(ctx, out, (size_t)tc * 3u * sizeof(bobc_v3));
        return NULL;
    }
    memcpy(v_cur, v_cnt, (size_t)vc * sizeof(uint32_t));
    for (uint32_t t = 0; t < tc; ++t) {
        uint32_t a = m->i0[t], b = m->i1[t], c = m->i2[t];
        if (a < vc) v_tris[v_cur[a]++] = t;
        if (b < vc) v_tris[v_cur[b]++] = t;
        if (c < vc) v_tris[v_cur[c]++] = t;
    }
    bobc_free(ctx, v_cur, (size_t)vc * sizeof(uint32_t));

    /* Pass 2: for each corner (t, k), accumulate only incident faces within smooth_angle_deg */
    for (uint32_t t = 0; t < tc; ++t) {
        uint32_t ids[3] = { m->i0[t], m->i1[t], m->i2[t] };
        bobc_v3 fu = fn_unit[t];
        for (int k = 0; k < 3; ++k) {
            uint32_t v = ids[k];
            bobc_v3 acc = fn_raw[t];
            if (v < vc) {
                uint32_t beg = v_cnt[v], end = v_cnt[v + 1u];
                for (uint32_t ei = beg; ei < end; ++ei) {
                    uint32_t nt = v_tris[ei];
                    if (nt == t) continue;
                    if (v3_dot(fu, fn_unit[nt]) >= cos_thresh) {
                        acc = v3_add(acc, fn_raw[nt]);
                    }
                }
            }
            double l2 = v3_len2(acc);
            out[(size_t)t * 3u + (size_t)k] = (l2 > 1e-24) ? v3_norm(acc) : fu;
        }
    }

    bobc_free(ctx, v_cnt, ((size_t)vc + 1u) * sizeof(uint32_t));
    bobc_free(ctx, v_tris, (size_t)tc * 3u * sizeof(uint32_t));
    bobc_free(ctx, fn_raw, (size_t)tc * sizeof(bobc_v3));
    bobc_free(ctx, fn_unit, (size_t)tc * sizeof(bobc_v3));
    return out;
}
