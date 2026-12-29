#include "core/internal.h"

/* =========================================================================
 * High-Performance Localized-Split CSG Engine (BVH-Indexed split_local)
 *
 * 1. Broad-phase AABB disjoint fast-path (O(1)).
 * 2. Exact per-face local crossing query via flat BVH:
 *    - Triangles outside opposing AABB -> verbatim O(1) passthrough.
 *    - Triangles with zero crossing opposing triangles -> no splitting,
 *      single BVH point-in-solid classification.
 *    - Crossing triangles -> split ONLY by the 1..k opposing faces that
 *      actually cross them (`split_local`) with a zero-malloc reusable pool!
 * 3. Exact coplanar outline clipping against opposing face edge planes
 *    with ON_SAME / ON_OPP tagging so flush faces never Z-fight or tear.
 * 4. Area-weighted fragment centroids + 3-ray BVH parity classifier.
 * 5. Spatial-hash welding + boundary-edge T-junction repair (skipped when
 *    bobc_kernel_check_closed() already proves closedness!).
 * 6. Disjoint-batch union/cut acceleration for multi-cut plates (160 holes).
 * ========================================================================= */

typedef struct {
    double lo[3], hi[3];
    uint32_t left, right;
    uint32_t count;
} csg_bvh_node_t;

typedef struct {
    double x0, y0, z0;
    double dx1, dy1, dz1;
    double dx2, dy2, dz2;
    double inv_det;
    double ymin, ymax, zmin, zmax, xmax;
} csg_rgtri_t;

typedef struct {
    bobc_ctx_t *ctx;
    const bobc_mesh_t *mesh;
    double mesh_lo[3], mesh_hi[3];
    csg_bvh_node_t *nodes;
    uint32_t node_count;
    uint32_t node_cap;
    uint32_t *tri_idx;
    uint32_t tri_count;      /* m->tri_count (allocation size for t_lo/t_hi/t_n/t_w/tri_idx) */
    uint32_t active_count;   /* number of triangles inserted into BVH */
    bool full_bvh;
    double *t_lo;
    double *t_hi;
    bobc_v3 *t_n;
    double *t_w;
    /* 2D YZ-projected uniform RayGrid for O(1) +X point-in-solid classification */
    double rg_y0, rg_y1, rg_z0, rg_z1;
    double rg_inv_dy, rg_inv_dz;
    uint32_t rg_ny, rg_nz;
    uint32_t *rg_start;      /* size rg_ny * rg_nz + 1 */
    uint32_t *rg_idx;        /* flat indices into rg_tris */
    uint32_t rg_idx_count;
    csg_rgtri_t *rg_tris;
    uint32_t rg_tri_count;
    uint32_t rg_tri_cap;
} csg_bvh_t;

static inline bool aabb_overlap(const double alo[3], const double ahi[3],
                                const double blo[3], const double bhi[3], double pad) {
    return (alo[0] <= bhi[0] + pad && ahi[0] >= blo[0] - pad &&
            alo[1] <= bhi[1] + pad && ahi[1] >= blo[1] - pad &&
            alo[2] <= bhi[2] + pad && ahi[2] >= blo[2] - pad);
}

static uint32_t bvh_build_rec(csg_bvh_t *b, uint32_t start, uint32_t count) {
    uint32_t nid = b->node_count++;
    csg_bvh_node_t *nd = &b->nodes[nid];
    nd->lo[0] = nd->lo[1] = nd->lo[2] = 1e300;
    nd->hi[0] = nd->hi[1] = nd->hi[2] = -1e300;
    for (uint32_t i = 0; i < count; ++i) {
        uint32_t t = b->tri_idx[start + i];
        for (int k = 0; k < 3; ++k) {
            if (b->t_lo[t * 3 + k] < nd->lo[k]) nd->lo[k] = b->t_lo[t * 3 + k];
            if (b->t_hi[t * 3 + k] > nd->hi[k]) nd->hi[k] = b->t_hi[t * 3 + k];
        }
    }
    if (count <= 6u) {
        nd->left = start; nd->right = count; nd->count = count;
        return nid;
    }
    int axis = 0;
    double ex = nd->hi[0] - nd->lo[0], ey = nd->hi[1] - nd->lo[1], ez = nd->hi[2] - nd->lo[2];
    if (ey > ex && ey >= ez) axis = 1;
    else if (ez > ex && ez > ey) axis = 2;
    double mid = 0.5 * (nd->lo[axis] + nd->hi[axis]);

    uint32_t i = start, j = start + count;
    while (i < j) {
        uint32_t t = b->tri_idx[i];
        double c = 0.5 * (b->t_lo[t * 3 + axis] + b->t_hi[t * 3 + axis]);
        if (c < mid) ++i;
        else { --j; uint32_t tmp = b->tri_idx[i]; b->tri_idx[i] = b->tri_idx[j]; b->tri_idx[j] = tmp; }
    }
    uint32_t lc = i - start;
    if (lc == 0 || lc == count) lc = count / 2u;

    nd->count = 0;
    uint32_t lchild = bvh_build_rec(b, start, lc);
    uint32_t rchild = bvh_build_rec(b, start + lc, count - lc);
    b->nodes[nid].left = lchild;
    b->nodes[nid].right = rchild;
    return nid;
}

/* Irrational ~1-deg skew for RayGrid ray direction (1, RG_ALPHA, RG_BETA):
 * eliminates axis-aligned edge/ring grazes on boxes/cylinders/spheres while
 * preserving exact linear projection Y'=y-a*x, Z'=z-b*x and hx=x0+u*dx1+v*dx2. */
static const double RG_ALPHA = 1.37123491e-2;
static const double RG_BETA  = 2.19847123e-2;

static void csg_raygrid_build(
    csg_bvh_t *b, bobc_ctx_t *ctx, const bobc_mesh_t *m,
    const double *clip_lo, const double *clip_hi, double clip_pad)
{
    uint32_t tc = m->tri_count;
    if (tc == 0) return;
    double y0 = m->bbox_min[1] - RG_ALPHA * m->bbox_max[0];
    double y1 = m->bbox_max[1] - RG_ALPHA * m->bbox_min[0];
    double z0 = m->bbox_min[2] - RG_BETA  * m->bbox_max[0];
    double z1 = m->bbox_max[2] - RG_BETA  * m->bbox_min[0];
    double xmin_need = -1e300;
    if (clip_lo && clip_hi) {
        double cy_lo = clip_lo[1] - RG_ALPHA * clip_hi[0];
        double cy_hi = clip_hi[1] - RG_ALPHA * clip_lo[0];
        double cz_lo = clip_lo[2] - RG_BETA  * clip_hi[0];
        double cz_hi = clip_hi[2] - RG_BETA  * clip_lo[0];
        if (cy_lo > y0) y0 = cy_lo;
        if (cy_hi < y1) y1 = cy_hi;
        if (cz_lo > z0) z0 = cz_lo;
        if (cz_hi < z1) z1 = cz_hi;
        xmin_need = clip_lo[0] - clip_pad - 1e-6;
    }
    double pad_yz = 1e-4 + clip_pad;
    y0 -= pad_yz; y1 += pad_yz;
    z0 -= pad_yz; z1 += pad_yz;
    if (y1 <= y0 || z1 <= z0) return;

    csg_rgtri_t *rgt = (csg_rgtri_t *)bobc_alloc(ctx, (size_t)tc * sizeof(csg_rgtri_t));
    if (!rgt) return;
    uint32_t rgn = 0;
    for (uint32_t t = 0; t < tc; ++t) {
        uint32_t ia = m->i0[t], ib = m->i1[t], ic = m->i2[t];
        double x0 = m->vx[ia], x1 = m->vx[ib], x2 = m->vx[ic];
        double xmax = x0 > x1 ? (x0 > x2 ? x0 : x2) : (x1 > x2 ? x1 : x2);
        if (xmax < xmin_need) continue;
        double ty0 = m->vy[ia] - RG_ALPHA * x0;
        double ty1 = m->vy[ib] - RG_ALPHA * x1;
        double ty2 = m->vy[ic] - RG_ALPHA * x2;
        double ymin = ty0 < ty1 ? (ty0 < ty2 ? ty0 : ty2) : (ty1 < ty2 ? ty1 : ty2);
        double ymax = ty0 > ty1 ? (ty0 > ty2 ? ty0 : ty2) : (ty1 > ty2 ? ty1 : ty2);
        if (ymax < y0 || ymin > y1) continue;
        double tz0 = m->vz[ia] - RG_BETA * x0;
        double tz1 = m->vz[ib] - RG_BETA * x1;
        double tz2 = m->vz[ic] - RG_BETA * x2;
        double zmin = tz0 < tz1 ? (tz0 < tz2 ? tz0 : tz2) : (tz1 < tz2 ? tz1 : tz2);
        double zmax = tz0 > tz1 ? (tz0 > tz2 ? tz0 : tz2) : (tz1 > tz2 ? tz1 : tz2);
        if (zmax < z0 || zmin > z1) continue;
        double dy1 = ty1 - ty0, dz1 = tz1 - tz0;
        double dy2 = ty2 - ty0, dz2 = tz2 - tz0;
        double det = dy1 * dz2 - dz1 * dy2;
        if (fabs(det) < 1e-18) continue;
        csg_rgtri_t *dst = &rgt[rgn++];
        dst->x0 = x0; dst->y0 = ty0; dst->z0 = tz0;
        dst->dx1 = x1 - x0; dst->dy1 = dy1; dst->dz1 = dz1;
        dst->dx2 = x2 - x0; dst->dy2 = dy2; dst->dz2 = dz2;
        dst->inv_det = 1.0 / det;
        dst->ymin = ymin; dst->ymax = ymax;
        dst->zmin = zmin; dst->zmax = zmax;
        dst->xmax = xmax;
    }
    if (rgn == 0) {
        bobc_free(ctx, rgt, (size_t)tc * sizeof(csg_rgtri_t));
        return;
    }

    uint32_t side = (uint32_t)sqrt((double)rgn * 1.5);
    if (side < 4u) side = 4u;
    if (side > 48u) side = 48u;
    uint32_t ny = side, nz = side;
    uint32_t ncells = ny * nz;
    uint32_t *counts = (uint32_t *)bobc_calloc(ctx, (size_t)(ncells + 1u), sizeof(uint32_t));
    if (!counts) {
        bobc_free(ctx, rgt, (size_t)tc * sizeof(csg_rgtri_t));
        return;
    }

    double inv_dy = (double)ny / (y1 - y0);
    double inv_dz = (double)nz / (z1 - z0);
    uint64_t total_refs = 0;
    for (uint32_t i = 0; i < rgn; ++i) {
        int cy0 = (int)floor((rgt[i].ymin - y0) * inv_dy);
        int cy1 = (int)floor((rgt[i].ymax - y0) * inv_dy);
        int cz0 = (int)floor((rgt[i].zmin - z0) * inv_dz);
        int cz1 = (int)floor((rgt[i].zmax - z0) * inv_dz);
        if (cy0 < 0) cy0 = 0;
        if (cy1 >= (int)ny) cy1 = (int)ny - 1;
        if (cz0 < 0) cz0 = 0;
        if (cz1 >= (int)nz) cz1 = (int)nz - 1;
        for (int cz = cz0; cz <= cz1; ++cz) {
            uint32_t row = (uint32_t)cz * ny;
            for (int cy = cy0; cy <= cy1; ++cy) {
                counts[row + (uint32_t)cy]++;
                total_refs++;
            }
        }
    }
    if (total_refs == 0 || total_refs > 4000000ULL) {
        bobc_free(ctx, counts, (size_t)(ncells + 1u) * sizeof(uint32_t));
        bobc_free(ctx, rgt, (size_t)tc * sizeof(csg_rgtri_t));
        return;
    }

    uint32_t *idx = (uint32_t *)bobc_alloc(ctx, (size_t)total_refs * sizeof(uint32_t));
    if (!idx) {
        bobc_free(ctx, counts, (size_t)(ncells + 1u) * sizeof(uint32_t));
        bobc_free(ctx, rgt, (size_t)tc * sizeof(csg_rgtri_t));
        return;
    }
    /* Prefix sum into counts (becomes cell_start) */
    uint32_t run = 0;
    for (uint32_t c = 0; c < ncells; ++c) {
        uint32_t n = counts[c];
        counts[c] = run;
        run += n;
    }
    counts[ncells] = run;

    uint32_t *cursor = (uint32_t *)bobc_alloc(ctx, (size_t)ncells * sizeof(uint32_t));
    if (!cursor) {
        bobc_free(ctx, idx, (size_t)total_refs * sizeof(uint32_t));
        bobc_free(ctx, counts, (size_t)(ncells + 1u) * sizeof(uint32_t));
        bobc_free(ctx, rgt, (size_t)tc * sizeof(csg_rgtri_t));
        return;
    }
    memcpy(cursor, counts, (size_t)ncells * sizeof(uint32_t));
    for (uint32_t i = 0; i < rgn; ++i) {
        int cy0 = (int)floor((rgt[i].ymin - y0) * inv_dy);
        int cy1 = (int)floor((rgt[i].ymax - y0) * inv_dy);
        int cz0 = (int)floor((rgt[i].zmin - z0) * inv_dz);
        int cz1 = (int)floor((rgt[i].zmax - z0) * inv_dz);
        if (cy0 < 0) cy0 = 0;
        if (cy1 >= (int)ny) cy1 = (int)ny - 1;
        if (cz0 < 0) cz0 = 0;
        if (cz1 >= (int)nz) cz1 = (int)nz - 1;
        for (int cz = cz0; cz <= cz1; ++cz) {
            uint32_t row = (uint32_t)cz * ny;
            for (int cy = cy0; cy <= cy1; ++cy) {
                idx[cursor[row + (uint32_t)cy]++] = i;
            }
        }
    }
    bobc_free(ctx, cursor, (size_t)ncells * sizeof(uint32_t));

    b->rg_y0 = y0; b->rg_y1 = y1;
    b->rg_z0 = z0; b->rg_z1 = z1;
    b->rg_inv_dy = inv_dy; b->rg_inv_dz = inv_dz;
    b->rg_ny = ny; b->rg_nz = nz;
    b->rg_start = counts;
    b->rg_idx = idx;
    b->rg_idx_count = (uint32_t)total_refs;
    b->rg_tris = rgt;
    b->rg_tri_count = rgn;
    b->rg_tri_cap = tc;
}

static bool csg_bvh_init_clipped(
    csg_bvh_t *b, bobc_ctx_t *ctx, const bobc_mesh_t *m,
    const double *clip_lo, const double *clip_hi, double clip_pad)
{
    memset(b, 0, sizeof(*b));
    b->ctx = ctx;
    b->mesh = m;
    for (int k = 0; k < 3; ++k) {
        b->mesh_lo[k] = m->bbox_min[k];
        b->mesh_hi[k] = m->bbox_max[k];
    }
    uint32_t tc = m->tri_count;
    b->tri_count = tc;
    b->full_bvh = (clip_lo == NULL);
    if (tc == 0) return true;

    b->tri_idx = (uint32_t *)bobc_alloc(ctx, (size_t)tc * sizeof(uint32_t));
    b->t_lo = (double *)bobc_alloc(ctx, (size_t)tc * 3u * sizeof(double));
    b->t_hi = (double *)bobc_alloc(ctx, (size_t)tc * 3u * sizeof(double));
    b->t_n = (bobc_v3 *)bobc_alloc(ctx, (size_t)tc * sizeof(bobc_v3));
    b->t_w = (double *)bobc_alloc(ctx, (size_t)tc * sizeof(double));
    if (!b->tri_idx || !b->t_lo || !b->t_hi || !b->t_n || !b->t_w) return false;

    uint32_t active = 0;
    for (uint32_t t = 0; t < tc; ++t) {
        uint32_t a = m->i0[t], c0 = m->i1[t], c1 = m->i2[t];
        bobc_v3 pa = v3(m->vx[a], m->vy[a], m->vz[a]);
        bobc_v3 pb = v3(m->vx[c0], m->vy[c0], m->vz[c0]);
        bobc_v3 pc = v3(m->vx[c1], m->vy[c1], m->vz[c1]);
        bobc_v3 lo = v3_min(pa, v3_min(pb, pc));
        bobc_v3 hi = v3_max(pa, v3_max(pb, pc));
        if (clip_lo && clip_hi) {
            if (lo.x > clip_hi[0] + clip_pad || hi.x < clip_lo[0] - clip_pad ||
                lo.y > clip_hi[1] + clip_pad || hi.y < clip_lo[1] - clip_pad ||
                lo.z > clip_hi[2] + clip_pad || hi.z < clip_lo[2] - clip_pad) {
                continue;
            }
        }
        b->t_lo[t * 3 + 0] = lo.x; b->t_lo[t * 3 + 1] = lo.y; b->t_lo[t * 3 + 2] = lo.z;
        b->t_hi[t * 3 + 0] = hi.x; b->t_hi[t * 3 + 1] = hi.y; b->t_hi[t * 3 + 2] = hi.z;
        bobc_v3 cr = v3_cross(v3_sub(pb, pa), v3_sub(pc, pa));
        double cl = v3_len(cr);
        bobc_v3 n = cl > 1e-18 ? v3_mul(cr, 1.0 / cl) : v3(0, 0, 0);
        b->t_n[t] = n;
        b->t_w[t] = v3_dot(n, pa);
        b->tri_idx[active++] = t;
    }
    b->active_count = active;
    if (active > 0) {
        b->node_cap = active * 2u + 4u;
        b->nodes = (csg_bvh_node_t *)bobc_alloc(ctx, (size_t)b->node_cap * sizeof(csg_bvh_node_t));
        if (!b->nodes) return false;
        bvh_build_rec(b, 0, active);
    }
    csg_raygrid_build(b, ctx, m, clip_lo, clip_hi, clip_pad);
    return true;
}

static bool csg_bvh_init(csg_bvh_t *b, bobc_ctx_t *ctx, const bobc_mesh_t *m) {
    return csg_bvh_init_clipped(b, ctx, m, NULL, NULL, 0.0);
}

static void csg_bvh_free(csg_bvh_t *b) {
    if (!b || !b->ctx) return;
    if (b->nodes) bobc_free(b->ctx, b->nodes, (size_t)b->node_cap * sizeof(csg_bvh_node_t));
    if (b->tri_idx) bobc_free(b->ctx, b->tri_idx, (size_t)b->tri_count * sizeof(uint32_t));
    if (b->t_lo) bobc_free(b->ctx, b->t_lo, (size_t)b->tri_count * 3u * sizeof(double));
    if (b->t_hi) bobc_free(b->ctx, b->t_hi, (size_t)b->tri_count * 3u * sizeof(double));
    if (b->t_n) bobc_free(b->ctx, b->t_n, (size_t)b->tri_count * sizeof(bobc_v3));
    if (b->t_w) bobc_free(b->ctx, b->t_w, (size_t)b->tri_count * sizeof(double));
    if (b->rg_start) bobc_free(b->ctx, b->rg_start, (size_t)(b->rg_ny * b->rg_nz + 1u) * sizeof(uint32_t));
    if (b->rg_idx)   bobc_free(b->ctx, b->rg_idx, (size_t)b->rg_idx_count * sizeof(uint32_t));
    if (b->rg_tris)  bobc_free(b->ctx, b->rg_tris, (size_t)b->rg_tri_cap * sizeof(csg_rgtri_t));
}

static inline bool ray_hits_aabb(bobc_v3 o, bobc_v3 invd, const double lo[3], const double hi[3]) {
    double t1 = (lo[0] - o.x) * invd.x, t2 = (hi[0] - o.x) * invd.x;
    double tmin = t1 < t2 ? t1 : t2, tmax = t1 > t2 ? t1 : t2;
    double ty1 = (lo[1] - o.y) * invd.y, ty2 = (hi[1] - o.y) * invd.y;
    if ((ty1 < ty2 ? ty1 : ty2) > tmin) tmin = (ty1 < ty2 ? ty1 : ty2);
    if ((ty1 > ty2 ? ty1 : ty2) < tmax) tmax = (ty1 > ty2 ? ty1 : ty2);
    double tz1 = (lo[2] - o.z) * invd.z, tz2 = (hi[2] - o.z) * invd.z;
    if ((tz1 < tz2 ? tz1 : tz2) > tmin) tmin = (tz1 < tz2 ? tz1 : tz2);
    if ((tz1 > tz2 ? tz1 : tz2) < tmax) tmax = (tz1 > tz2 ? tz1 : tz2);
    return tmax >= (tmin > 0.0 ? tmin : 0.0) - 1e-12;
}

static bool point_in_tri3d(bobc_v3 p, bobc_v3 a, bobc_v3 b, bobc_v3 c, bobc_v3 n) {
    bobc_v3 e0 = v3_sub(b, a), e1 = v3_sub(c, b), e2 = v3_sub(a, c);
    if (v3_dot(v3_cross(e0, v3_sub(p, a)), n) < -1e-8) return false;
    if (v3_dot(v3_cross(e1, v3_sub(p, b)), n) < -1e-8) return false;
    if (v3_dot(v3_cross(e2, v3_sub(p, c)), n) < -1e-8) return false;
    return true;
}

