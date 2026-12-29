#include "core/internal.h"

/* =========================================================================
 * 2D Sketch Geometry, Booleans & Polygon Triangulation with Holes
 * ========================================================================= */

bobc_sketch2d_t *bobc_sketch_new(bobc_ctx_t *ctx) {
    bobc_sketch2d_t *s = (bobc_sketch2d_t *)bobc_calloc(ctx, 1, sizeof(bobc_sketch2d_t));
    if (s) s->ctx = ctx;
    return s;
}

void bobc_sketch_free(bobc_sketch2d_t *s) {
    if (!s) return;
    for (uint32_t i = 0; i < s->loop_count; ++i) {
        if (s->loops[i].pts) bobc_free(s->ctx, s->loops[i].pts, (size_t)s->loops[i].cap * sizeof(bobc_v2));
    }
    if (s->loops) bobc_free(s->ctx, s->loops, (size_t)s->loop_cap * sizeof(bobc_loop2d_t));
    bobc_free(s->ctx, s, sizeof(bobc_sketch2d_t));
}

bool bobc_sketch_add_loop(bobc_sketch2d_t *s, const bobc_v2 *pts, uint32_t n) {
    if (!s || !pts || n < 3) return false;
    if (s->loop_count == s->loop_cap) {
        uint32_t ncap = s->loop_cap ? s->loop_cap * 2u : 4u;
        bobc_loop2d_t *nl = (bobc_loop2d_t *)bobc_realloc(
            s->ctx, s->loops, (size_t)s->loop_cap * sizeof(bobc_loop2d_t),
            (size_t)ncap * sizeof(bobc_loop2d_t));
        if (!nl) return false;
        s->loops = nl;
        s->loop_cap = ncap;
    }
    bobc_v2 *copy = (bobc_v2 *)bobc_alloc(s->ctx, (size_t)n * sizeof(bobc_v2));
    if (!copy) return false;
    memcpy(copy, pts, (size_t)n * sizeof(bobc_v2));
    s->loops[s->loop_count].pts = copy;
    s->loops[s->loop_count].count = n;
    s->loops[s->loop_count].cap = n;
    s->loop_count++;
    return true;
}

bobc_sketch2d_t *bobc_sketch_clone(const bobc_sketch2d_t *s) {
    if (!s) return NULL;
    bobc_sketch2d_t *c = bobc_sketch_new(s->ctx);
    if (!c) return NULL;
    for (uint32_t i = 0; i < s->loop_count; ++i) {
        if (!bobc_sketch_add_loop(c, s->loops[i].pts, s->loops[i].count)) {
            bobc_sketch_free(c);
            return NULL;
        }
    }
    return c;
}

static double loop_signed_area(const bobc_v2 *p, uint32_t n) {
    double a = 0.0;
    for (uint32_t i = 0; i < n; ++i) {
        uint32_t j = (i + 1u) % n;
        a += p[i].x * p[j].y - p[j].x * p[i].y;
    }
    return 0.5 * a;
}

static void loop_reverse(bobc_v2 *p, uint32_t n) {
    for (uint32_t i = 0; i < n / 2u; ++i) {
        bobc_v2 t = p[i];
        p[i] = p[n - 1u - i];
        p[n - 1u - i] = t;
    }
}

bobc_sketch2d_t *bobc_sketch_rect(bobc_ctx_t *ctx, double w, double h, double cx, double cy, double r, int segs) {
    bobc_sketch2d_t *s = bobc_sketch_new(ctx);
    if (!s) return NULL;
    double hw = 0.5 * fabs(w), hh = 0.5 * fabs(h);
    if (r <= 1e-9) {
        bobc_v2 pts[4] = {
            {cx - hw, cy - hh}, {cx + hw, cy - hh},
            {cx + hw, cy + hh}, {cx - hw, cy + hh}
        };
        bobc_sketch_add_loop(s, pts, 4);
        return s;
    }
    double max_r = (hw < hh ? hw : hh) * 0.999;
    if (r > max_r) r = max_r;
    if (segs < 2) segs = 2;
    uint32_t total = (uint32_t)(4 * (segs + 1));
    bobc_v2 *pts = (bobc_v2 *)bobc_alloc(ctx, (size_t)total * sizeof(bobc_v2));
    if (!pts) { bobc_sketch_free(s); return NULL; }
    double corners[4][2] = {
        {cx + hw - r, cy - hh + r},
        {cx + hw - r, cy + hh - r},
        {cx - hw + r, cy + hh - r},
        {cx - hw + r, cy - hh + r}
    };
    double a0[4] = { -BOBC_PI * 0.5, 0.0, BOBC_PI * 0.5, BOBC_PI };
    uint32_t k = 0;
    for (int c = 0; c < 4; ++c) {
        for (int i = 0; i <= segs; ++i) {
            double ang = a0[c] + (BOBC_PI * 0.5) * ((double)i / (double)segs);
            pts[k++] = (bobc_v2){ corners[c][0] + r * cos(ang), corners[c][1] + r * sin(ang) };
        }
    }
    bobc_sketch_add_loop(s, pts, k);
    bobc_free(ctx, pts, (size_t)total * sizeof(bobc_v2));
    return s;
}

bobc_sketch2d_t *bobc_sketch_circle(bobc_ctx_t *ctx, double r, double cx, double cy, int segs) {
    if (segs < 3) segs = 32;
    return bobc_sketch_ellipse(ctx, r, r, cx, cy, segs);
}

bobc_sketch2d_t *bobc_sketch_ellipse(bobc_ctx_t *ctx, double rx, double ry, double cx, double cy, int segs) {
    if (segs < 3) segs = 32;
    bobc_sketch2d_t *s = bobc_sketch_new(ctx);
    if (!s) return NULL;
    bobc_v2 *pts = (bobc_v2 *)bobc_alloc(ctx, (size_t)segs * sizeof(bobc_v2));
    if (!pts) { bobc_sketch_free(s); return NULL; }
    for (int i = 0; i < segs; ++i) {
        double a = (2.0 * BOBC_PI * (double)i) / (double)segs;
        pts[i] = (bobc_v2){ cx + rx * cos(a), cy + ry * sin(a) };
    }
    bobc_sketch_add_loop(s, pts, (uint32_t)segs);
    bobc_free(ctx, pts, (size_t)segs * sizeof(bobc_v2));
    return s;
}

bobc_sketch2d_t *bobc_sketch_slot(bobc_ctx_t *ctx, double len, double width, double cx, double cy, int segs) {
    if (segs < 4) segs = 16;
    double r = 0.5 * fabs(width);
    double half_straight = 0.5 * fabs(len) - r;
    if (half_straight < 0.0) half_straight = 0.0;
    bobc_sketch2d_t *s = bobc_sketch_new(ctx);
    if (!s) return NULL;
    int half = segs / 2;
    uint32_t total = (uint32_t)(2 * (half + 1));
    bobc_v2 *pts = (bobc_v2 *)bobc_alloc(ctx, (size_t)total * sizeof(bobc_v2));
    if (!pts) { bobc_sketch_free(s); return NULL; }
    uint32_t k = 0;
    for (int i = 0; i <= half; ++i) {
        double a = -BOBC_PI * 0.5 + BOBC_PI * ((double)i / (double)half);
        pts[k++] = (bobc_v2){ cx + half_straight + r * cos(a), cy + r * sin(a) };
    }
    for (int i = 0; i <= half; ++i) {
        double a = BOBC_PI * 0.5 + BOBC_PI * ((double)i / (double)half);
        pts[k++] = (bobc_v2){ cx - half_straight + r * cos(a), cy + r * sin(a) };
    }
    bobc_sketch_add_loop(s, pts, k);
    bobc_free(ctx, pts, (size_t)total * sizeof(bobc_v2));
    return s;
}

bobc_sketch2d_t *bobc_sketch_regpoly(bobc_ctx_t *ctx, int n, double r, double cx, double cy, double rot_deg) {
    if (n < 3) n = 3;
    bobc_sketch2d_t *s = bobc_sketch_new(ctx);
    if (!s) return NULL;
    bobc_v2 *pts = (bobc_v2 *)bobc_alloc(ctx, (size_t)n * sizeof(bobc_v2));
    if (!pts) { bobc_sketch_free(s); return NULL; }
    double r0 = bobc_deg2rad(rot_deg);
    for (int i = 0; i < n; ++i) {
        double a = r0 + (2.0 * BOBC_PI * (double)i) / (double)n;
        pts[i] = (bobc_v2){ cx + r * cos(a), cy + r * sin(a) };
    }
    bobc_sketch_add_loop(s, pts, (uint32_t)n);
    bobc_free(ctx, pts, (size_t)n * sizeof(bobc_v2));
    return s;
}

