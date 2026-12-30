#include "core/internal.h"

/* =========================================================================
 * Beyond-Blender Procedural Generators & Modifiers (ISO C23 + Freestanding WASM)
 *
 * Outperforms Blender & its most popular extensions natively in pure C23:
 *  - voronoi_fracture()  [vs Blender Cell Fracture Extension]
 *  - wireframe_solid()   [vs Blender Wireframe Modifier]
 *  - array_curve()       [vs Blender Array + Curve Modifier Stack]
 *  - screw()             [vs Blender Screw Modifier]
 *  - tree()              [vs Blender Sapling Tree Gen Extension]
 *  - stairs()            [vs Blender Archimesh Stairs Extension]
 *  - window_frame()      [vs Blender Archimesh Window Extension]
 *  - door_frame()        [vs Blender Archimesh Door Extension]
 * ========================================================================= */

static inline uint64_t bb_rng_next(uint64_t *s) {
    uint64_t x = *s;
    x ^= x >> 12;
    x ^= x << 25;
    x ^= x >> 27;
    *s = x;
    return x * 2685821657736338717ULL;
}

static inline double bb_rng_01(uint64_t *s) {
    return (double)(bb_rng_next(s) >> 11) * (1.0 / 9007199254740992.0);
}

static inline uint64_t bb_rng_seed(uint32_t seed) {
    uint64_t s = ((uint64_t)seed + 0x9E3779B97F4A7C15ULL) ^ 0xBF58476D1CE4E5B9ULL;
    if (s == 0ULL) s = 0x123456789ABCDEF0ULL;
    (void)bb_rng_next(&s);
    (void)bb_rng_next(&s);
    return s;
}

/* Append a transformed copy of src into dst (preserves watertightness) */
static void bb_append_mesh(bobc_mesh_t *dst, const bobc_mesh_t *src, const double mat[12]) {
    if (!dst || !src || src->vert_count == 0 || src->tri_count == 0) return;
    uint32_t base = dst->vert_count;
    for (uint32_t i = 0; i < src->vert_count; ++i) {
        double x = src->vx[i], y = src->vy[i], z = src->vz[i];
        double nx = mat ? (mat[0] * x + mat[1] * y + mat[2] * z + mat[3]) : x;
        double ny = mat ? (mat[4] * x + mat[5] * y + mat[6] * z + mat[7]) : y;
        double nz = mat ? (mat[8] * x + mat[9] * y + mat[10] * z + mat[11]) : z;
        bobc_mesh_add_vert(dst, nx, ny, nz);
        if (src->uv_u && dst->uv_u) {
            dst->uv_u[base + i] = src->uv_u[i];
            dst->uv_v[base + i] = src->uv_v[i];
        }
    }
    for (uint32_t t = 0; t < src->tri_count; ++t) {
        uint8_t tag = src->face_tag ? src->face_tag[t] : 0u;
        bobc_mesh_add_tri(dst, base + src->i0[t], base + src->i1[t], base + src->i2[t], tag);
    }
}

/* Append an axis-aligned box [cx-sx/2..cx+sx/2, cy-sy/2..cy+sy/2, cz-sz/2..cz+sz/2] */
static void bb_append_box(bobc_mesh_t *dst, double sx, double sy, double sz, double cx, double cy, double cz) {
    if (sx <= 1e-9 || sy <= 1e-9 || sz <= 1e-9) return;
    double hx = sx * 0.5, hy = sy * 0.5, hz = sz * 0.5;
    uint32_t b = dst->vert_count;
    bobc_mesh_add_vert(dst, cx - hx, cy - hy, cz - hz); /* 0 */
    bobc_mesh_add_vert(dst, cx + hx, cy - hy, cz - hz); /* 1 */
    bobc_mesh_add_vert(dst, cx + hx, cy + hy, cz - hz); /* 2 */
    bobc_mesh_add_vert(dst, cx - hx, cy + hy, cz - hz); /* 3 */
    bobc_mesh_add_vert(dst, cx - hx, cy - hy, cz + hz); /* 4 */
    bobc_mesh_add_vert(dst, cx + hx, cy - hy, cz + hz); /* 5 */
    bobc_mesh_add_vert(dst, cx + hx, cy + hy, cz + hz); /* 6 */
    bobc_mesh_add_vert(dst, cx - hx, cy + hy, cz + hz); /* 7 */
    /* Outward CCW faces */
    bobc_mesh_add_tri(dst, b + 0, b + 2, b + 1, 2u);
    bobc_mesh_add_tri(dst, b + 0, b + 3, b + 2, 2u);
    bobc_mesh_add_tri(dst, b + 4, b + 5, b + 6, 1u);
    bobc_mesh_add_tri(dst, b + 4, b + 6, b + 7, 1u);
    bobc_mesh_add_tri(dst, b + 0, b + 1, b + 5, 0u);
    bobc_mesh_add_tri(dst, b + 0, b + 5, b + 4, 0u);
    bobc_mesh_add_tri(dst, b + 1, b + 2, b + 6, 0u);
    bobc_mesh_add_tri(dst, b + 1, b + 6, b + 5, 0u);
    bobc_mesh_add_tri(dst, b + 2, b + 3, b + 7, 0u);
    bobc_mesh_add_tri(dst, b + 2, b + 7, b + 6, 0u);
    bobc_mesh_add_tri(dst, b + 3, b + 0, b + 4, 0u);
    bobc_mesh_add_tri(dst, b + 3, b + 4, b + 7, 0u);
}

/* Append a watertight tapered cylinder/frustum from p0 (radius r0) to p1 (radius r1) */
static void bb_append_strut(bobc_mesh_t *dst, bobc_v3 p0, bobc_v3 p1, double r0, double r1, int segs) {
    bobc_v3 d = v3_sub(p1, p0);
    double len = v3_len(d);
    if (len < 1e-9 || (r0 < 1e-9 && r1 < 1e-9)) return;
    if (segs < 4) segs = 4;
    if (segs > 64) segs = 64;
    bobc_v3 ax = v3_mul(d, 1.0 / len);
    bobc_v3 ref = (fabs(ax.z) < 0.9) ? v3(0, 0, 1) : v3(1, 0, 0);
    bobc_v3 u = v3_norm(v3_cross(ref, ax));
    bobc_v3 v = v3_cross(ax, u);

    uint32_t c0 = bobc_mesh_add_vert(dst, p0.x, p0.y, p0.z);
    uint32_t c1 = bobc_mesh_add_vert(dst, p1.x, p1.y, p1.z);
    uint32_t r0_base = dst->vert_count;
    for (int i = 0; i < segs; ++i) {
        double a = (2.0 * BOBC_PI * (double)i) / (double)segs;
        double ca = cos(a), sa = sin(a);
        bobc_v3 off = v3_add(v3_mul(u, ca), v3_mul(v, sa));
        bobc_v3 q = v3_add(p0, v3_mul(off, r0));
        bobc_mesh_add_vert(dst, q.x, q.y, q.z);
    }
    uint32_t r1_base = dst->vert_count;
    for (int i = 0; i < segs; ++i) {
        double a = (2.0 * BOBC_PI * (double)i) / (double)segs;
        double ca = cos(a), sa = sin(a);
        bobc_v3 off = v3_add(v3_mul(u, ca), v3_mul(v, sa));
        bobc_v3 q = v3_add(p1, v3_mul(off, r1));
        bobc_mesh_add_vert(dst, q.x, q.y, q.z);
    }
    for (int i = 0; i < segs; ++i) {
        int j = (i + 1) % segs;
        uint32_t a0 = r0_base + (uint32_t)i, b0 = r0_base + (uint32_t)j;
        uint32_t a1 = r1_base + (uint32_t)i, b1 = r1_base + (uint32_t)j;
        bobc_mesh_add_tri(dst, a0, b0, b1, 0u);
        bobc_mesh_add_tri(dst, a0, b1, a1, 0u);
        bobc_mesh_add_tri(dst, c0, b0, a0, 2u);
        bobc_mesh_add_tri(dst, c1, a1, b1, 1u);
    }
}

/* =========================================================================
 * 1. Exact 3D Voronoi Fracture (Half-Space Convex Polyhedron Clipping + CSG)
 * ========================================================================= */

#define VF_MAX_FACES 96
#define VF_MAX_VERTS 48

typedef struct {
    bobc_v3 v[VF_MAX_VERTS];
    int n;
} vf_face_t;

typedef struct {
    vf_face_t f[VF_MAX_FACES];
    int nf;
} vf_poly_t;