/* Classify interior point of a fragment against solid:
 * -1 = INSIDE, +1 = OUTSIDE, +2 = ON_SAME_COPLANAR, -2 = ON_OPP_COPLANAR */
static int csg_classify_point(const csg_bvh_t *b, bobc_v3 p, bobc_v3 pn, bool check_coplanar) {
    if (!b->mesh || b->mesh->tri_count == 0) return 1;
    if (p.x < b->mesh_lo[0] - 1e-6 || p.x > b->mesh_hi[0] + 1e-6 ||
        p.y < b->mesh_lo[1] - 1e-6 || p.y > b->mesh_hi[1] + 1e-6 ||
        p.z < b->mesh_lo[2] - 1e-6 || p.z > b->mesh_hi[2] + 1e-6) {
        return 1;
    }

    const bobc_mesh_t *m = b->mesh;
    if (check_coplanar && b->node_count > 0) {
        uint32_t stack[128];
        int sp = 0;
        stack[sp++] = 0;
        double plo[3] = { p.x, p.y, p.z };
        while (sp > 0) {
            const csg_bvh_node_t *nd = &b->nodes[stack[--sp]];
            if (!aabb_overlap(nd->lo, nd->hi, plo, plo, 2e-6)) continue;
            if (nd->count > 0) {
                for (uint32_t i = 0; i < nd->count; ++i) {
                    uint32_t t = b->tri_idx[nd->left + i];
                    double dist = fabs(v3_dot(b->t_n[t], p) - b->t_w[t]);
                    if (dist < 2e-6) {
                        uint32_t ia = m->i0[t], ib = m->i1[t], ic = m->i2[t];
                        bobc_v3 pa = v3(m->vx[ia], m->vy[ia], m->vz[ia]);
                        bobc_v3 pb = v3(m->vx[ib], m->vy[ib], m->vz[ib]);
                        bobc_v3 pc = v3(m->vx[ic], m->vy[ic], m->vz[ic]);
                        if (point_in_tri3d(p, pa, pb, pc, b->t_n[t])) {
                            double d = v3_dot(pn, b->t_n[t]);
                            if (d > 0.999) return 2;
                            if (d < -0.999) return -2;
                        }
                    }
                }
            } else if (sp + 2 <= 128) {
                stack[sp++] = nd->left;
                stack[sp++] = nd->right;
            }
        }
    }

    /* FAST PATH: O(1) skewed 2D RayGrid lookup along (1, RG_ALPHA, RG_BETA) */
    if (b->rg_start) {
        double py = p.y - RG_ALPHA * p.x;
        double pz = p.z - RG_BETA  * p.x;
        if (py >= b->rg_y0 && py <= b->rg_y1 && pz >= b->rg_z0 && pz <= b->rg_z1) {
            int cy = (int)((py - b->rg_y0) * b->rg_inv_dy);
            int cz = (int)((pz - b->rg_z0) * b->rg_inv_dz);
            if (cy < 0) cy = 0;
            else if (cy >= (int)b->rg_ny) cy = (int)b->rg_ny - 1;
            if (cz < 0) cz = 0;
            else if (cz >= (int)b->rg_nz) cz = (int)b->rg_nz - 1;
            uint32_t cell = (uint32_t)cz * b->rg_ny + (uint32_t)cy;
            uint32_t k0 = b->rg_start[cell], k1 = b->rg_start[cell + 1u];
            int hits = 0;
            bool ambiguous = false;
            const csg_rgtri_t *rgt = b->rg_tris;
            const uint32_t *rgi = b->rg_idx;
            for (uint32_t k = k0; k < k1; ++k) {
                const csg_rgtri_t *tr = &rgt[rgi[k]];
                if (p.x > tr->xmax + 1e-10) continue;
                if (py < tr->ymin - 1e-11 || py > tr->ymax + 1e-11) continue;
                if (pz < tr->zmin - 1e-11 || pz > tr->zmax + 1e-11) continue;
                double sy = py - tr->y0, sz = pz - tr->z0;
                double u = (sy * tr->dz2 - sz * tr->dy2) * tr->inv_det;
                if (u < -1e-11 || u > 1.0 + 1e-11) continue;
                double v = (tr->dy1 * sz - tr->dz1 * sy) * tr->inv_det;
                if (v < -1e-11 || u + v > 1.0 + 1e-11) continue;
                double hx = tr->x0 + u * tr->dx1 + v * tr->dx2;
                if (fabs(hx - p.x) <= 1e-10) { ambiguous = true; break; }
                if (hx > p.x + 1e-10) {
                    if (u < 1e-7 || v < 1e-7 || (1.0 - u - v) < 1e-7) ambiguous = true;
                    hits++;
                }
            }
            if (!ambiguous) return (hits & 1) ? -1 : 1;
        }
    }

    /* Exact 3-ray skewed fallback (rare edge-graze or OOM RayGrid case) */
    static const double DIRS[3][3] = {
        { 0.9999999999966,  1.37123491e-6,  2.19847123e-6 },
        {-0.312719283741,   0.819312847192, -0.480192837411 },
        { 0.418273645192,  -0.371829347123,  0.828612398471 }
    };
    int inside_votes = 0;
    uint32_t tc = m->tri_count;
    for (int ri = 0; ri < 3; ++ri) {
        bobc_v3 d = v3(DIRS[ri][0], DIRS[ri][1], DIRS[ri][2]);
        int hits = 0;
        bool ambiguous = false;
        if (b->full_bvh && b->node_count > 0) {
            bobc_v3 invd = v3(1.0 / d.x, 1.0 / d.y, 1.0 / d.z);
            uint32_t stack[128];
            int sp = 0;
            stack[sp++] = 0;
            while (sp > 0) {
                const csg_bvh_node_t *nd = &b->nodes[stack[--sp]];
                if (!ray_hits_aabb(p, invd, nd->lo, nd->hi)) continue;
                if (nd->count > 0) {
                    for (uint32_t i = 0; i < nd->count; ++i) {
                        uint32_t t = b->tri_idx[nd->left + i];
                        uint32_t ia = m->i0[t], ib = m->i1[t], ic = m->i2[t];
                        bobc_v3 v0 = v3(m->vx[ia], m->vy[ia], m->vz[ia]);
                        bobc_v3 e1 = v3_sub(v3(m->vx[ib], m->vy[ib], m->vz[ib]), v0);
                        bobc_v3 e2 = v3_sub(v3(m->vx[ic], m->vy[ic], m->vz[ic]), v0);
                        bobc_v3 h = v3_cross(d, e2);
                        double det = v3_dot(e1, h);
                        if (fabs(det) < 1e-13) continue;
                        double f = 1.0 / det;
                        bobc_v3 s = v3_sub(p, v0);
                        double u = f * v3_dot(s, h);
                        if (u < -1e-11 || u > 1.0 + 1e-11) continue;
                        bobc_v3 q = v3_cross(s, e1);
                        double v = f * v3_dot(d, q);
                        if (v < -1e-11 || u + v > 1.0 + 1e-11) continue;
                        double rt = f * v3_dot(e2, q);
                        if (rt > 1e-10) {
                            if (u < 1e-8 || v < 1e-8 || (1.0 - u - v) < 1e-8) ambiguous = true;
                            hits++;
                        }
                    }
                } else if (sp + 2 <= 128) {
                    stack[sp++] = nd->left;
                    stack[sp++] = nd->right;
                }
            }
        } else {
            for (uint32_t t = 0; t < tc; ++t) {
                uint32_t ia = m->i0[t], ib = m->i1[t], ic = m->i2[t];
                bobc_v3 v0 = v3(m->vx[ia], m->vy[ia], m->vz[ia]);
                bobc_v3 e1 = v3_sub(v3(m->vx[ib], m->vy[ib], m->vz[ib]), v0);
                bobc_v3 e2 = v3_sub(v3(m->vx[ic], m->vy[ic], m->vz[ic]), v0);
                bobc_v3 h = v3_cross(d, e2);
                double det = v3_dot(e1, h);
                if (fabs(det) < 1e-13) continue;
                double f = 1.0 / det;
                bobc_v3 s = v3_sub(p, v0);
                double u = f * v3_dot(s, h);
                if (u < -1e-11 || u > 1.0 + 1e-11) continue;
                bobc_v3 q = v3_cross(s, e1);
                double v = f * v3_dot(d, q);
                if (v < -1e-11 || u + v > 1.0 + 1e-11) continue;
                double rt = f * v3_dot(e2, q);
                if (rt > 1e-10) {
                    if (u < 1e-8 || v < 1e-8 || (1.0 - u - v) < 1e-8) ambiguous = true;
                    hits++;
                }
            }
        }
        if (!ambiguous && ri == 0) return (hits & 1) ? -1 : 1;
        if (hits & 1) inside_votes++;
    }
    return (inside_votes >= 2) ? -1 : 1;
}

/* =========================================================================
 * Zero-Malloc Arena & Exact Local-Split CSG (split_local)
 * ========================================================================= */

enum {
    FRAG_ON_NONE = 0,
    FRAG_ON_SAME = 1,
    FRAG_ON_OPP  = 2
};

typedef struct {
    uint32_t v_off;
    uint32_t v_cnt;
    double lo[3], hi[3];
    uint8_t tag;
    uint8_t alive;
} csg_frag_t;

typedef struct {
    bobc_ctx_t *ctx;
    bobc_v3 *vpool;
    uint32_t vlen, vcap;
    csg_frag_t *frags;
    uint32_t flen, fcap;
    uint32_t *cross;
    uint32_t clen, ccap;
    bool near_surface;
    bool had_coplanar;
} csg_scratch_t;

static void scratch_init(csg_scratch_t *s, bobc_ctx_t *ctx) {
    memset(s, 0, sizeof(*s));
    s->ctx = ctx;
}

static void scratch_free(csg_scratch_t *s) {
    if (!s || !s->ctx) return;
    if (s->vpool) bobc_free(s->ctx, s->vpool, (size_t)s->vcap * sizeof(bobc_v3));
    if (s->frags) bobc_free(s->ctx, s->frags, (size_t)s->fcap * sizeof(csg_frag_t));
    if (s->cross) bobc_free(s->ctx, s->cross, (size_t)s->ccap * sizeof(uint32_t));
}

static bool scratch_ensure_v(csg_scratch_t *s, uint32_t add) {
    if (s->vlen + add <= s->vcap) return true;
    uint32_t nc = s->vcap ? s->vcap * 2u : 512u;
    while (nc < s->vlen + add) nc *= 2u;
    bobc_v3 *nv = (bobc_v3 *)bobc_realloc(s->ctx, s->vpool,
                                          (size_t)s->vcap * sizeof(bobc_v3),
                                          (size_t)nc * sizeof(bobc_v3));
    if (!nv) return false;
    s->vpool = nv; s->vcap = nc;
    return true;
}

static uint32_t scratch_push_frag(csg_scratch_t *s, const bobc_v3 *pts, uint32_t n, uint8_t tag) {
    if (n < 3 || !scratch_ensure_v(s, n)) return UINT32_MAX;
    if (s->flen == s->fcap) {
        uint32_t nc = s->fcap ? s->fcap * 2u : 64u;
        csg_frag_t *nf = (csg_frag_t *)bobc_realloc(s->ctx, s->frags,
                                                    (size_t)s->fcap * sizeof(csg_frag_t),
                                                    (size_t)nc * sizeof(csg_frag_t));
        if (!nf) return UINT32_MAX;
        s->frags = nf; s->fcap = nc;
    }
    uint32_t off = s->vlen;
    memcpy(s->vpool + off, pts, (size_t)n * sizeof(bobc_v3));
    s->vlen += n;

    uint32_t fi = s->flen++;
    csg_frag_t *f = &s->frags[fi];
    f->v_off = off;
    f->v_cnt = n;
    f->tag = tag;
    f->alive = 1u;
    f->lo[0] = f->hi[0] = pts[0].x;
    f->lo[1] = f->hi[1] = pts[0].y;
    f->lo[2] = f->hi[2] = pts[0].z;
    for (uint32_t i = 1; i < n; ++i) {
        if (pts[i].x < f->lo[0]) f->lo[0] = pts[i].x;
        if (pts[i].x > f->hi[0]) f->hi[0] = pts[i].x;
        if (pts[i].y < f->lo[1]) f->lo[1] = pts[i].y;
        if (pts[i].y > f->hi[1]) f->hi[1] = pts[i].y;
        if (pts[i].z < f->lo[2]) f->lo[2] = pts[i].z;
        if (pts[i].z > f->hi[2]) f->hi[2] = pts[i].z;
    }
    return fi;
}

static bool scratch_push_cross(csg_scratch_t *s, uint32_t tid) {
    if (s->clen == s->ccap) {
        uint32_t nc = s->ccap ? s->ccap * 2u : 64u;
        uint32_t *nc_arr = (uint32_t *)bobc_realloc(s->ctx, s->cross,
                                                    (size_t)s->ccap * sizeof(uint32_t),
                                                    (size_t)nc * sizeof(uint32_t));
        if (!nc_arr) return false;
        s->cross = nc_arr; s->ccap = nc;
    }
    s->cross[s->clen++] = tid;
    return true;
}

/* Exact crossing test matching Bob's may_cross:
 * 1. Boxes overlap within eps.
 * 2. Poly p is NOT strictly on one side of q's plane (front != behind => false).
 * 3. Tri q either has >= 2 vertices on p's plane OR spans/is coplanar with p's plane. */
static bool poly_may_cross_tri(
    const bobc_v3 *pv, uint32_t pn_cnt, const double plo[3], const double phi[3],
    bobc_v3 pn, double pw,
    const bobc_v3 qv[3], const double qlo[3], const double qhi[3],
    bobc_v3 qn, double qw, double eps)
{
    if (!aabb_overlap(plo, phi, qlo, qhi, eps)) return false;

    bool pf = false, pb = false;
    for (uint32_t i = 0; i < pn_cnt; ++i) {
        double d = v3_dot(qn, pv[i]) - qw;
        if (d > eps) pf = true;
        else if (d < -eps) pb = true;
        if (pf && pb) break;
    }
    if (pf != pb) return false;

    bool qf = false, qb = false;
    int qon = 0;
    for (int i = 0; i < 3; ++i) {
        double d = v3_dot(pn, qv[i]) - pw;
        if (d > eps) qf = true;
        else if (d < -eps) qb = true;
        else qon++;
    }
    return (qon >= 2) || (qf == qb);
}

/* Split convex polygon by plane (pn, pw) with tolerance seps.
 * Returns: 0 = coplanar, 1 = front, 2 = back, 3 = split into out_f & out_b. */
static int split_poly_plane(
    const bobc_v3 *v, uint32_t n, bobc_v3 pn, double pw, double seps,
    bobc_v3 *out_f, uint32_t *nf, bobc_v3 *out_b, uint32_t *nb)
{
    int side[64];
    uint32_t k = n < 64u ? n : 64u;
    int pos = 0, neg = 0;
    for (uint32_t i = 0; i < k; ++i) {
        double d = v3_dot(pn, v[i]) - pw;
        if (d > seps) { side[i] = 1; pos++; }
        else if (d < -seps) { side[i] = -1; neg++; }
        else { side[i] = 0; }
    }
    if (pos == 0 && neg == 0) return 0;
    if (neg == 0) return 1;
    if (pos == 0) return 2;

    uint32_t fi = 0, bi = 0;
    for (uint32_t i = 0; i < k; ++i) {
        uint32_t j = (i + 1u) % k;
        bobc_v3 vi = v[i], vj = v[j];
        int si = side[i], sj = side[j];
        if (si >= 0 && fi < 63u) out_f[fi++] = vi;
        if (si <= 0 && bi < 63u) out_b[bi++] = vi;
        if ((si == 1 && sj == -1) || (si == -1 && sj == 1)) {
            bobc_v3 a = vi, b = vj;
            if (b.x < a.x || (b.x == a.x && (b.y < a.y || (b.y == a.y && b.z < a.z)))) {
                a = vj; b = vi;
            }
            double da = v3_dot(pn, a) - pw;
            double db = v3_dot(pn, b) - pw;
            double denom = da - db;
            double t = fabs(denom) > 1e-18 ? (da / denom) : 0.5;
            if (t < 0.0) t = 0.0; else if (t > 1.0) t = 1.0;
            bobc_v3 mid = v3_lerp(a, b, t);
            if (fi < 63u) out_f[fi++] = mid;
            if (bi < 63u) out_b[bi++] = mid;
        }
    }
    *nf = fi; *nb = bi;
    return 3;
}

static bobc_v3 poly_area_centroid(const bobc_v3 *v, uint32_t n) {
    bobc_v3 c = v3(0, 0, 0);
    double aw = 0.0;
    for (uint32_t i = 1; i + 1u < n; ++i) {
        double ar = v3_len(v3_cross(v3_sub(v[i], v[0]), v3_sub(v[i + 1u], v[0])));
        c = v3_add(c, v3_mul(v3_add(v[0], v3_add(v[i], v[i + 1u])), ar / 3.0));
        aw += ar;
    }
    if (aw > 1e-24) return v3_mul(c, 1.0 / aw);
    for (uint32_t i = 0; i < n; ++i) c = v3_add(c, v[i]);
    return v3_mul(c, 1.0 / (double)n);
}

static void emit_poly_verts(bobc_mesh_t *out, const bobc_v3 *v, uint32_t n, uint8_t tag, bool flip) {
    if (n < 3) return;
    double area2 = 0.0;
    for (uint32_t i = 1; i + 1u < n; ++i) {
        area2 += v3_len(v3_cross(v3_sub(v[i], v[0]), v3_sub(v[i + 1u], v[0])));
    }
    if (area2 < 1e-14) return;
    uint32_t base = out->vert_count;
    for (uint32_t i = 0; i < n; ++i) bobc_mesh_add_vert(out, v[i].x, v[i].y, v[i].z);
    for (uint32_t i = 1; i + 1u < n; ++i) {
        if (!flip) bobc_mesh_add_tri(out, base, base + i, base + i + 1u, tag);
        else       bobc_mesh_add_tri(out, base, base + i + 1u, base + i, tag);
    }
}

static void bvh_collect_crossing(
    const csg_bvh_t *b, const bobc_v3 ptri[3], const double plo[3], const double phi[3],
    bobc_v3 pn, double pw, double eps, csg_scratch_t *sc)
{
    sc->clen = 0;
    sc->near_surface = false;
    if (b->node_count == 0) return;
    const bobc_mesh_t *m = b->mesh;
    uint32_t stack[128];
    int sp = 0;
    stack[sp++] = 0;
    while (sp > 0) {
        const csg_bvh_node_t *nd = &b->nodes[stack[--sp]];
        if (!aabb_overlap(nd->lo, nd->hi, plo, phi, eps)) continue;
        if (nd->count > 0) {
            for (uint32_t i = 0; i < nd->count; ++i) {
                uint32_t t = b->tri_idx[nd->left + i];
                if (!aabb_overlap(&b->t_lo[t * 3], &b->t_hi[t * 3], plo, phi, eps)) continue;
                sc->near_surface = true;
                uint32_t ib0 = m->i0[t], ib1 = m->i1[t], ib2 = m->i2[t];
                bobc_v3 qv[3] = {
                    v3(m->vx[ib0], m->vy[ib0], m->vz[ib0]),
                    v3(m->vx[ib1], m->vy[ib1], m->vz[ib1]),
                    v3(m->vx[ib2], m->vy[ib2], m->vz[ib2])
                };
                if (poly_may_cross_tri(ptri, 3u, plo, phi, pn, pw, qv,
                                       &b->t_lo[t * 3], &b->t_hi[t * 3],
                                       b->t_n[t], b->t_w[t], eps)) {
                    scratch_push_cross(sc, t);
                }
            }
        } else if (sp + 2 <= 128) {
            stack[sp++] = nd->left;
            stack[sp++] = nd->right;
        }
    }
}

/* Split triangle p locally against ONLY its crossing opposing triangles,
 * pruning non-coplanar fragments against q's exact intersection segment AABB on p's plane! */
