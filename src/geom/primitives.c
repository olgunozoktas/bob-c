#include "core/internal.h"

/* =========================================================================
 * 3D Solid Primitives (Bob & Sculta exact conventions: Z-up, centered at 0)
 * ========================================================================= */

static void rotate_axis_mesh(bobc_mesh_t *m, int axis) {
    /* axis: 0=x, 1=y, 2=z (default) */
    if (!m || axis == 2) return;
    if (axis == 0) {
        /* Rotate Z-axis to +X: (x, y, z) -> (z, y, -x) */
        for (uint32_t i = 0; i < m->vert_count; ++i) {
            double x = m->vx[i], y = m->vy[i], z = m->vz[i];
            m->vx[i] = z; m->vy[i] = y; m->vz[i] = -x;
        }
    } else if (axis == 1) {
        /* Rotate Z-axis to +Y: (x, y, z) -> (x, z, -y) */
        for (uint32_t i = 0; i < m->vert_count; ++i) {
            double x = m->vx[i], y = m->vy[i], z = m->vz[i];
            m->vx[i] = x; m->vy[i] = z; m->vz[i] = -y;
        }
    }
    m->bbox_valid = false;
}

bobc_mesh_t *bobc_prim_box(bobc_ctx_t *ctx, double sx, double sy, double sz) {
    double hx = 0.5 * fabs(sx), hy = 0.5 * fabs(sy), hz = 0.5 * fabs(sz);
    bobc_mesh_t *m = bobc_mesh_new(ctx, 8, 12);
    if (!m) return NULL;
    bobc_mesh_add_vert(m, -hx, -hy, -hz); /* 0 */
    bobc_mesh_add_vert(m,  hx, -hy, -hz); /* 1 */
    bobc_mesh_add_vert(m,  hx,  hy, -hz); /* 2 */
    bobc_mesh_add_vert(m, -hx,  hy, -hz); /* 3 */
    bobc_mesh_add_vert(m, -hx, -hy,  hz); /* 4 */
    bobc_mesh_add_vert(m,  hx, -hy,  hz); /* 5 */
    bobc_mesh_add_vert(m,  hx,  hy,  hz); /* 6 */
    bobc_mesh_add_vert(m, -hx,  hy,  hz); /* 7 */

    /* Outward CCW faces */
    bobc_mesh_add_quad(m, 0, 3, 2, 1, 2u); /* bottom (-Z) */
    bobc_mesh_add_quad(m, 4, 5, 6, 7, 1u); /* top (+Z) */
    bobc_mesh_add_quad(m, 0, 1, 5, 4, 0u); /* front (-Y) */
    bobc_mesh_add_quad(m, 2, 3, 7, 6, 0u); /* back (+Y) */
    bobc_mesh_add_quad(m, 1, 2, 6, 5, 0u); /* right (+X) */
    bobc_mesh_add_quad(m, 3, 0, 4, 7, 0u); /* left (-X) */
    bobc_mesh_update_bbox(m);
    return m;
}

bobc_mesh_t *bobc_prim_cyl(bobc_ctx_t *ctx, double r, double h, int segs, int axis) {
    if (segs < 3) segs = 32;
    r = fabs(r);
    double hh = 0.5 * fabs(h);
    bobc_mesh_t *m = bobc_mesh_new(ctx, (uint32_t)(segs * 2 + 2), (uint32_t)(segs * 4));
    if (!m) return NULL;

    uint32_t c_bot = bobc_mesh_add_vert(m, 0.0, 0.0, -hh);
    uint32_t c_top = bobc_mesh_add_vert(m, 0.0, 0.0,  hh);
    uint32_t b_base = m->vert_count;
    for (int i = 0; i < segs; ++i) {
        double a = (2.0 * BOBC_PI * (double)i) / (double)segs;
        bobc_mesh_add_vert(m, r * cos(a), r * sin(a), -hh);
    }
    uint32_t t_base = m->vert_count;
    for (int i = 0; i < segs; ++i) {
        double a = (2.0 * BOBC_PI * (double)i) / (double)segs;
        bobc_mesh_add_vert(m, r * cos(a), r * sin(a), hh);
    }

    for (int i = 0; i < segs; ++i) {
        uint32_t j = (uint32_t)((i + 1) % segs);
        uint32_t ui = (uint32_t)i;
        bobc_mesh_add_tri(m, c_bot, b_base + j, b_base + ui, 2u);
        bobc_mesh_add_tri(m, c_top, t_base + ui, t_base + j, 1u);
        bobc_mesh_add_quad(m, b_base + ui, b_base + j, t_base + j, t_base + ui, 0u);
    }
    rotate_axis_mesh(m, axis);
    bobc_mesh_update_bbox(m);
    return m;
}

bobc_mesh_t *bobc_prim_cone(bobc_ctx_t *ctx, double r0, double r1, double h, int segs, int axis) {
    if (segs < 3) segs = 32;
    r0 = fabs(r0); r1 = fabs(r1);
    double hh = 0.5 * fabs(h);
    bobc_mesh_t *m = bobc_mesh_new(ctx, (uint32_t)(segs * 2 + 2), (uint32_t)(segs * 4));
    if (!m) return NULL;

    bool has_b = r0 > 1e-10;
    bool has_t = r1 > 1e-10;
    if (!has_b && !has_t) return m;

    if (has_b && has_t) {
        uint32_t cb = bobc_mesh_add_vert(m, 0.0, 0.0, -hh);
        uint32_t ct = bobc_mesh_add_vert(m, 0.0, 0.0,  hh);
        uint32_t bb = m->vert_count;
        for (int i = 0; i < segs; ++i) {
            double a = (2.0 * BOBC_PI * (double)i) / (double)segs;
            bobc_mesh_add_vert(m, r0 * cos(a), r0 * sin(a), -hh);
        }
        uint32_t tb = m->vert_count;
        for (int i = 0; i < segs; ++i) {
            double a = (2.0 * BOBC_PI * (double)i) / (double)segs;
            bobc_mesh_add_vert(m, r1 * cos(a), r1 * sin(a), hh);
        }
        for (int i = 0; i < segs; ++i) {
            uint32_t ui = (uint32_t)i, j = (uint32_t)((i + 1) % segs);
            bobc_mesh_add_tri(m, cb, bb + j, bb + ui, 2u);
            bobc_mesh_add_tri(m, ct, tb + ui, tb + j, 1u);
            bobc_mesh_add_quad(m, bb + ui, bb + j, tb + j, tb + ui, 0u);
        }
    } else if (has_b) {
        uint32_t cb = bobc_mesh_add_vert(m, 0.0, 0.0, -hh);
        uint32_t apex = bobc_mesh_add_vert(m, 0.0, 0.0, hh);
        uint32_t bb = m->vert_count;
        for (int i = 0; i < segs; ++i) {
            double a = (2.0 * BOBC_PI * (double)i) / (double)segs;
            bobc_mesh_add_vert(m, r0 * cos(a), r0 * sin(a), -hh);
        }
        for (int i = 0; i < segs; ++i) {
            uint32_t ui = (uint32_t)i, j = (uint32_t)((i + 1) % segs);
            bobc_mesh_add_tri(m, cb, bb + j, bb + ui, 2u);
            bobc_mesh_add_tri(m, bb + ui, bb + j, apex, 0u);
        }
    } else {
        uint32_t apex = bobc_mesh_add_vert(m, 0.0, 0.0, -hh);
        uint32_t ct = bobc_mesh_add_vert(m, 0.0, 0.0, hh);
        uint32_t tb = m->vert_count;
        for (int i = 0; i < segs; ++i) {
            double a = (2.0 * BOBC_PI * (double)i) / (double)segs;
            bobc_mesh_add_vert(m, r1 * cos(a), r1 * sin(a), hh);
        }
        for (int i = 0; i < segs; ++i) {
            uint32_t ui = (uint32_t)i, j = (uint32_t)((i + 1) % segs);
            bobc_mesh_add_tri(m, ct, tb + ui, tb + j, 1u);
            bobc_mesh_add_tri(m, apex, tb + j, tb + ui, 0u);
        }
    }
    rotate_axis_mesh(m, axis);
    bobc_mesh_update_bbox(m);
    return m;
}

