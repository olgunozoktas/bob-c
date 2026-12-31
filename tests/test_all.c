#define _POSIX_C_SOURCE 200809L
#include "core/internal.h"
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#ifndef _WIN32
#include <pthread.h>
#include <time.h>
#endif

#undef assert
#define assert(cond) do { if (!(cond)) { fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); exit(1); } } while (0)

typedef struct { uint8_t *buf; size_t len; size_t cap; } mem_sink_t;

static bobc_status_t mem_write_fn(void *ud, const uint8_t *d, size_t n) {
    mem_sink_t *s = (mem_sink_t *)ud;
    if (s->len + n > s->cap) {
        size_t nc = s->cap ? s->cap * 2 : 1024;
        while (nc < s->len + n) nc *= 2;
        uint8_t *nb = (uint8_t *)realloc(s->buf, nc);
        if (!nb) return BOBC_ERR_OOM;
        s->buf = nb; s->cap = nc;
    }
    memcpy(s->buf + s->len, d, n);
    s->len += n;
    return BOBC_OK;
}

static bobc_status_t count_only_fn(void *ud, const uint8_t *d, size_t n) {
    (void)d;
    *(uint64_t *)ud += n;
    return BOBC_OK;
}

static void test_first_milestone_and_error_recovery(void) {
    printf("[test] first working milestone + source-located error recovery...\n");
    bobc_ctx_t *ctx = bobc_ctx_create(NULL, NULL);
    bobc_doc_t *doc = bobc_doc_create(ctx);

    const char *s1 =
        "r = 0.5\n"
        "plate = box(4.0, 2.0, 0.4) | cut(cyl(r, 0.6, segs=48)) | mat(\"steel\")\n";
    assert(bobc_doc_set_source(doc, s1, strlen(s1)) == BOBC_OK);
    assert(bobc_doc_eval(doc, NULL, NULL) == BOBC_OK);
    uint64_t rev1 = bobc_doc_valid_revision(doc);

    bobc_part_report_t r1;
    assert(bobc_scene_part_report(bobc_doc_scene(doc), 0, &r1) == BOBC_OK);
    assert(r1.watertight);
    assert(r1.components == 1);
    assert(r1.genus == 1);
    double expected_v1 = 4.0 * 2.0 * 0.4 - BOBC_PI * 0.5 * 0.5 * 0.4;
    assert(fabs(r1.volume - expected_v1) < 0.02);

    /* Export valid GLB and validate header & round-trip import */
    mem_sink_t glb = {0};
    bobc_writer_t w = { &glb, mem_write_fn, 0, 0 };
    bobc_export_opts_t eo = bobc_export_opts_default();
    eo.format = BOBC_FMT_GLB;
    assert(bobc_scene_export(ctx, bobc_doc_scene(doc), &eo, &w) == BOBC_OK);
    assert(glb.len >= 28);
    assert(bobc_read_le32(glb.buf) == 0x46546C67u);
    assert(bobc_read_le32(glb.buf + 4) == 2u);
    assert(bobc_read_le32(glb.buf + 8) == (uint32_t)glb.len);

    bobc_part_report_t imp_rep;
    assert(bobc_inspect_bytes(ctx, glb.buf, glb.len, BOBC_FMT_GLB, &imp_rep) == BOBC_OK);
    assert(imp_rep.watertight);
    assert(fabs(imp_rep.volume - r1.volume) < 0.01);
    free(glb.buf);

    /* Draft preview render */
    bobc_render_opts_t ro = bobc_render_opts_default();
    ro.width = 160; ro.height = 90; ro.mode = BOBC_RENDER_DRAFT;
    uint8_t *rgba = (uint8_t *)malloc(160 * 90 * 4);
    assert(bobc_render_rgba8(ctx, bobc_doc_scene(doc), &ro, NULL, rgba) == BOBC_OK);
    free(rgba);

    /* Failing script: must report line/col AND preserve previous valid revision! */
    const char *bad = "r = 0.5\nplate = box(4.0, 2.0, 0.4) | unknown_op(123)\n";
    assert(bobc_doc_set_source(doc, bad, strlen(bad)) == BOBC_OK);
    assert(bobc_doc_eval(doc, NULL, NULL) != BOBC_OK);
    assert(bobc_doc_diag_count(doc) >= 1);
    assert(bobc_doc_diag_at(doc, 0)->line == 2);
    assert(bobc_doc_valid_revision(doc) == rev1);
    assert(bobc_doc_scene(doc) != NULL);

    /* Recover without restarting: edit radius r=0.7 and verify changed volume */
    assert(bobc_doc_set_source(doc, s1, strlen(s1)) == BOBC_OK);
    assert(bobc_doc_apply_edit(doc, "r = 0.5", "r = 0.7") == BOBC_OK);
    assert(bobc_doc_eval(doc, NULL, NULL) == BOBC_OK);
    bobc_part_report_t r2;
    assert(bobc_scene_part_report(bobc_doc_scene(doc), 0, &r2) == BOBC_OK);
    assert(r2.watertight);
    assert(r2.volume < r1.volume - 0.25);

    bobc_doc_destroy(doc);
    bobc_ctx_destroy(ctx);
}

static void test_kernel_closed_and_glb_bounds(void) {
    printf("[test] kernel closed-edge contracts + GLB 4 GiB boundary arithmetic...\n");
    bobc_ctx_t *ctx = bobc_ctx_create(NULL, NULL);
    bobc_mesh_t *b = bobc_prim_box(ctx, 2, 3, 4);
    bobc_closed_result_t cr = bobc_kernel_check_closed(ctx, b->i0, b->i1, b->i2, b->tri_count, b->vert_count);
    assert(cr.in_range && cr.closed && cr.boundary_edges == 0 && cr.non_manifold_edges == 0);

    /* Remove one triangle -> must detect 3 boundary edges */
    cr = bobc_kernel_check_closed(ctx, b->i0, b->i1, b->i2, b->tri_count - 1, b->vert_count);
    assert(cr.in_range && !cr.closed && cr.boundary_edges == 3);

    /* Out-of-range vertex index -> must fail InRange */
    b->i0[0] = 999u;
    cr = bobc_kernel_check_closed(ctx, b->i0, b->i1, b->i2, b->tri_count, b->vert_count);
    assert(!cr.in_range && !cr.closed);
    bobc_mesh_release(b);

    /* GLB overflow boundary test using counting writer (zero multi-GB allocation!) */
    uint64_t cnt = 0;
    bobc_writer_t cw = { &cnt, count_only_fn, 0, 0 };
    uint8_t dummy[4] = { '{', '}', ' ', ' ' };
    assert(bobc_kernel_pack_glb(dummy, 4000000001u, NULL, 0, &cw) == BOBC_ERR_OVERFLOW);
    assert(bobc_kernel_pack_glb(dummy, 2, dummy, 4000000001u, &cw) == BOBC_ERR_OVERFLOW);
    assert(bobc_kernel_pack_glb(dummy, 2, NULL, 0, &cw) == BOBC_OK);
    assert(cnt == 24); /* 12 hdr + 8 json hdr + 4 padded json */
    bobc_ctx_destroy(ctx);
}

static void test_invariance_and_incremental_cache(void) {
    printf("[test] geometric invariance (translation, rotation, cubic scaling) + cache hits...\n");
    bobc_ctx_t *ctx = bobc_ctx_create(NULL, NULL);
    bobc_mesh_t *b0 = bobc_prim_box(ctx, 2.0, 3.0, 4.0);
    double v0 = fabs(bobc_query_volume(b0));
    assert(fabs(v0 - 24.0) < 1e-9);

    bobc_mesh_t *bt = bobc_op_move(ctx, b0, 100.0, -50.0, 25.0);
    assert(fabs(fabs(bobc_query_volume(bt)) - v0) < 1e-9);

    bobc_mesh_t *br = bobc_op_rot(ctx, b0, 37.0, 53.0, 19.0, v3(0, 0, 0));
    assert(fabs(fabs(bobc_query_volume(br)) - v0) < 1e-9);

    bobc_mesh_t *bs = bobc_op_scale(ctx, b0, 2.0, 2.0, 2.0);
    assert(fabs(fabs(bobc_query_volume(bs)) - v0 * 8.0) < 1e-9);

    bobc_mesh_release(b0); bobc_mesh_release(bt); bobc_mesh_release(br); bobc_mesh_release(bs);

    /* Incremental warm edit: changing camera must hit pure-op cache */
    bobc_doc_t *doc = bobc_doc_create(ctx);
    const char *s1 =
        "p = box(4,2,0.4) | cut(cyl(0.5, 0.6, segs=32))\n"
        "camera((4,-5,3), (0,0,0), fov=35)\n";
    bobc_doc_set_source(doc, s1, strlen(s1));
    assert(bobc_doc_eval(doc, NULL, NULL) == BOBC_OK);
    bobc_stats_t st1; bobc_ctx_get_stats(ctx, &st1);

    assert(bobc_doc_apply_edit(doc, "fov=35", "fov=45") == BOBC_OK);
    assert(bobc_doc_eval(doc, NULL, NULL) == BOBC_OK);
    bobc_stats_t st2; bobc_ctx_get_stats(ctx, &st2);
    assert(st2.cache_hits > st1.cache_hits);

    /* Checkpoints & rollback */
    assert(bobc_doc_checkpoint(doc, "v1") == BOBC_OK);
    assert(bobc_doc_apply_edit(doc, "fov=45", "fov=60") == BOBC_OK);
    assert(bobc_doc_rollback(doc, "v1") == BOBC_OK);
    assert(strstr(doc->source, "fov=45") != NULL);

    bobc_doc_destroy(doc);
    bobc_ctx_destroy(ctx);
}

static void test_all_codecs_and_pathtrace(void) {
    printf("[test] all 14+ export formats + SVG callouts + PNG/GIF/Y4M + path tracer...\n");
    bobc_ctx_t *ctx = bobc_ctx_create(NULL, NULL);
    bobc_doc_t *doc = bobc_doc_create(ctx);
    const char *s =
        "flange = box(3,2,0.4) | cut(cyl(0.4, 0.8, segs=24)) | mat(\"gold\")\n"
        "light(\"area\", at=(-3,-4,5), look=(0,0,0), power=600, size=2)\n";
    bobc_doc_set_source(doc, s, strlen(s));
    assert(bobc_doc_eval(doc, NULL, NULL) == BOBC_OK);

    bobc_format_t fmts[] = {
        BOBC_FMT_GLB, BOBC_FMT_STL, BOBC_FMT_STL_ASCII, BOBC_FMT_OBJ, BOBC_FMT_3MF,
        BOBC_FMT_STEP, BOBC_FMT_USDA, BOBC_FMT_USDZ, BOBC_FMT_PLY, BOBC_FMT_OFF,
        BOBC_FMT_AMF, BOBC_FMT_DAE, BOBC_FMT_X3D, BOBC_FMT_WRL, BOBC_FMT_SVG
    };
    for (size_t i = 0; i < sizeof(fmts)/sizeof(fmts[0]); ++i) {
        mem_sink_t sink = {0};
        bobc_writer_t w = { &sink, mem_write_fn, 0, 0 };
        bobc_export_opts_t eo = bobc_export_opts_default();
        eo.format = fmts[i];
        eo.callouts = true;
        eo.fit_spec = "H7";
        assert(bobc_scene_export(ctx, bobc_doc_scene(doc), &eo, &w) == BOBC_OK);
        assert(sink.len > 32);
        free(sink.buf);
    }

    /* Path tracer + PNG + GIF + Y4M + Quad Draft */
    bobc_render_opts_t ro = bobc_render_opts_default();
    ro.width = 64; ro.height = 48; ro.spp = 4; ro.mode = BOBC_RENDER_PATHTRACE;
    mem_sink_t png = {0};
    bobc_writer_t pw = { &png, mem_write_fn, 0, 0 };
    assert(bobc_scene_render_to_writer(ctx, bobc_doc_scene(doc), &ro, BOBC_FMT_PNG, NULL, &pw) == BOBC_OK);
    assert(png.len > 64 && png.buf[0] == 137 && png.buf[1] == 'P');
    free(png.buf);

    ro.mode = BOBC_RENDER_DRAFT; ro.view = BOBC_VIEW_QUAD;
    mem_sink_t gif = {0};
    bobc_writer_t gw = { &gif, mem_write_fn, 0, 0 };
    assert(bobc_scene_render_to_writer(ctx, bobc_doc_scene(doc), &ro, BOBC_FMT_GIF, NULL, &gw) == BOBC_OK);
    assert(gif.len > 64 && memcmp(gif.buf, "GIF89a", 6) == 0);
    free(gif.buf);

    mem_sink_t y4m = {0};
    bobc_writer_t yw = { &y4m, mem_write_fn, 0, 0 };
    assert(bobc_scene_render_to_writer(ctx, bobc_doc_scene(doc), &ro, BOBC_FMT_Y4M, NULL, &yw) == BOBC_OK);
    assert(y4m.len > 64 && memcmp(y4m.buf, "YUV4MPEG2", 9) == 0);
    free(y4m.buf);

    bobc_doc_destroy(doc);
    bobc_ctx_destroy(ctx);
}

#ifndef _WIN32
static void *cancel_thread_fn(void *arg) {
    bobc_job_t *job = (bobc_job_t *)arg;
    struct timespec ts = { 0, 3000000L };
    nanosleep(&ts, NULL);
    bobc_job_cancel(job);
    return NULL;
}
#endif

static void test_review_regressions(void) {
    printf("[test] four-agent review P0/P1 regressions (polygon>=36, keys, terrain, del, rotated bevel, loft/sheet, glTF, OOM, TSan cancel)...\n");
    bobc_ctx_t *ctx = bobc_ctx_create(NULL, NULL);
    bobc_doc_t *doc = bobc_doc_create(ctx);

    /* 1. Malformed keys() must fail cleanly without SEGV */
    const char *bad_keys = "x = keys(0.5, [1, 2])\n";
    bobc_doc_set_source(doc, bad_keys, strlen(bad_keys));
    assert(bobc_doc_eval(doc, NULL, NULL) != BOBC_OK);

    /* 2. High-vertex 2D polygon (>=36 verts), gear, and terrain watertightness */
    const char *geom_src =
        "c64 = circle2d(1.0, segs=64) | extrude2d(0, 1)\n"
        "g = gear(16, 0.2, 0.5)\n"
        "ter = terrain(4, 4, 0.8, res=10)\n";
    bobc_doc_set_source(doc, geom_src, strlen(geom_src));
    assert(bobc_doc_eval(doc, NULL, NULL) == BOBC_OK);
    const bobc_scene_t *sc = bobc_doc_scene(doc);
    assert(bobc_scene_part_count(sc) == 3);
    for (size_t i = 0; i < 3; ++i) {
        bobc_part_report_t rep;
        assert(bobc_scene_part_report(sc, i, &rep) == BOBC_OK);
        assert(rep.watertight);
        assert(rep.volume > 0.0);
    }

    /* 3. Multi-part assembly preservation (on(base)) + del() + parser/eval operator fixes */
    const char *lang_src =
        "assert not 1 == 2\n"
        "assert 2 ** -2 == 0.25\n"
        "assert (\"a\" + \"b\") == \"ab\"\n"
        "assert not (0 == \"hello\")\n"
        "assert (0 != \"hello\")\n"
        "base = box(2, 2, 0.2)\n"
        "top = box(1, 1, 0.5) | on(base)\n";
    bobc_doc_set_source(doc, lang_src, strlen(lang_src));
    assert(bobc_doc_eval(doc, NULL, NULL) == BOBC_OK);
    assert(bobc_scene_part_count(bobc_doc_scene(doc)) == 2);

    const char *del_src =
        "base = box(2, 2, 0.2)\n"
        "top = box(1, 1, 0.5) | on(base)\n"
        "del(\"base\")\n";
    bobc_doc_set_source(doc, del_src, strlen(del_src));
    assert(bobc_doc_eval(doc, NULL, NULL) == BOBC_OK);
    assert(bobc_scene_part_count(bobc_doc_scene(doc)) == 1);

    /* 4. Rotated 2x1x1 boxes must NOT distort via is_cyl_prism_like OR collide in pure-op cache */
    const char *rot_bev =
        "rx = box(2, 1, 1) | rot(25, 0, 0) | bevel(all, 0.08)\n"
        "rz = box(2, 1, 1) | rot(0, 0, 45) | bevel(all, 0.08)\n";
    bobc_doc_set_source(doc, rot_bev, strlen(rot_bev));
    assert(bobc_doc_eval(doc, NULL, NULL) == BOBC_OK);
    assert(bobc_scene_part_count(bobc_doc_scene(doc)) == 2);
    bobc_part_report_t rxrep, rzrep;
    assert(bobc_scene_part_report(bobc_doc_scene(doc), 0, &rxrep) == BOBC_OK);
    assert(bobc_scene_part_report(bobc_doc_scene(doc), 1, &rzrep) == BOBC_OK);
    assert(rxrep.watertight && rzrep.watertight);
    assert(rxrep.volume > 1.7 && rxrep.volume < 2.15);
    assert(rzrep.volume > 1.7 && rzrep.volume < 2.15);
    /* Distinct orientations must produce distinct bounding boxes (no stale content_hash collision) */
    assert(fabs((rxrep.bbox_max[2] - rxrep.bbox_min[2]) - (rzrep.bbox_max[2] - rzrep.bbox_min[2])) > 0.2);

    /* 5. loft() and sheet() wired into .pipe evaluator + standalone JSON glTF export */
    const char *ls_src =
        "lf = loft([(0, rect2d(2, 2)), (1.5, circle2d(0.6, segs=16))], segs=16)\n"
        "sh = sheet([[(0,0,0),(1,0,0.1),(2,0,0)], [(0,1,0.1),(1,1,0.2),(2,1,0.1)]], 0.08)\n";
    bobc_doc_set_source(doc, ls_src, strlen(ls_src));
    assert(bobc_doc_eval(doc, NULL, NULL) == BOBC_OK);
    assert(bobc_scene_part_count(bobc_doc_scene(doc)) == 2);

    mem_sink_t gltf = {0};
    bobc_writer_t gw = { &gltf, mem_write_fn, 0, 0 };
    bobc_export_opts_t geo = bobc_export_opts_default();
    geo.format = BOBC_FMT_GLTF;
    geo.scene_all = true;
    assert(bobc_scene_export(ctx, bobc_doc_scene(doc), &geo, &gw) == BOBC_OK);
    assert(gltf.len > 64 && gltf.buf[0] == '{');
    assert(strstr((const char *)gltf.buf, "data:application/octet-stream;base64,") != NULL);
    free(gltf.buf);

    /* 6. Tight OOM budget sweep on CSG (must fail safely with zero ASan errors or leaks) */
    const char *csg_src = "p = box(2,2,1) | cut(cyl(0.4, 2, segs=24))\n";
    size_t budgets[] = { 4096, 16384, 32768, 65536, 131072 };
    for (size_t bi = 0; bi < sizeof(budgets)/sizeof(budgets[0]); ++bi) {
        bobc_budget_t b = bobc_budget_default();
        b.max_memory_bytes = budgets[bi];
        bobc_ctx_t *octx = bobc_ctx_create(NULL, &b);
        if (!octx) continue;
        bobc_doc_t *odoc = bobc_doc_create(octx);
        if (odoc) {
            if (bobc_doc_set_source(odoc, csg_src, strlen(csg_src)) == BOBC_OK) {
                (void)bobc_doc_eval(odoc, NULL, NULL);
            }
            bobc_doc_destroy(odoc);
        }
        bobc_ctx_destroy(octx);
    }

    /* 7. Concurrent multithreaded pathtrace + bobc_job_cancel (TSan data-race regression) */
#ifndef _WIN32
    const char *pt_src =
        "p = box(2, 2, 0.5) | cut(cyl(0.4, 1.0, segs=24)) | mat(\"gold\")\n"
        "light(\"area\", at=(-3,-4,5), look=(0,0,0), power=500, size=2)\n";
    bobc_doc_set_source(doc, pt_src, strlen(pt_src));
    assert(bobc_doc_eval(doc, NULL, NULL) == BOBC_OK);
    bobc_job_t *job = bobc_job_create(ctx, 0);
    uint8_t *fb = (uint8_t *)calloc(160u * 120u * 4u, 1);
    assert(job && fb);
    bobc_render_opts_t ro = bobc_render_opts_default();
    ro.width = 160; ro.height = 120; ro.spp = 32; ro.mode = BOBC_RENDER_PATHTRACE; ro.threads = 4;
    pthread_t cth;
    assert(pthread_create(&cth, NULL, cancel_thread_fn, job) == 0);
    bobc_status_t rst = bobc_render_rgba8(ctx, bobc_doc_scene(doc), &ro, job, fb);
    pthread_join(cth, NULL);
    assert(rst == BOBC_OK || rst == BOBC_ERR_CANCELED);
    free(fb);
    bobc_job_destroy(job);
#endif

    bobc_doc_destroy(doc);
    bobc_ctx_destroy(ctx);
}