static void split_local_tri(
    const bobc_v3 ptri[3], bobc_v3 pn, double pw,
    const csg_bvh_t *other_bvh, csg_scratch_t *sc, double eps, double seps)
{
    sc->vlen = 0;
    sc->flen = 0;
    scratch_push_frag(sc, ptri, 3u, FRAG_ON_NONE);

    const bobc_mesh_t *om = other_bvh->mesh;
    double seg_pad = seps * 4.0 + eps * 4.0;
    for (uint32_t ci = 0; ci < sc->clen; ++ci) {
        uint32_t qt = sc->cross[ci];
        uint32_t q0 = om->i0[qt], q1 = om->i1[qt], q2 = om->i2[qt];
        bobc_v3 qv[3] = {
            v3(om->vx[q0], om->vy[q0], om->vz[q0]),
            v3(om->vx[q1], om->vy[q1], om->vz[q1]),
            v3(om->vx[q2], om->vy[q2], om->vz[q2])
        };
        bobc_v3 qn = other_bvh->t_n[qt];
        double qw = other_bvh->t_w[qt];
        const double *qlo = &other_bvh->t_lo[qt * 3];
        const double *qhi = &other_bvh->t_hi[qt * 3];

        /* Precompute q's exact intersection segment with p's plane (pn, pw) */
        double dq[3] = {
            v3_dot(pn, qv[0]) - pw,
            v3_dot(pn, qv[1]) - pw,
            v3_dot(pn, qv[2]) - pw
        };
        bool q_coplanar_p = (fabs(dq[0]) <= eps && fabs(dq[1]) <= eps && fabs(dq[2]) <= eps);
        double slo[3] = { qlo[0], qlo[1], qlo[2] };
        double shi[3] = { qhi[0], qhi[1], qhi[2] };
        if (!q_coplanar_p) {
            bobc_v3 spts[6];
            int sn = 0;
            for (int e = 0; e < 3; ++e) {
                int j = (e + 1) % 3;
                if (fabs(dq[e]) <= eps) {
                    spts[sn++] = qv[e];
                } else if ((dq[e] > eps && dq[j] < -eps) || (dq[e] < -eps && dq[j] > eps)) {
                    double t = dq[e] / (dq[e] - dq[j]);
                    spts[sn++] = v3_lerp(qv[e], qv[j], t);
                }
            }
            if (sn < 2) continue; /* Single-point grazing touch cannot split p */
            slo[0] = shi[0] = spts[0].x;
            slo[1] = shi[1] = spts[0].y;
            slo[2] = shi[2] = spts[0].z;
            for (int k = 1; k < sn; ++k) {
                if (spts[k].x < slo[0]) slo[0] = spts[k].x;
                if (spts[k].x > shi[0]) shi[0] = spts[k].x;
                if (spts[k].y < slo[1]) slo[1] = spts[k].y;
                if (spts[k].y > shi[1]) shi[1] = spts[k].y;
                if (spts[k].z < slo[2]) slo[2] = spts[k].z;
                if (spts[k].z > shi[2]) shi[2] = spts[k].z;
            }
        }

        uint32_t cur_n = sc->flen;
        for (uint32_t fi = 0; fi < cur_n; ++fi) {
            if (!sc->frags[fi].alive) continue;
            if (!aabb_overlap(sc->frags[fi].lo, sc->frags[fi].hi, slo, shi, seg_pad)) continue;

            uint32_t f_off = sc->frags[fi].v_off;
            uint32_t f_cnt = sc->frags[fi].v_cnt;
            uint8_t f_tag = sc->frags[fi].tag;
            if (!poly_may_cross_tri(sc->vpool + f_off, f_cnt,
                                    sc->frags[fi].lo, sc->frags[fi].hi,
                                    pn, pw, qv, slo, shi, qn, qw, eps)) {
                continue;
            }

            /* Coplanar check against q's plane */
            double maxd = 0.0;
            for (uint32_t k = 0; k < f_cnt; ++k) {
                double d = fabs(v3_dot(qn, sc->vpool[f_off + k]) - qw);
                if (d > maxd) maxd = d;
            }
            if (maxd <= eps) {
                sc->had_coplanar = true;
                if (f_tag != FRAG_ON_NONE) continue;
                /* Clip coplanar fragment against q's 3 outward edge planes */
                bobc_v3 cur_in[64];
                uint32_t cur_in_n = f_cnt < 64u ? f_cnt : 64u;
                memcpy(cur_in, sc->vpool + f_off, (size_t)cur_in_n * sizeof(bobc_v3));
                sc->frags[fi].alive = 0u;
                bool has_in = true;
                for (int e = 0; e < 3 && has_in; ++e) {
                    bobc_v3 ea = qv[e], eb = qv[(e + 1) % 3];
                    bobc_v3 en = v3_cross(v3_sub(eb, ea), qn);
                    double el = v3_len(en);
                    if (el < 1e-16) continue;
                    en = v3_mul(en, 1.0 / el);
                    double ew = v3_dot(en, ea);
                    bobc_v3 fv[64], bv[64];
                    uint32_t fvn = 0, bvn = 0;
                    int sp = split_poly_plane(cur_in, cur_in_n, en, ew, seps, fv, &fvn, bv, &bvn);
                    if (sp == 0 || sp == 1) {
                        scratch_push_frag(sc, cur_in, cur_in_n, FRAG_ON_NONE);
                        has_in = false;
                    } else if (sp == 2) {
                        /* Wholly inside this edge */
                    } else {
                        if (fvn >= 3u) scratch_push_frag(sc, fv, fvn, FRAG_ON_NONE);
                        if (bvn >= 3u) {
                            memcpy(cur_in, bv, (size_t)bvn * sizeof(bobc_v3));
                            cur_in_n = bvn;
                        } else {
                            has_in = false;
                        }
                    }
                }
                if (has_in && cur_in_n >= 3u) {
                    uint8_t ctag = (v3_dot(pn, qn) > 0.0) ? FRAG_ON_SAME : FRAG_ON_OPP;
                    scratch_push_frag(sc, cur_in, cur_in_n, ctag);
                }
            } else {
                /* Non-coplanar: split fragment by q's plane */
                bobc_v3 fv[64], bv[64];
                uint32_t fvn = 0, bvn = 0;
                int sp = split_poly_plane(sc->vpool + f_off, f_cnt, qn, qw, seps, fv, &fvn, bv, &bvn);
                if (sp == 3) {
                    sc->frags[fi].alive = 0u;
                    if (fvn >= 3u) scratch_push_frag(sc, fv, fvn, f_tag);
                    if (bvn >= 3u) scratch_push_frag(sc, bv, bvn, f_tag);
                }
            }
        }
    }
}

/* =========================================================================
 * Exact 2D Face-Region Cutting (csg_face_region)
 * Computes exact intersection segments of crossing triangles on triangle p's
 * plane, cancels coplanar interior edges, splits p's boundary, chains loops,
 * and triangulates via O(N) spatial-grid ear-clipping + Eberly hole bridging.
 * Returns false on any degenerate/pinch case so split_local_tri handles it.
 * ========================================================================= */

typedef struct {
    bobc_v3 a, b;
} csg_seg3_t;

typedef struct {
    double t;
    bobc_v3 p;
} csg_edge_hit_t;