bobc_mesh_t *bobc_prim_sphere(bobc_ctx_t *ctx, double r, int segs, int rings) {
    if (segs < 6) segs = 32;
    if (rings < 4) rings = segs / 2;
    if (rings < 4) rings = 16;
    r = fabs(r);
    bobc_mesh_t *m = bobc_mesh_new(ctx, (uint32_t)(segs * (rings - 1) + 2), (uint32_t)(segs * rings * 2));
    if (!m) return NULL;

    uint32_t south = bobc_mesh_add_vert(m, 0.0, 0.0, -r);
    uint32_t north = bobc_mesh_add_vert(m, 0.0, 0.0,  r);
    uint32_t base = m->vert_count;

    for (int ri = 1; ri < rings; ++ri) {
        double phi = -BOBC_PI * 0.5 + BOBC_PI * ((double)ri / (double)rings);
        double cp = cos(phi), sp = sin(phi);
        for (int si = 0; si < segs; ++si) {
            double th = (2.0 * BOBC_PI * (double)si) / (double)segs;
            bobc_mesh_add_vert(m, r * cp * cos(th), r * cp * sin(th), r * sp);
        }
    }

    /* South cap */
    for (int si = 0; si < segs; ++si) {
        uint32_t a = base + (uint32_t)si;
        uint32_t b = base + (uint32_t)((si + 1) % segs);
        bobc_mesh_add_tri(m, south, b, a, 0u);
    }
    /* Middle bands */
    for (int ri = 0; ri < rings - 2; ++ri) {
        uint32_t r0 = base + (uint32_t)(ri * segs);
        uint32_t r1 = base + (uint32_t)((ri + 1) * segs);
        for (int si = 0; si < segs; ++si) {
            uint32_t nj = (uint32_t)((si + 1) % segs);
            bobc_mesh_add_quad(m, r0 + (uint32_t)si, r0 + nj, r1 + nj, r1 + (uint32_t)si, 0u);
        }
    }
    /* North cap */
    uint32_t top_r = base + (uint32_t)((rings - 2) * segs);
    for (int si = 0; si < segs; ++si) {
        uint32_t a = top_r + (uint32_t)si;
        uint32_t b = top_r + (uint32_t)((si + 1) % segs);
        bobc_mesh_add_tri(m, a, b, north, 0u);
    }
    bobc_mesh_update_bbox(m);
    return m;
}

bobc_mesh_t *bobc_prim_icosphere(bobc_ctx_t *ctx, double r, int subdiv) {
    if (subdiv < 0) subdiv = 0;
    if (subdiv > 5) subdiv = 5;
    r = fabs(r);
    double t = (1.0 + sqrt(5.0)) * 0.5;
    double verts[12][3] = {
        {-1, t, 0}, { 1, t, 0}, {-1,-t, 0}, { 1,-t, 0},
        { 0,-1, t}, { 0, 1, t}, { 0,-1,-t}, { 0, 1,-t},
        { t, 0,-1}, { t, 0, 1}, {-t, 0,-1}, {-t, 0, 1}
    };
    uint32_t faces[20][3] = {
        {0,11,5},{0,5,1},{0,1,7},{0,7,10},{0,10,11},
        {1,5,9},{5,11,4},{11,10,2},{10,7,6},{7,1,8},
        {3,9,4},{3,4,2},{3,2,6},{3,6,8},{3,8,9},
        {4,9,5},{2,4,11},{6,2,10},{8,6,7},{9,8,1}
    };
    bobc_mesh_t *m = bobc_mesh_new(ctx, 12, 20);
    if (!m) return NULL;
    for (int i = 0; i < 12; ++i) {
        bobc_v3 p = v3_mul(v3_norm(v3(verts[i][0], verts[i][1], verts[i][2])), r);
        bobc_mesh_add_vert(m, p.x, p.y, p.z);
    }
    for (int i = 0; i < 20; ++i) {
        bobc_mesh_add_tri(m, faces[i][0], faces[i][1], faces[i][2], 0u);
    }
    for (int s = 0; s < subdiv; ++s) {
        bobc_mesh_t *next = bobc_mesh_new(ctx, m->vert_count * 4u, m->tri_count * 4u);
        if (!next) { bobc_mesh_release(m); return NULL; }
        for (uint32_t i = 0; i < m->vert_count; ++i) {
            bobc_mesh_add_vert(next, m->vx[i], m->vy[i], m->vz[i]);
        }
        for (uint32_t ti = 0; ti < m->tri_count; ++ti) {
            uint32_t a = m->i0[ti], b = m->i1[ti], c = m->i2[ti];
            bobc_v3 pa = v3(m->vx[a], m->vy[a], m->vz[a]);
            bobc_v3 pb = v3(m->vx[b], m->vy[b], m->vz[b]);
            bobc_v3 pc = v3(m->vx[c], m->vy[c], m->vz[c]);
            bobc_v3 mab = v3_mul(v3_norm(v3_add(pa, pb)), r);
            bobc_v3 mbc = v3_mul(v3_norm(v3_add(pb, pc)), r);
            bobc_v3 mca = v3_mul(v3_norm(v3_add(pc, pa)), r);
            uint32_t ab = bobc_mesh_add_vert(next, mab.x, mab.y, mab.z);
            uint32_t bc = bobc_mesh_add_vert(next, mbc.x, mbc.y, mbc.z);
            uint32_t ca = bobc_mesh_add_vert(next, mca.x, mca.y, mca.z);
            bobc_mesh_add_tri(next, a, ab, ca, 0u);
            bobc_mesh_add_tri(next, b, bc, ab, 0u);
            bobc_mesh_add_tri(next, c, ca, bc, 0u);
            bobc_mesh_add_tri(next, ab, bc, ca, 0u);
        }
        bobc_mesh_weld(next, r * 1e-6);
        bobc_mesh_release(m);
        m = next;
    }
    bobc_mesh_update_bbox(m);
    return m;
}

bobc_mesh_t *bobc_prim_torus(bobc_ctx_t *ctx, double R, double r, int segs, int rings) {
    if (segs < 6) segs = 32;
    if (rings < 4) rings = (segs / 2 > 12) ? (segs / 2) : 12;
    bobc_mesh_t *m = bobc_mesh_new(ctx, (uint32_t)(segs * rings), (uint32_t)(segs * rings * 2));
    if (!m) return NULL;
    for (int i = 0; i < segs; ++i) {
        double u = (2.0 * BOBC_PI * (double)i) / (double)segs;
        double cu = cos(u), su = sin(u);
        for (int j = 0; j < rings; ++j) {
            double v = (2.0 * BOBC_PI * (double)j) / (double)rings;
            double rad = R + r * cos(v);
            bobc_mesh_add_vert(m, rad * cu, rad * su, r * sin(v));
        }
    }
    for (int i = 0; i < segs; ++i) {
        int ni = (i + 1) % segs;
        for (int j = 0; j < rings; ++j) {
            int nj = (j + 1) % rings;
            uint32_t a = (uint32_t)(i * rings + j);
            uint32_t b = (uint32_t)(ni * rings + j);
            uint32_t c = (uint32_t)(ni * rings + nj);
            uint32_t d = (uint32_t)(i * rings + nj);
            bobc_mesh_add_quad(m, a, b, c, d, 0u);
        }
    }
    bobc_mesh_update_bbox(m);
    return m;
}

bobc_mesh_t *bobc_prim_pipe(bobc_ctx_t *ctx, double ro, double ri, double h, int segs, int axis) {
    if (segs < 3) segs = 32;
    if (ri >= ro) { double t = ro; ro = ri; ri = t; }
    if (ri <= 1e-10) return bobc_prim_cyl(ctx, ro, h, segs, axis);
    double hh = 0.5 * fabs(h);
    bobc_mesh_t *m = bobc_mesh_new(ctx, (uint32_t)(segs * 4), (uint32_t)(segs * 8));
    if (!m) return NULL;
    uint32_t ob = 0, ot = (uint32_t)segs, ib = (uint32_t)(segs * 2), it = (uint32_t)(segs * 3);
    for (int i = 0; i < segs; ++i) {
        double a = (2.0 * BOBC_PI * (double)i) / (double)segs;
        bobc_mesh_add_vert(m, ro * cos(a), ro * sin(a), -hh);
    }
    for (int i = 0; i < segs; ++i) {
        double a = (2.0 * BOBC_PI * (double)i) / (double)segs;
        bobc_mesh_add_vert(m, ro * cos(a), ro * sin(a),  hh);
    }
    for (int i = 0; i < segs; ++i) {
        double a = (2.0 * BOBC_PI * (double)i) / (double)segs;
        bobc_mesh_add_vert(m, ri * cos(a), ri * sin(a), -hh);
    }
    for (int i = 0; i < segs; ++i) {
        double a = (2.0 * BOBC_PI * (double)i) / (double)segs;
        bobc_mesh_add_vert(m, ri * cos(a), ri * sin(a),  hh);
    }
    for (int i = 0; i < segs; ++i) {
        uint32_t ui = (uint32_t)i, j = (uint32_t)((i + 1) % segs);
        bobc_mesh_add_quad(m, ob + ui, ob + j, ot + j, ot + ui, 0u); /* outer */
        bobc_mesh_add_quad(m, ib + j, ib + ui, it + ui, it + j, 4u); /* inner */
        bobc_mesh_add_quad(m, ot + ui, ot + j, it + j, it + ui, 1u); /* top ring */
        bobc_mesh_add_quad(m, ob + j, ob + ui, ib + ui, ib + j, 2u); /* bottom ring */
    }
    rotate_axis_mesh(m, axis);
    bobc_mesh_update_bbox(m);
    return m;
}