static void test_best_in_class_upgrades(void) {
    printf("[test] Catmull-Clark subsurf, 160-hole prism cut, fin-peeling, COM/overhang, AVX2 PBR...\n");
    bobc_ctx_t *ctx = bobc_ctx_create(NULL, NULL);
    bobc_doc_t *doc = bobc_doc_create(ctx);

    /* 1. True Catmull-Clark subsurf: unit cube level 2 -> exact 192 tris, symmetric, vol ~0.3495 */
    const char *cc_src =
        "c = box(1, 1, 1) | subsurf(2)\n"
        "blob = box(1, 1, 1) | add(box(0.5, 0.5, 1, at=(0,0,0.6))) | subsurf(2)\n";
    bobc_doc_set_source(doc, cc_src, strlen(cc_src));
    assert(bobc_doc_eval(doc, NULL, NULL) == BOBC_OK);
    bobc_part_report_t crep, brep;
    assert(bobc_scene_part_report(bobc_doc_scene(doc), 0, &crep) == BOBC_OK);
    assert(bobc_scene_part_report(bobc_doc_scene(doc), 1, &brep) == BOBC_OK);
    assert(crep.watertight && crep.tris == 192u && fabs(crep.volume - 0.3495) < 0.01);
    assert(brep.watertight && brep.volume > 0.50 && brep.volume < 0.65);

    /* 2. 160-hole axial through-prism fast path: WT=ok, genus=160 */
    const char *p160 =
        "_h = cyl(0.08, 0.5, segs=12)\n"
        "_pts = [(-7.5 + i * 1.0, -4.5 + j * 1.0, 0) for i in range(16) for j in range(10)]\n"
        "plate = box(17.0, 11.0, 0.2) | cut(_h, at=_pts)\n";
    bobc_doc_set_source(doc, p160, strlen(p160));
    assert(bobc_doc_eval(doc, NULL, NULL) == BOBC_OK);
    bobc_part_report_t prep;
    assert(bobc_scene_part_report(bobc_doc_scene(doc), 0, &prep) == BOBC_OK);
    assert(prep.watertight && prep.genus == 160);

    /* 3. Curved-on-curved CSG fin-peeling (chess_pawn & subdiv_mug patterns): WT=ok */
    const char *curved =
        "body = revolve([(0.65,0),(0.65,0.2),(0.55,0.2),(0.28,0.7),(0.20,1.4),(0.36,1.4),(0.36,1.55),(0.20,1.55),(0.20,1.7)], segs=48)\n"
        "pawn = body | add(sphere(0.38, at=(0,0,2.02)))\n"
        "mug_body = cyl(0.6, 1.4, segs=48, z0=0) | cut(cyl(0.48, 1.3, segs=48, z0=0.14))\n"
        "mug = mug_body | add(arc_tube(center=(0.55,0,0.7), rx=0.42, rz=0.27, start=-90, end=90, r=0.08))\n";
    bobc_doc_set_source(doc, curved, strlen(curved));
    assert(bobc_doc_eval(doc, NULL, NULL) == BOBC_OK);
    for (size_t i = 0; i < bobc_scene_part_count(bobc_doc_scene(doc)); ++i) {
        bobc_part_report_t r;
        assert(bobc_scene_part_report(bobc_doc_scene(doc), i, &r) == BOBC_OK);
        assert(r.watertight);
    }

    /* 4. Center of mass & FDM overhang queries */
    const char *dfm = "b = box(2, 2, 1, at=(1, 2, 0.5))\n";
    bobc_doc_set_source(doc, dfm, strlen(dfm));
    assert(bobc_doc_eval(doc, NULL, NULL) == BOBC_OK);
    const bobc_mesh_t *bm = bobc_doc_scene(doc)->parts[0].mesh;
    double com[3] = {0};
    bobc_query_center_of_mass(bm, com);
    assert(fabs(com[0] - 1.0) < 1e-4 && fabs(com[1] - 2.0) < 1e-4 && fabs(com[2] - 0.5) < 1e-4);
    assert(bobc_query_overhang_ratio(bm, 45.0) < 1e-4);

    /* 5. Smooth-shaded Fresnel PBR path trace (8-wide AVX2 / scalar) */
    const char *pbr =
        "s = box(1, 1, 1) | subsurf(2) | mat(\"glass\")\n"
        "light(\"area\", at=(-2,-3,4), look=(0,0,0), power=400, size=2)\n";
    bobc_doc_set_source(doc, pbr, strlen(pbr));
    assert(bobc_doc_eval(doc, NULL, NULL) == BOBC_OK);
    bobc_render_opts_t ro = bobc_render_opts_default();
    ro.width = 64; ro.height = 48; ro.spp = 4; ro.mode = BOBC_RENDER_PATHTRACE;
    uint8_t *fb = (uint8_t *)calloc(64u * 48u * 4u, 1);
    assert(fb != NULL);
    assert(bobc_render_rgba8(ctx, bobc_doc_scene(doc), &ro, NULL, fb) == BOBC_OK);
    uint64_t sum = 0;
    for (size_t i = 0; i < 64u * 48u * 4u; ++i) sum += fb[i];
    assert(sum > 10000);
    free(fb);

    /* 6. Wave 2 CSG prism-guard regressions: frustum, tapered cone cutter, sheared prism */
    const char *prism_guards =
        "frustum_cut = cone(2.0, 0.5, 1.0, segs=32) | cut(cyl(0.2, 2.0, segs=24))\n"
        "tapered_cut = box(4.0, 4.0, 1.0) | cut(cone(1.0, 0.2, 2.0, segs=32))\n"
        "sheared_cut = box(2.0, 2.0, 1.0) | deform(\"shear\", amount=1.0) | cut(cyl(0.2, 2.0, segs=24))\n";
    bobc_doc_set_source(doc, prism_guards, strlen(prism_guards));
    assert(bobc_doc_eval(doc, NULL, NULL) == BOBC_OK);
    {
        bobc_part_report_t r0, r1, r2;
        assert(bobc_scene_part_report(bobc_doc_scene(doc), 0, &r0) == BOBC_OK);
        assert(bobc_scene_part_report(bobc_doc_scene(doc), 1, &r1) == BOBC_OK);
        assert(bobc_scene_part_report(bobc_doc_scene(doc), 2, &r2) == BOBC_OK);
        /* Frustum vol ~5.498 - cyl ~0.126 = ~5.338; Tapered box-cone vol ~14.83 */
        assert(r0.watertight && fabs(r0.volume - 5.338) < 0.08);
        assert(r1.watertight && fabs(r1.volume - 14.83) < 0.15);
        assert(r2.watertight && r2.genus == 1 && r2.bbox_max[0] > 1.9 && fabs(r2.volume - 3.874) < 0.05);
    }

    /* 7. Material density lookup & 2x2x2 spatial weld accuracy */
    {
        bobc_material_t m;
        bobc_material_default(&m);
        bobc_material_apply_preset(&m, "steel");
        assert(fabs(bobc_material_density_g_cm3(&m) - 7.85) < 1e-6);
        bobc_material_apply_preset(&m, "aluminum");
        assert(fabs(bobc_material_density_g_cm3(&m) - 2.70) < 1e-6);
        bobc_material_apply_preset(&m, "oak");
        assert(fabs(bobc_material_density_g_cm3(&m) - 0.65) < 1e-6);
        bobc_mesh_t *wm = bobc_mesh_new(ctx, 8, 2);
        uint32_t a0 = bobc_mesh_add_vert(wm, 0.0, 0.0, 0.0);
        uint32_t a1 = bobc_mesh_add_vert(wm, 1.0, 0.0, 0.0);
        uint32_t a2 = bobc_mesh_add_vert(wm, 0.0, 1.0, 0.0);
        uint32_t b0 = bobc_mesh_add_vert(wm, 1e-7, -1e-7, 0.0);
        bobc_mesh_add_tri(wm, a0, a1, a2, 0);
        bobc_mesh_add_tri(wm, b0, a2, a1, 0);
        bobc_mesh_weld(wm, 1e-5);
        assert(wm->vert_count == 3u);
        bobc_mesh_release(wm);
    }

    /* 8. Wave 3 Official-Repo Features: hull, capsule, ellipsoid, curves, scatter, swing_clear, slide_clear, overlap clearance */
    const char *w3_src =
        "_p = spline([(0,0,0),(0.5,0.2,0.5),(1,0,1)], 4)\n"
        "_b = bezier([(0,0,0),(0.5,1,0),(1,0,0)], 8)\n"
        "_n = nurbs([(0,0,0),(0.3,0.8,0),(0.7,-0.4,0),(1,0,0)], degree=3, segs=8)\n"
        "_w = follow([(0,0,0),(2,0,0),(2,2,0)], 1.0)\n"
        "assert _w[2] > 3.99 and _w[2] < 4.01\n"
        "el = ellipsoid(1.0, 0.5, 0.25)\n"
        "cap = capsule(0.25, 1.0, at=(3, 0, 0))\n"
        "h1 = hull(box(1, 1, 1), box(0.5, 0.5, 0.5, at=(1.5, 0, 0)))\n"
        "h2 = hull(box(0.5, 0.5, 0.5, at=(1.5, 0, 0)), box(1, 1, 1))\n"
        "assert abs(volume(h1) - volume(h2)) < 1e-6\n"
        "_pts = scatter(box(2, 2, 2), 10, seed=7)\n"
        "assert len(_pts) == 10\n"
        "_a = box(1, 1, 1)\n"
        "_b2 = box(1, 1, 1, at=(3, 0, 0))\n"
        "assert slide_clear(_a, _b2, dir=\"x\", dist=1.0) > 0.9\n"
        "assert slide_clear(_a, _b2, dir=\"x\", dist=2.5) == 0.0\n"
        "assert swing_clear(box(0.4, 0.4, 0.4, at=(2, 0, 0)), box(0.4, 0.4, 0.4, at=(0, 0, 0)), origin=(0,0,0), axis=\"z\", deg=90) > 1.0\n"
        "_ov1 = box(2, 2, 2)\n"
        "_ov2 = box(2, 2, 2, at=(0.5, 0.5, 0.5))\n"
        "_ov3 = box(1, 1, 1)\n"
        "assert clearance(_ov1, _ov2) < 0.0\n"
        "assert clearance(_ov1, _ov3) < 0.0\n"
        "_plate = box(4, 4, 1) | cut(cyl(0.5, 2))\n"
        "_pin = cyl(0.495, 2)\n"
        "assert clearance(_plate, _pin) > 0.004\n"
        "row = [box(0.2, 0.2, 0.2, at=(i, 0, 0)) for i, j in zip(range(3), range(3))]\n"
        "def _yzring(x, r) = [(x, r * cos(k * pi / 6), r * sin(k * pi / 6)) for k in range(12)]\n"
        "loft3d = loft([_yzring(-1.0, 0.4), _yzring(0.0, 0.6), _yzring(1.0, 0.3)])\n"
        "assert volume(loft3d) > 0.5\n"
        "remesh_sub = join(sphere(0.35), sphere(0.25, at=(0.35, 0, 0)), sphere(0.18, at=(0.15, 0.3, 0))) | remesh(0.045) | subsurf(1)\n"
        "mir_ov = tube([(0, -0.05, 0), (0.3, 0.2, 0.2), (0.5, 0.25, 0.0)], 0.08, segs=12) | mirror(y)\n"
        "list_mat = [box(0.3, 0.3, 0.3, at=(i * 0.6, 0, 0)) for i in range(3)] | mat(\"steel\")\n"
        "hc = box(2, 2, 2) | cut(box(1.6, 1.6, 3)) | cut(box(3, 1.6, 1.6)) | cut(box(1.6, 3, 1.6))\n"
        "assert abs(volume(hc) - 0.832) < 1e-4\n"
        "ground(color=(0.5, 0.5, 0.5), shader=\"checker\")\n"
        "clips(\"idle\", \"walk\")\n";
    bobc_doc_set_source(doc, w3_src, strlen(w3_src));
    assert(bobc_doc_eval(doc, NULL, NULL) == BOBC_OK);
    assert(bobc_scene_part_count(bobc_doc_scene(doc)) >= 12);
    for (size_t i = 0; i < bobc_scene_part_count(bobc_doc_scene(doc)); ++i) {
        bobc_part_report_t r;
        assert(bobc_scene_part_report(bobc_doc_scene(doc), i, &r) == BOBC_OK);
        assert(r.watertight);
    }

    bobc_doc_destroy(doc);
    bobc_ctx_destroy(ctx);
}