static bool csg_face_region_emit(
    const bobc_v3 ptri[3], bobc_v3 pn, double pw,
    const csg_bvh_t *other_bvh, const csg_scratch_t *sc,
    bool keep_out, bool keep_same, bool keep_opp,
    double eps, double tol, uint8_t tag, bool flip,
    bobc_mesh_t *out)
{
    bobc_ctx_t *ctx = out->ctx;
    const bobc_mesh_t *om = other_bvh->mesh;

    /* Outward edge normals of triangle p in p's plane */
    bobc_v3 en[3];
    double ew[3], elen2[3];
    for (int e = 0; e < 3; ++e) {
        bobc_v3 ea = ptri[e], eb = ptri[(e + 1) % 3];
        bobc_v3 d = v3_sub(eb, ea);
        elen2[e] = v3_len2(d);
        if (elen2[e] < 1e-22) return false;
        bobc_v3 n = v3_cross(d, pn);
        double nl = v3_len(n);
        if (nl < 1e-18) return false;
        en[e] = v3_mul(n, 1.0 / nl);
        ew[e] = v3_dot(en[e], ea);
    }

    /* Stack fast-path buffers eliminate 15+ malloc/free calls per crossing triangle (huge win on musl!) */
    csg_seg3_t cands_stk[64];
    uint32_t   caps_stk[64];
    uint32_t cand_cap = sc->clen * 3u + 4u;
    bool cands_heap = (cand_cap > 64u);
    bool caps_heap  = (sc->clen > 64u);
    csg_seg3_t *cands = cands_heap ? (csg_seg3_t *)bobc_alloc(ctx, (size_t)cand_cap * sizeof(csg_seg3_t)) : cands_stk;
    uint32_t   *caps  = caps_heap  ? (uint32_t *)bobc_alloc(ctx, (size_t)(sc->clen + 4u) * sizeof(uint32_t)) : caps_stk;
    if (!cands || !caps) {
        if (cands_heap && cands) bobc_free(ctx, cands, (size_t)cand_cap * sizeof(csg_seg3_t));
        if (caps_heap && caps)   bobc_free(ctx, caps, (size_t)(sc->clen + 4u) * sizeof(uint32_t));
        return false;
    }
    uint32_t cand_n = 0, caps_n = 0;

    for (uint32_t ci = 0; ci < sc->clen; ++ci) {
        uint32_t qt = sc->cross[ci];
        uint32_t q0 = om->i0[qt], q1 = om->i1[qt], q2 = om->i2[qt];
        bobc_v3 qv[3] = {
            v3(om->vx[q0], om->vy[q0], om->vz[q0]),
            v3(om->vx[q1], om->vy[q1], om->vz[q1]),
            v3(om->vx[q2], om->vy[q2], om->vz[q2])
        };
        bobc_v3 qn = other_bvh->t_n[qt];
        double dq[3] = {
            v3_dot(pn, qv[0]) - pw,
            v3_dot(pn, qv[1]) - pw,
            v3_dot(pn, qv[2]) - pw
        };
        if (fabs(dq[0]) <= eps && fabs(dq[1]) <= eps && fabs(dq[2]) <= eps) {
            bool same = (v3_dot(qn, pn) > 0.0);
            bool sym_keep = same ? keep_out : !keep_out;
            bool want_keep = same ? keep_same : keep_opp;
            if (want_keep == sym_keep) {
                /* Upward-perturbed crossing segments already assign the exact keep state */
                caps[caps_n++] = qt;
                continue;
            }
            /* Coplanar keep-state flip: delegate cleanly to exact plane-splitting + coplanar classifier */
            if (cands_heap) bobc_free(ctx, cands, (size_t)cand_cap * sizeof(csg_seg3_t));
            if (caps_heap)  bobc_free(ctx, caps, (size_t)(sc->clen + 4u) * sizeof(uint32_t));
            return false;
        }
        /* Symbolic upward perturbation of p's plane: on-plane vertices count as below */
        bobc_v3 spts[4];
        int sn = 0;
        for (int e = 0; e < 3; ++e) {
            int j = (e + 1) % 3;
            bool a_up = (dq[e] > eps);
            bool b_up = (dq[j] > eps);
            if (a_up != b_up) {
                int below = a_up ? j : e;
                bobc_v3 pt;
                if (fabs(dq[below]) <= eps) {
                    pt = qv[below];
                } else {
                    double t = dq[e] / (dq[e] - dq[j]);
                    pt = v3_lerp(qv[e], qv[j], t);
                }
                if (sn < 4) spts[sn++] = pt;
            }
        }
        if (sn != 2) continue;
        bobc_v3 s0 = spts[0], s1 = spts[1];
        bobc_v3 dir = v3_cross(qn, pn);
        if (!keep_out) dir = v3_neg(dir);
        if (v3_dot(v3_sub(s1, s0), dir) < 0.0) {
            bobc_v3 tmp = s0; s0 = s1; s1 = tmp;
        }
        cands[cand_n].a = s0;
        cands[cand_n].b = s1;
        cand_n++;
    }

    csg_seg3_t segs_stk[96];
    csg_seg3_t along_stk[64];
    csg_edge_hit_t ins_stk[3][32];
    uint32_t seg_cap = cand_n + 24u;
    bool segs_heap  = (seg_cap > 96u);
    if (!segs_heap) seg_cap = 96u;
    bool along_heap = (cand_n > 64u);
    uint32_t ins_cap = cand_n * 2u + 4u;
    bool ins_heap   = (ins_cap > 32u);
    if (!ins_heap) ins_cap = 32u;

    csg_seg3_t *segs  = segs_heap  ? (csg_seg3_t *)bobc_alloc(ctx, (size_t)seg_cap * sizeof(csg_seg3_t)) : segs_stk;
    csg_seg3_t *along = along_heap ? (csg_seg3_t *)bobc_alloc(ctx, (size_t)(cand_n + 8u) * sizeof(csg_seg3_t)) : along_stk;
    csg_edge_hit_t *ins[3] = { ins_stk[0], ins_stk[1], ins_stk[2] };
    uint32_t ins_n[3] = { 0, 0, 0 };
    bool ok = (segs != NULL && along != NULL);
    if (ins_heap) {
        for (int e = 0; e < 3; ++e) ins[e] = NULL;
        for (int e = 0; e < 3 && ok; ++e) {
            ins[e] = (csg_edge_hit_t *)bobc_alloc(ctx, (size_t)ins_cap * sizeof(csg_edge_hit_t));
            if (!ins[e]) ok = false;
        }
    }

    uint32_t seg_n = 0, along_n = 0;
    for (uint32_t ci = 0; ci < cand_n && ok; ++ci) {
        bobc_v3 s0 = cands[ci].a, s1 = cands[ci].b;
        bobc_v3 dv = v3_sub(s1, s0);
        double t0 = 0.0, t1 = 1.0;
        bool empty = false;
        for (int e = 0; e < 3; ++e) {
            double f0 = v3_dot(en[e], s0) - ew[e];
            double fd = v3_dot(en[e], dv);
            if (fabs(fd) < 1e-30) {
                if (f0 > tol) { empty = true; break; }
            } else {
                double t = -f0 / fd;
                if (fd > 0.0) { if (t < t1) t1 = t; }
                else          { if (t > t0) t0 = t; }
            }
        }
        if (empty || t1 <= t0) continue;
        bobc_v3 a = v3_add(s0, v3_mul(dv, t0));
        bobc_v3 b = v3_add(s0, v3_mul(dv, t1));
        if (v3_len(v3_sub(b, a)) <= tol) continue;

        bool runs_along = false;
        for (int e = 0; e < 3; ++e) {
            double da = fabs(v3_dot(en[e], a) - ew[e]);
            double db = fabs(v3_dot(en[e], b) - ew[e]);
            bobc_v3 ea = ptri[e], ed = v3_sub(ptri[(e + 1) % 3], ea);
            if (da <= tol && ins_n[e] < ins_cap) {
                double tp = v3_dot(v3_sub(a, ea), ed) / elen2[e];
                if (tp >= -1e-4 && tp <= 1.0 + 1e-4) {
                    ins[e][ins_n[e]].t = tp;
                    ins[e][ins_n[e]].p = a;
                    ins_n[e]++;
                }
            }
            if (db <= tol && ins_n[e] < ins_cap) {
                double tp = v3_dot(v3_sub(b, ea), ed) / elen2[e];
                if (tp >= -1e-4 && tp <= 1.0 + 1e-4) {
                    ins[e][ins_n[e]].t = tp;
                    ins[e][ins_n[e]].p = b;
                    ins_n[e]++;
                }
            }
            if (da <= tol && db <= tol) {
                runs_along = true;
            }
        }
        if (runs_along) {
            along[along_n].a = a;
            along[along_n].b = b;
            along_n++;
        } else {
            segs[seg_n].a = a;
            segs[seg_n].b = b;
            seg_n++;
        }
    }

    if (cands_heap) bobc_free(ctx, cands, (size_t)cand_cap * sizeof(csg_seg3_t));

    if (!ok) {
        if (caps_heap)  bobc_free(ctx, caps, (size_t)(sc->clen + 4u) * sizeof(uint32_t));
        if (segs_heap && segs)   bobc_free(ctx, segs, (size_t)seg_cap * sizeof(csg_seg3_t));
        if (along_heap && along) bobc_free(ctx, along, (size_t)(cand_n + 8u) * sizeof(csg_seg3_t));
        if (ins_heap) for (int e = 0; e < 3; ++e) if (ins[e]) bobc_free(ctx, ins[e], (size_t)ins_cap * sizeof(csg_edge_hit_t));
        return false;
    }

    if (seg_n == 0 && along_n == 0) {
        bobc_v3 cen = v3_mul(v3_add(ptri[0], v3_add(ptri[1], ptri[2])), 1.0 / 3.0);
        bool determined = false, keep = false;
        for (uint32_t ki = 0; ki < caps_n; ++ki) {
            uint32_t qt = caps[ki];
            uint32_t q0 = om->i0[qt], q1 = om->i1[qt], q2 = om->i2[qt];
            if (point_in_tri3d(cen,
                    v3(om->vx[q0], om->vy[q0], om->vz[q0]),
                    v3(om->vx[q1], om->vy[q1], om->vz[q1]),
                    v3(om->vx[q2], om->vy[q2], om->vz[q2]),
                    other_bvh->t_n[qt])) {
                keep = (v3_dot(other_bvh->t_n[qt], pn) > 0.0) ? keep_same : keep_opp;
                determined = true;
                break;
            }
        }
        if (!determined) {
            int cls = csg_classify_point(other_bvh, v3_add(cen, v3_mul(pn, eps * 2.0)), pn, false);
            keep = ((cls > 0) == keep_out);
        }
        if (keep) emit_poly_verts(out, ptri, 3u, tag, flip);
        if (caps_heap)  bobc_free(ctx, caps, (size_t)(sc->clen + 4u) * sizeof(uint32_t));
        if (segs_heap)  bobc_free(ctx, segs, (size_t)seg_cap * sizeof(csg_seg3_t));
        if (along_heap) bobc_free(ctx, along, (size_t)(cand_n + 8u) * sizeof(csg_seg3_t));
        if (ins_heap) for (int e = 0; e < 3; ++e) bobc_free(ctx, ins[e], (size_t)ins_cap * sizeof(csg_edge_hit_t));
        return true;
    }

    /* Split p's 3 boundary edges at sorted intersection points and keep valid pieces */
    for (int e = 0; e < 3 && ok; ++e) {
        uint32_t hn = ins_n[e];
        for (uint32_t a = 1; a < hn; ++a) {
            csg_edge_hit_t key = ins[e][a];
            uint32_t b = a;
            while (b > 0 && ins[e][b - 1u].t > key.t) {
                ins[e][b] = ins[e][b - 1u];
                b--;
            }
            ins[e][b] = key;
        }
        bobc_v3 prev = ptri[e];
        bobc_v3 endp = ptri[(e + 1) % 3];
        bobc_v3 edge_dir = v3_sub(endp, prev);
        for (uint32_t idx = 0; idx <= hn; ++idx) {
            bobc_v3 nxt = (idx < hn) ? ins[e][idx].p : endp;
            if (v3_len(v3_sub(nxt, prev)) <= tol) continue;
            bobc_v3 mid = v3_mul(v3_add(prev, nxt), 0.5);
            double way = 0.0;
            for (uint32_t ai = 0; ai < along_n; ++ai) {
                bobc_v3 ad = v3_sub(along[ai].b, along[ai].a);
                double ad2 = v3_len2(ad);
                if (ad2 <= 1e-22) continue;
                if (v3_len2(v3_cross(v3_sub(mid, along[ai].a), ad)) <= tol * tol * ad2 &&
                    v3_dot(v3_sub(mid, along[ai].a), v3_sub(mid, along[ai].b)) < 0.0) {
                    way += (v3_dot(ad, edge_dir) > 0.0) ? 1.0 : -1.0;
                }
            }
            bool keep = false;
            if (way != 0.0) {
                keep = (way > 0.0);
            } else {
                bobc_v3 probe = v3_sub(mid, v3_mul(en[e], tol * 2.0));
                bool determined = false;
                for (uint32_t ki = 0; ki < caps_n; ++ki) {
                    uint32_t qt = caps[ki];
                    uint32_t q0 = om->i0[qt], q1 = om->i1[qt], q2 = om->i2[qt];
                    if (point_in_tri3d(probe,
                            v3(om->vx[q0], om->vy[q0], om->vz[q0]),
                            v3(om->vx[q1], om->vy[q1], om->vz[q1]),
                            v3(om->vx[q2], om->vy[q2], om->vz[q2]),
                            other_bvh->t_n[qt])) {
                        keep = (v3_dot(other_bvh->t_n[qt], pn) > 0.0) ? keep_same : keep_opp;
                        determined = true;
                        break;
                    }
                }
                if (!determined) {
                    int cls = csg_classify_point(other_bvh, v3_add(probe, v3_mul(pn, eps * 2.0)), pn, false);
                    keep = ((cls > 0) == keep_out);
                }
            }
            if (keep) {
                if (seg_n == seg_cap) {
                    uint32_t nc = seg_cap * 2u;
                    csg_seg3_t *ns = segs_heap
                        ? (csg_seg3_t *)bobc_realloc(ctx, segs, (size_t)seg_cap * sizeof(csg_seg3_t), (size_t)nc * sizeof(csg_seg3_t))
                        : (csg_seg3_t *)bobc_alloc(ctx, (size_t)nc * sizeof(csg_seg3_t));
                    if (!ns) { ok = false; break; }
                    if (!segs_heap) memcpy(ns, segs, (size_t)seg_n * sizeof(csg_seg3_t));
                    segs = ns; seg_cap = nc; segs_heap = true;
                }
                segs[seg_n].a = prev;
                segs[seg_n].b = nxt;
                seg_n++;
            }
            prev = nxt;
        }
    }

    if (caps_heap)  bobc_free(ctx, caps, (size_t)(sc->clen + 4u) * sizeof(uint32_t));
    if (along_heap) bobc_free(ctx, along, (size_t)(cand_n + 8u) * sizeof(csg_seg3_t));
    if (ins_heap) for (int e = 0; e < 3; ++e) bobc_free(ctx, ins[e], (size_t)ins_cap * sizeof(csg_edge_hit_t));
    if (!ok) {
        if (segs_heap) bobc_free(ctx, segs, (size_t)seg_cap * sizeof(csg_seg3_t));
        return false;
    }

    /* Weld segment endpoints within tol (stack fast path for <= 64 segs; spatial hash for >= 48) */
    bobc_v3  wpts_stk[128];
    uint64_t ek_stk[128];
    uint32_t max_v = seg_n * 2u + 4u;
    bool wpts_heap = (max_v > 128u);
    bool ek_heap   = (seg_n + 1u > 128u);
    bobc_v3  *wpts = wpts_heap ? (bobc_v3 *)bobc_alloc(ctx, (size_t)max_v * sizeof(bobc_v3)) : wpts_stk;
    uint64_t *ek   = ek_heap   ? (uint64_t *)bobc_alloc(ctx, (size_t)(seg_n + 1u) * sizeof(uint64_t)) : ek_stk;
    if (!wpts || !ek) {
        if (wpts_heap && wpts) bobc_free(ctx, wpts, (size_t)max_v * sizeof(bobc_v3));
        if (ek_heap && ek)     bobc_free(ctx, ek, (size_t)(seg_n + 1u) * sizeof(uint64_t));
        if (segs_heap) bobc_free(ctx, segs, (size_t)seg_cap * sizeof(csg_seg3_t));
        return false;
    }

    uint32_t nv = 0, ekn = 0;
    double tol2 = tol * tol;
    bool use_hash = (seg_n >= 48u);
    uint32_t hcap = 0, hmask = 0;
    int32_t *hhead = NULL, *hnext = NULL;
    if (use_hash) {
        hcap = 64u;
        while (hcap < max_v * 2u) hcap <<= 1u;
        hmask = hcap - 1u;
        hhead = (int32_t *)bobc_alloc(ctx, (size_t)hcap * sizeof(int32_t));
        hnext = (int32_t *)bobc_alloc(ctx, (size_t)max_v * sizeof(int32_t));
        if (!hhead || !hnext) {
            if (hhead) bobc_free(ctx, hhead, (size_t)hcap * sizeof(int32_t));
            if (hnext) bobc_free(ctx, hnext, (size_t)max_v * sizeof(int32_t));
            hhead = NULL; hnext = NULL; use_hash = false;
        } else {
            for (uint32_t i = 0; i < hcap; ++i) hhead[i] = -1;
        }
    }

    double inv_cell = (tol > 1e-15) ? (0.499 / tol) : 1e12;
    for (uint32_t si = 0; si < seg_n; ++si) {
        uint32_t ends[2];
        bobc_v3 ep[2] = { segs[si].a, segs[si].b };
        for (int k = 0; k < 2; ++k) {
            bobc_v3 p = ep[k];
            uint32_t found = UINT32_MAX;
            if (!use_hash) {
                for (uint32_t vi = 0; vi < nv; ++vi) {
                    if (v3_len2(v3_sub(wpts[vi], p)) <= tol2) { found = vi; break; }
                }
            } else {
                double sx = p.x * inv_cell, sy = p.y * inv_cell, sz = p.z * inv_cell;
                int64_t bx = (int64_t)floor(sx), by = (int64_t)floor(sy), bz = (int64_t)floor(sz);
                int64_t ox = (sx - (double)bx < 0.5) ? -1 : 1;
                int64_t oy = (sy - (double)by < 0.5) ? -1 : 1;
                int64_t oz = (sz - (double)bz < 0.5) ? -1 : 1;
                int64_t xs[2] = { bx, bx + ox }, ys[2] = { by, by + oy }, zs[2] = { bz, bz + oz };
                for (int ix = 0; ix < 2 && found == UINT32_MAX; ++ix) {
                    for (int iy = 0; iy < 2 && found == UINT32_MAX; ++iy) {
                        for (int iz = 0; iz < 2 && found == UINT32_MAX; ++iz) {
                            uint64_t h = (uint64_t)xs[ix] * 73856093ULL ^
                                         (uint64_t)ys[iy] * 19349663ULL ^
                                         (uint64_t)zs[iz] * 83492791ULL;
                            for (int32_t cur = hhead[h & hmask]; cur >= 0; cur = hnext[cur]) {
                                if (v3_len2(v3_sub(wpts[cur], p)) <= tol2) { found = (uint32_t)cur; break; }
                            }
                        }
                    }
                }
                if (found == UINT32_MAX) {
                    found = nv++;
                    wpts[found] = p;
                    uint64_t h = (uint64_t)bx * 73856093ULL ^
                                 (uint64_t)by * 19349663ULL ^
                                 (uint64_t)bz * 83492791ULL;
                    uint32_t slot = (uint32_t)(h & hmask);
                    hnext[found] = hhead[slot];
                    hhead[slot] = (int32_t)found;
                }
            }
            if (!use_hash && found == UINT32_MAX) {
                found = nv++;
                wpts[found] = p;
            }
            ends[k] = found;
        }
        if (ends[0] != ends[1]) {
            ek[ekn++] = ((uint64_t)ends[0] << 32) | (uint64_t)ends[1];
        }
    }
    if (hhead) bobc_free(ctx, hhead, (size_t)hcap * sizeof(int32_t));
    if (hnext) bobc_free(ctx, hnext, (size_t)max_v * sizeof(int32_t));
    if (segs_heap) bobc_free(ctx, segs, (size_t)seg_cap * sizeof(csg_seg3_t));

    /* Sort & dedup directed edge keys */
    for (uint32_t gap = ekn >> 1u; gap > 0; gap >>= 1u) {
        for (uint32_t i = gap; i < ekn; ++i) {
            uint64_t tmp = ek[i];
            uint32_t j = i;
            while (j >= gap && ek[j - gap] > tmp) { ek[j] = ek[j - gap]; j -= gap; }
            ek[j] = tmp;
        }
    }
    uint32_t uek = 0;
    for (uint32_t i = 0; i < ekn; ++i) {
        if (uek == 0 || ek[i] != ek[uek - 1u]) ek[uek++] = ek[i];
    }

    uint32_t de_a_stk[128], de_b_stk[128], next_v_stk[128], indeg_stk[128];
    bool de_heap = (uek + 1u > 128u);
    bool v_heap  = (nv + 1u > 128u);
    uint32_t *de_a   = de_heap ? (uint32_t *)bobc_alloc(ctx, (size_t)(uek + 1u) * sizeof(uint32_t)) : de_a_stk;
    uint32_t *de_b   = de_heap ? (uint32_t *)bobc_alloc(ctx, (size_t)(uek + 1u) * sizeof(uint32_t)) : de_b_stk;
    uint32_t *next_v = v_heap  ? (uint32_t *)bobc_alloc(ctx, (size_t)(nv + 1u) * sizeof(uint32_t)) : next_v_stk;
    uint32_t *indeg  = v_heap  ? (uint32_t *)bobc_calloc(ctx, (size_t)(nv + 1u), sizeof(uint32_t)) : indeg_stk;
    if (!de_a || !de_b || !next_v || !indeg) {
        if (de_heap && de_a)   bobc_free(ctx, de_a, (size_t)(uek + 1u) * sizeof(uint32_t));
        if (de_heap && de_b)   bobc_free(ctx, de_b, (size_t)(uek + 1u) * sizeof(uint32_t));
        if (v_heap && next_v)  bobc_free(ctx, next_v, (size_t)(nv + 1u) * sizeof(uint32_t));
        if (v_heap && indeg)   bobc_free(ctx, indeg, (size_t)(nv + 1u) * sizeof(uint32_t));
        if (wpts_heap) bobc_free(ctx, wpts, (size_t)max_v * sizeof(bobc_v3));
        if (ek_heap)   bobc_free(ctx, ek, (size_t)(seg_n + 1u) * sizeof(uint64_t));
        return false;
    }
    if (!v_heap) memset(indeg, 0, (size_t)nv * sizeof(uint32_t));

    uint32_t den = 0;
    for (uint32_t i = 0; i < uek; ++i) {
        uint32_t a = (uint32_t)(ek[i] >> 32), b = (uint32_t)(ek[i] & 0xffffffffu);
        uint64_t rev = ((uint64_t)b << 32) | (uint64_t)a;
        uint32_t lo = 0, hi = uek;
        bool has_rev = false;
        while (lo < hi) {
            uint32_t mid = lo + ((hi - lo) >> 1u);
            if (ek[mid] < rev) lo = mid + 1u;
            else if (ek[mid] > rev) hi = mid;
            else { has_rev = true; break; }
        }
        if (!has_rev) {
            de_a[den] = a; de_b[den] = b; den++;
        }
    }
    if (ek_heap) bobc_free(ctx, ek, (size_t)(seg_n + 1u) * sizeof(uint64_t));

    if (den == 0) {
        if (de_heap) { bobc_free(ctx, de_a, (size_t)(uek + 1u) * sizeof(uint32_t)); bobc_free(ctx, de_b, (size_t)(uek + 1u) * sizeof(uint32_t)); }
        if (v_heap)  { bobc_free(ctx, next_v, (size_t)(nv + 1u) * sizeof(uint32_t)); bobc_free(ctx, indeg, (size_t)(nv + 1u) * sizeof(uint32_t)); }
        if (wpts_heap) bobc_free(ctx, wpts, (size_t)max_v * sizeof(bobc_v3));
        return true;
    }

    for (uint32_t i = 0; i < nv; ++i) next_v[i] = UINT32_MAX;
    bool simple = true;
    for (uint32_t i = 0; i < den; ++i) {
        if (next_v[de_a[i]] != UINT32_MAX) { simple = false; break; }
        next_v[de_a[i]] = de_b[i];
        indeg[de_b[i]]++;
    }
    for (uint32_t i = 0; i < den && simple; ++i) {
        if (indeg[de_a[i]] != 1u) simple = false;
    }
    if (v_heap) bobc_free(ctx, indeg, (size_t)(nv + 1u) * sizeof(uint32_t));

    if (!simple) {
        if (de_heap) { bobc_free(ctx, de_a, (size_t)(uek + 1u) * sizeof(uint32_t)); bobc_free(ctx, de_b, (size_t)(uek + 1u) * sizeof(uint32_t)); }
        if (v_heap)  bobc_free(ctx, next_v, (size_t)(nv + 1u) * sizeof(uint32_t));
        if (wpts_heap) bobc_free(ctx, wpts, (size_t)max_v * sizeof(bobc_v3));
        return false;
    }

    /* Walk closed loops */
    uint8_t  vis_stk[128];
    uint32_t lvids_stk[128], loffs_stk[128], llens_stk[128];
    bool loop_heap = (den + 1u > 128u);
    uint8_t  *vis   = v_heap    ? (uint8_t *)bobc_calloc(ctx, (size_t)(nv + 1u), sizeof(uint8_t)) : vis_stk;
    uint32_t *lvids = loop_heap ? (uint32_t *)bobc_alloc(ctx, (size_t)(den + 1u) * sizeof(uint32_t)) : lvids_stk;
    uint32_t *loffs = loop_heap ? (uint32_t *)bobc_alloc(ctx, (size_t)(den + 1u) * sizeof(uint32_t)) : loffs_stk;
    uint32_t *llens = loop_heap ? (uint32_t *)bobc_alloc(ctx, (size_t)(den + 1u) * sizeof(uint32_t)) : llens_stk;
    bool walked = (vis && lvids && loffs && llens);
    if (!v_heap && vis) memset(vis, 0, (size_t)nv);
    uint32_t nloops = 0, lv_n = 0;

    for (uint32_t i = 0; i < den && walked; ++i) {
        uint32_t start = de_a[i];
        if (vis[start]) continue;
        uint32_t off = lv_n;
        uint32_t cur = start;
        uint32_t steps = 0;
        while (!vis[cur]) {
            vis[cur] = 1u;
            if (lv_n >= den) { walked = false; break; }
            lvids[lv_n++] = cur;
            cur = next_v[cur];
            if (cur == UINT32_MAX) { walked = false; break; }
            steps++;
            if (cur == start) break;
        }
        if (!walked || cur != start || steps < 3u) { walked = false; break; }
        loffs[nloops] = off;
        llens[nloops] = steps;
        nloops++;
    }

    if (de_heap) { bobc_free(ctx, de_a, (size_t)(uek + 1u) * sizeof(uint32_t)); bobc_free(ctx, de_b, (size_t)(uek + 1u) * sizeof(uint32_t)); }
    if (v_heap)  { bobc_free(ctx, next_v, (size_t)(nv + 1u) * sizeof(uint32_t)); if (vis) bobc_free(ctx, vis, (size_t)(nv + 1u)); }

    bool emitted = false;
    if (walked && nloops > 0) {
        /* Fast path: single convex CCW loop -> direct fan without ear clipping */
        if (nloops == 1u && llens[0] >= 3u) {
            uint32_t ln = llens[0];
            bool convex_ccw = true;
            double area_z = 0.0;
            bobc_v3 ref = wpts[lvids[0]];
            for (uint32_t k = 0; k < ln; ++k) {
                bobc_v3 pa = wpts[lvids[k]];
                bobc_v3 pb = wpts[lvids[(k + 1u) % ln]];
                bobc_v3 pc = wpts[lvids[(k + 2u) % ln]];
                double turn = v3_dot(v3_cross(v3_sub(pb, pa), v3_sub(pc, pb)), pn);
                if (turn < -1e-12) { convex_ccw = false; break; }
                if (k >= 1u && k + 1u < ln) {
                    area_z += v3_dot(v3_cross(v3_sub(pa, ref), v3_sub(pb, ref)), pn);
                }
            }
            if (convex_ccw && area_z > 1e-14) {
                uint32_t base = out->vert_count;
                for (uint32_t k = 0; k < ln; ++k) {
                    bobc_v3 p = wpts[lvids[k]];
                    bobc_mesh_add_vert(out, p.x, p.y, p.z);
                }
                for (uint32_t k = 1; k + 1u < ln; ++k) {
                    if (!flip) bobc_mesh_add_tri(out, base, base + k, base + k + 1u, tag);
                    else       bobc_mesh_add_tri(out, base, base + k + 1u, base + k, tag);
                }
                emitted = true;
            } else if (ln <= 32u) {
                /* Zero-malloc stack ear-clipper for small non-convex single loops (avoids 16+ malloc/free!) */
                bobc_v3 bx = v3_norm(v3_sub(ptri[1], ptri[0]));
                bobc_v3 by = v3_cross(pn, bx);
                bobc_v2 lp[32];
                uint32_t ring[32];
                double area2 = 0.0;
                for (uint32_t k = 0; k < ln; ++k) {
                    bobc_v3 rel = v3_sub(wpts[lvids[k]], ptri[0]);
                    lp[k].x = v3_dot(rel, bx);
                    lp[k].y = v3_dot(rel, by);
                    ring[k] = k;
                }
                for (uint32_t k = 0; k < ln; ++k) {
                    uint32_t kn = (k + 1u) % ln;
                    area2 += lp[k].x * lp[kn].y - lp[kn].x * lp[k].y;
                }
                if (area2 > 1e-14) {
                    uint32_t tri_idx[96];
                    uint32_t tn = 0, rem = ln;
                    uint32_t guard = ln * ln + 8u;
                    while (rem > 3u && guard-- > 0u) {
                        bool clipped = false;
                        for (uint32_t i = 0; i < rem; ++i) {
                            uint32_t ia = ring[(i + rem - 1u) % rem];
                            uint32_t ib = ring[i];
                            uint32_t ic = ring[(i + 1u) % rem];
                            bobc_v2 a = lp[ia], b = lp[ib], c = lp[ic];
                            double cr = (b.x - a.x) * (c.y - a.y) - (b.y - a.y) * (c.x - a.x);
                            if (cr <= 1e-14) continue;
                            bool ear = true;
                            for (uint32_t j = 0; j < rem; ++j) {
                                uint32_t ij = ring[j];
                                if (ij == ia || ij == ib || ij == ic) continue;
                                bobc_v2 p = lp[ij];
                                double c0 = (b.x - a.x) * (p.y - a.y) - (b.y - a.y) * (p.x - a.x);
                                double c1 = (c.x - b.x) * (p.y - b.y) - (c.y - b.y) * (p.x - b.x);
                                double c2 = (a.x - c.x) * (p.y - c.y) - (a.y - c.y) * (p.x - c.x);
                                if (c0 >= -1e-12 && c1 >= -1e-12 && c2 >= -1e-12) { ear = false; break; }
                            }
                            if (ear) {
                                tri_idx[tn * 3u + 0u] = ia;
                                tri_idx[tn * 3u + 1u] = ib;
                                tri_idx[tn * 3u + 2u] = ic;
                                tn++;
                                for (uint32_t j = i; j + 1u < rem; ++j) ring[j] = ring[j + 1u];
                                rem--;
                                clipped = true;
                                break;
                            }
                        }
                        if (!clipped) break;
                    }
                    if (rem == 3u) {
                        tri_idx[tn * 3u + 0u] = ring[0];
                        tri_idx[tn * 3u + 1u] = ring[1];
                        tri_idx[tn * 3u + 2u] = ring[2];
                        tn++;
                        uint32_t base = out->vert_count;
                        for (uint32_t k = 0; k < ln; ++k) {
                            bobc_v3 p = wpts[lvids[k]];
                            bobc_mesh_add_vert(out, p.x, p.y, p.z);
                        }
                        for (uint32_t t = 0; t < tn; ++t) {
                            uint32_t i0 = tri_idx[t * 3u + 0u], i1 = tri_idx[t * 3u + 1u], i2 = tri_idx[t * 3u + 2u];
                            if (!flip) bobc_mesh_add_tri(out, base + i0, base + i1, base + i2, tag);
                            else       bobc_mesh_add_tri(out, base + i0, base + i2, base + i1, tag);
                        }
                        emitted = true;
                    }
                }
            }
        }
        if (!emitted) {
            bobc_v3 bx = v3_norm(v3_sub(ptri[1], ptri[0]));
            bobc_v3 by = v3_cross(pn, bx);
            bobc_v2 pts2d_stk[128];
            uint32_t vmap_stk[128];
            bobc_v2 *pts2d = v_heap ? (bobc_v2 *)bobc_alloc(ctx, (size_t)nv * sizeof(bobc_v2)) : pts2d_stk;
            if (pts2d) {
                for (uint32_t vi = 0; vi < nv; ++vi) {
                    bobc_v3 rel = v3_sub(wpts[vi], ptri[0]);
                    pts2d[vi].x = v3_dot(rel, bx);
                    pts2d[vi].y = v3_dot(rel, by);
                }
                uint32_t *tris = NULL, tn = 0;
                size_t tbytes = 0;
                if (bobc_triangulate_indexed_loops_2d(ctx, pts2d, lvids, loffs, llens, nloops,
                                                     &tris, &tn, &tbytes)) {
                    uint32_t *vmap = v_heap ? (uint32_t *)bobc_alloc(ctx, (size_t)nv * sizeof(uint32_t)) : vmap_stk;
                    if (vmap) {
                        for (uint32_t vi = 0; vi < nv; ++vi) vmap[vi] = UINT32_MAX;
                        for (uint32_t t = 0; t < tn; ++t) {
                            uint32_t idx3[3] = { tris[t * 3 + 0], tris[t * 3 + 1], tris[t * 3 + 2] };
                            bobc_v3 a = wpts[idx3[0]], b = wpts[idx3[1]], c = wpts[idx3[2]];
                            if (v3_len(v3_cross(v3_sub(b, a), v3_sub(c, a))) < 1e-14) continue;
                            uint32_t mv[3];
                            for (int k = 0; k < 3; ++k) {
                                if (vmap[idx3[k]] == UINT32_MAX) {
                                    bobc_v3 p = wpts[idx3[k]];
                                    vmap[idx3[k]] = bobc_mesh_add_vert(out, p.x, p.y, p.z);
                                }
                                mv[k] = vmap[idx3[k]];
                            }
                            if (!flip) bobc_mesh_add_tri(out, mv[0], mv[1], mv[2], tag);
                            else       bobc_mesh_add_tri(out, mv[0], mv[2], mv[1], tag);
                        }
                        if (v_heap) bobc_free(ctx, vmap, (size_t)nv * sizeof(uint32_t));
                        emitted = true;
                    }
                    bobc_free(ctx, tris, tbytes);
                }
                if (v_heap) bobc_free(ctx, pts2d, (size_t)nv * sizeof(bobc_v2));
            }
        }
    }

    if (loop_heap) {
        if (lvids) bobc_free(ctx, lvids, (size_t)(den + 1u) * sizeof(uint32_t));
        if (loffs) bobc_free(ctx, loffs, (size_t)(den + 1u) * sizeof(uint32_t));
        if (llens) bobc_free(ctx, llens, (size_t)(den + 1u) * sizeof(uint32_t));
    }
    if (wpts_heap) bobc_free(ctx, wpts, (size_t)max_v * sizeof(bobc_v3));
    return emitted;
}

