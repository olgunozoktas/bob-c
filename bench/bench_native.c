/* =========================================================================
 * Bob-C Native In-Process Micro & Macro Benchmark Harness
 * Measures:
 *   1. Warm in-process library eval on all 32 Bob tasks (20 trials, P50/P95/P99)
 *   2. Warm incremental parameter edit vs cold full rebuild speedup (20 trials)
 *   3. Cached ~25k-50k-tri scene orbit rendering at 640x360 and 1280x720
 *   4. PBR path tracing (320x180@16spp, 640x360@32spp) & cancellation latency
 *   5. Peak memory tracking via bobc_ctx_get_stats() & getrusage()
 * Outputs clean JSON to stdout.
 * ========================================================================= */

#define _POSIX_C_SOURCE 200809L
#include "bobc/bobc.h"
#include <math.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/resource.h>
#include <time.h>

static double now_ms(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (double)ts.tv_sec * 1000.0 + (double)ts.tv_nsec * 1e-6;
}

static int cmp_dbl(const void *a, const void *b) {
    double da = *(const double *)a, db = *(const double *)b;
    return (da < db) ? -1 : (da > db ? 1 : 0);
}

static double pct(const double *sorted, int n, double p) {
    if (n <= 0) return 0.0;
    double idx = p * (double)(n - 1);
    int lo = (int)idx;
    int hi = lo + 1 < n ? lo + 1 : lo;
    double f = idx - (double)lo;
    return sorted[lo] * (1.0 - f) + sorted[hi] * f;
}

static char *read_entire_file(const char *path) {
    FILE *fp = fopen(path, "rb");
    if (!fp) return NULL;
    fseek(fp, 0, SEEK_END);
    long sz = ftell(fp);
    fseek(fp, 0, SEEK_SET);
    char *buf = (char *)malloc((size_t)sz + 1);
    if (!buf) { fclose(fp); return NULL; }
    size_t n = fread(buf, 1, (size_t)sz, fp);
    buf[n] = '\0';
    fclose(fp);
    return buf;
}

typedef struct {
    bobc_job_t *job;
    int delay_ms;
} cancel_arg_t;

static void *cancel_thread_fn(void *arg) {
    cancel_arg_t *ca = (cancel_arg_t *)arg;
    struct timespec ts = { 0, (long)ca->delay_ms * 1000000L };
    nanosleep(&ts, NULL);
    bobc_job_cancel(ca->job);
    return NULL;
}