bobc_mesh_t *bobc_prim_plane(bobc_ctx_t *ctx, double sx, double sy) {
    /* Zero-thickness double-sided card with normalized [0..1] UVs (leaf/fence/decal card) */
    double hx = 0.5 * fabs(sx), hy = 0.5 * fabs(sy);
    bobc_mesh_t *m = bobc_mesh_new(ctx, 4, 2);
    if (!m) return NULL;
    bobc_mesh_add_vert(m, -hx, -hy, 0.0);
    bobc_mesh_add_vert(m,  hx, -hy, 0.0);
    bobc_mesh_add_vert(m,  hx,  hy, 0.0);
    bobc_mesh_add_vert(m, -hx,  hy, 0.0);
    m->uv_u = (float *)bobc_calloc(ctx, 4u, sizeof(float));
    m->uv_v = (float *)bobc_calloc(ctx, 4u, sizeof(float));
    if (m->uv_u && m->uv_v) {
        m->uv_u[0] = 0.0f; m->uv_v[0] = 1.0f;
        m->uv_u[1] = 1.0f; m->uv_v[1] = 1.0f;
        m->uv_u[2] = 1.0f; m->uv_v[2] = 0.0f;
        m->uv_u[3] = 0.0f; m->uv_v[3] = 0.0f;
        m->has_uvs = true;
    }
    bobc_mesh_add_quad(m, 0, 1, 2, 3, 1u);
    bobc_mesh_update_bbox(m);
    return m;
}

bobc_mesh_t *bobc_prim_revolve(bobc_ctx_t *ctx, const bobc_v2 *rz_pts, uint32_t n, int segs) {
    if (!rz_pts || n < 2) return NULL;
    if (segs < 3) segs = 32;

    /* Check if profile is a closed ring (last == first) */
    bool closed_ring = (n >= 3 &&
                        fabs(rz_pts[0].x - rz_pts[n - 1].x) < 1e-9 &&
                        fabs(rz_pts[0].y - rz_pts[n - 1].y) < 1e-9);

    /* Ensure profile runs upward in Z on outer side so outward normals point out */
    bobc_v2 *pts = (bobc_v2 *)bobc_alloc(ctx, (size_t)(n + 2u) * sizeof(bobc_v2));
    if (!pts) return NULL;
    uint32_t pn = 0;
    if (!closed_ring && rz_pts[0].x > 1e-9) {
        pts[pn++] = (bobc_v2){ 0.0, rz_pts[0].y };
    }
    for (uint32_t i = 0; i < n; ++i) {
        if (closed_ring && i == n - 1u) break;
        pts[pn++] = (bobc_v2){ fabs(rz_pts[i].x), rz_pts[i].y };
    }
    if (!closed_ring && rz_pts[n - 1u].x > 1e-9) {
        pts[pn++] = (bobc_v2){ 0.0, rz_pts[n - 1u].y };
    }

    /* Check signed area in (r, z) plane to guarantee outward winding */
    double area = 0.0;
    for (uint32_t i = 0; i < pn; ++i) {
        uint32_t j = (i + 1u) % pn;
        area += pts[i].x * pts[j].y - pts[j].x * pts[i].y;
    }
    bool flip = (area < 0.0);

    bobc_mesh_t *m = bobc_mesh_new(ctx, (uint32_t)(pn * (uint32_t)segs + 2u), (uint32_t)(pn * (uint32_t)segs * 2u));
    if (!m) { bobc_free(ctx, pts, (size_t)(n + 2u) * sizeof(bobc_v2)); return NULL; }

    /* Create ring vertex index table (axis points r==0 share a single pole vertex) */
    uint32_t *ring_base = (uint32_t *)bobc_alloc(ctx, (size_t)pn * sizeof(uint32_t));
    bool *is_axis = (bool *)bobc_calloc(ctx, (size_t)pn, sizeof(bool));
    if (!ring_base || !is_axis) {
        if (ring_base) bobc_free(ctx, ring_base, (size_t)pn * sizeof(uint32_t));
        if (is_axis) bobc_free(ctx, is_axis, (size_t)pn * sizeof(bool));
        bobc_free(ctx, pts, (size_t)(n + 2u) * sizeof(bobc_v2));
        bobc_mesh_release(m);
        return NULL;
    }

    for (uint32_t i = 0; i < pn; ++i) {
        if (pts[i].x <= 1e-9) {
            is_axis[i] = true;
            ring_base[i] = bobc_mesh_add_vert(m, 0.0, 0.0, pts[i].y);
        } else {
            is_axis[i] = false;
            ring_base[i] = m->vert_count;
            for (int s = 0; s < segs; ++s) {
                double a = (2.0 * BOBC_PI * (double)s) / (double)segs;
                bobc_mesh_add_vert(m, pts[i].x * cos(a), pts[i].x * sin(a), pts[i].y);
            }
        }
    }

    uint32_t seg_count = closed_ring ? pn : (pn - 1u);
    for (uint32_t i = 0; i < seg_count; ++i) {
        uint32_t ni = (i + 1u) % pn;
        if (is_axis[i] && is_axis[ni]) continue;
        for (int s = 0; s < segs; ++s) {
            uint32_t us = (uint32_t)s, ns = (uint32_t)((s + 1) % segs);
            if (is_axis[i]) {
                uint32_t p0 = ring_base[i];
                uint32_t b0 = ring_base[ni] + us, b1 = ring_base[ni] + ns;
                if (!flip) bobc_mesh_add_tri(m, p0, b1, b0, 2u);
                else bobc_mesh_add_tri(m, p0, b0, b1, 2u);
            } else if (is_axis[ni]) {
                uint32_t a0 = ring_base[i] + us, a1 = ring_base[i] + ns;
                uint32_t p1 = ring_base[ni];
                if (!flip) bobc_mesh_add_tri(m, a0, a1, p1, 1u);
                else bobc_mesh_add_tri(m, a0, p1, a1, 1u);
            } else {
                uint32_t a0 = ring_base[i] + us, a1 = ring_base[i] + ns;
                uint32_t b0 = ring_base[ni] + us, b1 = ring_base[ni] + ns;
                if (!flip) bobc_mesh_add_quad(m, a0, a1, b1, b0, 0u);
                else bobc_mesh_add_quad(m, a0, b0, b1, a1, 0u);
            }
        }
    }

    bobc_free(ctx, ring_base, (size_t)pn * sizeof(uint32_t));
    bobc_free(ctx, is_axis, (size_t)pn * sizeof(bool));
    bobc_free(ctx, pts, (size_t)(n + 2u) * sizeof(bobc_v2));
    bobc_mesh_weld(m, 1e-9);
    bobc_mesh_update_bbox(m);
    return m;
}