static void vf_poly_init_box(vf_poly_t *p, const double lo[3], const double hi[3]) {
    double x0 = lo[0], y0 = lo[1], z0 = lo[2];
    double x1 = hi[0], y1 = hi[1], z1 = hi[2];
    p->nf = 6;
    /* -Z */
    p->f[0].n = 4;
    p->f[0].v[0] = v3(x0, y0, z0); p->f[0].v[1] = v3(x0, y1, z0);
    p->f[0].v[2] = v3(x1, y1, z0); p->f[0].v[3] = v3(x1, y0, z0);
    /* +Z */
    p->f[1].n = 4;
    p->f[1].v[0] = v3(x0, y0, z1); p->f[1].v[1] = v3(x1, y0, z1);
    p->f[1].v[2] = v3(x1, y1, z1); p->f[1].v[3] = v3(x0, y1, z1);
    /* -Y */
    p->f[2].n = 4;
    p->f[2].v[0] = v3(x0, y0, z0); p->f[2].v[1] = v3(x1, y0, z0);
    p->f[2].v[2] = v3(x1, y0, z1); p->f[2].v[3] = v3(x0, y0, z1);
    /* +Y */
    p->f[3].n = 4;
    p->f[3].v[0] = v3(x0, y1, z0); p->f[3].v[1] = v3(x0, y1, z1);
    p->f[3].v[2] = v3(x1, y1, z1); p->f[3].v[3] = v3(x1, y1, z0);
    /* -X */
    p->f[4].n = 4;
    p->f[4].v[0] = v3(x0, y0, z0); p->f[4].v[1] = v3(x0, y0, z1);
    p->f[4].v[2] = v3(x0, y1, z1); p->f[4].v[3] = v3(x0, y1, z0);
    /* +X */
    p->f[5].n = 4;
    p->f[5].v[0] = v3(x1, y0, z0); p->f[5].v[1] = v3(x1, y1, z0);
    p->f[5].v[2] = v3(x1, y1, z1); p->f[5].v[3] = v3(x1, y0, z1);
}

/* Clip convex polyhedron p against half-space dot(x - p0, n) <= 0 */
static void vf_poly_clip(vf_poly_t *p, bobc_v3 p0, bobc_v3 n) {
    const double EPS = 1e-10;
    bobc_v3 cap_pts[VF_MAX_VERTS * 2];
    int cap_n = 0;

    int out_nf = 0;
    for (int fi = 0; fi < p->nf; ++fi) {
        vf_face_t *src = &p->f[fi];
        if (src->n < 3) continue;
        bobc_v3 nv[VF_MAX_VERTS];
        int nn = 0;
        double dprev = v3_dot(v3_sub(src->v[src->n - 1], p0), n);
        bobc_v3 vprev = src->v[src->n - 1];
        for (int vi = 0; vi < src->n; ++vi) {
            bobc_v3 vcur = src->v[vi];
            double dcur = v3_dot(v3_sub(vcur, p0), n);
            bool in_prev = (dprev <= EPS);
            bool in_cur  = (dcur <= EPS);
            if (in_prev && in_cur) {
                if (nn < VF_MAX_VERTS) nv[nn++] = vcur;
                if (fabs(dcur) <= EPS && cap_n < VF_MAX_VERTS * 2) cap_pts[cap_n++] = vcur;
            } else if (in_prev && !in_cur) {
                double denom = dprev - dcur;
                double t = (fabs(denom) > 1e-15) ? (dprev / denom) : 0.0;
                if (t < 0.0) t = 0.0;
                if (t > 1.0) t = 1.0;
                bobc_v3 ip = v3_add(vprev, v3_mul(v3_sub(vcur, vprev), t));
                if (nn < VF_MAX_VERTS) nv[nn++] = ip;
                if (cap_n < VF_MAX_VERTS * 2) cap_pts[cap_n++] = ip;
            } else if (!in_prev && in_cur) {
                double denom = dprev - dcur;
                double t = (fabs(denom) > 1e-15) ? (dprev / denom) : 0.0;
                if (t < 0.0) t = 0.0;
                if (t > 1.0) t = 1.0;
                bobc_v3 ip = v3_add(vprev, v3_mul(v3_sub(vcur, vprev), t));
                if (nn < VF_MAX_VERTS) nv[nn++] = ip;
                if (cap_n < VF_MAX_VERTS * 2) cap_pts[cap_n++] = ip;
                if (nn < VF_MAX_VERTS) nv[nn++] = vcur;
            }
            vprev = vcur;
            dprev = dcur;
        }
        /* Deduplicate consecutive identical vertices */
        int cn = 0;
        for (int k = 0; k < nn; ++k) {
            bobc_v3 prev_v = nv[(k + nn - 1) % nn];
            if (v3_len2(v3_sub(nv[k], prev_v)) > 1e-16) {
                nv[cn++] = nv[k];
            }
        }
        if (cn >= 3) {
            p->f[out_nf].n = cn;
            memcpy(p->f[out_nf].v, nv, (size_t)cn * sizeof(bobc_v3));
            out_nf++;
        }
    }
    p->nf = out_nf;
    if (p->nf == 0) return;

    /* Deduplicate cap points and sort CCW around normal n */
    bobc_v3 ucap[VF_MAX_VERTS];
    int un = 0;
    for (int i = 0; i < cap_n; ++i) {
        bool dup = false;
        for (int j = 0; j < un; ++j) {
            if (v3_len2(v3_sub(cap_pts[i], ucap[j])) < 1e-14) { dup = true; break; }
        }
        if (!dup && un < VF_MAX_VERTS) ucap[un++] = cap_pts[i];
    }
    if (un >= 3 && p->nf < VF_MAX_FACES) {
        bobc_v3 cen = v3(0, 0, 0);
        for (int i = 0; i < un; ++i) cen = v3_add(cen, ucap[i]);
        cen = v3_mul(cen, 1.0 / (double)un);
        bobc_v3 ref = (fabs(n.z) < 0.9) ? v3(0, 0, 1) : v3(1, 0, 0);
        bobc_v3 u = v3_norm(v3_cross(ref, n));
        bobc_v3 v = v3_cross(n, u);
        double ang[VF_MAX_VERTS];
        for (int i = 0; i < un; ++i) {
            bobc_v3 d = v3_sub(ucap[i], cen);
            ang[i] = atan2(v3_dot(d, v), v3_dot(d, u));
        }
        /* Insertion sort by angle (un <= 48) */
        for (int i = 1; i < un; ++i) {
            double ka = ang[i];
            bobc_v3 kv = ucap[i];
            int j = i - 1;
            while (j >= 0 && ang[j] > ka) {
                ang[j + 1] = ang[j];
                ucap[j + 1] = ucap[j];
                j--;
            }
            ang[j + 1] = ka;
            ucap[j + 1] = kv;
        }
        vf_face_t *cf = &p->f[p->nf++];
        cf->n = un;
        memcpy(cf->v, ucap, (size_t)un * sizeof(bobc_v3));
    }
}

static uint32_t vf_find_or_add_vert(bobc_mesh_t *m, bobc_v3 pt) {
    for (uint32_t i = 0; i < m->vert_count; ++i) {
        double dx = m->vx[i] - pt.x, dy = m->vy[i] - pt.y, dz = m->vz[i] - pt.z;
        if (dx * dx + dy * dy + dz * dz < 1e-14) return i;
    }
    return bobc_mesh_add_vert(m, pt.x, pt.y, pt.z);
}

static bobc_mesh_t *vf_poly_to_mesh(bobc_ctx_t *ctx, const vf_poly_t *p) {
    if (!p || p->nf < 4) return NULL;
    bobc_mesh_t *m = bobc_mesh_new(ctx, 32u, 64u);
    if (!m) return NULL;
    for (int fi = 0; fi < p->nf; ++fi) {
        const vf_face_t *f = &p->f[fi];
        if (f->n < 3) continue;
        uint32_t vids[VF_MAX_VERTS];
        int vn = 0;
        for (int vi = 0; vi < f->n; ++vi) {
            uint32_t id = vf_find_or_add_vert(m, f->v[vi]);
            if (vn == 0 || id != vids[vn - 1]) vids[vn++] = id;
        }
        if (vn > 2 && vids[vn - 1] == vids[0]) vn--;
        for (int k = 1; k + 1 < vn; ++k) {
            if (vids[0] != vids[k] && vids[k] != vids[k + 1] && vids[0] != vids[k + 1]) {
                bobc_mesh_add_tri(m, vids[0], vids[k], vids[k + 1], 0u);
            }
        }
    }
    if (m->tri_count < 4) { bobc_mesh_release(m); return NULL; }
    bobc_mesh_update_bbox(m);
    if (bobc_query_volume(m) < 0.0) bobc_mesh_flip_winding(m);
    if (bobc_query_volume(m) < 1e-12) { bobc_mesh_release(m); return NULL; }
    return m;
}

