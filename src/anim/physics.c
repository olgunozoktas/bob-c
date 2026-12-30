#include "core/internal.h"

/* =========================================================================
 * Bob-C Wave 11 Zero-Dependency 6-DOF Rigid-Body Physics Engine (`drop()`)
 * Full Bob v1.4 parity: gravity, bounce, Coulomb friction, OBB/Sphere/Mesh
 * collisions, angular toppling torque, rest-sleep skipping & static bowls.
 * 100% portable ISO C23 + freestanding WebAssembly (zero external deps).
 * ========================================================================= */

typedef struct {
    double w, x, y, z;
} phys_q_t;

static inline phys_q_t q_id(void) { return (phys_q_t){ 1.0, 0.0, 0.0, 0.0 }; }

static inline phys_q_t q_norm(phys_q_t q) {
    double l = sqrt(q.w*q.w + q.x*q.x + q.y*q.y + q.z*q.z);
    if (l < 1e-12) return q_id();
    double inv = 1.0 / l;
    return (phys_q_t){ q.w*inv, q.x*inv, q.y*inv, q.z*inv };
}

static inline phys_q_t q_mul(phys_q_t a, phys_q_t b) {
    return (phys_q_t){
        a.w*b.w - a.x*b.x - a.y*b.y - a.z*b.z,
        a.w*b.x + a.x*b.w + a.y*b.z - a.z*b.y,
        a.w*b.y - a.x*b.z + a.y*b.w + a.z*b.x,
        a.w*b.z + a.x*b.y - a.y*b.x + a.z*b.w
    };
}

static inline void q_to_mat3(phys_q_t q, double R[9]) {
    double xx = q.x*q.x, yy = q.y*q.y, zz = q.z*q.z;
    double xy = q.x*q.y, xz = q.x*q.z, yz = q.y*q.z;
    double wx = q.w*q.x, wy = q.w*q.y, wz = q.w*q.z;
    R[0] = 1.0 - 2.0*(yy + zz); R[1] = 2.0*(xy - wz);       R[2] = 2.0*(xz + wy);
    R[3] = 2.0*(xy + wz);       R[4] = 1.0 - 2.0*(xx + zz); R[5] = 2.0*(yz - wx);
    R[6] = 2.0*(xz - wy);       R[7] = 2.0*(yz + wx);       R[8] = 1.0 - 2.0*(xx + yy);
}

static inline bobc_v3 mat3_mul(const double R[9], bobc_v3 v) {
    return v3(R[0]*v.x + R[1]*v.y + R[2]*v.z,
              R[3]*v.x + R[4]*v.y + R[5]*v.z,
              R[6]*v.x + R[7]*v.y + R[8]*v.z);
}

static inline bobc_v3 mat3_tmul(const double R[9], bobc_v3 v) {
    return v3(R[0]*v.x + R[3]*v.y + R[6]*v.z,
              R[1]*v.x + R[4]*v.y + R[7]*v.z,
              R[2]*v.x + R[5]*v.y + R[8]*v.z);
}

typedef struct {
    size_t part_idx;
    bobc_v3 c0;         /* initial local centroid */
    bobc_v3 pos;        /* current world COM */
    phys_q_t q;         /* orientation quaternion */
    double R[9];        /* cached rotation matrix */
    bobc_v3 vel;        /* linear velocity m/s */
    bobc_v3 omega;      /* angular velocity rad/s */
    bobc_v3 half;       /* local OBB half-extents */
    double radius;      /* bounding sphere radius */
    double sph_r;       /* effective sphere radius for spherical shapes */
    bool is_sphere;
    double inv_mass;
    bobc_v3 inv_inertia_local;
    double bounce;
    double friction;
    double gravity;
    bool sleeping;
    int sleep_frames;
} phys_body_t;

typedef struct {
    bobc_v3 a, b, c;
    bobc_v3 n;
    bobc_v3 lo, hi;
} phys_stat_tri_t;

static bool part_matches_drop(const char *part_name, const char *target) {
    if (!part_name || !target || !target[0]) return false;
    if (strcmp(part_name, target) == 0) return true;
    size_t tl = strlen(target);
    if (strncmp(part_name, target, tl) == 0 && part_name[tl] == '_' &&
        part_name[tl + 1] >= '0' && part_name[tl + 1] <= '9') {
        return true;
    }
    return false;
}

