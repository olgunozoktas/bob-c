#include "bobc/bobc.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static bobc_status_t count_writer(void *ud, const uint8_t *data, size_t len) {
    (void)data;
    size_t *acc = (size_t *)ud;
    *acc += len;
    return BOBC_OK;
}

int main(void) {
    bobc_ctx_t *ctx = bobc_ctx_create(NULL, NULL);
    bobc_doc_t *doc = bobc_doc_create(ctx);

    const char *src =
        "r = 0.5\n"
        "plate = box(4.0, 2.0, 0.4) | cut(cyl(r, 0.6, segs=48)) | mat(\"steel\")\n";
    bobc_doc_set_source(doc, src, strlen(src));
    if (bobc_doc_eval(doc, NULL, NULL) != BOBC_OK) {
        fprintf(stderr, "eval failed\n");
        return 1;
    }
    bobc_part_report_t r1;
    bobc_scene_part_report(bobc_doc_scene(doc), 0, &r1);

    size_t glb_bytes = 0;
    bobc_writer_t w = { &glb_bytes, count_writer, 0, 0 };
    bobc_export_opts_t eo = bobc_export_opts_default();
    eo.format = BOBC_FMT_GLB;
    bobc_scene_export(ctx, bobc_doc_scene(doc), &eo, &w);

    /* Change hole radius and verify changed volume */
    bobc_doc_apply_edit(doc, "r = 0.5", "r = 0.7");
    bobc_doc_eval(doc, NULL, NULL);
    bobc_part_report_t r2;
    bobc_scene_part_report(bobc_doc_scene(doc), 0, &r2);

    printf("C consumer OK: vol(r=0.5)=%.4f (WT=%s, GLB=%zu bytes) -> vol(r=0.7)=%.4f (WT=%s)\n",
           r1.volume, r1.watertight ? "ok" : "NO", glb_bytes,
           r2.volume, r2.watertight ? "ok" : "NO");

    bobc_doc_destroy(doc);
    bobc_ctx_destroy(ctx);
    return (r1.watertight && r2.watertight && r2.volume < r1.volume && glb_bytes > 100) ? 0 : 1;
}