static bool bb_mesh_is_exact_aabb(const bobc_mesh_t *m) {
    if (!m || m->tri_count != 12) return false;
    double lo[3] = { m->bbox_min[0], m->bbox_min[1], m->bbox_min[2] };
    double hi[3] = { m->bbox_max[0], m->bbox_max[1], m->bbox_max[2] };
    double box_vol = (hi[0] - lo[0]) * (hi[1] - lo[1]) * (hi[2] - lo[2]);
    if (box_vol < 1e-12) return false;
    double mv = fabs(bobc_query_volume(m));
    if (fabs(mv - box_vol) > box_vol * 1e-5) return false;
    for (uint32_t i = 0; i < m->vert_count; ++i) {
        bool x_ok = (fabs(m->vx[i] - lo[0]) < 1e-6 || fabs(m->vx[i] - hi[0]) < 1e-6);
        bool y_ok = (fabs(m->vy[i] - lo[1]) < 1e-6 || fabs(m->vy[i] - hi[1]) < 1e-6);
        bool z_ok = (fabs(m->vz[i] - lo[2]) < 1e-6 || fabs(m->vz[i] - hi[2]) < 1e-6);
        if (!x_ok || !y_ok || !z_ok) return false;
    }
    return true;
}

bool bobc_op_voronoi_fracture(
    bobc_ctx_t *ctx, const bobc_mesh_t *m, int cells, uint32_t seed,
    double gap, double explode, bobc_mesh_t ***out_shards, uint32_t *out_count)
{
    if (!ctx || !m || m->tri_count < 4 || !out_shards || !out_count) return false;
    *out_shards = NULL;
    *out_count = 0;
    if (cells < 2) cells = 2;
    if (cells > 64) cells = 64;
    if (gap < 0.0) gap = 0.0;

    bobc_mesh_update_bbox((bobc_mesh_t *)m);
    double lo[3] = { m->bbox_min[0], m->bbox_min[1], m->bbox_min[2] };
    double hi[3] = { m->bbox_max[0], m->bbox_max[1], m->bbox_max[2] };
    double dx = hi[0] - lo[0], dy = hi[1] - lo[1], dz = hi[2] - lo[2];
    if (dx < 1e-9 || dy < 1e-9 || dz < 1e-9) return false;

    bool fast_box = bb_mesh_is_exact_aabb(m);
    double pad = fast_box ? 0.0 : (0.05 * sqrt(dx * dx + dy * dy + dz * dz) + 0.01);
    double blo[3] = { lo[0] - pad, lo[1] - pad, lo[2] - pad };
    double bhi[3] = { hi[0] + pad, hi[1] + pad, hi[2] + pad };
    bobc_v3 mesh_cen = v3(0.5 * (lo[0] + hi[0]), 0.5 * (lo[1] + hi[1]), 0.5 * (lo[2] + hi[2]));

    /* Stratified 3D seed generation proportional to aspect ratio */
    double vol = dx * dy * dz;
    double step = pow(vol / (double)cells, 1.0 / 3.0);
    int nx = (int)floor(dx / step + 0.5); if (nx < 1) nx = 1;
    int ny = (int)floor(dy / step + 0.5); if (ny < 1) ny = 1;
    int nz = (int)floor(dz / step + 0.5); if (nz < 1) nz = 1;
    while (nx * ny * nz < cells) {
        double rx = dx / (double)nx, ry = dy / (double)ny, rz = dz / (double)nz;
        if (rx >= ry && rx >= rz) nx++;
        else if (ry >= rz) ny++;
        else nz++;
    }

    bobc_v3 seeds[64];
    uint64_t rng = bb_rng_seed(seed);
    int grid_total = nx * ny * nz;
    int order[256];
    if (grid_total > 256) grid_total = 256;
    for (int i = 0; i < grid_total; ++i) order[i] = i;
    for (int i = grid_total - 1; i > 0; --i) {
        int j = (int)(bb_rng_next(&rng) % (uint64_t)(i + 1));
        int tmp = order[i]; order[i] = order[j]; order[j] = tmp;
    }
    for (int s = 0; s < cells; ++s) {
        int idx = order[s % grid_total];
        int ix = idx % nx;
        int iy = (idx / nx) % ny;
        int iz = idx / (nx * ny);
        double fx = ((double)ix + 0.15 + 0.70 * bb_rng_01(&rng)) / (double)nx;
        double fy = ((double)iy + 0.15 + 0.70 * bb_rng_01(&rng)) / (double)ny;
        double fz = ((double)iz + 0.15 + 0.70 * bb_rng_01(&rng)) / (double)nz;
        seeds[s] = v3(lo[0] + fx * dx, lo[1] + fy * dy, lo[2] + fz * dz);
    }

    bobc_mesh_t **shards = (bobc_mesh_t **)bobc_alloc(ctx, (size_t)cells * sizeof(bobc_mesh_t *));
    if (!shards) return false;
    uint32_t sc = 0;

    for (int i = 0; i < cells; ++i) {
        vf_poly_t poly;
        vf_poly_init_box(&poly, blo, bhi);
        for (int j = 0; j < cells; ++j) {
            if (j == i) continue;
            bobc_v3 diff = v3_sub(seeds[j], seeds[i]);
            double dlen = v3_len(diff);
            if (dlen < 1e-12) continue;
            bobc_v3 n = v3_mul(diff, 1.0 / dlen);
            bobc_v3 mid = v3_mul(v3_add(seeds[i], seeds[j]), 0.5);
            bobc_v3 p0 = v3_sub(mid, v3_mul(n, gap * 0.5));
            vf_poly_clip(&poly, p0, n);
            if (poly.nf < 4) break;
        }
        bobc_mesh_t *cell = vf_poly_to_mesh(ctx, &poly);
        if (!cell) continue;

        bobc_mesh_t *shard = NULL;
        if (fast_box) {
            shard = cell;
        } else {
            shard = bobc_csg_boolean(ctx, m, cell, BOBC_CSG_INTERSECT);
            bobc_mesh_release(cell);
        }
        if (!shard || shard->tri_count < 4 || fabs(bobc_query_volume(shard)) < 1e-11) {
            if (shard) bobc_mesh_release(shard);
            continue;
        }
        shard->mat = m->mat;
        if (shard->mat.tex) bobc_texture_retain(shard->mat.tex);
        if (shard->mat.bump_tex) bobc_texture_retain(shard->mat.bump_tex);
        shard->smooth_shading = m->smooth_shading;
        shard->smooth_angle_deg = m->smooth_angle_deg;
        bobc_mesh_update_bbox(shard);

        if (fabs(explode) > 1e-9) {
            bobc_v3 sc_cen = v3(
                0.5 * (shard->bbox_min[0] + shard->bbox_max[0]),
                0.5 * (shard->bbox_min[1] + shard->bbox_max[1]),
                0.5 * (shard->bbox_min[2] + shard->bbox_max[2]));
            bobc_v3 dir = v3_sub(sc_cen, mesh_cen);
            double dl = v3_len(dir);
            if (dl > 1e-9) {
                bobc_v3 shift = v3_mul(dir, explode / dl);
                bobc_mesh_t *moved = bobc_op_move(ctx, shard, shift.x, shift.y, shift.z);
                bobc_mesh_release(shard);
                shard = moved;
            }
        }
        if (shard) shards[sc++] = shard;
    }

    if (sc == 0) {
        bobc_free(ctx, shards, (size_t)cells * sizeof(bobc_mesh_t *));
        return false;
    }
    if (sc < (uint32_t)cells) {
        bobc_mesh_t **tight = (bobc_mesh_t **)bobc_alloc(ctx, (size_t)sc * sizeof(bobc_mesh_t *));
        if (tight) {
            memcpy(tight, shards, (size_t)sc * sizeof(bobc_mesh_t *));
            bobc_free(ctx, shards, (size_t)cells * sizeof(bobc_mesh_t *));
            shards = tight;
        }
    }
    *out_shards = shards;
    *out_count = sc;
    return true;
}

/* =========================================================================
 * 2. Wireframe Solid Modifier (Watertight Structural Lattice)
 * ========================================================================= */

typedef struct {
    uint32_t a, b;
    bobc_v3 n0;
    bool has_n1;
    bool coplanar;
    bool used;
} wf_edge_t;