bobc_sketch2d_t *bobc_sketch_fillet(const bobc_sketch2d_t *s, double r, int segs) {
    if (!s || r <= 1e-9) return bobc_sketch_clone(s);
    if (segs < 1) segs = 6;
    bobc_sketch2d_t *out = bobc_sketch_new(s->ctx);
    if (!out) return NULL;

    for (uint32_t li = 0; li < s->loop_count; ++li) {
        const bobc_v2 *p = s->loops[li].pts;
        uint32_t n = s->loops[li].count;
        uint32_t max_out = n * (uint32_t)(segs + 2);
        bobc_v2 *np = (bobc_v2 *)bobc_alloc(s->ctx, (size_t)max_out * sizeof(bobc_v2));
        if (!np) { bobc_sketch_free(out); return NULL; }
        uint32_t k = 0;

        for (uint32_t i = 0; i < n; ++i) {
            bobc_v2 prev = p[(i + n - 1u) % n];
            bobc_v2 cur  = p[i];
            bobc_v2 next = p[(i + 1u) % n];

            double d1x = prev.x - cur.x, d1y = prev.y - cur.y;
            double d2x = next.x - cur.x, d2y = next.y - cur.y;
            double l1 = sqrt(d1x * d1x + d1y * d1y);
            double l2 = sqrt(d2x * d2x + d2y * d2y);
            if (l1 < 1e-12 || l2 < 1e-12) { np[k++] = cur; continue; }
            double u1x = d1x / l1, u1y = d1y / l1;
            double u2x = d2x / l2, u2y = d2y / l2;
            double dot = bobc_clamp(u1x * u2x + u1y * u2y, -0.999999, 0.999999);
            double ang = acos(dot);
            if (ang > BOBC_PI - 1e-4 || ang < 1e-4) { np[k++] = cur; continue; }

            double tan_half = tan(0.5 * ang);
            double dist = r / tan_half;
            double max_d = 0.45 * (l1 < l2 ? l1 : l2);
            double rr = r;
            if (dist > max_d) { dist = max_d; rr = dist * tan_half; }

            bobc_v2 t1 = { cur.x + u1x * dist, cur.y + u1y * dist };
            bobc_v2 t2 = { cur.x + u2x * dist, cur.y + u2y * dist };

            if (segs == 1) {
                np[k++] = t1;
                np[k++] = t2;
            } else {
                /* Bisector center */
                double bx = u1x + u2x, by = u1y + u2y;
                double bl = sqrt(bx * bx + by * by);
                if (bl < 1e-12) { np[k++] = t1; np[k++] = t2; continue; }
                double cdist = rr / sin(0.5 * ang);
                double cx = cur.x + (bx / bl) * cdist;
                double cy = cur.y + (by / bl) * cdist;
                double a1 = atan2(t1.y - cy, t1.x - cx);
                double a2 = atan2(t2.y - cy, t2.x - cx);
                double da = a2 - a1;
                while (da > BOBC_PI) da -= 2.0 * BOBC_PI;
                while (da < -BOBC_PI) da += 2.0 * BOBC_PI;
                for (int si = 0; si <= segs; ++si) {
                    double a = a1 + da * ((double)si / (double)segs);
                    np[k++] = (bobc_v2){ cx + rr * cos(a), cy + rr * sin(a) };
                }
            }
        }
        bobc_sketch_add_loop(out, np, k);
        bobc_free(s->ctx, np, (size_t)max_out * sizeof(bobc_v2));
    }
    return out;
}

bobc_sketch2d_t *bobc_sketch_chamfer(const bobc_sketch2d_t *s, double d) {
    return bobc_sketch_fillet(s, d, 1);
}

bobc_sketch2d_t *bobc_sketch_offset(const bobc_sketch2d_t *s, double d) {
    if (!s || fabs(d) <= 1e-12) return bobc_sketch_clone(s);
    bobc_sketch2d_t *out = bobc_sketch_new(s->ctx);
    if (!out) return NULL;
    for (uint32_t li = 0; li < s->loop_count; ++li) {
        const bobc_v2 *p = s->loops[li].pts;
        uint32_t n = s->loops[li].count;
        double sign = loop_signed_area(p, n) >= 0.0 ? 1.0 : -1.0;
        bobc_v2 *np = (bobc_v2 *)bobc_alloc(s->ctx, (size_t)n * sizeof(bobc_v2));
        if (!np) { bobc_sketch_free(out); return NULL; }
        for (uint32_t i = 0; i < n; ++i) {
            bobc_v2 prev = p[(i + n - 1u) % n];
            bobc_v2 cur  = p[i];
            bobc_v2 next = p[(i + 1u) % n];
            double e1x = cur.x - prev.x, e1y = cur.y - prev.y;
            double e2x = next.x - cur.x, e2y = next.y - cur.y;
            double l1 = sqrt(e1x * e1x + e1y * e1y);
            double l2 = sqrt(e2x * e2x + e2y * e2y);
            /* Outward normal for CCW loop is (ey, -ex) */
            double n1x = l1 > 1e-12 ? (e1y / l1) * sign : 0.0;
            double n1y = l1 > 1e-12 ? (-e1x / l1) * sign : 0.0;
            double n2x = l2 > 1e-12 ? (e2y / l2) * sign : 0.0;
            double n2y = l2 > 1e-12 ? (-e2x / l2) * sign : 0.0;
            double bx = n1x + n2x, by = n1y + n2y;
            double bl2 = bx * bx + by * by;
            if (bl2 < 1e-12) {
                np[i] = (bobc_v2){ cur.x + n1x * d, cur.y + n1y * d };
            } else {
                double denom = n1x * bx + n1y * by;
                double k = (fabs(denom) > 0.25) ? (d / denom) : (d / sqrt(bl2));
                if (fabs(k) > fabs(d) * 4.0) k = (k > 0 ? 1.0 : -1.0) * fabs(d) * 4.0;
                np[i] = (bobc_v2){ cur.x + bx * k, cur.y + by * k };
            }
        }
        bobc_sketch_add_loop(out, np, n);
        bobc_free(s->ctx, np, (size_t)n * sizeof(bobc_v2));
    }
    return out;
}

bobc_sketch2d_t *bobc_sketch_bool(const bobc_sketch2d_t *a, const bobc_sketch2d_t *b, int op) {
    if (!a) return bobc_sketch_clone(b);
    if (!b) return bobc_sketch_clone(a);
    bobc_sketch2d_t *out = bobc_sketch_clone(a);
    if (!out) return NULL;
    if (op == 1) {
        /* cut2d: append B loops as holes (clockwise) */
        for (uint32_t i = 0; i < b->loop_count; ++i) {
            uint32_t n = b->loops[i].count;
            bobc_v2 *pts = (bobc_v2 *)bobc_alloc(a->ctx, (size_t)n * sizeof(bobc_v2));
            if (!pts) { bobc_sketch_free(out); return NULL; }
            memcpy(pts, b->loops[i].pts, (size_t)n * sizeof(bobc_v2));
            if (loop_signed_area(pts, n) > 0.0) loop_reverse(pts, n);
            bobc_sketch_add_loop(out, pts, n);
            bobc_free(a->ctx, pts, (size_t)n * sizeof(bobc_v2));
        }
    } else if (op == 0) {
        /* union2d: append B outer loops */
        for (uint32_t i = 0; i < b->loop_count; ++i) {
            bobc_sketch_add_loop(out, b->loops[i].pts, b->loops[i].count);
        }
    }
    return out;
}

/* =========================================================================
 * Ear-Clipping Triangulation for 2D Polygons (with Holes via Bridges)
 * ========================================================================= */

static inline double cross2d(bobc_v2 a, bobc_v2 b, bobc_v2 c) {
    return (b.x - a.x) * (c.y - a.y) - (b.y - a.y) * (c.x - a.x);
}

static bool point_in_tri2d_strict(bobc_v2 p, bobc_v2 a, bobc_v2 b, bobc_v2 c) {
    double c1 = cross2d(a, b, p);
    double c2 = cross2d(b, c, p);
    double c3 = cross2d(c, a, p);
    return (c1 >= -1e-12 && c2 >= -1e-12 && c3 >= -1e-12);
}