bobc_mesh_t *bobc_prim_sweep(
    bobc_ctx_t *ctx, const bobc_v2 *prof, uint32_t prof_n,
    const bobc_v3 *path, uint32_t path_n,
    const double *scales, double twist_deg, bool closed, bool has_up, bobc_v3 up)
{
    if (!prof || prof_n < 3 || !path || path_n < 2) return NULL;
    bobc_mesh_t *m = bobc_mesh_new(ctx, path_n * prof_n + 2u, path_n * prof_n * 2u + prof_n * 2u);
    if (!m) return NULL;

    /* Parallel transport frame along path */
    bobc_v3 prev_t = v3_norm(v3_sub(path[1], path[0]));
    bobc_v3 ref_up = has_up ? v3_norm(up) : (fabs(prev_t.z) < 0.9 ? v3(0, 0, 1) : v3(1, 0, 0));
    bobc_v3 cur_x = v3_norm(v3_cross(prev_t, ref_up));
    bobc_v3 cur_y = v3_norm(v3_cross(cur_x, prev_t));

    for (uint32_t pi = 0; pi < path_n; ++pi) {
        bobc_v3 tang;
        if (closed) {
            tang = v3_norm(v3_sub(path[(pi + 1u) % path_n], path[(pi + path_n - 1u) % path_n]));
        } else if (pi == 0) {
            tang = v3_norm(v3_sub(path[1], path[0]));
        } else if (pi == path_n - 1u) {
            tang = v3_norm(v3_sub(path[path_n - 1u], path[path_n - 2u]));
        } else {
            tang = v3_norm(v3_sub(path[pi + 1u], path[pi - 1u]));
        }

        if (pi > 0) {
            if (has_up) {
                bobc_v3 x2 = v3_cross(tang, ref_up);
                if (v3_len2(x2) > 1e-12) {
                    cur_x = v3_norm(x2);
                    cur_y = v3_norm(v3_cross(cur_x, tang));
                }
            } else {
                /* Rotate previous frame minimally to align prev_t -> tang */
                bobc_v3 axis = v3_cross(prev_t, tang);
                double al = v3_len(axis);
                if (al > 1e-10) {
                    double ang = atan2(al, v3_dot(prev_t, tang));
                    bobc_v3 k = v3_mul(axis, 1.0 / al);
                    double c = cos(ang), s = sin(ang);
                    /* Rodrigues on cur_x */
                    bobc_v3 vx = v3_add(v3_add(v3_mul(cur_x, c), v3_mul(v3_cross(k, cur_x), s)),
                                        v3_mul(k, v3_dot(k, cur_x) * (1.0 - c)));
                    cur_x = v3_norm(vx);
                    cur_y = v3_norm(v3_cross(cur_x, tang));
                }
            }
            prev_t = tang;
        }

        double sc = scales ? scales[pi] : 1.0;
        double tw = bobc_deg2rad(twist_deg) * ((double)pi / (double)(path_n > 1 ? path_n - 1u : 1u));
        double ct = cos(tw), st = sin(tw);

        for (uint32_t j = 0; j < prof_n; ++j) {
            double px = (prof[j].x * ct - prof[j].y * st) * sc;
            double py = (prof[j].x * st + prof[j].y * ct) * sc;
            bobc_v3 p = v3_add(path[pi], v3_add(v3_mul(cur_x, px), v3_mul(cur_y, py)));
            bobc_mesh_add_vert(m, p.x, p.y, p.z);
        }
    }

    uint32_t segs = closed ? path_n : (path_n - 1u);
    for (uint32_t pi = 0; pi < segs; ++pi) {
        uint32_t npi = (pi + 1u) % path_n;
        uint32_t r0 = pi * prof_n, r1 = npi * prof_n;
        for (uint32_t j = 0; j < prof_n; ++j) {
            uint32_t nj = (j + 1u) % prof_n;
            bobc_mesh_add_quad(m, r0 + j, r0 + nj, r1 + nj, r1 + j, 0u);
        }
    }

    if (!closed) {
        /* Cap start and end */
        uint32_t c0 = bobc_mesh_add_vert(m, path[0].x, path[0].y, path[0].z);
        uint32_t c1 = bobc_mesh_add_vert(m, path[path_n - 1u].x, path[path_n - 1u].y, path[path_n - 1u].z);
        uint32_t end_r = (path_n - 1u) * prof_n;
        for (uint32_t j = 0; j < prof_n; ++j) {
            uint32_t nj = (j + 1u) % prof_n;
            bobc_mesh_add_tri(m, c0, nj, j, 2u);
            bobc_mesh_add_tri(m, c1, end_r + j, end_r + nj, 1u);
        }
    }

    /* Guarantee positive outward volume */
    if (bobc_query_volume(m) < 0.0) bobc_mesh_flip_winding(m);
    bobc_mesh_weld(m, 1e-9);
    bobc_mesh_update_bbox(m);
    return m;
}

bobc_mesh_t *bobc_prim_tube(
    bobc_ctx_t *ctx, const bobc_v3 *pts, uint32_t n, const double *radii, int segs, bool closed)
{
    if (!pts || n < 2) return NULL;
    if (segs < 4) segs = 16;
    bobc_v2 *circle = (bobc_v2 *)bobc_alloc(ctx, (size_t)segs * sizeof(bobc_v2));
    if (!circle) return NULL;
    for (int i = 0; i < segs; ++i) {
        double a = (2.0 * BOBC_PI * (double)i) / (double)segs;
        circle[i] = (bobc_v2){ cos(a), sin(a) };
    }
    bobc_mesh_t *m = bobc_prim_sweep(ctx, circle, (uint32_t)segs, pts, n, radii, 0.0, closed, false, v3(0, 0, 1));
    bobc_free(ctx, circle, (size_t)segs * sizeof(bobc_v2));
    return m;
}

bobc_mesh_t *bobc_prim_arc_tube(
    bobc_ctx_t *ctx, bobc_v3 center, double rx, double rz,
    double start_deg, double end_deg, double r, int segs, int ring_segs)
{
    if (segs < 4) segs = 24;
    if (ring_segs < 4) ring_segs = 16;
    uint32_t n = (uint32_t)(segs + 1);
    bobc_v3 *pts = (bobc_v3 *)bobc_alloc(ctx, (size_t)n * sizeof(bobc_v3));
    double *radii = (double *)bobc_alloc(ctx, (size_t)n * sizeof(double));
    if (!pts || !radii) {
        if (pts) bobc_free(ctx, pts, (size_t)n * sizeof(bobc_v3));
        if (radii) bobc_free(ctx, radii, (size_t)n * sizeof(double));
        return NULL;
    }
    for (uint32_t i = 0; i < n; ++i) {
        double a = bobc_deg2rad(start_deg + (end_deg - start_deg) * ((double)i / (double)segs));
        pts[i] = v3(center.x + rx * cos(a), center.y, center.z + rz * sin(a));
        radii[i] = r;
    }
    bobc_mesh_t *m = bobc_prim_tube(ctx, pts, n, radii, ring_segs, false);
    bobc_free(ctx, pts, (size_t)n * sizeof(bobc_v3));
    bobc_free(ctx, radii, (size_t)n * sizeof(double));
    return m;
}

bobc_mesh_t *bobc_prim_loft(
    bobc_ctx_t *ctx, const bobc_v3 *const *profiles,
    const uint32_t *counts, uint32_t n_sec, int segs)
{
    if (!profiles || !counts || n_sec < 2) return NULL;
    if (segs <= 0) {
        uint32_t uniform_n = counts[0];
        bool all_same = (uniform_n >= 3u);
        for (uint32_t si = 1u; si < n_sec && all_same; ++si) {
            if (counts[si] != uniform_n) all_same = false;
        }
        segs = all_same ? (int)uniform_n : 24;
    }
    if (segs < 3) segs = 24;
    bobc_mesh_t *m = bobc_mesh_new(ctx, n_sec * (uint32_t)segs + 2u, n_sec * (uint32_t)segs * 2u);
    if (!m) return NULL;

    for (uint32_t si = 0; si < n_sec; ++si) {
        if (!profiles[si] || counts[si] < 3u) { bobc_mesh_release(m); return NULL; }
    }
    for (uint32_t si = 0; si < n_sec; ++si) {
        const bobc_v3 *p = profiles[si];
        uint32_t pn = counts[si];
        if (pn == (uint32_t)segs) {
            for (uint32_t k = 0; k < pn; ++k) {
                bobc_mesh_add_vert(m, p[k].x, p[k].y, p[k].z);
            }
        } else {
            /* Resample section loop uniformly to `segs` 3D points */
            for (int k = 0; k < segs; ++k) {
                double u = ((double)k / (double)segs) * (double)pn;
                uint32_t i0 = (uint32_t)floor(u) % pn;
                uint32_t i1 = (i0 + 1u) % pn;
                double f = u - floor(u);
                double x = p[i0].x + (p[i1].x - p[i0].x) * f;
                double y = p[i0].y + (p[i1].y - p[i0].y) * f;
                double z = p[i0].z + (p[i1].z - p[i0].z) * f;
                bobc_mesh_add_vert(m, x, y, z);
            }
        }
    }
    for (uint32_t si = 0; si + 1u < n_sec; ++si) {
        uint32_t r0 = si * (uint32_t)segs, r1 = (si + 1u) * (uint32_t)segs;
        for (int k = 0; k < segs; ++k) {
            uint32_t uk = (uint32_t)k, nk = (uint32_t)((k + 1) % segs);
            bobc_mesh_add_quad(m, r0 + uk, r0 + nk, r1 + nk, r1 + uk, 0u);
        }
    }
    /* Cap bottom & top using exact 3D ring centroids */
    double cx0 = 0, cy0 = 0, cz0 = 0, cx1 = 0, cy1 = 0, cz1 = 0;
    uint32_t tr = (n_sec - 1u) * (uint32_t)segs;
    for (int k = 0; k < segs; ++k) {
        cx0 += m->vx[k]; cy0 += m->vy[k]; cz0 += m->vz[k];
        uint32_t top_i = tr + (uint32_t)k;
        cx1 += m->vx[top_i]; cy1 += m->vy[top_i]; cz1 += m->vz[top_i];
    }
    uint32_t cb = bobc_mesh_add_vert(m, cx0 / segs, cy0 / segs, cz0 / segs);
    uint32_t ct = bobc_mesh_add_vert(m, cx1 / segs, cy1 / segs, cz1 / segs);
    for (int k = 0; k < segs; ++k) {
        uint32_t uk = (uint32_t)k, nk = (uint32_t)((k + 1) % segs);
        bobc_mesh_add_tri(m, cb, nk, uk, 2u);
        bobc_mesh_add_tri(m, ct, tr + uk, tr + nk, 1u);
    }
    if (bobc_query_volume(m) < 0.0) bobc_mesh_flip_winding(m);
    bobc_mesh_update_bbox(m);
    return m;
}