bobc_mesh_t *bobc_op_wireframe_solid(
    bobc_ctx_t *ctx, const bobc_mesh_t *m, double radius, int segs, bool keep_diagonals)
{
    if (!ctx || !m || m->tri_count == 0) return NULL;
    if (radius <= 1e-6) radius = 0.02;
    if (segs < 4) segs = 4;
    if (segs > 32) segs = 32;

    /* Weld vertices within 1e-5 so split-normal meshes share edge endpoints */
    uint32_t nv = m->vert_count;
    uint32_t *vmap = (uint32_t *)bobc_alloc(ctx, (size_t)nv * sizeof(uint32_t));
    bobc_v3 *uverts = (bobc_v3 *)bobc_alloc(ctx, (size_t)nv * sizeof(bobc_v3));
    if (!vmap || !uverts) {
        if (vmap) bobc_free(ctx, vmap, (size_t)nv * sizeof(uint32_t));
        if (uverts) bobc_free(ctx, uverts, (size_t)nv * sizeof(bobc_v3));
        return NULL;
    }

    /* Spatial hash table for O(N) vertex welding */
    size_t vh_cap = 16u;
    while (vh_cap < (size_t)nv * 2u) vh_cap <<= 1u;
    uint32_t *vht = (uint32_t *)bobc_alloc(ctx, vh_cap * sizeof(uint32_t));
    if (!vht) {
        bobc_free(ctx, vmap, (size_t)nv * sizeof(uint32_t));
        bobc_free(ctx, uverts, (size_t)nv * sizeof(bobc_v3));
        return NULL;
    }
    for (size_t i = 0; i < vh_cap; ++i) vht[i] = UINT32_MAX;

    uint32_t nuv = 0;
    const double inv_q = 1e5;
    for (uint32_t i = 0; i < nv; ++i) {
        int64_t qx = (int64_t)llround(m->vx[i] * inv_q);
        int64_t qy = (int64_t)llround(m->vy[i] * inv_q);
        int64_t qz = (int64_t)llround(m->vz[i] * inv_q);
        uint64_t h = ((uint64_t)qx * 73856093ULL) ^ ((uint64_t)qy * 19349663ULL) ^ ((uint64_t)qz * 83492791ULL);
        size_t slot = (size_t)(h & (vh_cap - 1u));
        uint32_t found = UINT32_MAX;
        while (vht[slot] != UINT32_MAX) {
            uint32_t uid = vht[slot];
            double dx = uverts[uid].x - m->vx[i];
            double dy = uverts[uid].y - m->vy[i];
            double dz = uverts[uid].z - m->vz[i];
            if (dx * dx + dy * dy + dz * dz < 1e-10) { found = uid; break; }
            slot = (slot + 1u) & (vh_cap - 1u);
        }
        if (found == UINT32_MAX) {
            found = nuv;
            uverts[nuv++] = v3(m->vx[i], m->vy[i], m->vz[i]);
            vht[slot] = found;
        }
        vmap[i] = found;
    }
    bobc_free(ctx, vht, vh_cap * sizeof(uint32_t));

    /* Deduplicate undirected edges and detect coplanar interior diagonals */
    size_t eh_cap = 32u;
    while (eh_cap < (size_t)m->tri_count * 6u) eh_cap <<= 1u;
    wf_edge_t *eht = (wf_edge_t *)bobc_alloc(ctx, eh_cap * sizeof(wf_edge_t));
    uint8_t *vused = (uint8_t *)bobc_alloc(ctx, (size_t)(nuv ? nuv : 1u));
    if (!eht || !vused) {
        if (eht) bobc_free(ctx, eht, eh_cap * sizeof(wf_edge_t));
        if (vused) bobc_free(ctx, vused, (size_t)(nuv ? nuv : 1u));
        bobc_free(ctx, vmap, (size_t)nv * sizeof(uint32_t));
        bobc_free(ctx, uverts, (size_t)nv * sizeof(bobc_v3));
        return NULL;
    }
    memset(eht, 0, eh_cap * sizeof(wf_edge_t));
    memset(vused, 0, (size_t)(nuv ? nuv : 1u));

    for (uint32_t t = 0; t < m->tri_count; ++t) {
        uint32_t idx[3] = { vmap[m->i0[t]], vmap[m->i1[t]], vmap[m->i2[t]] };
        bobc_v3 pa = uverts[idx[0]], pb = uverts[idx[1]], pc = uverts[idx[2]];
        bobc_v3 fn = v3_norm(v3_cross(v3_sub(pb, pa), v3_sub(pc, pa)));
        for (int e = 0; e < 3; ++e) {
            uint32_t a = idx[e], b = idx[(e + 1) % 3];
            if (a == b) continue;
            if (a > b) { uint32_t tmp = a; a = b; b = tmp; }
            uint64_t key = ((uint64_t)a << 32) | (uint64_t)b;
            size_t slot = (size_t)((key * 11400714819323198485ULL) >> 32) & (eh_cap - 1u);
            while (eht[slot].used) {
                if (eht[slot].a == a && eht[slot].b == b) {
                    if (!eht[slot].has_n1) {
                        eht[slot].has_n1 = true;
                        eht[slot].coplanar = (v3_dot(eht[slot].n0, fn) > 0.9995);
                    } else {
                        eht[slot].coplanar = false;
                    }
                    break;
                }
                slot = (slot + 1u) & (eh_cap - 1u);
            }
            if (!eht[slot].used) {
                eht[slot].used = true;
                eht[slot].a = a;
                eht[slot].b = b;
                eht[slot].n0 = fn;
                eht[slot].has_n1 = false;
                eht[slot].coplanar = false;
            }
        }
    }

    bobc_mesh_t *out = bobc_mesh_new(ctx, 256u, 512u);
    if (!out) {
        bobc_free(ctx, eht, eh_cap * sizeof(wf_edge_t));
        bobc_free(ctx, vused, (size_t)(nuv ? nuv : 1u));
        bobc_free(ctx, vmap, (size_t)nv * sizeof(uint32_t));
        bobc_free(ctx, uverts, (size_t)nv * sizeof(bobc_v3));
        return NULL;
    }

    for (size_t s = 0; s < eh_cap; ++s) {
        if (!eht[s].used) continue;
        if (!keep_diagonals && eht[s].coplanar) continue;
        bb_append_strut(out, uverts[eht[s].a], uverts[eht[s].b], radius, radius, segs);
        vused[eht[s].a] = 1u;
        vused[eht[s].b] = 1u;
    }

    /* Watertight vertex joint spheres at every active lattice node */
    bobc_mesh_t *node = bobc_prim_icosphere(ctx, radius * 1.15, (segs >= 10) ? 1 : 0);
    if (node) {
        for (uint32_t i = 0; i < nuv; ++i) {
            if (!vused[i]) continue;
            double tr[12] = {
                1, 0, 0, uverts[i].x,
                0, 1, 0, uverts[i].y,
                0, 0, 1, uverts[i].z
            };
            bb_append_mesh(out, node, tr);
        }
        bobc_mesh_release(node);
    }

    bobc_free(ctx, eht, eh_cap * sizeof(wf_edge_t));
    bobc_free(ctx, vused, (size_t)(nuv ? nuv : 1u));
    bobc_free(ctx, vmap, (size_t)nv * sizeof(uint32_t));
    bobc_free(ctx, uverts, (size_t)nv * sizeof(bobc_v3));

    out->mat = m->mat;
    if (out->mat.tex) bobc_texture_retain(out->mat.tex);
    if (out->mat.bump_tex) bobc_texture_retain(out->mat.bump_tex);
    bobc_mesh_update_bbox(out);
    return out;
}

/* =========================================================================
 * 3. Array Along 3D Curve (Parallel-Transport Bishop Frames)
 * ========================================================================= */

bobc_mesh_t *bobc_op_array_curve(
    bobc_ctx_t *ctx, const bobc_mesh_t *part, const bobc_v3 *path, uint32_t path_n,
    int count, bool align, double scale_end, double twist_deg)
{
    if (!ctx || !part || !path || path_n < 2) return NULL;
    if (count < 1) count = 1;
    if (count > 512) count = 512;

    double *cum = (double *)bobc_alloc(ctx, (size_t)path_n * sizeof(double));
    if (!cum) return NULL;
    cum[0] = 0.0;
    for (uint32_t i = 1; i < path_n; ++i) {
        cum[i] = cum[i - 1] + v3_len(v3_sub(path[i], path[i - 1]));
    }
    double total_len = cum[path_n - 1];
    if (total_len < 1e-12) {
        bobc_free(ctx, cum, (size_t)path_n * sizeof(double));
        return bobc_mesh_clone(part);
    }

    bobc_mesh_t *out = bobc_mesh_new(ctx, part->vert_count * (uint32_t)count, part->tri_count * (uint32_t)count);
    if (!out) {
        bobc_free(ctx, cum, (size_t)path_n * sizeof(double));
        return NULL;
    }

    /* Initial Bishop frame */
    bobc_v3 t0 = v3_norm(v3_sub(path[1], path[0]));
    bobc_v3 ref = (fabs(t0.z) < 0.9) ? v3(0, 0, 1) : v3(0, 1, 0);
    bobc_v3 prev_t = t0;
    bobc_v3 prev_b = v3_norm(v3_cross(t0, ref));
    bobc_v3 prev_n = v3_cross(prev_b, t0);

    for (int i = 0; i < count; ++i) {
        double u = (count > 1) ? ((double)i / (double)(count - 1)) : 0.0;
        double target_s = u * total_len;
        uint32_t seg = 0;
        while (seg + 2 < path_n && cum[seg + 1] < target_s) seg++;
        double seg_len = cum[seg + 1] - cum[seg];
        double f = (seg_len > 1e-12) ? ((target_s - cum[seg]) / seg_len) : 0.0;
        if (f < 0.0) f = 0.0;
        if (f > 1.0) f = 1.0;

        bobc_v3 pos = v3_add(path[seg], v3_mul(v3_sub(path[seg + 1], path[seg]), f));
        bobc_v3 tang = v3_norm(v3_sub(path[seg + 1], path[seg]));

        /* Parallel transport from prev_t to tang */
        bobc_v3 rot_ax = v3_cross(prev_t, tang);
        double sin_a = v3_len(rot_ax);
        if (sin_a > 1e-7) {
            rot_ax = v3_mul(rot_ax, 1.0 / sin_a);
            double cos_a = v3_dot(prev_t, tang);
            if (cos_a > 1.0) cos_a = 1.0;
            if (cos_a < -1.0) cos_a = -1.0;
            /* Rodrigues rotation on prev_b */
            bobc_v3 kxb = v3_cross(rot_ax, prev_b);
            double kdb = v3_dot(rot_ax, prev_b);
            prev_b = v3_norm(v3_add(v3_add(v3_mul(prev_b, cos_a), v3_mul(kxb, sin_a)), v3_mul(rot_ax, kdb * (1.0 - cos_a))));
        }
        prev_t = tang;
        prev_n = v3_norm(v3_cross(prev_b, tang));
        prev_b = v3_norm(v3_cross(tang, prev_n));

        double sc = 1.0 + (scale_end - 1.0) * u;
        double tw = bobc_deg2rad(twist_deg * u);
        double ct = cos(tw), st = sin(tw);

        bobc_v3 bx = align ? tang : v3(1, 0, 0);
        bobc_v3 by = align ? v3_add(v3_mul(prev_b, ct), v3_mul(prev_n, st)) : v3(0, 1, 0);
        bobc_v3 bz = align ? v3_sub(v3_mul(prev_n, ct), v3_mul(prev_b, st)) : v3(0, 0, 1);

        double mat[12] = {
            bx.x * sc, by.x * sc, bz.x * sc, pos.x,
            bx.y * sc, by.y * sc, bz.y * sc, pos.y,
            bx.z * sc, by.z * sc, bz.z * sc, pos.z
        };
        bb_append_mesh(out, part, mat);
    }

    bobc_free(ctx, cum, (size_t)path_n * sizeof(double));
    out->mat = part->mat;
    if (out->mat.tex) bobc_texture_retain(out->mat.tex);
    if (out->mat.bump_tex) bobc_texture_retain(out->mat.bump_tex);
    out->smooth_shading = part->smooth_shading;
    out->smooth_angle_deg = part->smooth_angle_deg;
    bobc_mesh_update_bbox(out);
    return out;
}

