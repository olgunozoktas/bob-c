#include "core/internal.h"

/* =========================================================================
 * Spatial Queries: volume, clearance, 2D cross-section, 3D value noise
 * ========================================================================= */

double bobc_query_volume(const bobc_mesh_t *m) {
    if (!m || m->tri_count == 0) return 0.0;
    double vol6 = 0.0;
    for (uint32_t t = 0; t < m->tri_count; ++t) {
        uint32_t a = m->i0[t], b = m->i1[t], c = m->i2[t];
        bobc_v3 pa = v3(m->vx[a], m->vy[a], m->vz[a]);
        bobc_v3 pb = v3(m->vx[b], m->vy[b], m->vz[b]);
        bobc_v3 pc = v3(m->vx[c], m->vy[c], m->vz[c]);
        vol6 += v3_dot(pa, v3_cross(pb, pc));
    }
    return vol6 / 6.0;
}

static double pt_seg_dist2(bobc_v3 p, bobc_v3 a, bobc_v3 b) {
    bobc_v3 ab = v3_sub(b, a);
    double l2 = v3_len2(ab);
    if (l2 < 1e-20) return v3_len2(v3_sub(p, a));
    double t = bobc_clamp(v3_dot(v3_sub(p, a), ab) / l2, 0.0, 1.0);
    return v3_len2(v3_sub(p, v3_add(a, v3_mul(ab, t))));
}

static double pt_tri_dist2(bobc_v3 p, bobc_v3 a, bobc_v3 b, bobc_v3 c) {
    bobc_v3 ab = v3_sub(b, a), ac = v3_sub(c, a), ap = v3_sub(p, a);
    bobc_v3 n = v3_cross(ab, ac);
    double n2 = v3_len2(n);
    if (n2 > 1e-20) {
        double d = v3_dot(ap, n) / n2;
        bobc_v3 q = v3_sub(p, v3_mul(n, d));
        if (v3_dot(v3_cross(ab, v3_sub(q, a)), n) >= 0.0 &&
            v3_dot(v3_cross(v3_sub(c, b), v3_sub(q, b)), n) >= 0.0 &&
            v3_dot(v3_cross(v3_sub(a, c), v3_sub(q, c)), n) >= 0.0) {
            return v3_len2(v3_sub(p, q));
        }
    }
    double d0 = pt_seg_dist2(p, a, b);
    double d1 = pt_seg_dist2(p, b, c);
    double d2 = pt_seg_dist2(p, c, a);
    return d0 < d1 ? (d0 < d2 ? d0 : d2) : (d1 < d2 ? d1 : d2);
}

static bool mesh_point_strictly_inside(const bobc_mesh_t *m, bobc_v3 p) {
    if (!m || m->tri_count == 0) return false;
    if (p.x <= m->bbox_min[0] + 1e-7 || p.x >= m->bbox_max[0] - 1e-7 ||
        p.y <= m->bbox_min[1] + 1e-7 || p.y >= m->bbox_max[1] - 1e-7 ||
        p.z <= m->bbox_min[2] + 1e-7 || p.z >= m->bbox_max[2] - 1e-7) return false;
    /* Deterministic skewed ray to avoid vertex/edge grazing */
    const bobc_v3 dir = { 0.71314159, 0.51732051, 0.47291827 };
    uint32_t hits = 0;
    for (uint32_t t = 0; t < m->tri_count; ++t) {
        uint32_t i0 = m->i0[t], i1 = m->i1[t], i2 = m->i2[t];
        bobc_v3 v0 = v3(m->vx[i0], m->vy[i0], m->vz[i0]);
        bobc_v3 e1 = v3_sub(v3(m->vx[i1], m->vy[i1], m->vz[i1]), v0);
        bobc_v3 e2 = v3_sub(v3(m->vx[i2], m->vy[i2], m->vz[i2]), v0);
        bobc_v3 h = v3_cross(dir, e2);
        double det = v3_dot(e1, h);
        if (fabs(det) < 1e-14) continue;
        double inv_det = 1.0 / det;
        bobc_v3 s = v3_sub(p, v0);
        double u = v3_dot(s, h) * inv_det;
        if (u < 0.0 || u > 1.0) continue;
        bobc_v3 q = v3_cross(s, e1);
        double v = v3_dot(dir, q) * inv_det;
        if (v < 0.0 || u + v > 1.0) continue;
        double rt = v3_dot(e2, q) * inv_det;
        if (rt > 1e-9) hits++;
    }
    return (hits & 1u) != 0u;
}

