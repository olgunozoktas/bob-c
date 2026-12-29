#include "bobc/bobc.h"
#include <cstdio>
#include <cstring>
#include <vector>

int main() {
    bobc_ctx_t *ctx = bobc_ctx_create(nullptr, nullptr);
    bobc_doc_t *doc = bobc_doc_create(ctx);

    const char *script =
        "flange = box(4.0, 2.0, 0.4)\n"
        "  | cut(cyl(0.5, 0.6, segs=32))\n"
        "  | mat(\"brass\")\n";
    bobc_doc_set_source(doc, script, std::strlen(script));
    if (bobc_doc_eval(doc, nullptr, nullptr) != BOBC_OK) {
        std::fprintf(stderr, "C++ eval failed\n");
        return 1;
    }

    bobc_part_report_t rep{};
    bobc_scene_part_report(bobc_doc_scene(doc), 0, &rep);

    bobc_render_opts_t ro = bobc_render_opts_default();
    ro.width = 160;
    ro.height = 90;
    std::vector<uint8_t> rgba(ro.width * ro.height * 4u);
    bobc_status_t st = bobc_render_rgba8(ctx, bobc_doc_scene(doc), &ro, nullptr, rgba.data());

    std::printf("C++ consumer OK: part=%s vol=%.4f wt=%d draft_status=%s\n",
                rep.name, rep.volume, rep.watertight ? 1 : 0, bobc_status_str(st));

    bobc_doc_destroy(doc);
    bobc_ctx_destroy(ctx);
    return (st == BOBC_OK && rep.watertight) ? 0 : 1;
}