/* =========================================================================
 * 4. Helical Screw Modifier (Watertight Helical Sweep of 2D Profile)
 * ========================================================================= */

bobc_mesh_t *bobc_prim_screw(
    bobc_ctx_t *ctx, const bobc_v2 *prof, uint32_t prof_n,
    double turns, double pitch, int segs, double scale_end)
{
    if (!ctx || !prof || prof_n < 3) return NULL;
    if (fabs(turns) < 1e-4) turns = 1.0;
    if (segs < 8) segs = 8;
    if (segs > 128) segs = 128;

    /* Copy profile and enforce positive CCW signed area in (r, z) */
    bobc_v2 *p = (bobc_v2 *)bobc_alloc(ctx, (size_t)prof_n * sizeof(bobc_v2));
    if (!p) return NULL;
    double area2 = 0.0;
    for (uint32_t i = 0; i < prof_n; ++i) {
        p[i] = prof[i];
        uint32_t j = (i + 1u) % prof_n;
        area2 += prof[i].x * prof[j].y - prof[j].x * prof[i].y;
    }
    if (area2 < 0.0) {
        for (uint32_t i = 0; i < prof_n / 2u; ++i) {
            bobc_v2 tmp = p[i];
            p[i] = p[prof_n - 1u - i];
            p[prof_n - 1u - i] = tmp;
        }
    }

    int steps = (int)ceil(fabs(turns) * (double)segs);
    if (steps < 8) steps = 8;
    if (steps > 4096) steps = 4096;

    uint32_t nrings = (uint32_t)(steps + 1);
    bobc_mesh_t *m = bobc_mesh_new(ctx, nrings * prof_n, (uint32_t)steps * prof_n * 2u + prof_n * 2u);
    if (!m) { bobc_free(ctx, p, (size_t)prof_n * sizeof(bobc_v2)); return NULL; }

    for (int k = 0; k <= steps; ++k) {
        double t = (double)k / (double)steps;
        double ang = turns * 2.0 * BOBC_PI * t;
        double z_off = turns * pitch * t;
        double sc = 1.0 + (scale_end - 1.0) * t;
        double ca = cos(ang), sa = sin(ang);
        for (uint32_t j = 0; j < prof_n; ++j) {
            double r = p[j].x * sc;
            double z = p[j].y * sc + z_off;
            uint32_t vid = bobc_mesh_add_vert(m, r * ca, r * sa, z);
            if (m->uv_u) {
                m->uv_u[vid] = (float)t * (float)fabs(turns);
                m->uv_v[vid] = (float)j / (float)prof_n;
            }
        }
    }

    for (int k = 0; k < steps; ++k) {
        uint32_t r0 = (uint32_t)k * prof_n;
        uint32_t r1 = (uint32_t)(k + 1) * prof_n;
        for (uint32_t j = 0; j < prof_n; ++j) {
            uint32_t jn = (j + 1u) % prof_n;
            uint32_t a0 = r0 + j, b0 = r0 + jn;
            uint32_t a1 = r1 + j, b1 = r1 + jn;
            bobc_mesh_add_tri(m, a0, a1, b1, 0u);
            bobc_mesh_add_tri(m, a0, b1, b0, 0u);
        }
    }

    /* Triangulate exact start & end caps (handles concave 2D profiles cleanly!) */
    uint32_t *vids = (uint32_t *)bobc_alloc(ctx, (size_t)prof_n * sizeof(uint32_t));
    if (vids) {
        for (uint32_t j = 0; j < prof_n; ++j) vids[j] = j;
        uint32_t off0 = 0, len0 = prof_n;
        uint32_t *cap_tris = NULL;
        uint32_t cap_tc = 0;
        size_t cap_bytes = 0;
        if (bobc_triangulate_indexed_loops_2d(ctx, p, vids, &off0, &len0, 1u, &cap_tris, &cap_tc, &cap_bytes) && cap_tris) {
            uint32_t end_off = (uint32_t)steps * prof_n;
            for (uint32_t ti = 0; ti < cap_tc; ++ti) {
                uint32_t c0 = cap_tris[ti * 3u + 0u];
                uint32_t c1 = cap_tris[ti * 3u + 1u];
                uint32_t c2 = cap_tris[ti * 3u + 2u];
                bobc_mesh_add_tri(m, c0, c1, c2, 2u);
                bobc_mesh_add_tri(m, end_off + c0, end_off + c2, end_off + c1, 1u);
            }
            bobc_free(ctx, cap_tris, cap_bytes);
        }
        bobc_free(ctx, vids, (size_t)prof_n * sizeof(uint32_t));
    }

    bobc_free(ctx, p, (size_t)prof_n * sizeof(bobc_v2));
    if (bobc_query_volume(m) < 0.0) bobc_mesh_flip_winding(m);
    bobc_mesh_update_bbox(m);
    return m;
}

/* =========================================================================
 * 5. Procedural Organic Branching 3D Tree (Beats Blender Sapling Tree Gen!)
 * ========================================================================= */