static bool mesh_has_point_inside(const bobc_mesh_t *probe, const bobc_mesh_t *host) {
    bobc_v3 ctr = v3(0.5 * (probe->bbox_min[0] + probe->bbox_max[0]),
                     0.5 * (probe->bbox_min[1] + probe->bbox_max[1]),
                     0.5 * (probe->bbox_min[2] + probe->bbox_max[2]));
    if (mesh_point_strictly_inside(probe, ctr) && mesh_point_strictly_inside(host, ctr)) return true;
    uint32_t step = probe->vert_count > 256 ? (probe->vert_count / 256u) : 1u;
    for (uint32_t i = 0; i < probe->vert_count; i += step) {
        bobc_v3 p = v3(probe->vx[i], probe->vy[i], probe->vz[i]);
        if (mesh_point_strictly_inside(host, p)) return true;
    }
    return false;
}

double bobc_query_clearance(const bobc_mesh_t *a, const bobc_mesh_t *b) {
    if (!a || !b || a->vert_count == 0 || b->vert_count == 0) return 1e9;
    bobc_mesh_update_bbox((bobc_mesh_t *)a);
    bobc_mesh_update_bbox((bobc_mesh_t *)b);

    /* Fast AABB gap lower bound */
    double gx = 0.0, gy = 0.0, gz = 0.0;
    if (a->bbox_max[0] < b->bbox_min[0]) gx = b->bbox_min[0] - a->bbox_max[0];
    else if (b->bbox_max[0] < a->bbox_min[0]) gx = a->bbox_min[0] - b->bbox_max[0];
    if (a->bbox_max[1] < b->bbox_min[1]) gy = b->bbox_min[1] - a->bbox_max[1];
    else if (b->bbox_max[1] < a->bbox_min[1]) gy = a->bbox_min[1] - b->bbox_max[1];
    if (a->bbox_max[2] < b->bbox_min[2]) gz = b->bbox_min[2] - a->bbox_max[2];
    else if (b->bbox_max[2] < a->bbox_min[2]) gz = a->bbox_min[2] - b->bbox_max[2];

    /* Check overlap via exact intersection test if AABBs overlap */
    double best2 = 1e30;
    uint32_t step_a = a->vert_count > 512 ? (a->vert_count / 512u) : 1u;
    uint32_t step_b = b->tri_count > 512 ? (b->tri_count / 512u) : 1u;
    for (uint32_t i = 0; i < a->vert_count; i += step_a) {
        bobc_v3 p = v3(a->vx[i], a->vy[i], a->vz[i]);
        /* Prune vertex against B's full AABB */
        double bdx = p.x < b->bbox_min[0] ? (b->bbox_min[0] - p.x) : (p.x > b->bbox_max[0] ? (p.x - b->bbox_max[0]) : 0.0);
        double bdy = p.y < b->bbox_min[1] ? (b->bbox_min[1] - p.y) : (p.y > b->bbox_max[1] ? (p.y - b->bbox_max[1]) : 0.0);
        double bdz = p.z < b->bbox_min[2] ? (b->bbox_min[2] - p.z) : (p.z > b->bbox_max[2] ? (p.z - b->bbox_max[2]) : 0.0);
        if (bdx * bdx + bdy * bdy + bdz * bdz >= best2) continue;
        for (uint32_t t = 0; t < b->tri_count; t += step_b) {
            uint32_t i0 = b->i0[t], i1 = b->i1[t], i2 = b->i2[t];
            double x0 = b->vx[i0], x1 = b->vx[i1], x2 = b->vx[i2];
            double tlo_x = x0 < x1 ? (x0 < x2 ? x0 : x2) : (x1 < x2 ? x1 : x2);
            double thi_x = x0 > x1 ? (x0 > x2 ? x0 : x2) : (x1 > x2 ? x1 : x2);
            double dx = p.x < tlo_x ? (tlo_x - p.x) : (p.x > thi_x ? (p.x - thi_x) : 0.0);
            if (dx * dx >= best2) continue;
            double y0 = b->vy[i0], y1 = b->vy[i1], y2 = b->vy[i2];
            double tlo_y = y0 < y1 ? (y0 < y2 ? y0 : y2) : (y1 < y2 ? y1 : y2);
            double thi_y = y0 > y1 ? (y0 > y2 ? y0 : y2) : (y1 > y2 ? y1 : y2);
            double dy = p.y < tlo_y ? (tlo_y - p.y) : (p.y > thi_y ? (p.y - thi_y) : 0.0);
            if (dx * dx + dy * dy >= best2) continue;
            double z0 = b->vz[i0], z1 = b->vz[i1], z2 = b->vz[i2];
            double tlo_z = z0 < z1 ? (z0 < z2 ? z0 : z2) : (z1 < z2 ? z1 : z2);
            double thi_z = z0 > z1 ? (z0 > z2 ? z0 : z2) : (z1 > z2 ? z1 : z2);
            double dz = p.z < tlo_z ? (tlo_z - p.z) : (p.z > thi_z ? (p.z - thi_z) : 0.0);
            if (dx * dx + dy * dy + dz * dz >= best2) continue;
            double d2 = pt_tri_dist2(p, v3(x0, y0, z0), v3(x1, y1, z1), v3(x2, y2, z2));
            if (d2 < best2) {
                best2 = d2;
                if (best2 < 1e-12) break;
            }
        }
        if (best2 < 1e-12) break;
    }

    if (gx == 0.0 && gy == 0.0 && gz == 0.0) {
        double ox = (a->bbox_max[0] < b->bbox_max[0] ? a->bbox_max[0] : b->bbox_max[0]) -
                    (a->bbox_min[0] > b->bbox_min[0] ? a->bbox_min[0] : b->bbox_min[0]);
        double oy = (a->bbox_max[1] < b->bbox_max[1] ? a->bbox_max[1] : b->bbox_max[1]) -
                    (a->bbox_min[1] > b->bbox_min[1] ? a->bbox_min[1] : b->bbox_min[1]);
        double oz = (a->bbox_max[2] < b->bbox_max[2] ? a->bbox_max[2] : b->bbox_max[2]) -
                    (a->bbox_min[2] > b->bbox_min[2] ? a->bbox_min[2] : b->bbox_min[2]);
        if (ox > 1e-6 && oy > 1e-6 && oz > 1e-6) {
            if (best2 < 1e-10 || mesh_has_point_inside(a, b) || mesh_has_point_inside(b, a)) {
                double min_ov = ox < oy ? (ox < oz ? ox : oz) : (oy < oz ? oy : oz);
                return -min_ov;
            }
        }
    }
    return sqrt(best2);
}