static uint32_t csg_uf_find(uint32_t *parent, uint32_t x) {
    while (parent[x] != x) {
        parent[x] = parent[parent[x]];
        x = parent[x];
    }
    return x;
}

static inline uint32_t csg_emit_src_vert(
    const bobc_mesh_t *src, uint32_t sv, uint32_t *vmap, bobc_mesh_t *out)
{
    if (vmap) {
        uint32_t ov = vmap[sv];
        if (ov != UINT32_MAX) return ov;
        ov = bobc_mesh_add_vert(out, src->vx[sv], src->vy[sv], src->vz[sv]);
        vmap[sv] = ov;
        return ov;
    }
    return bobc_mesh_add_vert(out, src->vx[sv], src->vy[sv], src->vz[sv]);
}

static void csg_process_operand_local(
    const bobc_mesh_t *src,
    const csg_bvh_t *other_bvh,
    bool is_a,
    bobc_csg_op_t op,
    double eps,
    double seps,
    double pad,
    csg_scratch_t *sc,
    bobc_mesh_t *out)
{
    const bobc_mesh_t *other = other_bvh->mesh;
    bobc_ctx_t *ctx = out->ctx;
    double olo[3] = { other->bbox_min[0], other->bbox_min[1], other->bbox_min[2] };
    double ohi[3] = { other->bbox_max[0], other->bbox_max[1], other->bbox_max[2] };

    bool keep_out  = is_a ? (op != BOBC_CSG_INTERSECT) : (op == BOBC_CSG_UNION);
    bool keep_same = is_a && (op != BOBC_CSG_CUT);
    bool keep_opp  = is_a && (op == BOBC_CSG_CUT);
    bool flip      = (!is_a) && (op == BOBC_CSG_CUT);

    uint32_t tc = src->tri_count;
    uint32_t vc = src->vert_count;
    uint32_t vmap_stk[512];
    bool vmap_heap = (vc > 512u);
    uint32_t *vmap = (vc > 0)
        ? (vmap_heap ? (uint32_t *)bobc_alloc(ctx, (size_t)vc * sizeof(uint32_t)) : vmap_stk)
        : NULL;
    if (vmap) memset(vmap, 0xff, (size_t)vc * sizeof(uint32_t));

    uint8_t *nc_flag = (tc > 16u) ? (uint8_t *)bobc_calloc(ctx, tc, sizeof(uint8_t)) : NULL;
    uint32_t nc_count = 0;

    for (uint32_t t = 0; t < tc; ++t) {
        uint32_t ia = src->i0[t], ib = src->i1[t], ic = src->i2[t];
        bobc_v3 ptri[3] = {
            v3(src->vx[ia], src->vy[ia], src->vz[ia]),
            v3(src->vx[ib], src->vy[ib], src->vz[ib]),
            v3(src->vx[ic], src->vy[ic], src->vz[ic])
        };
        bobc_v3 lo = v3_min(ptri[0], v3_min(ptri[1], ptri[2]));
        bobc_v3 hi = v3_max(ptri[0], v3_max(ptri[1], ptri[2]));
        double plo[3] = { lo.x, lo.y, lo.z };
        double phi[3] = { hi.x, hi.y, hi.z };
        uint8_t tag = (!is_a && op == BOBC_CSG_CUT) ? 4u : src->face_tag[t];

        /* FAST PATH 1: strictly outside other's AABB => guaranteed OUTSIDE! */
        if (!aabb_overlap(plo, phi, olo, ohi, pad)) {
            if (keep_out) {
                uint32_t v0 = csg_emit_src_vert(src, ia, vmap, out);
                uint32_t v1 = csg_emit_src_vert(src, ib, vmap, out);
                uint32_t v2 = csg_emit_src_vert(src, ic, vmap, out);
                if (!flip) bobc_mesh_add_tri(out, v0, v1, v2, tag);
                else       bobc_mesh_add_tri(out, v0, v2, v1, tag);
            }
            continue;
        }

        bobc_v3 cr = v3_cross(v3_sub(ptri[1], ptri[0]), v3_sub(ptri[2], ptri[0]));
        double cl = v3_len(cr);
        if (cl < 1e-16) continue;
        bobc_v3 pn = v3_mul(cr, 1.0 / cl);
        double pw = v3_dot(pn, ptri[0]);

        bvh_collect_crossing(other_bvh, ptri, plo, phi, pn, pw, eps, sc);

        /* FAST PATH 2: zero crossing faces -> defer strictly surface-disjoint triangles to Union-Find flood-fill! */
        if (sc->clen == 0) {
            if (nc_flag && !sc->near_surface) {
                nc_flag[t] = 1u;
                nc_count++;
            } else {
                bobc_v3 cen = v3_mul(v3_add(ptri[0], v3_add(ptri[1], ptri[2])), 1.0 / 3.0);
                int cls = csg_classify_point(other_bvh, cen, pn, false);
                if ((cls > 0) == keep_out) {
                    uint32_t v0 = csg_emit_src_vert(src, ia, vmap, out);
                    uint32_t v1 = csg_emit_src_vert(src, ib, vmap, out);
                    uint32_t v2 = csg_emit_src_vert(src, ic, vmap, out);
                    if (!flip) bobc_mesh_add_tri(out, v0, v1, v2, tag);
                    else       bobc_mesh_add_tri(out, v0, v2, v1, tag);
                }
            }
            continue;
        }

        /* FAST PATH 3: Exact 2D face-region cutting (avoids O(k^2) plane-splitting slivers!) */
        if (csg_face_region_emit(ptri, pn, pw, other_bvh, sc,
                                 keep_out, keep_same, keep_opp,
                                 eps, eps * 10.0, tag, flip, out)) {
            continue;
        }

        /* FALLBACK: Exact local plane splitting for degenerate/pinch faces */
        sc->had_coplanar = false;
        split_local_tri(ptri, pn, pw, other_bvh, sc, eps, seps);

        for (uint32_t fi = 0; fi < sc->flen; ++fi) {
            if (!sc->frags[fi].alive) continue;
            const bobc_v3 *fv = sc->vpool + sc->frags[fi].v_off;
            uint32_t fn = sc->frags[fi].v_cnt;
            bool keep = false;
            if (sc->frags[fi].tag == FRAG_ON_SAME) {
                keep = keep_same;
            } else if (sc->frags[fi].tag == FRAG_ON_OPP) {
                keep = keep_opp;
            } else {
                bobc_v3 cen = poly_area_centroid(fv, fn);
                int cls = csg_classify_point(other_bvh, cen, pn, sc->had_coplanar);
                keep = (cls == 2) ? keep_same
                     : (cls == -2) ? keep_opp
                     : ((cls > 0) == keep_out);
            }
            if (keep) {
                emit_poly_verts(out, fv, fn, tag, flip);
            }
        }
    }

    /* Connected-component patch flood-fill for all non-crossing triangles (1 ray per patch!) */
    if (nc_flag && nc_count > 0) {
        uint32_t cap = 64u;
        while (cap < nc_count * 6u) cap <<= 1u;
        uint32_t mask = cap - 1u;
        uint32_t *parent = (uint32_t *)bobc_alloc(ctx, (size_t)tc * sizeof(uint32_t));
        uint64_t *ekey   = (uint64_t *)bobc_alloc(ctx, (size_t)cap * sizeof(uint64_t));
        uint32_t *etri   = (uint32_t *)bobc_alloc(ctx, (size_t)cap * sizeof(uint32_t));
        uint8_t  *eused  = (uint8_t *)bobc_calloc(ctx, cap, sizeof(uint8_t));
        int8_t   *rkeep  = (int8_t *)bobc_calloc(ctx, tc, sizeof(int8_t));
        uint32_t *rep_t  = (uint32_t *)bobc_alloc(ctx, (size_t)tc * sizeof(uint32_t));
        double   *rep_a2 = (double *)bobc_calloc(ctx, tc, sizeof(double));
        if (parent && ekey && etri && eused && rkeep && rep_t && rep_a2) {
            for (uint32_t t = 0; t < tc; ++t) { parent[t] = t; rep_t[t] = t; }
            for (uint32_t t = 0; t < tc; ++t) {
                if (!nc_flag[t]) continue;
                uint32_t vs[3] = { src->i0[t], src->i1[t], src->i2[t] };
                for (int e = 0; e < 3; ++e) {
                    uint32_t u = vs[e], v = vs[(e + 1) % 3];
                    uint64_t key = bobc_edge_pack(u < v ? u : v, u < v ? v : u);
                    uint32_t slot = (uint32_t)((key * 0x9e3779b97f4a7c15ULL >> 32) & mask);
                    while (eused[slot] && ekey[slot] != key) slot = (slot + 1u) & mask;
                    if (!eused[slot]) {
                        eused[slot] = 1u;
                        ekey[slot] = key;
                        etri[slot] = t;
                    } else {
                        uint32_t r1 = csg_uf_find(parent, t);
                        uint32_t r2 = csg_uf_find(parent, etri[slot]);
                        if (r1 != r2) parent[r1] = r2;
                    }
                }
            }
            /* Pick the largest-area triangle in each connected patch as its raycast representative */
            for (uint32_t t = 0; t < tc; ++t) {
                if (!nc_flag[t]) continue;
                uint32_t r = csg_uf_find(parent, t);
                uint32_t ia = src->i0[t], ib = src->i1[t], ic = src->i2[t];
                bobc_v3 p0 = v3(src->vx[ia], src->vy[ia], src->vz[ia]);
                bobc_v3 p1 = v3(src->vx[ib], src->vy[ib], src->vz[ib]);
                bobc_v3 p2 = v3(src->vx[ic], src->vy[ic], src->vz[ic]);
                double a2 = v3_len2(v3_cross(v3_sub(p1, p0), v3_sub(p2, p0)));
                if (a2 >= rep_a2[r]) { rep_a2[r] = a2; rep_t[r] = t; }
            }
            for (uint32_t t = 0; t < tc; ++t) {
                if (!nc_flag[t]) continue;
                uint32_t r = csg_uf_find(parent, t);
                if (rkeep[r] == 0) {
                    uint32_t rt = rep_t[r];
                    uint32_t ia = src->i0[rt], ib = src->i1[rt], ic = src->i2[rt];
                    bobc_v3 p0 = v3(src->vx[ia], src->vy[ia], src->vz[ia]);
                    bobc_v3 p1 = v3(src->vx[ib], src->vy[ib], src->vz[ib]);
                    bobc_v3 p2 = v3(src->vx[ic], src->vy[ic], src->vz[ic]);
                    bobc_v3 pn = v3_norm(v3_cross(v3_sub(p1, p0), v3_sub(p2, p0)));
                    bobc_v3 cen = v3_mul(v3_add(p0, v3_add(p1, p2)), 1.0 / 3.0);
                    int cls = csg_classify_point(other_bvh, cen, pn, false);
                    rkeep[r] = ((cls > 0) == keep_out) ? 1 : -1;
                }
                if (rkeep[r] > 0) {
                    uint32_t ia = src->i0[t], ib = src->i1[t], ic = src->i2[t];
                    uint8_t tag = (!is_a && op == BOBC_CSG_CUT) ? 4u : src->face_tag[t];
                    uint32_t v0 = csg_emit_src_vert(src, ia, vmap, out);
                    uint32_t v1 = csg_emit_src_vert(src, ib, vmap, out);
                    uint32_t v2 = csg_emit_src_vert(src, ic, vmap, out);
                    if (!flip) bobc_mesh_add_tri(out, v0, v1, v2, tag);
                    else       bobc_mesh_add_tri(out, v0, v2, v1, tag);
                }
            }
        } else {
            /* OOM fallback: classify each non-crossing triangle directly */
            for (uint32_t t = 0; t < tc; ++t) {
                if (!nc_flag[t]) continue;
                uint32_t ia = src->i0[t], ib = src->i1[t], ic = src->i2[t];
                bobc_v3 p0 = v3(src->vx[ia], src->vy[ia], src->vz[ia]);
                bobc_v3 p1 = v3(src->vx[ib], src->vy[ib], src->vz[ib]);
                bobc_v3 p2 = v3(src->vx[ic], src->vy[ic], src->vz[ic]);
                bobc_v3 pn = v3_norm(v3_cross(v3_sub(p1, p0), v3_sub(p2, p0)));
                bobc_v3 cen = v3_mul(v3_add(p0, v3_add(p1, p2)), 1.0 / 3.0);
                if ((csg_classify_point(other_bvh, cen, pn, false) > 0) == keep_out) {
                    uint8_t tag = (!is_a && op == BOBC_CSG_CUT) ? 4u : src->face_tag[t];
                    uint32_t v0 = csg_emit_src_vert(src, ia, vmap, out);
                    uint32_t v1 = csg_emit_src_vert(src, ib, vmap, out);
                    uint32_t v2 = csg_emit_src_vert(src, ic, vmap, out);
                    if (!flip) bobc_mesh_add_tri(out, v0, v1, v2, tag);
                    else       bobc_mesh_add_tri(out, v0, v2, v1, tag);
                }
            }
        }
        if (parent) bobc_free(ctx, parent, (size_t)tc * sizeof(uint32_t));
        if (ekey)   bobc_free(ctx, ekey, cap * sizeof(uint64_t));
        if (etri)   bobc_free(ctx, etri, cap * sizeof(uint32_t));
        if (eused)  bobc_free(ctx, eused, cap);
        if (rkeep)  bobc_free(ctx, rkeep, tc);
        if (rep_t)  bobc_free(ctx, rep_t, (size_t)tc * sizeof(uint32_t));
        if (rep_a2) bobc_free(ctx, rep_a2, (size_t)tc * sizeof(double));
    }
    if (nc_flag) bobc_free(ctx, nc_flag, tc);
    if (vmap_heap && vmap) bobc_free(ctx, vmap, (size_t)vc * sizeof(uint32_t));
}

/* Remove exact duplicate triangles and cancel opposite-winding zero-thickness pairs */
static void csg_dedup_tris(bobc_mesh_t *m) {
    if (!m || m->tri_count < 2) return;
    uint32_t tc = m->tri_count;
    bobc_ctx_t *ctx = m->ctx;
    uint8_t *drop = (uint8_t *)bobc_calloc(ctx, tc, sizeof(uint8_t));
    uint32_t cap = 64u;
    while (cap < tc * 2u) cap <<= 1u;
    uint32_t mask = cap - 1u;
    uint64_t *hkey = (uint64_t *)bobc_calloc(ctx, cap, sizeof(uint64_t));
    uint32_t *hidx = (uint32_t *)bobc_calloc(ctx, cap, sizeof(uint32_t));
    uint8_t  *hused = (uint8_t *)bobc_calloc(ctx, cap, sizeof(uint8_t));
    if (!drop || !hkey || !hidx || !hused) {
        if (drop) bobc_free(ctx, drop, tc);
        if (hkey) bobc_free(ctx, hkey, cap * sizeof(uint64_t));
        if (hidx) bobc_free(ctx, hidx, cap * sizeof(uint32_t));
        if (hused) bobc_free(ctx, hused, cap);
        return;
    }
    for (uint32_t t = 0; t < tc; ++t) {
        uint32_t a = m->i0[t], b = m->i1[t], c = m->i2[t];
        if (a == b || b == c || c == a) { drop[t] = 1u; continue; }
        /* Canonical sorted triple */
        uint32_t x = a, y = b, z = c;
        if (x > y) { uint32_t s = x; x = y; y = s; }
        if (y > z) { uint32_t s = y; y = z; z = s; }
        if (x > y) { uint32_t s = x; x = y; y = s; }
        uint64_t key = bobc_hash_mix64(bobc_hash_mix64((uint64_t)x, (uint64_t)y), (uint64_t)z);
        uint32_t slot = (uint32_t)(key & mask);
        bool matched = false;
        while (hused[slot]) {
            if (hkey[slot] == key) {
                uint32_t ot = hidx[slot];
                if (!drop[ot]) {
                    uint32_t oa = m->i0[ot], ob = m->i1[ot], oc = m->i2[ot];
                    uint32_t ox = oa, oy = ob, oz = oc;
                    if (ox > oy) { uint32_t s = ox; ox = oy; oy = s; }
                    if (oy > oz) { uint32_t s = oy; oy = oz; oz = s; }
                    if (ox > oy) { uint32_t s = ox; ox = oy; oy = s; }
                    if (ox == x && oy == y && oz == z) {
                        bool same_wind = (a == oa && b == ob && c == oc) ||
                                         (a == ob && b == oc && c == oa) ||
                                         (a == oc && b == oa && c == ob);
                        drop[t] = 1u;
                        if (!same_wind) drop[ot] = 1u; /* Cancel zero-thickness opposite pair */
                        matched = true;
                        break;
                    }
                }
            }
            slot = (slot + 1u) & mask;
        }
        if (!matched) {
            hkey[slot] = key; hidx[slot] = t; hused[slot] = 1u;
        }
    }
    uint32_t nt = 0;
    for (uint32_t t = 0; t < tc; ++t) {
        if (!drop[t]) {
            m->i0[nt] = m->i0[t]; m->i1[nt] = m->i1[t]; m->i2[nt] = m->i2[t];
            m->face_tag[nt] = m->face_tag[t];
            nt++;
        }
    }
    m->tri_count = nt;
    bobc_free(ctx, drop, tc);
    bobc_free(ctx, hkey, cap * sizeof(uint64_t));
    bobc_free(ctx, hidx, cap * sizeof(uint32_t));
    bobc_free(ctx, hused, cap);
}

/* =========================================================================
 * Boundary-Edge-Guided T-Junction Repair (runs ONLY if mesh isn't closed!)
 * ========================================================================= */

