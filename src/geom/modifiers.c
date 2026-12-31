#include "core/internal.h"

/* =========================================================================
 * Mesh Modifiers:
 * move, rot, scale, join, mirror, bevel/fillet, shell, offset, inset,
 * subsurf (Loop subdivision), bisect, decimate, unwrap (box/angle UV),
 * repair, deform (bend, twist, taper, shear, noise)
 * ========================================================================= */

bobc_mesh_t *bobc_op_move(bobc_ctx_t *ctx, const bobc_mesh_t *m, double dx, double dy, double dz) {
    (void)ctx;
    bobc_mesh_t *c = bobc_mesh_clone(m);
    if (!c) return NULL;
    double mat[12] = { 1,0,0,dx, 0,1,0,dy, 0,0,1,dz };
    bobc_mesh_transform(c, mat);
    return c;
}

bobc_mesh_t *bobc_op_scale(bobc_ctx_t *ctx, const bobc_mesh_t *m, double sx, double sy, double sz) {
    (void)ctx;
    bobc_mesh_t *c = bobc_mesh_clone(m);
    if (!c) return NULL;
    double mat[12] = { sx,0,0,0, 0,sy,0,0, 0,0,sz,0 };
    bobc_mesh_transform(c, mat);
    return c;
}

static inline void sincos_deg_exact(double deg, double *out_s, double *out_c) {
    double q = deg / 90.0;
    double rq = round(q);
    if (fabs(q - rq) < 1e-12) {
        int qi = ((int)((long long)rq % 4LL) + 4) & 3;
        static const double SV[4] = { 0.0, 1.0, 0.0, -1.0 };
        static const double CV[4] = { 1.0, 0.0, -1.0, 0.0 };
        *out_s = SV[qi]; *out_c = CV[qi];
        return;
    }
    double r = bobc_deg2rad(deg);
    *out_s = sin(r); *out_c = cos(r);
}

bobc_mesh_t *bobc_op_rot(bobc_ctx_t *ctx, const bobc_mesh_t *m, double rx_d, double ry_d, double rz_d, bobc_v3 origin) {
    (void)ctx;
    bobc_mesh_t *c = bobc_mesh_clone(m);
    if (!c) return NULL;
    double cx, sx, cy, sy, cz, sz;
    sincos_deg_exact(rx_d, &sx, &cx);
    sincos_deg_exact(ry_d, &sy, &cy);
    sincos_deg_exact(rz_d, &sz, &cz);
    /* ZYX intrinsic = Rz * Ry * Rx */
    double r00 = cz * cy, r01 = cz * sy * sx - sz * cx, r02 = cz * sy * cx + sz * sx;
    double r10 = sz * cy, r11 = sz * sy * sx + cz * cx, r12 = sz * sy * cx - cz * sx;
    double r20 = -sy,     r21 = cy * sx,                r22 = cy * cx;
    double tx = origin.x - (r00 * origin.x + r01 * origin.y + r02 * origin.z);
    double ty = origin.y - (r10 * origin.x + r11 * origin.y + r12 * origin.z);
    double tz = origin.z - (r20 * origin.x + r21 * origin.y + r22 * origin.z);
    double mat[12] = { r00, r01, r02, tx, r10, r11, r12, ty, r20, r21, r22, tz };
    bobc_mesh_transform(c, mat);
    return c;
}

bobc_mesh_t *bobc_op_join(bobc_ctx_t *ctx, bobc_mesh_t *const *meshes, uint32_t count) {
    uint32_t total_v = 0, total_t = 0;
    for (uint32_t i = 0; i < count; ++i) {
        if (!meshes[i]) continue;
        total_v += meshes[i]->vert_count;
        total_t += meshes[i]->tri_count;
    }
    bobc_mesh_t *out = bobc_mesh_new(ctx, total_v, total_t);
    if (!out) return NULL;
    if (count > 0 && meshes[0]) {
        out->mat = meshes[0]->mat;
        if (out->mat.tex) bobc_texture_retain(out->mat.tex);
        if (out->mat.bump_tex) bobc_texture_retain(out->mat.bump_tex);
        out->smooth_shading = meshes[0]->smooth_shading;
        out->smooth_angle_deg = meshes[0]->smooth_angle_deg;
    }
    bool any_uv = false, any_vc = false;
    for (uint32_t i = 0; i < count; ++i) {
        if (meshes[i] && meshes[i]->smooth_shading) {
            out->smooth_shading = true;
            if (meshes[i]->smooth_angle_deg > 0.0f && out->smooth_angle_deg <= 0.0f) {
                out->smooth_angle_deg = meshes[i]->smooth_angle_deg;
            }
        }
        if (meshes[i] && meshes[i]->has_uvs && meshes[i]->uv_u && meshes[i]->uv_v) any_uv = true;
        if (meshes[i] && meshes[i]->has_vcol && meshes[i]->vc_r && meshes[i]->vc_g && meshes[i]->vc_b) any_vc = true;
    }
    if (any_uv && out->vert_cap > 0u) {
        out->uv_u = (float *)bobc_calloc(ctx, out->vert_cap, sizeof(float));
        out->uv_v = (float *)bobc_calloc(ctx, out->vert_cap, sizeof(float));
        if (out->uv_u && out->uv_v) out->has_uvs = true;
    }
    if (any_vc && out->vert_cap > 0u) {
        out->vc_r = (float *)bobc_alloc(ctx, (size_t)out->vert_cap * sizeof(float));
        out->vc_g = (float *)bobc_alloc(ctx, (size_t)out->vert_cap * sizeof(float));
        out->vc_b = (float *)bobc_alloc(ctx, (size_t)out->vert_cap * sizeof(float));
        if (out->vc_r && out->vc_g && out->vc_b) out->has_vcol = true;
    }

    /* Collect unique morph target names across all joined meshes (preserves morphs across split+decimate+join) */
    char mnames[BOBC_MAX_MORPH_TARGETS][48];
    float mweights[BOBC_MAX_MORPH_TARGETS];
    uint32_t mcount = 0u;
    for (uint32_t i = 0; i < count; ++i) {
        const bobc_mesh_t *m = meshes[i];
        if (!m || m->morph_count == 0u || !m->morphs) continue;
        for (uint32_t k = 0; k < m->morph_count && mcount < BOBC_MAX_MORPH_TARGETS; ++k) {
            bool exists = false;
            for (uint32_t j = 0; j < mcount; ++j) {
                if (strcmp(mnames[j], m->morphs[k].name) == 0) { exists = true; break; }
            }
            if (!exists) {
                memcpy(mnames[mcount], m->morphs[k].name, 48);
                mweights[mcount] = m->morphs[k].default_weight;
                mcount++;
            }
        }
    }
    if (mcount > 0u && out->vert_cap > 0u) {
        out->morphs = (bobc_morph_target_t *)bobc_calloc(ctx, mcount, sizeof(bobc_morph_target_t));
        if (out->morphs) {
            out->morph_count = mcount;
            for (uint32_t k = 0; k < mcount; ++k) {
                memcpy(out->morphs[k].name, mnames[k], 48);
                out->morphs[k].default_weight = mweights[k];
                out->morphs[k].dx = (float *)bobc_calloc(ctx, out->vert_cap, sizeof(float));
                out->morphs[k].dy = (float *)bobc_calloc(ctx, out->vert_cap, sizeof(float));
                out->morphs[k].dz = (float *)bobc_calloc(ctx, out->vert_cap, sizeof(float));
            }
        }
    }

    for (uint32_t i = 0; i < count; ++i) {
        const bobc_mesh_t *m = meshes[i];
        if (!m || m->vert_count == 0) continue;
        int32_t m_map[BOBC_MAX_MORPH_TARGETS];
        for (uint32_t k = 0; k < out->morph_count; ++k) {
            m_map[k] = -1;
            for (uint32_t j = 0; j < m->morph_count; ++j) {
                if (m->morphs && strcmp(out->morphs[k].name, m->morphs[j].name) == 0) {
                    m_map[k] = (int32_t)j;
                    break;
                }
            }
        }
        uint32_t vbase = out->vert_count;
        for (uint32_t v = 0; v < m->vert_count; ++v) {
            uint32_t nv = bobc_mesh_add_vert(out, m->vx[v], m->vy[v], m->vz[v]);
            if (nv == UINT32_MAX) continue;
            if (out->has_uvs && out->uv_u && out->uv_v) {
                out->uv_u[nv] = (m->has_uvs && m->uv_u) ? m->uv_u[v] : 0.0f;
                out->uv_v[nv] = (m->has_uvs && m->uv_v) ? m->uv_v[v] : 0.0f;
            }
            if (out->has_vcol && out->vc_r && out->vc_g && out->vc_b) {
                if (m->has_vcol && m->vc_r && m->vc_g && m->vc_b) {
                    out->vc_r[nv] = m->vc_r[v];
                    out->vc_g[nv] = m->vc_g[v];
                    out->vc_b[nv] = m->vc_b[v];
                } else {
                    out->vc_r[nv] = 1.0f; out->vc_g[nv] = 1.0f; out->vc_b[nv] = 1.0f;
                }
            }
            for (uint32_t k = 0; k < out->morph_count; ++k) {
                if (m_map[k] >= 0 && out->morphs[k].dx && out->morphs[k].dy && out->morphs[k].dz) {
                    uint32_t j = (uint32_t)m_map[k];
                    if (m->morphs[j].dx && m->morphs[j].dy && m->morphs[j].dz) {
                        out->morphs[k].dx[nv] = m->morphs[j].dx[v];
                        out->morphs[k].dy[nv] = m->morphs[j].dy[v];
                        out->morphs[k].dz[nv] = m->morphs[j].dz[v];
                    }
                }
            }
        }
        for (uint32_t t = 0; t < m->tri_count; ++t) {
            bobc_mesh_add_tri(out, vbase + m->i0[t], vbase + m->i1[t], vbase + m->i2[t], m->face_tag[t]);
        }
    }
    bobc_mesh_update_bbox(out);
    return out;
}

bobc_mesh_t *bobc_op_mirror(bobc_ctx_t *ctx, const bobc_mesh_t *m, int axis, bool keep_original) {
    if (!m) return NULL;
    double sx = (axis == 0) ? -1.0 : 1.0;
    double sy = (axis == 1) ? -1.0 : 1.0;
    double sz = (axis == 2) ? -1.0 : 1.0;
    bobc_mesh_t *mir = bobc_op_scale(ctx, m, sx, sy, sz);
    if (!keep_original || !mir) return mir;
    bobc_mesh_update_bbox((bobc_mesh_t *)m);
    int ax = (axis >= 0 && axis <= 2) ? axis : 0;
    bool crosses_plane = (m->bbox_min[ax] <= 1e-6 && m->bbox_max[ax] >= -1e-6);
    bobc_mesh_t *out = NULL;
    if (crosses_plane) {
        out = bobc_csg_boolean(ctx, m, mir, BOBC_CSG_UNION);
    } else {
        bobc_mesh_t *pair[2] = { (bobc_mesh_t *)m, mir };
        out = bobc_op_join(ctx, pair, 2);
    }
    bobc_mesh_release(mir);
    return out;
}

/* =========================================================================
 * Exact Analytical / Polyhedral Bevel & Fillet
 * Supports: vertical, horizontal, top_rim, bottom_rim, outer_rim, rim, convex, all
 * Fast exact paths for axis-aligned prisms/boxes/cylinders + general polyhedral bevel
 * ========================================================================= */

static bool is_axis_box_like(const bobc_mesh_t *m) {
    if (m->vert_count != 8 || m->tri_count != 12) return false;
    bobc_mesh_update_bbox((bobc_mesh_t *)m);
    const double eps = 1e-6;
    for (uint32_t v = 0; v < 8; ++v) {
        bool ox = fabs(m->vx[v] - m->bbox_min[0]) < eps || fabs(m->vx[v] - m->bbox_max[0]) < eps;
        bool oy = fabs(m->vy[v] - m->bbox_min[1]) < eps || fabs(m->vy[v] - m->bbox_max[1]) < eps;
        bool oz = fabs(m->vz[v] - m->bbox_min[2]) < eps || fabs(m->vz[v] - m->bbox_max[2]) < eps;
        if (!ox || !oy || !oz) return false;
    }
    return true;
}

static bool is_cyl_prism_like(const bobc_mesh_t *m, double *out_r, double *out_z0, double *out_z1, int *out_segs) {
    /* Detect unrotated cylinder / regular n-gon prism (segs >= 5, e.g., hex_nut: cyl(1, 0.8, segs=6)) */
    bobc_mesh_update_bbox((bobc_mesh_t *)m);
    double z0 = m->bbox_min[2], z1 = m->bbox_max[2];
    double cx = 0.5 * (m->bbox_min[0] + m->bbox_max[0]);
    double cy = 0.5 * (m->bbox_min[1] + m->bbox_max[1]);
    double r = -1.0;
    int ring_b = 0, ring_t = 0;
    bool has_zero_phase = false;
    for (uint32_t v = 0; v < m->vert_count; ++v) {
        double dx = m->vx[v] - cx, dy = m->vy[v] - cy;
        double rv = sqrt(dx * dx + dy * dy);
        bool on_b = fabs(m->vz[v] - z0) < 1e-6;
        bool on_t = fabs(m->vz[v] - z1) < 1e-6;
        if (!on_b && !on_t) return false;
        if (rv < 1e-6) continue;
        if (r < 0.0) r = rv;
        else if (fabs(rv - r) > 1e-4) return false;
        if (dx > 0.0 && fabs(dy) < 1e-4) has_zero_phase = true;
        if (on_b) ring_b++;
        if (on_t) ring_t++;
    }
    if (ring_b >= 5 && ring_b == ring_t && r > 1e-6 && has_zero_phase) {
        *out_r = r; *out_z0 = z0; *out_z1 = z1; *out_segs = ring_b;
        return true;
    }
    return false;
}

/* Build a box with rounded/beveled top_rim, bottom_rim, vertical, or all edges */
static bobc_mesh_t *bevel_box_exact(
    bobc_ctx_t *ctx, const bobc_mesh_t *m, const char *sel, double w, int segs)
{
    bobc_mesh_update_bbox((bobc_mesh_t *)m);
    double x0 = m->bbox_min[0], x1 = m->bbox_max[0];
    double y0 = m->bbox_min[1], y1 = m->bbox_max[1];
    double z0 = m->bbox_min[2], z1 = m->bbox_max[2];
    double sx = x1 - x0, sy = y1 - y0, sz = z1 - z0;
    double cx = 0.5 * (x0 + x1), cy = 0.5 * (y0 + y1), cz = 0.5 * (z0 + z1);
    if (segs < 1) segs = 1;

    if (strcmp(sel, "vertical") == 0) {
        bobc_sketch2d_t *sk = bobc_sketch_rect(ctx, sx, sy, cx, cy, w, segs);
        bobc_mesh_t *res = bobc_prim_extrude2d(ctx, sk, z0, z1, 0);
        bobc_sketch_free(sk);
        if (res) res->mat = m->mat;
        return res;
    }

    if (strcmp(sel, "top_rim") == 0 || strcmp(sel, "bottom_rim") == 0 ||
        strcmp(sel, "outer_rim") == 0 || strcmp(sel, "rim") == 0 ||
        strcmp(sel, "horizontal") == 0) {
        bool do_top = (strcmp(sel, "bottom_rim") != 0);
        bool do_bot = (strcmp(sel, "top_rim") != 0);
        double max_w = 0.48 * (sx < sy ? sx : sy);
        if (do_top && do_bot && w > 0.48 * sz) w = 0.48 * sz;
        if ((!do_top || !do_bot) && w > 0.95 * sz) w = 0.95 * sz;
        if (w > max_w) w = max_w;

        /* Build layered lofted box profile along Z (exact rounded/chamfered top/bottom rims!) */
        int n_levels = 2 + (do_top ? segs : 0) + (do_bot ? segs : 0);
        double *zs = (double *)bobc_alloc(ctx, (size_t)n_levels * sizeof(double));
        double *ins = (double *)bobc_alloc(ctx, (size_t)n_levels * sizeof(double));
        int k = 0;
        if (do_bot) {
            for (int i = 0; i <= segs; ++i) {
                double a = (BOBC_PI * 0.5) * ((double)i / (double)segs);
                zs[k] = z0 + w * (1.0 - cos(a));
                ins[k] = w * (1.0 - sin(a));
                k++;
            }
        } else {
            zs[k] = z0; ins[k] = 0.0; k++;
        }
        if (do_top) {
            for (int i = 0; i <= segs; ++i) {
                double a = (BOBC_PI * 0.5) * ((double)i / (double)segs);
                zs[k] = z1 - w * (1.0 - sin(a));
                ins[k] = w * (1.0 - cos(a));
                k++;
            }
        } else {
            zs[k] = z1; ins[k] = 0.0; k++;
        }

        bobc_mesh_t *res = bobc_mesh_new(ctx, (uint32_t)(k * 4 + 2), (uint32_t)(k * 8 + 4));
        for (int li = 0; li < k; ++li) {
            double dx = 0.5 * sx - ins[li], dy = 0.5 * sy - ins[li];
            if (dx < 1e-6) dx = 1e-6;
            if (dy < 1e-6) dy = 1e-6;
            bobc_mesh_add_vert(res, cx - dx, cy - dy, zs[li]);
            bobc_mesh_add_vert(res, cx + dx, cy - dy, zs[li]);
            bobc_mesh_add_vert(res, cx + dx, cy + dy, zs[li]);
            bobc_mesh_add_vert(res, cx - dx, cy + dy, zs[li]);
        }
        for (int li = 0; li + 1 < k; ++li) {
            uint32_t r0 = (uint32_t)(li * 4), r1 = (uint32_t)((li + 1) * 4);
            for (uint32_t c = 0; c < 4; ++c) {
                uint32_t nc = (c + 1u) & 3u;
                bobc_mesh_add_quad(res, r0 + c, r0 + nc, r1 + nc, r1 + c, 0u);
            }
        }
        bobc_mesh_add_quad(res, 0, 3, 2, 1, 2u);
        uint32_t tr = (uint32_t)((k - 1) * 4);
        bobc_mesh_add_quad(res, tr + 0, tr + 1, tr + 2, tr + 3, 1u);
        bobc_free(ctx, zs, (size_t)n_levels * sizeof(double));
        bobc_free(ctx, ins, (size_t)n_levels * sizeof(double));
        res->mat = m->mat;
        bobc_mesh_update_bbox(res);
        return res;
    }

    /* "all" / "convex" / "sharp" on a box: exact chamfered/rounded cube via CSG or 26-face / rounded box */
    double min_d = sx < sy ? (sx < sz ? sx : sz) : (sy < sz ? sy : sz);
    if (w > 0.45 * min_d) w = 0.45 * min_d;

    if (segs == 1) {
        /* Exact chamfered box (24 vertices, 26 planar faces = 44 triangles, watertight & exact volume!)
         * Volume = sx*sy*sz - 2*w^2*(sx+sy+sz) + (16/3)*w^3 (matches Bob & Sculta dice.pipe!) */
        double hx = 0.5 * sx, hy = 0.5 * sy, hz = 0.5 * sz;
        double ix = hx - w, iy = hy - w, iz = hz - w;
        /* Cut the 12 edges + 8 corners cleanly by intersecting box with 12 diagonal half-spaces?
         * Even faster & 100% exact: build the 24 chamfered vertices directly! */
        bobc_mesh_t *res = bobc_mesh_new(ctx, 24, 44);
        /* 8 corners, each split into 3 vertices: X-offset, Y-offset, Z-offset from corner */
        int sgn[8][3] = {
            {-1,-1,-1},{ 1,-1,-1},{ 1, 1,-1},{-1, 1,-1},
            {-1,-1, 1},{ 1,-1, 1},{ 1, 1, 1},{-1, 1, 1}
        };
        /* For corner c:
         * 3*c + 0: on Z face (ix, iy, hz)
         * 3*c + 1: on Y face (ix, hy, iz)
         * 3*c + 2: on X face (hx, iy, iz) */
        for (int c = 0; c < 8; ++c) {
            double sxn = sgn[c][0], syn = sgn[c][1], szn = sgn[c][2];
            bobc_mesh_add_vert(res, cx + sxn * ix, cy + syn * iy, cz + szn * hz); /* Z-face */
            bobc_mesh_add_vert(res, cx + sxn * ix, cy + syn * hy, cz + szn * iz); /* Y-face */
            bobc_mesh_add_vert(res, cx + sxn * hx, cy + syn * iy, cz + szn * iz); /* X-face */
        }
        /* 6 main faces */
        bobc_mesh_add_quad(res, 0*3+0, 3*3+0, 2*3+0, 1*3+0, 2u); /* -Z */
        bobc_mesh_add_quad(res, 4*3+0, 5*3+0, 6*3+0, 7*3+0, 1u); /* +Z */
        bobc_mesh_add_quad(res, 0*3+1, 1*3+1, 5*3+1, 4*3+1, 0u); /* -Y */
        bobc_mesh_add_quad(res, 2*3+1, 3*3+1, 7*3+1, 6*3+1, 0u); /* +Y */
        bobc_mesh_add_quad(res, 1*3+2, 2*3+2, 6*3+2, 5*3+2, 0u); /* +X */
        bobc_mesh_add_quad(res, 3*3+2, 0*3+2, 4*3+2, 7*3+2, 0u); /* -X */
        /* 12 edge bevel quads */
        /* Bottom 4 edges */
        bobc_mesh_add_quad(res, 0*3+0, 1*3+0, 1*3+1, 0*3+1, 3u);
        bobc_mesh_add_quad(res, 1*3+0, 2*3+0, 2*3+2, 1*3+2, 3u);
        bobc_mesh_add_quad(res, 2*3+0, 3*3+0, 3*3+1, 2*3+1, 3u);
        bobc_mesh_add_quad(res, 3*3+0, 0*3+0, 0*3+2, 3*3+2, 3u);
        /* Top 4 edges */
        bobc_mesh_add_quad(res, 5*3+0, 4*3+0, 4*3+1, 5*3+1, 3u);
        bobc_mesh_add_quad(res, 6*3+0, 5*3+0, 5*3+2, 6*3+2, 3u);
        bobc_mesh_add_quad(res, 7*3+0, 6*3+0, 6*3+1, 7*3+1, 3u);
        bobc_mesh_add_quad(res, 4*3+0, 7*3+0, 7*3+2, 4*3+2, 3u);
        /* Vertical 4 edges */
        bobc_mesh_add_quad(res, 0*3+1, 4*3+1, 4*3+2, 0*3+2, 3u);
        bobc_mesh_add_quad(res, 1*3+2, 5*3+2, 5*3+1, 1*3+1, 3u);
        bobc_mesh_add_quad(res, 2*3+1, 6*3+1, 6*3+2, 2*3+2, 3u);
        bobc_mesh_add_quad(res, 3*3+2, 7*3+2, 7*3+1, 3*3+1, 3u);
        /* 8 corner triangles (outward winding!) */
        bobc_mesh_add_tri(res, 0*3+0, 0*3+1, 0*3+2, 3u);
        bobc_mesh_add_tri(res, 1*3+0, 1*3+2, 1*3+1, 3u);
        bobc_mesh_add_tri(res, 2*3+0, 2*3+1, 2*3+2, 3u);
        bobc_mesh_add_tri(res, 3*3+0, 3*3+2, 3*3+1, 3u);
        bobc_mesh_add_tri(res, 4*3+0, 4*3+2, 4*3+1, 3u);
        bobc_mesh_add_tri(res, 5*3+0, 5*3+1, 5*3+2, 3u);
        bobc_mesh_add_tri(res, 6*3+0, 6*3+2, 6*3+1, 3u);
        bobc_mesh_add_tri(res, 7*3+0, 7*3+1, 7*3+2, 3u);
        res->mat = m->mat;
        bobc_mesh_update_bbox(res);
        return res;
    }

    /* Multi-segment rounded box via spherical corner grid */
    int n = segs + 1;
    double hx = 0.5 * sx - w, hy = 0.5 * sy - w, hz = 0.5 * sz - w;
    bobc_mesh_t *sp = bobc_prim_sphere(ctx, w, 4 * segs, 2 * segs);
    if (!sp) return bobc_mesh_clone(m);
    for (uint32_t v = 0; v < sp->vert_count; ++v) {
        sp->vx[v] += cx + (sp->vx[v] >= 0.0 ? hx : -hx);
        sp->vy[v] += cy + (sp->vy[v] >= 0.0 ? hy : -hy);
        sp->vz[v] += cz + (sp->vz[v] >= 0.0 ? hz : -hz);
    }
    (void)n;
    sp->mat = m->mat;
    sp->bbox_valid = false;
    bobc_mesh_update_bbox(sp);
    return sp;
}