int main(int argc, char **argv) {
    const char *tasks_dir = argc > 1 ? argv[1] : "/home/antigravity/refs/bob/bench/tasks";
    int trials = argc > 2 ? atoi(argv[2]) : 20;
    if (trials < 3) trials = 3;
    if (trials > 100) trials = 100;

    static const char *TASKS[32] = {
        "arched_bridge", "beveled_enclosure", "bolt", "chess_pawn",
        "cone_funnel", "crossed_cyls", "cup_holder", "dice",
        "flange_plate", "gear_blank", "hex_nut", "hollow_cube",
        "keycap", "knob", "l_bracket", "lens_cap",
        "mirrored_bracket", "pedestal_bowl", "pegboard", "pipe_elbow",
        "pipe_tee", "shelled_box", "slotted_block", "spool",
        "step_block", "stepped_shaft", "subdiv_blob", "subdiv_mug",
        "table_frame", "torus_link", "vent_panel", "washer"
    };

    bobc_ctx_t *ctx = bobc_ctx_create(NULL, NULL);
    bobc_stats_t st;
    bobc_ctx_get_stats(ctx, &st);
    printf("{\n");
    printf("  \"simd_tier\": \"%s\",\n", bobc_simd_name(st.active_simd));
    printf("  \"trials\": %d,\n", trials);

    /* 1. Warm in-process 32-task modeling suite (fresh cache per trial so real modeling is measured) */
    printf("  \"tasks_inproc\": {\n");
    for (int ti = 0; ti < 32; ++ti) {
        char path[512];
        snprintf(path, sizeof(path), "%s/%s.pipe", tasks_dir, TASKS[ti]);
        char *src = read_entire_file(path);
        if (!src) continue;
        double times[100];
        bobc_part_report_t rep;
        memset(&rep, 0, sizeof(rep));
        for (int r = 0; r < trials; ++r) {
            bobc_ctx_t *tctx = bobc_ctx_create(NULL, NULL);
            bobc_doc_t *doc = bobc_doc_create(tctx);
            bobc_doc_set_source(doc, src, strlen(src));
            bobc_eval_opts_t eo = bobc_eval_opts_default();
            double t0 = now_ms();
            bobc_status_t es = bobc_doc_eval(doc, &eo, NULL);
            times[r] = now_ms() - t0;
            if (r == 0 && es == BOBC_OK && bobc_doc_scene(doc) && bobc_scene_part_count(bobc_doc_scene(doc)) > 0) {
                bobc_scene_part_report(bobc_doc_scene(doc), bobc_scene_part_count(bobc_doc_scene(doc)) - 1, &rep);
            }
            bobc_doc_destroy(doc);
            bobc_ctx_destroy(tctx);
        }
        qsort(times, (size_t)trials, sizeof(double), cmp_dbl);
        printf("    \"%s\": {\"p50_ms\": %.4f, \"p95_ms\": %.4f, \"p99_ms\": %.4f, \"faces\": %u, \"watertight\": %s, \"genus\": %d, \"vol\": %.5f}%s\n",
               TASKS[ti], pct(times, trials, 0.50), pct(times, trials, 0.95), pct(times, trials, 0.99),
               rep.faces, rep.watertight ? "true" : "false", rep.genus, rep.volume,
               ti + 1 < 32 ? "," : "");
        free(src);
    }
    printf("  },\n");

    /* 2. Warm incremental edit vs cold full rebuild */
    const char *base_src =
        "heavy_base = cyl(1.2, 0.35, segs=64, z0=0) | cut(cyl(0.45, 0.5, segs=64, z0=-0.05)) | cut([cyl(0.12, 0.5, segs=32, at=(0.8*cos(i*45), 0.8*sin(i*45), 0.15)) for i in range(8)])\n"
        "boss_h = 0.25\n"
        "cap = box(0.4, 0.4, boss_h, at=(0, 0, 0.35 + boss_h/2))\n";
    const char *edit_src =
        "heavy_base = cyl(1.2, 0.35, segs=64, z0=0) | cut(cyl(0.45, 0.5, segs=64, z0=-0.05)) | cut([cyl(0.12, 0.5, segs=32, at=(0.8*cos(i*45), 0.8*sin(i*45), 0.15)) for i in range(8)])\n"
        "boss_h = 0.40\n"
        "cap = box(0.4, 0.4, boss_h, at=(0, 0, 0.35 + boss_h/2))\n";

    double cold_t[100], warm_t[100];
    bobc_eval_opts_t eo = bobc_eval_opts_default();
    for (int r = 0; r < trials; ++r) {
        bobc_ctx_t *cctx = bobc_ctx_create(NULL, NULL);
        bobc_doc_t *cdoc = bobc_doc_create(cctx);
        bobc_doc_set_source(cdoc, edit_src, strlen(edit_src));
        double t0 = now_ms();
        bobc_doc_eval(cdoc, &eo, NULL);
        cold_t[r] = now_ms() - t0;
        bobc_doc_destroy(cdoc);
        bobc_ctx_destroy(cctx);

        bobc_ctx_t *wctx = bobc_ctx_create(NULL, NULL);
        bobc_doc_t *wdoc = bobc_doc_create(wctx);
        bobc_doc_set_source(wdoc, base_src, strlen(base_src));
        bobc_doc_eval(wdoc, &eo, NULL);
        bobc_doc_set_source(wdoc, edit_src, strlen(edit_src));
        double t1 = now_ms();
        bobc_doc_eval(wdoc, &eo, NULL);
        warm_t[r] = now_ms() - t1;
        bobc_doc_destroy(wdoc);
        bobc_ctx_destroy(wctx);
    }
    qsort(cold_t, (size_t)trials, sizeof(double), cmp_dbl);
    qsort(warm_t, (size_t)trials, sizeof(double), cmp_dbl);
    double cold_p50 = pct(cold_t, trials, 0.50);
    double warm_p50 = pct(warm_t, trials, 0.50);
    printf("  \"incremental_edit\": {\"cold_p50_ms\": %.4f, \"warm_p50_ms\": %.4f, \"warm_p95_ms\": %.4f, \"speedup\": %.2f},\n",
           cold_p50, warm_p50, pct(warm_t, trials, 0.95), cold_p50 / (warm_p50 > 1e-4 ? warm_p50 : 1e-4));

    /* 3. Cached ~50k-triangle scene orbit viewport (640x360 and 1280x720) */
    const char *orbit_src =
        "_parts = [sphere(0.32, segs=32, rings=16, at=((i%7)*0.75 - 2.25, (i//7)*0.75 - 2.25, 0.32)) for i in range(52)]\n"
        "grid = join(_parts)\n"
        "base = box(6.0, 6.0, 0.15, z0=-0.15) | mat(\"aluminum\")\n";
    bobc_doc_t *odoc = bobc_doc_create(ctx);
    bobc_doc_set_source(odoc, orbit_src, strlen(orbit_src));
    bobc_doc_eval(odoc, &eo, NULL);
    const bobc_scene_t *osc = bobc_doc_scene(odoc);
    uint32_t total_tris = 0;
    for (size_t i = 0; i < bobc_scene_part_count(osc); ++i) {
        bobc_part_report_t pr;
        bobc_scene_part_report(osc, i, &pr);
        total_tris += pr.faces;
    }

    uint8_t *fb_lo = (uint8_t *)malloc(640u * 360u * 4u);
    uint8_t *fb_hi = (uint8_t *)malloc(1280u * 720u * 4u);
    double o_lo[100], o_hi[100];
    bobc_render_opts_t ro = bobc_render_opts_default();
    ro.mode = BOBC_RENDER_DRAFT;
    for (int r = 0; r < trials; ++r) {
        double az = (25.0 + (double)r * 7.5) * 3.14159265358979323846 / 180.0;
        double el = 28.0 * 3.14159265358979323846 / 180.0;
        double dist = 9.0;
        ro.camera_override.eye[0] = dist * cos(el) * cos(az);
        ro.camera_override.eye[1] = dist * cos(el) * sin(az);
        ro.camera_override.eye[2] = dist * sin(el);
        ro.camera_override.look[0] = 0.0; ro.camera_override.look[1] = 0.0; ro.camera_override.look[2] = 0.2;
        ro.camera_override.up[0] = 0.0;   ro.camera_override.up[1] = 0.0;   ro.camera_override.up[2] = 1.0;
        ro.camera_override.fov_deg = 42.0;
        ro.camera_override.valid = true;

        ro.width = 640; ro.height = 360;
        double t0 = now_ms();
        bobc_render_rgba8(ctx, osc, &ro, NULL, fb_lo);
        o_lo[r] = now_ms() - t0;

        ro.width = 1280; ro.height = 720;
        double t1 = now_ms();
        bobc_render_rgba8(ctx, osc, &ro, NULL, fb_hi);
        o_hi[r] = now_ms() - t1;
    }
    qsort(o_lo, (size_t)trials, sizeof(double), cmp_dbl);
    qsort(o_hi, (size_t)trials, sizeof(double), cmp_dbl);
    printf("  \"orbit_draft\": {\"triangles\": %u, \"640x360_p50_ms\": %.3f, \"640x360_p95_ms\": %.3f, \"1280x720_p50_ms\": %.3f, \"1280x720_p95_ms\": %.3f},\n",
           total_tris, pct(o_lo, trials, 0.50), pct(o_lo, trials, 0.95),
           pct(o_hi, trials, 0.50), pct(o_hi, trials, 0.95));

    /* 4. PBR Path Tracing (320x180 @ 16 spp & 640x360 @ 32 spp) + cancellation latency */
    const char *pbr_src =
        "body = cyl(0.7, 1.0, segs=48, z0=0) | cut(cyl(0.45, 1.2, segs=48, z0=-0.1)) | mat(\"brass\")\n"
        "floor = box(4, 4, 0.1, z0=-0.1) | mat(\"oak\")\n";
    bobc_doc_t *pdoc = bobc_doc_create(ctx);
    bobc_doc_set_source(pdoc, pbr_src, strlen(pbr_src));
    bobc_doc_eval(pdoc, &eo, NULL);
    const bobc_scene_t *psc = bobc_doc_scene(pdoc);

    bobc_render_opts_t pbr = bobc_render_opts_default();
    pbr.mode = BOBC_RENDER_PATHTRACE;
    pbr.denoise = true;
    pbr.threads = 4;
    pbr.width = 320; pbr.height = 180; pbr.spp = 16;
    double pt0 = now_ms();
    bobc_render_rgba8(ctx, psc, &pbr, NULL, fb_lo);
    double pbr_320_ms = now_ms() - pt0;

    pbr.width = 640; pbr.height = 360; pbr.spp = 32;
    double pt1 = now_ms();
    bobc_render_rgba8(ctx, psc, &pbr, NULL, fb_lo);
    double pbr_640_ms = now_ms() - pt1;

    pbr.width = 640; pbr.height = 360; pbr.spp = 128;
    bobc_job_t *cjob = bobc_job_create(ctx, 0);
    pthread_t cth;
    cancel_arg_t carg = { cjob, 15 };
    double ct0 = now_ms();
    pthread_create(&cth, NULL, cancel_thread_fn, &carg);
    bobc_status_t cst = bobc_render_rgba8(ctx, psc, &pbr, cjob, fb_lo);
    double cancel_total_ms = now_ms() - ct0;
    pthread_join(cth, NULL);
    double cancel_stop_ms = cancel_total_ms > 15.0 ? (cancel_total_ms - 15.0) : 0.1;
    bobc_job_destroy(cjob);

    bobc_ctx_get_stats(ctx, &st);
    struct rusage ru;
    getrusage(RUSAGE_SELF, &ru);
    printf("  \"pbr_render\": {\"320x180_16spp_ms\": %.2f, \"640x360_32spp_ms\": %.2f, \"cancel_status\": %d, \"cancel_stop_ms\": %.2f},\n",
           pbr_320_ms, pbr_640_ms, (int)cst, cancel_stop_ms);
    printf("  \"memory\": {\"ctx_peak_bytes\": %zu, \"process_max_rss_kb\": %ld}\n",
           st.peak_bytes, ru.ru_maxrss);
    printf("}\n");

    free(fb_lo);
    free(fb_hi);
    bobc_doc_destroy(pdoc);
    bobc_doc_destroy(odoc);
    bobc_ctx_destroy(ctx);
    return 0;
}