/* Compute world inverse inertia times vector: R * I_inv_local * R^T * v */
static inline bobc_v3 apply_inv_inertia(const phys_body_t *b, bobc_v3 v) {
    bobc_v3 loc = mat3_tmul(b->R, v);
    loc.x *= b->inv_inertia_local.x;
    loc.y *= b->inv_inertia_local.y;
    loc.z *= b->inv_inertia_local.z;
    return mat3_mul(b->R, loc);
}

static void resolve_contact_static(
    phys_body_t *a, bobc_v3 cp, bobc_v3 n, double pen)
{
    if (pen <= 0.0 || a->inv_mass <= 0.0) return;
    /* Positional correction (Baumgarte / slop) */
    double corr = pen > 1e-4 ? (pen - 1e-4) * 0.72 : 0.0;
    a->pos = v3_add(a->pos, v3_mul(n, corr));

    bobc_v3 ra = v3_sub(cp, a->pos);
    bobc_v3 va = v3_add(a->vel, v3_cross(a->omega, ra));
    double vn = v3_dot(va, n);
    if (vn >= 0.0) return;

    bobc_v3 rn = v3_cross(ra, n);
    bobc_v3 irn = apply_inv_inertia(a, rn);
    double denom = a->inv_mass + v3_dot(n, v3_cross(irn, ra));
    if (denom < 1e-12) return;

    double e = (vn < -0.45) ? a->bounce : 0.0;
    double jn = -(1.0 + e) * vn / denom;
    if (jn <= 0.0) return;

    bobc_v3 imp_n = v3_mul(n, jn);
    a->vel = v3_add(a->vel, v3_mul(imp_n, a->inv_mass));
    a->omega = v3_add(a->omega, apply_inv_inertia(a, v3_cross(ra, imp_n)));

    /* Coulomb friction only when normal impulse > 0 */
    if (a->friction > 1e-6) {
        va = v3_add(a->vel, v3_cross(a->omega, ra));
        bobc_v3 vt = v3_sub(va, v3_mul(n, v3_dot(va, n)));
        double vt_len = v3_len(vt);
        if (vt_len > 1e-6) {
            bobc_v3 tdir = v3_mul(vt, 1.0 / vt_len);
            bobc_v3 rt = v3_cross(ra, tdir);
            double tden = a->inv_mass + v3_dot(tdir, v3_cross(apply_inv_inertia(a, rt), ra));
            if (tden > 1e-12) {
                double jt = -vt_len / tden;
                double max_jt = jn * a->friction;
                if (jt < -max_jt) jt = -max_jt;
                if (jt >  max_jt) jt =  max_jt;
                bobc_v3 imp_t = v3_mul(tdir, jt);
                a->vel = v3_add(a->vel, v3_mul(imp_t, a->inv_mass));
                a->omega = v3_add(a->omega, apply_inv_inertia(a, v3_cross(ra, imp_t)));
            }
        }
    }
}