static bool point_in_loop2d(bobc_v2 p, const bobc_v2 *loop, uint32_t n) {
    bool inside = false;
    for (uint32_t i = 0, j = n - 1u; i < n; j = i++) {
        double xi = loop[i].x, yi = loop[i].y;
        double xj = loop[j].x, yj = loop[j].y;
        if (((yi > p.y) != (yj > p.y)) &&
            (p.x < (xj - xi) * (p.y - yi) / (yj - yi + 1e-30) + xi)) {
            inside = !inside;
        }
    }
    return inside;
}

/* Check if point dir_v lies strictly inside the CCW interior wedge at vertex cur
 * formed by incoming edge (prev -> cur) and outgoing edge (cur -> next). */
static bool in_ccw_wedge(bobc_v2 prev, bobc_v2 cur, bobc_v2 next, bobc_v2 target) {
    double turn = cross2d(prev, cur, next);
    double c1 = cross2d(prev, cur, target);
    double c2 = cross2d(cur, next, target);
    if (turn >= -1e-12) {
        /* Convex or straight vertex: interior is left of BOTH edges */
        return (c1 >= -1e-12 && c2 >= -1e-12);
    }
    /* Reflex vertex: interior is left of AT LEAST ONE edge */
    return (c1 >= -1e-12 || c2 >= -1e-12);
}

static uint32_t *triangulate_simple_polygon(
    bobc_ctx_t *ctx, const bobc_v2 *pts, uint32_t n, uint32_t *out_tri_count)
{
    *out_tri_count = 0;
    if (n < 3) return NULL;
    uint32_t *tris = (uint32_t *)bobc_alloc(ctx, (size_t)(n - 2u) * 3u * sizeof(uint32_t));
    uint32_t *prev = (uint32_t *)bobc_alloc(ctx, (size_t)n * sizeof(uint32_t));
    uint32_t *next = (uint32_t *)bobc_alloc(ctx, (size_t)n * sizeof(uint32_t));
    uint8_t *alive = (uint8_t *)bobc_alloc(ctx, (size_t)n * sizeof(uint8_t));
    if (!tris || !prev || !next || !alive) {
        if (tris) bobc_free(ctx, tris, (size_t)(n - 2u) * 3u * sizeof(uint32_t));
        if (prev) bobc_free(ctx, prev, (size_t)n * sizeof(uint32_t));
        if (next) bobc_free(ctx, next, (size_t)n * sizeof(uint32_t));
        if (alive) bobc_free(ctx, alive, (size_t)n * sizeof(uint8_t));
        return NULL;
    }

    bool rev = (loop_signed_area(pts, n) < 0.0);
    for (uint32_t i = 0; i < n; ++i) {
        if (!rev) {
            prev[i] = (i + n - 1u) % n;
            next[i] = (i + 1u) % n;
        } else {
            prev[i] = (i + 1u) % n;
            next[i] = (i + n - 1u) % n;
        }
        alive[i] = 1u;
    }

    /* Optional 2D uniform spatial grid for O(N) ear queries on large polygons (e.g., 160-hole plates) */
    const bool use_grid = (n > 64u);
    enum { GRID_N = 32, GRID_CELLS = GRID_N * GRID_N };
    int32_t *cell_head = NULL;
    int32_t *cell_next = NULL;
    double gx0 = 0, gy0 = 0, inv_dx = 1.0, inv_dy = 1.0;
    if (use_grid) {
        cell_head = (int32_t *)bobc_alloc(ctx, GRID_CELLS * sizeof(int32_t));
        cell_next = (int32_t *)bobc_alloc(ctx, (size_t)n * sizeof(int32_t));
        if (cell_head && cell_next) {
            for (int c = 0; c < GRID_CELLS; ++c) cell_head[c] = -1;
            double x0 = pts[0].x, x1 = pts[0].x, y0 = pts[0].y, y1 = pts[0].y;
            for (uint32_t i = 1; i < n; ++i) {
                if (pts[i].x < x0) x0 = pts[i].x; if (pts[i].x > x1) x1 = pts[i].x;
                if (pts[i].y < y0) y0 = pts[i].y; if (pts[i].y > y1) y1 = pts[i].y;
            }
            gx0 = x0; gy0 = y0;
            inv_dx = (x1 > x0 + 1e-12) ? ((double)GRID_N / (x1 - x0)) : 0.0;
            inv_dy = (y1 > y0 + 1e-12) ? ((double)GRID_N / (y1 - y0)) : 0.0;
            for (uint32_t i = 0; i < n; ++i) {
                int cx = (int)((pts[i].x - gx0) * inv_dx);
                int cy = (int)((pts[i].y - gy0) * inv_dy);
                if (cx < 0) cx = 0; else if (cx >= GRID_N) cx = GRID_N - 1;
                if (cy < 0) cy = 0; else if (cy >= GRID_N) cy = GRID_N - 1;
                int c = cy * GRID_N + cx;
                cell_next[i] = cell_head[c];
                cell_head[c] = (int32_t)i;
            }
        } else {
            if (cell_head) { bobc_free(ctx, cell_head, GRID_CELLS * sizeof(int32_t)); cell_head = NULL; }
            if (cell_next) { bobc_free(ctx, cell_next, (size_t)n * sizeof(int32_t)); cell_next = NULL; }
        }
    }

    uint32_t rem = n;
    uint32_t tc = 0;
    uint32_t cur = 0;
    uint32_t fails = 0;
    bool relaxed = false;

    while (rem > 3) {
        uint32_t ia = prev[cur], ib = cur, ic = next[cur];
        bobc_v2 a = pts[ia], b = pts[ib], c = pts[ic];
        double cr = cross2d(a, b, c);
        bool is_ear = false;

        if (!relaxed) {
            if (cr > 1e-12) {
                bool blocked = false;
                double xmin = a.x < b.x ? (a.x < c.x ? a.x : c.x) : (b.x < c.x ? b.x : c.x);
                double xmax = a.x > b.x ? (a.x > c.x ? a.x : c.x) : (b.x > c.x ? b.x : c.x);
                double ymin = a.y < b.y ? (a.y < c.y ? a.y : c.y) : (b.y < c.y ? b.y : c.y);
                double ymax = a.y > b.y ? (a.y > c.y ? a.y : c.y) : (b.y > c.y ? b.y : c.y);

                if (cell_head && rem > 48u) {
                    int cx0 = (int)((xmin - gx0) * inv_dx) - 1;
                    int cx1 = (int)((xmax - gx0) * inv_dx) + 1;
                    int cy0 = (int)((ymin - gy0) * inv_dy) - 1;
                    int cy1 = (int)((ymax - gy0) * inv_dy) + 1;
                    if (cx0 < 0) cx0 = 0; if (cx1 >= GRID_N) cx1 = GRID_N - 1;
                    if (cy0 < 0) cy0 = 0; if (cy1 >= GRID_N) cy1 = GRID_N - 1;
                    for (int cy = cy0; cy <= cy1 && !blocked; ++cy) {
                        for (int cx = cx0; cx <= cx1 && !blocked; ++cx) {
                            for (int32_t k = cell_head[cy * GRID_N + cx]; k >= 0; k = cell_next[k]) {
                                uint32_t ik = (uint32_t)k;
                                if (!alive[ik] || ik == ia || ik == ib || ik == ic) continue;
                                bobc_v2 pk = pts[ik];
                                if (pk.x < xmin - 1e-11 || pk.x > xmax + 1e-11 ||
                                    pk.y < ymin - 1e-11 || pk.y > ymax + 1e-11) continue;
                                if ((fabs(pk.x - a.x) < 1e-11 && fabs(pk.y - a.y) < 1e-11) ||
                                    (fabs(pk.x - b.x) < 1e-11 && fabs(pk.y - b.y) < 1e-11) ||
                                    (fabs(pk.x - c.x) < 1e-11 && fabs(pk.y - c.y) < 1e-11)) continue;
                                if (point_in_tri2d_strict(pk, a, b, c)) { blocked = true; break; }
                            }
                        }
                    }
                } else {
                    for (uint32_t ik = next[ic]; ik != ia; ik = next[ik]) {
                        bobc_v2 pk = pts[ik];
                        if (pk.x < xmin - 1e-11 || pk.x > xmax + 1e-11 ||
                            pk.y < ymin - 1e-11 || pk.y > ymax + 1e-11) continue;
                        if ((fabs(pk.x - a.x) < 1e-11 && fabs(pk.y - a.y) < 1e-11) ||
                            (fabs(pk.x - b.x) < 1e-11 && fabs(pk.y - b.y) < 1e-11) ||
                            (fabs(pk.x - c.x) < 1e-11 && fabs(pk.y - c.y) < 1e-11)) continue;
                        if (point_in_tri2d_strict(pk, a, b, c)) { blocked = true; break; }
                    }
                }
                is_ear = !blocked;
            }
        } else {
            is_ear = (cr >= -1e-9);
        }

        if (is_ear) {
            if (tc < n - 2u) {
                tris[tc * 3 + 0] = ia;
                tris[tc * 3 + 1] = ib;
                tris[tc * 3 + 2] = ic;
                tc++;
            }
            alive[ib] = 0u;
            next[ia] = ic;
            prev[ic] = ia;
            rem--;
            cur = ic;
            fails = 0;
            relaxed = false;
        } else {
            cur = ic;
            fails++;
            if (fails >= rem) {
                if (!relaxed) {
                    relaxed = true;
                    fails = 0;
                } else {
                    break;
                }
            }
        }
    }

    if (rem == 3 && tc < n - 2u) {
        tris[tc * 3 + 0] = prev[cur];
        tris[tc * 3 + 1] = cur;
        tris[tc * 3 + 2] = next[cur];
        tc++;
    }

    if (cell_head) bobc_free(ctx, cell_head, GRID_CELLS * sizeof(int32_t));
    if (cell_next) bobc_free(ctx, cell_next, (size_t)n * sizeof(int32_t));
    bobc_free(ctx, prev, (size_t)n * sizeof(uint32_t));
    bobc_free(ctx, next, (size_t)n * sizeof(uint32_t));
    bobc_free(ctx, alive, (size_t)n * sizeof(uint8_t));
    *out_tri_count = tc;
    return tris;
}