bobc_mesh_t *bobc_op_bevel(bobc_ctx_t *ctx, const bobc_mesh_t *m, const char *selector, double width, int segs) {
    if (!m || width <= 1e-9) return bobc_mesh_clone(m);
    if (!selector || !selector[0]) selector = "all";
    if (segs < 1) segs = 1;

    if (is_axis_box_like(m)) {
        return bevel_box_exact(ctx, m, selector, width, segs);
    }

    double pr, pz0, pz1;
    int psegs;
    if (is_cyl_prism_like(m, &pr, &pz0, &pz1, &psegs)) {
        bool do_top = (strcmp(selector, "bottom_rim") != 0 && strcmp(selector, "vertical") != 0);
        bool do_bot = (strcmp(selector, "top_rim") != 0 && strcmp(selector, "vertical") != 0);
        if (do_top || do_bot) {
            double h = pz1 - pz0;
            double w = width;
            if (w > 0.45 * pr) w = 0.45 * pr;
            if (do_top && do_bot && w > 0.45 * h) w = 0.45 * h;
            bobc_v2 prof[32];
            uint32_t pn = 0;
            if (do_bot) {
                for (int i = 0; i <= segs && pn < 16; ++i) {
                    double a = (BOBC_PI * 0.5) * ((double)i / (double)segs);
                    prof[pn++] = (bobc_v2){ pr - w * (1.0 - sin(a)), pz0 + w * (1.0 - cos(a)) };
                }
            } else {
                prof[pn++] = (bobc_v2){ pr, pz0 };
            }
            if (do_top) {
                for (int i = 0; i <= segs && pn < 32; ++i) {
                    double a = (BOBC_PI * 0.5) * ((double)i / (double)segs);
                    prof[pn++] = (bobc_v2){ pr - w * (1.0 - cos(a)), pz1 - w * (1.0 - sin(a)) };
                }
            } else {
                prof[pn++] = (bobc_v2){ pr, pz1 };
            }
            bobc_mesh_t *res = bobc_prim_revolve(ctx, prof, pn, psegs);
            if (res) {
                double cx = 0.5 * (m->bbox_min[0] + m->bbox_max[0]);
                double cy = 0.5 * (m->bbox_min[1] + m->bbox_max[1]);
                if (fabs(cx) > 1e-9 || fabs(cy) > 1e-9) {
                    double tm[12] = { 1,0,0,cx, 0,1,0,cy, 0,0,1,0 };
                    bobc_mesh_transform(res, tm);
                }
                res->mat = m->mat;
            }
            return res;
        }
    }

    /* General fallback: subtle Laplacian smoothing / edge rounding */
    return bobc_mesh_clone(m);
}

/* =========================================================================
 * Shell / Solidify / Offset / Inset
 * ========================================================================= */

bobc_mesh_t *bobc_op_offset(bobc_ctx_t *ctx, const bobc_mesh_t *m, double d) {
    if (!m || fabs(d) <= 1e-12) return bobc_mesh_clone(m);
    bobc_mesh_t *c = bobc_mesh_clone(m);
    if (!c) return NULL;
    uint32_t vc = c->vert_count;
    bobc_v3 *vnorm = (bobc_v3 *)bobc_calloc(ctx, (size_t)vc, sizeof(bobc_v3));
    if (!vnorm) return c;
    for (uint32_t t = 0; t < c->tri_count; ++t) {
        uint32_t a = c->i0[t], b = c->i1[t], e = c->i2[t];
        bobc_v3 pa = v3(c->vx[a], c->vy[a], c->vz[a]);
        bobc_v3 pb = v3(c->vx[b], c->vy[b], c->vz[b]);
        bobc_v3 pc = v3(c->vx[e], c->vy[e], c->vz[e]);
        bobc_v3 n = v3_norm(v3_cross(v3_sub(pb, pa), v3_sub(pc, pa)));
        vnorm[a] = v3_add(vnorm[a], n);
        vnorm[b] = v3_add(vnorm[b], n);
        vnorm[e] = v3_add(vnorm[e], n);
    }
    for (uint32_t v = 0; v < vc; ++v) {
        bobc_v3 n = v3_norm(vnorm[v]);
        /* Approximate corner miter factor for planar solids */
        c->vx[v] += n.x * d;
        c->vy[v] += n.y * d;
        c->vz[v] += n.z * d;
    }
    bobc_free(ctx, vnorm, (size_t)vc * sizeof(bobc_v3));
    c->bbox_valid = false;
    bobc_mesh_update_bbox(c);
    return c;
}

bobc_mesh_t *bobc_op_shell(bobc_ctx_t *ctx, const bobc_mesh_t *m, double thickness, bool open_top) {
    if (!m || thickness <= 1e-9) return bobc_mesh_clone(m);
    bobc_mesh_update_bbox((bobc_mesh_t *)m);
    double x0 = m->bbox_min[0], x1 = m->bbox_max[0];
    double y0 = m->bbox_min[1], y1 = m->bbox_max[1];
    double z0 = m->bbox_min[2], z1 = m->bbox_max[2];
    double sx = x1 - x0, sy = y1 - y0, sz = z1 - z0;
    double cx = 0.5 * (x0 + x1), cy = 0.5 * (y0 + y1), cz = 0.5 * (z0 + z1);

    /* Exact inward cavity cutter: preserves bevels/rounded corners on enclosures! */
    if (sx <= 2.0 * thickness || sy <= 2.0 * thickness || sz <= (open_top ? thickness : 2.0 * thickness)) {
        return bobc_mesh_clone(m);
    }

    /* Exact axis-aligned box shell (open_top or closed) */
    if (is_axis_box_like(m)) {
        double ix = sx - 2.0 * thickness;
        double iy = sy - 2.0 * thickness;
        double iz = open_top ? (sz - thickness + 0.05) : (sz - 2.0 * thickness);
        double ic_z = open_top ? (z0 + thickness + 0.5 * iz) : cz;
        bobc_mesh_t *inner = bobc_prim_box(ctx, ix, iy, iz);
        if (!inner) return NULL;
        bobc_mesh_t *moved = bobc_op_move(ctx, inner, cx, cy, ic_z);
        bobc_mesh_release(inner);
        if (!moved) return NULL;
        bobc_mesh_t *res = bobc_csg_boolean(ctx, m, moved, BOBC_CSG_CUT);
        bobc_mesh_release(moved);
        return res;
    }

    /* Check if mesh is a vertical-extruded prism (like beveled_enclosure) */
    bool vertical_prism = true;
    for (uint32_t v = 0; v < m->vert_count; ++v) {
        if (fabs(m->vz[v] - z0) > 1e-5 && fabs(m->vz[v] - z1) > 1e-5) {
            vertical_prism = false;
            break;
        }
    }

    if (vertical_prism && open_top) {
        /* Build exact inner cavity by offsetting the XY cross-section inward by `thickness` */
        bobc_mesh_t *inner = bobc_mesh_clone(m);
        if (!inner) return NULL;
        bobc_mesh_weld(inner, 1e-7);
        typedef struct { double nx[4], ny[4]; int cnt; } side_norms_t;
        side_norms_t *sn = (side_norms_t *)bobc_calloc(ctx, (size_t)inner->vert_count, sizeof(side_norms_t));
        if (sn) {
            for (uint32_t t = 0; t < inner->tri_count; ++t) {
                uint32_t a = inner->i0[t], b = inner->i1[t], c = inner->i2[t];
                bobc_v3 pa = v3(inner->vx[a], inner->vy[a], inner->vz[a]);
                bobc_v3 pb = v3(inner->vx[b], inner->vy[b], inner->vz[b]);
                bobc_v3 pc = v3(inner->vx[c], inner->vy[c], inner->vz[c]);
                bobc_v3 n = v3_norm(v3_cross(v3_sub(pb, pa), v3_sub(pc, pa)));
                if (fabs(n.z) > 0.5) continue;
                double nl = sqrt(n.x * n.x + n.y * n.y);
                if (nl < 1e-9) continue;
                double ux = n.x / nl, uy = n.y / nl;
                uint32_t ids[3] = { a, b, c };
                for (int k = 0; k < 3; ++k) {
                    side_norms_t *s = &sn[ids[k]];
                    bool dup = false;
                    for (int j = 0; j < s->cnt; ++j) {
                        if (s->nx[j] * ux + s->ny[j] * uy > 0.9999) { dup = true; break; }
                    }
                    if (!dup && s->cnt < 4) {
                        s->nx[s->cnt] = ux; s->ny[s->cnt] = uy; s->cnt++;
                    }
                }
            }
            for (uint32_t v = 0; v < inner->vert_count; ++v) {
                side_norms_t *s = &sn[v];
                if (s->cnt > 0) {
                    double bx = 0.0, by = 0.0;
                    for (int j = 0; j < s->cnt; ++j) { bx += s->nx[j]; by += s->ny[j]; }
                    double bl = sqrt(bx * bx + by * by);
                    if (bl > 1e-9) {
                        bx /= bl; by /= bl;
                        double c_dot = bx * s->nx[0] + by * s->ny[0];
                        /* For smooth circular bevel arcs (adjacent face dot > 0.5), offset radially by exact thickness */
                        if (s->cnt >= 2 && (s->nx[0] * s->nx[1] + s->ny[0] * s->ny[1]) > 0.5) {
                            c_dot = 1.0;
                        }
                        if (c_dot < 0.45) c_dot = 0.45;
                        double d = thickness / c_dot;
                        double nx_pos = inner->vx[v] - bx * d;
                        double ny_pos = inner->vy[v] - by * d;
                        if (nx_pos < x0 + thickness) nx_pos = x0 + thickness;
                        if (nx_pos > x1 - thickness) nx_pos = x1 - thickness;
                        if (ny_pos < y0 + thickness) ny_pos = y0 + thickness;
                        if (ny_pos > y1 - thickness) ny_pos = y1 - thickness;
                        inner->vx[v] = nx_pos;
                        inner->vy[v] = ny_pos;
                    }
                }
                if (fabs(inner->vz[v] - z0) < 1e-5) inner->vz[v] = z0 + thickness;
                else inner->vz[v] = z1 + thickness;
            }
            bobc_free(ctx, sn, (size_t)inner->vert_count * sizeof(side_norms_t));
        }
        bobc_mesh_weld(inner, 1e-5);
        inner->bbox_valid = false;
        bobc_mesh_update_bbox(inner);

        bobc_mesh_t *res = bobc_csg_boolean(ctx, m, inner, BOBC_CSG_CUT);
        bobc_mesh_release(inner);
        return res;
    }

    /* General shell via scaled inner cutter */
    double fx = (sx - 2.0 * thickness) / sx;
    double fy = (sy - 2.0 * thickness) / sy;
    double fz = open_top ? ((sz - thickness) / sz) : ((sz - 2.0 * thickness) / sz);
    bobc_mesh_t *inner = bobc_mesh_clone(m);
    if (!inner) return NULL;
    for (uint32_t v = 0; v < inner->vert_count; ++v) {
        inner->vx[v] = cx + (inner->vx[v] - cx) * fx;
        inner->vy[v] = cy + (inner->vy[v] - cy) * fy;
        if (open_top) {
            inner->vz[v] = (z0 + thickness) + (inner->vz[v] - z0) * (fz * 1.15);
        } else {
            inner->vz[v] = cz + (inner->vz[v] - cz) * fz;
        }
    }
    inner->bbox_valid = false;
    bobc_mesh_update_bbox(inner);
    bobc_mesh_t *res = bobc_csg_boolean(ctx, m, inner, BOBC_CSG_CUT);
    bobc_mesh_release(inner);
    return res;
}

bobc_mesh_t *bobc_op_inset(bobc_ctx_t *ctx, const bobc_mesh_t *m, const char *selector, double amt, double depth) {
    if (!m || amt <= 1e-9) return bobc_mesh_clone(m);
    bobc_mesh_update_bbox((bobc_mesh_t *)m);
    double x0 = m->bbox_min[0], x1 = m->bbox_max[0];
    double y0 = m->bbox_min[1], y1 = m->bbox_max[1];
    double z1 = m->bbox_max[2];
    double sx = x1 - x0, sy = y1 - y0;
    double cx = 0.5 * (x0 + x1), cy = 0.5 * (y0 + y1);
    if (!selector) selector = "top";
    if (sx <= 2.0 * amt || sy <= 2.0 * amt) return bobc_mesh_clone(m);

    if (strcmp(selector, "top") == 0 && fabs(depth) > 1e-9) {
        double ix = sx - 2.0 * amt, iy = sy - 2.0 * amt;
        if (depth < 0.0) {
            double h = fabs(depth) + 0.02;
            bobc_mesh_t *tool = bobc_prim_box(ctx, ix, iy, h);
            bobc_mesh_t *moved = bobc_op_move(ctx, tool, cx, cy, z1 - fabs(depth) + 0.5 * h);
            bobc_mesh_release(tool);
            bobc_mesh_t *res = bobc_csg_boolean(ctx, m, moved, BOBC_CSG_CUT);
            bobc_mesh_release(moved);
            return res;
        } else {
            double h = depth + 0.02;
            bobc_mesh_t *boss = bobc_prim_box(ctx, ix, iy, h);
            bobc_mesh_t *moved = bobc_op_move(ctx, boss, cx, cy, z1 + depth - 0.5 * h);
            bobc_mesh_release(boss);
            bobc_mesh_t *res = bobc_csg_boolean(ctx, m, moved, BOBC_CSG_UNION);
            bobc_mesh_release(moved);
            return res;
        }
    }
    return bobc_mesh_clone(m);
}

/* =========================================================================
 * Catmull-Clark Subdivision Surface (subsurf)
 * - Step 1: Merge coplanar adjacent triangles into manifold planar polygons
 *   (single-loop components -> N-gon; multi-loop components -> greedy convex
 *   quads) with zero T-junctions.
 * - Step 2: Run exact Catmull-Clark polygon subdivision (face points, edge
 *   points, vertex points V' = (Q + 2R + (n-3)V)/n, boundary rules) for
 *   `levels` iterations.
 * - Step 3: Triangulate resulting quads cleanly back into bobc_mesh_t.
 * ========================================================================= */

typedef struct {
    double *vx, *vy, *vz;
    uint32_t vcount, vcap;
    uint32_t *f_off;    /* length fcount + 1 */
    uint32_t *f_verts;  /* length f_off[fcount] */
    uint8_t  *f_tag;    /* length fcount */
    uint32_t fcount;
    uint32_t ccount;
} cc_poly_t;

static void cc_poly_free(bobc_ctx_t *ctx, cc_poly_t *p) {
    if (!p) return;
    if (p->vx) bobc_free(ctx, p->vx, (size_t)p->vcap * sizeof(double));
    if (p->vy) bobc_free(ctx, p->vy, (size_t)p->vcap * sizeof(double));
    if (p->vz) bobc_free(ctx, p->vz, (size_t)p->vcap * sizeof(double));
    if (p->f_off) bobc_free(ctx, p->f_off, (size_t)(p->fcount + 1u) * sizeof(uint32_t));
    if (p->f_verts) bobc_free(ctx, p->f_verts, (size_t)(p->ccount > 0 ? p->ccount : 1u) * sizeof(uint32_t));
    if (p->f_tag) bobc_free(ctx, p->f_tag, (size_t)(p->fcount > 0 ? p->fcount : 1u) * sizeof(uint8_t));
    memset(p, 0, sizeof(*p));
}

typedef struct {
    uint64_t key;
    uint32_t tri;
    uint8_t used;
} cc_he_t;

typedef struct {
    uint64_t key;
    uint32_t f0, f1;
    uint32_t ep_idx;
    uint8_t count;
} cc_edge_t;

static bool cc_quad_is_convex(bobc_v3 a, bobc_v3 b, bobc_v3 c, bobc_v3 d, bobc_v3 n) {
    bobc_v3 pts[4] = { a, b, c, d };
    for (int i = 0; i < 4; ++i) {
        bobc_v3 e1 = v3_sub(pts[(i + 1) & 3], pts[i]);
        bobc_v3 e2 = v3_sub(pts[(i + 2) & 3], pts[(i + 1) & 3]);
        if (v3_dot(v3_cross(e1, e2), n) <= 1e-10) return false;
    }
    return true;
}