static void resolve_contact_pair(
    phys_body_t *a, phys_body_t *b, bobc_v3 cp, bobc_v3 n, double pen)
{
    if (pen <= 0.0) return;
    double im_sum = a->inv_mass + b->inv_mass;
    if (im_sum <= 1e-12) return;

    /* Wake up sleeping bodies upon energetic contact */
    if (pen > 5e-4) {
        if (!a->sleeping) { b->sleeping = false; b->sleep_frames = 0; }
        if (!b->sleeping) { a->sleeping = false; a->sleep_frames = 0; }
    }

    double corr = pen > 1e-4 ? (pen - 1e-4) * 0.65 / im_sum : 0.0;
    a->pos = v3_sub(a->pos, v3_mul(n, corr * a->inv_mass));
    b->pos = v3_add(b->pos, v3_mul(n, corr * b->inv_mass));

    bobc_v3 ra = v3_sub(cp, a->pos);
    bobc_v3 rb = v3_sub(cp, b->pos);
    bobc_v3 va = v3_add(a->vel, v3_cross(a->omega, ra));
    bobc_v3 vb = v3_add(b->vel, v3_cross(b->omega, rb));
    bobc_v3 rv = v3_sub(vb, va);
    double vn = v3_dot(rv, n);
    if (vn >= 0.0) return;

    bobc_v3 rna = v3_cross(ra, n);
    bobc_v3 rnb = v3_cross(rb, n);
    double denom = im_sum
        + v3_dot(n, v3_cross(apply_inv_inertia(a, rna), ra))
        + v3_dot(n, v3_cross(apply_inv_inertia(b, rnb), rb));
    if (denom < 1e-12) return;

    double e = (vn < -0.40) ? (a->bounce < b->bounce ? a->bounce : b->bounce) : 0.0;
    double jn = -(1.0 + e) * vn / denom;
    if (jn <= 0.0) return;

    if (jn > 1e-3) {
        a->sleeping = false; a->sleep_frames = 0;
        b->sleeping = false; b->sleep_frames = 0;
    }

    bobc_v3 imp_n = v3_mul(n, jn);
    a->vel = v3_sub(a->vel, v3_mul(imp_n, a->inv_mass));
    a->omega = v3_sub(a->omega, apply_inv_inertia(a, v3_cross(ra, imp_n)));
    b->vel = v3_add(b->vel, v3_mul(imp_n, b->inv_mass));
    b->omega = v3_add(b->omega, apply_inv_inertia(b, v3_cross(rb, imp_n)));

    double mu = sqrt(a->friction * b->friction);
    if (mu > 1e-6) {
        va = v3_add(a->vel, v3_cross(a->omega, ra));
        vb = v3_add(b->vel, v3_cross(b->omega, rb));
        rv = v3_sub(vb, va);
        bobc_v3 vt = v3_sub(rv, v3_mul(n, v3_dot(rv, n)));
        double vt_len = v3_len(vt);
        if (vt_len > 1e-6) {
            bobc_v3 tdir = v3_mul(vt, 1.0 / vt_len);
            double tden = im_sum
                + v3_dot(tdir, v3_cross(apply_inv_inertia(a, v3_cross(ra, tdir)), ra))
                + v3_dot(tdir, v3_cross(apply_inv_inertia(b, v3_cross(rb, tdir)), rb));
            if (tden > 1e-12) {
                double jt = -vt_len / tden;
                double max_jt = jn * mu;
                if (jt < -max_jt) jt = -max_jt;
                if (jt >  max_jt) jt =  max_jt;
                bobc_v3 imp_t = v3_mul(tdir, jt);
                a->vel = v3_sub(a->vel, v3_mul(imp_t, a->inv_mass));
                a->omega = v3_sub(a->omega, apply_inv_inertia(a, v3_cross(ra, imp_t)));
                b->vel = v3_add(b->vel, v3_mul(imp_t, b->inv_mass));
                b->omega = v3_add(b->omega, apply_inv_inertia(b, v3_cross(rb, imp_t)));
            }
        }
    }
}

/* Closest point on triangle ABC to point P (Ericson, Real-Time Collision Detection) */
static bobc_v3 closest_pt_tri(bobc_v3 p, bobc_v3 a, bobc_v3 b, bobc_v3 c) {
    bobc_v3 ab = v3_sub(b, a), ac = v3_sub(c, a), ap = v3_sub(p, a);
    double d1 = v3_dot(ab, ap), d2 = v3_dot(ac, ap);
    if (d1 <= 0.0 && d2 <= 0.0) return a;
    bobc_v3 bp = v3_sub(p, b);
    double d3 = v3_dot(ab, bp), d4 = v3_dot(ac, bp);
    if (d3 >= 0.0 && d4 <= d3) return b;
    double vc = d1*d4 - d3*d2;
    if (vc <= 0.0 && d1 >= 0.0 && d3 <= 0.0) return v3_add(a, v3_mul(ab, d1 / (d1 - d3)));
    bobc_v3 cp = v3_sub(p, c);
    double d5 = v3_dot(ab, cp), d6 = v3_dot(ac, cp);
    if (d6 >= 0.0 && d5 <= d6) return c;
    double vb = d5*d2 - d1*d6;
    if (vb <= 0.0 && d2 >= 0.0 && d6 <= 0.0) return v3_add(a, v3_mul(ac, d2 / (d2 - d6)));
    double va = d3*d6 - d5*d4;
    if (va <= 0.0 && (d4 - d3) >= 0.0 && (d5 - d6) >= 0.0) {
        double w = (d4 - d3) / ((d4 - d3) + (d5 - d6));
        return v3_add(b, v3_mul(v3_sub(c, b), w));
    }
    double denom = 1.0 / (va + vb + vc);
    double v = vb * denom, w = vc * denom;
    return v3_add(a, v3_add(v3_mul(ab, v), v3_mul(ac, w)));
}

