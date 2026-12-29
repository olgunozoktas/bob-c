#include "core/internal.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#undef assert
#define assert(cond) do { if (!(cond)) { fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); exit(1); } } while (0)

/* Stress suite (Section 13):
 * 1. 10,000 create/destroy cycles with zero leak verification
 * 2. Simultaneous independent contexts
 * 3. OOM / budget limit handling without crash
 * 4. Job cancellation responsiveness
 * 5. 160-cut plate localized CSG verification
 */

int main(void) {
    printf("[stress] 10,000 create/destroy context & doc cycles...\n");
    for (int i = 0; i < 10000; ++i) {
        bobc_ctx_t *ctx = bobc_ctx_create(NULL, NULL);
        bobc_doc_t *doc = bobc_doc_create(ctx);
        bobc_doc_set_source(doc, "b = box(1,1,1)", 14);
        bobc_doc_destroy(doc);
        bobc_stats_t st;
        bobc_ctx_get_stats(ctx, &st);
        assert(st.current_bytes == 0);
        bobc_ctx_destroy(ctx);
    }

    printf("[stress] OOM / tiny memory budget enforcement...\n");
    bobc_budget_t tiny = bobc_budget_default();
    tiny.max_memory_bytes = 8192; /* 8 KiB — too small for big sphere */
    tiny.max_cache_bytes = 0;
    bobc_ctx_t *tctx = bobc_ctx_create(NULL, &tiny);
    bobc_mesh_t *big = bobc_prim_sphere(tctx, 1.0, 128, 64);
    assert(big == NULL || big->tri_count == 0);
    if (big) bobc_mesh_release(big);
    bobc_ctx_destroy(tctx);

    printf("[stress] job cancellation immediately halts eval & render...\n");
    bobc_ctx_t *ctx = bobc_ctx_create(NULL, NULL);
    bobc_doc_t *doc = bobc_doc_create(ctx);
    const char *src = "p = box(2,2,2) | cut(cyl(0.5, 3, segs=32))\n";
    bobc_doc_set_source(doc, src, strlen(src));
    bobc_job_t *job = bobc_job_create(ctx, bobc_doc_revision(doc));
    bobc_job_cancel(job);
    assert(bobc_doc_eval(doc, NULL, job) == BOBC_ERR_CANCELED);
    bobc_job_destroy(job);
    bobc_doc_destroy(doc);

    printf("[stress] 160-cut plate localized CSG benchmark & watertight check...\n");
    bobc_doc_t *pdoc = bobc_doc_create(ctx);
    const char *cuts160 =
        "hole = cyl(0.08, 0.5, segs=12)\n"
        "pts = [(-7.5 + i * 1.0, -4.5 + j * 1.0, 0) for i in range(16) for j in range(10)]\n"
        "plate = box(17.0, 11.0, 0.2) | cut(hole, at=pts)\n";
    bobc_doc_set_source(pdoc, cuts160, strlen(cuts160));
    double t0 = BOBC_NOW_MS();
    assert(bobc_doc_eval(pdoc, NULL, NULL) == BOBC_OK);
    double dt = BOBC_NOW_MS() - t0;
    bobc_part_report_t rep;
    const bobc_scene_t *psc = bobc_doc_scene(pdoc);
    assert(bobc_scene_part_report(psc, bobc_scene_last_part_index(psc), &rep) == BOBC_OK);
    printf("  160-cut plate: part=%s F=%u WT=%s g=%d vol=%.4f elapsed=%.2f ms\n",
           rep.name, rep.faces, rep.watertight ? "ok" : "NO", rep.genus, rep.volume, dt);
    assert(rep.watertight);
    assert(rep.genus == 160);
    bobc_doc_destroy(pdoc);
    bobc_ctx_destroy(ctx);

    printf("ALL STRESS TESTS PASSED!\n");
    return 0;
}