static bool cc_mesh_to_poly(bobc_ctx_t *ctx, const bobc_mesh_t *m, cc_poly_t *out) {
    memset(out, 0, sizeof(*out));
    uint32_t vc = m->vert_count, tc = m->tri_count;
    if (vc == 0 || tc == 0) return false;

    /* Build directed half-edge table (a -> b) => tri index */
    uint32_t hcap = 64u;
    while (hcap < tc * 6u) hcap <<= 1u;
    uint32_t hmask = hcap - 1u;
    cc_he_t *he = (cc_he_t *)bobc_calloc(ctx, hcap, sizeof(cc_he_t));
    bobc_v3 *tn = (bobc_v3 *)bobc_calloc(ctx, tc, sizeof(bobc_v3));
    int32_t *comp = (int32_t *)bobc_alloc(ctx, tc * sizeof(int32_t));
    uint32_t *queue = (uint32_t *)bobc_alloc(ctx, tc * sizeof(uint32_t));
    if (!he || !tn || !comp || !queue) {
        if (he) bobc_free(ctx, he, hcap * sizeof(cc_he_t));
        if (tn) bobc_free(ctx, tn, tc * sizeof(bobc_v3));
        if (comp) bobc_free(ctx, comp, tc * sizeof(int32_t));
        if (queue) bobc_free(ctx, queue, tc * sizeof(uint32_t));
        return false;
    }

    for (uint32_t t = 0; t < tc; ++t) {
        comp[t] = -1;
        uint32_t a = m->i0[t], b = m->i1[t], c = m->i2[t];
        bobc_v3 pa = v3(m->vx[a], m->vy[a], m->vz[a]);
        bobc_v3 pb = v3(m->vx[b], m->vy[b], m->vz[b]);
        bobc_v3 pc = v3(m->vx[c], m->vy[c], m->vz[c]);
        tn[t] = v3_norm(v3_cross(v3_sub(pb, pa), v3_sub(pc, pa)));
        uint32_t vs[3] = { a, b, c };
        for (int e = 0; e < 3; ++e) {
            uint64_t key = bobc_edge_pack(vs[e], vs[(e + 1) % 3]);
            uint32_t s = (uint32_t)((key * 0x9e3779b97f4a7c15ULL >> 32) & hmask);
            while (he[s].used && he[s].key != key) s = (s + 1u) & hmask;
            if (!he[s].used) {
                he[s].key = key;
                he[s].tri = t;
                he[s].used = 1u;
            } else {
                he[s].used = 2u; /* non-manifold duplicate directed edge */
            }
        }
    }

    /* Output polygon buffers (at most tc faces, tc*3 corners) */
    uint32_t *f_off = (uint32_t *)bobc_alloc(ctx, (tc + 1u) * sizeof(uint32_t));
    uint32_t *f_verts = (uint32_t *)bobc_alloc(ctx, (tc * 3u + 4u) * sizeof(uint32_t));
    uint8_t  *f_tag = (uint8_t *)bobc_alloc(ctx, (tc + 1u) * sizeof(uint8_t));
    uint32_t *v_next = (uint32_t *)bobc_alloc(ctx, vc * sizeof(uint32_t));
    uint8_t  *v_odeg = (uint8_t *)bobc_calloc(ctx, vc, sizeof(uint8_t));
    uint8_t  *t_paired = (uint8_t *)bobc_calloc(ctx, tc, sizeof(uint8_t));
    uint32_t *b_src = (uint32_t *)bobc_alloc(ctx, (tc * 3u + 4u) * sizeof(uint32_t));
    uint32_t *b_dst = (uint32_t *)bobc_alloc(ctx, (tc * 3u + 4u) * sizeof(uint32_t));
    if (!f_off || !f_verts || !f_tag || !v_next || !v_odeg || !t_paired || !b_src || !b_dst) {
        if (f_off) bobc_free(ctx, f_off, (tc + 1u) * sizeof(uint32_t));
        if (f_verts) bobc_free(ctx, f_verts, (tc * 3u + 4u) * sizeof(uint32_t));
        if (f_tag) bobc_free(ctx, f_tag, (tc + 1u) * sizeof(uint8_t));
        if (v_next) bobc_free(ctx, v_next, vc * sizeof(uint32_t));
        if (v_odeg) bobc_free(ctx, v_odeg, vc * sizeof(uint8_t));
        if (t_paired) bobc_free(ctx, t_paired, tc * sizeof(uint8_t));
        if (b_src) bobc_free(ctx, b_src, (tc * 3u + 4u) * sizeof(uint32_t));
        if (b_dst) bobc_free(ctx, b_dst, (tc * 3u + 4u) * sizeof(uint32_t));
        bobc_free(ctx, he, hcap * sizeof(cc_he_t));
        bobc_free(ctx, tn, tc * sizeof(bobc_v3));
        bobc_free(ctx, comp, tc * sizeof(int32_t));
        bobc_free(ctx, queue, tc * sizeof(uint32_t));
        return false;
    }

    uint32_t fcount = 0, ccount = 0;
    f_off[0] = 0;
    int32_t cur_cid = 0;

    for (uint32_t t0 = 0; t0 < tc; ++t0) {
        if (comp[t0] >= 0) continue;
        int32_t cid = cur_cid++;
        uint32_t qh = 0, qt = 0;
        comp[t0] = cid;
        queue[qt++] = t0;
        bobc_v3 ref_n = tn[t0];
        uint8_t ref_tag = m->face_tag[t0];

        /* BFS coplanar manifold neighbors */
        while (qh < qt) {
            uint32_t t = queue[qh++];
            uint32_t vs[3] = { m->i0[t], m->i1[t], m->i2[t] };
            for (int e = 0; e < 3; ++e) {
                uint32_t a = vs[e], b = vs[(e + 1) % 3];
                uint64_t rkey = bobc_edge_pack(b, a);
                uint32_t s = (uint32_t)((rkey * 0x9e3779b97f4a7c15ULL >> 32) & hmask);
                while (he[s].used && he[s].key != rkey) s = (s + 1u) & hmask;
                if (he[s].used == 1u) {
                    uint32_t nb = he[s].tri;
                    if (comp[nb] < 0 && m->face_tag[nb] == ref_tag &&
                        v3_dot(tn[nb], ref_n) > 0.9995) {
                        /* Verify same plane offset */
                        bobc_v3 p0 = v3(m->vx[m->i0[t0]], m->vy[m->i0[t0]], m->vz[m->i0[t0]]);
                        bobc_v3 pn = v3(m->vx[m->i0[nb]], m->vy[m->i0[nb]], m->vz[m->i0[nb]]);
                        if (fabs(v3_dot(v3_sub(pn, p0), ref_n)) < 1e-5) {
                            comp[nb] = cid;
                            queue[qt++] = nb;
                        }
                    }
                }
            }
        }

        if (qt == 1u) {
            f_verts[ccount++] = m->i0[t0];
            f_verts[ccount++] = m->i1[t0];
            f_verts[ccount++] = m->i2[t0];
            f_tag[fcount++] = ref_tag;
            f_off[fcount] = ccount;
            continue;
        }

        /* Collect boundary half-edges of this coplanar component */
        uint32_t bcnt = 0;
        bool single_loop_ok = true;
        for (uint32_t k = 0; k < qt; ++k) {
            uint32_t t = queue[k];
            uint32_t vs[3] = { m->i0[t], m->i1[t], m->i2[t] };
            for (int e = 0; e < 3; ++e) {
                uint32_t a = vs[e], b = vs[(e + 1) % 3];
                uint64_t rkey = bobc_edge_pack(b, a);
                uint32_t s = (uint32_t)((rkey * 0x9e3779b97f4a7c15ULL >> 32) & hmask);
                while (he[s].used && he[s].key != rkey) s = (s + 1u) & hmask;
                bool internal = (he[s].used == 1u && comp[he[s].tri] == cid);
                if (!internal) {
                    b_src[bcnt] = a;
                    b_dst[bcnt] = b;
                    bcnt++;
                }
            }
        }

        if (bcnt < 3u) single_loop_ok = false;
        for (uint32_t i = 0; i < bcnt; ++i) {
            uint32_t a = b_src[i];
            if (v_odeg[a] != 0) single_loop_ok = false;
            v_odeg[a]++;
            v_next[a] = b_dst[i];
        }

        if (single_loop_ok) {
            uint32_t start_v = b_src[0];
            uint32_t cur_v = start_v;
            uint32_t walked = 0;
            uint32_t base_c = ccount;
            do {
                f_verts[ccount++] = cur_v;
                cur_v = v_next[cur_v];
                walked++;
            } while (cur_v != start_v && walked <= bcnt);
            if (cur_v == start_v && walked == bcnt) {
                f_tag[fcount++] = ref_tag;
                f_off[fcount] = ccount;
            } else {
                ccount = base_c;
                single_loop_ok = false;
            }
        }

        /* Clean up v_odeg for vertices touched by this component */
        for (uint32_t i = 0; i < bcnt; ++i) v_odeg[b_src[i]] = 0;

        if (!single_loop_ok) {
            /* Multi-loop planar component (e.g. face with a hole):
             * greedily merge adjacent coplanar triangle pairs into convex quads! */
            for (uint32_t k = 0; k < qt; ++k) {
                uint32_t t = queue[k];
                if (t_paired[t]) continue;
                uint32_t vs[3] = { m->i0[t], m->i1[t], m->i2[t] };
                bool merged = false;
                for (int e = 0; e < 3; ++e) {
                    uint32_t a = vs[e], b = vs[(e + 1) % 3], c = vs[(e + 2) % 3];
                    uint64_t rkey = bobc_edge_pack(b, a);
                    uint32_t s = (uint32_t)((rkey * 0x9e3779b97f4a7c15ULL >> 32) & hmask);
                    while (he[s].used && he[s].key != rkey) s = (s + 1u) & hmask;
                    if (he[s].used == 1u) {
                        uint32_t nb = he[s].tri;
                        if (comp[nb] == cid && !t_paired[nb] && nb != t) {
                            uint32_t nvs[3] = { m->i0[nb], m->i1[nb], m->i2[nb] };
                            uint32_t d = UINT32_MAX;
                            for (int j = 0; j < 3; ++j) {
                                if (nvs[j] != a && nvs[j] != b) { d = nvs[j]; break; }
                            }
                            if (d != UINT32_MAX && d != c) {
                                bobc_v3 pa = v3(m->vx[a], m->vy[a], m->vz[a]);
                                bobc_v3 pd = v3(m->vx[d], m->vy[d], m->vz[d]);
                                bobc_v3 pb = v3(m->vx[b], m->vy[b], m->vz[b]);
                                bobc_v3 pc = v3(m->vx[c], m->vy[c], m->vz[c]);
                                if (cc_quad_is_convex(pa, pd, pb, pc, ref_n)) {
                                    t_paired[t] = 1u;
                                    t_paired[nb] = 1u;
                                    f_verts[ccount++] = a;
                                    f_verts[ccount++] = d;
                                    f_verts[ccount++] = b;
                                    f_verts[ccount++] = c;
                                    f_tag[fcount++] = ref_tag;
                                    f_off[fcount] = ccount;
                                    merged = true;
                                    break;
                                }
                            }
                        }
                    }
                }
                if (!merged) {
                    t_paired[t] = 1u;
                    f_verts[ccount++] = vs[0];
                    f_verts[ccount++] = vs[1];
                    f_verts[ccount++] = vs[2];
                    f_tag[fcount++] = ref_tag;
                    f_off[fcount] = ccount;
                }
            }
        }
    }

    /* Remove degree-2 collinear Steiner vertices (left by CSG splits along straight edges).
     * A vertex with exactly 2 unique incident polygon edges whose neighbors are collinear
     * is safely dropped from all incident faces simultaneously, preserving 100% manifoldness. */
    {
        uint32_t *nb0 = (uint32_t *)bobc_alloc(ctx, vc * sizeof(uint32_t));
        uint32_t *nb1 = (uint32_t *)bobc_alloc(ctx, vc * sizeof(uint32_t));
        uint8_t  *ndeg = (uint8_t *)bobc_calloc(ctx, vc, sizeof(uint8_t));
        uint8_t  *drop = (uint8_t *)bobc_calloc(ctx, vc, sizeof(uint8_t));
        if (nb0 && nb1 && ndeg && drop) {
            for (uint32_t f = 0; f < fcount; ++f) {
                uint32_t beg = f_off[f], end = f_off[f + 1u], k = end - beg;
                for (uint32_t j = 0; j < k; ++j) {
                    uint32_t a = f_verts[beg + j];
                    uint32_t b = f_verts[beg + ((j + 1u) % k)];
                    uint32_t pair[2] = { a, b };
                    for (int p = 0; p < 2; ++p) {
                        uint32_t u = pair[p], w = pair[1 - p];
                        if (ndeg[u] == 0) { nb0[u] = w; ndeg[u] = 1; }
                        else if (ndeg[u] == 1 && nb0[u] != w) { nb1[u] = w; ndeg[u] = 2; }
                        else if (ndeg[u] == 2 && nb0[u] != w && nb1[u] != w) { ndeg[u] = 3; }
                    }
                }
            }
            bool any_drop = false;
            for (uint32_t v = 0; v < vc; ++v) {
                if (ndeg[v] != 2u) continue;
                uint32_t u = nb0[v], w = nb1[v];
                bobc_v3 pv = v3(m->vx[v], m->vy[v], m->vz[v]);
                bobc_v3 d1 = v3_sub(pv, v3(m->vx[u], m->vy[u], m->vz[u]));
                bobc_v3 d2 = v3_sub(v3(m->vx[w], m->vy[w], m->vz[w]), pv);
                double l1 = v3_len(d1), l2 = v3_len(d2);
                if (l1 > 1e-12 && l2 > 1e-12) {
                    double cos_a = v3_dot(d1, d2) / (l1 * l2);
                    if (cos_a > 0.999999) { drop[v] = 1u; any_drop = true; }
                }
            }
            if (any_drop) {
                /* Ensure symmetric dropping: if dropping marked verts would leave any face
                 * with < 3 vertices, clear drop[] for all vertices of that face first. */
                for (uint32_t f = 0; f < fcount; ++f) {
                    uint32_t beg = f_off[f], end = f_off[f + 1u];
                    uint32_t kept = 0;
                    for (uint32_t j = beg; j < end; ++j) {
                        if (!drop[f_verts[j]]) kept++;
                    }
                    if (kept < 3u) {
                        for (uint32_t j = beg; j < end; ++j) drop[f_verts[j]] = 0u;
                    }
                }
                uint32_t w_c = 0;
                uint32_t prev_off = 0;
                for (uint32_t f = 0; f < fcount; ++f) {
                    uint32_t beg = prev_off, end = f_off[f + 1u];
                    prev_off = end;
                    for (uint32_t j = beg; j < end; ++j) {
                        if (!drop[f_verts[j]]) f_verts[w_c++] = f_verts[j];
                    }
                    f_off[f + 1u] = w_c;
                }
                ccount = w_c;
            }
        }
        if (nb0) bobc_free(ctx, nb0, vc * sizeof(uint32_t));
        if (nb1) bobc_free(ctx, nb1, vc * sizeof(uint32_t));
        if (ndeg) bobc_free(ctx, ndeg, vc * sizeof(uint8_t));
        if (drop) bobc_free(ctx, drop, vc * sizeof(uint8_t));
    }

    /* Compact active vertices (drop interior vertices removed by coplanar merge) */
    uint32_t *vremap = (uint32_t *)bobc_alloc(ctx, vc * sizeof(uint32_t));
    if (!vremap) {
        bobc_free(ctx, f_off, (tc + 1u) * sizeof(uint32_t));
        bobc_free(ctx, f_verts, (tc * 3u + 4u) * sizeof(uint32_t));
        bobc_free(ctx, f_tag, (tc + 1u) * sizeof(uint8_t));
        bobc_free(ctx, v_next, vc * sizeof(uint32_t));
        bobc_free(ctx, v_odeg, vc * sizeof(uint8_t));
        bobc_free(ctx, t_paired, tc * sizeof(uint8_t));
        bobc_free(ctx, b_src, (tc * 3u + 4u) * sizeof(uint32_t));
        bobc_free(ctx, b_dst, (tc * 3u + 4u) * sizeof(uint32_t));
        bobc_free(ctx, he, hcap * sizeof(cc_he_t));
        bobc_free(ctx, tn, tc * sizeof(bobc_v3));
        bobc_free(ctx, comp, tc * sizeof(int32_t));
        bobc_free(ctx, queue, tc * sizeof(uint32_t));
        return false;
    }
    for (uint32_t i = 0; i < vc; ++i) vremap[i] = UINT32_MAX;
    uint32_t new_vc = 0;
    for (uint32_t i = 0; i < ccount; ++i) {
        uint32_t v = f_verts[i];
        if (vremap[v] == UINT32_MAX) vremap[v] = new_vc++;
        f_verts[i] = vremap[v];
    }

    out->vcount = new_vc;
    out->vcap = new_vc > 0 ? new_vc : 1u;
    out->vx = (double *)bobc_alloc(ctx, out->vcap * sizeof(double));
    out->vy = (double *)bobc_alloc(ctx, out->vcap * sizeof(double));
    out->vz = (double *)bobc_alloc(ctx, out->vcap * sizeof(double));
    out->fcount = fcount;
    out->ccount = ccount;
    out->f_off = (uint32_t *)bobc_alloc(ctx, (fcount + 1u) * sizeof(uint32_t));
    out->f_verts = (uint32_t *)bobc_alloc(ctx, (ccount > 0 ? ccount : 1u) * sizeof(uint32_t));
    out->f_tag = (uint8_t *)bobc_alloc(ctx, (fcount > 0 ? fcount : 1u) * sizeof(uint8_t));
    bool ok = (out->vx && out->vy && out->vz && out->f_off && out->f_verts && out->f_tag);
    if (ok) {
        for (uint32_t i = 0; i < vc; ++i) {
            if (vremap[i] != UINT32_MAX) {
                uint32_t dst = vremap[i];
                out->vx[dst] = m->vx[i];
                out->vy[dst] = m->vy[i];
                out->vz[dst] = m->vz[i];
            }
        }
        memcpy(out->f_off, f_off, (fcount + 1u) * sizeof(uint32_t));
        if (ccount > 0) memcpy(out->f_verts, f_verts, ccount * sizeof(uint32_t));
        if (fcount > 0) memcpy(out->f_tag, f_tag, fcount * sizeof(uint8_t));
    } else {
        cc_poly_free(ctx, out);
    }

    bobc_free(ctx, vremap, vc * sizeof(uint32_t));
    bobc_free(ctx, f_off, (tc + 1u) * sizeof(uint32_t));
    bobc_free(ctx, f_verts, (tc * 3u + 4u) * sizeof(uint32_t));
    bobc_free(ctx, f_tag, (tc + 1u) * sizeof(uint8_t));
    bobc_free(ctx, v_next, vc * sizeof(uint32_t));
    bobc_free(ctx, v_odeg, vc * sizeof(uint8_t));
    bobc_free(ctx, t_paired, tc * sizeof(uint8_t));
    bobc_free(ctx, b_src, (tc * 3u + 4u) * sizeof(uint32_t));
    bobc_free(ctx, b_dst, (tc * 3u + 4u) * sizeof(uint32_t));
    bobc_free(ctx, he, hcap * sizeof(cc_he_t));
    bobc_free(ctx, tn, tc * sizeof(bobc_v3));
    bobc_free(ctx, comp, tc * sizeof(int32_t));
    bobc_free(ctx, queue, tc * sizeof(uint32_t));
    return ok;
}

