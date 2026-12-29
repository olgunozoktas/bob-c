#include "core/internal.h"

/* =========================================================================
 * Topological, Geometric & Craftsmanship Invariants
 * - Watertightness via bobc_kernel_check_closed
 * - Connected components via Union-Find (path compression + rank)
 * - Exact Euler genus g = C - (V_used - E_undir + F) / 2
 * - Signed volume, absolute volume, surface area, AABB
 * - Sculta-inspired craftsmanship diagnostics:
 *   planar mounting regions, cylindrical bore count, estimated min wall thickness
 * ========================================================================= */

static uint32_t uf_find(uint32_t *parent, uint32_t x) {
    while (parent[x] != x) {
        parent[x] = parent[parent[x]];
        x = parent[x];
    }
    return x;
}

static void uf_unite(uint32_t *parent, uint8_t *rank, uint32_t a, uint32_t b) {
    uint32_t ra = uf_find(parent, a);
    uint32_t rb = uf_find(parent, b);
    if (ra == rb) return;
    if (rank[ra] < rank[rb]) { uint32_t t = ra; ra = rb; rb = t; }
    parent[rb] = ra;
    if (rank[ra] == rank[rb]) rank[ra]++;
}

bobc_status_t bobc_kernel_compute_invariants(
    bobc_ctx_t *ctx,
    const bobc_mesh_t *mesh,
    const char *name,
    bobc_part_report_t *out)
{
    if (!mesh || !out) return BOBC_ERR_INVALID_ARG;
    memset(out, 0, sizeof(*out));
    if (name) {
        size_t nlen = strlen(name);
        if (nlen >= sizeof(out->name)) nlen = sizeof(out->name) - 1;
        memcpy(out->name, name, nlen);
        out->name[nlen] = '\0';
    }
    if (mesh->mat.is_set && mesh->mat.name[0]) {
        size_t mlen = strlen(mesh->mat.name);
        if (mlen >= sizeof(out->material)) mlen = sizeof(out->material) - 1;
        memcpy(out->material, mesh->mat.name, mlen);
        out->material[mlen] = '\0';
    }

    uint32_t vc = mesh->vert_count;
    uint32_t tc = mesh->tri_count;
    out->verts = vc;
    out->tris = tc;
    out->faces = tc;

    if (vc == 0 || tc == 0) {
        return BOBC_OK;
    }

    bobc_simd_compute_bbox(
        ctx ? ctx->simd_tier : BOBC_SIMD_SCALAR,
        mesh->vx, mesh->vy, mesh->vz, vc,
        out->bbox_min, out->bbox_max);

    /* Closed edge & manifold check */
    bobc_closed_result_t cr = bobc_kernel_check_closed(ctx, mesh->i0, mesh->i1, mesh->i2, tc, vc);
    out->watertight = cr.closed;
    out->boundary_edges = cr.boundary_edges;
    out->non_manifold_edges = cr.non_manifold_edges;
    out->degenerate_tris = cr.degenerate_tris;
    if (cr.has_open_edge && cr.open_edge_v0 < vc && cr.open_edge_v1 < vc) {
        out->has_open_at = true;
        out->open_at[0] = 0.5 * (mesh->vx[cr.open_edge_v0] + mesh->vx[cr.open_edge_v1]);
        out->open_at[1] = 0.5 * (mesh->vy[cr.open_edge_v0] + mesh->vy[cr.open_edge_v1]);
        out->open_at[2] = 0.5 * (mesh->vz[cr.open_edge_v0] + mesh->vz[cr.open_edge_v1]);
    }

    /* Volume, surface area, Union-Find components, and planar face buckets */
    uint32_t *parent = (uint32_t *)bobc_alloc(ctx, (size_t)vc * sizeof(uint32_t));
    uint8_t *rank = (uint8_t *)bobc_calloc(ctx, (size_t)vc, sizeof(uint8_t));
    uint8_t *used = (uint8_t *)bobc_calloc(ctx, (size_t)vc, sizeof(uint8_t));
    if (!parent || !rank || !used) {
        if (parent) bobc_free(ctx, parent, (size_t)vc * sizeof(uint32_t));
        if (rank) bobc_free(ctx, rank, (size_t)vc);
        if (used) bobc_free(ctx, used, (size_t)vc);
        return BOBC_ERR_OOM;
    }
    for (uint32_t v = 0; v < vc; ++v) parent[v] = v;

    double vol6 = 0.0;
    double area2 = 0.0;
    /* Track 6 cardinal planar regions (+X/-X/+Y/-Y/+Z/-Z) + concave cylindrical bore triangles */
    uint32_t axis_planes_mask = 0u;
    uint32_t hole_tris = 0u;

    for (uint32_t t = 0; t < tc; ++t) {
        uint32_t a = mesh->i0[t], b = mesh->i1[t], c = mesh->i2[t];
        if (a >= vc || b >= vc || c >= vc) continue;
        used[a] = used[b] = used[c] = 1u;
        uf_unite(parent, rank, a, b);
        uf_unite(parent, rank, b, c);

        bobc_v3 pa = v3(mesh->vx[a], mesh->vy[a], mesh->vz[a]);
        bobc_v3 pb = v3(mesh->vx[b], mesh->vy[b], mesh->vz[b]);
        bobc_v3 pc = v3(mesh->vx[c], mesh->vy[c], mesh->vz[c]);

        bobc_v3 ab = v3_sub(pb, pa);
        bobc_v3 ac = v3_sub(pc, pa);
        bobc_v3 crv = v3_cross(ab, ac);
        double alen = v3_len(crv);
        area2 += alen;
        vol6 += v3_dot(pa, v3_cross(pb, pc));

        if (alen > 1e-14) {
            bobc_v3 n = v3_mul(crv, 1.0 / alen);
            if (n.x > 0.999) axis_planes_mask |= 1u;
            else if (n.x < -0.999) axis_planes_mask |= 2u;
            else if (n.y > 0.999) axis_planes_mask |= 4u;
            else if (n.y < -0.999) axis_planes_mask |= 8u;
            else if (n.z > 0.999) axis_planes_mask |= 16u;
            else if (n.z < -0.999) axis_planes_mask |= 32u;
        }
        if (mesh->face_tag && mesh->face_tag[t] == 4u) hole_tris++;
    }

    out->signed_volume = vol6 / 6.0;
    out->volume = fabs(out->signed_volume);
    out->surface_area = 0.5 * area2;

    uint32_t v_used = 0u;
    uint32_t comps = 0u;
    for (uint32_t v = 0; v < vc; ++v) {
        if (used[v]) {
            v_used++;
            if (uf_find(parent, v) == v) comps++;
        }
    }
    out->components = comps;

    if (out->watertight && comps > 0) {
        /* For a closed 2-manifold triangulation: 2E = 3F, chi = V - E + F = 2C - 2g */
        int64_t E_undir = ((int64_t)tc * 3LL) / 2LL;
        int64_t chi = (int64_t)v_used - E_undir + (int64_t)tc;
        int64_t two_g = 2LL * (int64_t)comps - chi;
        out->genus = (int32_t)(two_g / 2LL);
    } else {
        out->genus = 0;
    }

    /* Craftsmanship heuristics: planar regions, bore count, volume-to-area wall estimate */
    uint32_t pf = 0u;
    for (int k = 0; k < 6; ++k) if (axis_planes_mask & (1u << k)) pf++;
    out->planar_faces = pf;
    out->bore_count = (out->genus > 0) ? (uint32_t)out->genus : (hole_tris >= 16u ? 1u : 0u);
    if (out->surface_area > 1e-12 && out->volume > 1e-15) {
        /* Effective thickness proxy 2*V/A bounded by minimum AABB dimension */
        double sx = out->bbox_max[0] - out->bbox_min[0];
        double sy = out->bbox_max[1] - out->bbox_min[1];
        double sz = out->bbox_max[2] - out->bbox_min[2];
        double min_dim = sx < sy ? (sx < sz ? sx : sz) : (sy < sz ? sy : sz);
        double eff = 2.0 * out->volume / out->surface_area;
        out->min_wall_thickness = eff < min_dim ? eff : min_dim;
    }

    bobc_free(ctx, parent, (size_t)vc * sizeof(uint32_t));
    bobc_free(ctx, rank, (size_t)vc);
    bobc_free(ctx, used, (size_t)vc);
    return BOBC_OK;
}
