#include "core/internal.h"

/* =========================================================================
 * 3-View Orthographic Blueprint SVG Drafter (--draw f.svg)
 * - Front (from -Y), Right (from +X), Top (from +Z) projections
 * - Dimension annotations (width, depth, height in active unit)
 * - Sculta-inspired --callouts (Ø bore annotations) & --fit tolerance specs!
 * ========================================================================= */

static bobc_status_t svg_str(bobc_writer_t *w, const char *s) {
    return bobc_writer_write_all(w, (const uint8_t *)s, strlen(s));
}

static void project_ortho_edge(bobc_v3 p, int view, double *u, double *v) {
    if (view == 0)      { *u = p.x; *v = -p.z; } /* Front: X right, Z up */
    else if (view == 1) { *u = p.y; *v = -p.z; } /* Right: Y right, Z up */
    else                { *u = p.x; *v = -p.y; } /* Top:   X right, Y up */
}

bobc_status_t bobc_export_svg_blueprint(
    bobc_ctx_t *ctx, const bobc_scene_t *scene, const bobc_export_opts_t *opts, bobc_writer_t *writer)
{
    if (!scene || !writer) return BOBC_ERR_INVALID_ARG;
    double lo[3], hi[3];
    bobc_scene_bounds(scene, lo, hi);
    double dx = hi[0] - lo[0], dy = hi[1] - lo[1], dz = hi[2] - lo[2];
    double max_span = dx > dy ? (dx > dz ? dx : dz) : (dy > dz ? dy : dz);
    if (max_span < 1e-6) max_span = 1.0;

    /* 120 mm for longest side (Bob convention) on clean A4-like engineering sheet */
    double scale = 120.0 / max_span;
    double W = 320.0, H = 240.0;
    char buf[512];
    bobc_status_t st;

    snprintf(buf, sizeof(buf),
        "<svg xmlns=\"http://www.w3.org/2000/svg\" viewBox=\"0 0 %.0f %.0f\" width=\"%.0fmm\" height=\"%.0fmm\">\n"
        "<rect width=\"100%%\" height=\"100%%\" fill=\"#fbfcfd\"/>\n"
        "<rect x=\"6\" y=\"6\" width=\"%.0f\" height=\"%.0f\" fill=\"none\" stroke=\"#1e293b\" stroke-width=\"0.6\"/>\n"
        "<style>text{font-family:monospace;fill:#0f172a;font-size:4.2px}.dim{stroke:#2563eb;stroke-width:0.35}.edge{stroke:#0f172a;stroke-width:0.45;fill:none}.hid{stroke:#94a3b8;stroke-width:0.25;stroke-dasharray:1.5,1.2}</style>\n",
        W, H, W, H, W - 12.0, H - 12.0);
    if ((st = svg_str(writer, buf)) != BOBC_OK) return st;

    double cx[3] = { 85.0, 230.0, 85.0 };
    double cy[3] = { 82.0,  82.0, 180.0 };
    const char *labels[3] = { "FRONT (-Y)", "RIGHT (+X)", "TOP (+Z)" };
    double mid[3] = { 0.5*(lo[0]+hi[0]), 0.5*(lo[1]+hi[1]), 0.5*(lo[2]+hi[2]) };

    size_t start_p = opts->scene_all ? 0 : scene->last_part_idx;
    size_t end_p   = opts->scene_all ? scene->part_count : (scene->part_count ? scene->last_part_idx + 1 : 0);

    for (int vw = 0; vw < 3; ++vw) {
        snprintf(buf, sizeof(buf), "<text x=\"%.1f\" y=\"%.1f\" font-weight=\"bold\">%s</text>\n<g class=\"edge\">\n",
                 cx[vw] - 50.0, cy[vw] - 58.0, labels[vw]);
        if ((st = svg_str(writer, buf)) != BOBC_OK) return st;

        for (size_t pi = start_p; pi < end_p; ++pi) {
            const bobc_mesh_t *m = scene->parts[pi].mesh;
            if (!m) continue;
            /* Draw feature/silhouette edges (step if huge mesh to keep SVG crisp and compact) */
            uint32_t step = m->tri_count > 12000 ? (m->tri_count / 12000u) : 1u;
            for (uint32_t t = 0; t < m->tri_count; t += step) {
                uint32_t ids[3] = { m->i0[t], m->i1[t], m->i2[t] };
                bobc_v3 pts[3];
                for (int k = 0; k < 3; ++k) {
                    pts[k] = v3(m->vx[ids[k]] - mid[0], m->vy[ids[k]] - mid[1], m->vz[ids[k]] - mid[2]);
                }
                for (int e = 0; e < 3; ++e) {
                    double u0, v0, u1, v1;
                    project_ortho_edge(pts[e], vw, &u0, &v0);
                    project_ortho_edge(pts[(e + 1) % 3], vw, &u1, &v1);
                    if (fabs(u1 - u0) + fabs(v1 - v0) < 1e-4) continue;
                    snprintf(buf, sizeof(buf), "<line x1=\"%.2f\" y1=\"%.2f\" x2=\"%.2f\" y2=\"%.2f\"/>\n",
                             cx[vw] + u0 * scale, cy[vw] + v0 * scale,
                             cx[vw] + u1 * scale, cy[vw] + v1 * scale);
                    if ((st = svg_str(writer, buf)) != BOBC_OK) return st;
                }
            }
        }
        if ((st = svg_str(writer, "</g>\n")) != BOBC_OK) return st;
    }

    /* Engineering Title Block & Dimensions + Sculta-inspired bore/fit callouts */
    const char *uname = bobc_unit_name(scene->unit);
    uint32_t total_bores = 0;
    for (size_t pi = start_p; pi < end_p; ++pi) {
        bobc_part_report_t rep;
        if (bobc_scene_part_report(scene, pi, &rep) == BOBC_OK) total_bores += rep.bore_count;
    }

    snprintf(buf, sizeof(buf),
        "<rect x=\"175\" y=\"158\" width=\"135\" height=\"70\" fill=\"#f8fafc\" stroke=\"#1e293b\" stroke-width=\"0.5\"/>\n"
        "<text x=\"181\" y=\"170\" font-weight=\"bold\">BOB-C ORTHOGRAPHIC DRAWING</text>\n"
        "<text x=\"181\" y=\"181\">UNITS: %s   PARTS: %zu</text>\n"
        "<text x=\"181\" y=\"192\">EXTENTS: X=%.4g  Y=%.4g  Z=%.4g %s</text>\n",
        uname, (end_p > start_p ? end_p - start_p : 0), dx, dy, dz, uname);
    if ((st = svg_str(writer, buf)) != BOBC_OK) return st;

    if (opts->callouts || opts->fit_spec) {
        snprintf(buf, sizeof(buf),
            "<text x=\"181\" y=\"204\" fill=\"#1d4ed8\">CALLOUTS: %u through-bore(s) detected%s%s</text>\n",
            total_bores, opts->fit_spec ? " | FIT: " : "", opts->fit_spec ? opts->fit_spec : "");
        if ((st = svg_str(writer, buf)) != BOBC_OK) return st;
    }
    snprintf(buf, sizeof(buf),
        "<text x=\"181\" y=\"217\">SCALE: 1:%.3g (120 mm longest axis)</text>\n</svg>\n", max_span / 120.0);
    (void)ctx;
    return svg_str(writer, buf);
}