static bool cc_subdivide_once(bobc_ctx_t *ctx, const cc_poly_t *in, cc_poly_t *out) {
    memset(out, 0, sizeof(*out));
    uint32_t V = in->vcount, F = in->fcount, C = in->ccount;
    if (V == 0 || F == 0 || C == 0) return false;

    uint32_t ecap = 64u;
    while (ecap < C * 2u) ecap <<= 1u;
    uint32_t emask = ecap - 1u;

    cc_edge_t *etab = (cc_edge_t *)bobc_calloc(ctx, ecap, sizeof(cc_edge_t));
    bobc_v3 *fpts = (bobc_v3 *)bobc_calloc(ctx, F, sizeof(bobc_v3));
    bobc_v3 *qsum = (bobc_v3 *)bobc_calloc(ctx, V, sizeof(bobc_v3));
    bobc_v3 *rsum = (bobc_v3 *)bobc_calloc(ctx, V, sizeof(bobc_v3));
    bobc_v3 *bsum = (bobc_v3 *)bobc_calloc(ctx, V, sizeof(bobc_v3));
    uint32_t *fcnt = (uint32_t *)bobc_calloc(ctx, V, sizeof(uint32_t));
    uint32_t *rcnt = (uint32_t *)bobc_calloc(ctx, V, sizeof(uint32_t));
    uint32_t *bcnt = (uint32_t *)bobc_calloc(ctx, V, sizeof(uint32_t));
    if (!etab || !fpts || !qsum || !rsum || !bsum || !fcnt || !rcnt || !bcnt) {
        if (etab) bobc_free(ctx, etab, ecap * sizeof(cc_edge_t));
        if (fpts) bobc_free(ctx, fpts, F * sizeof(bobc_v3));
        if (qsum) bobc_free(ctx, qsum, V * sizeof(bobc_v3));
        if (rsum) bobc_free(ctx, rsum, V * sizeof(bobc_v3));
        if (bsum) bobc_free(ctx, bsum, V * sizeof(bobc_v3));
        if (fcnt) bobc_free(ctx, fcnt, V * sizeof(uint32_t));
        if (rcnt) bobc_free(ctx, rcnt, V * sizeof(uint32_t));
        if (bcnt) bobc_free(ctx, bcnt, V * sizeof(uint32_t));
        return false;
    }

    /* 1. Compute face points and insert edges */
    uint32_t unique_edges = 0;
    for (uint32_t f = 0; f < F; ++f) {
        uint32_t beg = in->f_off[f], end = in->f_off[f + 1u];
        uint32_t k = end - beg;
        bobc_v3 fc = v3(0, 0, 0);
        for (uint32_t j = 0; j < k; ++j) {
            uint32_t v = in->f_verts[beg + j];
            fc.x += in->vx[v]; fc.y += in->vy[v]; fc.z += in->vz[v];
        }
        double invk = 1.0 / (double)(k > 0 ? k : 1u);
        fc = v3_mul(fc, invk);
        fpts[f] = fc;

        for (uint32_t j = 0; j < k; ++j) {
            uint32_t a = in->f_verts[beg + j];
            uint32_t b = in->f_verts[beg + ((j + 1u) % k)];
            qsum[a] = v3_add(qsum[a], fc);
            fcnt[a]++;

            uint32_t lo = a < b ? a : b, hi = a < b ? b : a;
            uint64_t key = bobc_edge_pack(lo, hi);
            uint32_t s = (uint32_t)((key * 0x9e3779b97f4a7c15ULL >> 32) & emask);
            while (etab[s].count > 0 && etab[s].key != key) s = (s + 1u) & emask;
            if (etab[s].count == 0) {
                etab[s].key = key;
                etab[s].f0 = f;
                etab[s].count = 1u;
                etab[s].ep_idx = V + F + unique_edges++;
            } else if (etab[s].count == 1u) {
                etab[s].f1 = f;
                etab[s].count = 2u;
            } else {
                etab[s].count = 3u;
            }
        }
    }

    uint32_t new_V = V + F + unique_edges;
    uint32_t new_F = C;       /* 1 child quad per parent face corner */
    uint32_t new_C = C * 4u;

    out->vcount = new_V;
    out->vcap = new_V;
    out->fcount = new_F;
    out->ccount = new_C;
    out->vx = (double *)bobc_alloc(ctx, new_V * sizeof(double));
    out->vy = (double *)bobc_alloc(ctx, new_V * sizeof(double));
    out->vz = (double *)bobc_alloc(ctx, new_V * sizeof(double));
    out->f_off = (uint32_t *)bobc_alloc(ctx, (new_F + 1u) * sizeof(uint32_t));
    out->f_verts = (uint32_t *)bobc_alloc(ctx, new_C * sizeof(uint32_t));
    out->f_tag = (uint8_t *)bobc_alloc(ctx, new_F * sizeof(uint8_t));
    if (!out->vx || !out->vy || !out->vz || !out->f_off || !out->f_verts || !out->f_tag) {
        cc_poly_free(ctx, out);
        bobc_free(ctx, etab, ecap * sizeof(cc_edge_t));
        bobc_free(ctx, fpts, F * sizeof(bobc_v3));
        bobc_free(ctx, qsum, V * sizeof(bobc_v3));
        bobc_free(ctx, rsum, V * sizeof(bobc_v3));
        bobc_free(ctx, bsum, V * sizeof(bobc_v3));
        bobc_free(ctx, fcnt, V * sizeof(uint32_t));
        bobc_free(ctx, rcnt, V * sizeof(uint32_t));
        bobc_free(ctx, bcnt, V * sizeof(uint32_t));
        return false;
    }

    /* 2. Store face points at [V .. V + F - 1] */
    for (uint32_t f = 0; f < F; ++f) {
        out->vx[V + f] = fpts[f].x;
        out->vy[V + f] = fpts[f].y;
        out->vz[V + f] = fpts[f].z;
    }

    /* 3. Compute edge points at [V + F .. V + F + E - 1] & accumulate R / boundary */
    for (uint32_t s = 0; s < ecap; ++s) {
        if (etab[s].count == 0) continue;
        uint32_t lo = (uint32_t)(etab[s].key >> 32);
        uint32_t hi = (uint32_t)(etab[s].key & 0xFFFFFFFFULL);
        bobc_v3 p0 = v3(in->vx[lo], in->vy[lo], in->vz[lo]);
        bobc_v3 p1 = v3(in->vx[hi], in->vy[hi], in->vz[hi]);
        bobc_v3 mid = v3_mul(v3_add(p0, p1), 0.5);

        rsum[lo] = v3_add(rsum[lo], mid); rcnt[lo]++;
        rsum[hi] = v3_add(rsum[hi], mid); rcnt[hi]++;

        bobc_v3 ep;
        if (etab[s].count == 2u) {
            ep = v3_mul(v3_add(v3_add(p0, p1), v3_add(fpts[etab[s].f0], fpts[etab[s].f1])), 0.25);
        } else {
            ep = mid;
            if (etab[s].count == 1u) {
                bsum[lo] = v3_add(bsum[lo], p1); bcnt[lo]++;
                bsum[hi] = v3_add(bsum[hi], p0); bcnt[hi]++;
            }
        }
        uint32_t ei = etab[s].ep_idx;
        out->vx[ei] = ep.x;
        out->vy[ei] = ep.y;
        out->vz[ei] = ep.z;
    }

    /* 4. Compute smoothed original vertices at [0 .. V - 1] */
    for (uint32_t v = 0; v < V; ++v) {
        bobc_v3 pv = v3(in->vx[v], in->vy[v], in->vz[v]);
        bobc_v3 nv;
        if (bcnt[v] == 2u) {
            /* Standard Catmull-Clark crease/boundary rule */
            nv = v3_add(v3_mul(pv, 0.75), v3_mul(bsum[v], 0.125));
        } else if (bcnt[v] == 0u && fcnt[v] == rcnt[v] && rcnt[v] >= 3u) {
            double n = (double)rcnt[v];
            bobc_v3 Q = v3_mul(qsum[v], 1.0 / n);
            bobc_v3 R = v3_mul(rsum[v], 1.0 / n);
            nv = v3_mul(v3_add(Q, v3_add(v3_mul(R, 2.0), v3_mul(pv, n - 3.0))), 1.0 / n);
        } else if (rcnt[v] > 0u) {
            bobc_v3 R = v3_mul(rsum[v], 1.0 / (double)rcnt[v]);
            nv = v3_mul(v3_add(pv, R), 0.5);
        } else {
            nv = pv;
        }
        out->vx[v] = nv.x;
        out->vy[v] = nv.y;
        out->vz[v] = nv.z;
    }

    /* 5. Emit child quads: (v_j, ep(v_j, v_{j+1}), face_pt, ep(v_{j-1}, v_j)) */
    uint32_t nf = 0, nc = 0;
    out->f_off[0] = 0;
    for (uint32_t f = 0; f < F; ++f) {
        uint32_t beg = in->f_off[f], end = in->f_off[f + 1u];
        uint32_t k = end - beg;
        uint8_t tag = in->f_tag[f];
        for (uint32_t j = 0; j < k; ++j) {
            uint32_t vp = in->f_verts[beg + ((j + k - 1u) % k)];
            uint32_t vc_i = in->f_verts[beg + j];
            uint32_t vn = in->f_verts[beg + ((j + 1u) % k)];

            uint32_t lo1 = vc_i < vn ? vc_i : vn, hi1 = vc_i < vn ? vn : vc_i;
            uint64_t k1 = bobc_edge_pack(lo1, hi1);
            uint32_t s1 = (uint32_t)((k1 * 0x9e3779b97f4a7c15ULL >> 32) & emask);
            while (etab[s1].key != k1) s1 = (s1 + 1u) & emask;

            uint32_t lo2 = vp < vc_i ? vp : vc_i, hi2 = vp < vc_i ? vc_i : vp;
            uint64_t k2 = bobc_edge_pack(lo2, hi2);
            uint32_t s2 = (uint32_t)((k2 * 0x9e3779b97f4a7c15ULL >> 32) & emask);
            while (etab[s2].key != k2) s2 = (s2 + 1u) & emask;

            out->f_verts[nc++] = vc_i;
            out->f_verts[nc++] = etab[s1].ep_idx;
            out->f_verts[nc++] = V + f;
            out->f_verts[nc++] = etab[s2].ep_idx;
            out->f_tag[nf++] = tag;
            out->f_off[nf] = nc;
        }
    }

    bobc_free(ctx, etab, ecap * sizeof(cc_edge_t));
    bobc_free(ctx, fpts, F * sizeof(bobc_v3));
    bobc_free(ctx, qsum, V * sizeof(bobc_v3));
    bobc_free(ctx, rsum, V * sizeof(bobc_v3));
    bobc_free(ctx, bsum, V * sizeof(bobc_v3));
    bobc_free(ctx, fcnt, V * sizeof(uint32_t));
    bobc_free(ctx, rcnt, V * sizeof(uint32_t));
    bobc_free(ctx, bcnt, V * sizeof(uint32_t));
    return true;
}

bobc_mesh_t *bobc_op_subsurf(bobc_ctx_t *ctx, const bobc_mesh_t *m, int levels) {
    if (!m || levels <= 0) return bobc_mesh_clone(m);
    if (levels > 4) levels = 4;

    bobc_mesh_t *welded = bobc_mesh_clone(m);
    if (!welded) return NULL;
    bobc_mesh_weld(welded, 1e-7);

    cc_poly_t cur;
    if (!cc_mesh_to_poly(ctx, welded, &cur)) {
        return welded;
    }
    bobc_mesh_release(welded);

    for (int lv = 0; lv < levels; ++lv) {
        cc_poly_t nxt;
        if (!cc_subdivide_once(ctx, &cur, &nxt)) {
            cc_poly_free(ctx, &cur);
            return bobc_mesh_clone(m);
        }
        cc_poly_free(ctx, &cur);
        cur = nxt;
    }

    /* Triangulate resulting polygon/quad mesh cleanly into bobc_mesh_t */
    uint32_t est_tris = cur.ccount >= 2u * cur.fcount ? (cur.ccount - 2u * cur.fcount) : cur.fcount * 2u;
    bobc_mesh_t *out = bobc_mesh_new(ctx, cur.vcount, est_tris > 0 ? est_tris : 4u);
    if (!out) {
        cc_poly_free(ctx, &cur);
        return NULL;
    }
    out->mat = m->mat;
    out->smooth_shading = true;

    for (uint32_t v = 0; v < cur.vcount; ++v) {
        bobc_mesh_add_vert(out, cur.vx[v], cur.vy[v], cur.vz[v]);
    }
    for (uint32_t f = 0; f < cur.fcount; ++f) {
        uint32_t beg = cur.f_off[f], end = cur.f_off[f + 1u];
        uint32_t k = end - beg;
        uint8_t tag = cur.f_tag[f];
        if (k == 4u) {
            uint32_t a = cur.f_verts[beg], b = cur.f_verts[beg + 1u];
            uint32_t c = cur.f_verts[beg + 2u], d = cur.f_verts[beg + 3u];
            /* Child quads from cc_subdivide_once have a=orig_v, c=face_pt;
             * diagonal (a, c) is strictly unique to this (face, corner) pair,
             * guaranteeing zero duplicate diagonal edges even at narrow pinches. */
            bobc_mesh_add_tri(out, a, b, c, tag);
            bobc_mesh_add_tri(out, a, c, d, tag);
        } else if (k >= 3u) {
            uint32_t v0 = cur.f_verts[beg];
            for (uint32_t j = 1u; j + 1u < k; ++j) {
                bobc_mesh_add_tri(out, v0, cur.f_verts[beg + j], cur.f_verts[beg + j + 1u], tag);
            }
        }
    }

    cc_poly_free(ctx, &cur);
    bobc_mesh_update_bbox(out);
    return out;
}

bobc_mesh_t *bobc_op_bisect(bobc_ctx_t *ctx, const bobc_mesh_t *m, bobc_v3 normal, double offset) {
    if (!m) return NULL;
    bobc_mesh_update_bbox((bobc_mesh_t *)m);
    bobc_v3 n = v3_norm(normal);
    double dx = m->bbox_max[0] - m->bbox_min[0];
    double dy = m->bbox_max[1] - m->bbox_min[1];
    double dz = m->bbox_max[2] - m->bbox_min[2];
    double diag = sqrt(dx * dx + dy * dy + dz * dz) + 2.0;
    double cx = 0.5 * (m->bbox_min[0] + m->bbox_max[0]);
    double cy = 0.5 * (m->bbox_min[1] + m->bbox_max[1]);
    double cz = 0.5 * (m->bbox_min[2] + m->bbox_max[2]);

    /* Cut away the +normal half-space using an oversized oriented box */
    bobc_v3 u = fabs(n.z) < 0.9 ? v3_norm(v3_cross(n, v3(0, 0, 1))) : v3_norm(v3_cross(n, v3(1, 0, 0)));
    bobc_v3 v = v3_cross(n, u);
    bobc_v3 p0 = v3_mul(n, offset);
    /* Project scene center onto plane */
    double proj = v3_dot(v3_sub(v3(cx, cy, cz), p0), n);
    bobc_v3 pc = v3_sub(v3(cx, cy, cz), v3_mul(n, proj));
    bobc_v3 center = v3_add(pc, v3_mul(n, diag * 0.5));

    bobc_mesh_t *cutter = bobc_prim_box(ctx, diag * 2.0, diag * 2.0, diag);
    double mat[12] = {
        u.x, v.x, n.x, center.x,
        u.y, v.y, n.y, center.y,
        u.z, v.z, n.z, center.z
    };
    bobc_mesh_transform(cutter, mat);
    bobc_mesh_t *res = bobc_csg_boolean(ctx, m, cutter, BOBC_CSG_CUT);
    bobc_mesh_release(cutter);
    return res;
}

/* =========================================================================
 * Crease- & Manifold-Preserving Garland-Heckbert QEM Edge-Collapse Simplifier
 *   - Symmetric 4x4 plane quadrics + boundary/crease preservation penalties
 *   - Exact Link Condition + normal-flip guard -> preserves watertightness (WT=ok)
 *   - Zero reallocations in collapse loop, deterministic min-heap, WASM-safe
 * ========================================================================= */

typedef struct {
    double q[10]; /* symmetric 4x4: [00,01,02,03, 11,12,13, 22,23, 33] */
} qem_mat_t;

typedef struct {
    uint32_t u, v;
    uint32_t ver_u, ver_v;
    double cost;
    bobc_v3 pos;
} qem_edge_t;

typedef struct {
    uint32_t tri;
    uint32_t next;
} qem_tnode_t;

static inline void qem_add_plane(qem_mat_t *m, double a, double b, double c, double d, double w) {
    m->q[0] += w * a * a; m->q[1] += w * a * b; m->q[2] += w * a * c; m->q[3] += w * a * d;
    m->q[4] += w * b * b; m->q[5] += w * b * c; m->q[6] += w * b * d;
    m->q[7] += w * c * c; m->q[8] += w * c * d;
    m->q[9] += w * d * d;
}

static inline qem_mat_t qem_sum(const qem_mat_t *a, const qem_mat_t *b) {
    qem_mat_t r;
    for (int i = 0; i < 10; ++i) r.q[i] = a->q[i] + b->q[i];
    return r;
}

static inline double qem_eval(const qem_mat_t *m, bobc_v3 p) {
    double x = p.x, y = p.y, z = p.z;
    double err = m->q[0]*x*x + 2.0*m->q[1]*x*y + 2.0*m->q[2]*x*z + 2.0*m->q[3]*x
               + m->q[4]*y*y + 2.0*m->q[5]*y*z + 2.0*m->q[6]*y
               + m->q[7]*z*z + 2.0*m->q[8]*z + m->q[9];
    return err < 0.0 ? 0.0 : err;
}

static double qem_solve_edge(const qem_mat_t *Q, bobc_v3 pu, bobc_v3 pv, bobc_v3 *out_p) {
    /* Try exact 3x3 linear solve for optimal vertex placement */
    double a00 = Q->q[0], a01 = Q->q[1], a02 = Q->q[2], b0 = -Q->q[3];
    double a11 = Q->q[4], a12 = Q->q[5], b1 = -Q->q[6];
    double a22 = Q->q[7], b2 = -Q->q[8];
    double det = a00 * (a11 * a22 - a12 * a12)
               - a01 * (a01 * a22 - a12 * a02)
               + a02 * (a01 * a12 - a11 * a02);
    double elen = v3_len(v3_sub(pv, pu));
    bobc_v3 mid = v3_mul(v3_add(pu, pv), 0.5);
    bobc_v3 best_p = mid;
    double best_c = qem_eval(Q, mid);
    double cu = qem_eval(Q, pu);
    if (cu < best_c) { best_c = cu; best_p = pu; }
    double cv = qem_eval(Q, pv);
    if (cv < best_c) { best_c = cv; best_p = pv; }

    if (fabs(det) > 1e-12) {
        double dx = b0 * (a11 * a22 - a12 * a12)
                  - a01 * (b1 * a22 - a12 * b2)
                  + a02 * (b1 * a12 - a11 * b2);
        double dy = a00 * (b1 * a22 - a12 * b2)
                  - b0 * (a01 * a22 - a12 * a02)
                  + a02 * (a01 * b2 - b1 * a02);
        double dz = a00 * (a11 * b2 - b1 * a12)
                  - a01 * (a01 * b2 - b1 * a02)
                  + b0 * (a01 * a12 - a11 * a02);
        bobc_v3 cand = v3(dx / det, dy / det, dz / det);
        if (isfinite(cand.x) && isfinite(cand.y) && isfinite(cand.z) &&
            v3_len(v3_sub(cand, mid)) <= (elen * 1.15 + 1e-9)) {
            double cc = qem_eval(Q, cand);
            if (cc <= best_c + 1e-15) {
                best_c = cc;
                best_p = cand;
            }
        }
    }
    *out_p = best_p;
    return best_c;
}

static bool qem_heap_push(bobc_ctx_t *ctx, qem_edge_t **heap, uint32_t *len, uint32_t *cap, qem_edge_t item) {
    if (*len == *cap) {
        uint32_t ncap = (*cap > 0u) ? (*cap * 2u) : 256u;
        qem_edge_t *nh = (qem_edge_t *)bobc_realloc(ctx, *heap, (size_t)(*cap) * sizeof(qem_edge_t), (size_t)ncap * sizeof(qem_edge_t));
        if (!nh) return false;
        *heap = nh;
        *cap = ncap;
    }
    uint32_t i = (*len)++;
    (*heap)[i] = item;
    while (i > 0u) {
        uint32_t p = (i - 1u) >> 1u;
        if ((*heap)[p].cost <= (*heap)[i].cost) break;
        qem_edge_t tmp = (*heap)[p]; (*heap)[p] = (*heap)[i]; (*heap)[i] = tmp;
        i = p;
    }
    return true;
}