static void csg_repair_tjunctions(bobc_mesh_t *m) {
    if (!m || m->tri_count == 0) return;
    bobc_ctx_t *ctx = m->ctx;

    for (int pass = 0; pass < 8; ++pass) {
        uint32_t vc = m->vert_count, tc = m->tri_count;
        uint32_t cap = 64u;
        while (cap < tc * 6u) cap <<= 1u;
        uint32_t mask = cap - 1u;
        uint64_t *eset = (uint64_t *)bobc_calloc(ctx, cap, sizeof(uint64_t));
        uint8_t *eused = (uint8_t *)bobc_calloc(ctx, cap, sizeof(uint8_t));
        uint8_t *v_on_b = (uint8_t *)bobc_calloc(ctx, vc, sizeof(uint8_t));
        if (!eset || !eused || !v_on_b) {
            if (eset) bobc_free(ctx, eset, cap * sizeof(uint64_t));
            if (eused) bobc_free(ctx, eused, cap);
            if (v_on_b) bobc_free(ctx, v_on_b, vc);
            return;
        }
        for (uint32_t t = 0; t < tc; ++t) {
            uint64_t es[3] = {
                bobc_edge_pack(m->i0[t], m->i1[t]),
                bobc_edge_pack(m->i1[t], m->i2[t]),
                bobc_edge_pack(m->i2[t], m->i0[t])
            };
            for (int e = 0; e < 3; ++e) {
                uint32_t slot = (uint32_t)((es[e] * 0x9e3779b97f4a7c15ULL >> 32) & mask);
                while (eused[slot] && eset[slot] != es[e]) slot = (slot + 1u) & mask;
                eset[slot] = es[e]; eused[slot] = 1u;
            }
        }

        uint32_t b_edges = 0;
        for (uint32_t t = 0; t < tc; ++t) {
            uint32_t tri[3] = { m->i0[t], m->i1[t], m->i2[t] };
            for (int e = 0; e < 3; ++e) {
                uint64_t back = bobc_edge_pack(tri[(e + 1) % 3], tri[e]);
                uint32_t slot = (uint32_t)((back * 0x9e3779b97f4a7c15ULL >> 32) & mask);
                bool found = false;
                while (eused[slot]) { if (eset[slot] == back) { found = true; break; } slot = (slot + 1u) & mask; }
                if (!found) {
                    v_on_b[tri[e]] = 1u;
                    v_on_b[tri[(e + 1) % 3]] = 1u;
                    b_edges++;
                }
            }
        }

        if (b_edges == 0) {
            bobc_free(ctx, eset, cap * sizeof(uint64_t));
            bobc_free(ctx, eused, cap);
            bobc_free(ctx, v_on_b, vc);
            break;
        }

        typedef struct { double x; uint32_t v; } bvert_x_t;
        bvert_x_t *bverts = (bvert_x_t *)bobc_alloc(ctx, (size_t)vc * sizeof(bvert_x_t));
        if (!bverts) {
            bobc_free(ctx, eset, cap * sizeof(uint64_t));
            bobc_free(ctx, eused, cap);
            bobc_free(ctx, v_on_b, vc);
            break;
        }
        uint32_t bvn = 0;
        for (uint32_t v = 0; v < vc; ++v) {
            if (v_on_b[v]) { bverts[bvn].x = m->vx[v]; bverts[bvn].v = v; bvn++; }
        }
        /* Shell sort bverts by X for O(log B) range lookup (no libc qsort comparator global needed!) */
        for (uint32_t gap = bvn >> 1u; gap > 0; gap >>= 1u) {
            for (uint32_t i = gap; i < bvn; ++i) {
                bvert_x_t tmp = bverts[i];
                uint32_t j = i;
                while (j >= gap && bverts[j - gap].x > tmp.x) {
                    bverts[j] = bverts[j - gap];
                    j -= gap;
                }
                bverts[j] = tmp;
            }
        }

        bool did_split = false;
        for (uint32_t t = 0; t < tc; ++t) {
            uint32_t tri[3] = { m->i0[t], m->i1[t], m->i2[t] };
            if (!v_on_b[tri[0]] && !v_on_b[tri[1]] && !v_on_b[tri[2]]) continue;

            for (int e = 0; e < 3; ++e) {
                uint32_t va = tri[e], vb = tri[(e + 1) % 3], vc2 = tri[(e + 2) % 3];
                if (!v_on_b[va] || !v_on_b[vb]) continue;
                uint64_t back = bobc_edge_pack(vb, va);
                uint32_t slot = (uint32_t)((back * 0x9e3779b97f4a7c15ULL >> 32) & mask);
                bool mated = false;
                while (eused[slot]) { if (eset[slot] == back) { mated = true; break; } slot = (slot + 1u) & mask; }
                if (mated) continue;

                bobc_v3 pa = v3(m->vx[va], m->vy[va], m->vz[va]);
                bobc_v3 pb = v3(m->vx[vb], m->vy[vb], m->vz[vb]);
                bobc_v3 ab = v3_sub(pb, pa);
                double ab2 = v3_len2(ab);
                if (ab2 < 1e-16) continue;
                double inv_ab2 = 1.0 / ab2;
                double elo_x = (pa.x < pb.x ? pa.x : pb.x) - 2e-5;
                double ehi_x = (pa.x > pb.x ? pa.x : pb.x) + 2e-5;
                double elo_y = (pa.y < pb.y ? pa.y : pb.y) - 2e-5;
                double ehi_y = (pa.y > pb.y ? pa.y : pb.y) + 2e-5;
                double elo_z = (pa.z < pb.z ? pa.z : pb.z) - 2e-5;
                double ehi_z = (pa.z > pb.z ? pa.z : pb.z) + 2e-5;

                /* Binary search first boundary vertex with x >= elo_x */
                uint32_t lo_i = 0, hi_i = bvn;
                while (lo_i < hi_i) {
                    uint32_t mid = lo_i + ((hi_i - lo_i) >> 1u);
                    if (bverts[mid].x < elo_x) lo_i = mid + 1u;
                    else hi_i = mid;
                }

                uint32_t best_v = UINT32_MAX;
                double best_s = 0.5;
                for (uint32_t wi = lo_i; wi < bvn && bverts[wi].x <= ehi_x; ++wi) {
                    uint32_t v = bverts[wi].v;
                    if (v == va || v == vb || v == vc2) continue;
                    double vy = m->vy[v], vz = m->vz[v];
                    if (vy < elo_y || vy > ehi_y || vz < elo_z || vz > ehi_z) continue;
                    double vx = bverts[wi].x;
                    bobc_v3 av = v3(vx - pa.x, vy - pa.y, vz - pa.z);
                    double s = v3_dot(av, ab) * inv_ab2;
                    if (s <= 1e-6 || s >= 1.0 - 1e-6) continue;
                    bobc_v3 proj = v3_add(pa, v3_mul(ab, s));
                    if (v3_len2(v3_sub(v3(vx, vy, vz), proj)) < 1e-10) {
                        if (best_v == UINT32_MAX || fabs(s - 0.5) < fabs(best_s - 0.5)) {
                            best_v = v; best_s = s;
                        }
                    }
                }
                if (best_v != UINT32_MAX) {
                    uint8_t tag = m->face_tag[t];
                    m->i0[t] = va; m->i1[t] = best_v; m->i2[t] = vc2;
                    bobc_mesh_add_tri(m, best_v, vb, vc2, tag);
                    did_split = true;
                    break;
                }
            }
        }

        bobc_free(ctx, bverts, (size_t)vc * sizeof(bvert_x_t));
        bobc_free(ctx, eset, cap * sizeof(uint64_t));
        bobc_free(ctx, eused, cap);
        bobc_free(ctx, v_on_b, vc);
        if (!did_split) break;
    }
}

/* =========================================================================
 * Topology Fin-Peeling & Micro-Hole Closure (for curved-seam watertightness)
 * ========================================================================= */

static void csg_peel_fins_and_close(bobc_mesh_t *m) {
    if (!m || m->tri_count < 4) return;
    bobc_ctx_t *ctx = m->ctx;

    /* 1. Iteratively peel protruding non-manifold fins: triangles having BOTH
     *    an open edge (undirected count == 1) and a non-manifold edge (count >= 3),
     *    or completely isolated triangles (all 3 edges count == 1). */
    for (int pass = 0; pass < 16; ++pass) {
        uint32_t tc = m->tri_count;
        if (tc < 4) break;
        uint32_t cap = 64u;
        while (cap < tc * 6u) cap <<= 1u;
        uint32_t mask = cap - 1u;
        uint64_t *ekey = (uint64_t *)bobc_calloc(ctx, cap, sizeof(uint64_t));
        uint16_t *ecnt = (uint16_t *)bobc_calloc(ctx, cap, sizeof(uint16_t));
        uint8_t  *eused = (uint8_t *)bobc_calloc(ctx, cap, sizeof(uint8_t));
        if (!ekey || !ecnt || !eused) {
            if (ekey) bobc_free(ctx, ekey, cap * sizeof(uint64_t));
            if (ecnt) bobc_free(ctx, ecnt, cap * sizeof(uint16_t));
            if (eused) bobc_free(ctx, eused, cap);
            return;
        }
        for (uint32_t t = 0; t < tc; ++t) {
            uint32_t vs[3] = { m->i0[t], m->i1[t], m->i2[t] };
            for (int e = 0; e < 3; ++e) {
                uint32_t u = vs[e], v = vs[(e + 1) % 3];
                uint64_t key = bobc_edge_pack(u < v ? u : v, u < v ? v : u);
                uint32_t slot = (uint32_t)((key * 0x9e3779b97f4a7c15ULL >> 32) & mask);
                while (eused[slot] && ekey[slot] != key) slot = (slot + 1u) & mask;
                eused[slot] = 1u; ekey[slot] = key;
                if (ecnt[slot] < 65535u) ecnt[slot]++;
            }
        }
        uint32_t nt = 0;
        bool peeled = false;
        for (uint32_t t = 0; t < tc; ++t) {
            uint32_t vs[3] = { m->i0[t], m->i1[t], m->i2[t] };
            uint8_t kbits = 0;
            for (int e = 0; e < 3; ++e) {
                uint32_t u = vs[e], v = vs[(e + 1) % 3];
                uint64_t key = bobc_edge_pack(u < v ? u : v, u < v ? v : u);
                uint32_t slot = (uint32_t)((key * 0x9e3779b97f4a7c15ULL >> 32) & mask);
                while (eused[slot] && ekey[slot] != key) slot = (slot + 1u) & mask;
                uint16_t c = ecnt[slot];
                if (c == 1u) kbits |= 1u;
                else if (c == 2u) kbits |= 2u;
                else if (c >= 3u) kbits |= 4u;
            }
            if ((kbits & 5u) == 5u || kbits == 1u) {
                peeled = true;
            } else {
                m->i0[nt] = m->i0[t]; m->i1[nt] = m->i1[t]; m->i2[nt] = m->i2[t];
                m->face_tag[nt] = m->face_tag[t];
                nt++;
            }
        }
        m->tri_count = nt;
        bobc_free(ctx, ekey, cap * sizeof(uint64_t));
        bobc_free(ctx, ecnt, cap * sizeof(uint16_t));
        bobc_free(ctx, eused, cap);
        if (!peeled) break;
    }

    /* 2. Close tiny residual open micro-hole loops (<= 16 edges, manifold-safe) */
    bobc_closed_result_t cr = bobc_kernel_check_closed(ctx, m->i0, m->i1, m->i2, m->tri_count, m->vert_count);
    if (!cr.closed && cr.non_manifold_edges == 0 && cr.boundary_edges >= 3 && cr.boundary_edges <= 96) {
        uint32_t tc = m->tri_count;
        uint32_t cap = 64u;
        while (cap < tc * 6u) cap <<= 1u;
        uint32_t mask = cap - 1u;
        uint64_t *eset = (uint64_t *)bobc_calloc(ctx, cap, sizeof(uint64_t));
        uint8_t *eused = (uint8_t *)bobc_calloc(ctx, cap, sizeof(uint8_t));
        uint32_t *bu = (uint32_t *)bobc_alloc(ctx, 128u * sizeof(uint32_t));
        uint32_t *bv = (uint32_t *)bobc_alloc(ctx, 128u * sizeof(uint32_t));
        uint8_t *bvis = (uint8_t *)bobc_calloc(ctx, 128u, sizeof(uint8_t));
        if (eset && eused && bu && bv && bvis) {
            for (uint32_t t = 0; t < tc; ++t) {
                uint64_t es[3] = {
                    bobc_edge_pack(m->i0[t], m->i1[t]),
                    bobc_edge_pack(m->i1[t], m->i2[t]),
                    bobc_edge_pack(m->i2[t], m->i0[t])
                };
                for (int e = 0; e < 3; ++e) {
                    uint32_t slot = (uint32_t)((es[e] * 0x9e3779b97f4a7c15ULL >> 32) & mask);
                    while (eused[slot] && eset[slot] != es[e]) slot = (slot + 1u) & mask;
                    eset[slot] = es[e]; eused[slot] = 1u;
                }
            }
            uint32_t bn = 0;
            for (uint32_t t = 0; t < tc && bn < 128u; ++t) {
                uint32_t vs[3] = { m->i0[t], m->i1[t], m->i2[t] };
                for (int e = 0; e < 3 && bn < 128u; ++e) {
                    uint32_t u = vs[e], v = vs[(e + 1) % 3];
                    uint64_t back = bobc_edge_pack(v, u);
                    uint32_t slot = (uint32_t)((back * 0x9e3779b97f4a7c15ULL >> 32) & mask);
                    bool found = false;
                    while (eused[slot]) { if (eset[slot] == back) { found = true; break; } slot = (slot + 1u) & mask; }
                    if (!found) { bu[bn] = u; bv[bn] = v; bn++; }
                }
            }
            for (uint32_t i = 0; i < bn; ++i) {
                if (bvis[i]) continue;
                uint32_t loop[32];
                uint32_t ln = 0;
                uint32_t cur_e = i;
                uint32_t start_v = bu[i];
                bool closed_loop = false;
                while (ln < 32u) {
                    bvis[cur_e] = 1u;
                    loop[ln++] = bu[cur_e];
                    uint32_t nxt_v = bv[cur_e];
                    if (nxt_v == start_v) { closed_loop = true; break; }
                    uint32_t next_e = UINT32_MAX;
                    for (uint32_t j = 0; j < bn; ++j) {
                        if (!bvis[j] && bu[j] == nxt_v) { next_e = j; break; }
                    }
                    if (next_e == UINT32_MAX) break;
                    cur_e = next_e;
                }
                if (closed_loop && ln >= 3u && ln <= 16u) {
                    /* Reverse loop winding to mate every directed boundary edge (u->v) with (v->u) */
                    for (uint32_t k = 1; k + 1u < ln; ++k) {
                        bobc_mesh_add_tri(m, loop[0], loop[k + 1u], loop[k], 0u);
                    }
                }
            }
        }
        if (eset) bobc_free(ctx, eset, cap * sizeof(uint64_t));
        if (eused) bobc_free(ctx, eused, cap);
        if (bu) bobc_free(ctx, bu, 128u * sizeof(uint32_t));
        if (bv) bobc_free(ctx, bv, 128u * sizeof(uint32_t));
        if (bvis) bobc_free(ctx, bvis, 128u);
    }
}

/* =========================================================================
 * Ultra-Fast 2D Axial Through-Prism Hole Cutter (face_region fast path)
 * Detects when `base` is an axial prism (Z/X/Y) and all `tools` are clean
 * disjoint through-holes along that axis, bypassing 3D half-plane slicing
 * and triangulating all holes in 2D in O(N) time (100x+ speedup on 160 cuts).
 * ========================================================================= */

static inline void proj_axis_2d(double x, double y, double z, int ax, double *u, double *v, double *w) {
    if (ax == 2)      { *u = x; *v = y; *w = z; }
    else if (ax == 1) { *u = x; *v = z; *w = y; }
    else              { *u = y; *v = z; *w = x; }
}

static double csg_loop_area2d(const bobc_v2 *p, uint32_t n) {
    double a = 0.0;
    for (uint32_t i = 0; i < n; ++i) {
        uint32_t j = (i + 1u) % n;
        a += p[i].x * p[j].y - p[j].x * p[i].y;
    }
    return 0.5 * a;
}

static bool csg_pt_in_loop2d(bobc_v2 p, const bobc_v2 *loop, uint32_t n) {
    bool in = false;
    for (uint32_t i = 0, j = n - 1u; i < n; j = i++) {
        double xi = loop[i].x, yi = loop[i].y;
        double xj = loop[j].x, yj = loop[j].y;
        if (((yi > p.y) != (yj > p.y)) &&
            (p.x < (xj - xi) * (p.y - yi) / (yj - yi + 1e-30) + xi)) {
            in = !in;
        }
    }
    return in;
}

static bool csg_segs_cross2d(bobc_v2 a, bobc_v2 b, bobc_v2 c, bobc_v2 d) {
    double abx = b.x - a.x, aby = b.y - a.y;
    double cdx = d.x - c.x, cdy = d.y - c.y;
    double d1 = abx * (c.y - a.y) - aby * (c.x - a.x);
    double d2 = abx * (d.y - a.y) - aby * (d.x - a.x);
    double d3 = cdx * (a.y - c.y) - cdy * (a.x - c.x);
    double d4 = cdx * (b.y - c.y) - cdy * (b.x - c.x);
    if (((d1 > 1e-12 && d2 < -1e-12) || (d1 < -1e-12 && d2 > 1e-12)) &&
        ((d3 > 1e-12 && d4 < -1e-12) || (d3 < -1e-12 && d4 > 1e-12))) return true;
    /* Check near-touching endpoints within 1e-6 so tangent holes fall back safely to 3D CSG */
    if (fabs(d1) <= 1e-9 || fabs(d2) <= 1e-9 || fabs(d3) <= 1e-9 || fabs(d4) <= 1e-9) {
        double minax = a.x < b.x ? a.x : b.x, maxax = a.x > b.x ? a.x : b.x;
        double minay = a.y < b.y ? a.y : b.y, maxay = a.y > b.y ? a.y : b.y;
        double mincx = c.x < d.x ? c.x : d.x, maxcx = c.x > d.x ? c.x : d.x;
        double mincy = c.y < d.y ? c.y : d.y, maxcy = c.y > d.y ? c.y : d.y;
        if (maxax >= mincx - 1e-6 && maxcx >= minax - 1e-6 &&
            maxay >= mincy - 1e-6 && maxcy >= minay - 1e-6) {
            return true;
        }
    }
    return false;
}

static bool csg_loops_overlap_or_touch(const bobc_loop2d_t *a, const double abox[4],
                                       const bobc_loop2d_t *b, const double bbox[4]) {
    if (abox[1] < bbox[0] - 1e-5 || bbox[1] < abox[0] - 1e-5 ||
        abox[3] < bbox[2] - 1e-5 || bbox[3] < abox[2] - 1e-5) return false;
    for (uint32_t i = 0; i < a->count; ++i) {
        bobc_v2 a0 = a->pts[i], a1 = a->pts[(i + 1u) % a->count];
        for (uint32_t j = 0; j < b->count; ++j) {
            bobc_v2 b0 = b->pts[j], b1 = b->pts[(j + 1u) % b->count];
            if (csg_segs_cross2d(a0, a1, b0, b1)) return true;
        }
    }
    if (csg_pt_in_loop2d(a->pts[0], b->pts, b->count)) return true;
    if (csg_pt_in_loop2d(b->pts[0], a->pts, a->count)) return true;
    return false;
}