/* Eberly's exact mutually-visible bridge finder: casts +X ray from M (hole's rightmost vertex)
 * to the nearest edge of `poly`, then resolves any reflex vertex inside triangle (M, I, P). */
static uint32_t find_eberly_bridge_vertex(const bobc_v2 *poly, uint32_t poly_n, bobc_v2 M) {
    double best_ix = 1e300;
    uint32_t best_edge = UINT32_MAX;
    bool hit_exact_v = false;
    uint32_t exact_v = 0;

    for (uint32_t j = 0; j < poly_n; ++j) {
        uint32_t jn = (j + 1u) % poly_n;
        bobc_v2 p0 = poly[j], p1 = poly[jn];
        /* For a CCW polygon, interior is to the LEFT of edge (p0 -> p1).
         * A +X ray leaving the interior hits an edge going UPWARD (p0.y <= M.y <= p1.y, p1.y > p0.y). */
        if (fabs(p0.y - M.y) < 1e-12 && p0.x >= M.x - 1e-12) {
            if (p0.x < best_ix - 1e-12) {
                bobc_v2 pp = poly[(j + poly_n - 1u) % poly_n];
                if (in_ccw_wedge(pp, p0, p1, M)) {
                    best_ix = p0.x; best_edge = j; hit_exact_v = true; exact_v = j;
                }
            }
        }
        if (p0.y <= M.y && p1.y > M.y) {
            double t = (M.y - p0.y) / (p1.y - p0.y);
            double ix = p0.x + t * (p1.x - p0.x);
            if (ix >= M.x - 1e-12 && ix < best_ix - 1e-12) {
                best_ix = ix;
                best_edge = j;
                hit_exact_v = false;
            }
        }
    }

    if (best_edge == UINT32_MAX) {
        /* Fallback: closest visible vertex to the right or overall */
        uint32_t best_o = 0;
        double best_d2 = 1e300;
        for (uint32_t j = 0; j < poly_n; ++j) {
            double dx = poly[j].x - M.x, dy = poly[j].y - M.y;
            double d2 = dx * dx + dy * dy;
            if (poly[j].x >= M.x - 1e-9 && d2 < best_d2) { best_d2 = d2; best_o = j; }
        }
        return best_o;
    }

    if (hit_exact_v) return exact_v;

    bobc_v2 I = { best_ix, M.y };
    uint32_t e0 = best_edge, e1 = (best_edge + 1u) % poly_n;
    uint32_t P_idx = (poly[e0].x >= poly[e1].x) ? e0 : e1;
    bobc_v2 P = poly[P_idx];

    /* Orient triangle (M, I, P) CCW for point-in-triangle reflex scan */
    bobc_v2 t0 = M, t1 = I, t2 = P;
    if (cross2d(t0, t1, t2) < 0.0) { bobc_v2 tmp = t1; t1 = t2; t2 = tmp; }

    uint32_t best_v = P_idx;
    double best_ang = 1e300;
    double best_dist2 = (P.x - M.x) * (P.x - M.x) + (P.y - M.y) * (P.y - M.y);

    if (fabs(cross2d(t0, t1, t2)) > 1e-14) {
        for (uint32_t j = 0; j < poly_n; ++j) {
            if (j == P_idx) continue;
            bobc_v2 pp = poly[(j + poly_n - 1u) % poly_n];
            bobc_v2 pc = poly[j];
            bobc_v2 pn = poly[(j + 1u) % poly_n];
            /* Only reflex vertices (turn < 0) can block visibility inside (M, I, P) */
            if (cross2d(pp, pc, pn) >= -1e-12) continue;
            if (pc.x < M.x - 1e-12) continue;
            if (!point_in_tri2d_strict(pc, t0, t1, t2)) continue;
            if (!in_ccw_wedge(pp, pc, pn, M)) continue;
            double dx = pc.x - M.x, dy = fabs(pc.y - M.y);
            double ang = atan2(dy, dx);
            double d2 = dx * dx + dy * dy;
            if (ang < best_ang - 1e-12 || (fabs(ang - best_ang) <= 1e-12 && d2 < best_dist2)) {
                best_ang = ang;
                best_dist2 = d2;
                best_v = j;
            }
        }
    }

    /* If duplicate coordinates exist at best_v (prior bridge vertex), pick the copy whose wedge contains M */
    bobc_v2 bv = poly[best_v];
    if (!in_ccw_wedge(poly[(best_v + poly_n - 1u) % poly_n], bv, poly[(best_v + 1u) % poly_n], M)) {
        for (uint32_t j = 0; j < poly_n; ++j) {
            if (fabs(poly[j].x - bv.x) < 1e-11 && fabs(poly[j].y - bv.y) < 1e-11) {
                if (in_ccw_wedge(poly[(j + poly_n - 1u) % poly_n], poly[j], poly[(j + 1u) % poly_n], M)) {
                    best_v = j;
                    break;
                }
            }
        }
    }
    return best_v;
}