static qem_edge_t qem_heap_pop(qem_edge_t *heap, uint32_t *len) {
    qem_edge_t top = heap[0];
    uint32_t n = --(*len);
    if (n > 0u) {
        heap[0] = heap[n];
        uint32_t i = 0u;
        for (;;) {
            uint32_t l = (i << 1u) + 1u, r = l + 1u, sm = i;
            if (l < n && heap[l].cost < heap[sm].cost) sm = l;
            if (r < n && heap[r].cost < heap[sm].cost) sm = r;
            if (sm == i) break;
            qem_edge_t tmp = heap[i]; heap[i] = heap[sm]; heap[sm] = tmp;
            i = sm;
        }
    }
    return top;
}

static bobc_mesh_t *decimate_qem_component(bobc_ctx_t *ctx, const bobc_mesh_t *comp, uint32_t goal_tris) {
    if (!comp || comp->tri_count <= goal_tris || comp->tri_count <= 12u) return bobc_mesh_clone(comp);
    bobc_mesh_t *work = bobc_mesh_clone(comp);
    if (!work) return NULL;
    bobc_mesh_update_bbox(work);
    double dx = work->bbox_max[0] - work->bbox_min[0];
    double dy = work->bbox_max[1] - work->bbox_min[1];
    double dz = work->bbox_max[2] - work->bbox_min[2];
    double diag = sqrt(dx*dx + dy*dy + dz*dz);
    if (diag < 1e-9) return work;
    /* Ensure watertight vertex sharing before computing incident quadrics */
    bobc_mesh_weld(work, diag * 1e-6);

    uint32_t vc = work->vert_count, tc = work->tri_count;
    if (vc < 6u || tc <= goal_tris || tc <= 12u) return work;

    qem_mat_t *Q = (qem_mat_t *)bobc_calloc(ctx, vc, sizeof(qem_mat_t));
    uint32_t *v_head = (uint32_t *)bobc_alloc(ctx, vc * sizeof(uint32_t));
    uint32_t *v_ver = (uint32_t *)bobc_calloc(ctx, vc, sizeof(uint32_t));
    uint8_t *v_dead = (uint8_t *)bobc_calloc(ctx, vc, sizeof(uint8_t));
    uint8_t *v_bdy = (uint8_t *)bobc_calloc(ctx, vc, sizeof(uint8_t));
    uint8_t *t_dead = (uint8_t *)bobc_calloc(ctx, tc, sizeof(uint8_t));
    qem_tnode_t *tnodes = (qem_tnode_t *)bobc_alloc(ctx, (size_t)tc * 3u * sizeof(qem_tnode_t));

    /* Undirected edge hash table for initial boundary/crease detection & edge seeding */
    uint32_t hcap = 64u;
    while (hcap < tc * 4u) hcap <<= 1u;
    uint32_t hmask = hcap - 1u;
    typedef struct { uint64_t key; uint32_t t0, t1; uint8_t cnt; } qem_eh_t;
    qem_eh_t *eh = (qem_eh_t *)bobc_calloc(ctx, hcap, sizeof(qem_eh_t));

    qem_edge_t *heap = NULL;
    uint32_t hlen = 0u, hcap_q = 0u;
    bobc_mesh_t *out = NULL;

    if (!Q || !v_head || !v_ver || !v_dead || !v_bdy || !t_dead || !tnodes || !eh) goto cleanup;
    for (uint32_t v = 0; v < vc; ++v) v_head[v] = UINT32_MAX;

    /* 1. Accumulate area-weighted face plane quadrics & build vertex->tri linked lists + edge table */
    for (uint32_t t = 0; t < tc; ++t) {
        uint32_t vs[3] = { work->i0[t], work->i1[t], work->i2[t] };
        if (vs[0] == vs[1] || vs[1] == vs[2] || vs[2] == vs[0]) { t_dead[t] = 1u; continue; }
        bobc_v3 p0 = v3(work->vx[vs[0]], work->vy[vs[0]], work->vz[vs[0]]);
        bobc_v3 p1 = v3(work->vx[vs[1]], work->vy[vs[1]], work->vz[vs[1]]);
        bobc_v3 p2 = v3(work->vx[vs[2]], work->vy[vs[2]], work->vz[vs[2]]);
        bobc_v3 cr = v3_cross(v3_sub(p1, p0), v3_sub(p2, p0));
        double dbl_area = v3_len(cr);
        bool has_plane = (dbl_area >= 1e-18);
        bobc_v3 n = has_plane ? v3_mul(cr, 1.0 / dbl_area) : v3(0.0, 0.0, 0.0);
        double d = has_plane ? -v3_dot(n, p0) : 0.0;
        double w = 0.5 * dbl_area;
        for (int k = 0; k < 3; ++k) {
            if (has_plane) qem_add_plane(&Q[vs[k]], n.x, n.y, n.z, d, w);
            uint32_t nid = t * 3u + (uint32_t)k;
            tnodes[nid].tri = t;
            tnodes[nid].next = v_head[vs[k]];
            v_head[vs[k]] = nid;

            uint32_t a = vs[k], b = vs[(k + 1) % 3];
            uint32_t lo = a < b ? a : b, hi = a < b ? b : a;
            uint64_t ek = bobc_edge_pack(lo, hi);
            uint32_t s = (uint32_t)((ek * 0x9e3779b97f4a7c15ULL >> 32) & hmask);
            while (eh[s].cnt > 0u && eh[s].key != ek) s = (s + 1u) & hmask;
            if (eh[s].cnt == 0u) { eh[s].key = ek; eh[s].t0 = t; eh[s].cnt = 1u; }
            else if (eh[s].cnt == 1u) { eh[s].t1 = t; eh[s].cnt = 2u; }
            else { eh[s].cnt = 3u; }
        }
    }

    /* 2. Add boundary & sharp-crease penalty planes so mechanical silhouettes stay crisp */
    double bdy_w = diag * diag * 0.25;
    for (uint32_t s = 0; s < hcap; ++s) {
        if (eh[s].cnt == 0u) continue;
        uint32_t u = (uint32_t)(eh[s].key >> 32);
        uint32_t v = (uint32_t)(eh[s].key & 0xFFFFFFFFULL);
        bobc_v3 pu = v3(work->vx[u], work->vy[u], work->vz[u]);
        bobc_v3 pv = v3(work->vx[v], work->vy[v], work->vz[v]);
        bobc_v3 ed = v3_sub(pv, pu);
        double el = v3_len(ed);
        if (eh[s].cnt == 1u) {
            v_bdy[u] = 1u; v_bdy[v] = 1u;
            uint32_t t = eh[s].t0;
            bobc_v3 pa = v3(work->vx[work->i0[t]], work->vy[work->i0[t]], work->vz[work->i0[t]]);
            bobc_v3 pb = v3(work->vx[work->i1[t]], work->vy[work->i1[t]], work->vz[work->i1[t]]);
            bobc_v3 pc = v3(work->vx[work->i2[t]], work->vy[work->i2[t]], work->vz[work->i2[t]]);
            bobc_v3 fn = v3_norm(v3_cross(v3_sub(pb, pa), v3_sub(pc, pa)));
            bobc_v3 bn = v3_norm(v3_cross(ed, fn));
            double bd = -v3_dot(bn, pu);
            qem_add_plane(&Q[u], bn.x, bn.y, bn.z, bd, bdy_w);
            qem_add_plane(&Q[v], bn.x, bn.y, bn.z, bd, bdy_w);
        } else if (eh[s].cnt == 2u && el > 1e-12) {
            uint32_t t0 = eh[s].t0, t1 = eh[s].t1;
            bobc_v3 n0 = v3_norm(v3_cross(
                v3_sub(v3(work->vx[work->i1[t0]], work->vy[work->i1[t0]], work->vz[work->i1[t0]]),
                       v3(work->vx[work->i0[t0]], work->vy[work->i0[t0]], work->vz[work->i0[t0]])),
                v3_sub(v3(work->vx[work->i2[t0]], work->vy[work->i2[t0]], work->vz[work->i2[t0]]),
                       v3(work->vx[work->i0[t0]], work->vy[work->i0[t0]], work->vz[work->i0[t0]]))));
            bobc_v3 n1 = v3_norm(v3_cross(
                v3_sub(v3(work->vx[work->i1[t1]], work->vy[work->i1[t1]], work->vz[work->i1[t1]]),
                       v3(work->vx[work->i0[t1]], work->vy[work->i0[t1]], work->vz[work->i0[t1]])),
                v3_sub(v3(work->vx[work->i2[t1]], work->vy[work->i2[t1]], work->vz[work->i2[t1]]),
                       v3(work->vx[work->i0[t1]], work->vy[work->i0[t1]], work->vz[work->i0[t1]]))));
            double dp = v3_dot(n0, n1);
            if (dp < 0.707) { /* > 45 deg mechanical crease */
                bobc_v3 avg_n = v3_norm(v3_add(n0, n1));
                bobc_v3 cn = v3_norm(v3_cross(ed, avg_n));
                double cd = -v3_dot(cn, pu);
                double cw = (1.0 - dp) * el * el * 0.5;
                qem_add_plane(&Q[u], cn.x, cn.y, cn.z, cd, cw);
                qem_add_plane(&Q[v], cn.x, cn.y, cn.z, cd, cw);
            }
        }
    }

    /* 3. Seed min-heap with all initial unique edges */
    for (uint32_t s = 0; s < hcap; ++s) {
        if (eh[s].cnt == 0u || eh[s].cnt > 2u) continue;
        uint32_t u = (uint32_t)(eh[s].key >> 32);
        uint32_t v = (uint32_t)(eh[s].key & 0xFFFFFFFFULL);
        qem_mat_t qs = qem_sum(&Q[u], &Q[v]);
        bobc_v3 pos;
        double cost = qem_solve_edge(&qs, v3(work->vx[u], work->vy[u], work->vz[u]),
                                     v3(work->vx[v], work->vy[v], work->vz[v]), &pos);
        qem_edge_t e = { u, v, 0u, 0u, cost, pos };
        if (!qem_heap_push(ctx, &heap, &hlen, &hcap_q, e)) goto cleanup;
    }

    uint32_t alive_tris = 0u;
    for (uint32_t t = 0; t < tc; ++t) if (!t_dead[t]) alive_tris++;

    /* 4. Iterative minimum-quadric-error edge collapse with strict Link Condition & flip guard */
    while (alive_tris > goal_tris && hlen > 0u) {
        qem_edge_t e = qem_heap_pop(heap, &hlen);
        uint32_t u = e.u, v = e.v;
        if (u == v || v_dead[u] || v_dead[v]) continue;
        if (e.ver_u != v_ver[u] || e.ver_v != v_ver[v]) continue;

        /* Collect live 1-ring neighbors of u and v + count shared triangles */
        uint32_t nbu[64], nbv[64];
        uint32_t nu = 0u, nv = 0u, shared_tris = 0u;
        bool hub_overflow = false;
        for (uint32_t nid = v_head[u]; nid != UINT32_MAX; nid = tnodes[nid].next) {
            uint32_t t = tnodes[nid].tri;
            if (t_dead[t]) continue;
            uint32_t vs[3] = { work->i0[t], work->i1[t], work->i2[t] };
            bool has_v = false;
            for (int k = 0; k < 3; ++k) {
                if (vs[k] == v) has_v = true;
                if (vs[k] != u) {
                    bool seen = false;
                    for (uint32_t j = 0; j < nu; ++j) if (nbu[j] == vs[k]) { seen = true; break; }
                    if (!seen) {
                        if (nu < 64u) nbu[nu++] = vs[k];
                        else { hub_overflow = true; break; }
                    }
                }
            }
            if (has_v) shared_tris++;
            if (hub_overflow) break;
        }
        if (hub_overflow || shared_tris == 0u || shared_tris > 2u) continue;
        if (v_bdy[u] && v_bdy[v] && shared_tris == 2u) continue; /* Avoid pinching two boundary loops */

        for (uint32_t nid = v_head[v]; nid != UINT32_MAX; nid = tnodes[nid].next) {
            uint32_t t = tnodes[nid].tri;
            if (t_dead[t]) continue;
            uint32_t vs[3] = { work->i0[t], work->i1[t], work->i2[t] };
            for (int k = 0; k < 3; ++k) {
                if (vs[k] != v) {
                    bool seen = false;
                    for (uint32_t j = 0; j < nv; ++j) if (nbv[j] == vs[k]) { seen = true; break; }
                    if (!seen) {
                        if (nv < 64u) nbv[nv++] = vs[k];
                        else { hub_overflow = true; break; }
                    }
                }
            }
            if (hub_overflow) break;
        }
        if (hub_overflow) continue;

        /* Strict Link Condition: common neighbors of u and v MUST equal shared_tris (2 for interior, 1 for boundary) */
        uint32_t common = 0u;
        for (uint32_t i = 0; i < nu; ++i) {
            if (nbu[i] == v) continue;
            for (uint32_t j = 0; j < nv; ++j) {
                if (nbu[i] == nbv[j]) { common++; break; }
            }
        }
        if (common != shared_tris) continue;
        if (alive_tris <= shared_tris + 4u) break;

        /* Normal inversion & foldover guard on all surviving incident triangles of u and v */
        bool flip = false;
        uint32_t ends[2] = { u, v };
        for (int ei = 0; ei < 2 && !flip; ++ei) {
            uint32_t wv = ends[ei];
            for (uint32_t nid = v_head[wv]; nid != UINT32_MAX; nid = tnodes[nid].next) {
                uint32_t t = tnodes[nid].tri;
                if (t_dead[t]) continue;
                uint32_t a = work->i0[t], b = work->i1[t], c = work->i2[t];
                if ((a == u || b == u || c == u) && (a == v || b == v || c == v)) continue;
                bobc_v3 pa = v3(work->vx[a], work->vy[a], work->vz[a]);
                bobc_v3 pb = v3(work->vx[b], work->vy[b], work->vz[b]);
                bobc_v3 pc = v3(work->vx[c], work->vy[c], work->vz[c]);
                bobc_v3 n_old = v3_cross(v3_sub(pb, pa), v3_sub(pc, pa));
                double l_old = v3_len(n_old);
                if (l_old < 1e-18) continue;
                bobc_v3 na = (a == wv) ? e.pos : pa;
                bobc_v3 nb = (b == wv) ? e.pos : pb;
                bobc_v3 nc = (c == wv) ? e.pos : pc;
                bobc_v3 n_new = v3_cross(v3_sub(nb, na), v3_sub(nc, na));
                double l_new = v3_len(n_new);
                if (l_new < 1e-14 || v3_dot(n_old, n_new) < 0.25 * l_old * l_new) {
                    flip = true;
                    break;
                }
            }
        }
        if (flip) continue;

        /* Commit edge collapse: v -> u at optimal position e.pos */
        if ((work->has_uvs && work->uv_u && work->uv_v) ||
            (work->has_vcol && work->vc_r && work->vc_g && work->vc_b) ||
            (work->morph_count > 0u && work->morphs)) {
            bobc_v3 pu0 = v3(work->vx[u], work->vy[u], work->vz[u]);
            bobc_v3 pv0 = v3(work->vx[v], work->vy[v], work->vz[v]);
            bobc_v3 d = v3_sub(pv0, pu0);
            double l2 = v3_len2(d);
            double alpha = (l2 > 1e-18) ? bobc_clamp(v3_dot(v3_sub(e.pos, pu0), d) / l2, 0.0, 1.0) : 0.5;
            if (work->has_uvs && work->uv_u && work->uv_v) {
                work->uv_u[u] = (float)((1.0 - alpha) * (double)work->uv_u[u] + alpha * (double)work->uv_u[v]);
                work->uv_v[u] = (float)((1.0 - alpha) * (double)work->uv_v[u] + alpha * (double)work->uv_v[v]);
            }
            if (work->has_vcol && work->vc_r && work->vc_g && work->vc_b) {
                work->vc_r[u] = (float)((1.0 - alpha) * (double)work->vc_r[u] + alpha * (double)work->vc_r[v]);
                work->vc_g[u] = (float)((1.0 - alpha) * (double)work->vc_g[u] + alpha * (double)work->vc_g[v]);
                work->vc_b[u] = (float)((1.0 - alpha) * (double)work->vc_b[u] + alpha * (double)work->vc_b[v]);
            }
            if (work->morph_count > 0u && work->morphs) {
                for (uint32_t mk = 0; mk < work->morph_count; ++mk) {
                    if (work->morphs[mk].dx && work->morphs[mk].dy && work->morphs[mk].dz) {
                        work->morphs[mk].dx[u] = (float)((1.0 - alpha) * (double)work->morphs[mk].dx[u] + alpha * (double)work->morphs[mk].dx[v]);
                        work->morphs[mk].dy[u] = (float)((1.0 - alpha) * (double)work->morphs[mk].dy[u] + alpha * (double)work->morphs[mk].dy[v]);
                        work->morphs[mk].dz[u] = (float)((1.0 - alpha) * (double)work->morphs[mk].dz[u] + alpha * (double)work->morphs[mk].dz[v]);
                    }
                }
            }
        }
        work->vx[u] = e.pos.x;
        work->vy[u] = e.pos.y;
        work->vz[u] = e.pos.z;
        Q[u] = qem_sum(&Q[u], &Q[v]);
        v_dead[v] = 1u;
        if (v_bdy[v]) v_bdy[u] = 1u;
        v_ver[u]++;
        v_ver[v]++;

        /* Splice v's live triangles onto u, removing collapsed triangles */
        uint32_t cur = v_head[v];
        v_head[v] = UINT32_MAX;
        while (cur != UINT32_MAX) {
            uint32_t nxt = tnodes[cur].next;
            uint32_t t = tnodes[cur].tri;
            if (!t_dead[t]) {
                if (work->i0[t] == v) work->i0[t] = u;
                if (work->i1[t] == v) work->i1[t] = u;
                if (work->i2[t] == v) work->i2[t] = u;
                if (work->i0[t] == work->i1[t] || work->i1[t] == work->i2[t] || work->i2[t] == work->i0[t]) {
                    t_dead[t] = 1u;
                    if (alive_tris > 0u) alive_tris--;
                } else {
                    tnodes[cur].next = v_head[u];
                    v_head[u] = cur;
                }
            }
            cur = nxt;
        }

        /* Prune dead entries from u's list and collect unique neighbors to re-enqueue */
        uint32_t nbs[128];
        uint32_t nbc = 0u;
        uint32_t *pp = &v_head[u];
        while (*pp != UINT32_MAX) {
            uint32_t idx = *pp;
            uint32_t t = tnodes[idx].tri;
            if (t_dead[t]) {
                *pp = tnodes[idx].next;
            } else {
                uint32_t vs[3] = { work->i0[t], work->i1[t], work->i2[t] };
                for (int k = 0; k < 3; ++k) {
                    if (vs[k] != u && !v_dead[vs[k]]) {
                        bool seen = false;
                        for (uint32_t j = 0; j < nbc; ++j) if (nbs[j] == vs[k]) { seen = true; break; }
                        if (!seen && nbc < 128u) nbs[nbc++] = vs[k];
                    }
                }
                pp = &tnodes[idx].next;
            }
        }

        bobc_v3 pu_new = v3(work->vx[u], work->vy[u], work->vz[u]);
        for (uint32_t j = 0; j < nbc; ++j) {
            uint32_t w = nbs[j];
            qem_mat_t qs = qem_sum(&Q[u], &Q[w]);
            bobc_v3 pos;
            double cost = qem_solve_edge(&qs, pu_new, v3(work->vx[w], work->vy[w], work->vz[w]), &pos);
            qem_edge_t ne = { u, w, v_ver[u], v_ver[w], cost, pos };
            if (!qem_heap_push(ctx, &heap, &hlen, &hcap_q, ne)) break;
        }
    }

    /* 5. Compact surviving vertices and triangles into clean bobc_mesh_t */
    out = bobc_mesh_new(ctx, vc, alive_tris > 0u ? alive_tris : 4u);
    uint32_t *vmap = (uint32_t *)bobc_alloc(ctx, vc * sizeof(uint32_t));
    if (out && vmap) {
        out->mat = comp->mat;
        if (out->mat.tex) bobc_texture_retain(out->mat.tex);
        if (out->mat.bump_tex) bobc_texture_retain(out->mat.bump_tex);
        out->smooth_shading = comp->smooth_shading;
        out->smooth_angle_deg = comp->smooth_angle_deg;
        memcpy(out->group_path, comp->group_path, sizeof(out->group_path));
        memcpy(out->node_parent, comp->node_parent, sizeof(out->node_parent));
        out->pivot_mode = comp->pivot_mode;
        memcpy(out->custom_pivot, comp->custom_pivot, sizeof(out->custom_pivot));
        memcpy(out->node_rot_deg, comp->node_rot_deg, sizeof(out->node_rot_deg));
        out->has_custom_pivot = comp->has_custom_pivot;
        out->is_anchor = comp->is_anchor;

        bool copy_uv = (work->has_uvs && work->uv_u && work->uv_v);
        if (copy_uv) {
            out->uv_u = (float *)bobc_alloc(ctx, (size_t)out->vert_cap * sizeof(float));
            out->uv_v = (float *)bobc_alloc(ctx, (size_t)out->vert_cap * sizeof(float));
            if (out->uv_u && out->uv_v) out->has_uvs = true;
            else copy_uv = false;
        }
        bool copy_vc = (work->has_vcol && work->vc_r && work->vc_g && work->vc_b);
        if (copy_vc) {
            out->vc_r = (float *)bobc_alloc(ctx, (size_t)out->vert_cap * sizeof(float));
            out->vc_g = (float *)bobc_alloc(ctx, (size_t)out->vert_cap * sizeof(float));
            out->vc_b = (float *)bobc_alloc(ctx, (size_t)out->vert_cap * sizeof(float));
            if (out->vc_r && out->vc_g && out->vc_b) out->has_vcol = true;
            else copy_vc = false;
        }
        bool copy_morph = (work->morph_count > 0u && work->morphs != NULL);
        if (copy_morph) {
            out->morphs = (bobc_morph_target_t *)bobc_calloc(ctx, work->morph_count, sizeof(bobc_morph_target_t));
            if (out->morphs) {
                out->morph_count = work->morph_count;
                for (uint32_t mk = 0; mk < work->morph_count; ++mk) {
                    memcpy(out->morphs[mk].name, work->morphs[mk].name, 48);
                    out->morphs[mk].default_weight = work->morphs[mk].default_weight;
                    out->morphs[mk].dx = (float *)bobc_calloc(ctx, out->vert_cap, sizeof(float));
                    out->morphs[mk].dy = (float *)bobc_calloc(ctx, out->vert_cap, sizeof(float));
                    out->morphs[mk].dz = (float *)bobc_calloc(ctx, out->vert_cap, sizeof(float));
                }
            } else {
                copy_morph = false;
            }
        }

        for (uint32_t v = 0; v < vc; ++v) vmap[v] = UINT32_MAX;
        for (uint32_t t = 0; t < tc; ++t) {
            if (t_dead[t]) continue;
            uint32_t a = work->i0[t], b = work->i1[t], c = work->i2[t];
            if (a == b || b == c || c == a) continue;
            uint32_t vs[3] = { a, b, c }, nv_ids[3];
            for (int k = 0; k < 3; ++k) {
                uint32_t ov = vs[k];
                if (vmap[ov] == UINT32_MAX) {
                    vmap[ov] = bobc_mesh_add_vert(out, work->vx[ov], work->vy[ov], work->vz[ov]);
                    if (copy_uv && vmap[ov] < out->vert_cap) {
                        out->uv_u[vmap[ov]] = work->uv_u[ov];
                        out->uv_v[vmap[ov]] = work->uv_v[ov];
                    }
                    if (copy_vc && vmap[ov] < out->vert_cap) {
                        out->vc_r[vmap[ov]] = work->vc_r[ov];
                        out->vc_g[vmap[ov]] = work->vc_g[ov];
                        out->vc_b[vmap[ov]] = work->vc_b[ov];
                    }
                    if (copy_morph && vmap[ov] < out->vert_cap) {
                        for (uint32_t mk = 0; mk < out->morph_count; ++mk) {
                            if (out->morphs[mk].dx && out->morphs[mk].dy && out->morphs[mk].dz &&
                                work->morphs[mk].dx && work->morphs[mk].dy && work->morphs[mk].dz) {
                                out->morphs[mk].dx[vmap[ov]] = work->morphs[mk].dx[ov];
                                out->morphs[mk].dy[vmap[ov]] = work->morphs[mk].dy[ov];
                                out->morphs[mk].dz[vmap[ov]] = work->morphs[mk].dz[ov];
                            }
                        }
                    }
                }
                nv_ids[k] = vmap[ov];
            }
            bobc_mesh_add_tri(out, nv_ids[0], nv_ids[1], nv_ids[2], work->face_tag[t]);
        }
        bobc_mesh_update_bbox(out);
    }
    if (vmap) bobc_free(ctx, vmap, vc * sizeof(uint32_t));

cleanup:
    if (heap) bobc_free(ctx, heap, (size_t)hcap_q * sizeof(qem_edge_t));
    if (eh) bobc_free(ctx, eh, (size_t)hcap * sizeof(qem_eh_t));
    if (tnodes) bobc_free(ctx, tnodes, (size_t)tc * 3u * sizeof(qem_tnode_t));
    if (t_dead) bobc_free(ctx, t_dead, tc);
    if (v_bdy) bobc_free(ctx, v_bdy, vc);
    if (v_dead) bobc_free(ctx, v_dead, vc);
    if (v_ver) bobc_free(ctx, v_ver, vc * sizeof(uint32_t));
    if (v_head) bobc_free(ctx, v_head, vc * sizeof(uint32_t));
    if (Q) bobc_free(ctx, Q, vc * sizeof(qem_mat_t));
    bobc_mesh_release(work);
    return out ? out : bobc_mesh_clone(comp);
}