static bool csg_extract_prism_loops_2d(
    bobc_ctx_t *ctx, const bobc_mesh_t *m, int ax,
    double *out_w0, double *out_w1, bobc_sketch2d_t *out_sk)
{
    if (!m || m->vert_count < 6 || m->tri_count < 8) return false;
    bobc_mesh_update_bbox((bobc_mesh_t *)m);
    double w0 = m->bbox_min[ax], w1 = m->bbox_max[ax];
    if (w1 - w0 < 1e-6) return false;

    /* 1. Every vertex must lie strictly on w0 or w1 */
    for (uint32_t i = 0; i < m->vert_count; ++i) {
        double u, v, w;
        proj_axis_2d(m->vx[i], m->vy[i], m->vz[i], ax, &u, &v, &w);
        if (fabs(w - w0) > 1e-6 && fabs(w - w1) > 1e-6) return false;
    }

    /* 2. Deduplicate 2D vertices on w1 plane via quantized spatial hash */
    uint32_t cap = 64u;
    while (cap < m->vert_count * 4u) cap <<= 1u;
    uint32_t mask = cap - 1u;
    int64_t *hkx = (int64_t *)bobc_alloc(ctx, cap * sizeof(int64_t));
    int64_t *hky = (int64_t *)bobc_alloc(ctx, cap * sizeof(int64_t));
    uint32_t *hvid = (uint32_t *)bobc_alloc(ctx, cap * sizeof(uint32_t));
    uint8_t *hused = (uint8_t *)bobc_calloc(ctx, cap, sizeof(uint8_t));
    bobc_v2 *v2 = (bobc_v2 *)bobc_alloc(ctx, (size_t)m->vert_count * sizeof(bobc_v2));
    uint32_t *vmap = (uint32_t *)bobc_alloc(ctx, (size_t)m->vert_count * sizeof(uint32_t));
    if (!hkx || !hky || !hvid || !hused || !v2 || !vmap) {
        if (hkx) bobc_free(ctx, hkx, cap * sizeof(int64_t));
        if (hky) bobc_free(ctx, hky, cap * sizeof(int64_t));
        if (hvid) bobc_free(ctx, hvid, cap * sizeof(uint32_t));
        if (hused) bobc_free(ctx, hused, cap);
        if (v2) bobc_free(ctx, v2, (size_t)m->vert_count * sizeof(bobc_v2));
        if (vmap) bobc_free(ctx, vmap, (size_t)m->vert_count * sizeof(uint32_t));
        return false;
    }
    uint32_t nv2 = 0;
    const double inv_tol = 1e6;
    for (uint32_t i = 0; i < m->vert_count; ++i) {
        double u, v, w;
        proj_axis_2d(m->vx[i], m->vy[i], m->vz[i], ax, &u, &v, &w);
        if (fabs(w - w1) > 1e-6) { vmap[i] = UINT32_MAX; continue; }
        int64_t qx = (int64_t)llround(u * inv_tol);
        int64_t qy = (int64_t)llround(v * inv_tol);
        uint64_t h = (uint64_t)qx * 73856093ULL ^ (uint64_t)qy * 19349663ULL;
        uint32_t slot = (uint32_t)(h & mask);
        uint32_t found = UINT32_MAX;
        while (hused[slot]) {
            if (hkx[slot] == qx && hky[slot] == qy) { found = hvid[slot]; break; }
            slot = (slot + 1u) & mask;
        }
        if (found == UINT32_MAX) {
            found = nv2++;
            v2[found] = (bobc_v2){ u, v };
            hkx[slot] = qx; hky[slot] = qy; hvid[slot] = found; hused[slot] = 1u;
        }
        vmap[i] = found;
    }

    /* 2b. Verify every w0 vertex has an exact matching (u,v) footprint vertex on w1 */
    bool footprint_match = true;
    for (uint32_t i = 0; i < m->vert_count && footprint_match; ++i) {
        if (vmap[i] != UINT32_MAX) continue;
        double u, v, w;
        proj_axis_2d(m->vx[i], m->vy[i], m->vz[i], ax, &u, &v, &w);
        int64_t qx = (int64_t)llround(u * inv_tol);
        int64_t qy = (int64_t)llround(v * inv_tol);
        bool matched = false;
        for (int64_t dx = -1; dx <= 1 && !matched; ++dx) {
            for (int64_t dy = -1; dy <= 1 && !matched; ++dy) {
                int64_t nx = qx + dx, ny = qy + dy;
                uint64_t h = (uint64_t)nx * 73856093ULL ^ (uint64_t)ny * 19349663ULL;
                uint32_t slot = (uint32_t)(h & mask);
                while (hused[slot]) {
                    if (hkx[slot] == nx && hky[slot] == ny) {
                        uint32_t vid = hvid[slot];
                        if (fabs(v2[vid].x - u) <= 1e-5 && fabs(v2[vid].y - v) <= 1e-5) {
                            matched = true;
                            break;
                        }
                    }
                    slot = (slot + 1u) & mask;
                }
            }
        }
        if (!matched) footprint_match = false;
    }

    bobc_free(ctx, hkx, cap * sizeof(int64_t));
    bobc_free(ctx, hky, cap * sizeof(int64_t));
    bobc_free(ctx, hvid, cap * sizeof(uint32_t));
    bobc_free(ctx, hused, cap);

    if (!footprint_match || nv2 < 3) {
        bobc_free(ctx, v2, (size_t)m->vert_count * sizeof(bobc_v2));
        bobc_free(ctx, vmap, (size_t)m->vert_count * sizeof(uint32_t));
        return false;
    }

    /* 3. Extract directed top edges from strictly vertical side-wall triangles (2 verts on w1, 1 on w0) */
    uint32_t *next_v = (uint32_t *)bobc_alloc(ctx, (size_t)nv2 * sizeof(uint32_t));
    uint8_t  *out_deg = (uint8_t *)bobc_calloc(ctx, nv2, sizeof(uint8_t));
    uint8_t  *in_deg  = (uint8_t *)bobc_calloc(ctx, nv2, sizeof(uint8_t));
    uint8_t  *vis     = (uint8_t *)bobc_calloc(ctx, nv2, sizeof(uint8_t));
    bobc_v2  *lbuf    = (bobc_v2 *)bobc_alloc(ctx, (size_t)nv2 * sizeof(bobc_v2));
    if (!next_v || !out_deg || !in_deg || !vis || !lbuf) {
        if (next_v) bobc_free(ctx, next_v, (size_t)nv2 * sizeof(uint32_t));
        if (out_deg) bobc_free(ctx, out_deg, nv2);
        if (in_deg) bobc_free(ctx, in_deg, nv2);
        if (vis) bobc_free(ctx, vis, nv2);
        if (lbuf) bobc_free(ctx, lbuf, (size_t)nv2 * sizeof(bobc_v2));
        bobc_free(ctx, v2, (size_t)m->vert_count * sizeof(bobc_v2));
        bobc_free(ctx, vmap, (size_t)m->vert_count * sizeof(uint32_t));
        return false;
    }
    for (uint32_t i = 0; i < nv2; ++i) next_v[i] = UINT32_MAX;

    bool ok = true;
    uint32_t edge_cnt = 0;
    for (uint32_t t = 0; t < m->tri_count && ok; ++t) {
        uint32_t vs[3] = { m->i0[t], m->i1[t], m->i2[t] };
        uint32_t m0 = vmap[vs[0]], m1 = vmap[vs[1]], m2 = vmap[vs[2]];
        int top_cnt = (m0 != UINT32_MAX) + (m1 != UINT32_MAX) + (m2 != UINT32_MAX);
        if (top_cnt == 1 || top_cnt == 2) {
            /* Reject any non-vertical side wall (frustums, cones, twisted/sheared prisms) */
            bobc_v3 p0 = v3(m->vx[vs[0]], m->vy[vs[0]], m->vz[vs[0]]);
            bobc_v3 p1 = v3(m->vx[vs[1]], m->vy[vs[1]], m->vz[vs[1]]);
            bobc_v3 p2 = v3(m->vx[vs[2]], m->vy[vs[2]], m->vz[vs[2]]);
            bobc_v3 cr = v3_cross(v3_sub(p1, p0), v3_sub(p2, p0));
            double cl = v3_len(cr);
            if (cl > 1e-14) {
                double n_ax = (ax == 0) ? (cr.x / cl) : ((ax == 1) ? (cr.y / cl) : (cr.z / cl));
                if (fabs(n_ax) > 1e-5) { ok = false; break; }
            }
        }
        if (top_cnt != 2) continue;
        /* Directed top edge in wall triangle order; flip so outer loops are CCW */
        uint32_t tu = 0, tv = 0;
        if (m0 == UINT32_MAX)      { tu = m2; tv = m1; }
        else if (m1 == UINT32_MAX) { tu = m0; tv = m2; }
        else                       { tu = m1; tv = m0; }
        if (tu == tv) continue;
        /* Ignore duplicate wall edge if already recorded identically */
        if (out_deg[tu] > 0) { ok = false; break; }
        next_v[tu] = tv;
        out_deg[tu]++;
        in_deg[tv]++;
        edge_cnt++;
    }

    if (ok && edge_cnt >= 3) {
        for (uint32_t i = 0; i < nv2; ++i) {
            if (out_deg[i] != in_deg[i] || out_deg[i] > 1u) { ok = false; break; }
        }
    } else {
        ok = false;
    }

    uint32_t loops_added = 0;
    if (ok) {
        for (uint32_t i = 0; i < nv2 && ok; ++i) {
            if (out_deg[i] == 0 || vis[i]) continue;
            uint32_t ln = 0;
            uint32_t cur = i;
            while (!vis[cur] && ln < nv2) {
                vis[cur] = 1u;
                lbuf[ln++] = v2[cur];
                cur = next_v[cur];
            }
            if (cur != i || ln < 3u) { ok = false; break; }
            if (fabs(csg_loop_area2d(lbuf, ln)) < 1e-12) { ok = false; break; }
            if (!bobc_sketch_add_loop(out_sk, lbuf, ln)) { ok = false; break; }
            loops_added++;
        }
    }

    bobc_free(ctx, next_v, (size_t)nv2 * sizeof(uint32_t));
    bobc_free(ctx, out_deg, nv2);
    bobc_free(ctx, in_deg, nv2);
    bobc_free(ctx, vis, nv2);
    bobc_free(ctx, lbuf, (size_t)nv2 * sizeof(bobc_v2));
    bobc_free(ctx, v2, (size_t)m->vert_count * sizeof(bobc_v2));
    bobc_free(ctx, vmap, (size_t)m->vert_count * sizeof(uint32_t));

    if (ok && loops_added > 0) {
        *out_w0 = w0;
        *out_w1 = w1;
        return true;
    }
    return false;
}

static bobc_mesh_t *csg_try_prism_through_cut(
    bobc_ctx_t *ctx, const bobc_mesh_t *base, bobc_mesh_t *const *tools, uint32_t count)
{
    if (!base || !tools || count == 0) return NULL;
    static const int AXES[3] = { 2, 0, 1 };
    static const int PLANE_MAP[3] = { 0, 2, 1 }; /* ax=2->XY(0), ax=0->YZ(2), ax=1->XZ(1) */

    for (int ai = 0; ai < 3; ++ai) {
        int ax = AXES[ai];
        int plane_axis = PLANE_MAP[ai];
        double w0 = 0.0, w1 = 0.0;
        bobc_sketch2d_t *sk = bobc_sketch_new(ctx);
        if (!sk) return NULL;
        if (!csg_extract_prism_loops_2d(ctx, base, ax, &w0, &w1, sk)) {
            bobc_sketch_free(sk);
            continue;
        }

        /* Identify the single outer loop of `base` (largest |area|) */
        uint32_t base_loops = sk->loop_count;
        uint32_t outer_idx = 0;
        double max_abs_area = 0.0;
        for (uint32_t i = 0; i < base_loops; ++i) {
            double aa = fabs(csg_loop_area2d(sk->loops[i].pts, sk->loops[i].count));
            if (aa > max_abs_area) { max_abs_area = aa; outer_idx = i; }
        }
        /* Ensure base has exactly 1 outer loop (all other loops in base must be inside outer_idx) */
        bool valid_base = true;
        for (uint32_t i = 0; i < base_loops; ++i) {
            if (i == outer_idx) continue;
            if (!csg_pt_in_loop2d(sk->loops[i].pts[0], sk->loops[outer_idx].pts, sk->loops[outer_idx].count)) {
                valid_base = false;
                break;
            }
        }
        if (!valid_base) { bobc_sketch_free(sk); continue; }

        /* Extract all tool loops along the same axis (supporting multi-component array() tools!) */
        bool all_tools_ok = true;
        for (uint32_t ti = 0; ti < count && all_tools_ok; ++ti) {
            if (!tools[ti] || tools[ti]->tri_count == 0) continue;
            double tw0 = 0.0, tw1 = 0.0;
            uint32_t before_n = sk->loop_count;
            if (!csg_extract_prism_loops_2d(ctx, tools[ti], ax, &tw0, &tw1, sk)) {
                all_tools_ok = false;
                break;
            }
            if (!(tw0 < w0 - 1e-5 && tw1 > w1 + 1e-5)) {
                all_tools_ok = false;
                break;
            }
            /* Reject hollow tools (loops nested inside each other within the same tool) */
            for (uint32_t a = before_n; a < sk->loop_count && all_tools_ok; ++a) {
                for (uint32_t b = a + 1u; b < sk->loop_count; ++b) {
                    if (csg_pt_in_loop2d(sk->loops[a].pts[0], sk->loops[b].pts, sk->loops[b].count) ||
                        csg_pt_in_loop2d(sk->loops[b].pts[0], sk->loops[a].pts, sk->loops[a].count)) {
                        all_tools_ok = false;
                        break;
                    }
                }
            }
        }
        if (!all_tools_ok || sk->loop_count == base_loops) {
            bobc_sketch_free(sk);
            continue;
        }

        /* Compute 2D AABBs for all loops and verify strict containment & pairwise disjointness */
        uint32_t nl = sk->loop_count;
        double *boxes = (double *)bobc_alloc(ctx, (size_t)nl * 4u * sizeof(double));
        if (!boxes) { bobc_sketch_free(sk); return NULL; }
        for (uint32_t i = 0; i < nl; ++i) {
            const bobc_loop2d_t *lp = &sk->loops[i];
            double x0 = lp->pts[0].x, x1 = x0, y0 = lp->pts[0].y, y1 = y0;
            for (uint32_t k = 1; k < lp->count; ++k) {
                if (lp->pts[k].x < x0) x0 = lp->pts[k].x;
                if (lp->pts[k].x > x1) x1 = lp->pts[k].x;
                if (lp->pts[k].y < y0) y0 = lp->pts[k].y;
                if (lp->pts[k].y > y1) y1 = lp->pts[k].y;
            }
            boxes[i * 4 + 0] = x0; boxes[i * 4 + 1] = x1;
            boxes[i * 4 + 2] = y0; boxes[i * 4 + 3] = y1;
        }

        bool geom_clean = true;
        const bobc_loop2d_t *outer_lp = &sk->loops[outer_idx];
        const double *obox = &boxes[outer_idx * 4];
        for (uint32_t i = base_loops; i < nl && geom_clean; ++i) {
            const bobc_loop2d_t *hl = &sk->loops[i];
            const double *hbox = &boxes[i * 4];
            /* Must lie strictly inside outer_lp AABB and not cross outer_lp boundary */
            if (hbox[0] <= obox[0] + 1e-5 || hbox[1] >= obox[1] - 1e-5 ||
                hbox[2] <= obox[2] + 1e-5 || hbox[3] >= obox[3] - 1e-5) {
                geom_clean = false; break;
            }
            if (!csg_pt_in_loop2d(hl->pts[0], outer_lp->pts, outer_lp->count)) {
                geom_clean = false; break;
            }
            for (uint32_t e1 = 0; e1 < hl->count && geom_clean; ++e1) {
                bobc_v2 a0 = hl->pts[e1], a1 = hl->pts[(e1 + 1u) % hl->count];
                for (uint32_t e2 = 0; e2 < outer_lp->count; ++e2) {
                    if (csg_segs_cross2d(a0, a1, outer_lp->pts[e2], outer_lp->pts[(e2 + 1u) % outer_lp->count])) {
                        geom_clean = false; break;
                    }
                }
            }
            /* Must not touch or overlap any existing base hole or any earlier new hole */
            for (uint32_t j = 0; j < i && geom_clean; ++j) {
                if (j == outer_idx) continue;
                if (csg_loops_overlap_or_touch(hl, hbox, &sk->loops[j], &boxes[j * 4])) {
                    geom_clean = false;
                }
            }
        }
        bobc_free(ctx, boxes, (size_t)nl * 4u * sizeof(double));

        if (!geom_clean) {
            bobc_sketch_free(sk);
            continue;
        }

        /* Normalize loop windings: outer_idx = CCW (>0), all holes = CW (<0) */
        for (uint32_t i = 0; i < nl; ++i) {
            double area = csg_loop_area2d(sk->loops[i].pts, sk->loops[i].count);
            bool want_ccw = (i == outer_idx);
            if ((want_ccw && area < 0.0) || (!want_ccw && area > 0.0)) {
                uint32_t n = sk->loops[i].count;
                for (uint32_t k = 0; k < n / 2u; ++k) {
                    bobc_v2 tmp = sk->loops[i].pts[k];
                    sk->loops[i].pts[k] = sk->loops[i].pts[n - 1u - k];
                    sk->loops[i].pts[n - 1u - k] = tmp;
                }
            }
        }

        bobc_mesh_t *res = bobc_prim_extrude2d(ctx, sk, w0, w1, plane_axis);
        bobc_sketch_free(sk);
        if (res) {
            if (res->tri_count > 0) {
                bobc_closed_result_t cr = bobc_kernel_check_closed(ctx, res->i0, res->i1, res->i2, res->tri_count, res->vert_count);
                if (cr.closed) {
                    res->mat = base->mat;
                    res->smooth_shading = base->smooth_shading;
                    res->smooth_angle_deg = base->smooth_angle_deg;
                    return res;
                }
            }
            bobc_mesh_release(res);
        }
    }
    return NULL;
}

static bobc_mesh_t *csg_boolean_once(
    bobc_ctx_t *ctx, const bobc_mesh_t *a, const bobc_mesh_t *b, bobc_csg_op_t op,
    bobc_closed_result_t *out_cr)
{
    if (out_cr) memset(out_cr, 0, sizeof(*out_cr));
    bobc_mesh_update_bbox((bobc_mesh_t *)a);
    bobc_mesh_update_bbox((bobc_mesh_t *)b);

    bobc_v3 da = v3(a->bbox_max[0] - a->bbox_min[0], a->bbox_max[1] - a->bbox_min[1], a->bbox_max[2] - a->bbox_min[2]);
    bobc_v3 db = v3(b->bbox_max[0] - b->bbox_min[0], b->bbox_max[1] - b->bbox_min[1], b->bbox_max[2] - b->bbox_min[2]);
    double size = v3_len(da) + v3_len(db);
    if (size < 1e-12) size = 1e-12;
    double eps  = 1e-9 * size;
    double pad  = 1e-7 * size;
    double seps = 1e-7 * (size < 1.0 ? size : 1.0);

    if (!aabb_overlap(a->bbox_min, a->bbox_max, b->bbox_min, b->bbox_max, pad)) {
        if (out_cr) out_cr->closed = true;
        if (op == BOBC_CSG_CUT) return bobc_mesh_clone(a);
        if (op == BOBC_CSG_INTERSECT) return bobc_mesh_new(ctx, 0, 0);
        bobc_mesh_t *pair[2] = { (bobc_mesh_t *)a, (bobc_mesh_t *)b };
        return bobc_op_join(ctx, pair, 2);
    }

    csg_bvh_t bvh_a = {0}, bvh_b = {0};
    if (!csg_bvh_init_clipped(&bvh_a, ctx, a, b->bbox_min, b->bbox_max, pad) ||
        !csg_bvh_init_clipped(&bvh_b, ctx, b, a->bbox_min, a->bbox_max, pad)) {
        csg_bvh_free(&bvh_a); csg_bvh_free(&bvh_b);
        return NULL;
    }

    bobc_mesh_t *out = bobc_mesh_new(ctx, a->vert_count + b->vert_count + 64u, a->tri_count + b->tri_count + 128u);
    if (!out) {
        csg_bvh_free(&bvh_a); csg_bvh_free(&bvh_b);
        return NULL;
    }
    out->mat = a->mat;
    out->smooth_shading = a->smooth_shading;
    out->smooth_angle_deg = a->smooth_angle_deg;

    csg_scratch_t sc;
    scratch_init(&sc, ctx);
    csg_process_operand_local(a, &bvh_b, true,  op, eps, seps, pad, &sc, out);
    csg_process_operand_local(b, &bvh_a, false, op, eps, seps, pad, &sc, out);
    scratch_free(&sc);

    csg_bvh_free(&bvh_a);
    csg_bvh_free(&bvh_b);

    double weld_tol = seps;
    bobc_mesh_weld(out, weld_tol);
    bobc_closed_result_t cr = bobc_kernel_check_closed(ctx, out->i0, out->i1, out->i2, out->tri_count, out->vert_count);
    if (!cr.closed) {
        csg_dedup_tris(out);
        csg_repair_tjunctions(out);
        csg_dedup_tris(out);
        cr = bobc_kernel_check_closed(ctx, out->i0, out->i1, out->i2, out->tri_count, out->vert_count);
        if (!cr.closed) {
            csg_peel_fins_and_close(out);
            csg_repair_tjunctions(out);
            bobc_mesh_weld(out, weld_tol * 4.0);
            csg_dedup_tris(out);
            csg_peel_fins_and_close(out);
            cr = bobc_kernel_check_closed(ctx, out->i0, out->i1, out->i2, out->tri_count, out->vert_count);
        }
    }
    if (out_cr) *out_cr = cr;
    bobc_mesh_update_bbox(out);
    return out;
}

bobc_mesh_t *bobc_csg_boolean(bobc_ctx_t *ctx, const bobc_mesh_t *a, const bobc_mesh_t *b, bobc_csg_op_t op) {
    if (!a || a->tri_count == 0) {
        if (op == BOBC_CSG_UNION && b) return bobc_mesh_clone(b);
        return bobc_mesh_new(ctx, 0, 0);
    }
    if (!b || b->tri_count == 0) {
        if (op == BOBC_CSG_INTERSECT) return bobc_mesh_new(ctx, 0, 0);
        return bobc_mesh_clone(a);
    }

    if (op == BOBC_CSG_CUT) {
        bobc_mesh_t *tarr[1] = { (bobc_mesh_t *)b };
        bobc_mesh_t *fast = csg_try_prism_through_cut(ctx, a, tarr, 1u);
        if (fast) return fast;
    }

    bobc_closed_result_t cr = {0};
    bobc_mesh_t *res = csg_boolean_once(ctx, a, b, op, &cr);
    if (!res || res->tri_count == 0 || cr.closed) return res;

    static const double NUDGES[4][4] = {
        {  3.7e-6, -2.9e-6,  4.1e-6,  0.0    },
        { -7.3e-6,  6.1e-6, -5.3e-6,  1.7e-5 },
        {  1.9e-5,  1.3e-5, -2.3e-5, -3.1e-5 },
        { -2.9e-5, -1.7e-5,  3.1e-5,  5.3e-5 }
    };
    for (int attempt = 0; attempt < 4; ++attempt) {
        bobc_mesh_t *bn = bobc_op_move(ctx, b, NUDGES[attempt][0], NUDGES[attempt][1], NUDGES[attempt][2]);
        if (!bn) break;
        if (NUDGES[attempt][3] != 0.0) {
            double ang = NUDGES[attempt][3];
            double ca = cos(ang), sa = sin(ang);
            double rm[12] = { ca, -sa, 0, 0,  sa, ca, 0, 0,  0, 0, 1, 0 };
            bobc_mesh_transform(bn, rm);
        }
        bobc_closed_result_t cr2 = {0};
        bobc_mesh_t *cand = csg_boolean_once(ctx, a, bn, op, &cr2);
        bobc_mesh_release(bn);
        if (!cand) continue;
        if (cr2.closed) { bobc_mesh_release(res); return cand; }
        if (cr2.boundary_edges + cr2.non_manifold_edges < cr.boundary_edges + cr.non_manifold_edges) {
            bobc_mesh_release(res); res = cand; cr = cr2;
        } else {
            bobc_mesh_release(cand);
        }
    }
    return res;
}