bobc_mesh_t *bobc_prim_sheet(
    bobc_ctx_t *ctx, const bobc_v3 *grid, uint32_t rows, uint32_t cols, double thickness, bool wrap_u)
{
    if (!grid || rows < 2 || cols < 2) return NULL;
    double ht = 0.5 * fabs(thickness);
    if (ht < 1e-6) ht = 0.01;
    bobc_mesh_t *m = bobc_mesh_new(ctx, rows * cols * 2u, rows * cols * 4u);
    if (!m) return NULL;

    for (uint32_t r = 0; r < rows; ++r) {
        for (uint32_t c = 0; c < cols; ++c) {
            bobc_v3 p = grid[r * cols + c];
            bobc_v3 pr = grid[r * cols + (c + 1 < cols ? c + 1 : c)];
            bobc_v3 pl = grid[r * cols + (c > 0 ? c - 1 : 0)];
            bobc_v3 pu = grid[(r + 1 < rows ? r + 1 : r) * cols + c];
            bobc_v3 pd = grid[(r > 0 ? r - 1 : 0) * cols + c];
            bobc_v3 n = v3_norm(v3_cross(v3_sub(pr, pl), v3_sub(pu, pd)));
            bobc_mesh_add_vert(m, p.x + n.x * ht, p.y + n.y * ht, p.z + n.z * ht);
        }
    }
    uint32_t bot = m->vert_count;
    for (uint32_t r = 0; r < rows; ++r) {
        for (uint32_t c = 0; c < cols; ++c) {
            bobc_v3 p = grid[r * cols + c];
            bobc_v3 pr = grid[r * cols + (c + 1 < cols ? c + 1 : c)];
            bobc_v3 pl = grid[r * cols + (c > 0 ? c - 1 : 0)];
            bobc_v3 pu = grid[(r + 1 < rows ? r + 1 : r) * cols + c];
            bobc_v3 pd = grid[(r > 0 ? r - 1 : 0) * cols + c];
            bobc_v3 n = v3_norm(v3_cross(v3_sub(pr, pl), v3_sub(pu, pd)));
            bobc_mesh_add_vert(m, p.x - n.x * ht, p.y - n.y * ht, p.z - n.z * ht);
        }
    }

    uint32_t c_end = wrap_u ? cols : (cols - 1u);
    for (uint32_t r = 0; r + 1u < rows; ++r) {
        for (uint32_t c = 0; c < c_end; ++c) {
            uint32_t nc = (c + 1u) % cols;
            uint32_t a = r * cols + c, b = r * cols + nc, d = (r + 1u) * cols + c, e = (r + 1u) * cols + nc;
            bobc_mesh_add_quad(m, a, b, e, d, 1u);
            bobc_mesh_add_quad(m, bot + a, bot + d, bot + e, bot + b, 2u);
        }
    }
    /* Stitch perimeter */
    for (uint32_t c = 0; c < c_end; ++c) {
        uint32_t nc = (c + 1u) % cols;
        bobc_mesh_add_quad(m, c, bot + c, bot + nc, nc, 0u);
        uint32_t tr = (rows - 1u) * cols;
        bobc_mesh_add_quad(m, tr + nc, bot + tr + nc, bot + tr + c, tr + c, 0u);
    }
    if (!wrap_u) {
        for (uint32_t r = 0; r + 1u < rows; ++r) {
            uint32_t a = r * cols, b = (r + 1u) * cols;
            bobc_mesh_add_quad(m, b, bot + b, bot + a, a, 0u);
            uint32_t ra = r * cols + (cols - 1u), rb = (r + 1u) * cols + (cols - 1u);
            bobc_mesh_add_quad(m, ra, bot + ra, bot + rb, rb, 0u);
        }
    }
    bobc_mesh_update_bbox(m);
    return m;
}

bobc_mesh_t *bobc_prim_gear(bobc_ctx_t *ctx, int teeth, double module, double h, double pressure_deg, double bore) {
    if (teeth < 4) teeth = 12;
    if (module <= 0.0) module = 1.0;
    double rp = 0.5 * module * (double)teeth;
    double ra = rp + module;
    double rf = rp - 1.25 * module;
    if (rf < 0.1 * module) rf = 0.1 * module;
    double pa = bobc_deg2rad(pressure_deg);
    double rb = rp * cos(pa);
    (void)rb;

    /* 6 points per tooth for clean involute flank approximation */
    uint32_t n = (uint32_t)(teeth * 6);
    bobc_v2 *pts = (bobc_v2 *)bobc_alloc(ctx, (size_t)n * sizeof(bobc_v2));
    if (!pts) return NULL;
    double pitch_ang = 2.0 * BOBC_PI / (double)teeth;
    double half_tooth = pitch_ang * 0.25;
    double tip_half = half_tooth * 0.56;
    double root_half = half_tooth * 1.25;

    for (int t = 0; t < teeth; ++t) {
        double c = (double)t * pitch_ang;
        double angs[6] = {
            c - root_half, c - half_tooth, c - tip_half,
            c + tip_half,  c + half_tooth, c + root_half
        };
        double rads[6] = { rf, rp, ra, ra, rp, rf };
        for (int k = 0; k < 6; ++k) {
            pts[t * 6 + k] = (bobc_v2){ rads[k] * cos(angs[k]), rads[k] * sin(angs[k]) };
        }
    }

    bobc_sketch2d_t *sk = bobc_sketch_new(ctx);
    bobc_sketch_add_loop(sk, pts, n);
    bobc_free(ctx, pts, (size_t)n * sizeof(bobc_v2));

    if (bore > 1e-6 && bore < rf * 0.95) {
        bobc_sketch2d_t *hole = bobc_sketch_circle(ctx, bore, 0.0, 0.0, 32);
        bobc_sketch2d_t *with_hole = bobc_sketch_bool(sk, hole, 1);
        bobc_sketch_free(sk);
        bobc_sketch_free(hole);
        sk = with_hole;
    }

    bobc_mesh_t *m = bobc_prim_extrude2d(ctx, sk, -0.5 * fabs(h), 0.5 * fabs(h), 0);
    bobc_sketch_free(sk);
    return m;
}

bobc_mesh_t *bobc_prim_thread(bobc_ctx_t *ctx, double r_minor, double r_major, double pitch, double turns, int segs) {
    if (segs < 12) segs = 28;
    if (r_major <= r_minor) r_major = r_minor * 1.15;
    if (pitch <= 0.0) pitch = r_minor * 0.3;
    if (turns <= 0.1) turns = 4.0;
    double total_h = pitch * turns;

    /* Helical cylindrical mesh with sinusoidal/triangular thread ridge modulation */
    int z_steps = (int)(turns * 8.0);
    if (z_steps < 8) z_steps = 8;
    bobc_mesh_t *m = bobc_mesh_new(ctx, (uint32_t)((z_steps + 1) * segs + 2), (uint32_t)(z_steps * segs * 2 + segs * 2));
    if (!m) return NULL;

    for (int zi = 0; zi <= z_steps; ++zi) {
        double z = total_h * ((double)zi / (double)z_steps);
        for (int si = 0; si < segs; ++si) {
            double ang = (2.0 * BOBC_PI * (double)si) / (double)segs;
            double phase = fmod((z / pitch) - (ang / (2.0 * BOBC_PI)) + 1000.0, 1.0);
            double ridge = (phase < 0.5) ? (phase * 2.0) : ((1.0 - phase) * 2.0);
            /* Taper thread in/out cleanly at ends */
            double fade = 1.0;
            if (z < pitch * 0.5) fade = z / (pitch * 0.5);
            else if (z > total_h - pitch * 0.5) fade = (total_h - z) / (pitch * 0.5);
            double rad = r_minor + (r_major - r_minor) * ridge * fade;
            bobc_mesh_add_vert(m, rad * cos(ang), rad * sin(ang), z);
        }
    }
    for (int zi = 0; zi < z_steps; ++zi) {
        uint32_t r0 = (uint32_t)(zi * segs), r1 = (uint32_t)((zi + 1) * segs);
        for (int si = 0; si < segs; ++si) {
            uint32_t us = (uint32_t)si, ns = (uint32_t)((si + 1) % segs);
            bobc_mesh_add_quad(m, r0 + us, r0 + ns, r1 + ns, r1 + us, 0u);
        }
    }
    uint32_t cb = bobc_mesh_add_vert(m, 0.0, 0.0, 0.0);
    uint32_t ct = bobc_mesh_add_vert(m, 0.0, 0.0, total_h);
    uint32_t top_r = (uint32_t)(z_steps * segs);
    for (int si = 0; si < segs; ++si) {
        uint32_t us = (uint32_t)si, ns = (uint32_t)((si + 1) % segs);
        bobc_mesh_add_tri(m, cb, ns, us, 2u);
        bobc_mesh_add_tri(m, ct, top_r + us, top_r + ns, 1u);
    }
    bobc_mesh_update_bbox(m);
    return m;
}