void bobc_query_section(const bobc_mesh_t *m, double z, uint32_t *out_loops, double *out_area, double *out_perim) {
    if (out_loops) *out_loops = 0;
    if (out_area) *out_area = 0.0;
    if (out_perim) *out_perim = 0.0;
    if (!m || m->tri_count == 0) return;

    double area2 = 0.0, perim = 0.0;
    uint32_t segs = 0;
    for (uint32_t t = 0; t < m->tri_count; ++t) {
        uint32_t ids[3] = { m->i0[t], m->i1[t], m->i2[t] };
        bobc_v3 p[3] = {
            v3(m->vx[ids[0]], m->vy[ids[0]], m->vz[ids[0]]),
            v3(m->vx[ids[1]], m->vy[ids[1]], m->vz[ids[1]]),
            v3(m->vx[ids[2]], m->vy[ids[2]], m->vz[ids[2]])
        };
        double d[3] = { p[0].z - z, p[1].z - z, p[2].z - z };
        bobc_v2 hit[2];
        int nh = 0;
        for (int e = 0; e < 3 && nh < 2; ++e) {
            int ne = (e + 1) % 3;
            if ((d[e] <= 0.0 && d[ne] > 0.0) || (d[e] > 0.0 && d[ne] <= 0.0)) {
                double f = d[e] / (d[e] - d[ne]);
                hit[nh].x = p[e].x + (p[ne].x - p[e].x) * f;
                hit[nh].y = p[e].y + (p[ne].y - p[e].y) * f;
                nh++;
            }
        }
        if (nh == 2) {
            /* Orient segment consistently with outward face normal in XY */
            bobc_v3 n = v3_cross(v3_sub(p[1], p[0]), v3_sub(p[2], p[0]));
            bobc_v2 a = hit[0], b = hit[1];
            /* Edge vector (b-a) rotated -90 deg should align with (n.x, n.y) */
            double ex = b.x - a.x, ey = b.y - a.y;
            if (ey * n.x - ex * n.y < 0.0) { bobc_v2 tmp = a; a = b; b = tmp; }
            area2 += a.x * b.y - b.x * a.y;
            perim += sqrt(ex * ex + ey * ey);
            segs++;
        }
    }
    if (out_area) *out_area = fabs(0.5 * area2);
    if (out_perim) *out_perim = perim;
    if (out_loops) *out_loops = segs >= 3 ? 1u : 0u;
}

static inline double hash3_f(int ix, int iy, int iz, uint32_t seed) {
    uint32_t h = (uint32_t)ix * 374761393u + (uint32_t)iy * 668265263u +
                 (uint32_t)iz * 2147483647u + seed * 1597334677u;
    h = (h ^ (h >> 13)) * 1274126177u;
    h ^= (h >> 16);
    return (double)(h & 0xFFFFFFu) / (double)0x1000000u;
}