static void bb_tree_grow(
    bobc_ctx_t *ctx, bobc_mesh_t *trunk, bobc_mesh_t *canopy,
    const bobc_mesh_t *leaf_unit,
    bobc_v3 base, bobc_v3 dir, double len, double r0, double r1,
    int depth, int max_depth, double spread, double leaf_r, uint64_t *rng)
{
    int segs = (depth == 0) ? 10 : ((depth == 1) ? 8 : 6);
    int sub_n = (depth == 0) ? 4 : 2;
    bobc_v3 cur = base;
    bobc_v3 cur_dir = v3_norm(dir);

    for (int s = 0; s < sub_n; ++s) {
        double t0 = (double)s / (double)sub_n;
        double t1 = (double)(s + 1) / (double)sub_n;
        double ra = r0 + (r1 - r0) * t0;
        double rb = r0 + (r1 - r0) * t1;
        if (depth == 0 && s == 0) ra *= 1.32; /* Organic root flare */
        bobc_v3 jitter = v3(
            (bb_rng_01(rng) - 0.5) * 0.14,
            (bb_rng_01(rng) - 0.5) * 0.14,
            0.05);
        cur_dir = v3_norm(v3_add(cur_dir, jitter));
        bobc_v3 nxt = v3_add(cur, v3_mul(cur_dir, len / (double)sub_n));
        /* Slight overlap at joint for 100% seamless connection */
        bobc_v3 seg_start = (s == 0) ? cur : v3_sub(cur, v3_mul(cur_dir, ra * 0.35));
        bb_append_strut(trunk, seg_start, nxt, ra, rb, segs);
        cur = nxt;
    }

    if (depth >= max_depth) {
        /* Lush 3-lobe foliage canopy cluster at terminal twig */
        if (canopy && leaf_unit) {
            for (int c = 0; c < 3; ++c) {
                double sx = leaf_r * (0.85 + 0.45 * bb_rng_01(rng));
                double sy = leaf_r * (0.85 + 0.45 * bb_rng_01(rng));
                double sz = leaf_r * (0.68 + 0.35 * bb_rng_01(rng));
                double ox = (bb_rng_01(rng) - 0.5) * leaf_r * 1.15;
                double oy = (bb_rng_01(rng) - 0.5) * leaf_r * 1.15;
                double oz = (bb_rng_01(rng) - 0.25) * leaf_r * 0.70;
                double tr[12] = {
                    sx, 0, 0, cur.x + ox,
                    0, sy, 0, cur.y + oy,
                    0, 0, sz, cur.z + oz
                };
                bb_append_mesh(canopy, leaf_unit, tr);
            }
        }
        return;
    }

    /* Spawn child branches with golden-angle phyllotaxis divergence */
    int n_children = (depth == 0) ? 4 : ((depth == 1) ? 3 : 2);
    bobc_v3 ref = (fabs(cur_dir.z) < 0.9) ? v3(0, 0, 1) : v3(1, 0, 0);
    bobc_v3 u = v3_norm(v3_cross(ref, cur_dir));
    bobc_v3 v = v3_cross(cur_dir, u);
    double az0 = bb_rng_01(rng) * 2.0 * BOBC_PI;

    for (int i = 0; i < n_children; ++i) {
        double az = az0 + (double)i * 2.39996322972865332 + (bb_rng_01(rng) - 0.5) * 0.35;
        double pitch = spread * (0.55 + 0.45 * bb_rng_01(rng));
        bobc_v3 radial = v3_add(v3_mul(u, cos(az)), v3_mul(v, sin(az)));
        bobc_v3 cdir = v3_norm(v3_add(v3_mul(cur_dir, cos(pitch)), v3_mul(radial, sin(pitch))));
        /* Phototropism: slight upward lift */
        cdir = v3_norm(v3_add(cdir, v3(0, 0, 0.16)));
        double start_frac = (depth == 0) ? (0.72 + 0.28 * ((double)i / (double)(n_children > 1 ? n_children - 1 : 1))) : 0.96;
        bobc_v3 cbase = v3_add(base, v3_mul(v3_sub(cur, base), start_frac));
        double clen = len * (0.64 + 0.16 * bb_rng_01(rng));
        double cr0 = r1 * (0.78 + 0.14 * bb_rng_01(rng));
        double cr1 = cr0 * 0.60;
        bb_tree_grow(ctx, trunk, canopy, leaf_unit, cbase, cdir, clen, cr0, cr1,
                     depth + 1, max_depth, spread * 0.94, leaf_r * 0.95, rng);
    }
}

bool bobc_prim_tree(
    bobc_ctx_t *ctx, double height, uint32_t seed, int depth,
    double spread, double leaf_scale, double trunk_r,
    bobc_mesh_t **out_trunk, bobc_mesh_t **out_canopy)
{
    if (!ctx || !out_trunk || !out_canopy) return false;
    if (height < 0.2) height = 4.0;
    if (depth < 1) depth = 1;
    if (depth > 4) depth = 4;
    if (spread < 0.15) spread = 0.65;
    if (leaf_scale < 0.05) leaf_scale = 0.36;
    if (trunk_r <= 1e-5) trunk_r = height * 0.048;

    bobc_mesh_t *trunk = bobc_mesh_new(ctx, 512u, 1024u);
    bobc_mesh_t *canopy = bobc_mesh_new(ctx, 512u, 1024u);
    bobc_mesh_t *leaf_unit = bobc_prim_icosphere(ctx, 1.0, 1);
    if (!trunk || !canopy || !leaf_unit) {
        if (trunk) bobc_mesh_release(trunk);
        if (canopy) bobc_mesh_release(canopy);
        if (leaf_unit) bobc_mesh_release(leaf_unit);
        return false;
    }

    uint64_t rng = bb_rng_seed(seed);
    double trunk_len = height * 0.42;
    double leaf_r = height * 0.135 * (leaf_scale / 0.36);

    bb_tree_grow(ctx, trunk, canopy, leaf_unit,
                 v3(0, 0, 0), v3(0, 0, 1), trunk_len, trunk_r, trunk_r * 0.56,
                 0, depth, spread, leaf_r, &rng);
    bobc_mesh_release(leaf_unit);

    /* Default natural PBR bark & foliage materials */
    bobc_material_default(&trunk->mat);
    trunk->mat.color[0] = 0.33f; trunk->mat.color[1] = 0.21f; trunk->mat.color[2] = 0.12f;
    trunk->mat.roughness = 0.88f;
    trunk->smooth_shading = true; trunk->smooth_angle_deg = 45.0;

    bobc_material_default(&canopy->mat);
    canopy->mat.color[0] = 0.17f; canopy->mat.color[1] = 0.45f; canopy->mat.color[2] = 0.15f;
    canopy->mat.roughness = 0.72f;
    canopy->smooth_shading = true; canopy->smooth_angle_deg = 55.0;

    bobc_mesh_update_bbox(trunk);
    bobc_mesh_update_bbox(canopy);
    *out_trunk = trunk;
    *out_canopy = canopy;
    return true;
}

/* =========================================================================
 * 6. Architectural Parametric Stairs (Straight / Spiral / L-Shaped)
 * ========================================================================= */

static void bb_append_wedge_step(
    bobc_mesh_t *dst, double r0, double r1, double a0, double a1, double z0, double z1, int arc_segs)
{
    if (arc_segs < 2) arc_segs = 2;
    uint32_t base = dst->vert_count;
    int n = arc_segs + 1;
    /* Inner bottom (0..n-1), Outer bottom (n..2n-1), Inner top (2n..3n-1), Outer top (3n..4n-1) */
    for (int i = 0; i < n; ++i) {
        double a = a0 + (a1 - a0) * ((double)i / (double)arc_segs);
        bobc_mesh_add_vert(dst, r0 * cos(a), r0 * sin(a), z0);
    }
    for (int i = 0; i < n; ++i) {
        double a = a0 + (a1 - a0) * ((double)i / (double)arc_segs);
        bobc_mesh_add_vert(dst, r1 * cos(a), r1 * sin(a), z0);
    }
    for (int i = 0; i < n; ++i) {
        double a = a0 + (a1 - a0) * ((double)i / (double)arc_segs);
        bobc_mesh_add_vert(dst, r0 * cos(a), r0 * sin(a), z1);
    }
    for (int i = 0; i < n; ++i) {
        double a = a0 + (a1 - a0) * ((double)i / (double)arc_segs);
        bobc_mesh_add_vert(dst, r1 * cos(a), r1 * sin(a), z1);
    }
    uint32_t ib = base, ob = base + (uint32_t)n, it = base + (uint32_t)(2 * n), ot = base + (uint32_t)(3 * n);
    for (int i = 0; i < arc_segs; ++i) {
        uint32_t i0 = (uint32_t)i, i1 = (uint32_t)(i + 1);
        /* Top (+Z) */
        bobc_mesh_add_tri(dst, it + i0, ot + i0, ot + i1, 1u);
        bobc_mesh_add_tri(dst, it + i0, ot + i1, it + i1, 1u);
        /* Bottom (-Z) */
        bobc_mesh_add_tri(dst, ib + i0, ob + i1, ob + i0, 2u);
        bobc_mesh_add_tri(dst, ib + i0, ib + i1, ob + i1, 2u);
        /* Outer rim */
        bobc_mesh_add_tri(dst, ob + i0, ob + i1, ot + i1, 0u);
        bobc_mesh_add_tri(dst, ob + i0, ot + i1, ot + i0, 0u);
        /* Inner rim */
        bobc_mesh_add_tri(dst, ib + i0, it + i1, ib + i1, 0u);
        bobc_mesh_add_tri(dst, ib + i0, it + i0, it + i1, 0u);
    }
    /* Start radial cap (i = 0) */
    bobc_mesh_add_tri(dst, ib + 0, ob + 0, ot + 0, 0u);
    bobc_mesh_add_tri(dst, ib + 0, ot + 0, it + 0, 0u);
    /* End radial cap (i = arc_segs) */
    uint32_t e = (uint32_t)arc_segs;
    bobc_mesh_add_tri(dst, ib + e, ot + e, ob + e, 0u);
    bobc_mesh_add_tri(dst, ib + e, it + e, ot + e, 0u);
}