static void test_wave12_beyond_blender(void) {
    printf("[test] Wave 12 Beyond-Blender ops (voronoi_fracture, wireframe_solid, array_curve, screw, tree, stairs, window/door, FBX, GLB tex)...\n");
    bobc_ctx_t *ctx = bobc_ctx_create(NULL, NULL);
    bobc_doc_t *doc = bobc_doc_create(ctx);

    const char *src =
        "sh = box(1, 1, 1, at=(0, 0, 1.5)) | mat(\"marble\") | voronoi_fracture(cells=8, seed=7, gap=0.005)\n"
        "drop(sh, bounce=0.3)\n"
        "wf = icosphere(1.0, subdiv=1, at=(3, 0, 1)) | wireframe_solid(r=0.03, segs=6)\n"
        "_p = bezier([(0,3,0),(1,3,2),(2,3,0)], 12)\n"
        "ac = sphere(0.1, segs=8, rings=6) | array_curve(_p, count=6, align=true, scale_end=0.5)\n"
        "sc = screw([(0.3,-0.08),(0.5,-0.04),(0.5,0.04),(0.3,0.08)], turns=2, pitch=0.4, segs=16, at=(-3,0,0))\n"
        "tr = tree(height=3.5, seed=5, depth=3, split=true, at=(-3,3,0))\n"
        "st1 = stairs(1.0, 2.5, 10, style=\"straight\", rail=true, at=(0,-4,0))\n"
        "st2 = stairs(0.9, 2.5, 10, style=\"spiral\", rail=true, at=(3,-4,0))\n"
        "st3 = stairs(0.9, 2.5, 10, style=\"L\", rail=true, at=(-3,-4,0))\n"
        "wn = window_frame(1.2, 1.5, 0.14, mullions_x=2, mullions_y=2, split=true, at=(0,5,0.8))\n"
        "dr = door_frame(0.95, 2.1, 0.14, open_deg=30, panels=2, split=true, at=(2.5,5,0))\n";
    bobc_doc_set_source(doc, src, strlen(src));
    assert(bobc_doc_eval(doc, NULL, NULL) == BOBC_OK);
    const bobc_scene_t *scene = bobc_doc_scene(doc);
    assert(bobc_scene_part_count(scene) >= 18);
    for (size_t i = 0; i < bobc_scene_part_count(scene); ++i) {
        bobc_part_report_t r;
        assert(bobc_scene_part_report(scene, i, &r) == BOBC_OK);
        assert(r.watertight);
        assert(r.volume > 0.0);
    }

    /* Autodesk FBX 7.4 ASCII export check */
    mem_sink_t fbx = {0};
    bobc_writer_t fw = { &fbx, mem_write_fn, 0, 0 };
    bobc_export_opts_t eo = bobc_export_opts_default();
    eo.format = BOBC_FMT_FBX;
    eo.scene_all = true;
    assert(bobc_scene_export(ctx, scene, &eo, &fw) == BOBC_OK);
    uint8_t nul = 0;
    assert(mem_write_fn(&fbx, &nul, 1) == BOBC_OK);
    assert(fbx.len > 1000);
    assert(strstr((const char *)fbx.buf, "FBXVersion: 7400") != NULL);
    assert(strstr((const char *)fbx.buf, "PolygonVertexIndex:") != NULL);
    assert(strstr((const char *)fbx.buf, "Connections:") != NULL);
    free(fbx.buf);

    /* GLB embedded PNG texture & material import round-trip */
    uint8_t px[4 * 4 * 4];
    for (int i = 0; i < 16; ++i) { px[i*4+0] = 220; px[i*4+1] = 60; px[i*4+2] = 40; px[i*4+3] = 255; }
    mem_sink_t png = {0};
    bobc_writer_t pw = { &png, mem_write_fn, 0, 0 };
    assert(bobc_encode_png_rgba8(ctx, px, 4, 4, &pw) == BOBC_OK);
    bobc_texture_t *tx = bobc_texture_decode_bytes(ctx, png.buf, png.len);
    free(png.buf);
    assert(tx != NULL && tx->width == 4 && tx->height == 4);

    bobc_mesh_t *bm = bobc_prim_box(ctx, 1.0, 1.0, 1.0);
    bm->mat.tex = tx;
    bm->mat.metallic = 0.75f;
    bm->mat.roughness = 0.25f;
    bobc_scene_t *tsc = bobc_scene_new(ctx, 1);
    bobc_scene_set_part(tsc, "texbox", bm, 0.0);
    bobc_mesh_release(bm);

    mem_sink_t glb = {0};
    bobc_writer_t gw = { &glb, mem_write_fn, 0, 0 };
    eo.format = BOBC_FMT_GLB;
    eo.scene_all = true;
    assert(bobc_scene_export(ctx, tsc, &eo, &gw) == BOBC_OK);
    bobc_scene_destroy(tsc);

    bobc_mesh_t *reloaded = NULL;
    assert(bobc_import_mesh_bytes(ctx, glb.buf, glb.len, BOBC_FMT_GLB, &reloaded) == BOBC_OK);
    free(glb.buf);
    assert(reloaded != NULL && reloaded->tri_count == 12);
    assert(reloaded->mat.tex != NULL && reloaded->mat.tex->width == 4 && reloaded->mat.tex->height == 4);
    assert(fabs(reloaded->mat.metallic - 0.75f) < 0.02f);
    bobc_mesh_release(reloaded);

    bobc_doc_destroy(doc);
    bobc_ctx_destroy(ctx);
}

static void test_lod_hierarchy_and_diagnostics(void) {
    printf("[test] safe decimation, diagnostic passes & glTF 2.0 hierarchy round-trip...\n");
    bobc_ctx_t *ctx = bobc_ctx_create(NULL, NULL);
    assert(ctx != NULL);

    /* 1. Safe decimation preserves multi-component & thin-plate parts */
    const char *src =
        "chassis = box(1.2, 2.2, 0.5) | move(0, 0, 0.7) | pivot(0, 0, 0)\n"
        "roof = box(1.4, 1.3, 0.12) | move(0, -0.5, 2.35) | parent(\"chassis\")\n"
        "steer_fl = anchor(at=(-0.75, 0.9, 0.42), parent=\"chassis\")\n"
        "wheel_fl = cylinder(0.42, 0.24, 24) | rot(0, 90, 0) | move(-0.75, 0.9, 0.42) | pivot(-0.75, 0.9, 0.42) | parent(\"steer_fl\")\n"
        "wheel_rl = cylinder(0.68, 0.36, 24) | rot(0, 90, 0) | move(-0.82, -0.75, 0.68) | pivot(-0.82, -0.75, 0.68) | parent(\"chassis\")\n";

    bobc_doc_t *doc = bobc_doc_create(ctx);
    bobc_eval_opts_t ev = bobc_eval_opts_default();
    assert(bobc_doc_set_source(doc, src, strlen(src)) == BOBC_OK);
    assert(bobc_doc_eval(doc, &ev, NULL) == BOBC_OK);
    const bobc_scene_t *scene = bobc_doc_scene(doc);
    assert(scene != NULL && bobc_scene_part_count(scene) == 5);

    /* Verify decimation never collapses the thin roof plate */
    bobc_mesh_t *dec_roof = bobc_op_decimate(ctx, scene->parts[1].mesh, 0.25, 0);
    assert(dec_roof != NULL && dec_roof->tri_count >= 12);
    bobc_mesh_update_bbox(dec_roof);
    assert((dec_roof->bbox_max[2] - dec_roof->bbox_min[2]) >= 0.08);
    bobc_mesh_release(dec_roof);

    /* 2. Export hierarchical GLB and verify JSON structure + world-space import round-trip */
    mem_sink_t glb = {0};
    bobc_writer_t gw = { &glb, mem_write_fn, 0, 0 };
    bobc_export_opts_t eo = bobc_export_opts_default();
    eo.format = BOBC_FMT_GLB;
    eo.scene_all = true;
    assert(bobc_scene_export(ctx, scene, &eo, &gw) == BOBC_OK);
    assert(glb.len > 200);
    /* Verify glTF JSON contains children hierarchy and anchor node */
    uint32_t jlen = bobc_read_le32(glb.buf + 12);
    char *jcopy = (char *)malloc((size_t)jlen + 1);
    assert(jcopy != NULL);
    memcpy(jcopy, glb.buf + 20, jlen);
    jcopy[jlen] = '\0';
    assert(strstr(jcopy, "\"steer_fl\"") != NULL);
    assert(strstr(jcopy, "\"children\":[") != NULL);
    assert(strstr(jcopy, "\"translation\":[") != NULL);
    free(jcopy);

    /* Round-trip import applies node hierarchy transforms so world bbox matches original */
    bobc_mesh_t *reloaded = NULL;
    assert(bobc_import_mesh_bytes(ctx, glb.buf, glb.len, BOBC_FMT_GLB, &reloaded) == BOBC_OK);
    free(glb.buf);
    assert(reloaded != NULL && reloaded->tri_count > 100);
    bobc_mesh_update_bbox(reloaded);
    /* Rear wheel bottom touches z=0, roof top reaches z=2.41, rear wheel x goes to -1.0 */
    assert(fabs(reloaded->bbox_min[2] - 0.0) < 0.01);
    assert(fabs(reloaded->bbox_max[2] - 2.41) < 0.01);
    assert(fabs(reloaded->bbox_min[0] - (-1.0)) < 0.01);
    bobc_mesh_release(reloaded);

    /* 3. Diagnostic render modes (MASK, NORMAL, DEPTH) */
    uint8_t *img = (uint8_t *)calloc(64 * 48 * 4, 1);
    assert(img != NULL);
    bobc_render_mode_t dmodes[3] = { BOBC_RENDER_MASK, BOBC_RENDER_NORMAL, BOBC_RENDER_DEPTH };
    for (int mi = 0; mi < 3; ++mi) {
        bobc_render_opts_t ro = bobc_render_opts_default();
        ro.width = 64; ro.height = 48;
        ro.mode = dmodes[mi];
        ro.view = BOBC_VIEW_ISO;
        assert(bobc_render_rgba8(ctx, scene, &ro, NULL, img) == BOBC_OK);
        uint32_t non_bg = 0;
        for (int p = 0; p < 64 * 48; ++p) {
            if (img[p*4+0] != img[0] || img[p*4+1] != img[1] || img[p*4+2] != img[2]) non_bg++;
        }
        assert(non_bg > 50);
    }
    free(img);

    bobc_doc_destroy(doc);
    bobc_ctx_destroy(ctx);
}

static void test_phase2_concave_crease_and_baking(void) {
    printf("[test] Phase 2: concave polygon(), crease-angle split normals & procedural GLB texture/normal baking...\n");
    bobc_ctx_t *ctx = bobc_ctx_create(NULL, NULL);
    assert(ctx != NULL);

    /* 1. Concave C-arch polygon() extrusion (must NOT fall back to hexagon, must be WT=ok with exact hollow cavity) */
    const char *src =
        "arch = polygon(["
        "(-0.78, 0.22), (-0.56, 0.60), (-0.14, 0.78), (0.14, 0.78), (0.56, 0.60), (0.78, 0.22),"
        "(0.84, 0.24), (0.61, 0.64), (0.15, 0.84), (-0.15, 0.84), (-0.61, 0.64), (-0.84, 0.24)"
        "], h=0.50, plane=\"yz\") | smooth(38)\n"
        "cyl = cylinder(0.5, 1.0, 24) | smooth(38) | mat(color=(0.35,0.22,0.12), color2=(0.65,0.45,0.25), shader=\"wood\", scale=6, bump=0.04)\n";

    bobc_doc_t *doc = bobc_doc_create(ctx);
    bobc_eval_opts_t ev = bobc_eval_opts_default();
    assert(bobc_doc_set_source(doc, src, strlen(src)) == BOBC_OK);
    assert(bobc_doc_eval(doc, &ev, NULL) == BOBC_OK);
    const bobc_scene_t *scene = bobc_doc_scene(doc);
    assert(scene != NULL && bobc_scene_part_count(scene) == 2);

    bobc_part_report_t ra;
    assert(bobc_scene_part_report(scene, 0, &ra) == BOBC_OK);
    assert(ra.watertight);
    /* Concave C-arch strip area ~ 2.0 * 0.06 = 0.12 m^2 -> volume * 0.50m ~ 0.05..0.08 m^3 (a solid filled arch would be > 0.45!) */
    assert(ra.volume > 0.03 && ra.volume < 0.12);
    assert(fabs((ra.bbox_max[0] - ra.bbox_min[0]) - 0.50) < 0.01);

    /* 2. True crease-angle split normals on cylinder: cap normals stay strictly vertical (|nz| > 0.999) */
    const bobc_mesh_t *cm = scene->parts[1].mesh;
    bobc_v3 *cn = bobc_mesh_compute_corner_normals(ctx, cm, false);
    assert(cn != NULL);
    uint32_t flat_caps = 0, smooth_sides = 0;
    for (uint32_t t = 0; t < cm->tri_count; ++t) {
        bobc_v3 p0 = { cm->vx[cm->i0[t]], cm->vy[cm->i0[t]], cm->vz[cm->i0[t]] };
        bobc_v3 p1 = { cm->vx[cm->i1[t]], cm->vy[cm->i1[t]], cm->vz[cm->i1[t]] };
        bobc_v3 p2 = { cm->vx[cm->i2[t]], cm->vy[cm->i2[t]], cm->vz[cm->i2[t]] };
        bobc_v3 fn = v3_norm(v3_cross(v3_sub(p1, p0), v3_sub(p2, p0)));
        if (fabs(fn.z) > 0.99) {
            /* Every corner of a cap triangle must keep |nz| > 0.999 (zero bleed from 90-deg barrel!) */
            for (int k = 0; k < 3; ++k) assert(fabs(cn[(size_t)t * 3u + k].z) > 0.999);
            flat_caps++;
        } else {
            /* Barrel triangles must stay strictly horizontal (|nz| < 0.01) while smoothly varying around circumference */
            for (int k = 0; k < 3; ++k) assert(fabs(cn[(size_t)t * 3u + k].z) < 0.01);
            smooth_sides++;
        }
    }
    assert(flat_caps > 10 && smooth_sides > 20);
    bobc_free(ctx, cn, (size_t)cm->tri_count * 3u * sizeof(bobc_v3));

    /* 3. Procedural shader + bump GLB baking: emits BOTH baseColorTexture & normalTexture PNGs */
    mem_sink_t glb = {0};
    bobc_writer_t gw = { &glb, mem_write_fn, 0, 0 };
    bobc_export_opts_t eo = bobc_export_opts_default();
    eo.format = BOBC_FMT_GLB;
    eo.scene_all = true;
    assert(bobc_scene_export(ctx, scene, &eo, &gw) == BOBC_OK);
    uint32_t jlen = bobc_read_le32(glb.buf + 12);
    char *jcopy = (char *)malloc((size_t)jlen + 1);
    assert(jcopy != NULL);
    memcpy(jcopy, glb.buf + 20, jlen);
    jcopy[jlen] = '\0';
    assert(strstr(jcopy, "\"baseColorTexture\"") != NULL);
    assert(strstr(jcopy, "\"normalTexture\"") != NULL);
    assert(strstr(jcopy, "\"image/png\"") != NULL);
    free(jcopy);
    free(glb.buf);

    bobc_doc_destroy(doc);
    bobc_ctx_destroy(ctx);
}

static void test_phase3_animations_and_qem_lod(void) {
    printf("[test] Phase 3 glTF 2.0 animations[] export & watertight QEM edge-collapse LOD...\n");
    bobc_ctx_t *ctx = bobc_ctx_create(NULL, NULL);
    assert(ctx != NULL);

    /* 1. glTF 2.0 keyframe animations[] export with auto-subdivided 360-deg spin + translation */
    const char *src =
        "base = box(0.6, 0.6, 0.2) | move(0, 0, 0.1) | pivot(0, 0, 0)\n"
        "hub = anchor(at=(0, 0, 0.2), parent=\"base\")\n"
        "rotor = cylinder(0.25, 0.12, 24) | move(0, 0, 0.26) | pivot(0, 0, 0.2) | parent(\"hub\") | smooth(38)\n"
        "slider = box(0.08, 0.08, 0.08) | move(0.15, 0, 0.34) | pivot(0, 0, 0.2) | parent(\"rotor\")\n"
        "anim_track(\"hub\", clip=\"spin_cycle\", rot=[(0.0, (0, 0, 0)), (2.0, (0, 0, 360))])\n"
        "anim_track(\"slider\", clip=\"spin_cycle\", pos=[(0.0, (0, 0, 0)), (1.0, (0.05, 0, 0)), (2.0, (0, 0, 0))])\n";

    bobc_doc_t *doc = bobc_doc_create(ctx);
    bobc_eval_opts_t ev = bobc_eval_opts_default();
    assert(bobc_doc_set_source(doc, src, strlen(src)) == BOBC_OK);
    assert(bobc_doc_eval(doc, &ev, NULL) == BOBC_OK);
    const bobc_scene_t *scene = bobc_doc_scene(doc);
    assert(scene != NULL && scene->anim_track_count == 2u);

    mem_sink_t glb = {0};
    bobc_writer_t gw = { &glb, mem_write_fn, 0, 0 };
    bobc_export_opts_t eo = bobc_export_opts_default();
    eo.format = BOBC_FMT_GLB;
    eo.scene_all = true;
    assert(bobc_scene_export(ctx, scene, &eo, &gw) == BOBC_OK);
    uint32_t jlen = bobc_read_le32(glb.buf + 12);
    char *jcopy = (char *)malloc((size_t)jlen + 1);
    assert(jcopy != NULL);
    memcpy(jcopy, glb.buf + 20, jlen);
    jcopy[jlen] = '\0';
    assert(strstr(jcopy, "\"animations\":[") != NULL);
    assert(strstr(jcopy, "\"name\":\"spin_cycle\"") != NULL);
    assert(strstr(jcopy, "\"path\":\"rotation\"") != NULL);
    assert(strstr(jcopy, "\"path\":\"translation\"") != NULL);
    /* Auto-subdivided 360-deg rotation (5 intervals = 72 deg/step) emits 6 keyframes */
    assert(strstr(jcopy, "\"count\":6,\"type\":\"VEC4\"") != NULL);
    free(jcopy);
    free(glb.buf);

    /* 2. Watertight QEM edge-collapse decimation on a smooth curved sphere (exact WT=ok & bbox preservation) */
    bobc_mesh_t *sp = bobc_prim_sphere(ctx, 0.5, 28, 16);
    assert(sp != NULL && sp->tri_count > 400u);
    bobc_mesh_t *qem50 = bobc_op_decimate(ctx, sp, 0.5, 0u);
    bobc_mesh_t *qem25 = bobc_op_decimate(ctx, sp, 0.25, 0u);
    assert(qem50 != NULL && qem25 != NULL);
    assert(qem50->tri_count < sp->tri_count && qem50->tri_count >= 100u);
    assert(qem25->tri_count < qem50->tri_count && qem25->tri_count >= 50u);
    bobc_closed_result_t c50 = bobc_kernel_check_closed(ctx, qem50->i0, qem50->i1, qem50->i2, qem50->tri_count, qem50->vert_count);
    bobc_closed_result_t c25 = bobc_kernel_check_closed(ctx, qem25->i0, qem25->i1, qem25->i2, qem25->tri_count, qem25->vert_count);
    assert(c50.closed && c50.boundary_edges == 0 && c50.non_manifold_edges == 0);
    assert(c25.closed && c25.boundary_edges == 0 && c25.non_manifold_edges == 0);
    bobc_mesh_update_bbox(sp);
    bobc_mesh_update_bbox(qem25);
    for (int k = 0; k < 3; ++k) {
        assert(fabs(qem25->bbox_min[k] - sp->bbox_min[k]) < 0.01);
        assert(fabs(qem25->bbox_max[k] - sp->bbox_max[k]) < 0.01);
    }
    bobc_mesh_release(qem25);
    bobc_mesh_release(qem50);
    bobc_mesh_release(sp);

    bobc_doc_destroy(doc);
    bobc_ctx_destroy(ctx);
}