double bobc_query_noise3(double x, double y, double z, uint32_t seed) {
    int ix = (int)floor(x), iy = (int)floor(y), iz = (int)floor(z);
    double fx = x - ix, fy = y - iy, fz = z - iz;
    double ux = fx * fx * (3.0 - 2.0 * fx);
    double uy = fy * fy * (3.0 - 2.0 * fy);
    double uz = fz * fz * (3.0 - 2.0 * fz);
    double c000 = hash3_f(ix,   iy,   iz,   seed), c100 = hash3_f(ix+1, iy,   iz,   seed);
    double c010 = hash3_f(ix,   iy+1, iz,   seed), c110 = hash3_f(ix+1, iy+1, iz,   seed);
    double c001 = hash3_f(ix,   iy,   iz+1, seed), c101 = hash3_f(ix+1, iy,   iz+1, seed);
    double c011 = hash3_f(ix,   iy+1, iz+1, seed), c111 = hash3_f(ix+1, iy+1, iz+1, seed);
    double x00 = c000 + (c100 - c000) * ux, x10 = c010 + (c110 - c010) * ux;
    double x01 = c001 + (c101 - c001) * ux, x11 = c011 + (c111 - c011) * ux;
    double y0 = x00 + (x10 - x00) * uy, y1 = x01 + (x11 - x01) * uy;
    return y0 + (y1 - y0) * uz;
}

void bobc_query_center_of_mass(const bobc_mesh_t *m, double out_com[3]) {
    out_com[0] = out_com[1] = out_com[2] = 0.0;
    if (!m || m->tri_count == 0) return;
    double vol6 = 0.0;
    double cx = 0.0, cy = 0.0, cz = 0.0;
    for (uint32_t t = 0; t < m->tri_count; ++t) {
        uint32_t a = m->i0[t], b = m->i1[t], c = m->i2[t];
        bobc_v3 pa = v3(m->vx[a], m->vy[a], m->vz[a]);
        bobc_v3 pb = v3(m->vx[b], m->vy[b], m->vz[b]);
        bobc_v3 pc = v3(m->vx[c], m->vy[c], m->vz[c]);
        double v6 = v3_dot(pa, v3_cross(pb, pc));
        vol6 += v6;
        cx += v6 * (pa.x + pb.x + pc.x);
        cy += v6 * (pa.y + pb.y + pc.y);
        cz += v6 * (pa.z + pb.z + pc.z);
    }
    if (fabs(vol6) > 1e-15) {
        out_com[0] = cx / (4.0 * vol6);
        out_com[1] = cy / (4.0 * vol6);
        out_com[2] = cz / (4.0 * vol6);
    } else {
        bobc_mesh_update_bbox((bobc_mesh_t *)m);
        out_com[0] = 0.5 * (m->bbox_min[0] + m->bbox_max[0]);
        out_com[1] = 0.5 * (m->bbox_min[1] + m->bbox_max[1]);
        out_com[2] = 0.5 * (m->bbox_min[2] + m->bbox_max[2]);
    }
}

double bobc_query_overhang_ratio(const bobc_mesh_t *m, double max_angle_deg) {
    if (!m || m->tri_count == 0) return 0.0;
    bobc_mesh_update_bbox((bobc_mesh_t *)m);
    double z_floor = m->bbox_min[2] + 1e-4;
    double thresh = -sin(bobc_deg2rad(max_angle_deg > 0.0 ? max_angle_deg : 45.0));
    double total_area = 0.0, overhang_area = 0.0;
    for (uint32_t t = 0; t < m->tri_count; ++t) {
        uint32_t a = m->i0[t], b = m->i1[t], c = m->i2[t];
        bobc_v3 pa = v3(m->vx[a], m->vy[a], m->vz[a]);
        bobc_v3 pb = v3(m->vx[b], m->vy[b], m->vz[b]);
        bobc_v3 pc = v3(m->vx[c], m->vy[c], m->vz[c]);
        bobc_v3 cr = v3_cross(v3_sub(pb, pa), v3_sub(pc, pa));
        double area = 0.5 * v3_len(cr);
        if (area < 1e-15) continue;
        total_area += area;
        double nz = cr.z / (2.0 * area);
        double avg_z = (pa.z + pb.z + pc.z) / 3.0;
        /* Downward-facing surfaces strictly above build plate exceeding overhang angle */
        if (nz < thresh && avg_z > z_floor) {
            overhang_area += area;
        }
    }
    return total_area > 1e-15 ? (overhang_area / total_area) : 0.0;
}