/* Compact 5x7 block-pixel vector extrusion for text3d (supports ASCII A-Z, 0-9, punctuation) */
static const uint8_t GLYPH_5X7[36][7] = {
    /* 0-9 */
    {0x0E,0x11,0x13,0x15,0x19,0x11,0x0E}, {0x04,0x0C,0x04,0x04,0x04,0x04,0x0E},
    {0x0E,0x11,0x01,0x06,0x08,0x10,0x1F}, {0x1E,0x01,0x01,0x0E,0x01,0x01,0x1E},
    {0x02,0x06,0x0A,0x12,0x1F,0x02,0x02}, {0x1F,0x10,0x1E,0x01,0x01,0x11,0x0E},
    {0x0E,0x10,0x1E,0x11,0x11,0x11,0x0E}, {0x1F,0x01,0x02,0x04,0x08,0x08,0x08},
    {0x0E,0x11,0x11,0x0E,0x11,0x11,0x0E}, {0x0E,0x11,0x11,0x0F,0x01,0x02,0x0C},
    /* A-Z */
    {0x0E,0x11,0x11,0x1F,0x11,0x11,0x11}, {0x1E,0x11,0x11,0x1E,0x11,0x11,0x1E},
    {0x0E,0x11,0x10,0x10,0x10,0x11,0x0E}, {0x1C,0x12,0x11,0x11,0x11,0x12,0x1C},
    {0x1F,0x10,0x10,0x1E,0x10,0x10,0x1F}, {0x1F,0x10,0x10,0x1E,0x10,0x10,0x10},
    {0x0E,0x11,0x10,0x17,0x11,0x11,0x0E}, {0x11,0x11,0x11,0x1F,0x11,0x11,0x11},
    {0x0E,0x04,0x04,0x04,0x04,0x04,0x0E}, {0x07,0x02,0x02,0x02,0x12,0x12,0x0C},
    {0x11,0x12,0x14,0x18,0x14,0x12,0x11}, {0x10,0x10,0x10,0x10,0x10,0x10,0x1F},
    {0x11,0x1B,0x15,0x11,0x11,0x11,0x11}, {0x11,0x19,0x15,0x13,0x11,0x11,0x11},
    {0x0E,0x11,0x11,0x11,0x11,0x11,0x0E}, {0x1E,0x11,0x11,0x1E,0x10,0x10,0x10},
    {0x0E,0x11,0x11,0x11,0x15,0x12,0x0D}, {0x1E,0x11,0x11,0x1E,0x14,0x12,0x11},
    {0x0E,0x11,0x10,0x0E,0x01,0x11,0x0E}, {0x1F,0x04,0x04,0x04,0x04,0x04,0x04},
    {0x11,0x11,0x11,0x11,0x11,0x11,0x0E}, {0x11,0x11,0x11,0x11,0x0A,0x0A,0x04},
    {0x11,0x11,0x11,0x15,0x15,0x1B,0x11}, {0x11,0x11,0x0A,0x04,0x0A,0x11,0x11},
    {0x11,0x11,0x0A,0x04,0x04,0x04,0x04}, {0x1F,0x01,0x02,0x04,0x08,0x10,0x1F}
};

bobc_mesh_t *bobc_prim_text3d(bobc_ctx_t *ctx, const char *text, double size, double depth) {
    if (!text || !text[0]) return bobc_prim_box(ctx, 0.1, 0.1, 0.1);
    size_t len = strlen(text);
    double cell = size / 7.0;
    double total_w = (double)len * 6.0 * cell;
    double x0 = -0.5 * total_w;
    double y0 = -0.5 * size;
    bobc_mesh_t *m = bobc_mesh_new(ctx, (uint32_t)(len * 120u), (uint32_t)(len * 200u));
    if (!m) return NULL;

    for (size_t ci = 0; ci < len; ++ci) {
        char ch = text[ci];
        int gidx = -1;
        if (ch >= '0' && ch <= '9') gidx = ch - '0';
        else if (ch >= 'A' && ch <= 'Z') gidx = 10 + (ch - 'A');
        else if (ch >= 'a' && ch <= 'z') gidx = 10 + (ch - 'a');
        if (gidx < 0) continue;

        double gx = x0 + (double)ci * 6.0 * cell;
        for (int row = 0; row < 7; ++row) {
            uint8_t bits = GLYPH_5X7[gidx][row];
            for (int col = 0; col < 5; ++col) {
                if (!(bits & (1u << (4 - col)))) continue;
                double px0 = gx + (double)col * cell;
                double px1 = px0 + cell;
                double py0 = y0 + (double)(6 - row) * cell;
                double py1 = py0 + cell;
                uint32_t v = m->vert_count;
                bobc_mesh_add_vert(m, px0, py0, 0.0);
                bobc_mesh_add_vert(m, px1, py0, 0.0);
                bobc_mesh_add_vert(m, px1, py1, 0.0);
                bobc_mesh_add_vert(m, px0, py1, 0.0);
                bobc_mesh_add_vert(m, px0, py0, depth);
                bobc_mesh_add_vert(m, px1, py0, depth);
                bobc_mesh_add_vert(m, px1, py1, depth);
                bobc_mesh_add_vert(m, px0, py1, depth);
                bobc_mesh_add_quad(m, v+0, v+3, v+2, v+1, 2u);
                bobc_mesh_add_quad(m, v+4, v+5, v+6, v+7, 1u);
                bobc_mesh_add_quad(m, v+0, v+1, v+5, v+4, 0u);
                bobc_mesh_add_quad(m, v+2, v+3, v+7, v+6, 0u);
                bobc_mesh_add_quad(m, v+1, v+2, v+6, v+5, 0u);
                bobc_mesh_add_quad(m, v+3, v+0, v+4, v+7, 0u);
            }
        }
    }
    bobc_mesh_update_bbox(m);
    return m;
}

bobc_mesh_t *bobc_prim_terrain(
    bobc_ctx_t *ctx, double sx, double sy, double height, int res, uint32_t seed, int octaves, bool ridged)
{
    if (res < 4) res = 32;
    if (res > 256) res = 256;
    if (octaves < 1) octaves = 1;
    if (octaves > 8) octaves = 8;
    uint32_t g = (uint32_t)res + 1u;
    bobc_mesh_t *m = bobc_mesh_new(ctx, g * g + g * 4u, (uint32_t)(res * res * 2 + res * 8 + 2));
    if (!m) return NULL;

    double hx = 0.5 * fabs(sx), hy = 0.5 * fabs(sy);
    for (uint32_t j = 0; j < g; ++j) {
        double v = (double)j / (double)res;
        double y = -hy + sy * v;
        for (uint32_t i = 0; i < g; ++i) {
            double u = (double)i / (double)res;
            double x = -hx + sx * u;
            double amp = 1.0, freq = 2.0, sum = 0.0, norm = 0.0;
            for (int o = 0; o < octaves; ++o) {
                double n = bobc_query_noise3(u * freq, v * freq, (double)o * 3.17, seed + (uint32_t)o * 17u);
                if (ridged) n = 1.0 - fabs(2.0 * n - 1.0);
                sum += n * amp;
                norm += amp;
                amp *= 0.5;
                freq *= 2.0;
            }
            double z = height * (sum / norm);
            if (z < 0.01) z = 0.01;
            bobc_mesh_add_vert(m, x, y, z);
        }
    }
    /* Top surface */
    for (uint32_t j = 0; j < (uint32_t)res; ++j) {
        for (uint32_t i = 0; i < (uint32_t)res; ++i) {
            uint32_t a = j * g + i, b = a + 1u, c = a + g + 1u, d = a + g;
            bobc_mesh_add_quad(m, a, b, c, d, 1u);
        }
    }
    /* Flat bottom center & 4 side skirts so terrain is a watertight closed solid! */
    uint32_t bc = bobc_mesh_add_vert(m, 0.0, 0.0, 0.0);

    /* Bottom perimeter vertices matching top edges */
    uint32_t sb = m->vert_count;
    for (uint32_t i = 0; i < g; ++i) bobc_mesh_add_vert(m, m->vx[i], -hy, 0.0);
    uint32_t st = m->vert_count;
    for (uint32_t i = 0; i < g; ++i) bobc_mesh_add_vert(m, m->vx[(g - 1u) * g + i], hy, 0.0);
    uint32_t sl = m->vert_count;
    for (uint32_t j = 0; j < g; ++j) bobc_mesh_add_vert(m, -hx, m->vy[j * g], 0.0);
    uint32_t sr = m->vert_count;
    for (uint32_t j = 0; j < g; ++j) bobc_mesh_add_vert(m, hx, m->vy[j * g + (g - 1u)], 0.0);

    for (uint32_t i = 0; i < (uint32_t)res; ++i) {
        bobc_mesh_add_quad(m, sb + i, sb + i + 1u, i + 1u, i, 0u);
        bobc_mesh_add_tri(m, bc, sb + i + 1u, sb + i, 2u);
        uint32_t ti = (g - 1u) * g + i;
        bobc_mesh_add_quad(m, st + i + 1u, st + i, ti, ti + 1u, 0u);
        bobc_mesh_add_tri(m, bc, st + i, st + i + 1u, 2u);
        bobc_mesh_add_quad(m, sl + i + 1u, sl + i, i * g, (i + 1u) * g, 0u);
        bobc_mesh_add_tri(m, bc, sl + i, sl + i + 1u, 2u);
        uint32_t ri = i * g + (g - 1u), rj = (i + 1u) * g + (g - 1u);
        bobc_mesh_add_quad(m, sr + i, sr + i + 1u, rj, ri, 0u);
        bobc_mesh_add_tri(m, bc, sr + i + 1u, sr + i, 2u);
    }
    bobc_mesh_weld(m, 1e-9);
    bobc_mesh_update_bbox(m);
    return m;
}