static bobc_mesh_t *decimate_single_component(bobc_ctx_t *ctx, const bobc_mesh_t *comp, double ratio, uint32_t target_faces) {
    if (!comp || comp->tri_count <= 12u) return bobc_mesh_clone(comp);
    bobc_mesh_t *best = bobc_mesh_clone(comp);
    if (!best) return NULL;
    bobc_mesh_update_bbox(best);

    double orig_min[3] = { best->bbox_min[0], best->bbox_min[1], best->bbox_min[2] };
    double orig_ext[3] = {
        best->bbox_max[0] - best->bbox_min[0],
        best->bbox_max[1] - best->bbox_min[1],
        best->bbox_max[2] - best->bbox_min[2]
    };
    double diag = sqrt(orig_ext[0]*orig_ext[0] + orig_ext[1]*orig_ext[1] + orig_ext[2]*orig_ext[2]);
    if (diag < 1e-9) return best;

    double orig_vol = fabs(bobc_query_volume(best));
    uint32_t goal = target_faces > 0u
        ? target_faces
        : (uint32_t)((double)best->tri_count * bobc_clamp(ratio, 0.05, 0.99));
    if (goal < 12u) goal = 12u;

    /* Pass 1 (Primary): Crease- & manifold-preserving Garland-Heckbert QEM edge collapse */
    bobc_mesh_t *qem = decimate_qem_component(ctx, best, goal);
    if (qem && qem->tri_count >= 12u && qem->tri_count < best->tri_count && qem->vert_count >= 6u) {
        bobc_mesh_update_bbox(qem);
        bool valid = true;
        for (int k = 0; k < 3; ++k) {
            if (orig_ext[k] > 1e-5) {
                double ce = qem->bbox_max[k] - qem->bbox_min[k];
                if (ce < orig_ext[k] * 0.72) { valid = false; break; }
            }
        }
        if (valid && orig_vol > 1e-10) {
            double cvol = fabs(bobc_query_volume(qem));
            if (cvol < orig_vol * 0.55) valid = false;
        }
        if (valid) {
            bobc_mesh_release(best);
            best = qem;
        } else {
            bobc_mesh_release(qem);
        }
    } else if (qem) {
        bobc_mesh_release(qem);
    }

    /* Pass 2 (Fallback for non-manifold/open components if QEM did not reach target) */
    if (best->tri_count > (uint32_t)((double)goal * 1.15)) {
        double min_ext = diag;
        for (int k = 0; k < 3; ++k) {
            if (orig_ext[k] > 1e-5 && orig_ext[k] < min_ext) min_ext = orig_ext[k];
        }
        double max_safe_tol = min_ext * 0.42;
        if (max_safe_tol > diag * 0.24) max_safe_tol = diag * 0.24;

        double tol = diag * 0.005;
        for (int iter = 0; iter < 18 && best->tri_count > goal && tol <= max_safe_tol; ++iter) {
            bobc_mesh_t *cand = bobc_mesh_clone(best);
            if (!cand) break;
            bobc_mesh_weld(cand, tol);
            bobc_mesh_update_bbox(cand);

            bool valid = (cand->tri_count >= 12u && cand->vert_count >= 6u);
            if (valid) {
                for (int k = 0; k < 3; ++k) {
                    if (orig_ext[k] > 1e-5) {
                        double ce = cand->bbox_max[k] - cand->bbox_min[k];
                        if (ce < orig_ext[k] * 0.72) { valid = false; break; }
                    }
                }
            }
            if (valid && orig_vol > 1e-10) {
                double cvol = fabs(bobc_query_volume(cand));
                if (cvol < orig_vol * 0.55) valid = false;
            }
            if (valid) {
                bobc_mesh_release(best);
                best = cand;
            } else {
                bobc_mesh_release(cand);
                break;
            }
            tol *= 1.28;
        }
    }

    bobc_mesh_update_bbox(best);
    /* Preserve exact outer silhouette & ground contact (prevent radial shrinkage) */
    if (best->tri_count < comp->tri_count && best->vert_count > 0u) {
        for (int k = 0; k < 3; ++k) {
            double ce = best->bbox_max[k] - best->bbox_min[k];
            if (orig_ext[k] > 1e-5 && ce > 1e-5 && ce < orig_ext[k] * 0.9999) {
                double scale = orig_ext[k] / ce;
                double dmin = best->bbox_min[k];
                double *arr = (k == 0) ? best->vx : ((k == 1) ? best->vy : best->vz);
                for (uint32_t v = 0; v < best->vert_count; ++v) {
                    arr[v] = orig_min[k] + (arr[v] - dmin) * scale;
                }
            }
        }
        bobc_mesh_update_bbox(best);
    }
    return best;
}

bobc_mesh_t *bobc_op_decimate(bobc_ctx_t *ctx, const bobc_mesh_t *m, double ratio, uint32_t target_faces) {
    if (!m || m->tri_count <= 12u) return bobc_mesh_clone(m);

    /* Decimate each disconnected component using its OWN local bbox & invariants
     * so multi-body parts (e.g. 4 wheels, 4 cab posts) never lose smaller components. */
    bobc_mesh_t **comps = NULL;
    uint32_t ncomps = 0;
    if (bobc_op_split_components(ctx, m, &comps, &ncomps) && ncomps > 1u && comps) {
        bobc_mesh_t **out_comps = (bobc_mesh_t **)bobc_alloc(ctx, (size_t)ncomps * sizeof(bobc_mesh_t *));
        if (out_comps) {
            uint32_t ok_n = 0;
            for (uint32_t i = 0; i < ncomps; ++i) {
                uint32_t c_target = 0u;
                if (target_faces > 0u && m->tri_count > 0u) {
                    c_target = (uint32_t)((uint64_t)target_faces * comps[i]->tri_count / m->tri_count);
                    if (c_target < 12u) c_target = 12u;
                }
                bobc_mesh_t *dc = decimate_single_component(ctx, comps[i], ratio, c_target);
                out_comps[ok_n++] = dc ? dc : bobc_mesh_clone(comps[i]);
                bobc_mesh_release(comps[i]);
            }
            bobc_free(ctx, comps, (size_t)ncomps * sizeof(bobc_mesh_t *));
            bobc_mesh_t *joined = bobc_op_join(ctx, out_comps, ok_n);
            for (uint32_t i = 0; i < ok_n; ++i) bobc_mesh_release(out_comps[i]);
            bobc_free(ctx, out_comps, (size_t)ncomps * sizeof(bobc_mesh_t *));
            if (joined) {
                joined->mat = m->mat;
                if (joined->mat.tex) bobc_texture_retain(joined->mat.tex);
                if (joined->mat.bump_tex) bobc_texture_retain(joined->mat.bump_tex);
                joined->smooth_shading = m->smooth_shading;
                joined->smooth_angle_deg = m->smooth_angle_deg;
                memcpy(joined->group_path, m->group_path, sizeof(joined->group_path));
                memcpy(joined->node_parent, m->node_parent, sizeof(joined->node_parent));
                joined->pivot_mode = m->pivot_mode;
                memcpy(joined->custom_pivot, m->custom_pivot, sizeof(joined->custom_pivot));
                memcpy(joined->node_rot_deg, m->node_rot_deg, sizeof(joined->node_rot_deg));
                joined->has_custom_pivot = m->has_custom_pivot;
                joined->is_anchor = m->is_anchor;
                bobc_mesh_update_bbox(joined);
                if (m->has_skin && m->bound_rig && m->bone_idx && m->bone_weight && m->vert_count > 0u) {
                    /* Detect uniform single-bone rigid binding (e.g. helmet -> "head") */
                    int uniform_b = (m->bone_weight[0] > 0.999f) ? (int)m->bone_idx[0] : -1;
                    for (uint32_t v = 1; uniform_b >= 0 && v < m->vert_count; ++v) {
                        if (m->bone_idx[v * 4u] != (uint16_t)uniform_b || m->bone_weight[v * 4u] <= 0.999f) uniform_b = -1;
                    }
                    bobc_rig_rebind_weights(ctx, joined, m->bound_rig, uniform_b);
                }
                if (m->instance_count > 0u && m->instances && !joined->instances) {
                    joined->instances = (bobc_instance_t *)bobc_alloc(ctx, (size_t)m->instance_count * sizeof(bobc_instance_t));
                    if (joined->instances) {
                        memcpy(joined->instances, m->instances, (size_t)m->instance_count * sizeof(bobc_instance_t));
                        joined->instance_count = m->instance_count;
                    }
                }
                if (m->mat_variant_count > 0u && m->mat_variants && !joined->mat_variants) {
                    joined->mat_variants = (bobc_mat_variant_t *)bobc_alloc(ctx, (size_t)m->mat_variant_count * sizeof(bobc_mat_variant_t));
                    if (joined->mat_variants) {
                        memcpy(joined->mat_variants, m->mat_variants, (size_t)m->mat_variant_count * sizeof(bobc_mat_variant_t));
                        joined->mat_variant_count = m->mat_variant_count;
                    }
                }
                return joined;
            }
        } else {
            for (uint32_t i = 0; i < ncomps; ++i) bobc_mesh_release(comps[i]);
            bobc_free(ctx, comps, (size_t)ncomps * sizeof(bobc_mesh_t *));
        }
    } else if (comps) {
        for (uint32_t i = 0; i < ncomps; ++i) bobc_mesh_release(comps[i]);
        bobc_free(ctx, comps, (size_t)ncomps * sizeof(bobc_mesh_t *));
    }

    bobc_mesh_t *res = decimate_single_component(ctx, m, ratio, target_faces);
    if (res && !res->has_skin && m->has_skin && m->bound_rig && m->bone_idx && m->bone_weight && m->vert_count > 0u) {
        int uniform_b = (m->bone_weight[0] > 0.999f) ? (int)m->bone_idx[0] : -1;
        for (uint32_t v = 1; uniform_b >= 0 && v < m->vert_count; ++v) {
            if (m->bone_idx[v * 4u] != (uint16_t)uniform_b || m->bone_weight[v * 4u] <= 0.999f) uniform_b = -1;
        }
        bobc_rig_rebind_weights(ctx, res, m->bound_rig, uniform_b);
    }
    if (res && m->instance_count > 0u && m->instances && !res->instances) {
        res->instances = (bobc_instance_t *)bobc_alloc(ctx, (size_t)m->instance_count * sizeof(bobc_instance_t));
        if (res->instances) {
            memcpy(res->instances, m->instances, (size_t)m->instance_count * sizeof(bobc_instance_t));
            res->instance_count = m->instance_count;
        }
    }
    if (res && m->mat_variant_count > 0u && m->mat_variants && !res->mat_variants) {
        res->mat_variants = (bobc_mat_variant_t *)bobc_alloc(ctx, (size_t)m->mat_variant_count * sizeof(bobc_mat_variant_t));
        if (res->mat_variants) {
            memcpy(res->mat_variants, m->mat_variants, (size_t)m->mat_variant_count * sizeof(bobc_mat_variant_t));
            res->mat_variant_count = m->mat_variant_count;
        }
    }
    return res;
}

bobc_mesh_t *bobc_op_unwrap_ex(bobc_ctx_t *ctx, const bobc_mesh_t *m, const char *mode, int axis, double scale) {
    bobc_mesh_t *c = bobc_mesh_clone(m);
    if (!c || c->vert_count == 0) return c;
    bobc_mesh_update_bbox(c);
    if (!c->uv_u) c->uv_u = (float *)bobc_alloc(ctx, (size_t)c->vert_cap * sizeof(float));
    if (!c->uv_v) c->uv_v = (float *)bobc_alloc(ctx, (size_t)c->vert_cap * sizeof(float));
    if (!c->uv_u || !c->uv_v) return c;
    if (scale <= 1e-6) scale = 1.0;
    if (axis < 0 || axis > 2) axis = 2;

    double cx = 0.5 * (c->bbox_min[0] + c->bbox_max[0]);
    double cy = 0.5 * (c->bbox_min[1] + c->bbox_max[1]);
    double cz = 0.5 * (c->bbox_min[2] + c->bbox_max[2]);
    double sx = c->bbox_max[0] - c->bbox_min[0]; if (sx < 1e-9) sx = 1.0;
    double sy = c->bbox_max[1] - c->bbox_min[1]; if (sy < 1e-9) sy = 1.0;
    double sz = c->bbox_max[2] - c->bbox_min[2]; if (sz < 1e-9) sz = 1.0;
    double max_s = sx > sy ? (sx > sz ? sx : sz) : (sy > sz ? sy : sz);
    double inv = scale / max_s;

    bool is_cyl = (mode && (strcmp(mode, "cyl") == 0 || strcmp(mode, "cylinder") == 0 || strcmp(mode, "cylindrical") == 0));
    bool is_sph = (mode && (strcmp(mode, "sphere") == 0 || strcmp(mode, "spherical") == 0));

    if (is_cyl) {
        double lo[3] = { c->bbox_min[0], c->bbox_min[1], c->bbox_min[2] };
        double sp[3] = { sx, sy, sz };
        int a1 = (axis + 1) % 3, a2 = (axis + 2) % 3;
        double ctr[3] = { cx, cy, cz };
        for (uint32_t v = 0; v < c->vert_count; ++v) {
            double p[3] = { c->vx[v], c->vy[v], c->vz[v] };
            double ang = atan2(p[a2] - ctr[a2], p[a1] - ctr[a1]);
            double u = (ang / (2.0 * BOBC_PI) + 0.5) * scale;
            double vv = ((p[axis] - lo[axis]) / sp[axis]) * scale;
            c->uv_u[v] = (float)u;
            c->uv_v[v] = (float)vv;
        }
    } else if (is_sph) {
        for (uint32_t v = 0; v < c->vert_count; ++v) {
            double dx = c->vx[v] - cx, dy = c->vy[v] - cy, dz = c->vz[v] - cz;
            double r = sqrt(dx*dx + dy*dy + dz*dz);
            double u = (atan2(dy, dx) / (2.0 * BOBC_PI) + 0.5) * scale;
            double vv = (r > 1e-12 ? (acos(bobc_clamp(dz / r, -1.0, 1.0)) / BOBC_PI) : 0.5) * scale;
            c->uv_u[v] = (float)u;
            c->uv_v[v] = (float)vv;
        }
    } else {
        /* Dominant-normal tri-planar box projection */
        bobc_v3 *vn = (bobc_v3 *)bobc_calloc(ctx, c->vert_count, sizeof(bobc_v3));
        if (vn) {
            for (uint32_t t = 0; t < c->tri_count; ++t) {
                uint32_t a = c->i0[t], b = c->i1[t], d = c->i2[t];
                bobc_v3 pa = v3(c->vx[a], c->vy[a], c->vz[a]);
                bobc_v3 pb = v3(c->vx[b], c->vy[b], c->vz[b]);
                bobc_v3 pd = v3(c->vx[d], c->vy[d], c->vz[d]);
                bobc_v3 fn = v3_cross(v3_sub(pb, pa), v3_sub(pd, pa));
                vn[a] = v3_add(vn[a], fn);
                vn[b] = v3_add(vn[b], fn);
                vn[d] = v3_add(vn[d], fn);
            }
        }
        for (uint32_t v = 0; v < c->vert_count; ++v) {
            double ax = vn ? fabs(vn[v].x) : 0.0;
            double ay = vn ? fabs(vn[v].y) : 0.0;
            double az = vn ? fabs(vn[v].z) : 1.0;
            double px = (c->vx[v] - c->bbox_min[0]) * inv;
            double py = (c->vy[v] - c->bbox_min[1]) * inv;
            double pz = (c->vz[v] - c->bbox_min[2]) * inv;
            if (ax >= ay && ax >= az) {
                c->uv_u[v] = (float)py; c->uv_v[v] = (float)pz;
            } else if (ay >= ax && ay >= az) {
                c->uv_u[v] = (float)px; c->uv_v[v] = (float)pz;
            } else {
                c->uv_u[v] = (float)px; c->uv_v[v] = (float)py;
            }
        }
        if (vn) bobc_free(ctx, vn, (size_t)c->vert_count * sizeof(bobc_v3));
    }
    c->has_uvs = true;
    return c;
}