bobc_mesh_t *bobc_prim_extrude2d(
    bobc_ctx_t *ctx, const bobc_sketch2d_t *sk, double z0, double z1, int plane_axis)
{
    if (!sk || sk->loop_count == 0) return NULL;
    if (z1 < z0) { double t = z0; z0 = z1; z1 = t; }
    if (fabs(z1 - z0) < 1e-12) return NULL;

    /* Separate outer loops (CCW, positive area) from holes (CW, negative area or contained) */
    uint32_t nloops = sk->loop_count;
    bool *is_hole = (bool *)bobc_calloc(ctx, nloops, sizeof(bool));
    double *lminx = (double *)bobc_alloc(ctx, nloops * sizeof(double));
    double *lmaxx = (double *)bobc_alloc(ctx, nloops * sizeof(double));
    double *lminy = (double *)bobc_alloc(ctx, nloops * sizeof(double));
    double *lmaxy = (double *)bobc_alloc(ctx, nloops * sizeof(double));
    if (!is_hole || !lminx || !lmaxx || !lminy || !lmaxy) {
        if (is_hole) bobc_free(ctx, is_hole, nloops * sizeof(bool));
        if (lminx) bobc_free(ctx, lminx, nloops * sizeof(double));
        if (lmaxx) bobc_free(ctx, lmaxx, nloops * sizeof(double));
        if (lminy) bobc_free(ctx, lminy, nloops * sizeof(double));
        if (lmaxy) bobc_free(ctx, lmaxy, nloops * sizeof(double));
        return NULL;
    }

    for (uint32_t i = 0; i < nloops; ++i) {
        const bobc_loop2d_t *lp = &sk->loops[i];
        double x0 = lp->pts[0].x, x1 = x0, y0 = lp->pts[0].y, y1 = y0;
        for (uint32_t k = 1; k < lp->count; ++k) {
            if (lp->pts[k].x < x0) x0 = lp->pts[k].x; if (lp->pts[k].x > x1) x1 = lp->pts[k].x;
            if (lp->pts[k].y < y0) y0 = lp->pts[k].y; if (lp->pts[k].y > y1) y1 = lp->pts[k].y;
        }
        lminx[i] = x0; lmaxx[i] = x1; lminy[i] = y0; lmaxy[i] = y1;
    }

    for (uint32_t i = 0; i < nloops; ++i) {
        int depth = 0;
        bobc_v2 p0 = sk->loops[i].pts[0];
        for (uint32_t j = 0; j < nloops; ++j) {
            if (i == j) continue;
            if (p0.x < lminx[j] || p0.x > lmaxx[j] || p0.y < lminy[j] || p0.y > lmaxy[j]) continue;
            if (point_in_loop2d(p0, sk->loops[j].pts, sk->loops[j].count)) {
                depth++;
            }
        }
        is_hole[i] = (depth % 2 == 1) || (i > 0 && loop_signed_area(sk->loops[i].pts, sk->loops[i].count) < 0.0);
    }

    /* Dynamic hole list (supports arbitrary hole counts: 160, 1000+, etc.) */
    uint32_t *hole_ids = (uint32_t *)bobc_alloc(ctx, nloops * sizeof(uint32_t));
    double *hmax_x = (double *)bobc_alloc(ctx, nloops * sizeof(double));
    bobc_mesh_t *res = bobc_mesh_new(ctx, 128, 256);
    if (!res || !hole_ids || !hmax_x) {
        if (res) bobc_mesh_release(res);
        if (hole_ids) bobc_free(ctx, hole_ids, nloops * sizeof(uint32_t));
        if (hmax_x) bobc_free(ctx, hmax_x, nloops * sizeof(double));
        bobc_free(ctx, is_hole, nloops * sizeof(bool));
        bobc_free(ctx, lminx, nloops * sizeof(double));
        bobc_free(ctx, lmaxx, nloops * sizeof(double));
        bobc_free(ctx, lminy, nloops * sizeof(double));
        bobc_free(ctx, lmaxy, nloops * sizeof(double));
        return NULL;
    }

    for (uint32_t oi = 0; oi < nloops; ++oi) {
        if (is_hole[oi]) continue;

        /* Collect holes inside this outer loop */
        uint32_t nholes = 0;
        uint32_t total_pts = sk->loops[oi].count;
        for (uint32_t hi = 0; hi < nloops; ++hi) {
            if (!is_hole[hi]) continue;
            bobc_v2 hp0 = sk->loops[hi].pts[0];
            if (hp0.x < lminx[oi] || hp0.x > lmaxx[oi] || hp0.y < lminy[oi] || hp0.y > lmaxy[oi]) continue;
            if (point_in_loop2d(hp0, sk->loops[oi].pts, sk->loops[oi].count)) {
                hole_ids[nholes] = hi;
                hmax_x[nholes] = lmaxx[hi];
                total_pts += sk->loops[hi].count + 2u;
                nholes++;
            }
        }

        /* Sort holes by descending max X so Eberly bridges never cross unmerged holes */
        for (uint32_t a = 1; a < nholes; ++a) {
            double kx = hmax_x[a];
            uint32_t ki = hole_ids[a];
            uint32_t b = a;
            while (b > 0 && hmax_x[b - 1u] < kx) {
                hmax_x[b] = hmax_x[b - 1u];
                hole_ids[b] = hole_ids[b - 1u];
                b--;
            }
            hmax_x[b] = kx;
            hole_ids[b] = ki;
        }

        /* Pre-size polygon buffer once */
        uint32_t poly_n = sk->loops[oi].count;
        uint32_t poly_cap = total_pts + 16u;
        bobc_v2 *poly = (bobc_v2 *)bobc_alloc(ctx, (size_t)poly_cap * sizeof(bobc_v2));
        if (!poly) break;
        memcpy(poly, sk->loops[oi].pts, (size_t)poly_n * sizeof(bobc_v2));
        if (loop_signed_area(poly, poly_n) < 0.0) loop_reverse(poly, poly_n);

        /* Merge each hole into `poly` via Eberly mutually-visible bridge */
        for (uint32_t hk = 0; hk < nholes; ++hk) {
            const bobc_loop2d_t *hl = &sk->loops[hole_ids[hk]];
            uint32_t hn = hl->count;
            bobc_v2 *hpts = (bobc_v2 *)bobc_alloc(ctx, (size_t)hn * sizeof(bobc_v2));
            if (!hpts) continue;
            memcpy(hpts, hl->pts, (size_t)hn * sizeof(bobc_v2));
            if (loop_signed_area(hpts, hn) > 0.0) loop_reverse(hpts, hn); /* Holes must be CW */

            uint32_t best_h = 0;
            for (uint32_t j = 1; j < hn; ++j) if (hpts[j].x > hpts[best_h].x) best_h = j;
            uint32_t best_o = find_eberly_bridge_vertex(poly, poly_n, hpts[best_h]);

            uint32_t shift = hn + 2u;
            /* Splice in-place without extra allocation: move tail right by `shift` */
            memmove(&poly[best_o + shift], &poly[best_o], (size_t)(poly_n - best_o) * sizeof(bobc_v2));
            for (uint32_t j = 0; j <= hn; ++j) {
                poly[best_o + 1u + j] = hpts[(best_h + j) % hn];
            }
            poly_n += shift;
            bobc_free(ctx, hpts, (size_t)hn * sizeof(bobc_v2));
        }

        uint32_t cap_tris = 0;
        uint32_t *tris = triangulate_simple_polygon(ctx, poly, poly_n, &cap_tris);
        if (tris && cap_tris > 0) {
            uint32_t bot_base = res->vert_count;
            for (uint32_t i = 0; i < poly_n; ++i) {
                double x = poly[i].x, y = poly[i].y;
                if (plane_axis == 0) bobc_mesh_add_vert(res, x, y, z0);      /* XY */
                else if (plane_axis == 1) bobc_mesh_add_vert(res, x, z0, y); /* XZ */
                else bobc_mesh_add_vert(res, z0, x, y);                      /* YZ */
            }
            uint32_t top_base = res->vert_count;
            for (uint32_t i = 0; i < poly_n; ++i) {
                double x = poly[i].x, y = poly[i].y;
                if (plane_axis == 0) bobc_mesh_add_vert(res, x, y, z1);
                else if (plane_axis == 1) bobc_mesh_add_vert(res, x, z1, y);
                else bobc_mesh_add_vert(res, z1, x, y);
            }
            /* Bottom (CW) & Top (CCW) caps */
            for (uint32_t t = 0; t < cap_tris; ++t) {
                uint32_t a = tris[t * 3 + 0], b = tris[t * 3 + 1], c = tris[t * 3 + 2];
                if (plane_axis == 1) {
                    bobc_mesh_add_tri(res, bot_base + a, bot_base + b, bot_base + c, 2u);
                    bobc_mesh_add_tri(res, top_base + a, top_base + c, top_base + b, 1u);
                } else {
                    bobc_mesh_add_tri(res, bot_base + a, bot_base + c, bot_base + b, 2u);
                    bobc_mesh_add_tri(res, top_base + a, top_base + b, top_base + c, 1u);
                }
            }
            /* Side walls for outer loop and each hole separately (no bridge walls!) */
            for (uint32_t wi = 0; wi <= nholes; ++wi) {
                uint32_t li = (wi == 0) ? oi : hole_ids[wi - 1u];
                const bobc_loop2d_t *lp = &sk->loops[li];
                uint32_t ln = lp->count;
                bobc_v2 *lpts = (bobc_v2 *)bobc_alloc(ctx, (size_t)ln * sizeof(bobc_v2));
                if (!lpts) continue;
                memcpy(lpts, lp->pts, (size_t)ln * sizeof(bobc_v2));
                double la = loop_signed_area(lpts, ln);
                if (li == oi && la < 0.0) loop_reverse(lpts, ln);
                if (li != oi && la > 0.0) loop_reverse(lpts, ln);

                uint32_t wb = res->vert_count;
                for (uint32_t i = 0; i < ln; ++i) {
                    if (plane_axis == 0) bobc_mesh_add_vert(res, lpts[i].x, lpts[i].y, z0);
                    else if (plane_axis == 1) bobc_mesh_add_vert(res, lpts[i].x, z0, lpts[i].y);
                    else bobc_mesh_add_vert(res, z0, lpts[i].x, lpts[i].y);
                }
                uint32_t wt = res->vert_count;
                for (uint32_t i = 0; i < ln; ++i) {
                    if (plane_axis == 0) bobc_mesh_add_vert(res, lpts[i].x, lpts[i].y, z1);
                    else if (plane_axis == 1) bobc_mesh_add_vert(res, lpts[i].x, z1, lpts[i].y);
                    else bobc_mesh_add_vert(res, z1, lpts[i].x, lpts[i].y);
                }
                uint8_t tag = (li == oi) ? 0u : 4u;
                for (uint32_t i = 0; i < ln; ++i) {
                    uint32_t j = (i + 1u) % ln;
                    if (plane_axis == 1) {
                        bobc_mesh_add_quad(res, wb + j, wb + i, wt + i, wt + j, tag);
                    } else {
                        bobc_mesh_add_quad(res, wb + i, wb + j, wt + j, wt + i, tag);
                    }
                }
                bobc_free(ctx, lpts, (size_t)ln * sizeof(bobc_v2));
            }
            bobc_free(ctx, tris, (size_t)(poly_n - 2u) * 3u * sizeof(uint32_t));
        }
        bobc_free(ctx, poly, (size_t)poly_cap * sizeof(bobc_v2));
    }

    bobc_free(ctx, hole_ids, nloops * sizeof(uint32_t));
    bobc_free(ctx, hmax_x, nloops * sizeof(double));
    bobc_free(ctx, is_hole, nloops * sizeof(bool));
    bobc_free(ctx, lminx, nloops * sizeof(double));
    bobc_free(ctx, lmaxx, nloops * sizeof(double));
    bobc_free(ctx, lminy, nloops * sizeof(double));
    bobc_free(ctx, lmaxy, nloops * sizeof(double));
    bobc_mesh_weld(res, 1e-9);
    bobc_mesh_update_bbox(res);
    return res;
}