static void test_phase4_khr_extensions_and_uvs(void) {
    printf("[test] Phase 4 glTF KHR_materials_clearcoat/transmission/ior & multi-mode unwrap + QEM UV transfer...\n");
    bobc_ctx_t *ctx = bobc_ctx_create(NULL, NULL);
    assert(ctx != NULL);

    const char *src =
        "paint = cylinder(0.4, 1.0, 24) | unwrap(\"cyl\", axis=\"z\", scale=2.0) | smooth(38) | mat(color=(0.08, 0.42, 0.14), metallic=0.2, roughness=0.22, clearcoat=0.90)\n"
        "glass = sphere(0.35, 24, 12) | move(1.2, 0, 0) | unwrap(\"sphere\") | mat(color=(0.82, 0.90, 0.92), transmission=0.85, ior=1.52, roughness=0.05)\n";

    bobc_doc_t *doc = bobc_doc_create(ctx);
    bobc_eval_opts_t ev = bobc_eval_opts_default();
    assert(bobc_doc_set_source(doc, src, strlen(src)) == BOBC_OK);
    assert(bobc_doc_eval(doc, &ev, NULL) == BOBC_OK);
    const bobc_scene_t *scene = bobc_doc_scene(doc);
    assert(scene != NULL && bobc_scene_part_count(scene) == 2);

    /* Verify UV bounds & QEM UV transfer */
    const bobc_mesh_t *pm = scene->parts[0].mesh;
    assert(pm->has_uvs && pm->uv_u && pm->uv_v);
    bobc_mesh_t *qem_uv = bobc_op_decimate(ctx, pm, 0.5, 0u);
    assert(qem_uv != NULL && qem_uv->has_uvs && qem_uv->uv_u && qem_uv->uv_v);
    float umin = 1e9f, umax = -1e9f;
    for (uint32_t v = 0; v < qem_uv->vert_count; ++v) {
        if (qem_uv->uv_u[v] < umin) umin = qem_uv->uv_u[v];
        if (qem_uv->uv_u[v] > umax) umax = qem_uv->uv_u[v];
    }
    assert(umax - umin > 1.2f); /* scale=2.0 cylindrical unwrap preserved across QEM! */
    bobc_mesh_release(qem_uv);

    /* Verify glTF 2.0 KHR material extensions + extensionsUsed */
    mem_sink_t glb = {0};
    bobc_writer_t gw = { &glb, mem_write_fn, 0, 0 };
    bobc_export_opts_t eo = bobc_export_opts_default();
    eo.format = BOBC_FMT_GLB;
    eo.scene_all = true;
    assert(bobc_scene_export(ctx, scene, &eo, &gw) == BOBC_OK);
    uint32_t jlen = bobc_read_le32(glb.buf + 12);
    char *jcopy = (char *)malloc((size_t)jlen + 1);
    assert(jcopy != NULL);
    memcpy(jcopy, glb.buf + 20, jlen);
    jcopy[jlen] = '\0';
    assert(strstr(jcopy, "\"extensionsUsed\":[\"KHR_materials_clearcoat\",\"KHR_materials_transmission\",\"KHR_materials_ior\"]") != NULL);
    assert(strstr(jcopy, "\"KHR_materials_clearcoat\":{\"clearcoatFactor\":0.9") != NULL);
    assert(strstr(jcopy, "\"KHR_materials_transmission\":{\"transmissionFactor\":0.85") != NULL);
    assert(strstr(jcopy, "\"KHR_materials_ior\":{\"ior\":1.52") != NULL);
    free(jcopy);
    free(glb.buf);

    bobc_doc_destroy(doc);
    bobc_ctx_destroy(ctx);
}

static void test_phase6_aniso_and_clear_glass(void) {
    printf("[test] Phase 6 anisotropic GGX brushed metal & crystal-clear refractive glass PBR...\n");
    bobc_ctx_t *ctx = bobc_ctx_create(NULL, NULL);
    assert(ctx != NULL);

    /* Bright red dial directly behind a clear ior=1.77 sapphire crystal + brushed anisotropic steel bezel */
    const char *src =
        "light(\"area\", at=(1.0, 1.0, 2.0), look=(0, 0, 0), color=(1, 1, 1), power=24, size=1.0)\n"
        "dial = cylinder(0.45, 0.04, 32) | move(0, 0, 0.02) | mat(color=(0.85, 0.06, 0.06), metallic=0.1, roughness=0.35)\n"
        "bezel = torus(0.48, 0.06, 32, 12) | move(0, 0, 0.08) | smooth(40) | mat(color=(0.82, 0.84, 0.87), metallic=0.95, roughness=0.22, aniso=0.80)\n"
        "crystal = cylinder(0.45, 0.02, 32) | move(0, 0, 0.10) | smooth(40) | mat(color=(0.98, 0.99, 1.0), transmission=0.95, ior=1.77, roughness=0.015)\n";

    bobc_doc_t *doc = bobc_doc_create(ctx);
    bobc_eval_opts_t ev = bobc_eval_opts_default();
    assert(bobc_doc_set_source(doc, src, strlen(src)) == BOBC_OK);
    assert(bobc_doc_eval(doc, &ev, NULL) == BOBC_OK);
    const bobc_scene_t *scene = bobc_doc_scene(doc);
    assert(scene != NULL && bobc_scene_part_count(scene) == 3);
    assert(fabsf(scene->parts[1].mesh->mat.aniso - 0.80f) < 1e-4f);

    bobc_render_opts_t ro = bobc_render_opts_default();
    ro.mode = BOBC_RENDER_PATHTRACE;
    ro.width = 48;
    ro.height = 48;
    ro.spp = 8;
    ro.camera_override.valid = true;
    ro.camera_override.fov_deg = 40.0;
    ro.camera_override.up[0] = 0.0; ro.camera_override.up[1] = 0.0; ro.camera_override.up[2] = 1.0;
    ro.camera_override.eye[0] = 0.0; ro.camera_override.eye[1] = 0.05; ro.camera_override.eye[2] = 1.25;
    ro.camera_override.look[0] = 0.0; ro.camera_override.look[1] = 0.0; ro.camera_override.look[2] = 0.04;
    uint8_t *rgba = (uint8_t *)calloc((size_t)ro.width * (size_t)ro.height * 4u, 1u);
    assert(rgba != NULL);
    assert(bobc_render_rgba8(ctx, scene, &ro, NULL, rgba) == BOBC_OK);
    /* Center pixel looks straight through the sapphire crystal onto the red dial: must be distinctly red, not milky gray! */
    size_t cidx = ((size_t)(ro.height / 2u) * (size_t)ro.width + (size_t)(ro.width / 2u)) * 4u;
    uint8_t cr = rgba[cidx + 0];
    uint8_t cg = rgba[cidx + 1];
    uint8_t cb = rgba[cidx + 2];
    assert(cr > 90 && cr > (uint8_t)(cb + 45) && cr > (uint8_t)(cg + 45));
    free(rgba);

    bobc_doc_destroy(doc);
    bobc_ctx_destroy(ctx);
}

static void test_phase7_gltf_skinning_and_tangents(void) {
    printf("[test] Phase 7 glTF 2.0 skins[], JOINTS_0/WEIGHTS_0/IBM, rig_clip(), QEM skinning & TANGENT...\n");
    bobc_ctx_t *ctx = bobc_ctx_create(NULL, NULL);
    assert(ctx != NULL);

    const char *src =
        "r = skeleton(\"biped\", size=1.7)\n"
        "body = cylinder(0.14, 0.9, 24) | move(0, 0, 0.85) | smooth(40) | bind(r) | mat(color=(0.8,0.8,0.8), bump=0.03)\n"
        "helm = sphere(0.13, 24, 14) | move(0, 0, 1.60) | smooth(40) | bind(r, \"head\") | mat(color=(0.9,0.7,0.2), metallic=0.95, roughness=0.1)\n"
        "rig_clip(r, \"walk\", clip=\"walk_cycle\", duration=1.2, samples=8)\n";

    bobc_doc_t *doc = bobc_doc_create(ctx);
    bobc_eval_opts_t ev = bobc_eval_opts_default();
    assert(bobc_doc_set_source(doc, src, strlen(src)) == BOBC_OK);
    assert(bobc_doc_eval(doc, &ev, NULL) == BOBC_OK);
    const bobc_scene_t *scene = bobc_doc_scene(doc);
    assert(scene != NULL && bobc_scene_part_count(scene) == 2);
    assert(scene->parts[0].mesh->has_skin && scene->parts[1].mesh->has_skin);

    /* QEM decimation must preserve skinning & rigid single-bone binding */
    bobc_mesh_t *lod1_helm = bobc_op_decimate(ctx, scene->parts[1].mesh, 0.5, 0u);
    assert(lod1_helm != NULL && lod1_helm->has_skin && lod1_helm->bone_idx && lod1_helm->bone_weight);
    assert(lod1_helm->bone_idx[0] == 4u && fabsf(lod1_helm->bone_weight[0] - 1.0f) < 1e-4f); /* bone 4 == "head" */
    bobc_mesh_release(lod1_helm);

    /* Export GLB and verify skins[], JOINTS_0, WEIGHTS_0, TANGENT, inverseBindMatrices, and walk_cycle */
    mem_sink_t glb = {0};
    bobc_writer_t gw = { &glb, mem_write_fn, 0, 0 };
    bobc_export_opts_t eo = bobc_export_opts_default();
    eo.format = BOBC_FMT_GLB;
    eo.scene_all = true;
    assert(bobc_scene_export(ctx, scene, &eo, &gw) == BOBC_OK);
    uint32_t jlen = bobc_read_le32(glb.buf + 12);
    char *jcopy = (char *)malloc((size_t)jlen + 1);
    assert(jcopy != NULL);
    memcpy(jcopy, glb.buf + 20, jlen);
    jcopy[jlen] = '\0';
    assert(strstr(jcopy, "\"skins\":[") != NULL);
    assert(strstr(jcopy, "\"inverseBindMatrices\":") != NULL);
    assert(strstr(jcopy, "\"JOINTS_0\":") != NULL);
    assert(strstr(jcopy, "\"WEIGHTS_0\":") != NULL);
    assert(strstr(jcopy, "\"TANGENT\":") != NULL);
    assert(strstr(jcopy, "\"type\":\"MAT4\"") != NULL);
    assert(strstr(jcopy, "\"name\":\"walk_cycle\"") != NULL);
    free(jcopy);
    free(glb.buf);

    bobc_doc_destroy(doc);
    bobc_ctx_destroy(ctx);
}

static void test_phase8_orm_weathering_and_autofix(void) {
    printf("[test] Phase 8 packed glTF 2.0 ORM weathering, PNG dedup & bobc_scene_autofix()...\n");
    bobc_ctx_t *ctx = bobc_ctx_create(NULL, NULL);
    assert(ctx != NULL);

    /* Two parts with identical weathered material + floating Z=0.35 + anchor */
    const char *src =
        "piv = anchor(at=(0, 0, 0.55))\n"
        "p1 = box(0.6, 0.6, 0.4) | move(-0.5, 0, 0.55) | pivot(0, 0, 0.55) | parent(\"piv\") | mat(color=(0.8, 0.3, 0.1), metallic=0.2, roughness=0.35, wear=0.45, dirt=0.50, grime=0.35, bump=0.02)\n"
        "p2 = box(0.6, 0.6, 0.4) | move( 0.5, 0, 0.55) | pivot(0, 0, 0.55) | parent(\"piv\") | mat(color=(0.8, 0.3, 0.1), metallic=0.2, roughness=0.35, wear=0.45, dirt=0.50, grime=0.35, bump=0.02)\n";

    bobc_doc_t *doc = bobc_doc_create(ctx);
    bobc_eval_opts_t ev = bobc_eval_opts_default();
    assert(bobc_doc_set_source(doc, src, strlen(src)) == BOBC_OK);
    assert(bobc_doc_eval(doc, &ev, NULL) == BOBC_OK);
    bobc_scene_t *scene = (bobc_scene_t *)bobc_doc_scene(doc);
    assert(scene != NULL && bobc_scene_part_count(scene) == 3);
    /* Before autofix: min_z == 0.35 */
    assert(fabs(scene->parts[1].report.bbox_min[2] - 0.35) < 1e-4);

    uint32_t rep_n = 0u;
    double shift_z = 0.0;
    assert(bobc_scene_autofix(ctx, scene, 0.006, &rep_n, &shift_z) == true);
    assert(fabs(shift_z + 0.35) < 1e-4);
    assert(fabs(scene->parts[1].report.bbox_min[2]) < 1e-6);
    assert(fabs(scene->parts[2].report.bbox_min[2]) < 1e-6);
    /* Anchor pivot shifted synchronously with meshes */
    assert(fabs(scene->parts[0].mesh->custom_pivot[2] - 0.20) < 1e-4);

    /* Export GLB and verify packed ORM, occlusion, normal, TANGENT & PNG deduplication (3 unique images, not 6!) */
    mem_sink_t glb = {0};
    bobc_writer_t gw = { &glb, mem_write_fn, 0, 0 };
    bobc_export_opts_t eo = bobc_export_opts_default();
    eo.format = BOBC_FMT_GLB;
    eo.scene_all = true;
    assert(bobc_scene_export(ctx, scene, &eo, &gw) == BOBC_OK);
    uint32_t jlen = bobc_read_le32(glb.buf + 12);
    char *jcopy = (char *)malloc((size_t)jlen + 1);
    assert(jcopy != NULL);
    memcpy(jcopy, glb.buf + 20, jlen);
    jcopy[jlen] = '\0';
    assert(strstr(jcopy, "\"baseColorTexture\":") != NULL);
    assert(strstr(jcopy, "\"metallicRoughnessTexture\":{\"index\":1}") != NULL);
    assert(strstr(jcopy, "\"occlusionTexture\":{\"index\":1,\"strength\":0.85}") != NULL);
    assert(strstr(jcopy, "\"normalTexture\":{\"index\":2") != NULL);
    assert(strstr(jcopy, "\"TANGENT\":") != NULL);
    /* Exact deduplication: only 3 image entries for 2 identical weathered+bumped parts (no source:3!) */
    assert(strstr(jcopy, "\"source\":2") != NULL);
    assert(strstr(jcopy, "\"source\":3") == NULL);
    free(jcopy);
    free(glb.buf);

    bobc_doc_destroy(doc);
    bobc_ctx_destroy(ctx);
}

static void test_phase9_khr_aniso_sheen_lights_camera(void) {
    printf("[test] Phase 9 KHR_materials_anisotropy, KHR_materials_sheen, KHR_lights_punctual & cameras[]...\n");
    bobc_ctx_t *ctx = bobc_ctx_create(NULL, NULL);
    assert(ctx != NULL);

    const char *src =
        "light(\"area\", at=(2.0, 2.0, 3.0), look=(0, 0, 0.4), color=(1.0, 0.96, 0.9), power=30, size=1.5)\n"
        "camera(eye=(3.0, 3.0, 2.0), look=(0, 0, 0.4), fov=35)\n"
        "metal = cylinder(0.25, 0.5, 24) | move(-0.4, 0, 0.25) | mat(color=(0.85,0.88,0.92), metallic=0.95, roughness=0.18, aniso=0.80, clearcoat=0.3)\n"
        "cloth = sphere(0.25, 20, 12) | move(0.0, 0, 0.25) | mat(color=(0.15,0.12,0.14), roughness=0.82, sheen=0.88)\n"
        "glass = sphere(0.20, 20, 12) | move(0.4, 0, 0.20) | mat(color=(0.92,0.96,1.0), transmission=0.90, ior=1.52, roughness=0.02)\n";

    bobc_doc_t *doc = bobc_doc_create(ctx);
    bobc_eval_opts_t ev = bobc_eval_opts_default();
    assert(bobc_doc_set_source(doc, src, strlen(src)) == BOBC_OK);
    assert(bobc_doc_eval(doc, &ev, NULL) == BOBC_OK);
    const bobc_scene_t *scene = bobc_doc_scene(doc);
    assert(scene != NULL && bobc_scene_part_count(scene) == 3);

    mem_sink_t glb = {0};
    bobc_writer_t gw = { &glb, mem_write_fn, 0, 0 };
    bobc_export_opts_t eo = bobc_export_opts_default();
    eo.format = BOBC_FMT_GLB;
    eo.scene_all = true;
    assert(bobc_scene_export(ctx, scene, &eo, &gw) == BOBC_OK);
    uint32_t jlen = bobc_read_le32(glb.buf + 12);
    char *jcopy = (char *)malloc((size_t)jlen + 1);
    assert(jcopy != NULL);
    memcpy(jcopy, glb.buf + 20, jlen);
    jcopy[jlen] = '\0';
    assert(strstr(jcopy, "\"KHR_materials_anisotropy\"") != NULL);
    assert(strstr(jcopy, "\"KHR_materials_sheen\"") != NULL);
    assert(strstr(jcopy, "\"KHR_materials_clearcoat\"") != NULL);
    assert(strstr(jcopy, "\"KHR_materials_transmission\"") != NULL);
    assert(strstr(jcopy, "\"KHR_materials_ior\"") != NULL);
    assert(strstr(jcopy, "\"KHR_lights_punctual\"") != NULL);
    assert(strstr(jcopy, "\"cameras\":[") != NULL);
    assert(strstr(jcopy, "\"TANGENT\":") != NULL);
    free(jcopy);
    free(glb.buf);

    bobc_doc_destroy(doc);
    bobc_ctx_destroy(ctx);
}