bobc_mesh_t *bobc_csg_batch(
    bobc_ctx_t *ctx, const bobc_mesh_t *base, bobc_mesh_t *const *tools, uint32_t count, bobc_csg_op_t op)
{
    if (!base) return NULL;
    if (count == 0) return bobc_mesh_clone(base);
    if (op == BOBC_CSG_CUT) {
        bobc_mesh_t *fast = csg_try_prism_through_cut(ctx, base, tools, count);
        if (fast) return fast;
    }
    if (count == 1) return bobc_csg_boolean(ctx, base, tools[0], op);

    if (op == BOBC_CSG_CUT || op == BOBC_CSG_UNION) {
        uint8_t *done = (uint8_t *)bobc_calloc(ctx, count, sizeof(uint8_t));
        bobc_mesh_t **batch = (bobc_mesh_t **)bobc_alloc(ctx, count * sizeof(bobc_mesh_t *));
        if (done && batch) {
            for (uint32_t i = 0; i < count; ++i) {
                if (tools[i]) bobc_mesh_update_bbox(tools[i]);
            }
            bobc_mesh_t *cur = bobc_mesh_clone(base);
            uint32_t remaining = count;
            while (remaining > 0 && cur) {
                uint32_t bn = 0;
                for (uint32_t i = 0; i < count; ++i) {
                    if (done[i]) continue;
                    if (!tools[i] || tools[i]->tri_count == 0) { done[i] = 1; remaining--; continue; }
                    bool overlaps_batch = false;
                    for (uint32_t j = 0; j < bn; ++j) {
                        if (aabb_overlap(tools[i]->bbox_min, tools[i]->bbox_max,
                                         batch[j]->bbox_min, batch[j]->bbox_max, 1e-4)) {
                            overlaps_batch = true;
                            break;
                        }
                    }
                    if (!overlaps_batch) {
                        batch[bn++] = tools[i];
                        done[i] = 1;
                        remaining--;
                        if (bn >= 64u) break;
                    }
                }
                if (bn == 0) break;
                bobc_mesh_t *tool_combined = (bn == 1) ? bobc_mesh_retain(batch[0]) : bobc_op_join(ctx, batch, bn);
                if (!tool_combined) { bobc_mesh_release(cur); cur = NULL; break; }
                bobc_mesh_t *next = bobc_csg_boolean(ctx, cur, tool_combined, op);
                bobc_mesh_release(tool_combined);
                bobc_mesh_release(cur);
                cur = next;
            }
            bobc_free(ctx, done, count);
            bobc_free(ctx, batch, count * sizeof(bobc_mesh_t *));
            return cur;
        }
        if (done) bobc_free(ctx, done, count);
        if (batch) bobc_free(ctx, batch, count * sizeof(bobc_mesh_t *));
    }

    bobc_mesh_t *cur = bobc_mesh_clone(base);
    for (uint32_t i = 0; i < count && cur; ++i) {
        if (!tools[i] || tools[i]->tri_count == 0) continue;
        bobc_mesh_t *next = bobc_csg_boolean(ctx, cur, tools[i], op);
        bobc_mesh_release(cur);
        cur = next;
    }
    return cur;
}

/* =========================================================================
 * Smooth Booleans & Surface Nets Remesher (BVH-Pruned Signed Distance Field)
 * ========================================================================= */

static double point_to_tri_dist(bobc_v3 p, bobc_v3 a, bobc_v3 b, bobc_v3 c) {
    bobc_v3 ab = v3_sub(b, a), ac = v3_sub(c, a), ap = v3_sub(p, a);
    double d1 = v3_dot(ab, ap), d2 = v3_dot(ac, ap);
    if (d1 <= 0.0 && d2 <= 0.0) return v3_len(ap);
    bobc_v3 bp = v3_sub(p, b);
    double d3 = v3_dot(ab, bp), d4 = v3_dot(ac, bp);
    if (d3 >= 0.0 && d4 <= d3) return v3_len(bp);
    double vc = d1 * d4 - d3 * d2;
    if (vc <= 0.0 && d1 >= 0.0 && d3 <= 0.0) {
        double v = d1 / (d1 - d3);
        return v3_len(v3_sub(p, v3_add(a, v3_mul(ab, v))));
    }
    bobc_v3 cp = v3_sub(p, c);
    double d5 = v3_dot(ab, cp), d6 = v3_dot(ac, cp);
    if (d6 >= 0.0 && d5 <= d6) return v3_len(cp);
    double vb = d5 * d2 - d1 * d6;
    if (vb <= 0.0 && d2 >= 0.0 && d6 <= 0.0) {
        double w = d2 / (d2 - d6);
        return v3_len(v3_sub(p, v3_add(a, v3_mul(ac, w))));
    }
    double va = d3 * d6 - d5 * d4;
    if (va <= 0.0 && (d4 - d3) >= 0.0 && (d5 - d6) >= 0.0) {
        double w = (d4 - d3) / ((d4 - d3) + (d5 - d6));
        return v3_len(v3_sub(p, v3_add(b, v3_mul(v3_sub(c, b), w))));
    }
    double denom = 1.0 / (va + vb + vc + 1e-30);
    double v = vb * denom, w = vc * denom;
    bobc_v3 q = v3_add(a, v3_add(v3_mul(ab, v), v3_mul(ac, w)));
    return v3_len(v3_sub(p, q));
}

static inline double point_aabb_dist2(bobc_v3 p, const double lo[3], const double hi[3]) {
    double dx = p.x < lo[0] ? (lo[0] - p.x) : (p.x > hi[0] ? (p.x - hi[0]) : 0.0);
    double dy = p.y < lo[1] ? (lo[1] - p.y) : (p.y > hi[1] ? (p.y - hi[1]) : 0.0);
    double dz = p.z < lo[2] ? (lo[2] - p.z) : (p.z > hi[2] ? (p.z - hi[2]) : 0.0);
    return dx * dx + dy * dy + dz * dz;
}

static double mesh_sdf_at(const csg_bvh_t *bvh, bobc_v3 p) {
    const bobc_mesh_t *m = bvh->mesh;
    if (!bvh->nodes || bvh->node_count == 0) return 1e30;
    double best = 1e30, best2 = 1e60;
    uint32_t stack[128];
    int sp = 0;
    stack[sp++] = 0;
    while (sp > 0) {
        const csg_bvh_node_t *nd = &bvh->nodes[stack[--sp]];
        if (point_aabb_dist2(p, nd->lo, nd->hi) >= best2) continue;
        if (nd->count > 0) {
            for (uint32_t i = 0; i < nd->count; ++i) {
                uint32_t t = bvh->tri_idx[nd->left + i];
                if (point_aabb_dist2(p, &bvh->t_lo[t * 3], &bvh->t_hi[t * 3]) >= best2) continue;
                bobc_v3 a = v3(m->vx[m->i0[t]], m->vy[m->i0[t]], m->vz[m->i0[t]]);
                bobc_v3 b = v3(m->vx[m->i1[t]], m->vy[m->i1[t]], m->vz[m->i1[t]]);
                bobc_v3 c = v3(m->vx[m->i2[t]], m->vy[m->i2[t]], m->vz[m->i2[t]]);
                double d = point_to_tri_dist(p, a, b, c);
                if (d < best) { best = d; best2 = d * d; }
            }
        } else if (sp + 2 <= 128) {
            double dl = point_aabb_dist2(p, bvh->nodes[nd->left].lo, bvh->nodes[nd->left].hi);
            double dr = point_aabb_dist2(p, bvh->nodes[nd->right].lo, bvh->nodes[nd->right].hi);
            /* Push farther child first so nearer child is popped first */
            if (dl < dr) {
                if (dr < best2) stack[sp++] = nd->right;
                if (dl < best2) stack[sp++] = nd->left;
            } else {
                if (dl < best2) stack[sp++] = nd->left;
                if (dr < best2) stack[sp++] = nd->right;
            }
        }
    }
    int cls = csg_classify_point(bvh, p, v3(0, 0, 1), false);
    return (cls < 0) ? -best : best;
}

static inline double smin_poly(double a, double b, double k) {
    if (k <= 1e-9) return a < b ? a : b;
    double h = bobc_clamp(0.5 + 0.5 * (b - a) / k, 0.0, 1.0);
    return b + (a - b) * h - k * h * (1.0 - h);
}

static inline bool sn_resolve_quad_checkerboard(float *grid, size_t i00, size_t i10, size_t i01, size_t i11) {
    bool n00 = grid[i00] < 0.0f, n10 = grid[i10] < 0.0f;
    bool n01 = grid[i01] < 0.0f, n11 = grid[i11] < 0.0f;
    if (n00 && n11 && !n10 && !n01) {
        size_t pick = (grid[i00] > grid[i11]) ? i00 : i11;
        grid[pick] = 1e-5f;
        return true;
    }
    if (n10 && n01 && !n00 && !n11) {
        size_t pick = (grid[i10] > grid[i01]) ? i10 : i01;
        grid[pick] = 1e-5f;
        return true;
    }
    return false;
}

static bobc_mesh_t *surface_nets_extract(
    bobc_ctx_t *ctx, float *grid, uint32_t nx, uint32_t ny, uint32_t nz,
    bobc_v3 origin, double step)
{
    if (nx < 3u || ny < 3u || nz < 3u) return bobc_mesh_new(ctx, 0, 0);

    /* Ensure outer boundary shell is strictly outside (>= +1e-5f) so no open boundary forms */
    for (uint32_t z = 0; z < nz; ++z) {
        for (uint32_t y = 0; y < ny; ++y) {
            for (uint32_t x = 0; x < nx; ++x) {
                if (x == 0u || x + 1u == nx || y == 0u || y + 1u == ny || z == 0u || z + 1u == nz) {
                    size_t idx = ((size_t)z * ny + y) * nx + x;
                    if (grid[idx] < 1e-5f) grid[idx] = 1e-5f;
                }
            }
        }
    }

    /* Monotonically resolve all 2x2 XY/YZ/XZ checkerboard saddle faces (every flip strictly
     * reduces negative grid vertices by 1, guaranteeing termination and NM=0, B=0 dual mesh). */
    for (int iter = 0; iter < 64; ++iter) {
        uint32_t flips = 0;
        for (uint32_t z = 1u; z + 1u < nz; ++z) {
            for (uint32_t y = 1u; y + 1u < ny; ++y) {
                for (uint32_t x = 1u; x + 1u < nx; ++x) {
                    size_t base = ((size_t)z * ny + y) * nx + x;
                    if (x + 2u < nx && y + 2u < ny) {
                        if (sn_resolve_quad_checkerboard(grid, base, base + 1u, base + nx, base + nx + 1u)) flips++;
                    }
                    if (y + 2u < ny && z + 2u < nz) {
                        size_t dz = (size_t)ny * nx;
                        if (sn_resolve_quad_checkerboard(grid, base, base + nx, base + dz, base + dz + nx)) flips++;
                    }
                    if (x + 2u < nx && z + 2u < nz) {
                        size_t dz = (size_t)ny * nx;
                        if (sn_resolve_quad_checkerboard(grid, base, base + 1u, base + dz, base + dz + 1u)) flips++;
                    }
                }
            }
        }
        if (flips == 0u) break;
    }

    uint32_t cells = (nx - 1u) * (ny - 1u) * (nz - 1u);
    uint32_t *cell_v = (uint32_t *)bobc_alloc(ctx, (size_t)cells * sizeof(uint32_t));
    if (!cell_v) return NULL;
    for (uint32_t i = 0; i < cells; ++i) cell_v[i] = UINT32_MAX;

    bobc_mesh_t *out = bobc_mesh_new(ctx, 256, 512);
    if (!out) { bobc_free(ctx, cell_v, (size_t)cells * sizeof(uint32_t)); return NULL; }

    static const int EDGES[12][2] = {
        {0,1},{2,3},{4,5},{6,7},{0,2},{1,3},{4,6},{5,7},{0,4},{1,5},{2,6},{3,7}
    };
    static const int OFF[8][3] = {
        {0,0,0},{1,0,0},{0,1,0},{1,1,0},{0,0,1},{1,0,1},{0,1,1},{1,1,1}
    };

    for (uint32_t z = 0; z + 1u < nz; ++z) {
        for (uint32_t y = 0; y + 1u < ny; ++y) {
            for (uint32_t x = 0; x + 1u < nx; ++x) {
                float val[8];
                int mask = 0;
                for (int c = 0; c < 8; ++c) {
                    val[c] = grid[((z + OFF[c][2]) * ny + (y + OFF[c][1])) * nx + (x + OFF[c][0])];
                    if (val[c] < 0.0f) mask |= (1 << c);
                }
                if (mask == 0 || mask == 255) continue;
                double sx = 0, sy = 0, sz = 0; int cnt = 0;
                for (int e = 0; e < 12; ++e) {
                    int a = EDGES[e][0], b = EDGES[e][1];
                    if ((val[a] < 0.0f) == (val[b] < 0.0f)) continue;
                    double t = (double)val[a] / ((double)val[a] - (double)val[b] + 1e-30);
                    sx += OFF[a][0] + t * (OFF[b][0] - OFF[a][0]);
                    sy += OFF[a][1] + t * (OFF[b][1] - OFF[a][1]);
                    sz += OFF[a][2] + t * (OFF[b][2] - OFF[a][2]);
                    cnt++;
                }
                if (cnt > 0) {
                    uint32_t cid = (z * (ny - 1u) + y) * (nx - 1u) + x;
                    cell_v[cid] = bobc_mesh_add_vert(out,
                        origin.x + ((double)x + sx / cnt) * step,
                        origin.y + ((double)y + sy / cnt) * step,
                        origin.z + ((double)z + sz / cnt) * step);
                }
            }
        }
    }

    uint32_t cx = nx - 1u, cy = ny - 1u;
    for (uint32_t z = 0u; z + 1u < nz; ++z) {
        for (uint32_t y = 0u; y + 1u < ny; ++y) {
            for (uint32_t x = 0u; x + 1u < nx; ++x) {
                float v0 = grid[(z * ny + y) * nx + x];
                if (y >= 1u && z >= 1u) {
                    float vx = grid[(z * ny + y) * nx + (x + 1u)];
                    if ((v0 < 0.0f) != (vx < 0.0f)) {
                        uint32_t a = cell_v[(z * cy + y) * cx + x], b = cell_v[(z * cy + (y - 1u)) * cx + x];
                        uint32_t c = cell_v[((z - 1u) * cy + (y - 1u)) * cx + x], d = cell_v[((z - 1u) * cy + y) * cx + x];
                        if (a != UINT32_MAX && b != UINT32_MAX && c != UINT32_MAX && d != UINT32_MAX) {
                            if (v0 < 0.0f) bobc_mesh_add_quad(out, a, b, c, d, 0u);
                            else           bobc_mesh_add_quad(out, a, d, c, b, 0u);
                        }
                    }
                }
                if (x >= 1u && z >= 1u) {
                    float vy = grid[(z * ny + (y + 1u)) * nx + x];
                    if ((v0 < 0.0f) != (vy < 0.0f)) {
                        uint32_t a = cell_v[(z * cy + y) * cx + x], b = cell_v[((z - 1u) * cy + y) * cx + x];
                        uint32_t c = cell_v[((z - 1u) * cy + y) * cx + (x - 1u)], d = cell_v[(z * cy + y) * cx + (x - 1u)];
                        if (a != UINT32_MAX && b != UINT32_MAX && c != UINT32_MAX && d != UINT32_MAX) {
                            if (v0 < 0.0f) bobc_mesh_add_quad(out, a, b, c, d, 0u);
                            else           bobc_mesh_add_quad(out, a, d, c, b, 0u);
                        }
                    }
                }
                if (x >= 1u && y >= 1u) {
                    float vz = grid[((z + 1u) * ny + y) * nx + x];
                    if ((v0 < 0.0f) != (vz < 0.0f)) {
                        uint32_t a = cell_v[(z * cy + y) * cx + x], b = cell_v[(z * cy + y) * cx + (x - 1u)];
                        uint32_t c = cell_v[(z * cy + (y - 1u)) * cx + (x - 1u)], d = cell_v[(z * cy + (y - 1u)) * cx + x];
                        if (a != UINT32_MAX && b != UINT32_MAX && c != UINT32_MAX && d != UINT32_MAX) {
                            if (v0 < 0.0f) bobc_mesh_add_quad(out, a, b, c, d, 0u);
                            else           bobc_mesh_add_quad(out, a, d, c, b, 0u);
                        }
                    }
                }
            }
        }
    }

    bobc_free(ctx, cell_v, (size_t)cells * sizeof(uint32_t));
    if (bobc_query_volume(out) < 0.0) bobc_mesh_flip_winding(out);
    bobc_mesh_update_bbox(out);
    return out;
}

bobc_mesh_t *bobc_csg_smooth(
    bobc_ctx_t *ctx, const bobc_mesh_t *a, const bobc_mesh_t *b,
    bobc_csg_op_t op, double r, double voxel_size)
{
    if (!a || !b) return a ? bobc_mesh_clone(a) : bobc_mesh_clone(b);
    bobc_mesh_update_bbox((bobc_mesh_t *)a);
    bobc_mesh_update_bbox((bobc_mesh_t *)b);
    double lo[3], hi[3];
    for (int k = 0; k < 3; ++k) {
        lo[k] = (a->bbox_min[k] < b->bbox_min[k] ? a->bbox_min[k] : b->bbox_min[k]) - r - 0.1;
        hi[k] = (a->bbox_max[k] > b->bbox_max[k] ? a->bbox_max[k] : b->bbox_max[k]) + r + 0.1;
    }
    double max_span = hi[0] - lo[0];
    if (hi[1] - lo[1] > max_span) max_span = hi[1] - lo[1];
    if (hi[2] - lo[2] > max_span) max_span = hi[2] - lo[2];
    double step = voxel_size > 1e-6 ? voxel_size : (max_span / 28.0);
    if (step < max_span / 48.0) step = max_span / 48.0;

    uint32_t nx = (uint32_t)ceil((hi[0] - lo[0]) / step) + 2u;
    uint32_t ny = (uint32_t)ceil((hi[1] - lo[1]) / step) + 2u;
    uint32_t nz = (uint32_t)ceil((hi[2] - lo[2]) / step) + 2u;
    size_t total = (size_t)nx * ny * nz;
    float *grid = (float *)bobc_alloc(ctx, total * sizeof(float));
    if (!grid) return bobc_csg_boolean(ctx, a, b, op);

    csg_bvh_t ba = {0}, bb = {0};
    if (!csg_bvh_init(&ba, ctx, a) || !csg_bvh_init(&bb, ctx, b)) {
        csg_bvh_free(&ba); csg_bvh_free(&bb);
        bobc_free(ctx, grid, total * sizeof(float));
        return NULL;
    }
    for (uint32_t z = 0; z < nz; ++z) {
        for (uint32_t y = 0; y < ny; ++y) {
            for (uint32_t x = 0; x < nx; ++x) {
                bobc_v3 p = v3(lo[0] + x * step, lo[1] + y * step, lo[2] + z * step);
                double da = mesh_sdf_at(&ba, p), db = mesh_sdf_at(&bb, p);
                double d = (op == BOBC_CSG_UNION) ? smin_poly(da, db, r)
                         : (op == BOBC_CSG_CUT)   ? -smin_poly(-da, db, r)
                                                  : -smin_poly(-da, -db, r);
                grid[(z * ny + y) * nx + x] = (float)d;
            }
        }
    }
    csg_bvh_free(&ba); csg_bvh_free(&bb);
    bobc_mesh_t *res = surface_nets_extract(ctx, grid, nx, ny, nz, v3(lo[0], lo[1], lo[2]), step);
    bobc_free(ctx, grid, total * sizeof(float));
    if (res) res->mat = a->mat;
    return res;
}

bobc_mesh_t *bobc_op_remesh(bobc_ctx_t *ctx, const bobc_mesh_t *m, double voxel_size) {
    if (!m || m->tri_count == 0) return bobc_mesh_clone(m);
    bobc_mesh_update_bbox((bobc_mesh_t *)m);
    double dx = m->bbox_max[0] - m->bbox_min[0], dy = m->bbox_max[1] - m->bbox_min[1], dz = m->bbox_max[2] - m->bbox_min[2];
    double diag = sqrt(dx * dx + dy * dy + dz * dz);
    double step = voxel_size > 1e-6 ? voxel_size : (diag / 28.0);
    double max_span = dx > dy ? (dx > dz ? dx : dz) : (dy > dz ? dy : dz);
    if (step < max_span / 44.0) step = max_span / 44.0;
    double lo[3] = { m->bbox_min[0] - step * 2.0, m->bbox_min[1] - step * 2.0, m->bbox_min[2] - step * 2.0 };
    double hi[3] = { m->bbox_max[0] + step * 2.0, m->bbox_max[1] + step * 2.0, m->bbox_max[2] + step * 2.0 };
    uint32_t nx = (uint32_t)ceil((hi[0] - lo[0]) / step) + 2u;
    uint32_t ny = (uint32_t)ceil((hi[1] - lo[1]) / step) + 2u;
    uint32_t nz = (uint32_t)ceil((hi[2] - lo[2]) / step) + 2u;
    size_t total = (size_t)nx * ny * nz;
    float *grid = (float *)bobc_alloc(ctx, total * sizeof(float));
    if (!grid) return bobc_mesh_clone(m);
    csg_bvh_t bvh = {0};
    if (!csg_bvh_init(&bvh, ctx, m)) {
        csg_bvh_free(&bvh);
        bobc_free(ctx, grid, total * sizeof(float));
        return NULL;
    }
    for (uint32_t z = 0; z < nz; ++z) {
        for (uint32_t y = 0; y < ny; ++y) {
            for (uint32_t x = 0; x < nx; ++x) {
                bobc_v3 p = v3(lo[0] + x * step, lo[1] + y * step, lo[2] + z * step);
                grid[(z * ny + y) * nx + x] = (float)mesh_sdf_at(&bvh, p);
            }
        }
    }
    csg_bvh_free(&bvh);
    bobc_mesh_t *res = surface_nets_extract(ctx, grid, nx, ny, nz, v3(lo[0], lo[1], lo[2]), step);
    bobc_free(ctx, grid, total * sizeof(float));
    if (res) res->mat = m->mat;
    return res;
}