bobc_mesh_t *bobc_prim_extrude2d_ex(
    bobc_ctx_t *ctx, const bobc_sketch2d_t *sk, double z0, double z1, int plane_axis,
    double twist_deg, double scale_top, int divs)
{
    if (!sk || sk->loop_count == 0) return NULL;
    if (fabs(twist_deg) < 1e-9 && fabs(scale_top - 1.0) < 1e-9 && divs <= 1) {
        return bobc_prim_extrude2d(ctx, sk, z0, z1, plane_axis);
    }
    if (z1 < z0) { double t = z0; z0 = z1; z1 = t; }
    if (fabs(z1 - z0) < 1e-12) return NULL;
    if (scale_top < 1e-4) scale_top = 1e-4;
    if (divs < 1) {
        int auto_d = (int)ceil(fabs(twist_deg) / 10.0);
        divs = auto_d > 8 ? auto_d : 8;
    }
    if (divs > 256) divs = 256;

    /* Separate outer loops vs holes identically to bobc_prim_extrude2d */
    uint32_t nloops = sk->loop_count;
    bool *is_hole = (bool *)bobc_calloc(ctx, nloops, sizeof(bool));
    double *lminx = (double *)bobc_alloc(ctx, nloops * sizeof(double));
    double *lmaxx = (double *)bobc_alloc(ctx, nloops * sizeof(double));
    double *lminy = (double *)bobc_alloc(ctx, nloops * sizeof(double));
    double *lmaxy = (double *)bobc_alloc(ctx, nloops * sizeof(double));
    uint32_t *hole_ids = (uint32_t *)bobc_alloc(ctx, nloops * sizeof(uint32_t));
    double *hmax_x = (double *)bobc_alloc(ctx, nloops * sizeof(double));
    bobc_mesh_t *res = bobc_mesh_new(ctx, 256, 512);
    if (!is_hole || !lminx || !lmaxx || !lminy || !lmaxy || !hole_ids || !hmax_x || !res) {
        if (res) bobc_mesh_release(res);
        if (is_hole) bobc_free(ctx, is_hole, nloops * sizeof(bool));
        if (lminx) bobc_free(ctx, lminx, nloops * sizeof(double));
        if (lmaxx) bobc_free(ctx, lmaxx, nloops * sizeof(double));
        if (lminy) bobc_free(ctx, lminy, nloops * sizeof(double));
        if (lmaxy) bobc_free(ctx, lmaxy, nloops * sizeof(double));
        if (hole_ids) bobc_free(ctx, hole_ids, nloops * sizeof(uint32_t));
        if (hmax_x) bobc_free(ctx, hmax_x, nloops * sizeof(double));
        return NULL;
    }
    for (uint32_t i = 0; i < nloops; ++i) {
        const bobc_loop2d_t *lp = &sk->loops[i];
        double x0 = lp->pts[0].x, x1 = x0, y0 = lp->pts[0].y, y1 = y0;
        for (uint32_t k = 1; k < lp->count; ++k) {
            if (lp->pts[k].x < x0) x0 = lp->pts[k].x; if (lp->pts[k].x > x1) x1 = lp->pts[k].x;
            if (lp->pts[k].y < y0) y0 = lp->pts[k].y; if (lp->pts[k].y > y1) y1 = lp->pts[k].y;
        }
        lminx[i] = x0; lmaxx[i] = x1; lminy[i] = y0; lmaxy[i] = y1;
    }
    for (uint32_t i = 0; i < nloops; ++i) {
        int depth = 0;
        bobc_v2 p0 = sk->loops[i].pts[0];
        for (uint32_t j = 0; j < nloops; ++j) {
            if (i == j) continue;
            if (p0.x < lminx[j] || p0.x > lmaxx[j] || p0.y < lminy[j] || p0.y > lmaxy[j]) continue;
            if (point_in_loop2d(p0, sk->loops[j].pts, sk->loops[j].count)) depth++;
        }
        is_hole[i] = (depth % 2 == 1) || (i > 0 && loop_signed_area(sk->loops[i].pts, sk->loops[i].count) < 0.0);
    }

    double twist_rad = bobc_deg2rad(twist_deg);
    for (uint32_t oi = 0; oi < nloops; ++oi) {
        if (is_hole[oi]) continue;
        uint32_t nholes = 0;
        uint32_t total_pts = sk->loops[oi].count;
        for (uint32_t hi = 0; hi < nloops; ++hi) {
            if (!is_hole[hi]) continue;
            bobc_v2 hp0 = sk->loops[hi].pts[0];
            if (hp0.x < lminx[oi] || hp0.x > lmaxx[oi] || hp0.y < lminy[oi] || hp0.y > lmaxy[oi]) continue;
            if (point_in_loop2d(hp0, sk->loops[oi].pts, sk->loops[oi].count)) {
                hole_ids[nholes] = hi; hmax_x[nholes] = lmaxx[hi];
                total_pts += sk->loops[hi].count + 2u; nholes++;
            }
        }
        for (uint32_t a = 1; a < nholes; ++a) {
            double kx = hmax_x[a]; uint32_t ki = hole_ids[a]; uint32_t b = a;
            while (b > 0 && hmax_x[b - 1u] < kx) { hmax_x[b] = hmax_x[b - 1u]; hole_ids[b] = hole_ids[b - 1u]; b--; }
            hmax_x[b] = kx; hole_ids[b] = ki;
        }
        uint32_t poly_cap = total_pts + 8u;
        bobc_v2 *poly = (bobc_v2 *)bobc_alloc(ctx, (size_t)poly_cap * sizeof(bobc_v2));
        if (!poly) continue;
        uint32_t poly_n = sk->loops[oi].count;
        memcpy(poly, sk->loops[oi].pts, (size_t)poly_n * sizeof(bobc_v2));
        if (loop_signed_area(poly, poly_n) < 0.0) loop_reverse(poly, poly_n);
        for (uint32_t hk = 0; hk < nholes; ++hk) {
            const bobc_loop2d_t *hl = &sk->loops[hole_ids[hk]];
            uint32_t hn = hl->count;
            bobc_v2 *hpts = (bobc_v2 *)bobc_alloc(ctx, (size_t)hn * sizeof(bobc_v2));
            if (!hpts) continue;
            memcpy(hpts, hl->pts, (size_t)hn * sizeof(bobc_v2));
            if (loop_signed_area(hpts, hn) > 0.0) loop_reverse(hpts, hn);
            uint32_t best_h = 0;
            for (uint32_t j = 1; j < hn; ++j) if (hpts[j].x > hpts[best_h].x) best_h = j;
            uint32_t best_o = find_eberly_bridge_vertex(poly, poly_n, hpts[best_h]);
            uint32_t shift = hn + 2u;
            memmove(&poly[best_o + shift], &poly[best_o], (size_t)(poly_n - best_o) * sizeof(bobc_v2));
            for (uint32_t j = 0; j <= hn; ++j) poly[best_o + 1u + j] = hpts[(best_h + j) % hn];
            poly_n += shift;
            bobc_free(ctx, hpts, (size_t)hn * sizeof(bobc_v2));
        }

        uint32_t tcnt = 0;
        uint32_t *tris = triangulate_simple_polygon(ctx, poly, poly_n, &tcnt);
        if (tris && tcnt > 0) {
            double c1 = cos(twist_rad), s1 = sin(twist_rad);
            uint32_t bot_base = res->vert_count;
            for (uint32_t i = 0; i < poly_n; ++i) {
                double px = poly[i].x, py = poly[i].y;
                if (plane_axis == 0) bobc_mesh_add_vert(res, px, py, z0);
                else if (plane_axis == 1) bobc_mesh_add_vert(res, px, z0, py);
                else bobc_mesh_add_vert(res, z0, px, py);
            }
            uint32_t top_base = res->vert_count;
            for (uint32_t i = 0; i < poly_n; ++i) {
                double px = (poly[i].x * c1 - poly[i].y * s1) * scale_top;
                double py = (poly[i].x * s1 + poly[i].y * c1) * scale_top;
                if (plane_axis == 0) bobc_mesh_add_vert(res, px, py, z1);
                else if (plane_axis == 1) bobc_mesh_add_vert(res, px, z1, py);
                else bobc_mesh_add_vert(res, z1, px, py);
            }
            for (uint32_t t = 0; t < tcnt; ++t) {
                uint32_t a = tris[t * 3 + 0], b = tris[t * 3 + 1], c = tris[t * 3 + 2];
                if (plane_axis == 1) {
                    bobc_mesh_add_tri(res, bot_base + a, bot_base + b, bot_base + c, 2u);
                    bobc_mesh_add_tri(res, top_base + a, top_base + c, top_base + b, 1u);
                } else {
                    bobc_mesh_add_tri(res, bot_base + a, bot_base + c, bot_base + b, 2u);
                    bobc_mesh_add_tri(res, top_base + a, top_base + b, top_base + c, 1u);
                }
            }
            /* Multi-ring twisted & tapered side walls for outer loop and each hole */
            for (uint32_t wi = 0; wi <= nholes; ++wi) {
                uint32_t li = (wi == 0) ? oi : hole_ids[wi - 1u];
                const bobc_loop2d_t *lp = &sk->loops[li];
                uint32_t ln = lp->count;
                bobc_v2 *lpts = (bobc_v2 *)bobc_alloc(ctx, (size_t)ln * sizeof(bobc_v2));
                if (!lpts) continue;
                memcpy(lpts, lp->pts, (size_t)ln * sizeof(bobc_v2));
                double la = loop_signed_area(lpts, ln);
                if (li == oi && la < 0.0) loop_reverse(lpts, ln);
                if (li != oi && la > 0.0) loop_reverse(lpts, ln);

                uint32_t wbase = res->vert_count;
                for (int d = 0; d <= divs; ++d) {
                    double frac = (double)d / (double)divs;
                    double z = z0 + (z1 - z0) * frac;
                    double sc = 1.0 + (scale_top - 1.0) * frac;
                    double ang = twist_rad * frac;
                    double ca = cos(ang), sa = sin(ang);
                    for (uint32_t i = 0; i < ln; ++i) {
                        double px = (lpts[i].x * ca - lpts[i].y * sa) * sc;
                        double py = (lpts[i].x * sa + lpts[i].y * ca) * sc;
                        if (plane_axis == 0) bobc_mesh_add_vert(res, px, py, z);
                        else if (plane_axis == 1) bobc_mesh_add_vert(res, px, z, py);
                        else bobc_mesh_add_vert(res, z, px, py);
                    }
                }
                uint8_t tag = (li == oi) ? 0u : 4u;
                for (int d = 0; d < divs; ++d) {
                    uint32_t r0 = wbase + (uint32_t)d * ln;
                    uint32_t r1 = wbase + (uint32_t)(d + 1) * ln;
                    for (uint32_t i = 0; i < ln; ++i) {
                        uint32_t j = (i + 1u) % ln;
                        if (plane_axis == 1) bobc_mesh_add_quad(res, r0 + j, r0 + i, r1 + i, r1 + j, tag);
                        else                 bobc_mesh_add_quad(res, r0 + i, r0 + j, r1 + j, r1 + i, tag);
                    }
                }
                bobc_free(ctx, lpts, (size_t)ln * sizeof(bobc_v2));
            }
            bobc_free(ctx, tris, (size_t)(poly_n > 2u ? poly_n - 2u : 1u) * 3u * sizeof(uint32_t));
        }
        bobc_free(ctx, poly, (size_t)poly_cap * sizeof(bobc_v2));
    }

    bobc_free(ctx, hole_ids, nloops * sizeof(uint32_t));
    bobc_free(ctx, hmax_x, nloops * sizeof(double));
    bobc_free(ctx, is_hole, nloops * sizeof(bool));
    bobc_free(ctx, lminx, nloops * sizeof(double));
    bobc_free(ctx, lmaxx, nloops * sizeof(double));
    bobc_free(ctx, lminy, nloops * sizeof(double));
    bobc_free(ctx, lmaxy, nloops * sizeof(double));
    bobc_mesh_weld(res, 1e-9);
    bobc_mesh_update_bbox(res);
    return res;
}