static void test_phase10_emissive_strength_and_glb_roundtrip(void) {
    printf("[test] Phase 10 KHR_materials_emissive_strength & lossless GLB PBR round-trip...\n");
    bobc_ctx_t *ctx = bobc_ctx_create(NULL, NULL);
    assert(ctx != NULL);

    const char *src =
        "p = sphere(0.25, 20, 12) | move(0, 0, 0.25) | mat(color=(0.74, 0.22, 0.10), metallic=0.45, roughness=0.22, clearcoat=0.80, aniso=0.65, emission=6.5)\n";
    bobc_doc_t *doc = bobc_doc_create(ctx);
    bobc_eval_opts_t ev = bobc_eval_opts_default();
    assert(bobc_doc_set_source(doc, src, strlen(src)) == BOBC_OK);
    assert(bobc_doc_eval(doc, &ev, NULL) == BOBC_OK);
    const bobc_scene_t *scene = bobc_doc_scene(doc);
    assert(scene != NULL && bobc_scene_part_count(scene) == 1);

    mem_sink_t glb = {0};
    bobc_writer_t gw = { &glb, mem_write_fn, 0, 0 };
    bobc_export_opts_t eo = bobc_export_opts_default();
    eo.format = BOBC_FMT_GLB;
    eo.scene_all = true;
    assert(bobc_scene_export(ctx, scene, &eo, &gw) == BOBC_OK);
    uint32_t jlen = bobc_read_le32(glb.buf + 12);
    char *jcopy = (char *)malloc((size_t)jlen + 1);
    assert(jcopy != NULL);
    memcpy(jcopy, glb.buf + 20, jlen);
    jcopy[jlen] = '\0';
    assert(strstr(jcopy, "\"KHR_materials_emissive_strength\"") != NULL);
    assert(strstr(jcopy, "\"emissiveStrength\":6.5") != NULL);
    free(jcopy);

    /* Round-trip import_glb() must preserve sRGB color, metallic, roughness, clearcoat, aniso, HDR emission & UVs! */
    bobc_mesh_t *imp = NULL;
    assert(bobc_import_mesh_bytes(ctx, glb.buf, glb.len, BOBC_FMT_GLB, &imp) == BOBC_OK && imp != NULL);
    assert(imp->has_uvs);
    assert(fabsf(imp->mat.color[0] - 0.74f) < 0.01f);
    assert(fabsf(imp->mat.color[1] - 0.22f) < 0.01f);
    assert(fabsf(imp->mat.metallic - 0.45f) < 0.01f);
    assert(fabsf(imp->mat.roughness - 0.22f) < 0.01f);
    assert(fabsf(imp->mat.clearcoat - 0.80f) < 0.01f);
    assert(fabsf(imp->mat.aniso - 0.65f) < 0.01f);
    assert(fabsf(imp->mat.emission - 6.5f) < 0.05f);
    bobc_mesh_release(imp);
    free(glb.buf);

    bobc_doc_destroy(doc);
    bobc_ctx_destroy(ctx);
}

static void test_phase11_vertex_ao_color0(void) {
    printf("[test] Phase 11 BVH hemispheric bake_ao(), vcol_grad(), QEM COLOR_0 transfer & GLB round-trip...\n");
    bobc_ctx_t *ctx = bobc_ctx_create(NULL, NULL);
    assert(ctx != NULL);

    /* Concave grooved block: deep inner channel MUST darken relative to outer walls */
    const char *src =
        "_groove = box(0.24, 0.80, 0.42) | move(0, 0, 0.34)\n"
        "part = (box(0.80, 0.80, 0.50) | move(0, 0, 0.25)) - _groove | subsurf(1) | bake_ao(32, radius=0.45, strength=0.85) | mat(\"brass\")\n";
    bobc_doc_t *doc = bobc_doc_create(ctx);
    bobc_eval_opts_t ev = bobc_eval_opts_default();
    assert(bobc_doc_set_source(doc, src, strlen(src)) == BOBC_OK);
    assert(bobc_doc_eval(doc, &ev, NULL) == BOBC_OK);
    const bobc_scene_t *scene = bobc_doc_scene(doc);
    assert(scene != NULL && bobc_scene_part_count(scene) == 1);

    const bobc_mesh_t *m = scene->parts[0].mesh;
    assert(m != NULL && m->has_vcol && m->vc_r && m->vc_g && m->vc_b);
    float mn = 2.0f, mx = -1.0f;
    for (uint32_t v = 0; v < m->vert_count; ++v) {
        assert(m->vc_r[v] >= 0.05f && m->vc_r[v] <= 1.001f);
        if (m->vc_r[v] < mn) mn = m->vc_r[v];
        if (m->vc_r[v] > mx) mx = m->vc_r[v];
    }
    assert(mn < 0.72f);          /* inner groove vertices genuinely darkened by BVH rays */
    assert(mx > 0.92f);          /* outer vertices stay bright */
    assert((mx - mn) > 0.22f);   /* real crevice contrast */

    /* QEM decimation must preserve has_vcol and crevice contrast */
    bobc_mesh_t *lod = bobc_op_decimate(ctx, m, 0.5, 0);
    assert(lod != NULL && lod->has_vcol && lod->vc_r && lod->vc_g && lod->vc_b);
    float lmn = 2.0f, lmx = -1.0f;
    for (uint32_t v = 0; v < lod->vert_count; ++v) {
        if (lod->vc_r[v] < lmn) lmn = lod->vc_r[v];
        if (lod->vc_r[v] > lmx) lmx = lod->vc_r[v];
    }
    assert(lmn < 0.80f && lmx > 0.90f && (lmx - lmn) > 0.12f);
    bobc_mesh_release(lod);

    /* Composable vcol_grad multiplies onto existing AO */
    float clo[3] = { 0.5f, 0.4f, 0.3f }, chi[3] = { 1.0f, 1.0f, 1.0f };
    bobc_mesh_t *gr = bobc_op_vcol_gradient(ctx, m, 2, clo, chi, 1.0);
    assert(gr != NULL && gr->has_vcol && gr->vc_r && gr->vc_b);
    bool saw_tint = false;
    for (uint32_t v = 0; v < gr->vert_count; ++v) {
        if (gr->vc_r[v] > gr->vc_b[v] + 0.05f) { saw_tint = true; break; }
    }
    assert(saw_tint);
    bobc_mesh_release(gr);

    /* GLB export emits COLOR_0 (VEC4) and import_glb round-trips it losslessly */
    mem_sink_t glb = {0};
    bobc_writer_t gw = { &glb, mem_write_fn, 0, 0 };
    bobc_export_opts_t eo = bobc_export_opts_default();
    eo.format = BOBC_FMT_GLB;
    eo.scene_all = true;
    assert(bobc_scene_export(ctx, scene, &eo, &gw) == BOBC_OK);
    uint32_t jlen = bobc_read_le32(glb.buf + 12);
    char *jcopy = (char *)malloc((size_t)jlen + 1);
    assert(jcopy != NULL);
    memcpy(jcopy, glb.buf + 20, jlen);
    jcopy[jlen] = '\0';
    assert(strstr(jcopy, "\"COLOR_0\":") != NULL);
    free(jcopy);

    bobc_mesh_t *imp = NULL;
    assert(bobc_import_mesh_bytes(ctx, glb.buf, glb.len, BOBC_FMT_GLB, &imp) == BOBC_OK && imp != NULL);
    assert(imp->has_vcol && imp->vc_r && imp->vc_g && imp->vc_b);
    float imn = 2.0f, imx = -1.0f;
    for (uint32_t v = 0; v < imp->vert_count; ++v) {
        if (imp->vc_r[v] < imn) imn = imp->vc_r[v];
        if (imp->vc_r[v] > imx) imx = imp->vc_r[v];
    }
    assert(fabsf(imn - mn) < 0.01f && fabsf(imx - mx) < 0.01f);
    bobc_mesh_release(imp);
    free(glb.buf);

    /* Render via both Draft & Path Tracer to verify zero leaks and clean shading */
    uint8_t *rgba = (uint8_t *)calloc(64u * 64u * 4u, 1);
    assert(rgba != NULL);
    bobc_render_opts_t ro = bobc_render_opts_default();
    ro.width = 64; ro.height = 64; ro.spp = 2; ro.denoise = false;
    ro.mode = BOBC_RENDER_DRAFT;
    assert(bobc_render_rgba8(ctx, scene, &ro, NULL, rgba) == BOBC_OK);
    ro.mode = BOBC_RENDER_PATHTRACE;
    assert(bobc_render_rgba8(ctx, scene, &ro, NULL, rgba) == BOBC_OK);
    free(rgba);

    bobc_doc_destroy(doc);
    bobc_ctx_destroy(ctx);
}

static void test_phase12_volume_and_iridescence(void) {
    printf("[test] Phase 12 KHR_materials_volume (Beer-Lambert) & KHR_materials_iridescence (Airy) round-trip...\n");
    bobc_ctx_t *ctx = bobc_ctx_create(NULL, NULL);
    assert(ctx != NULL);

    const char *src =
        "gem = sphere(0.25, 24, 16) | move(0, 0, 0.25) | smooth(60) | mat("
        "color=(0.95, 0.99, 0.97), roughness=0.02, transmission=0.95, ior=1.58, "
        "thickness=0.12, atten_dist=0.18, atten_color=(0.12, 0.85, 0.48), "
        "iridescence=0.88, irid_ior=1.38, irid_thickness=420)\n";
    bobc_doc_t *doc = bobc_doc_create(ctx);
    bobc_eval_opts_t ev = bobc_eval_opts_default();
    assert(bobc_doc_set_source(doc, src, strlen(src)) == BOBC_OK);
    assert(bobc_doc_eval(doc, &ev, NULL) == BOBC_OK);
    const bobc_scene_t *scene = bobc_doc_scene(doc);
    assert(scene != NULL && bobc_scene_part_count(scene) == 1);

    mem_sink_t glb = {0};
    bobc_writer_t gw = { &glb, mem_write_fn, 0, 0 };
    bobc_export_opts_t eo = bobc_export_opts_default();
    eo.format = BOBC_FMT_GLB;
    eo.scene_all = true;
    assert(bobc_scene_export(ctx, scene, &eo, &gw) == BOBC_OK);
    uint32_t jlen = bobc_read_le32(glb.buf + 12);
    char *jcopy = (char *)malloc((size_t)jlen + 1);
    assert(jcopy != NULL);
    memcpy(jcopy, glb.buf + 20, jlen);
    jcopy[jlen] = '\0';
    assert(strstr(jcopy, "\"KHR_materials_volume\"") != NULL);
    assert(strstr(jcopy, "\"KHR_materials_iridescence\"") != NULL);
    assert(strstr(jcopy, "\"thicknessFactor\":0.12") != NULL);
    assert(strstr(jcopy, "\"attenuationDistance\":0.18") != NULL);
    assert(strstr(jcopy, "\"iridescenceFactor\":0.88") != NULL);
    assert(strstr(jcopy, "\"iridescenceThicknessMaximum\":420") != NULL);
    free(jcopy);

    /* Lossless round-trip import of KHR_materials_volume + KHR_materials_iridescence */
    bobc_mesh_t *imp = NULL;
    assert(bobc_import_mesh_bytes(ctx, glb.buf, glb.len, BOBC_FMT_GLB, &imp) == BOBC_OK && imp != NULL);
    assert(fabsf(imp->mat.thickness - 0.12f) < 0.005f);
    assert(fabsf(imp->mat.atten_dist - 0.18f) < 0.005f);
    assert(fabsf(imp->mat.atten_color[0] - 0.12f) < 0.015f);
    assert(fabsf(imp->mat.atten_color[1] - 0.85f) < 0.015f);
    assert(fabsf(imp->mat.atten_color[2] - 0.48f) < 0.015f);
    assert(fabsf(imp->mat.iridescence - 0.88f) < 0.01f);
    assert(fabsf(imp->mat.irid_ior - 1.38f) < 0.01f);
    assert(fabsf(imp->mat.irid_thickness - 420.0f) < 0.5f);
    bobc_mesh_release(imp);
    free(glb.buf);

    /* Path-trace emerald volumetric gem and verify Beer-Lambert green dominance at center pixel */
    uint8_t *rgba = (uint8_t *)calloc(64u * 64u * 4u, 1);
    assert(rgba != NULL);
    bobc_render_opts_t ro = bobc_render_opts_default();
    ro.width = 64; ro.height = 64; ro.spp = 4; ro.denoise = false;
    ro.mode = BOBC_RENDER_PATHTRACE;
    assert(bobc_render_rgba8(ctx, scene, &ro, NULL, rgba) == BOBC_OK);
    uint8_t *cp = &rgba[(32u * 64u + 32u) * 4u];
    assert(cp[1] > cp[0]); /* Emerald Beer-Lambert absorption suppresses red relative to green */
    free(rgba);

    bobc_doc_destroy(doc);
    bobc_ctx_destroy(ctx);
}

static void test_phase13_gpu_instancing(void) {
    printf("Testing Phase 13: EXT_mesh_gpu_instancing, gpu_scatter, gpu_instances, QEM LOD & PBR...\n");
    bobc_ctx_t *ctx = bobc_ctx_create(NULL, NULL);
    assert(ctx != NULL);
    bobc_doc_t *doc = bobc_doc_create(ctx);
    assert(doc != NULL);

    const char *src =
        "ground_pad = box(6.0, 6.0, 0.2) | move(0, 0, -0.1) | mat(\"grass\", color=(0.24, 0.48, 0.20), roughness=0.88)\n"
        "_tree = cone(0.32, 0.02, 1.1, segs=12) | move(0, 0, 0.55) | mat(\"pine\", color=(0.14, 0.36, 0.16), roughness=0.82)\n"
        "forest = _tree | gpu_scatter(ground_pad, n=12, seed=7, scale_min=0.8, scale_max=1.3, min_dist=0.5, exclude_r=0.9)\n"
        "_post = cyl(0.05, 0.6, segs=10) | move(0, 0, 0.3) | mat(\"wood\", color=(0.48, 0.30, 0.16), roughness=0.78)\n"
        "posts = _post | gpu_instances([(-0.8, -0.8, 0.0, 15, 1.0), (0.8, -0.8, 0.0, 45, 1.1), (0.8, 0.8, 0.0, 90, 0.9), (-0.8, 0.8, 0.0, 135, 1.05)])\n"
        "camera(at=(5.5, -5.5, 4.2), look=(0, 0, 0.4), fov=36)\n";

    assert(bobc_doc_set_source(doc, src, strlen(src)) == BOBC_OK);
    bobc_eval_opts_t ev = bobc_eval_opts_default();
    assert(bobc_doc_eval(doc, &ev, NULL) == BOBC_OK);
    const bobc_scene_t *scene = bobc_doc_scene(doc);
    assert(scene != NULL && bobc_scene_part_count(scene) == 3);

    /* Verify instance counts and QEM decimation preservation */
    size_t f_idx = 0, p_idx = 0;
    assert(bobc_scene_find_part(scene, "forest", &f_idx) == BOBC_OK);
    assert(bobc_scene_find_part(scene, "posts", &p_idx) == BOBC_OK);
    const bobc_mesh_t *fm = scene->parts[f_idx].mesh;
    const bobc_mesh_t *pm = scene->parts[p_idx].mesh;
    assert(fm != NULL && fm->instance_count == 12u && fm->instances != NULL);
    assert(pm != NULL && pm->instance_count == 4u && pm->instances != NULL);

    bobc_mesh_t *fm_lod = bobc_op_decimate(ctx, fm, 0.55, 0);
    assert(fm_lod != NULL && fm_lod->instance_count == 12u && fm_lod->instances != NULL);
    assert(fm_lod->tri_count < fm->tri_count);
    bobc_mesh_release(fm_lod);

    /* Verify EXT_mesh_gpu_instancing in GLB JSON */
    mem_sink_t glb = {0};
    bobc_writer_t gw = { &glb, mem_write_fn, 0, 0 };
    bobc_export_opts_t eo = bobc_export_opts_default();
    eo.format = BOBC_FMT_GLB;
    eo.scene_all = true;
    assert(bobc_scene_export(ctx, scene, &eo, &gw) == BOBC_OK);
    uint32_t jlen = bobc_read_le32(glb.buf + 12);
    char *jcopy = (char *)malloc((size_t)jlen + 1);
    assert(jcopy != NULL);
    memcpy(jcopy, glb.buf + 20, jlen);
    jcopy[jlen] = '\0';
    assert(strstr(jcopy, "\"EXT_mesh_gpu_instancing\"") != NULL);
    assert(strstr(jcopy, "\"TRANSLATION\":") != NULL);
    assert(strstr(jcopy, "\"ROTATION\":") != NULL);
    assert(strstr(jcopy, "\"SCALE\":") != NULL);
    free(jcopy);
    free(glb.buf);

    /* Verify Draft + PathTracer render of GPU-instanced meshes */
    uint8_t *rgba = (uint8_t *)calloc(64u * 64u * 4u, 1);
    assert(rgba != NULL);
    bobc_render_opts_t ro = bobc_render_opts_default();
    ro.width = 64; ro.height = 64; ro.spp = 2; ro.denoise = false;
    ro.mode = BOBC_RENDER_DRAFT;
    assert(bobc_render_rgba8(ctx, scene, &ro, NULL, rgba) == BOBC_OK);
    ro.mode = BOBC_RENDER_PATHTRACE;
    assert(bobc_render_rgba8(ctx, scene, &ro, NULL, rgba) == BOBC_OK);
    free(rgba);

    bobc_doc_destroy(doc);
    bobc_ctx_destroy(ctx);
}