bobc_mesh_t *bobc_prim_stairs(
    bobc_ctx_t *ctx, double width, double height, int steps,
    int style, bool rail, double inner_r)
{
    if (!ctx) return NULL;
    if (width < 0.3) width = 1.2;
    if (height < 0.3) height = 3.0;
    if (steps < 2) steps = 14;
    if (steps > 120) steps = 120;

    bobc_mesh_t *m = bobc_mesh_new(ctx, 512u, 1024u);
    if (!m) return NULL;

    double riser = height / (double)steps;
    double tread_t = riser * 0.28;
    if (tread_t < 0.035) tread_t = 0.035;
    double rail_h = 0.92;
    double post_r = 0.018;
    double rail_r = 0.026;

    if (style == 1) {
        /* SPIRAL STAIRCASE */
        double col_r = (inner_r > 0.06) ? inner_r : (width * 0.14);
        if (col_r < 0.08) col_r = 0.08;
        double outer_r = col_r + width;
        double total_ang = BOBC_PI * 1.65; /* 297 deg sweeping spiral */
        double da = total_ang / (double)steps;

        /* Central structural column */
        bb_append_strut(m, v3(0, 0, 0), v3(0, 0, height + rail_h * 0.85), col_r, col_r, 20);
        bb_append_strut(m, v3(0, 0, 0), v3(0, 0, 0.06), col_r * 1.55, col_r * 1.45, 20);

        bobc_v3 *hpts = rail ? (bobc_v3 *)bobc_alloc(ctx, (size_t)(steps + 1) * sizeof(bobc_v3)) : NULL;
        for (int i = 0; i < steps; ++i) {
            double a0 = (double)i * da;
            double a1 = a0 + da * 1.12; /* slight nosing overlap */
            double z1 = (double)(i + 1) * riser;
            double z0 = z1 - tread_t;
            bb_append_wedge_step(m, col_r * 0.85, outer_r, a0, a1, z0, z1, 4);
            if (rail) {
                double am = a0 + da * 0.5;
                double pr = outer_r - 0.045;
                bobc_v3 pbot = v3(pr * cos(am), pr * sin(am), z1 - 0.01);
                bobc_v3 ptop = v3(pr * cos(am), pr * sin(am), z1 + rail_h);
                bb_append_strut(m, pbot, ptop, post_r, post_r, 8);
                if (hpts) hpts[i] = ptop;
            }
        }
        if (rail && hpts) {
            double am_end = total_ang;
            double pr = outer_r - 0.045;
            hpts[steps] = v3(pr * cos(am_end), pr * sin(am_end), height + rail_h);
            bb_append_strut(m, v3(pr * cos(am_end), pr * sin(am_end), height - 0.01), hpts[steps], post_r * 1.2, post_r * 1.2, 8);
            double *rads = (double *)bobc_alloc(ctx, (size_t)(steps + 1) * sizeof(double));
            if (rads) {
                for (int i = 0; i <= steps; ++i) rads[i] = rail_r;
                bobc_mesh_t *hr = bobc_prim_tube(ctx, hpts, (uint32_t)(steps + 1), rads, 10, false);
                if (hr) { bb_append_mesh(m, hr, NULL); bobc_mesh_release(hr); }
                bobc_free(ctx, rads, (size_t)(steps + 1) * sizeof(double));
            }
            bobc_free(ctx, hpts, (size_t)(steps + 1) * sizeof(bobc_v3));
        }
    } else if (style == 2) {
        /* L-SHAPED STAIRCASE WITH MID-LANDING */
        double tread_d = 0.28;
        int n1 = steps / 2;
        int n2 = steps - n1;
        /* Flight 1 along +Y */
        for (int i = 0; i < n1; ++i) {
            double ztop = (double)(i + 1) * riser;
            double cy = (double)i * tread_d + tread_d * 0.5;
            bb_append_box(m, width, tread_d + 0.025, ztop, 0.0, cy, ztop * 0.5);
            if (rail && (i % 2 == 0 || i == n1 - 1)) {
                double rx = width * 0.5 - 0.04;
                bb_append_strut(m, v3(rx, cy, ztop - 0.01), v3(rx, cy, ztop + rail_h), post_r, post_r, 8);
                bb_append_strut(m, v3(-rx, cy, ztop - 0.01), v3(-rx, cy, ztop + rail_h), post_r, post_r, 8);
            }
        }
        /* Square mid-landing */
        double land_z = (double)n1 * riser;
        double land_y = (double)n1 * tread_d + width * 0.5;
        bb_append_box(m, width, width, land_z, 0.0, land_y, land_z * 0.5);
        /* Flight 2 turning +X from landing */
        for (int i = 0; i < n2; ++i) {
            double ztop = land_z + (double)(i + 1) * riser;
            double cx = width * 0.5 + (double)i * tread_d + tread_d * 0.5;
            bb_append_box(m, tread_d + 0.025, width, ztop, cx, land_y, ztop * 0.5);
            if (rail && (i % 2 == 0 || i == n2 - 1)) {
                double ry0 = land_y - width * 0.5 + 0.04;
                double ry1 = land_y + width * 0.5 - 0.04;
                bb_append_strut(m, v3(cx, ry0, ztop - 0.01), v3(cx, ry0, ztop + rail_h), post_r, post_r, 8);
                bb_append_strut(m, v3(cx, ry1, ztop - 0.01), v3(cx, ry1, ztop + rail_h), post_r, post_r, 8);
            }
        }
        if (rail) {
            double rx = width * 0.5 - 0.04;
            double y_end1 = (double)n1 * tread_d;
            double x_end2 = width * 0.5 + (double)n2 * tread_d;
            /* Flight 1 handrails */
            bb_append_strut(m, v3(rx, 0, riser + rail_h), v3(rx, y_end1, land_z + rail_h), rail_r, rail_r, 10);
            bb_append_strut(m, v3(-rx, 0, riser + rail_h), v3(-rx, land_y + rx, land_z + rail_h), rail_r, rail_r, 10);
            /* Outer landing corner post + Flight 2 handrails */
            bb_append_strut(m, v3(-rx, land_y + rx, land_z - 0.01), v3(-rx, land_y + rx, land_z + rail_h), post_r * 1.2, post_r * 1.2, 8);
            bb_append_strut(m, v3(-rx, land_y + rx, land_z + rail_h), v3(width * 0.5, land_y + rx, land_z + rail_h), rail_r, rail_r, 10);
            bb_append_strut(m, v3(width * 0.5, land_y + rx, land_z + rail_h), v3(x_end2, land_y + rx, height + rail_h), rail_r, rail_r, 10);
            bb_append_strut(m, v3(rx, y_end1, land_z + rail_h), v3(x_end2, land_y - rx, height + rail_h), rail_r, rail_r, 10);
        }
    } else {
        /* STRAIGHT ARCHITECTURAL STAIRCASE */
        double tread_d = 0.28;
        for (int i = 0; i < steps; ++i) {
            double z1 = (double)(i + 1) * riser;
            double cy = (double)i * tread_d + tread_d * 0.5;
            /* Stepped solid riser + nosing tread */
            bb_append_box(m, width - 0.06, tread_d, riser, 0.0, cy, z1 - riser * 0.5);
            bb_append_box(m, width, tread_d + 0.03, tread_t, 0.0, cy - 0.01, z1 - tread_t * 0.5);
            if (rail && (i == 0 || i == steps - 1 || i % 2 == 0)) {
                double rx = width * 0.5 - 0.04;
                bb_append_strut(m, v3(-rx, cy, z1 - 0.01), v3(-rx, cy, z1 + rail_h), post_r, post_r, 8);
                bb_append_strut(m, v3( rx, cy, z1 - 0.01), v3( rx, cy, z1 + rail_h), post_r, post_r, 8);
            }
        }
        /* Twin sloped structural stringers */
        double run = (double)steps * tread_d;
        double sx = width * 0.5 - 0.025;
        bb_append_strut(m, v3(-sx, 0.0, riser * 0.35), v3(-sx, run, height - riser * 0.2), 0.055, 0.055, 8);
        bb_append_strut(m, v3( sx, 0.0, riser * 0.35), v3( sx, run, height - riser * 0.2), 0.055, 0.055, 8);
        if (rail) {
            double rx = width * 0.5 - 0.04;
            bb_append_strut(m, v3(-rx, tread_d * 0.5, riser + rail_h), v3(-rx, run - tread_d * 0.5, height + rail_h), rail_r, rail_r, 10);
            bb_append_strut(m, v3( rx, tread_d * 0.5, riser + rail_h), v3( rx, run - tread_d * 0.5, height + rail_h), rail_r, rail_r, 10);
        }
    }

    bobc_material_default(&m->mat);
    m->mat.color[0] = 0.68f; m->mat.color[1] = 0.54f; m->mat.color[2] = 0.38f;
    m->mat.roughness = 0.58f;
    bobc_mesh_update_bbox(m);
    return m;
}

/* =========================================================================
 * 7. Archimesh Window Frame Assembly (Frame + Mullions + Sill + Glass)
 * ========================================================================= */