/* Closest point on OBB B to world point P */
static bobc_v3 closest_pt_obb(const phys_body_t *b, bobc_v3 p) {
    bobc_v3 loc = mat3_tmul(b->R, v3_sub(p, b->pos));
    loc.x = bobc_clamp(loc.x, -b->half.x, b->half.x);
    loc.y = bobc_clamp(loc.y, -b->half.y, b->half.y);
    loc.z = bobc_clamp(loc.z, -b->half.z, b->half.z);
    return v3_add(b->pos, mat3_mul(b->R, loc));
}

/* Support point of OBB along world direction dir */
static bobc_v3 obb_support(const phys_body_t *b, bobc_v3 dir) {
    bobc_v3 ld = mat3_tmul(b->R, dir);
    bobc_v3 ls = v3(ld.x >= 0.0 ? b->half.x : -b->half.x,
                    ld.y >= 0.0 ? b->half.y : -b->half.y,
                    ld.z >= 0.0 ? b->half.z : -b->half.z);
    return v3_add(b->pos, mat3_mul(b->R, ls));
}

static inline double obb_proj_radius(const phys_body_t *b, bobc_v3 axis) {
    bobc_v3 ax = v3(b->R[0], b->R[3], b->R[6]);
    bobc_v3 ay = v3(b->R[1], b->R[4], b->R[7]);
    bobc_v3 az = v3(b->R[2], b->R[5], b->R[8]);
    return fabs(v3_dot(axis, ax)) * b->half.x
         + fabs(v3_dot(axis, ay)) * b->half.y
         + fabs(v3_dot(axis, az)) * b->half.z;
}

static void collide_dynamic_pair(phys_body_t *a, phys_body_t *b) {
    bobc_v3 d = v3_sub(b->pos, a->pos);
    double rsum = a->radius + b->radius;
    double d2 = v3_len2(d);
    if (d2 >= rsum * rsum) return;

    /* Case 1: Sphere vs Sphere */
    if (a->is_sphere && b->is_sphere) {
        double sr = a->sph_r + b->sph_r;
        if (d2 >= sr * sr) return;
        double dist = sqrt(d2);
        bobc_v3 n = dist > 1e-8 ? v3_mul(d, 1.0 / dist) : v3(0, 0, 1);
        double pen = sr - dist;
        bobc_v3 cp = v3_add(a->pos, v3_mul(n, a->sph_r - 0.5 * pen));
        resolve_contact_pair(a, b, cp, n, pen);
        return;
    }

    /* Case 2: Sphere vs OBB (or OBB vs Sphere) */
    if (a->is_sphere || b->is_sphere) {
        phys_body_t *sph = a->is_sphere ? a : b;
        phys_body_t *box = a->is_sphere ? b : a;
        bobc_v3 q = closest_pt_obb(box, sph->pos);
        bobc_v3 diff = v3_sub(sph->pos, q);
        double dd2 = v3_len2(diff);
        if (dd2 >= sph->sph_r * sph->sph_r) return;
        double dist = sqrt(dd2);
        bobc_v3 n_box_to_sph = dist > 1e-8 ? v3_mul(diff, 1.0 / dist)
                                           : v3_norm(v3_sub(sph->pos, box->pos));
        double pen = sph->sph_r - dist;
        if (a == box) {
            resolve_contact_pair(a, b, q, n_box_to_sph, pen);
        } else {
            resolve_contact_pair(a, b, q, v3_neg(n_box_to_sph), pen);
        }
        return;
    }

    /* Case 3: OBB vs OBB (6 face-normal SAT axes + contact point via support/closest-point) */
    bobc_v3 axes[6] = {
        v3(a->R[0], a->R[3], a->R[6]), v3(a->R[1], a->R[4], a->R[7]), v3(a->R[2], a->R[5], a->R[8]),
        v3(b->R[0], b->R[3], b->R[6]), v3(b->R[1], b->R[4], b->R[7]), v3(b->R[2], b->R[5], b->R[8]),
    };
    double min_pen = 1e30;
    bobc_v3 best_n = v3(0, 0, 1);
    int best_idx = 0;
    for (int i = 0; i < 6; ++i) {
        bobc_v3 ax = axes[i];
        double ra = obb_proj_radius(a, ax);
        double rb = obb_proj_radius(b, ax);
        double dist = fabs(v3_dot(d, ax));
        double pen = (ra + rb) - dist;
        if (pen <= 0.0) return;
        if (pen < min_pen) {
            min_pen = pen;
            best_n = (v3_dot(d, ax) >= 0.0) ? ax : v3_neg(ax);
            best_idx = i;
        }
    }
    bobc_v3 cp = (best_idx < 3) ? obb_support(b, v3_neg(best_n)) : obb_support(a, best_n);
    resolve_contact_pair(a, b, cp, best_n, min_pen);
}