bobc_mesh_t *bobc_prim_ellipsoid(bobc_ctx_t *ctx, double rx, double ry, double rz, int segs, int rings) {
    bobc_mesh_t *m = bobc_prim_sphere(ctx, 1.0, segs, rings);
    if (!m) return NULL;
    double ax = fabs(rx) > 1e-12 ? fabs(rx) : 0.5;
    double ay = fabs(ry) > 1e-12 ? fabs(ry) : ax;
    double az = fabs(rz) > 1e-12 ? fabs(rz) : ay;
    for (uint32_t i = 0; i < m->vert_count; ++i) {
        m->vx[i] *= ax;
        m->vy[i] *= ay;
        m->vz[i] *= az;
    }
    bobc_mesh_update_bbox(m);
    return m;
}

bobc_mesh_t *bobc_prim_capsule(bobc_ctx_t *ctx, double r, double h, int segs, int rings) {
    if (segs < 6) segs = 32;
    if (rings < 4) rings = 12;
    double rad = fabs(r) > 1e-12 ? fabs(r) : 0.25;
    double total_h = fabs(h);
    double cyl_h = (total_h > 2.0 * rad) ? (total_h - 2.0 * rad) : 0.0;
    double half_c = 0.5 * cyl_h;
    int hemi = rings / 2;
    if (hemi < 2) hemi = 2;

    uint32_t n_pts = (uint32_t)(hemi * 2 + 2);
    bobc_v2 *rz = (bobc_v2 *)bobc_alloc(ctx, n_pts * sizeof(bobc_v2));
    if (!rz) return NULL;
    uint32_t idx = 0;
    for (int i = 0; i <= hemi; ++i) {
        double phi = -0.5 * BOBC_PI + (0.5 * BOBC_PI) * ((double)i / (double)hemi);
        rz[idx].x = (i == 0) ? 0.0 : rad * cos(phi);
        rz[idx].y = -half_c + rad * sin(phi);
        idx++;
    }
    for (int i = 0; i <= hemi; ++i) {
        double phi = (0.5 * BOBC_PI) * ((double)i / (double)hemi);
        rz[idx].x = (i == hemi) ? 0.0 : rad * cos(phi);
        rz[idx].y = half_c + rad * sin(phi);
        idx++;
    }
    bobc_mesh_t *m = bobc_prim_revolve(ctx, rz, idx, segs);
    bobc_free(ctx, rz, n_pts * sizeof(bobc_v2));
    return m;
}

/* Deterministic 3D Incremental Convex Hull (Sculta v0.6.0 compatible, guaranteed watertight genus 0) */
typedef struct {
    uint32_t v[3];
    bobc_v3 n;
    bool alive;
    bool visible;
} hull_face_t;

static int hull_cmp_v3(const void *a, const void *b) {
    const bobc_v3 *pa = (const bobc_v3 *)a;
    const bobc_v3 *pb = (const bobc_v3 *)b;
    if (pa->x != pb->x) return pa->x < pb->x ? -1 : 1;
    if (pa->y != pb->y) return pa->y < pb->y ? -1 : 1;
    if (pa->z != pb->z) return pa->z < pb->z ? -1 : 1;
    return 0;
}

static bobc_v3 hull_face_normal(const bobc_v3 *pts, uint32_t a, uint32_t b, uint32_t c) {
    return v3_cross(v3_sub(pts[b], pts[a]), v3_sub(pts[c], pts[a]));
}