static void test_phase14_dispersion_specular_and_instancing_roundtrip(void) {
    printf("Testing Phase 14: KHR_materials_dispersion, KHR_materials_specular & EXT_mesh_gpu_instancing round-trip...\n");
    bobc_ctx_t *ctx = bobc_ctx_create(NULL, NULL);
    assert(ctx != NULL);
    bobc_doc_t *doc = bobc_doc_create(ctx);
    assert(doc != NULL);

    /* Single instanced dispersive crystal mesh -> tests all 3 Phase 14 features + lossless GLB round-trip! */
    const char *src =
        "_prism = cone(0.22, 0.22, 0.45, segs=3) | move(0, 0, 0.225)\n"
        "  | mat(\"diamond\", color=(0.98, 0.99, 1.0), roughness=0.03, transmission=0.96, ior=2.42,"
        "        thickness=0.20, atten_dist=0.80, atten_color=(0.92, 0.96, 1.0),"
        "        dispersion=0.85, spec_factor=0.82, spec_color=(0.76, 0.88, 1.0))\n"
        "prisms = _prism | gpu_instances([(0.0, 0.0, 0.0, 30.0, 1.0), (0.8, -0.4, 0.1, 75.0, 1.15), (-0.7, 0.5, 0.0, 145.0, 0.9)])\n"
        "camera(at=(0.0, -2.4, 0.8), look=(0.0, 0.0, 0.25), fov=36)\n";

    assert(bobc_doc_set_source(doc, src, strlen(src)) == BOBC_OK);
    bobc_eval_opts_t ev = bobc_eval_opts_default();
    assert(bobc_doc_eval(doc, &ev, NULL) == BOBC_OK);
    const bobc_scene_t *scene = bobc_doc_scene(doc);
    assert(scene != NULL && bobc_scene_part_count(scene) == 1);

    mem_sink_t glb = {0};
    bobc_writer_t gw = { &glb, mem_write_fn, 0, 0 };
    bobc_export_opts_t eo = bobc_export_opts_default();
    eo.format = BOBC_FMT_GLB;
    eo.scene_all = true;
    assert(bobc_scene_export(ctx, scene, &eo, &gw) == BOBC_OK);
    uint32_t jlen = bobc_read_le32(glb.buf + 12);
    char *jcopy = (char *)malloc((size_t)jlen + 1);
    assert(jcopy != NULL);
    memcpy(jcopy, glb.buf + 20, jlen);
    jcopy[jlen] = '\0';
    assert(strstr(jcopy, "\"KHR_materials_dispersion\"") != NULL);
    assert(strstr(jcopy, "\"KHR_materials_specular\"") != NULL);
    assert(strstr(jcopy, "\"EXT_mesh_gpu_instancing\"") != NULL);
    assert(strstr(jcopy, "\"dispersion\":0.85") != NULL);
    assert(strstr(jcopy, "\"specularFactor\":0.82") != NULL);
    free(jcopy);

    /* Lossless round-trip import of dispersion, specular, AND all 3 GPU instances! */
    bobc_mesh_t *imp = NULL;
    assert(bobc_import_mesh_bytes(ctx, glb.buf, glb.len, BOBC_FMT_GLB, &imp) == BOBC_OK && imp != NULL);
    assert(fabsf(imp->mat.dispersion - 0.85f) < 0.005f);
    assert(fabsf(imp->mat.spec_factor - 0.82f) < 0.005f);
    assert(fabsf(imp->mat.spec_color[0] - 0.76f) < 0.015f);
    assert(fabsf(imp->mat.spec_color[1] - 0.88f) < 0.015f);
    assert(fabsf(imp->mat.spec_color[2] - 1.00f) < 0.015f);
    assert(imp->instance_count == 3u && imp->instances != NULL);
    assert(fabsf(imp->instances[1].pos[0] - 0.8f) < 0.002f);
    assert(fabsf(imp->instances[1].pos[1] - (-0.4f)) < 0.002f);
    assert(fabsf(imp->instances[1].pos[2] - 0.1f) < 0.002f);
    assert(fabsf(imp->instances[1].rot_deg[2] - 75.0f) < 0.25f);
    assert(fabsf(imp->instances[1].scale[0] - 1.15f) < 0.005f);
    bobc_mesh_release(imp);
    free(glb.buf);

    /* Path-trace dispersive crystal prism and verify clean execution under ASan/UBSan */
    uint8_t *rgba = (uint8_t *)calloc(64u * 64u * 4u, 1);
    assert(rgba != NULL);
    bobc_render_opts_t ro = bobc_render_opts_default();
    ro.width = 64; ro.height = 64; ro.spp = 6; ro.denoise = false;
    ro.mode = BOBC_RENDER_PATHTRACE;
    assert(bobc_render_rgba8(ctx, scene, &ro, NULL, rgba) == BOBC_OK);
    free(rgba);

    bobc_doc_destroy(doc);
    bobc_ctx_destroy(ctx);
}

static void test_phase15_morph_targets(void) {
    printf("Testing Phase 15: glTF 2.0 Morph Targets, weights animation & QEM LOD preservation...\n");
    bobc_ctx_t *ctx = bobc_ctx_create(NULL, NULL);
    assert(ctx != NULL);
    bobc_doc_t *doc = bobc_doc_create(ctx);
    assert(doc != NULL);

    const char *src =
        "_base = revolve([(0.34, 0.0), (0.30, 0.25), (0.24, 0.55), (0.21, 0.55), (0.27, 0.25), (0.31, 0.0)], segs=24)\n"
        "_open = revolve([(0.34, 0.0), (0.33, 0.25), (0.32, 0.55), (0.29, 0.55), (0.30, 0.25), (0.31, 0.0)], segs=24)\n"
        "_vec  = _base | deform(\"bend\", axis=\"z\", angle=14)\n"
        "nozzle = _base | morph_target(_open, name=\"afterburner_open\", weight=0.25)\n"
        "  | morph_target(_vec, name=\"thrust_vector_up\", weight=0.0)\n"
        "  | rot(0, 90, 0) | move(0.0, 0.0, 0.40) | smooth(40)\n"
        "  | mat(\"titanium\", color=(0.56, 0.58, 0.62), metallic=0.92, roughness=0.28)\n"
        "anim_track(\"nozzle\", clip=\"spool\", weights=[(0.0, [0.0, 0.0]), (1.0, [1.0, 0.0]), (2.0, [0.5, 0.8]), (3.0, [0.0, 0.0])])\n"
        "camera(at=(0.9, -1.3, 0.7), look=(0.25, 0.0, 0.40), fov=36)\n";

    assert(bobc_doc_set_source(doc, src, strlen(src)) == BOBC_OK);
    bobc_eval_opts_t ev = bobc_eval_opts_default();
    assert(bobc_doc_eval(doc, &ev, NULL) == BOBC_OK);
    const bobc_scene_t *scene = bobc_doc_scene(doc);
    assert(scene != NULL && bobc_scene_part_count(scene) == 1);
    const bobc_mesh_t *nm = scene->parts[0].mesh;
    assert(nm != NULL && nm->morph_count == 2u && nm->morphs != NULL);
    assert(strcmp(nm->morphs[0].name, "afterburner_open") == 0);
    assert(strcmp(nm->morphs[1].name, "thrust_vector_up") == 0);
    assert(fabsf(nm->morphs[0].default_weight - 0.25f) < 1e-4f);

    /* Export GLB and verify glTF 2.0 morph target JSON + weights animation channel */
    mem_sink_t glb = {0};
    bobc_writer_t gw = { &glb, mem_write_fn, 0, 0 };
    bobc_export_opts_t eo = bobc_export_opts_default();
    eo.format = BOBC_FMT_GLB;
    eo.scene_all = true;
    assert(bobc_scene_export(ctx, scene, &eo, &gw) == BOBC_OK);
    uint32_t jlen = bobc_read_le32(glb.buf + 12);
    char *jcopy = (char *)malloc((size_t)jlen + 1);
    assert(jcopy != NULL);
    memcpy(jcopy, glb.buf + 20, jlen);
    jcopy[jlen] = '\0';
    assert(strstr(jcopy, "\"targets\":[{\"POSITION\":") != NULL);
    assert(strstr(jcopy, "\"weights\":[0.25,0]") != NULL);
    assert(strstr(jcopy, "\"targetNames\":[\"afterburner_open\",\"thrust_vector_up\"]") != NULL);
    assert(strstr(jcopy, "\"path\":\"weights\"") != NULL);
    /* 4 keyframes * 2 morph targets = 8 SCALAR weights */
    assert(strstr(jcopy, "\"count\":8,\"type\":\"SCALAR\"") != NULL);
    free(jcopy);
    free(glb.buf);

    /* Verify QEM LOD decimation preserves both morph targets with non-zero deltas */
    bobc_mesh_t *lod = bobc_op_decimate(ctx, nm, 0.55, 0u);
    assert(lod != NULL && lod->tri_count < nm->tri_count && lod->morph_count == 2u && lod->morphs != NULL);
    assert(strcmp(lod->morphs[0].name, "afterburner_open") == 0);
    assert(strcmp(lod->morphs[1].name, "thrust_vector_up") == 0);
    double max_d = 0.0;
    for (uint32_t v = 0; v < lod->vert_count; ++v) {
        double d = fabs((double)lod->morphs[0].dx[v]) + fabs((double)lod->morphs[0].dy[v]) + fabs((double)lod->morphs[0].dz[v]);
        if (d > max_d) max_d = d;
    }
    assert(max_d > 0.01);
    bobc_mesh_release(lod);

    /* Render Draft + Path-Trace with active morph default weight under ASan/UBSan */
    uint8_t *rgba = (uint8_t *)calloc(64u * 64u * 4u, 1);
    assert(rgba != NULL);
    bobc_render_opts_t ro = bobc_render_opts_default();
    ro.width = 64; ro.height = 64; ro.spp = 4; ro.denoise = false;
    ro.mode = BOBC_RENDER_DRAFT;
    assert(bobc_render_rgba8(ctx, scene, &ro, NULL, rgba) == BOBC_OK);
    ro.mode = BOBC_RENDER_PATHTRACE;
    assert(bobc_render_rgba8(ctx, scene, &ro, NULL, rgba) == BOBC_OK);
    free(rgba);

    bobc_doc_destroy(doc);
    bobc_ctx_destroy(ctx);
}

static void test_phase16_unlit_uv_transform_and_morph_roundtrip(void) {
    printf("Testing Phase 16: KHR_materials_unlit, KHR_texture_transform & lossless morph target import_glb()...\n");
    bobc_ctx_t *ctx = bobc_ctx_create(NULL, NULL);
    assert(ctx != NULL);
    bobc_doc_t *doc = bobc_doc_create(ctx);
    assert(doc != NULL);

    /* Single morphed mesh with KHR_materials_unlit + baked wood shader + KHR_texture_transform -> tests ALL 3 round-trips! */
    const char *src =
        "_a = sphere(0.28, segs=16, rings=10) | move(0, 0, 0.35)\n"
        "_b = _a | scale(1.25, 1.25, 1.25)\n"
        "_c = _a | deform(\"twist\", axis=\"z\", angle=35)\n"
        "orb = _a | morph_target(_b, name=\"flare_expand\", weight=0.40)\n"
        "  | morph_target(_c, name=\"flare_twist\", weight=0.15)\n"
        "  | mat(\"walnut\", color=(0.35, 0.85, 1.0), unlit=true, uv_scale=(2.5, 1.75), uv_offset=(0.12, 0.25), uv_rot=30)\n"
        "camera(at=(0.9, -1.2, 0.6), look=(0, 0, 0.35), fov=36)\n";

    assert(bobc_doc_set_source(doc, src, strlen(src)) == BOBC_OK);
    bobc_eval_opts_t ev = bobc_eval_opts_default();
    assert(bobc_doc_eval(doc, &ev, NULL) == BOBC_OK);
    const bobc_scene_t *scene = bobc_doc_scene(doc);
    assert(scene != NULL && bobc_scene_part_count(scene) == 1);

    mem_sink_t glb = {0};
    bobc_writer_t gw = { &glb, mem_write_fn, 0, 0 };
    bobc_export_opts_t eo = bobc_export_opts_default();
    eo.format = BOBC_FMT_GLB;
    eo.scene_all = true;
    assert(bobc_scene_export(ctx, scene, &eo, &gw) == BOBC_OK);
    uint32_t jlen = bobc_read_le32(glb.buf + 12);
    char *jcopy = (char *)malloc((size_t)jlen + 1);
    assert(jcopy != NULL);
    memcpy(jcopy, glb.buf + 20, jlen);
    jcopy[jlen] = '\0';
    assert(strstr(jcopy, "\"KHR_materials_unlit\"") != NULL);
    assert(strstr(jcopy, "\"KHR_texture_transform\"") != NULL);
    assert(strstr(jcopy, "\"targetNames\":[\"flare_expand\",\"flare_twist\"]") != NULL);
    free(jcopy);

    /* Lossless round-trip import of unlit, UV transform, AND both morph targets! */
    bobc_mesh_t *imp = NULL;
    assert(bobc_import_mesh_bytes(ctx, glb.buf, glb.len, BOBC_FMT_GLB, &imp) == BOBC_OK && imp != NULL);
    assert(imp->mat.unlit == true);
    assert(fabsf(imp->mat.uv_scale[0] - 2.5f) < 0.005f);
    assert(fabsf(imp->mat.uv_scale[1] - 1.75f) < 0.005f);
    assert(fabsf(imp->mat.uv_offset[0] - 0.12f) < 0.005f);
    assert(fabsf(imp->mat.uv_offset[1] - 0.25f) < 0.005f);
    assert(fabsf(imp->mat.uv_rot_deg - 30.0f) < 0.25f);
    assert(imp->morph_count == 2u && imp->morphs != NULL);
    assert(strcmp(imp->morphs[0].name, "flare_expand") == 0);
    assert(strcmp(imp->morphs[1].name, "flare_twist") == 0);
    assert(fabsf(imp->morphs[0].default_weight - 0.40f) < 0.005f);
    assert(fabsf(imp->morphs[1].default_weight - 0.15f) < 0.005f);
    double max_md = 0.0;
    for (uint32_t v = 0; v < imp->vert_count; ++v) {
        double d = fabs((double)imp->morphs[0].dx[v]) + fabs((double)imp->morphs[0].dy[v]) + fabs((double)imp->morphs[0].dz[v]);
        if (d > max_md) max_md = d;
    }
    assert(max_md > 0.05);
    bobc_mesh_release(imp);
    free(glb.buf);

    /* Render unlit + morphed surface cleanly under ASan/UBSan */
    uint8_t *rgba = (uint8_t *)calloc(64u * 64u * 4u, 1);
    assert(rgba != NULL);
    bobc_render_opts_t ro = bobc_render_opts_default();
    ro.width = 64; ro.height = 64; ro.spp = 4; ro.denoise = false;
    ro.mode = BOBC_RENDER_DRAFT;
    assert(bobc_render_rgba8(ctx, scene, &ro, NULL, rgba) == BOBC_OK);
    ro.mode = BOBC_RENDER_PATHTRACE;
    assert(bobc_render_rgba8(ctx, scene, &ro, NULL, rgba) == BOBC_OK);
    free(rgba);

    bobc_doc_destroy(doc);
    bobc_ctx_destroy(ctx);
}

static void test_phase17_cubicspline_step_and_multicamera(void) {
    printf("Testing Phase 17: glTF 2.0 CUBICSPLINE & STEP interpolation + Named Multi-Camera export...\n");
    bobc_ctx_t *ctx = bobc_ctx_create(NULL, NULL);
    assert(ctx != NULL);
    bobc_doc_t *doc = bobc_doc_create(ctx);
    assert(doc != NULL);

    const char *src =
        "_base = box(0.4, 0.3, 0.08) | move(0, 0, 0.04)\n"
        "_vib  = box(0.42, 0.32, 0.09) | move(0, 0, 0.045)\n"
        "lid = _base | morph_target(_vib, name=\"resonance\", weight=0.0) | pivot(0, 0.15, 0.08) | mat(\"black_plastic\", clearcoat=1.0)\n"
        "key = box(0.03, 0.12, 0.02) | move(0, -0.20, 0.01) | pivot(0, -0.14, 0.02) | mat(color=(0.95, 0.94, 0.90))\n"
        "anim_track(\"lid\", clip=\"recital\", interp=\"cubic\", rot=[(0, (0,0,0)), (1.0, (-35,0,0)), (2.0, (-35,0,0)), (3.0, (0,0,0))], weights=[(0, [0.0]), (1.5, [0.85]), (3.0, [0.0])])\n"
        "anim_track(\"key\", clip=\"recital\", interp=\"step\", rot=[(0, (0,0,0)), (0.5, (6,0,0)), (1.0, (0,0,0))])\n"
        "camera(at=(1.2, -1.5, 0.9), look=(0, 0, 0.2), fov=38, name=\"studio_camera\")\n"
        "camera(at=(0.0, -0.9, 0.35), look=(0, -0.15, 0.05), fov=32, name=\"macro_keys\")\n"
        "add_camera(at=(0.0, 0.0, 1.8), look=(0, 0, 0.05), fov=45, name=\"overhead_plan\", ortho=true)\n";

    assert(bobc_doc_set_source(doc, src, strlen(src)) == BOBC_OK);
    bobc_eval_opts_t ev = bobc_eval_opts_default();
    assert(bobc_doc_eval(doc, &ev, NULL) == BOBC_OK);
    const bobc_scene_t *scene = bobc_doc_scene(doc);
    assert(scene != NULL && bobc_scene_part_count(scene) == 2);
    assert(scene->extra_camera_count == 3u);
    assert(scene->camera.valid);

    mem_sink_t glb = {0};
    bobc_writer_t gw = { &glb, mem_write_fn, 0, 0 };
    bobc_export_opts_t eo = bobc_export_opts_default();
    eo.format = BOBC_FMT_GLB;
    eo.scene_all = true;
    assert(bobc_scene_export(ctx, scene, &eo, &gw) == BOBC_OK);

    uint32_t jlen = bobc_read_le32(glb.buf + 12);
    char *jcopy = (char *)malloc((size_t)jlen + 1);
    assert(jcopy != NULL);
    memcpy(jcopy, glb.buf + 20, jlen);
    jcopy[jlen] = '\0';

    /* Verify CUBICSPLINE & STEP samplers and 3*N tangent-packed accessors */
    assert(strstr(jcopy, "\"interpolation\":\"CUBICSPLINE\"") != NULL);
    assert(strstr(jcopy, "\"interpolation\":\"STEP\"") != NULL);
    /* lid rot has 4 keyframes -> 3*4 = 12 VEC4 entries; lid weights has 3 keyframes * 1 morph -> 3*3 = 9 SCALAR entries */
    assert(strstr(jcopy, "\"count\":12,\"type\":\"VEC4\"") != NULL);
    assert(strstr(jcopy, "\"count\":9,\"type\":\"SCALAR\"") != NULL);
    /* Verify all 3 named cameras (2 perspective + 1 orthographic) and their camera nodes */
    assert(strstr(jcopy, "\"name\":\"studio_camera\",\"type\":\"perspective\"") != NULL);
    assert(strstr(jcopy, "\"name\":\"macro_keys\",\"type\":\"perspective\"") != NULL);
    assert(strstr(jcopy, "\"name\":\"overhead_plan\",\"type\":\"orthographic\"") != NULL);
    assert(strstr(jcopy, "\"camera\":0") != NULL);
    assert(strstr(jcopy, "\"camera\":1") != NULL);
    assert(strstr(jcopy, "\"camera\":2") != NULL);

    free(jcopy);
    free(glb.buf);
    bobc_doc_destroy(doc);
    bobc_ctx_destroy(ctx);
}