void bobc_scene_solve_physics(bobc_scene_t *s, double sim_t, bool settle_still) {
    if (!s || s->drop_count == 0 || s->part_count == 0) return;
    bobc_ctx_t *ctx = s->ctx;

    /* Match scene parts against drop specs */
    size_t n_parts = s->part_count;
    int *part_drop_idx = (int *)bobc_alloc(ctx, n_parts * sizeof(int));
    if (!part_drop_idx) return;
    size_t n_dyn = 0;
    bool has_explicit_floor = false;
    double floor_z = 0.0;
    double lowest_z = 0.0;
    for (size_t i = 0; i < n_parts; ++i) {
        part_drop_idx[i] = -1;
        bobc_mesh_t *m = s->parts[i].mesh;
        if (!m || m->vert_count == 0) continue;
        if (!m->bbox_valid) bobc_mesh_update_bbox(m);
        if (m->bbox_min[2] < lowest_z) lowest_z = m->bbox_min[2];
        for (size_t di = 0; di < s->drop_count; ++di) {
            if (part_matches_drop(s->parts[i].name, s->drops[di].target)) {
                part_drop_idx[i] = (int)di;
                n_dyn++;
                if (s->drops[di].has_floor) {
                    floor_z = s->drops[di].floor_z;
                    has_explicit_floor = true;
                }
                break;
            }
        }
    }
    if (n_dyn == 0) {
        bobc_free(ctx, part_drop_idx, n_parts * sizeof(int));
        return;
    }
    if (!has_explicit_floor) floor_z = lowest_z < 0.0 ? lowest_z : 0.0;

    phys_body_t *bodies = (phys_body_t *)bobc_calloc(ctx, n_dyn, sizeof(phys_body_t));
    if (!bodies) {
        bobc_free(ctx, part_drop_idx, n_parts * sizeof(int));
        return;
    }

    /* Count static collider triangles & group by static part AABB for O(1) broadphase reject */
    typedef struct { bobc_v3 lo, hi; size_t first, count; } phys_stat_part_t;
    size_t stat_tri_count = 0;
    size_t n_stat_parts = 0;
    for (size_t i = 0; i < n_parts; ++i) {
        if (part_drop_idx[i] < 0 && s->parts[i].mesh && s->parts[i].mesh->tri_count > 0) {
            stat_tri_count += s->parts[i].mesh->tri_count;
            n_stat_parts++;
        }
    }
    phys_stat_tri_t *stat_tris = NULL;
    phys_stat_part_t *stat_parts = NULL;
    size_t st_n = 0, sp_n = 0;
    if (stat_tri_count > 0 && stat_tri_count <= 32768u) {
        stat_tris = (phys_stat_tri_t *)bobc_alloc(ctx, stat_tri_count * sizeof(phys_stat_tri_t));
        stat_parts = (phys_stat_part_t *)bobc_alloc(ctx, n_stat_parts * sizeof(phys_stat_part_t));
        if (stat_tris && stat_parts) {
            for (size_t i = 0; i < n_parts; ++i) {
                if (part_drop_idx[i] >= 0 || !s->parts[i].mesh || s->parts[i].mesh->tri_count == 0) continue;
                const bobc_mesh_t *m = s->parts[i].mesh;
                bobc_mesh_update_bbox((bobc_mesh_t *)m);
                size_t first = st_n;
                for (uint32_t ti = 0; ti < m->tri_count; ++ti) {
                    uint32_t i0 = m->i0[ti], i1 = m->i1[ti], i2 = m->i2[ti];
                    bobc_v3 a = v3(m->vx[i0], m->vy[i0], m->vz[i0]);
                    bobc_v3 b = v3(m->vx[i1], m->vy[i1], m->vz[i1]);
                    bobc_v3 c = v3(m->vx[i2], m->vy[i2], m->vz[i2]);
                    bobc_v3 n = v3_norm(v3_cross(v3_sub(b, a), v3_sub(c, a)));
                    if (v3_len2(n) < 1e-12) continue;
                    phys_stat_tri_t *t = &stat_tris[st_n++];
                    t->a = a; t->b = b; t->c = c; t->n = n;
                    t->lo = v3(a.x < b.x ? (a.x < c.x ? a.x : c.x) : (b.x < c.x ? b.x : c.x),
                               a.y < b.y ? (a.y < c.y ? a.y : c.y) : (b.y < c.y ? b.y : c.y),
                               a.z < b.z ? (a.z < c.z ? a.z : c.z) : (b.z < c.z ? b.z : c.z));
                    t->hi = v3(a.x > b.x ? (a.x > c.x ? a.x : c.x) : (b.x > c.x ? b.x : c.x),
                               a.y > b.y ? (a.y > c.y ? a.y : c.y) : (b.y > c.y ? b.y : c.y),
                               a.z > b.z ? (a.z > c.z ? a.z : c.z) : (b.z > c.z ? b.z : c.z));
                }
                if (st_n > first) {
                    stat_parts[sp_n].lo = v3(m->bbox_min[0], m->bbox_min[1], m->bbox_min[2]);
                    stat_parts[sp_n].hi = v3(m->bbox_max[0], m->bbox_max[1], m->bbox_max[2]);
                    stat_parts[sp_n].first = first;
                    stat_parts[sp_n].count = st_n - first;
                    sp_n++;
                }
            }
        }
    }

    /* Initialize dynamic rigid bodies */
    size_t bi = 0;
    for (size_t i = 0; i < n_parts; ++i) {
        if (part_drop_idx[i] < 0) continue;
        const bobc_drop_spec_t *sp = &s->drops[part_drop_idx[i]];
        bobc_mesh_t *m = s->parts[i].mesh;
        phys_body_t *b = &bodies[bi++];
        b->part_idx = i;
        b->c0 = v3(0.5 * (m->bbox_min[0] + m->bbox_max[0]),
                   0.5 * (m->bbox_min[1] + m->bbox_max[1]),
                   0.5 * (m->bbox_min[2] + m->bbox_max[2]));
        b->pos = b->c0;
        b->q = q_id();
        q_to_mat3(b->q, b->R);
        b->half = v3(0.5 * (m->bbox_max[0] - m->bbox_min[0]),
                     0.5 * (m->bbox_max[1] - m->bbox_min[1]),
                     0.5 * (m->bbox_max[2] - m->bbox_min[2]));
        if (b->half.x < 1e-4) b->half.x = 1e-4;
        if (b->half.y < 1e-4) b->half.y = 1e-4;
        if (b->half.z < 1e-4) b->half.z = 1e-4;
        b->radius = sqrt(b->half.x*b->half.x + b->half.y*b->half.y + b->half.z*b->half.z);
        double min_h = b->half.x < b->half.y ? (b->half.x < b->half.z ? b->half.x : b->half.z)
                                             : (b->half.y < b->half.z ? b->half.y : b->half.z);
        double max_h = b->half.x > b->half.y ? (b->half.x > b->half.z ? b->half.x : b->half.z)
                                             : (b->half.y > b->half.z ? b->half.y : b->half.z);
        b->is_sphere = (m->tri_count >= 32u && (min_h / max_h) > 0.78);
        b->sph_r = (b->half.x + b->half.y + b->half.z) / 3.0;
        if (b->is_sphere) b->radius = b->sph_r;

        double vol = 8.0 * b->half.x * b->half.y * b->half.z;
        if (b->is_sphere) vol = (4.0 / 3.0) * BOBC_PI * b->sph_r * b->sph_r * b->sph_r;
        double mass = (sp->mass > 1e-9) ? sp->mass : (sp->density * vol);
        if (mass < 1e-5) mass = 1e-5;
        b->inv_mass = 1.0 / mass;
        if (b->is_sphere) {
            double ii = 0.4 * mass * b->sph_r * b->sph_r;
            double inv_i = ii > 1e-12 ? 1.0 / ii : 0.0;
            b->inv_inertia_local = v3(inv_i, inv_i, inv_i);
        } else {
            double ix = (mass / 3.0) * (b->half.y*b->half.y + b->half.z*b->half.z);
            double iy = (mass / 3.0) * (b->half.x*b->half.x + b->half.z*b->half.z);
            double iz = (mass / 3.0) * (b->half.x*b->half.x + b->half.y*b->half.y);
            b->inv_inertia_local = v3(ix > 1e-12 ? 1.0/ix : 0.0,
                                      iy > 1e-12 ? 1.0/iy : 0.0,
                                      iz > 1e-12 ? 1.0/iz : 0.0);
        }
        b->vel = v3(sp->speed[0], sp->speed[1], sp->speed[2]);
        b->omega = v3(bobc_deg2rad(sp->spin[0]), bobc_deg2rad(sp->spin[1]), bobc_deg2rad(sp->spin[2]));
        b->bounce = bobc_clamp(sp->bounce, 0.0, 0.98);
        b->friction = bobc_clamp(sp->friction, 0.0, 2.0);
        b->gravity = sp->gravity;
        b->sleeping = false;
        b->sleep_frames = 0;
    }

    /* Sub-stepped rigid-body integration */
    double target_t = settle_still ? 2.4 : (sim_t > 0.0 ? sim_t : 0.0);
    double dt = 1.0 / 180.0;
    int max_steps = (int)(target_t / dt + 0.5);
    if (max_steps > 900) max_steps = 900;

    for (int step = 0; step < max_steps; ++step) {
        size_t awake_count = 0;
        for (size_t i = 0; i < n_dyn; ++i) {
            phys_body_t *b = &bodies[i];
            if (b->sleeping) continue;
            awake_count++;
            b->vel.z -= b->gravity * dt;
            b->vel = v3_mul(b->vel, 0.9992);
            b->omega = v3_mul(b->omega, 0.996);
            b->pos = v3_add(b->pos, v3_mul(b->vel, dt));
            double wl = v3_len(b->omega);
            if (wl > 1e-9) {
                double ha = 0.5 * wl * dt;
                double s_ha = sin(ha) / wl;
                phys_q_t dq = { cos(ha), b->omega.x * s_ha, b->omega.y * s_ha, b->omega.z * s_ha };
                b->q = q_norm(q_mul(dq, b->q));
                q_to_mat3(b->q, b->R);
            }
        }
        if (awake_count == 0) break;

        /* 1. Floor plane & static collider contacts */
        for (size_t i = 0; i < n_dyn; ++i) {
            phys_body_t *b = &bodies[i];
            if (b->sleeping) continue;
            if (b->is_sphere) {
                double pen = (floor_z + b->sph_r) - b->pos.z;
                if (pen > 0.0) {
                    resolve_contact_static(b, v3(b->pos.x, b->pos.y, floor_z), v3(0, 0, 1), pen);
                }
            } else {
                /* Check all 8 OBB corners against floor plane z = floor_z */
                static const double sgn[8][3] = {
                    {-1,-1,-1},{1,-1,-1},{-1,1,-1},{1,1,-1},
                    {-1,-1, 1},{1,-1, 1},{-1,1, 1},{1,1, 1}
                };
                for (int c = 0; c < 8; ++c) {
                    bobc_v3 lp = v3(sgn[c][0]*b->half.x, sgn[c][1]*b->half.y, sgn[c][2]*b->half.z);
                    bobc_v3 wp = v3_add(b->pos, mat3_mul(b->R, lp));
                    double pen = floor_z - wp.z;
                    if (pen > 0.0) {
                        resolve_contact_static(b, wp, v3(0, 0, 1), pen);
                    }
                }
            }

            /* Static mesh triangle collisions with per-part AABB broadphase reject */
            if (stat_tris && stat_parts && sp_n > 0) {
                double br = b->is_sphere ? b->sph_r : b->radius;
                double bx0 = b->pos.x - br, bx1 = b->pos.x + br;
                double by0 = b->pos.y - br, by1 = b->pos.y + br;
                double bz0 = b->pos.z - br, bz1 = b->pos.z + br;
                for (size_t spi = 0; spi < sp_n; ++spi) {
                    const phys_stat_part_t *sp = &stat_parts[spi];
                    if (sp->hi.x < bx0 || sp->lo.x > bx1 || sp->hi.y < by0 || sp->lo.y > by1 || sp->hi.z < bz0 || sp->lo.z > bz1) continue;
                    size_t tend = sp->first + sp->count;
                    for (size_t ti = sp->first; ti < tend; ++ti) {
                        const phys_stat_tri_t *t = &stat_tris[ti];
                        if (t->hi.x < bx0 || t->lo.x > bx1 || t->hi.y < by0 || t->lo.y > by1 || t->hi.z < bz0 || t->lo.z > bz1) continue;
                        bobc_v3 qpt = closest_pt_tri(b->pos, t->a, t->b, t->c);
                        bobc_v3 diff = v3_sub(b->pos, qpt);
                        double dd2 = v3_len2(diff);
                        double eff_r = b->is_sphere ? b->sph_r : (0.5 * (b->half.x + b->half.y));
                        if (dd2 < eff_r * eff_r) {
                            double dist = sqrt(dd2);
                            bobc_v3 n = dist > 1e-8 ? v3_mul(diff, 1.0 / dist) : t->n;
                            if (v3_dot(n, t->n) < 0.0 && dist < 1e-4) n = t->n;
                            resolve_contact_static(b, qpt, n, eff_r - dist);
                        }
                    }
                }
            }
        }

        /* 2. Dynamic-vs-Dynamic contacts (2 solver iterations; skip sleeping pairs!) */
        for (int iter = 0; iter < 2; ++iter) {
            for (size_t i = 0; i < n_dyn; ++i) {
                for (size_t j = i + 1; j < n_dyn; ++j) {
                    if (bodies[i].sleeping && bodies[j].sleeping) continue;
                    collide_dynamic_pair(&bodies[i], &bodies[j]);
                }
            }
        }

        /* 3. Sleep detection for settled bodies */
        for (size_t i = 0; i < n_dyn; ++i) {
            phys_body_t *b = &bodies[i];
            if (b->sleeping) continue;
            if (v3_len2(b->vel) < 0.0004 && v3_len2(b->omega) < 0.0025) {
                b->sleep_frames++;
                if (b->sleep_frames > 28) {
                    b->vel = v3(0, 0, 0);
                    b->omega = v3(0, 0, 0);
                    b->sleeping = true;
                }
            } else {
                b->sleep_frames = 0;
            }
        }
    }

    /* Apply solved rigid-body transforms back to scene part meshes */
    for (size_t i = 0; i < n_dyn; ++i) {
        const phys_body_t *b = &bodies[i];
        bobc_mesh_t *orig = s->parts[b->part_idx].mesh;
        if (!orig) continue;
        bobc_mesh_t *m = bobc_mesh_clone(orig);
        if (!m) continue;
        for (uint32_t vi = 0; vi < m->vert_count; ++vi) {
            bobc_v3 lp = v3(m->vx[vi] - b->c0.x, m->vy[vi] - b->c0.y, m->vz[vi] - b->c0.z);
            bobc_v3 wp = v3_add(b->pos, mat3_mul(b->R, lp));
            m->vx[vi] = wp.x;
            m->vy[vi] = wp.y;
            m->vz[vi] = wp.z;
        }
        m->bbox_valid = false;
        bobc_mesh_update_bbox(m);
        bobc_mesh_release(s->parts[b->part_idx].mesh);
        s->parts[b->part_idx].mesh = m;
        s->parts[b->part_idx].report_valid = false;
    }

    if (stat_parts) bobc_free(ctx, stat_parts, n_stat_parts * sizeof(phys_stat_part_t));
    if (stat_tris) bobc_free(ctx, stat_tris, stat_tri_count * sizeof(phys_stat_tri_t));
    bobc_free(ctx, bodies, n_dyn * sizeof(phys_body_t));
    bobc_free(ctx, part_drop_idx, n_parts * sizeof(int));
}