bool bobc_triangulate_indexed_loops_2d(
    bobc_ctx_t *ctx,
    const bobc_v2 *pts,
    const uint32_t *loop_vids,
    const uint32_t *loop_offs,
    const uint32_t *loop_lens,
    uint32_t nloops,
    uint32_t **out_tris,
    uint32_t *out_tri_count,
    size_t *out_tris_bytes)
{
    *out_tris = NULL;
    *out_tri_count = 0;
    *out_tris_bytes = 0;
    if (!ctx || !pts || !loop_vids || !loop_offs || !loop_lens || nloops == 0) return false;

    double *areas = (double *)bobc_alloc(ctx, nloops * sizeof(double));
    double *lminx = (double *)bobc_alloc(ctx, nloops * sizeof(double));
    double *lmaxx = (double *)bobc_alloc(ctx, nloops * sizeof(double));
    double *lminy = (double *)bobc_alloc(ctx, nloops * sizeof(double));
    double *lmaxy = (double *)bobc_alloc(ctx, nloops * sizeof(double));
    int32_t *parent_outer = (int32_t *)bobc_alloc(ctx, nloops * sizeof(int32_t));
    if (!areas || !lminx || !lmaxx || !lminy || !lmaxy || !parent_outer) {
        if (areas) bobc_free(ctx, areas, nloops * sizeof(double));
        if (lminx) bobc_free(ctx, lminx, nloops * sizeof(double));
        if (lmaxx) bobc_free(ctx, lmaxx, nloops * sizeof(double));
        if (lminy) bobc_free(ctx, lminy, nloops * sizeof(double));
        if (lmaxy) bobc_free(ctx, lmaxy, nloops * sizeof(double));
        if (parent_outer) bobc_free(ctx, parent_outer, nloops * sizeof(int32_t));
        return false;
    }

    uint32_t max_tris_est = 0;
    uint32_t outer_cnt = 0;
    for (uint32_t li = 0; li < nloops; ++li) {
        uint32_t off = loop_offs[li], n = loop_lens[li];
        parent_outer[li] = -1;
        if (n < 3) {
            areas[li] = 0.0;
            lminx[li] = lmaxx[li] = lminy[li] = lmaxy[li] = 0.0;
            continue;
        }
        double a = 0.0;
        bobc_v2 p0 = pts[loop_vids[off]];
        double x0 = p0.x, x1 = p0.x, y0 = p0.y, y1 = p0.y;
        for (uint32_t i = 0; i < n; ++i) {
            bobc_v2 pi = pts[loop_vids[off + i]];
            bobc_v2 pj = pts[loop_vids[off + ((i + 1u) % n)]];
            a += pi.x * pj.y - pj.x * pi.y;
            if (pi.x < x0) x0 = pi.x; if (pi.x > x1) x1 = pi.x;
            if (pi.y < y0) y0 = pi.y; if (pi.y > y1) y1 = pi.y;
        }
        areas[li] = 0.5 * a;
        lminx[li] = x0; lmaxx[li] = x1; lminy[li] = y0; lmaxy[li] = y1;
        if (areas[li] > 0.0) outer_cnt++;
        max_tris_est += n + 2u;
    }

    if (outer_cnt == 0) {
        bobc_free(ctx, areas, nloops * sizeof(double));
        bobc_free(ctx, lminx, nloops * sizeof(double));
        bobc_free(ctx, lmaxx, nloops * sizeof(double));
        bobc_free(ctx, lminy, nloops * sizeof(double));
        bobc_free(ctx, lmaxy, nloops * sizeof(double));
        bobc_free(ctx, parent_outer, nloops * sizeof(int32_t));
        return false;
    }

    /* Assign each CW hole loop to its smallest enclosing CCW outer loop */
    bool ok = true;
    for (uint32_t hi = 0; hi < nloops && ok; ++hi) {
        if (areas[hi] >= 0.0 || loop_lens[hi] < 3u) continue;
        bobc_v2 hp = pts[loop_vids[loop_offs[hi]]];
        int32_t best_o = -1;
        double best_area = 1e300;
        for (uint32_t oi = 0; oi < nloops; ++oi) {
            if (areas[oi] <= 0.0 || loop_lens[oi] < 3u) continue;
            if (hp.x < lminx[oi] - 1e-7 || hp.x > lmaxx[oi] + 1e-7 ||
                hp.y < lminy[oi] - 1e-7 || hp.y > lmaxy[oi] + 1e-7) continue;
            /* Point-in-polygon ray test against outer loop oi */
            bool inside = false;
            uint32_t ooff = loop_offs[oi], on = loop_lens[oi];
            for (uint32_t i = 0, j = on - 1u; i < on; j = i++) {
                bobc_v2 pi = pts[loop_vids[ooff + i]];
                bobc_v2 pj = pts[loop_vids[ooff + j]];
                if (((pi.y > hp.y) != (pj.y > hp.y)) &&
                    (hp.x < (pj.x - pi.x) * (hp.y - pi.y) / (pj.y - pi.y + 1e-30) + pi.x)) {
                    inside = !inside;
                }
            }
            if (inside && areas[oi] < best_area) {
                best_area = areas[oi];
                best_o = (int32_t)oi;
            }
        }
        if (best_o < 0) ok = false;
        else parent_outer[hi] = best_o;
    }

    size_t out_cap_tris = max_tris_est + 8u;
    uint32_t *res_tris = ok ? (uint32_t *)bobc_alloc(ctx, out_cap_tris * 3u * sizeof(uint32_t)) : NULL;
    uint32_t res_tn = 0;
    uint32_t *hole_ids = ok ? (uint32_t *)bobc_alloc(ctx, nloops * sizeof(uint32_t)) : NULL;
    double *hmax_x = ok ? (double *)bobc_alloc(ctx, nloops * sizeof(double)) : NULL;
    if (!res_tris || !hole_ids || !hmax_x) ok = false;

    for (uint32_t oi = 0; oi < nloops && ok; ++oi) {
        if (areas[oi] <= 0.0 || loop_lens[oi] < 3u) continue;
        uint32_t nholes = 0;
        uint32_t total_pts = loop_lens[oi];
        for (uint32_t hi = 0; hi < nloops; ++hi) {
            if (parent_outer[hi] == (int32_t)oi) {
                hole_ids[nholes] = hi;
                hmax_x[nholes] = lmaxx[hi];
                nholes++;
                total_pts += loop_lens[hi] + 2u;
            }
        }
        /* Sort holes by descending max X */
        for (uint32_t a = 1; a < nholes; ++a) {
            double kx = hmax_x[a]; uint32_t ki = hole_ids[a];
            uint32_t b = a;
            while (b > 0 && hmax_x[b - 1u] < kx) {
                hmax_x[b] = hmax_x[b - 1u]; hole_ids[b] = hole_ids[b - 1u]; b--;
            }
            hmax_x[b] = kx; hole_ids[b] = ki;
        }

        uint32_t poly_n = loop_lens[oi];
        uint32_t poly_cap = total_pts + 8u;
        bobc_v2 *poly = (bobc_v2 *)bobc_alloc(ctx, (size_t)poly_cap * sizeof(bobc_v2));
        uint32_t *pvid = (uint32_t *)bobc_alloc(ctx, (size_t)poly_cap * sizeof(uint32_t));
        if (!poly || !pvid) {
            if (poly) bobc_free(ctx, poly, (size_t)poly_cap * sizeof(bobc_v2));
            if (pvid) bobc_free(ctx, pvid, (size_t)poly_cap * sizeof(uint32_t));
            ok = false; break;
        }
        uint32_t ooff = loop_offs[oi];
        for (uint32_t i = 0; i < poly_n; ++i) {
            pvid[i] = loop_vids[ooff + i];
            poly[i] = pts[pvid[i]];
        }

        for (uint32_t hk = 0; hk < nholes; ++hk) {
            uint32_t hi = hole_ids[hk];
            uint32_t hoff = loop_offs[hi], hn = loop_lens[hi];
            uint32_t best_h = 0;
            double bx = pts[loop_vids[hoff]].x;
            for (uint32_t j = 1; j < hn; ++j) {
                double x = pts[loop_vids[hoff + j]].x;
                if (x > bx) { bx = x; best_h = j; }
            }
            uint32_t best_o = find_eberly_bridge_vertex(poly, poly_n, pts[loop_vids[hoff + best_h]]);
            uint32_t shift = hn + 2u;
            memmove(&poly[best_o + shift], &poly[best_o], (size_t)(poly_n - best_o) * sizeof(bobc_v2));
            memmove(&pvid[best_o + shift], &pvid[best_o], (size_t)(poly_n - best_o) * sizeof(uint32_t));
            for (uint32_t j = 0; j <= hn; ++j) {
                uint32_t vid = loop_vids[hoff + ((best_h + j) % hn)];
                pvid[best_o + 1u + j] = vid;
                poly[best_o + 1u + j] = pts[vid];
            }
            poly_n += shift;
        }

        uint32_t tcnt = 0;
        uint32_t *tris = triangulate_simple_polygon(ctx, poly, poly_n, &tcnt);
        if (!tris || tcnt == 0) {
            if (tris) bobc_free(ctx, tris, (size_t)(poly_n - 2u) * 3u * sizeof(uint32_t));
            bobc_free(ctx, poly, (size_t)poly_cap * sizeof(bobc_v2));
            bobc_free(ctx, pvid, (size_t)poly_cap * sizeof(uint32_t));
            ok = false; break;
        }
        if ((size_t)res_tn + (size_t)tcnt > out_cap_tris) {
            size_t nc = ((size_t)res_tn + (size_t)tcnt) * 2u;
            uint32_t *nt = (uint32_t *)bobc_realloc(ctx, res_tris,
                out_cap_tris * 3u * sizeof(uint32_t), nc * 3u * sizeof(uint32_t));
            if (!nt) {
                bobc_free(ctx, tris, (size_t)(poly_n - 2u) * 3u * sizeof(uint32_t));
                bobc_free(ctx, poly, (size_t)poly_cap * sizeof(bobc_v2));
                bobc_free(ctx, pvid, (size_t)poly_cap * sizeof(uint32_t));
                ok = false; break;
            }
            res_tris = nt; out_cap_tris = nc;
        }
        for (uint32_t t = 0; t < tcnt; ++t) {
            uint32_t a = pvid[tris[t * 3 + 0]];
            uint32_t b = pvid[tris[t * 3 + 1]];
            uint32_t c = pvid[tris[t * 3 + 2]];
            if (a != b && b != c && c != a) {
                res_tris[res_tn * 3 + 0] = a;
                res_tris[res_tn * 3 + 1] = b;
                res_tris[res_tn * 3 + 2] = c;
                res_tn++;
            }
        }
        bobc_free(ctx, tris, (size_t)(poly_n - 2u) * 3u * sizeof(uint32_t));
        bobc_free(ctx, poly, (size_t)poly_cap * sizeof(bobc_v2));
        bobc_free(ctx, pvid, (size_t)poly_cap * sizeof(uint32_t));
    }

    if (hole_ids) bobc_free(ctx, hole_ids, nloops * sizeof(uint32_t));
    if (hmax_x) bobc_free(ctx, hmax_x, nloops * sizeof(double));
    bobc_free(ctx, areas, nloops * sizeof(double));
    bobc_free(ctx, lminx, nloops * sizeof(double));
    bobc_free(ctx, lmaxx, nloops * sizeof(double));
    bobc_free(ctx, lminy, nloops * sizeof(double));
    bobc_free(ctx, lmaxy, nloops * sizeof(double));
    bobc_free(ctx, parent_outer, nloops * sizeof(int32_t));

    if (!ok || res_tn == 0) {
        if (res_tris) bobc_free(ctx, res_tris, out_cap_tris * 3u * sizeof(uint32_t));
        return false;
    }
    *out_tris = res_tris;
    *out_tri_count = res_tn;
    *out_tris_bytes = out_cap_tris * 3u * sizeof(uint32_t);
    return true;
}