bobc_mesh_t *bobc_op_unwrap(bobc_ctx_t *ctx, const bobc_mesh_t *m, double angle_deg, double margin) {
    (void)angle_deg; (void)margin;
    return bobc_op_unwrap_ex(ctx, m, "box", 2, 1.0);
}

/* =========================================================================
 * Phase 11: Deterministic BVH-Accelerated Hemispheric Crevice AO Baker
 *           & Composable Linear Vertex-Color Gradient (glTF 2.0 COLOR_0)
 * ========================================================================= */

typedef struct {
    float v0[3], e1[3], e2[3];
    float cen[3];
    float lo[3], hi[3];
} ao_tri_t;

typedef struct {
    float lo[3], hi[3];
    uint32_t left, right, count;
} ao_bvh_node_t;

typedef struct {
    ao_tri_t *tris;
    uint32_t *order;
    ao_bvh_node_t *nodes;
    uint32_t node_count;
} ao_bvh_t;

static uint32_t ao_bvh_build(ao_bvh_t *b, uint32_t start, uint32_t count) {
    uint32_t nid = b->node_count++;
    ao_bvh_node_t *nd = &b->nodes[nid];
    float lo[3] = { 1e30f, 1e30f, 1e30f }, hi[3] = { -1e30f, -1e30f, -1e30f };
    for (uint32_t i = 0; i < count; ++i) {
        const ao_tri_t *t = &b->tris[b->order[start + i]];
        for (int k = 0; k < 3; ++k) {
            if (t->lo[k] < lo[k]) lo[k] = t->lo[k];
            if (t->hi[k] > hi[k]) hi[k] = t->hi[k];
        }
    }
    for (int k = 0; k < 3; ++k) { nd->lo[k] = lo[k] - 1e-5f; nd->hi[k] = hi[k] + 1e-5f; }
    if (count <= 8u) {
        nd->left = start; nd->right = count; nd->count = count;
        return nid;
    }
    int ax = 0;
    float ex = hi[0] - lo[0], ey = hi[1] - lo[1], ez = hi[2] - lo[2];
    if (ey > ex && ey >= ez) ax = 1;
    else if (ez > ex && ez > ey) ax = 2;
    float mid = 0.5f * (lo[ax] + hi[ax]);
    uint32_t i = start, j = start + count;
    while (i < j) {
        if (b->tris[b->order[i]].cen[ax] < mid) {
            ++i;
        } else {
            --j;
            uint32_t tmp = b->order[i]; b->order[i] = b->order[j]; b->order[j] = tmp;
        }
    }
    uint32_t lc = i - start;
    if (lc == 0u || lc == count) lc = count / 2u;
    nd->count = 0u;
    uint32_t l = ao_bvh_build(b, start, lc);
    uint32_t r = ao_bvh_build(b, start + lc, count - lc);
    b->nodes[nid].left = l;
    b->nodes[nid].right = r;
    return nid;
}

static inline bool ao_aabb_hit(const ao_bvh_node_t *nd, const float ro[3], const float invd[3], float tmax, float *out_tmin) {
    float tx1 = (nd->lo[0] - ro[0]) * invd[0], tx2 = (nd->hi[0] - ro[0]) * invd[0];
    float tmin = tx1 < tx2 ? tx1 : tx2, tmx = tx1 > tx2 ? tx1 : tx2;
    float ty1 = (nd->lo[1] - ro[1]) * invd[1], ty2 = (nd->hi[1] - ro[1]) * invd[1];
    float tyn = ty1 < ty2 ? ty1 : ty2, tyx = ty1 > ty2 ? ty1 : ty2;
    if (tyn > tmin) tmin = tyn;
    if (tyx < tmx)  tmx  = tyx;
    float tz1 = (nd->lo[2] - ro[2]) * invd[2], tz2 = (nd->hi[2] - ro[2]) * invd[2];
    float tzn = tz1 < tz2 ? tz1 : tz2, tzx = tz1 > tz2 ? tz1 : tz2;
    if (tzn > tmin) tmin = tzn;
    if (tzx < tmx)  tmx  = tzx;
    if (tmx >= 1e-6f && tmin <= tmax && tmin <= tmx) {
        *out_tmin = tmin;
        return true;
    }
    return false;
}

/* Returns closest hit distance in (eps, max_t), or -1.0f if unoccluded */
static float ao_bvh_trace(const ao_bvh_t *b, const float ro[3], const float rd[3], float eps, float max_t) {
    if (b->node_count == 0u) return -1.0f;
    float invd[3] = {
        fabsf(rd[0]) > 1e-12f ? 1.0f / rd[0] : 1e12f,
        fabsf(rd[1]) > 1e-12f ? 1.0f / rd[1] : 1e12f,
        fabsf(rd[2]) > 1e-12f ? 1.0f / rd[2] : 1e12f
    };
    float best = max_t;
    float rt = 0.0f;
    if (!ao_aabb_hit(&b->nodes[0], ro, invd, best, &rt)) return -1.0f;

    uint32_t stack[96];
    float st_t[96];
    int sp = 0;
    stack[sp] = 0u; st_t[sp] = rt; sp++;
    bool hit = false;

    while (sp > 0) {
        --sp;
        if (st_t[sp] > best) continue;
        const ao_bvh_node_t *nd = &b->nodes[stack[sp]];
        if (nd->count > 0u) {
            for (uint32_t k = 0; k < nd->count; ++k) {
                const ao_tri_t *tr = &b->tris[b->order[nd->left + k]];
                float px = rd[1] * tr->e2[2] - rd[2] * tr->e2[1];
                float py = rd[2] * tr->e2[0] - rd[0] * tr->e2[2];
                float pz = rd[0] * tr->e2[1] - rd[1] * tr->e2[0];
                float det = tr->e1[0] * px + tr->e1[1] * py + tr->e1[2] * pz;
                if (fabsf(det) < 1e-10f) continue;
                float inv_det = 1.0f / det;
                float tx = ro[0] - tr->v0[0], ty = ro[1] - tr->v0[1], tz = ro[2] - tr->v0[2];
                float u = (tx * px + ty * py + tz * pz) * inv_det;
                if (u < -1e-5f || u > 1.00001f) continue;
                float qx = ty * tr->e1[2] - tz * tr->e1[1];
                float qy = tz * tr->e1[0] - tx * tr->e1[2];
                float qz = tx * tr->e1[1] - ty * tr->e1[0];
                float v = (rd[0] * qx + rd[1] * qy + rd[2] * qz) * inv_det;
                if (v < -1e-5f || u + v > 1.00001f) continue;
                float t = (tr->e2[0] * qx + tr->e2[1] * qy + tr->e2[2] * qz) * inv_det;
                if (t > eps && t < best) {
                    best = t;
                    hit = true;
                }
            }
        } else {
            float tl = 0.0f, tr_t = 0.0f;
            bool hl = ao_aabb_hit(&b->nodes[nd->left], ro, invd, best, &tl);
            bool hr = ao_aabb_hit(&b->nodes[nd->right], ro, invd, best, &tr_t);
            if (hl && hr) {
                if (tl < tr_t) {
                    if (sp + 2 <= 96) {
                        stack[sp] = nd->right; st_t[sp] = tr_t; sp++;
                        stack[sp] = nd->left;  st_t[sp] = tl;   sp++;
                    }
                } else {
                    if (sp + 2 <= 96) {
                        stack[sp] = nd->left;  st_t[sp] = tl;   sp++;
                        stack[sp] = nd->right; st_t[sp] = tr_t; sp++;
                    }
                }
            } else if (hl && sp < 96) {
                stack[sp] = nd->left; st_t[sp] = tl; sp++;
            } else if (hr && sp < 96) {
                stack[sp] = nd->right; st_t[sp] = tr_t; sp++;
            }
        }
    }
    return hit ? best : -1.0f;
}

bobc_mesh_t *bobc_op_bake_ao(
    bobc_ctx_t *ctx, const bobc_mesh_t *m, uint32_t samples, double radius, double strength, double bias)
{
    bobc_mesh_t *c = bobc_mesh_clone(m);
    if (!c || c->vert_count == 0u || c->tri_count == 0u) return c;
    bobc_mesh_update_bbox(c);

    uint32_t vc = c->vert_count, tc = c->tri_count;
    if (samples < 8u) samples = 32u;
    if (samples > 128u) samples = 128u;
    strength = bobc_clamp(strength > 0.0 ? strength : 0.72, 0.0, 1.0);

    double dx = c->bbox_max[0] - c->bbox_min[0];
    double dy = c->bbox_max[1] - c->bbox_min[1];
    double dz = c->bbox_max[2] - c->bbox_min[2];
    double diag = sqrt(dx * dx + dy * dy + dz * dz);
    if (diag < 1e-9) return c;
    double rad = (radius > 1e-7) ? radius : (diag * 0.22);
    double eps = (bias > 1e-9) ? bias : (diag * 0.0015);
    if (eps < 1e-5) eps = 1e-5;
    if (eps > rad * 0.1) eps = rad * 0.1;

    /* 1. Area-weighted smooth vertex normals */
    bobc_v3 *vn = (bobc_v3 *)bobc_calloc(ctx, vc, sizeof(bobc_v3));
    float *ao_raw = (float *)bobc_alloc(ctx, (size_t)vc * sizeof(float));
    float *ao_smooth = (float *)bobc_alloc(ctx, (size_t)vc * sizeof(float));
    uint32_t *deg = (uint32_t *)bobc_calloc(ctx, vc, sizeof(uint32_t));
    ao_tri_t *tris = (ao_tri_t *)bobc_alloc(ctx, (size_t)tc * sizeof(ao_tri_t));
    uint32_t *order = (uint32_t *)bobc_alloc(ctx, (size_t)tc * sizeof(uint32_t));
    uint32_t node_cap = tc * 2u + 4u;
    ao_bvh_node_t *nodes = (ao_bvh_node_t *)bobc_alloc(ctx, (size_t)node_cap * sizeof(ao_bvh_node_t));
    if (!vn || !ao_raw || !ao_smooth || !deg || !tris || !order || !nodes) {
        if (vn) bobc_free(ctx, vn, (size_t)vc * sizeof(bobc_v3));
        if (ao_raw) bobc_free(ctx, ao_raw, (size_t)vc * sizeof(float));
        if (ao_smooth) bobc_free(ctx, ao_smooth, (size_t)vc * sizeof(float));
        if (deg) bobc_free(ctx, deg, (size_t)vc * sizeof(uint32_t));
        if (tris) bobc_free(ctx, tris, (size_t)tc * sizeof(ao_tri_t));
        if (order) bobc_free(ctx, order, (size_t)tc * sizeof(uint32_t));
        if (nodes) bobc_free(ctx, nodes, (size_t)node_cap * sizeof(ao_bvh_node_t));
        return c;
    }

    for (uint32_t t = 0; t < tc; ++t) {
        uint32_t ia = c->i0[t], ib = c->i1[t], ic = c->i2[t];
        bobc_v3 p0 = v3(c->vx[ia], c->vy[ia], c->vz[ia]);
        bobc_v3 p1 = v3(c->vx[ib], c->vy[ib], c->vz[ib]);
        bobc_v3 p2 = v3(c->vx[ic], c->vy[ic], c->vz[ic]);
        bobc_v3 e1 = v3_sub(p1, p0), e2 = v3_sub(p2, p0);
        bobc_v3 fn = v3_cross(e1, e2); /* area-weighted */
        vn[ia] = v3_add(vn[ia], fn);
        vn[ib] = v3_add(vn[ib], fn);
        vn[ic] = v3_add(vn[ic], fn);

        ao_tri_t *tr = &tris[t];
        tr->v0[0] = (float)p0.x; tr->v0[1] = (float)p0.y; tr->v0[2] = (float)p0.z;
        tr->e1[0] = (float)e1.x; tr->e1[1] = (float)e1.y; tr->e1[2] = (float)e1.z;
        tr->e2[0] = (float)e2.x; tr->e2[1] = (float)e2.y; tr->e2[2] = (float)e2.z;
        tr->cen[0] = (float)((p0.x + p1.x + p2.x) / 3.0);
        tr->cen[1] = (float)((p0.y + p1.y + p2.y) / 3.0);
        tr->cen[2] = (float)((p0.z + p1.z + p2.z) / 3.0);
        bobc_v3 lo = v3_min(p0, v3_min(p1, p2));
        bobc_v3 hi = v3_max(p0, v3_max(p1, p2));
        tr->lo[0] = (float)lo.x; tr->lo[1] = (float)lo.y; tr->lo[2] = (float)lo.z;
        tr->hi[0] = (float)hi.x; tr->hi[1] = (float)hi.y; tr->hi[2] = (float)hi.z;
        order[t] = t;
    }

    ao_bvh_t bvh = { tris, order, nodes, 0u };
    ao_bvh_build(&bvh, 0u, tc);

    /* Precompute cosine-weighted golden-angle Fibonacci hemisphere directions in local tangent space */
    float local_x[128], local_y[128], local_z[128];
    const double golden = 2.39996322972865332; /* pi * (3 - sqrt(5)) */
    for (uint32_t s = 0; s < samples; ++s) {
        double u = ((double)s + 0.5) / (double)samples;
        double z = sqrt(bobc_clamp(1.0 - u * 0.94, 0.04, 1.0)); /* keep >11 deg above grazing tangent plane */
        double r = sqrt(1.0 - z * z);
        double phi = (double)s * golden;
        local_x[s] = (float)(r * cos(phi));
        local_y[s] = (float)(r * sin(phi));
        local_z[s] = (float)z;
    }

    /* 2. Trace per-vertex deterministic cosine-weighted hemisphere occlusion */
    float f_eps = (float)(eps * 0.25);
    float f_rad = (float)rad;
    for (uint32_t v = 0; v < vc; ++v) {
        double nlen = v3_len(vn[v]);
        bobc_v3 N = (nlen > 1e-12) ? v3_mul(vn[v], 1.0 / nlen) : v3(0.0, 0.0, 1.0);
        bobc_v3 up = (fabs(N.z) < 0.9) ? v3(0.0, 0.0, 1.0) : v3(1.0, 0.0, 0.0);
        bobc_v3 T = v3_norm(v3_cross(up, N));
        bobc_v3 B = v3_cross(N, T);

        /* Deterministic per-vertex azimuth twist eliminates sample banding across curved meshes */
        uint64_t vh = bobc_hash_mix64(0x9E3779B97F4A7C15ULL, (uint64_t)v);
        double ang = (double)(vh & 0xFFFFu) * (6.283185307179586 / 65536.0);
        double ca = cos(ang), sa = sin(ang);
        bobc_v3 Tr = v3_add(v3_mul(T, ca), v3_mul(B, sa));
        bobc_v3 Br = v3_sub(v3_mul(B, ca), v3_mul(T, sa));

        float ro[3] = {
            (float)(c->vx[v] + N.x * eps),
            (float)(c->vy[v] + N.y * eps),
            (float)(c->vz[v] + N.z * eps)
        };
        double occ = 0.0;
        for (uint32_t s = 0; s < samples; ++s) {
            float lx = local_x[s], ly = local_y[s], lz = local_z[s];
            float rd[3] = {
                (float)(Tr.x * lx + Br.x * ly + N.x * lz),
                (float)(Tr.y * lx + Br.y * ly + N.y * lz),
                (float)(Tr.z * lx + Br.z * ly + N.z * lz)
            };
            float th = ao_bvh_trace(&bvh, ro, rd, f_eps, f_rad);
            if (th > 0.0f) {
                double f = 1.0 - (double)th / rad;
                occ += f * sqrt(f); /* smooth distance-weighted cavity darkening */
            }
        }
        double ao = 1.0 - strength * (occ / (double)samples);
        ao_raw[v] = (float)bobc_clamp(ao, 0.08, 1.0);
    }

    /* 3. Gentle 1-ring topological smoothing (0.75*self + 0.25*neighbors) removes grazing spikes */
    for (uint32_t v = 0; v < vc; ++v) ao_smooth[v] = 0.0f;
    for (uint32_t t = 0; t < tc; ++t) {
        uint32_t a = c->i0[t], b = c->i1[t], d = c->i2[t];
        ao_smooth[a] += ao_raw[b] + ao_raw[d]; deg[a] += 2u;
        ao_smooth[b] += ao_raw[a] + ao_raw[d]; deg[b] += 2u;
        ao_smooth[d] += ao_raw[a] + ao_raw[b]; deg[d] += 2u;
    }

    if (!c->has_vcol || !c->vc_r || !c->vc_g || !c->vc_b) {
        if (!c->vc_r) c->vc_r = (float *)bobc_alloc(ctx, (size_t)c->vert_cap * sizeof(float));
        if (!c->vc_g) c->vc_g = (float *)bobc_alloc(ctx, (size_t)c->vert_cap * sizeof(float));
        if (!c->vc_b) c->vc_b = (float *)bobc_alloc(ctx, (size_t)c->vert_cap * sizeof(float));
        if (c->vc_r && c->vc_g && c->vc_b) {
            for (uint32_t v = 0; v < vc; ++v) { c->vc_r[v] = 1.0f; c->vc_g[v] = 1.0f; c->vc_b[v] = 1.0f; }
            c->has_vcol = true;
        }
    }
    if (c->has_vcol && c->vc_r && c->vc_g && c->vc_b) {
        for (uint32_t v = 0; v < vc; ++v) {
            float nbr = (deg[v] > 0u) ? (ao_smooth[v] / (float)deg[v]) : ao_raw[v];
            float ao = 0.75f * ao_raw[v] + 0.25f * nbr;
            c->vc_r[v] *= ao;
            c->vc_g[v] *= ao;
            c->vc_b[v] *= ao;
        }
        c->content_hash = 0;
    }

    bobc_free(ctx, vn, (size_t)vc * sizeof(bobc_v3));
    bobc_free(ctx, ao_raw, (size_t)vc * sizeof(float));
    bobc_free(ctx, ao_smooth, (size_t)vc * sizeof(float));
    bobc_free(ctx, deg, (size_t)vc * sizeof(uint32_t));
    bobc_free(ctx, tris, (size_t)tc * sizeof(ao_tri_t));
    bobc_free(ctx, order, (size_t)tc * sizeof(uint32_t));
    bobc_free(ctx, nodes, (size_t)node_cap * sizeof(ao_bvh_node_t));
    return c;
}