static void test_phase18_material_variants(void) {
    printf("Testing Phase 18: 15th Official glTF Extension KHR_materials_variants + QEM LOD preservation...\n");
    bobc_ctx_t *ctx = bobc_ctx_create(NULL, NULL);
    assert(ctx != NULL);
    bobc_doc_t *doc = bobc_doc_create(ctx);
    assert(doc != NULL);

    const char *src =
        "boiler = cyl(0.32, 1.2, 24, axis=\"x\") | move(0, 0, 0.55)\n"
        "  | mat(color=(0.58, 0.05, 0.08), roughness=0.14, clearcoat=0.95)\n"
        "  | mat_variant(\"Royal Crimson\", color=(0.58, 0.05, 0.08), roughness=0.14, clearcoat=0.95)\n"
        "  | mat_variant(\"Emerald Express\", color=(0.04, 0.36, 0.16), roughness=0.12, clearcoat=1.0)\n"
        "  | mat_variant(\"Midnight Iron\", \"steel\", color=(0.08, 0.09, 0.11), metallic=0.85, roughness=0.22, aniso=0.6)\n"
        "light(\"point\", at=(1.5, -1.5, 2.0), power=25)\n"
        "camera(at=(1.8, -1.8, 1.0), look=(0, 0, 0.55), fov=38, name=\"studio_camera\")\n";

    assert(bobc_doc_set_source(doc, src, strlen(src)) == BOBC_OK);
    bobc_eval_opts_t ev = bobc_eval_opts_default();
    assert(bobc_doc_eval(doc, &ev, NULL) == BOBC_OK);
    const bobc_scene_t *scene = bobc_doc_scene(doc);
    assert(scene != NULL && bobc_scene_part_count(scene) == 1);
    assert(scene->parts[0].mesh->mat_variant_count == 3u);

    /* QEM decimation must preserve all 3 material variants! */
    bobc_mesh_t *lod1 = bobc_op_decimate(ctx, scene->parts[0].mesh, 0.5, 0u);
    assert(lod1 != NULL && lod1->mat_variant_count == 3u);
    assert(strcmp(lod1->mat_variants[1].name, "Emerald Express") == 0);
    bobc_mesh_release(lod1);

    mem_sink_t glb = {0};
    bobc_writer_t gw = { &glb, mem_write_fn, 0, 0 };
    bobc_export_opts_t eo = bobc_export_opts_default();
    eo.format = BOBC_FMT_GLB;
    eo.scene_all = true;
    assert(bobc_scene_export(ctx, scene, &eo, &gw) == BOBC_OK);

    uint32_t jlen = bobc_read_le32(glb.buf + 12);
    char *jcopy = (char *)malloc((size_t)jlen + 1);
    assert(jcopy != NULL);
    memcpy(jcopy, glb.buf + 20, jlen);
    jcopy[jlen] = '\0';

    assert(strstr(jcopy, "\"KHR_materials_variants\"") != NULL);
    assert(strstr(jcopy, "\"variants\":[{\"name\":\"Royal Crimson\"},{\"name\":\"Emerald Express\"},{\"name\":\"Midnight Iron\"}]") != NULL);
    assert(strstr(jcopy, "\"mappings\":[{\"material\":1,\"variants\":[0]},{\"material\":2,\"variants\":[1]},{\"material\":3,\"variants\":[2]}]") != NULL);
    /* Verify coexistence with KHR_lights_punctual in root extensions */
    assert(strstr(jcopy, "\"KHR_lights_punctual\":{\"lights\":[") != NULL);
    /* Variant 3 has aniso -> TANGENT must be emitted on the mesh! */
    assert(strstr(jcopy, "\"TANGENT\":") != NULL);

    free(jcopy);
    free(glb.buf);
    bobc_doc_destroy(doc);
    bobc_ctx_destroy(ctx);
}

static void test_phase19_fine_pbr_variants_roundtrip_and_usd(void) {
    printf("Testing Phase 19: Fine PBR (cc_rough/sheen_color/aniso_rot), lossless KHR_materials_variants round-trip & hierarchical OpenUSD/USDZ...\n");
    bobc_ctx_t *ctx = bobc_ctx_create(NULL, NULL);
    assert(ctx != NULL);
    bobc_doc_t *doc = bobc_doc_create(ctx);
    assert(doc != NULL);

    /* 1. Single-part GLB round-trip with fine PBR + 2 KHR_materials_variants */
    const char *src_rt =
        "velvet_shell = sphere(0.35, 24, 16) | move(0, 0, 0.35)\n"
        "  | mat(color=(0.45, 0.04, 0.08), roughness=0.42, clearcoat=0.9, clearcoat_roughness=0.07,\n"
        "        sheen=0.88, sheen_color=(0.95, 0.72, 0.25), sheen_roughness=0.28, aniso=0.72, aniso_rot=45)\n"
        "  | mat_variant(\"Imperial Gold\", color=(0.82, 0.64, 0.22), metallic=0.92, roughness=0.18, clearcoat=0.5, clearcoat_roughness=0.04)\n"
        "  | mat_variant(\"Jade Lacquer\", color=(0.05, 0.42, 0.28), roughness=0.12, clearcoat=1.0, clearcoat_roughness=0.02)\n";
    assert(bobc_doc_set_source(doc, src_rt, strlen(src_rt)) == BOBC_OK);
    bobc_eval_opts_t ev = bobc_eval_opts_default();
    assert(bobc_doc_eval(doc, &ev, NULL) == BOBC_OK);
    const bobc_scene_t *scene = bobc_doc_scene(doc);
    assert(scene != NULL && bobc_scene_part_count(scene) == 1);

    mem_sink_t glb = {0};
    bobc_writer_t gw = { &glb, mem_write_fn, 0, 0 };
    bobc_export_opts_t eo = bobc_export_opts_default();
    eo.format = BOBC_FMT_GLB;
    eo.scene_all = true;
    assert(bobc_scene_export(ctx, scene, &eo, &gw) == BOBC_OK);

    /* Inspect GLB JSON for fine PBR values */
    uint32_t jlen = bobc_read_le32(glb.buf + 12);
    char *jcopy = (char *)malloc((size_t)jlen + 1);
    assert(jcopy != NULL);
    memcpy(jcopy, glb.buf + 20, jlen);
    jcopy[jlen] = '\0';
    assert(strstr(jcopy, "\"clearcoatRoughnessFactor\":0.07") != NULL);
    assert(strstr(jcopy, "\"sheenRoughnessFactor\":0.28") != NULL);
    assert(strstr(jcopy, "\"anisotropyRotation\":0.785398") != NULL);
    free(jcopy);

    /* Lossless import_glb() round-trip must recover fine PBR AND both KHR_materials_variants! */
    bobc_mesh_t *imp = NULL;
    assert(bobc_import_mesh_bytes(ctx, glb.buf, glb.len, BOBC_FMT_GLB, &imp) == BOBC_OK && imp != NULL);
    assert(fabs((double)imp->mat.clearcoat_roughness - 0.07) < 0.005);
    assert(fabs((double)imp->mat.sheen_roughness - 0.28) < 0.005);
    assert(imp->mat.has_sheen_color);
    assert(fabs((double)imp->mat.aniso_rot_deg - 45.0) < 0.25);
    assert(imp->mat_variant_count == 2u);
    assert(strcmp(imp->mat_variants[0].name, "Imperial Gold") == 0);
    assert(strcmp(imp->mat_variants[1].name, "Jade Lacquer") == 0);
    assert(imp->mat_variants[0].mat.metallic > 0.85f);
    assert(fabs((double)imp->mat_variants[0].mat.clearcoat_roughness - 0.04) < 0.005);
    assert(imp->mat_variants[1].mat.color[1] > imp->mat_variants[1].mat.color[0] * 2.0f);
    bobc_mesh_release(imp);
    free(glb.buf);

    /* 2. Full hierarchical OpenUSD (.usda) & 64-byte-aligned (.usdz) scene export */
    const char *src_usd =
        "base = box(0.8, 0.8, 0.2) | align_z0(0) | pivot(\"base\") | mat(color=(0.3, 0.12, 0.08), roughness=0.25, clearcoat=0.9, clearcoat_roughness=0.04)\n"
        "  | mat_variant(\"Vermilion\", color=(0.72, 0.08, 0.06), clearcoat=1.0, clearcoat_roughness=0.02)\n"
        "  | mat_variant(\"Obsidian\", color=(0.05, 0.05, 0.06), clearcoat=1.0, clearcoat_roughness=0.03)\n"
        "arm = cyl(0.08, 0.5, 16) | move(0, 0, 0.45) | pivot((0, 0, 0.2)) | parent(\"base\") | mat(\"brass\")\n"
        "stud = sphere(0.025, 10, 8) | mat(\"gold\") | gpu_instances([((-0.3, 0, 0.22), (0,0,0), 1.0), ((0.3, 0, 0.22), (0,0,0), 1.0)])\n"
        "anim_track(\"arm\", clip=\"sway\", rot=[(0.0, (0, 0, 0)), (1.0, (0, 25, 0)), (2.0, (0, 0, 0))])\n"
        "light(\"point\", at=(1.5, -1.5, 2.0), power=40)\n"
        "camera(at=(1.8, -1.8, 1.2), look=(0, 0, 0.35), fov=38, name=\"studio_camera\")\n"
        "add_camera(at=(0.6, -0.6, 0.5), look=(0, 0, 0.3), fov=32, name=\"macro_cam\")\n";
    assert(bobc_doc_set_source(doc, src_usd, strlen(src_usd)) == BOBC_OK);
    assert(bobc_doc_eval(doc, &ev, NULL) == BOBC_OK);
    scene = bobc_doc_scene(doc);

    mem_sink_t usda = {0};
    bobc_writer_t uw = { &usda, mem_write_fn, 0, 0 };
    eo.format = BOBC_FMT_USDA;
    assert(bobc_scene_export(ctx, scene, &eo, &uw) == BOBC_OK);
    char *ucopy = (char *)malloc(usda.len + 1);
    assert(ucopy != NULL);
    memcpy(ucopy, usda.buf, usda.len);
    ucopy[usda.len] = '\0';

    assert(strstr(ucopy, "#usda 1.0") != NULL);
    assert(strstr(ucopy, "defaultPrim = \"World\"") != NULL);
    assert(strstr(ucopy, "def Scope \"Materials\"") != NULL);
    assert(strstr(ucopy, "UsdPreviewSurface") != NULL);
    assert(strstr(ucopy, "float inputs:clearcoatRoughness = 0.04") != NULL);
    assert(strstr(ucopy, "def Xform \"base\"") != NULL);
    assert(strstr(ucopy, "def Xform \"arm\"") != NULL);
    assert(strstr(ucopy, "xformOp:orient.timeSamples") != NULL);
    assert(strstr(ucopy, "def PointInstancer \"stud_Instancer\"") != NULL);
    assert(strstr(ucopy, "def Camera \"studio_camera\"") != NULL);
    assert(strstr(ucopy, "def Camera \"macro_cam\"") != NULL);
    assert(strstr(ucopy, "def SphereLight \"light_0\"") != NULL);
    assert(strstr(ucopy, "variantSet \"livery\"") != NULL);
    assert(strstr(ucopy, "\"Vermilion\"") != NULL);
    assert(strstr(ucopy, "\"Obsidian\"") != NULL);
    free(ucopy);
    free(usda.buf);

    /* Export .usdz and verify Apple/Pixar 64-byte payload alignment! */
    mem_sink_t usdz = {0};
    bobc_writer_t zw = { &usdz, mem_write_fn, 0, 0 };
    eo.format = BOBC_FMT_USDZ;
    assert(bobc_scene_export(ctx, scene, &eo, &zw) == BOBC_OK);
    assert(usdz.len > 128u);
    assert(bobc_read_le32(usdz.buf) == 0x04034B50u); /* ZIP Local File Header */
    uint16_t z_nlen = bobc_read_le16(usdz.buf + 26);
    uint16_t z_xlen = bobc_read_le16(usdz.buf + 28);
    uint32_t data_off = 30u + (uint32_t)z_nlen + (uint32_t)z_xlen;
    assert((data_off & 63u) == 0u); /* Exact 64-byte USDZ alignment! */
    assert(memcmp(usdz.buf + data_off, "#usda 1.0", 9) == 0);
    free(usdz.buf);

    bobc_doc_destroy(doc);
    bobc_ctx_destroy(ctx);
}

static void test_phase20_diffuse_transmission_and_anim_pose(void) {
    printf("Testing Phase 20: 16th Official glTF Extension KHR_materials_diffuse_transmission + --anim-time hierarchical pose evaluator...\n");
    bobc_ctx_t *ctx = bobc_ctx_create(NULL, NULL);
    assert(ctx != NULL);
    bobc_doc_t *doc = bobc_doc_create(ctx);
    assert(doc != NULL);

    /* 1. KHR_materials_diffuse_transmission export + lossless import_glb() round-trip */
    const char *src_dt =
        "sail = box(0.8, 0.02, 1.0) | move(0, 0, 0.6)\n"
        "  | mat(color=(0.95, 0.90, 0.78), roughness=0.72, diffuse_trans=0.78, diffuse_trans_color=(1.0, 0.84, 0.52))\n";
    assert(bobc_doc_set_source(doc, src_dt, strlen(src_dt)) == BOBC_OK);
    bobc_eval_opts_t ev = bobc_eval_opts_default();
    assert(bobc_doc_eval(doc, &ev, NULL) == BOBC_OK);
    const bobc_scene_t *scene = bobc_doc_scene(doc);
    assert(scene != NULL && bobc_scene_part_count(scene) == 1);

    mem_sink_t glb = {0};
    bobc_writer_t gw = { &glb, mem_write_fn, 0, 0 };
    bobc_export_opts_t eo = bobc_export_opts_default();
    eo.format = BOBC_FMT_GLB;
    eo.scene_all = true;
    assert(bobc_scene_export(ctx, scene, &eo, &gw) == BOBC_OK);

    uint32_t jlen = bobc_read_le32(glb.buf + 12);
    char *jcopy = (char *)malloc((size_t)jlen + 1);
    assert(jcopy != NULL);
    memcpy(jcopy, glb.buf + 20, jlen);
    jcopy[jlen] = '\0';
    assert(strstr(jcopy, "\"KHR_materials_diffuse_transmission\"") != NULL);
    assert(strstr(jcopy, "\"diffuseTransmissionFactor\":0.78") != NULL);
    assert(strstr(jcopy, "\"diffuseTransmissionColorFactor\":[") != NULL);
    free(jcopy);

    bobc_mesh_t *imp = NULL;
    assert(bobc_import_mesh_bytes(ctx, glb.buf, glb.len, BOBC_FMT_GLB, &imp) == BOBC_OK && imp != NULL);
    assert(fabs((double)imp->mat.diffuse_trans - 0.78) < 0.005);
    assert(imp->mat.has_diffuse_trans_color);
    assert(imp->mat.diffuse_trans_color[0] > 0.95f && imp->mat.diffuse_trans_color[2] < 0.60f);
    bobc_mesh_release(imp);
    free(glb.buf);

    /* 2. Hierarchical bobc_scene_apply_anim_pose() with parent-child inheritance + morph deltas + GPU instances */
    const char *src_pose =
        "mast = cyl(0.04, 1.0, 12) | align_z0(0) | pivot((0, 0, 0))\n"
        "_sail_b = box(0.6, 0.04, 0.5) | move(0.3, 0, 0.6)\n"
        "_sail_m = _sail_b | move(0, 0.25, 0)\n"
        "boom_sail = _sail_b | morph_target(_sail_m, name=\"billow\", weight=0.0) | pivot((0, 0, 0.6)) | parent(\"mast\")\n"
        "mast_rivet = sphere(0.02, 8, 6) | gpu_instances([((0.4, 0.0, 0.5), (0.0, 0.0, 0.0), 1.0)]) | parent(\"mast\")\n"
        "anim_track(\"mast\", clip=\"sail_gust\", interp=\"cubic\", rot=[(0.0, (0, 0, 0)), (1.0, (0, 0, 90)), (2.0, (0, 0, 0))])\n"
        "anim_track(\"boom_sail\", clip=\"sail_gust\", interp=\"cubic\", weights=[(0.0, [0.0]), (1.0, [0.85]), (2.0, [0.0])])\n";
    assert(bobc_doc_set_source(doc, src_pose, strlen(src_pose)) == BOBC_OK);
    assert(bobc_doc_eval(doc, &ev, NULL) == BOBC_OK);
    bobc_scene_t *ms = (bobc_scene_t *)bobc_doc_scene(doc);
    assert(ms != NULL && ms->part_count == 3u);
    bobc_mesh_update_bbox(ms->parts[1].mesh);
    double rest_cx = 0.5 * (ms->parts[1].mesh->bbox_min[0] + ms->parts[1].mesh->bbox_max[0]);
    double rest_cy = 0.5 * (ms->parts[1].mesh->bbox_min[1] + ms->parts[1].mesh->bbox_max[1]);
    assert(fabs(rest_cx - 0.3) < 0.02 && fabs(rest_cy) < 0.02);

    /* Apply pose at t=1.0s: parent mast rotates +90 deg around Z ->
     *   - child boom_sail swings from (0.3, 0) to (0, 0.3)
     *   - morph delta (0, +0.25, 0) rotates ONCE to (-0.25, 0, 0) and weight becomes 0.85
     *   - GPU-instanced child mast_rivet moves from (0.4, 0, 0.5) to (0, 0.4, 0.5) with rot_z=+90 deg! */
    bobc_mesh_t **saved = bobc_scene_apply_anim_pose(ctx, ms, "sail_gust", 1.0);
    assert(saved != NULL);
    bobc_mesh_update_bbox(ms->parts[1].mesh);
    double posed_cx = 0.5 * (ms->parts[1].mesh->bbox_min[0] + ms->parts[1].mesh->bbox_max[0]);
    double posed_cy = 0.5 * (ms->parts[1].mesh->bbox_min[1] + ms->parts[1].mesh->bbox_max[1]);
    assert(fabs(posed_cx) < 0.03 && fabs(posed_cy - 0.3) < 0.03);
    assert(fabs((double)ms->parts[1].mesh->morphs[0].default_weight - 0.85) < 0.02);
    assert(fabs((double)ms->parts[1].mesh->morphs[0].dx[0] + 0.25) < 0.01);
    assert(fabs((double)ms->parts[1].mesh->morphs[0].dy[0]) < 0.01);
    assert(ms->parts[2].mesh->instance_count == 1u);
    assert(fabs((double)ms->parts[2].mesh->instances[0].pos[0]) < 0.01);
    assert(fabs((double)ms->parts[2].mesh->instances[0].pos[1] - 0.4) < 0.01);
    assert(fabs((double)ms->parts[2].mesh->instances[0].rot_deg[2] - 90.0) < 0.5);

    /* Restore pose -> exact original rest geometry, weight 0.0, and instance pos (0.4, 0, 0.5)! */
    bobc_scene_restore_anim_pose(ctx, ms, saved);
    bobc_mesh_update_bbox(ms->parts[1].mesh);
    assert(fabs(0.5 * (ms->parts[1].mesh->bbox_min[0] + ms->parts[1].mesh->bbox_max[0]) - 0.3) < 0.02);
    assert(fabs((double)ms->parts[1].mesh->morphs[0].default_weight) < 1e-5);
    assert(fabs((double)ms->parts[2].mesh->instances[0].pos[0] - 0.4) < 0.01);

    bobc_doc_destroy(doc);
    bobc_ctx_destroy(ctx);
}