bool bobc_prim_window_frame(
    bobc_ctx_t *ctx, double w, double h, double depth,
    int mx, int my, bool sill,
    bobc_mesh_t **out_frame, bobc_mesh_t **out_glass)
{
    if (!ctx || !out_frame || !out_glass) return false;
    if (w < 0.2) w = 1.2;
    if (h < 0.2) h = 1.5;
    if (depth < 0.03) depth = 0.14;
    if (mx < 1) mx = 1;
    if (my < 1) my = 1;
    if (mx > 12) mx = 12;
    if (my > 12) my = 12;

    bobc_mesh_t *fr = bobc_mesh_new(ctx, 128u, 256u);
    bobc_mesh_t *gl = bobc_mesh_new(ctx, 16u, 24u);
    if (!fr || !gl) {
        if (fr) bobc_mesh_release(fr);
        if (gl) bobc_mesh_release(gl);
        return false;
    }

    double fw = 0.065;
    if (fw > w * 0.2) fw = w * 0.2;
    if (fw > h * 0.2) fw = h * 0.2;
    double inner_w = w - 2.0 * fw;
    double inner_h = h - 2.0 * fw;

    /* Outer casing (4 solid beams, Z in [0, h]) */
    bb_append_box(fr, w, depth, fw, 0.0, 0.0, fw * 0.5);
    bb_append_box(fr, w, depth, fw, 0.0, 0.0, h - fw * 0.5);
    bb_append_box(fr, fw, depth, inner_h, -w * 0.5 + fw * 0.5, 0.0, h * 0.5);
    bb_append_box(fr, fw, depth, inner_h,  w * 0.5 - fw * 0.5, 0.0, h * 0.5);

    /* Interior sash reveal */
    double sw = fw * 0.55;
    double sd = depth * 0.55;
    bb_append_box(fr, inner_w, sd, sw, 0.0, 0.0, fw + sw * 0.5);
    bb_append_box(fr, inner_w, sd, sw, 0.0, 0.0, h - fw - sw * 0.5);
    bb_append_box(fr, sw, sd, inner_h - 2.0 * sw, -inner_w * 0.5 + sw * 0.5, 0.0, h * 0.5);
    bb_append_box(fr, sw, sd, inner_h - 2.0 * sw,  inner_w * 0.5 - sw * 0.5, 0.0, h * 0.5);

    /* Mullions (muntin bars) */
    double mw = 0.024;
    double md = depth * 0.36;
    for (int ix = 1; ix < mx; ++ix) {
        double x = -inner_w * 0.5 + inner_w * ((double)ix / (double)mx);
        bb_append_box(fr, mw, md, inner_h - 2.0 * sw, x, 0.0, h * 0.5);
    }
    for (int iy = 1; iy < my; ++iy) {
        double z = fw + inner_h * ((double)iy / (double)my);
        bb_append_box(fr, inner_w - 2.0 * sw, md, mw, 0.0, 0.0, z);
    }

    /* Projecting architectural sill */
    if (sill) {
        bb_append_box(fr, w + 0.10, depth + 0.08, 0.042, 0.0, -0.02, -0.021);
    }

    /* Watertight glazing pane */
    bb_append_box(gl, inner_w - 0.005, 0.012, inner_h - 0.005, 0.0, 0.0, h * 0.5);

    bobc_material_default(&fr->mat);
    fr->mat.color[0] = 0.22f; fr->mat.color[1] = 0.24f; fr->mat.color[2] = 0.27f;
    fr->mat.metallic = 0.35f; fr->mat.roughness = 0.35f;

    bobc_material_default(&gl->mat);
    gl->mat.color[0] = 0.88f; gl->mat.color[1] = 0.96f; gl->mat.color[2] = 1.00f;
    gl->mat.roughness = 0.04f; gl->mat.transmission = 0.88f; gl->mat.ior = 1.52f;

    bobc_mesh_update_bbox(fr);
    bobc_mesh_update_bbox(gl);
    *out_frame = fr;
    *out_glass = gl;
    return true;
}

/* =========================================================================
 * 8. Archimesh Door Frame Assembly (Jamb + Hinged Panel Leaf + Brass Lever)
 * ========================================================================= */

bool bobc_prim_door_frame(
    bobc_ctx_t *ctx, double w, double h, double depth,
    double open_deg, int panels,
    bobc_mesh_t **out_frame, bobc_mesh_t **out_leaf, bobc_mesh_t **out_handle)
{
    if (!ctx || !out_frame || !out_leaf || !out_handle) return false;
    if (w < 0.4) w = 0.95;
    if (h < 1.0) h = 2.1;
    if (depth < 0.04) depth = 0.14;
    if (panels < 0) panels = 0;
    if (panels > 4) panels = 4;

    bobc_mesh_t *fr = bobc_mesh_new(ctx, 128u, 256u);
    bobc_mesh_t *lf = bobc_mesh_new(ctx, 128u, 256u);
    bobc_mesh_t *hd = bobc_mesh_new(ctx, 64u, 128u);
    if (!fr || !lf || !hd) {
        if (fr) bobc_mesh_release(fr);
        if (lf) bobc_mesh_release(lf);
        if (hd) bobc_mesh_release(hd);
        return false;
    }

    double jw = 0.055;
    double trim_w = 0.075, trim_t = 0.018;
    /* 3-sided jamb */
    bb_append_box(fr, jw, depth, h, -w * 0.5 + jw * 0.5, 0.0, h * 0.5);
    bb_append_box(fr, jw, depth, h,  w * 0.5 - jw * 0.5, 0.0, h * 0.5);
    bb_append_box(fr, w, depth, jw, 0.0, 0.0, h - jw * 0.5);
    /* Front & back architrave casings */
    for (int side = -1; side <= 1; side += 2) {
        double ty = (double)side * (depth * 0.5 + trim_t * 0.5);
        bb_append_box(fr, trim_w, trim_t, h + trim_w, -w * 0.5 + trim_w * 0.35, ty, (h + trim_w) * 0.5);
        bb_append_box(fr, trim_w, trim_t, h + trim_w,  w * 0.5 - trim_w * 0.35, ty, (h + trim_w) * 0.5);
        bb_append_box(fr, w + trim_w * 0.6, trim_t, trim_w, 0.0, ty, h + trim_w * 0.35);
    }

    /* Door leaf built in local hinge coordinates (hinge at X=0, Y=0) */
    double lw = w - 2.0 * jw - 0.008;
    double lh = h - jw - 0.008;
    double lt = 0.044;
    bb_append_box(lf, lw, lt, lh, lw * 0.5, 0.0, lh * 0.5);

    /* Raised architectural panels on both faces */
    if (panels > 0) {
        double margin_x = lw * 0.14;
        double margin_z = lh * 0.09;
        double pw = lw - 2.0 * margin_x;
        double usable_h = lh - 2.0 * margin_z;
        double gap_z = 0.07;
        double ph = (usable_h - gap_z * (double)(panels - 1)) / (double)panels;
        if (ph > 0.06 && pw > 0.10) {
            for (int p = 0; p < panels; ++p) {
                double pz = margin_z + (double)p * (ph + gap_z) + ph * 0.5;
                bb_append_box(lf, pw, lt + 0.014, ph, lw * 0.5, 0.0, pz);
            }
        }
    }

    /* Dual-sided brass lever handle & rose escutcheon */
    double hx = lw - 0.085;
    double hz = 1.02;
    if (hz > lh * 0.65) hz = lh * 0.5;
    for (int side = -1; side <= 1; side += 2) {
        double s = (double)side;
        double y0 = s * (lt * 0.5);
        bb_append_strut(hd, v3(hx, y0, hz), v3(hx, y0 + s * 0.012, hz), 0.028, 0.026, 14);
        bb_append_strut(hd, v3(hx, y0 + s * 0.010, hz), v3(hx, y0 + s * 0.056, hz), 0.010, 0.010, 10);
        bb_append_strut(hd, v3(hx + 0.008, y0 + s * 0.054, hz), v3(hx - 0.115, y0 + s * 0.054, hz), 0.011, 0.009, 10);
    }

    /* Pivot leaf & handle around hinge edge x = -w/2 + jw */
    double hinge_x = -w * 0.5 + jw + 0.004;
    double ang = bobc_deg2rad(open_deg);
    double ca = cos(ang), sa = sin(ang);
    bobc_mesh_t *piv[2] = { lf, hd };
    for (int k = 0; k < 2; ++k) {
        bobc_mesh_t *pm = piv[k];
        for (uint32_t i = 0; i < pm->vert_count; ++i) {
            double lx = pm->vx[i], ly = pm->vy[i];
            pm->vx[i] = hinge_x + lx * ca - ly * sa;
            pm->vy[i] = lx * sa + ly * ca;
        }
    }

    bobc_material_default(&fr->mat);
    fr->mat.color[0] = 0.88f; fr->mat.color[1] = 0.86f; fr->mat.color[2] = 0.82f;
    fr->mat.roughness = 0.42f;

    bobc_material_default(&lf->mat);
    lf->mat.color[0] = 0.44f; lf->mat.color[1] = 0.27f; lf->mat.color[2] = 0.15f;
    lf->mat.roughness = 0.48f;

    bobc_material_default(&hd->mat);
    hd->mat.color[0] = 0.88f; hd->mat.color[1] = 0.72f; hd->mat.color[2] = 0.34f;
    hd->mat.metallic = 0.92f; hd->mat.roughness = 0.22f;

    bobc_mesh_update_bbox(fr);
    bobc_mesh_update_bbox(lf);
    bobc_mesh_update_bbox(hd);
    *out_frame = fr;
    *out_leaf = lf;
    *out_handle = hd;
    return true;
}