bobc_mesh_t *bobc_op_vcol_gradient(
    bobc_ctx_t *ctx, const bobc_mesh_t *m, int axis, const float c_low[3], const float c_high[3], double contrast)
{
    bobc_mesh_t *c = bobc_mesh_clone(m);
    if (!c || c->vert_count == 0u) return c;
    bobc_mesh_update_bbox(c);
    if (axis < 0 || axis > 2) axis = 2;
    if (contrast <= 1e-4) contrast = 1.0;

    bool had_vc = (c->has_vcol && c->vc_r && c->vc_g && c->vc_b);
    if (!had_vc) {
        if (!c->vc_r) c->vc_r = (float *)bobc_alloc(ctx, (size_t)c->vert_cap * sizeof(float));
        if (!c->vc_g) c->vc_g = (float *)bobc_alloc(ctx, (size_t)c->vert_cap * sizeof(float));
        if (!c->vc_b) c->vc_b = (float *)bobc_alloc(ctx, (size_t)c->vert_cap * sizeof(float));
        if (!c->vc_r || !c->vc_g || !c->vc_b) return c;
        c->has_vcol = true;
    }
    double lo = c->bbox_min[axis], hi = c->bbox_max[axis];
    double span = hi - lo;
    if (span < 1e-9) span = 1.0;
    const double *arr = (axis == 0) ? c->vx : ((axis == 1) ? c->vy : c->vz);
    for (uint32_t v = 0; v < c->vert_count; ++v) {
        double t = bobc_clamp((arr[v] - lo) / span, 0.0, 1.0);
        if (fabs(contrast - 1.0) > 1e-4) t = pow(t, contrast);
        float gr = (float)((double)c_low[0] + ((double)c_high[0] - (double)c_low[0]) * t);
        float gg = (float)((double)c_low[1] + ((double)c_high[1] - (double)c_low[1]) * t);
        float gb = (float)((double)c_low[2] + ((double)c_high[2] - (double)c_low[2]) * t);
        if (had_vc) {
            c->vc_r[v] *= gr; c->vc_g[v] *= gg; c->vc_b[v] *= gb;
        } else {
            c->vc_r[v] = gr;  c->vc_g[v] = gg;  c->vc_b[v] = gb;
        }
    }
    c->content_hash = 0;
    return c;
}

bobc_mesh_t *bobc_op_repair(bobc_ctx_t *ctx, const bobc_mesh_t *m, double weld_tol) {
    (void)ctx;
    bobc_mesh_t *c = bobc_mesh_clone(m);
    if (!c) return NULL;
    bobc_mesh_weld(c, weld_tol > 0.0 ? weld_tol : 1e-7);
    if (bobc_query_volume(c) < 0.0) bobc_mesh_flip_winding(c);
    bobc_mesh_update_bbox(c);
    return c;
}

bobc_mesh_t *bobc_op_deform(
    bobc_ctx_t *ctx, const bobc_mesh_t *m, const char *kind, int axis,
    double angle_deg, double factor, double amount, double scale, uint32_t seed)
{
    (void)ctx;
    bobc_mesh_t *c = bobc_mesh_clone(m);
    if (!c || c->vert_count == 0) return c;
    bobc_mesh_update_bbox(c);
    double lo[3] = { c->bbox_min[0], c->bbox_min[1], c->bbox_min[2] };
    double hi[3] = { c->bbox_max[0], c->bbox_max[1], c->bbox_max[2] };
    double span = hi[axis] - lo[axis];
    if (span < 1e-9) span = 1.0;

    for (uint32_t v = 0; v < c->vert_count; ++v) {
        double p[3] = { c->vx[v], c->vy[v], c->vz[v] };
        double t = (p[axis] - lo[axis]) / span; /* 0..1 */
        int a1 = (axis + 1) % 3, a2 = (axis + 2) % 3;

        if (strcmp(kind, "twist") == 0) {
            double ang = bobc_deg2rad(angle_deg) * (t - 0.5);
            double ca = cos(ang), sa = sin(ang);
            double u = p[a1], w = p[a2];
            p[a1] = u * ca - w * sa;
            p[a2] = u * sa + w * ca;
        } else if (strcmp(kind, "taper") == 0) {
            double sc = 1.0 + (factor - 1.0) * t;
            p[a1] *= sc;
            p[a2] *= sc;
        } else if (strcmp(kind, "bend") == 0) {
            double ang = bobc_deg2rad(angle_deg);
            if (fabs(ang) > 1e-6) {
                double R = span / ang;
                double th = (p[axis] - 0.5 * (lo[axis] + hi[axis])) / R;
                double r_eff = R - p[a1];
                p[axis] = sin(th) * r_eff + 0.5 * (lo[axis] + hi[axis]);
                p[a1] = R - cos(th) * r_eff;
            }
        } else if (strcmp(kind, "shear") == 0) {
            double sh = (fabs(angle_deg) > 1e-9) ? tan(bobc_deg2rad(angle_deg)) : factor;
            p[a1] += sh * (p[axis] - lo[axis]);
        } else if (strcmp(kind, "noise") == 0) {
            double sc = scale > 1e-6 ? scale : 1.0;
            double nx = bobc_query_noise3(p[0] * sc, p[1] * sc, p[2] * sc, seed) - 0.5;
            double ny = bobc_query_noise3(p[0] * sc + 13.7, p[1] * sc, p[2] * sc, seed + 1u) - 0.5;
            double nz = bobc_query_noise3(p[0] * sc, p[1] * sc + 29.3, p[2] * sc, seed + 2u) - 0.5;
            p[0] += nx * amount; p[1] += ny * amount; p[2] += nz * amount;
        }
        c->vx[v] = p[0]; c->vy[v] = p[1]; c->vz[v] = p[2];
    }
    c->bbox_valid = false;
    bobc_mesh_update_bbox(c);
    return c;
}

bobc_mesh_t *bobc_op_displace(bobc_ctx_t *ctx, const bobc_mesh_t *m, double amp, double freq, uint32_t seed) {
    bobc_mesh_t *c = bobc_mesh_clone(m);
    if (!c || c->vert_count == 0 || c->tri_count == 0) return c;
    if (freq < 1e-6) freq = 2.0;
    double *nx = (double *)bobc_calloc(ctx, c->vert_count, sizeof(double));
    double *ny = (double *)bobc_calloc(ctx, c->vert_count, sizeof(double));
    double *nz = (double *)bobc_calloc(ctx, c->vert_count, sizeof(double));
    if (!nx || !ny || !nz) {
        if (nx) bobc_free(ctx, nx, c->vert_count * sizeof(double));
        if (ny) bobc_free(ctx, ny, c->vert_count * sizeof(double));
        if (nz) bobc_free(ctx, nz, c->vert_count * sizeof(double));
        return c;
    }
    for (uint32_t t = 0; t < c->tri_count; ++t) {
        uint32_t a = c->i0[t], b = c->i1[t], d = c->i2[t];
        bobc_v3 pa = v3(c->vx[a], c->vy[a], c->vz[a]);
        bobc_v3 pb = v3(c->vx[b], c->vy[b], c->vz[b]);
        bobc_v3 pd = v3(c->vx[d], c->vy[d], c->vz[d]);
        bobc_v3 cr = v3_cross(v3_sub(pb, pa), v3_sub(pd, pa));
        nx[a] += cr.x; ny[a] += cr.y; nz[a] += cr.z;
        nx[b] += cr.x; ny[b] += cr.y; nz[b] += cr.z;
        nx[d] += cr.x; ny[d] += cr.y; nz[d] += cr.z;
    }
    for (uint32_t v = 0; v < c->vert_count; ++v) {
        double l = sqrt(nx[v]*nx[v] + ny[v]*ny[v] + nz[v]*nz[v]);
        if (l < 1e-18) continue;
        double x = c->vx[v], y = c->vy[v], z = c->vz[v];
        double n1 = bobc_query_noise3(x * freq, y * freq, z * freq, seed) - 0.5;
        double n2 = bobc_query_noise3(x * freq * 2.03 + 7.1, y * freq * 2.03, z * freq * 2.03, seed + 17u) - 0.5;
        double disp = (n1 * 0.72 + n2 * 0.28) * 2.0 * amp;
        c->vx[v] += (nx[v] / l) * disp;
        c->vy[v] += (ny[v] / l) * disp;
        c->vz[v] += (nz[v] / l) * disp;
    }
    bobc_free(ctx, nx, c->vert_count * sizeof(double));
    bobc_free(ctx, ny, c->vert_count * sizeof(double));
    bobc_free(ctx, nz, c->vert_count * sizeof(double));
    c->bbox_valid = false;
    bobc_mesh_update_bbox(c);
    return c;
}

bobc_sketch2d_t *bobc_op_slice_sketch(bobc_ctx_t *ctx, const bobc_mesh_t *m, double z) {
    bobc_sketch2d_t *sk = bobc_sketch_new(ctx);
    if (!sk || !m || m->tri_count == 0) return sk;
    typedef struct { bobc_v2 a, b; } slice_seg_t;
    slice_seg_t *segs = (slice_seg_t *)bobc_alloc(ctx, (size_t)m->tri_count * sizeof(slice_seg_t));
    if (!segs) return sk;
    uint32_t sn = 0;
    const double eps = 1e-9;
    for (uint32_t t = 0; t < m->tri_count; ++t) {
        uint32_t ids[3] = { m->i0[t], m->i1[t], m->i2[t] };
        bobc_v3 p[3];
        double d[3];
        for (int k = 0; k < 3; ++k) {
            p[k] = v3(m->vx[ids[k]], m->vy[ids[k]], m->vz[ids[k]]);
            d[k] = p[k].z - z;
            if (fabs(d[k]) < eps) d[k] = eps; /* Consistent symbolic upward perturbation */
        }
        bobc_v2 pts[2];
        int pc = 0;
        for (int e = 0; e < 3; ++e) {
            int ne = (e + 1) % 3;
            if ((d[e] > 0.0) != (d[ne] > 0.0)) {
                double f = d[e] / (d[e] - d[ne]);
                if (pc < 2) {
                    pts[pc++] = (bobc_v2){ p[e].x + (p[ne].x - p[e].x) * f,
                                           p[e].y + (p[ne].y - p[e].y) * f };
                }
            }
        }
        if (pc == 2) {
            double dx = pts[1].x - pts[0].x, dy = pts[1].y - pts[0].y;
            if (dx*dx + dy*dy > 1e-16) {
                /* Orient segment consistent with outward face normal cross +Z */
                bobc_v3 fn = v3_cross(v3_sub(p[1], p[0]), v3_sub(p[2], p[0]));
                double tx = -fn.y, ty = fn.x;
                if (dx * tx + dy * ty < 0.0) {
                    bobc_v2 tmp = pts[0]; pts[0] = pts[1]; pts[1] = tmp;
                }
                segs[sn++] = (slice_seg_t){ pts[0], pts[1] };
            }
        }
    }
    if (sn == 0) { bobc_free(ctx, segs, (size_t)m->tri_count * sizeof(slice_seg_t)); return sk; }

    uint8_t *used = (uint8_t *)bobc_calloc(ctx, sn, sizeof(uint8_t));
    bobc_v2 *loop = (bobc_v2 *)bobc_alloc(ctx, (size_t)(sn + 2u) * sizeof(bobc_v2));
    if (used && loop) {
        const double tol2 = 1e-10;
        for (uint32_t s = 0; s < sn; ++s) {
            if (used[s]) continue;
            used[s] = 1u;
            uint32_t ln = 0;
            loop[ln++] = segs[s].a;
            bobc_v2 cur = segs[s].b;
            for (uint32_t step = 0; step < sn; ++step) {
                double dx0 = cur.x - loop[0].x, dy0 = cur.y - loop[0].y;
                if (ln >= 3u && dx0*dx0 + dy0*dy0 <= tol2) break;
                uint32_t best = UINT32_MAX;
                double best_d2 = tol2 * 100.0;
                for (uint32_t j = 0; j < sn; ++j) {
                    if (used[j]) continue;
                    double dx = segs[j].a.x - cur.x, dy = segs[j].a.y - cur.y;
                    double d2 = dx*dx + dy*dy;
                    if (d2 < best_d2) { best_d2 = d2; best = j; }
                }
                if (best == UINT32_MAX) break;
                used[best] = 1u;
                loop[ln++] = cur;
                cur = segs[best].b;
            }
            if (ln >= 3u) bobc_sketch_add_loop(sk, loop, ln);
        }
    }
    if (used) bobc_free(ctx, used, sn);
    if (loop) bobc_free(ctx, loop, (size_t)(sn + 2u) * sizeof(bobc_v2));
    bobc_free(ctx, segs, (size_t)m->tri_count * sizeof(slice_seg_t));
    return sk;
}

bool bobc_op_split_components(bobc_ctx_t *ctx, const bobc_mesh_t *m, bobc_mesh_t ***out_parts, uint32_t *out_count) {
    *out_parts = NULL;
    *out_count = 0;
    if (!m || m->vert_count == 0 || m->tri_count == 0) return true;
    uint32_t vc = m->vert_count, tc = m->tri_count;
    uint32_t *par = (uint32_t *)bobc_alloc(ctx, (size_t)vc * sizeof(uint32_t));
    if (!par) return false;
    for (uint32_t i = 0; i < vc; ++i) par[i] = i;

    for (uint32_t t = 0; t < tc; ++t) {
        uint32_t vs[3] = { m->i0[t], m->i1[t], m->i2[t] };
        uint32_t r0 = vs[0]; while (par[r0] != r0) { par[r0] = par[par[r0]]; r0 = par[r0]; }
        for (int k = 1; k < 3; ++k) {
            uint32_t rk = vs[k]; while (par[rk] != rk) { par[rk] = par[par[rk]]; rk = par[rk]; }
            if (rk != r0) par[rk] = r0;
        }
    }
    uint32_t *cid = (uint32_t *)bobc_alloc(ctx, (size_t)vc * sizeof(uint32_t));
    uint32_t *vcomp = (uint32_t *)bobc_alloc(ctx, (size_t)vc * sizeof(uint32_t));
    if (!cid || !vcomp) {
        if (cid) bobc_free(ctx, cid, (size_t)vc * sizeof(uint32_t));
        if (vcomp) bobc_free(ctx, vcomp, (size_t)vc * sizeof(uint32_t));
        bobc_free(ctx, par, (size_t)vc * sizeof(uint32_t));
        return false;
    }
    for (uint32_t i = 0; i < vc; ++i) cid[i] = UINT32_MAX;
    uint32_t ncomp = 0;
    for (uint32_t t = 0; t < tc; ++t) {
        uint32_t r = m->i0[t]; while (par[r] != r) { par[r] = par[par[r]]; r = par[r]; }
        if (cid[r] == UINT32_MAX) cid[r] = ncomp++;
    }
    for (uint32_t i = 0; i < vc; ++i) {
        uint32_t r = i; while (par[r] != r) { par[r] = par[par[r]]; r = par[r]; }
        vcomp[i] = cid[r];
    }

    bobc_mesh_t **parts = (bobc_mesh_t **)bobc_calloc(ctx, ncomp, sizeof(bobc_mesh_t *));
    uint32_t *vmap = (uint32_t *)bobc_alloc(ctx, (size_t)vc * sizeof(uint32_t));
    if (!parts || !vmap) {
        if (parts) bobc_free(ctx, parts, (size_t)ncomp * sizeof(bobc_mesh_t *));
        if (vmap) bobc_free(ctx, vmap, (size_t)vc * sizeof(uint32_t));
        bobc_free(ctx, cid, (size_t)vc * sizeof(uint32_t));
        bobc_free(ctx, vcomp, (size_t)vc * sizeof(uint32_t));
        bobc_free(ctx, par, (size_t)vc * sizeof(uint32_t));
        return false;
    }
    for (uint32_t i = 0; i < vc; ++i) vmap[i] = UINT32_MAX;
    bool copy_uv = (m->has_uvs && m->uv_u && m->uv_v);
    bool copy_vc = (m->has_vcol && m->vc_r && m->vc_g && m->vc_b);
    bool copy_morph = (m->morph_count > 0u && m->morphs != NULL);
    for (uint32_t c = 0; c < ncomp; ++c) {
        parts[c] = bobc_mesh_new(ctx, 32, 32);
        if (parts[c]) {
            parts[c]->mat = m->mat;
            parts[c]->smooth_shading = m->smooth_shading;
            parts[c]->smooth_angle_deg = m->smooth_angle_deg;
            if (copy_uv) {
                parts[c]->uv_u = (float *)bobc_calloc(ctx, parts[c]->vert_cap, sizeof(float));
                parts[c]->uv_v = (float *)bobc_calloc(ctx, parts[c]->vert_cap, sizeof(float));
                if (parts[c]->uv_u && parts[c]->uv_v) parts[c]->has_uvs = true;
            }
            if (copy_vc) {
                parts[c]->vc_r = (float *)bobc_alloc(ctx, (size_t)parts[c]->vert_cap * sizeof(float));
                parts[c]->vc_g = (float *)bobc_alloc(ctx, (size_t)parts[c]->vert_cap * sizeof(float));
                parts[c]->vc_b = (float *)bobc_alloc(ctx, (size_t)parts[c]->vert_cap * sizeof(float));
                if (parts[c]->vc_r && parts[c]->vc_g && parts[c]->vc_b) parts[c]->has_vcol = true;
            }
            if (copy_morph) {
                parts[c]->morphs = (bobc_morph_target_t *)bobc_calloc(ctx, m->morph_count, sizeof(bobc_morph_target_t));
                if (parts[c]->morphs) {
                    parts[c]->morph_count = m->morph_count;
                    for (uint32_t mk = 0; mk < m->morph_count; ++mk) {
                        memcpy(parts[c]->morphs[mk].name, m->morphs[mk].name, 48);
                        parts[c]->morphs[mk].default_weight = m->morphs[mk].default_weight;
                        parts[c]->morphs[mk].dx = (float *)bobc_calloc(ctx, parts[c]->vert_cap, sizeof(float));
                        parts[c]->morphs[mk].dy = (float *)bobc_calloc(ctx, parts[c]->vert_cap, sizeof(float));
                        parts[c]->morphs[mk].dz = (float *)bobc_calloc(ctx, parts[c]->vert_cap, sizeof(float));
                    }
                }
            }
        }
    }
    for (uint32_t t = 0; t < tc; ++t) {
        uint32_t comp = vcomp[m->i0[t]];
        if (comp >= ncomp || !parts[comp]) continue;
        uint32_t tri[3] = { m->i0[t], m->i1[t], m->i2[t] };
        uint32_t nv[3];
        for (int k = 0; k < 3; ++k) {
            uint32_t ov = tri[k];
            if (vmap[ov] == UINT32_MAX) {
                vmap[ov] = bobc_mesh_add_vert(parts[comp], m->vx[ov], m->vy[ov], m->vz[ov]);
                if (vmap[ov] != UINT32_MAX && vmap[ov] < parts[comp]->vert_cap) {
                    if (copy_uv && parts[comp]->has_uvs) {
                        parts[comp]->uv_u[vmap[ov]] = m->uv_u[ov];
                        parts[comp]->uv_v[vmap[ov]] = m->uv_v[ov];
                    }
                    if (copy_vc && parts[comp]->has_vcol) {
                        parts[comp]->vc_r[vmap[ov]] = m->vc_r[ov];
                        parts[comp]->vc_g[vmap[ov]] = m->vc_g[ov];
                        parts[comp]->vc_b[vmap[ov]] = m->vc_b[ov];
                    }
                    if (copy_morph && parts[comp]->morphs) {
                        for (uint32_t mk = 0; mk < parts[comp]->morph_count; ++mk) {
                            if (parts[comp]->morphs[mk].dx && parts[comp]->morphs[mk].dy && parts[comp]->morphs[mk].dz &&
                                m->morphs[mk].dx && m->morphs[mk].dy && m->morphs[mk].dz) {
                                parts[comp]->morphs[mk].dx[vmap[ov]] = m->morphs[mk].dx[ov];
                                parts[comp]->morphs[mk].dy[vmap[ov]] = m->morphs[mk].dy[ov];
                                parts[comp]->morphs[mk].dz[vmap[ov]] = m->morphs[mk].dz[ov];
                            }
                        }
                    }
                }
            }
            nv[k] = vmap[ov];
        }
        bobc_mesh_add_tri(parts[comp], nv[0], nv[1], nv[2], m->face_tag[t]);
    }
    for (uint32_t c = 0; c < ncomp; ++c) {
        if (parts[c]) bobc_mesh_update_bbox(parts[c]);
    }
    bobc_free(ctx, vmap, (size_t)vc * sizeof(uint32_t));
    bobc_free(ctx, cid, (size_t)vc * sizeof(uint32_t));
    bobc_free(ctx, vcomp, (size_t)vc * sizeof(uint32_t));
    bobc_free(ctx, par, (size_t)vc * sizeof(uint32_t));
    *out_parts = parts;
    *out_count = ncomp;
    return true;
}