static void test_phase21_mesh_quantization_and_anim_gif(void) {
    bobc_ctx_t *ctx = bobc_ctx_create(NULL, NULL);
    assert(ctx != NULL);
    bobc_doc_t *doc = bobc_doc_create(ctx);
    assert(doc != NULL);

    /* 1. KHR_mesh_quantization: smaller GLB, extensionsUsed+extensionsRequired, normalized SHORT/USHORT/BYTE, lossless import_glb() */
    const char *src_plain =
        "wing = sphere(0.5, 24, 16) | unwrap(\"sphere\") | bake_ao(samples=8, radius=0.5, strength=0.6)"
        " | mat(\"wood\", color=(0.55, 0.35, 0.18), roughness=0.4, bump=0.04)\n";
    const char *src_quant =
        "quantize(true)\n"
        "wing = sphere(0.5, 24, 16) | unwrap(\"sphere\") | bake_ao(samples=8, radius=0.5, strength=0.6)"
        " | mat(\"wood\", color=(0.55, 0.35, 0.18), roughness=0.4, bump=0.04)\n";

    bobc_eval_opts_t ev = bobc_eval_opts_default();
    ev.scene_mode = true;
    bobc_export_opts_t eo = bobc_export_opts_default();
    eo.format = BOBC_FMT_GLB;
    eo.scene_all = true;

    assert(bobc_doc_set_source(doc, src_plain, strlen(src_plain)) == BOBC_OK);
    assert(bobc_doc_eval(doc, &ev, NULL) == BOBC_OK);
    mem_sink_t glb_f32 = {0};
    bobc_writer_t wf = { &glb_f32, mem_write_fn, 0, 0 };
    assert(bobc_scene_export(ctx, bobc_doc_scene(doc), &eo, &wf) == BOBC_OK);

    assert(bobc_doc_set_source(doc, src_quant, strlen(src_quant)) == BOBC_OK);
    assert(bobc_doc_eval(doc, &ev, NULL) == BOBC_OK);
    mem_sink_t glb_q = {0};
    bobc_writer_t wq = { &glb_q, mem_write_fn, 0, 0 };
    assert(bobc_scene_export(ctx, bobc_doc_scene(doc), &eo, &wq) == BOBC_OK);

    /* Quantized GLB must be strictly smaller than float32 GLB! */
    assert(glb_q.len < glb_f32.len);

    uint32_t jlen = bobc_read_le32(glb_q.buf + 12);
    char *jcopy = (char *)malloc((size_t)jlen + 1u);
    assert(jcopy != NULL);
    memcpy(jcopy, glb_q.buf + 20, jlen);
    jcopy[jlen] = '\0';
    assert(strstr(jcopy, "\"KHR_mesh_quantization\"") != NULL);
    assert(strstr(jcopy, "\"extensionsRequired\":[\"KHR_mesh_quantization\"]") != NULL);
    assert(strstr(jcopy, "\"byteStride\":8") != NULL);
    assert(strstr(jcopy, "\"componentType\":5122,\"normalized\":true") != NULL);
    assert(strstr(jcopy, "\"componentType\":5123,\"normalized\":true") != NULL);
    assert(strstr(jcopy, "\"componentType\":5120,\"normalized\":true") != NULL);
    free(jcopy);

    /* Lossless import_glb() round-trip of quantized UV (5123) and COLOR_0 (5123) */
    bobc_mesh_t *imp = NULL;
    assert(bobc_import_mesh_bytes(ctx, glb_q.buf, glb_q.len, BOBC_FMT_GLB, &imp) == BOBC_OK && imp != NULL);
    assert(imp->tri_count > 100u && imp->has_uvs && imp->has_vcol);
    assert(imp->uv_u != NULL && imp->uv_v != NULL && imp->vc_r != NULL);
    bobc_mesh_release(imp);
    free(glb_f32.buf);
    free(glb_q.buf);

    /* 2. Clip duration + zero-FFmpeg multi-frame articulated GIF animation encoding */
    const char *src_anim =
        "arm = box(0.8, 0.1, 0.1) | move(0.4, 0, 0.5) | pivot((0, 0, 0.5)) | mat(\"gold\")\n"
        "anim_track(\"arm\", clip=\"flap\", interp=\"cubic\", rot=[(0.0, (0, 0, 0)), (0.8, (0, 35, 0)), (1.6, (0, 0, 0))])\n";
    assert(bobc_doc_set_source(doc, src_anim, strlen(src_anim)) == BOBC_OK);
    assert(bobc_doc_eval(doc, &ev, NULL) == BOBC_OK);
    bobc_scene_t *asc = (bobc_scene_t *)bobc_doc_scene(doc);
    double dur = bobc_scene_clip_duration(asc, "flap");
    assert(fabs(dur - 1.6) < 1e-5);

    uint8_t *frames[4];
    bobc_render_opts_t ro = bobc_render_opts_default();
    ro.mode = BOBC_RENDER_DRAFT;
    ro.width = 64; ro.height = 48;
    for (int fi = 0; fi < 4; ++fi) {
        frames[fi] = (uint8_t *)malloc(64u * 48u * 4u);
        assert(frames[fi] != NULL);
        bobc_mesh_t **sv = bobc_scene_apply_anim_pose(ctx, asc, "flap", dur * (double)fi / 4.0);
        assert(bobc_render_rgba8(ctx, asc, &ro, NULL, frames[fi]) == BOBC_OK);
        bobc_scene_restore_anim_pose(ctx, asc, sv);
    }
    /* Frame 0 and Frame 2 (peak flap) must visually differ! */
    assert(memcmp(frames[0], frames[2], 64u * 48u * 4u) != 0);
    mem_sink_t gif = {0};
    bobc_writer_t wgif = { &gif, mem_write_fn, 0, 0 };
    assert(bobc_encode_gif_rgba8(ctx, (const uint8_t *const *)frames, 4u, 64u, 48u, 8u, &wgif) == BOBC_OK);
    assert(gif.len > 64u && memcmp(gif.buf, "GIF89a", 6) == 0);
    for (int fi = 0; fi < 4; ++fi) free(frames[fi]);
    free(gif.buf);

    bobc_doc_destroy(doc);
    bobc_ctx_destroy(ctx);
}

static void test_phase22_xmp_usdskel_and_studio_ibl(void) {
    printf("[test] phase22 KHR_xmp_json_ld, OpenUSD UsdSkel + customLayerData & studio softbox IBL...\n");
    bobc_ctx_t *ctx = bobc_ctx_create(NULL, NULL);
    assert(ctx != NULL);
    bobc_doc_t *doc = bobc_doc_create(ctx);
    assert(doc != NULL);

    /* 1. KHR_xmp_json_ld + OpenUSD customLayerData + UsdSkel (SkelRoot/Skeleton/SkelBindingAPI/SkelAnimation) */
    const char *src_skel =
        "meta(title=\"Phase 22 Hero Rig\", creator=\"Bob-C Agent\", copyright=\"Copyright 2026 Bob-C\", description=\"Rigged USD + XMP test\", license=\"MIT\")\n"
        "quantize(true)\n"
        "r = skeleton(\"biped\", size=1.7)\n"
        "body = capsule(0.25, 0.9, segs=16, rings=8) | move(0, 0, 1.0) | bind(r) | mat(\"steel\", roughness=0.25)\n"
        "rig_clip(r, \"walk\", clip=\"walk_cycle\", duration=1.2, samples=6)\n";
    assert(bobc_doc_set_source(doc, src_skel, strlen(src_skel)) == BOBC_OK);
    bobc_eval_opts_t ev = bobc_eval_opts_default();
    assert(bobc_doc_eval(doc, &ev, NULL) == BOBC_OK);

    bobc_export_opts_t eo = bobc_export_opts_default();
    eo.format = BOBC_FMT_GLB;
    eo.scene_all = true;
    mem_sink_t glb = {0};
    bobc_writer_t wg = { &glb, mem_write_fn, 0, 0 };
    assert(bobc_scene_export(ctx, bobc_doc_scene(doc), &eo, &wg) == BOBC_OK);
    uint32_t jlen = bobc_read_le32(glb.buf + 12);
    char *jcopy = (char *)malloc((size_t)jlen + 1u);
    assert(jcopy != NULL);
    memcpy(jcopy, glb.buf + 20, jlen);
    jcopy[jlen] = '\0';
    assert(strstr(jcopy, "\"KHR_xmp_json_ld\"") != NULL);
    assert(strstr(jcopy, "\"packet\":0") != NULL);
    assert(strstr(jcopy, "\"dc:title\":\"Phase 22 Hero Rig\"") != NULL);
    assert(strstr(jcopy, "\"dc:creator\":[\"Bob-C Agent\"]") != NULL);
    assert(strstr(jcopy, "\"dc:rights\":\"Copyright 2026 Bob-C\"") != NULL);
    assert(strstr(jcopy, "\"xmpRights:UsageTerms\":\"MIT\"") != NULL);
    assert(strstr(jcopy, "\"extensionsRequired\":[\"KHR_mesh_quantization\"]") != NULL);
    free(jcopy);
    free(glb.buf);

    /* OpenUSD .usda with customLayerData + UsdSkel */
    eo.format = BOBC_FMT_USDA;
    mem_sink_t usda = {0};
    bobc_writer_t wu = { &usda, mem_write_fn, 0, 0 };
    assert(bobc_scene_export(ctx, bobc_doc_scene(doc), &eo, &wu) == BOBC_OK);
    char *ucopy = (char *)malloc(usda.len + 1u);
    assert(ucopy != NULL);
    memcpy(ucopy, usda.buf, usda.len);
    ucopy[usda.len] = '\0';
    assert(strstr(ucopy, "doc = \"Rigged USD + XMP test\"") != NULL);
    assert(strstr(ucopy, "customLayerData = {") != NULL);
    assert(strstr(ucopy, "string creator = \"Bob-C Agent\"") != NULL);
    assert(strstr(ucopy, "def SkelRoot \"Scene\"") != NULL);
    assert(strstr(ucopy, "def Skeleton \"Rig\"") != NULL);
    assert(strstr(ucopy, "SkelBindingAPI") != NULL);
    assert(strstr(ucopy, "int[] primvars:skel:jointIndices") != NULL);
    assert(strstr(ucopy, "float[] primvars:skel:jointWeights") != NULL);
    assert(strstr(ucopy, "def SkelAnimation \"Anim\"") != NULL);
    assert(strstr(ucopy, "quatf[] rotations.timeSamples") != NULL);
    free(ucopy);
    free(usda.buf);

    /* 2. world(studio=true) softbox IBL catchlight reflections on chrome sphere */
    const char *src_no_sb =
        "world(top=\"#101820\", horizon=\"#141e28\", bottom=\"#0c1218\", studio=false)\n"
        "light(\"point\", at=(3, -3, 3), power=40)\n"
        "camera(at=(0, -3.0, 0.8), look=(0, 0, 0.6), fov=35)\n"
        "orb = sphere(0.55, segs=32, rings=16) | move(0, 0, 0.6) | mat(\"chrome\", metallic=1.0, roughness=0.04)\n";
    const char *src_sb =
        "world(top=\"#101820\", horizon=\"#141e28\", bottom=\"#0c1218\", studio=true)\n"
        "light(\"point\", at=(3, -3, 3), power=40)\n"
        "camera(at=(0, -3.0, 0.8), look=(0, 0, 0.6), fov=35)\n"
        "orb = sphere(0.55, segs=32, rings=16) | move(0, 0, 0.6) | mat(\"chrome\", metallic=1.0, roughness=0.04)\n";
    bobc_render_opts_t ro = bobc_render_opts_default();
    ro.mode = BOBC_RENDER_PATHTRACE;
    ro.width = 64; ro.height = 64; ro.spp = 8; ro.ground = false;
    uint8_t *img_a = (uint8_t *)malloc(64u * 64u * 4u);
    uint8_t *img_b = (uint8_t *)malloc(64u * 64u * 4u);
    assert(img_a && img_b);
    assert(bobc_doc_set_source(doc, src_no_sb, strlen(src_no_sb)) == BOBC_OK);
    assert(bobc_doc_eval(doc, &ev, NULL) == BOBC_OK);
    assert(bobc_render_rgba8(ctx, bobc_doc_scene(doc), &ro, NULL, img_a) == BOBC_OK);
    assert(bobc_doc_set_source(doc, src_sb, strlen(src_sb)) == BOBC_OK);
    assert(bobc_doc_eval(doc, &ev, NULL) == BOBC_OK);
    assert(bobc_render_rgba8(ctx, bobc_doc_scene(doc), &ro, NULL, img_b) == BOBC_OK);
    uint64_t sum_a = 0, sum_b = 0;
    for (size_t i = 0; i < 64u * 64u; ++i) {
        sum_a += img_a[i * 4u] + img_a[i * 4u + 1u] + img_a[i * 4u + 2u];
        sum_b += img_b[i * 4u] + img_b[i * 4u + 1u] + img_b[i * 4u + 2u];
    }
    assert(sum_b > sum_a);
    free(img_a);
    free(img_b);

    bobc_doc_destroy(doc);
    bobc_ctx_destroy(ctx);
}

int main(void) {
    test_first_milestone_and_error_recovery();
    test_kernel_closed_and_glb_bounds();
    test_invariance_and_incremental_cache();
    test_all_codecs_and_pathtrace();
    test_review_regressions();
    test_best_in_class_upgrades();
    test_wave12_beyond_blender();
    test_lod_hierarchy_and_diagnostics();
    test_phase2_concave_crease_and_baking();
    test_phase3_animations_and_qem_lod();
    test_phase4_khr_extensions_and_uvs();
    test_phase6_aniso_and_clear_glass();
    test_phase7_gltf_skinning_and_tangents();
    test_phase8_orm_weathering_and_autofix();
    test_phase9_khr_aniso_sheen_lights_camera();
    test_phase10_emissive_strength_and_glb_roundtrip();
    test_phase11_vertex_ao_color0();
    test_phase12_volume_and_iridescence();
    test_phase13_gpu_instancing();
    test_phase14_dispersion_specular_and_instancing_roundtrip();
    test_phase15_morph_targets();
    test_phase16_unlit_uv_transform_and_morph_roundtrip();
    test_phase17_cubicspline_step_and_multicamera();
    test_phase18_material_variants();
    test_phase19_fine_pbr_variants_roundtrip_and_usd();
    test_phase20_diffuse_transmission_and_anim_pose();
    test_phase21_mesh_quantization_and_anim_gif();
    test_phase22_xmp_usdskel_and_studio_ibl();
    printf("ALL UNIT TESTS PASSED!\n");
    return 0;
}