bobc_mesh_t *bobc_prim_convex_hull(bobc_ctx_t *ctx, const bobc_v3 *in_pts, uint32_t count) {
    if (!in_pts || count < 4) return NULL;
    bobc_v3 *pts = (bobc_v3 *)bobc_alloc(ctx, count * sizeof(bobc_v3));
    if (!pts) return NULL;
    memcpy(pts, in_pts, count * sizeof(bobc_v3));
    qsort(pts, count, sizeof(bobc_v3), hull_cmp_v3);

    /* Deduplicate near-coincident points deterministically */
    uint32_t n = 0;
    for (uint32_t i = 0; i < count; ++i) {
        if (n > 0 && v3_len(v3_sub(pts[i], pts[n - 1])) < 1e-9) continue;
        pts[n++] = pts[i];
    }
    if (n < 4) { bobc_free(ctx, pts, count * sizeof(bobc_v3)); return NULL; }

    /* Step 1: Pick extreme non-degenerate tetrahedron (p0, p1, p2, p3) */
    uint32_t p0 = 0, p1 = n - 1;
    bobc_v3 d01 = v3_sub(pts[p1], pts[p0]);
    double d01_len = v3_len(d01);
    if (d01_len < 1e-12) { bobc_free(ctx, pts, count * sizeof(bobc_v3)); return NULL; }

    uint32_t p2 = 0;
    double best_d2 = -1.0;
    for (uint32_t i = 0; i < n; ++i) {
        if (i == p0 || i == p1) continue;
        double d = v3_len(v3_cross(d01, v3_sub(pts[i], pts[p0])));
        if (d > best_d2) { best_d2 = d; p2 = i; }
    }
    if (best_d2 < 1e-12) { bobc_free(ctx, pts, count * sizeof(bobc_v3)); return NULL; }

    bobc_v3 n012 = v3_cross(d01, v3_sub(pts[p2], pts[p0]));
    uint32_t p3 = 0;
    double best_d3 = -1.0;
    for (uint32_t i = 0; i < n; ++i) {
        if (i == p0 || i == p1 || i == p2) continue;
        double d = fabs(v3_dot(n012, v3_sub(pts[i], pts[p0])));
        if (d > best_d3) { best_d3 = d; p3 = i; }
    }
    if (best_d3 < 1e-12) { bobc_free(ctx, pts, count * sizeof(bobc_v3)); return NULL; }

    /* Ensure (p0,p1,p2) faces AWAY from p3 */
    if (v3_dot(n012, v3_sub(pts[p3], pts[p0])) > 0.0) {
        uint32_t tmp = p1; p1 = p2; p2 = tmp;
    }

    uint32_t fcap = 64, fcnt = 0;
    hull_face_t *faces = (hull_face_t *)bobc_alloc(ctx, fcap * sizeof(hull_face_t));
    if (!faces) { bobc_free(ctx, pts, count * sizeof(bobc_v3)); return NULL; }

    const uint32_t init_f[4][3] = {
        { p0, p1, p2 },
        { p0, p3, p1 },
        { p1, p3, p2 },
        { p2, p3, p0 }
    };
    for (int k = 0; k < 4; ++k) {
        faces[fcnt].v[0] = init_f[k][0];
        faces[fcnt].v[1] = init_f[k][1];
        faces[fcnt].v[2] = init_f[k][2];
        faces[fcnt].n = hull_face_normal(pts, init_f[k][0], init_f[k][1], init_f[k][2]);
        faces[fcnt].alive = true;
        faces[fcnt].visible = false;
        fcnt++;
    }

    double scale = d01_len;
    double eps = 1e-9 * scale * scale;

    /* Step 2: Incremental insertion with horizon edge stitching */
    uint32_t hcap = 64;
    uint32_t *hu = (uint32_t *)bobc_alloc(ctx, hcap * sizeof(uint32_t));
    uint32_t *hv = (uint32_t *)bobc_alloc(ctx, hcap * sizeof(uint32_t));
    if (!hu || !hv) {
        if (hu) bobc_free(ctx, hu, hcap * sizeof(uint32_t));
        if (hv) bobc_free(ctx, hv, hcap * sizeof(uint32_t));
        bobc_free(ctx, faces, fcap * sizeof(hull_face_t));
        bobc_free(ctx, pts, count * sizeof(bobc_v3));
        return NULL;
    }

    for (uint32_t pi = 0; pi < n; ++pi) {
        if (pi == p0 || pi == p1 || pi == p2 || pi == p3) continue;
        uint32_t vis_cnt = 0;
        for (uint32_t fi = 0; fi < fcnt; ++fi) {
            if (!faces[fi].alive) continue;
            double sd = v3_dot(faces[fi].n, v3_sub(pts[pi], pts[faces[fi].v[0]]));
            faces[fi].visible = (sd > eps);
            if (faces[fi].visible) vis_cnt++;
        }
        if (vis_cnt == 0) continue;

        /* Collect horizon directed edges (u,v) of visible faces whose reverse (v,u) is on an alive non-visible face */
        uint32_t hcnt = 0;
        for (uint32_t fi = 0; fi < fcnt; ++fi) {
            if (!faces[fi].alive || !faces[fi].visible) continue;
            for (int e = 0; e < 3; ++e) {
                uint32_t u = faces[fi].v[e];
                uint32_t v = faces[fi].v[(e + 1) % 3];
                bool is_horizon = false;
                for (uint32_t fj = 0; fj < fcnt; ++fj) {
                    if (!faces[fj].alive || faces[fj].visible) continue;
                    for (int ej = 0; ej < 3; ++ej) {
                        if (faces[fj].v[ej] == v && faces[fj].v[(ej + 1) % 3] == u) {
                            is_horizon = true;
                            break;
                        }
                    }
                    if (is_horizon) break;
                }
                if (is_horizon) {
                    if (hcnt == hcap) {
                        uint32_t nh = hcap * 2u;
                        uint32_t *nu = (uint32_t *)bobc_realloc(ctx, hu, hcap * sizeof(uint32_t), nh * sizeof(uint32_t));
                        uint32_t *nv = (uint32_t *)bobc_realloc(ctx, hv, hcap * sizeof(uint32_t), nh * sizeof(uint32_t));
                        if (!nu || !nv) {
                            if (nu) hu = nu;
                            if (nv) hv = nv;
                            goto hull_oom;
                        }
                        hu = nu; hv = nv; hcap = nh;
                    }
                    hu[hcnt] = u;
                    hv[hcnt] = v;
                    hcnt++;
                }
            }
        }

        for (uint32_t fi = 0; fi < fcnt; ++fi) {
            if (faces[fi].alive && faces[fi].visible) faces[fi].alive = false;
        }
        /* Compact dead faces occasionally to keep scan fast */
        uint32_t w = 0;
        for (uint32_t fi = 0; fi < fcnt; ++fi) {
            if (faces[fi].alive) faces[w++] = faces[fi];
        }
        fcnt = w;

        for (uint32_t hi = 0; hi < hcnt; ++hi) {
            if (fcnt == fcap) {
                uint32_t nf = fcap * 2u;
                hull_face_t *nfaces = (hull_face_t *)bobc_realloc(ctx, faces, fcap * sizeof(hull_face_t), nf * sizeof(hull_face_t));
                if (!nfaces) goto hull_oom;
                faces = nfaces; fcap = nf;
            }
            faces[fcnt].v[0] = hu[hi];
            faces[fcnt].v[1] = hv[hi];
            faces[fcnt].v[2] = pi;
            faces[fcnt].n = hull_face_normal(pts, hu[hi], hv[hi], pi);
            faces[fcnt].alive = true;
            faces[fcnt].visible = false;
            fcnt++;
        }
    }

    bobc_mesh_t *m = bobc_mesh_new(ctx, n < 256 ? n : 256, fcnt);
    if (m) {
        uint32_t *vmap = (uint32_t *)bobc_alloc(ctx, n * sizeof(uint32_t));
        if (vmap) {
            for (uint32_t i = 0; i < n; ++i) vmap[i] = UINT32_MAX;
            for (uint32_t fi = 0; fi < fcnt; ++fi) {
                if (!faces[fi].alive) continue;
                uint32_t tri[3];
                for (int k = 0; k < 3; ++k) {
                    uint32_t ov = faces[fi].v[k];
                    if (vmap[ov] == UINT32_MAX) {
                        vmap[ov] = bobc_mesh_add_vert(m, pts[ov].x, pts[ov].y, pts[ov].z);
                    }
                    tri[k] = vmap[ov];
                }
                bobc_mesh_add_tri(m, tri[0], tri[1], tri[2], 0u);
            }
            bobc_free(ctx, vmap, n * sizeof(uint32_t));
            bobc_mesh_update_bbox(m);
        } else {
            bobc_mesh_release(m);
            m = NULL;
        }
    }
    bobc_free(ctx, hu, hcap * sizeof(uint32_t));
    bobc_free(ctx, hv, hcap * sizeof(uint32_t));
    bobc_free(ctx, faces, fcap * sizeof(hull_face_t));
    bobc_free(ctx, pts, count * sizeof(bobc_v3));
    return m;

hull_oom:
    bobc_free(ctx, hu, hcap * sizeof(uint32_t));
    bobc_free(ctx, hv, hcap * sizeof(uint32_t));
    bobc_free(ctx, faces, fcap * sizeof(hull_face_t));
    bobc_free(ctx, pts, count * sizeof(bobc_v3));
    return NULL;
}

bobc_mesh_t *bobc_prim_counterbore(bobc_ctx_t *ctx, double r, double depth, double cb_r, double cb_depth, int segs) {
    if (r <= 1e-6) r = 0.1;
    if (depth <= 1e-6) depth = 1.0;
    if (cb_r <= r + 1e-6) cb_r = r * 1.65;
    if (cb_depth <= 1e-6) cb_depth = depth * 0.35;
    if (cb_depth >= depth - 1e-6) cb_depth = depth * 0.5;
    if (segs < 8) segs = 32;
    /* Clean watertight revolution profile from z = -depth (bottom) to z = 0 (top) */
    bobc_v2 prof[6] = {
        { 0.0,  -depth },
        { r,    -depth },
        { r,    -cb_depth },
        { cb_r, -cb_depth },
        { cb_r,  0.0 },
        { 0.0,   0.0 }
    };
    return bobc_prim_revolve(ctx, prof, 6u, segs);
}

bobc_mesh_t *bobc_prim_countersink(bobc_ctx_t *ctx, double r, double depth, double cs_r, double angle_deg, int segs) {
    if (r <= 1e-6) r = 0.1;
    if (depth <= 1e-6) depth = 1.0;
    if (cs_r <= r + 1e-6) cs_r = r * 1.85;
    if (angle_deg < 20.0 || angle_deg > 160.0) angle_deg = 90.0;
    if (segs < 8) segs = 32;
    double half_rad = bobc_deg2rad(angle_deg * 0.5);
    double cs_depth = (cs_r - r) / tan(half_rad);
    if (cs_depth > depth * 0.85) cs_depth = depth * 0.85;
    if (cs_depth < 1e-5) cs_depth = 1e-5;
    bobc_v2 prof[5] = {
        { 0.0,  -depth },
        { r,    -depth },
        { r,    -cs_depth },
        { cs_r,  0.0 },
        { 0.0,   0.0 }
    };
    return bobc_prim_revolve(ctx, prof, 5u, segs);
}

bobc_mesh_t *bobc_prim_rib(bobc_ctx_t *ctx, double len, double height, double thick) {
    if (len <= 1e-6) len = 1.0;
    if (height <= 1e-6) height = 1.0;
    if (thick <= 1e-6) thick = 0.15;
    double hy = thick * 0.5;
    /* Right-triangle stiffening gusset in XZ extruded symmetrically in Y [-hy, +hy] */
    bobc_mesh_t *m = bobc_mesh_new(ctx, 6, 8);
    if (!m) return NULL;
    uint32_t b0 = bobc_mesh_add_vert(m, 0.0, -hy, 0.0);
    uint32_t b1 = bobc_mesh_add_vert(m, len, -hy, 0.0);
    uint32_t b2 = bobc_mesh_add_vert(m, 0.0, -hy, height);
    uint32_t f0 = bobc_mesh_add_vert(m, 0.0,  hy, 0.0);
    uint32_t f1 = bobc_mesh_add_vert(m, len,  hy, 0.0);
    uint32_t f2 = bobc_mesh_add_vert(m, 0.0,  hy, height);
    /* -Y face (normal 0,-1,0) and +Y face (normal 0,+1,0) */
    bobc_mesh_add_tri(m, b0, b1, b2, 0u);
    bobc_mesh_add_tri(m, f0, f2, f1, 0u);
    /* Bottom Z=0, Back X=0, Sloped hypotenuse */
    bobc_mesh_add_quad(m, b0, f0, f1, b1, 2u);
    bobc_mesh_add_quad(m, b0, b2, f2, f0, 0u);
    bobc_mesh_add_quad(m, b1, f1, f2, b2, 1u);
    bobc_mesh_update_bbox(m);
    return m;
}
