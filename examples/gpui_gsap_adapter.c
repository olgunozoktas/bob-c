/* =========================================================================
 * Optional, Removable Integration Adapter: Bob-C <-> GPUI-C & GSAP-C
 *
 * Demonstrates how an external desktop UI (GPUI-C) or timeline/tween engine
 * (GSAP-C) embeds libbobc purely via <bobc/bobc.h>, without adding any
 * dependency to libbobc. Removing this file has zero impact on core builds.
 * ========================================================================= */

#include "bobc/bobc.h"
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct {
    bobc_ctx_t *ctx;
    bobc_doc_t *doc;
    uint32_t width;
    uint32_t height;
    uint8_t *rgba_backbuffer;
} bobc_ui_viewport_t;

static double gsap_power2_inout(double t) {
    if (t <= 0.0) return 0.0;
    if (t >= 1.0) return 1.0;
    return (t < 0.5) ? (2.0 * t * t) : (1.0 - 2.0 * (1.0 - t) * (1.0 - t));
}

int bobc_ui_viewport_render_frame(
    bobc_ui_viewport_t *vp, double raw_t, double azim_deg, double elev_deg, bobc_job_t *job)
{
    double eased_t = gsap_power2_inout(raw_t);
    bobc_eval_opts_t eopts = bobc_eval_opts_default();
    eopts.time_sec = eased_t;
    eopts.frame = (uint32_t)(eased_t * 60.0);
    eopts.total_frames = 60u;

    if (bobc_doc_eval(vp->doc, &eopts, job) != BOBC_OK) return -1;

    bobc_render_opts_t ropts = bobc_render_opts_default();
    ropts.width = vp->width;
    ropts.height = vp->height;
    ropts.mode = BOBC_RENDER_DRAFT;
    double az = azim_deg * 3.14159265358979323846 / 180.0;
    double el = elev_deg * 3.14159265358979323846 / 180.0;
    double dist = 3.0;
    ropts.camera_override.eye[0] = dist * cos(el) * cos(az);
    ropts.camera_override.eye[1] = dist * cos(el) * sin(az);
    ropts.camera_override.eye[2] = dist * sin(el);
    ropts.camera_override.look[0] = 0.0; ropts.camera_override.look[1] = 0.0; ropts.camera_override.look[2] = 0.0;
    ropts.camera_override.up[0] = 0.0;   ropts.camera_override.up[1] = 0.0;   ropts.camera_override.up[2] = 1.0;
    ropts.camera_override.fov_deg = 42.0;
    ropts.camera_override.valid = true;

    return bobc_render_rgba8(vp->ctx, bobc_doc_scene(vp->doc), &ropts, job,
                             vp->rgba_backbuffer) == BOBC_OK ? 0 : -1;
}

int main(void) {
    bobc_ctx_t *ctx = bobc_ctx_create(NULL, NULL);
    bobc_doc_t *doc = bobc_doc_create(ctx);
    const char *src = "rotor = box(1.2, 0.25, 0.15) | rot(z, t * 90)\n";
    bobc_doc_set_source(doc, src, strlen(src));

    bobc_ui_viewport_t vp = { ctx, doc, 320, 180, (uint8_t *)malloc(320u * 180u * 4u) };
    if (!vp.rgba_backbuffer) return 1;

    int rc = bobc_ui_viewport_render_frame(&vp, 0.5, 35.0, 22.0, NULL);
    size_t parts = bobc_doc_scene(doc) ? bobc_scene_part_count(bobc_doc_scene(doc)) : 0;
    printf("GPUI-C/GSAP-C adapter frame status=%d parts=%zu pixels=%ux%u\n", rc, parts, vp.width, vp.height);

    free(vp.rgba_backbuffer);
    bobc_doc_destroy(doc);
    bobc_ctx_destroy(ctx);
    return (rc == 0 && parts == 1) ? 0 : 1;
}
