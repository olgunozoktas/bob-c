#include "core/internal.h"

/* =========================================================================
 * Fast Tiled CPU Draft Rasterizer (--fast)
 * - Supports shaded PBR-like lighting, wireframe, section, scale grid
 * - Supports single views (scene/iso/front/back/left/right/top) AND
 *   Sculta-inspired 2x2 QUAD studio view!
 * - Zero GPU dependency; runs identically in native C23 and WASM!
 * ========================================================================= */

typedef struct {
    bobc_v3 eye, fwd, right, up;
    double tan_half_fov;
    double ortho_h;
    bool ortho;
    uint32_t vx0, vy0, vw, vh;
} cam_basis_t;

static void build_cam_basis(const bobc_camera_t *cam, uint32_t vx0, uint32_t vy0, uint32_t vw, uint32_t vh, cam_basis_t *out) {
    out->eye = v3(cam->eye[0], cam->eye[1], cam->eye[2]);
    bobc_v3 look = v3(cam->look[0], cam->look[1], cam->look[2]);
    bobc_v3 up_ref = v3(cam->up[0], cam->up[1], cam->up[2]);
    if (v3_len2(up_ref) < 1e-9) up_ref = v3(0, 0, 1);
    out->fwd = v3_norm(v3_sub(look, out->eye));
    if (fabs(v3_dot(out->fwd, up_ref)) > 0.995) up_ref = v3(0, 1, 0);
    out->right = v3_norm(v3_cross(out->fwd, up_ref));
    out->up = v3_norm(v3_cross(out->right, out->fwd));
    double fov = cam->fov_deg > 5.0 ? cam->fov_deg : 38.0;
    out->tan_half_fov = tan(bobc_deg2rad(fov * 0.5));
    out->ortho = cam->ortho;
    double dist = v3_len(v3_sub(look, out->eye));
    out->ortho_h = dist * out->tan_half_fov * 2.0;
    out->vx0 = vx0; out->vy0 = vy0; out->vw = vw; out->vh = vh;
}

static bool project_pt(const cam_basis_t *cb, bobc_v3 p, float *sx, float *sy, float *sz) {
    bobc_v3 d = v3_sub(p, cb->eye);
    double z = v3_dot(d, cb->fwd);
    if (!cb->ortho && z < 1e-4) return false;
    double x = v3_dot(d, cb->right);
    double y = v3_dot(d, cb->up);
    double aspect = (double)cb->vw / (double)(cb->vh ? cb->vh : 1u);
    double nx, ny;
    if (cb->ortho) {
        double hh = cb->ortho_h * 0.5;
        if (hh < 1e-6) hh = 1.0;
        nx = x / (hh * aspect);
        ny = y / hh;
    } else {
        double scale = 1.0 / (z * cb->tan_half_fov);
        nx = (x * scale) / aspect;
        ny = y * scale;
    }
    *sx = (float)cb->vx0 + (float)((nx * 0.5 + 0.5) * (double)cb->vw);
    *sy = (float)cb->vy0 + (float)((0.5 - ny * 0.5) * (double)cb->vh);
    *sz = (float)z;
    return true;
}

static bobc_camera_t preset_camera(const bobc_scene_t *scene, bobc_view_preset_t vp) {
    bobc_camera_t cam;
    bobc_scene_default_camera(scene, &cam);
    if (vp == BOBC_VIEW_SCENE) return cam;

    double lo[3], hi[3];
    bobc_scene_bounds(scene, lo, hi);
    double cx = 0.5 * (lo[0] + hi[0]), cy = 0.5 * (lo[1] + hi[1]), cz = 0.5 * (lo[2] + hi[2]);
    double dx = hi[0] - lo[0], dy = hi[1] - lo[1], dz = hi[2] - lo[2];
    double diag = sqrt(dx * dx + dy * dy + dz * dz);
    if (diag < 1e-4) diag = 1.0;
    double dist = diag * 1.65;

    cam.look[0] = cx; cam.look[1] = cy; cam.look[2] = cz;
    cam.up[0] = 0; cam.up[1] = 0; cam.up[2] = 1;
    cam.fov_deg = 36.0;
    cam.ortho = (vp != BOBC_VIEW_ISO);
    switch (vp) {
        case BOBC_VIEW_FRONT: cam.eye[0]=cx; cam.eye[1]=cy-dist; cam.eye[2]=cz; break;
        case BOBC_VIEW_BACK:  cam.eye[0]=cx; cam.eye[1]=cy+dist; cam.eye[2]=cz; break;
        case BOBC_VIEW_RIGHT: cam.eye[0]=cx+dist; cam.eye[1]=cy; cam.eye[2]=cz; break;
        case BOBC_VIEW_LEFT:  cam.eye[0]=cx-dist; cam.eye[1]=cy; cam.eye[2]=cz; break;
        case BOBC_VIEW_TOP:   cam.eye[0]=cx; cam.eye[1]=cy-1e-4; cam.eye[2]=cz+dist; cam.up[0]=0; cam.up[1]=1; cam.up[2]=0; break;
        default:              cam.eye[0]=cx+dist*0.65; cam.eye[1]=cy-dist*0.85; cam.eye[2]=cz+dist*0.55; break;
    }
    return cam;
}

static inline float edge_fn(float ax, float ay, float bx, float by, float cx, float cy) {
    return (cx - ax) * (by - ay) - (cy - ay) * (bx - ax);
}

static inline uint8_t f2u8(float x) {
    if (x <= 0.0f) return 0u;
    if (x >= 1.0f) return 255u;
    return (uint8_t)(x * 255.0f + 0.5f);
}

static void render_viewport(
    const bobc_scene_t *scene,
    const bobc_render_opts_t *opts,
    const cam_basis_t *cb,
    uint32_t full_w, uint32_t full_h,
    float *zbuf,
    uint8_t *rgba)
{
    /* Clear viewport with subtle studio gradient (or clean diagnostic backdrop) */
    bool is_diag = (opts->mode == BOBC_RENDER_MASK || opts->mode == BOBC_RENDER_NORMAL || opts->mode == BOBC_RENDER_DEPTH);
    for (uint32_t y = cb->vy0; y < cb->vy0 + cb->vh; ++y) {
        float t = (float)(y - cb->vy0) / (float)(cb->vh > 1 ? cb->vh - 1 : 1);
        uint8_t br = (opts->transparent || is_diag) ? (opts->mode == BOBC_RENDER_NORMAL ? 128u : 0u) : (uint8_t)(232.0f - 48.0f * t);
        uint8_t bg = (opts->transparent || is_diag) ? (opts->mode == BOBC_RENDER_NORMAL ? 128u : 0u) : (uint8_t)(238.0f - 44.0f * t);
        uint8_t bb = (opts->transparent || is_diag) ? (opts->mode == BOBC_RENDER_NORMAL ? 128u : 0u) : (uint8_t)(245.0f - 36.0f * t);
        uint8_t ba = opts->transparent ? 0u : 255u;
        uint8_t px4[4] = { br, bg, bb, ba };
        uint32_t px32 = 0;
        memcpy(&px32, px4, 4);
        size_t row_off = (size_t)y * full_w + cb->vx0;
        float *zrow = zbuf + row_off;
        uint32_t *crow = (uint32_t *)(rgba + row_off * 4u);
        for (uint32_t x = 0; x < cb->vw; ++x) {
            zrow[x] = 1e30f;
            crow[x] = px32;
        }
    }

    bobc_v3 key_dir  = v3_norm(v3(0.45, -0.55, 0.72));
    bobc_v3 fill_dir = v3_norm(v3(-0.65, -0.25, 0.45));
    bobc_v3 rim_dir  = v3_norm(v3(0.15,  0.85, 0.50));

    int xmin_clip = (int)cb->vx0, ymin_clip = (int)cb->vy0;
    int xmax_clip = (int)(cb->vx0 + cb->vw) - 1, ymax_clip = (int)(cb->vy0 + cb->vh) - 1;
    double sec_z = opts->has_section_z ? opts->section_z : 0.0;

    for (size_t pi = 0; pi < scene->part_count; ++pi) {
        const bobc_mesh_t *m = scene->parts[pi].mesh;
        if (!m || m->tri_count == 0 || m->mat.color[3] <= 0.001f) continue;
        if (m->mat.tex && !m->bbox_valid) bobc_mesh_update_bbox((bobc_mesh_t *)m);

        float base_r = m->mat.color[0], base_g = m->mat.color[1], base_b = m->mat.color[2];
        float alpha = m->mat.transmission > 0.1f ? (1.0f - 0.65f * m->mat.transmission) : m->mat.color[3];
        float metal = m->mat.metallic;
        float rough = m->mat.roughness < 0.05f ? 0.05f : m->mat.roughness;
        float spec_pow = 4.0f + (1.0f - rough) * 96.0f;
        bool cull_back = (opts->mode == BOBC_RENDER_DRAFT && alpha >= 0.99f && !m->mat.tex &&
                          scene->parts[pi].report_valid && scene->parts[pi].report.watertight &&
                          scene->parts[pi].report.volume > 1e-12);

        bool instanced = (m->instance_count > 0u && m->instances != NULL);
        uint32_t inst_n = instanced ? m->instance_count : 1u;
        for (uint32_t ii = 0; ii < inst_n; ++ii) {
            double imat[12];
            if (instanced) bobc_instance_matrix(&m->instances[ii], imat);
            for (uint32_t ti = 0; ti < m->tri_count; ++ti) {
                uint32_t ia = m->i0[ti], ib = m->i1[ti], ic = m->i2[ti];
                bobc_v3 pa = v3(m->vx[ia], m->vy[ia], m->vz[ia]);
                bobc_v3 pb = v3(m->vx[ib], m->vy[ib], m->vz[ib]);
                bobc_v3 pc = v3(m->vx[ic], m->vy[ic], m->vz[ic]);
                if (m->morph_count > 0u && m->morphs) {
                    for (uint32_t mk = 0; mk < m->morph_count; ++mk) {
                        double w = (double)m->morphs[mk].default_weight;
                        if (fabs(w) <= 1e-6 || !m->morphs[mk].dx || !m->morphs[mk].dy || !m->morphs[mk].dz) continue;
                        pa.x += w * (double)m->morphs[mk].dx[ia]; pa.y += w * (double)m->morphs[mk].dy[ia]; pa.z += w * (double)m->morphs[mk].dz[ia];
                        pb.x += w * (double)m->morphs[mk].dx[ib]; pb.y += w * (double)m->morphs[mk].dy[ib]; pb.z += w * (double)m->morphs[mk].dz[ib];
                        pc.x += w * (double)m->morphs[mk].dx[ic]; pc.y += w * (double)m->morphs[mk].dy[ic]; pc.z += w * (double)m->morphs[mk].dz[ic];
                    }
                }
                if (instanced) {
                    pa = v3(imat[0]*pa.x + imat[1]*pa.y + imat[2]*pa.z + imat[3],
                            imat[4]*pa.x + imat[5]*pa.y + imat[6]*pa.z + imat[7],
                            imat[8]*pa.x + imat[9]*pa.y + imat[10]*pa.z + imat[11]);
                    pb = v3(imat[0]*pb.x + imat[1]*pb.y + imat[2]*pb.z + imat[3],
                            imat[4]*pb.x + imat[5]*pb.y + imat[6]*pb.z + imat[7],
                            imat[8]*pb.x + imat[9]*pb.y + imat[10]*pb.z + imat[11]);
                    pc = v3(imat[0]*pc.x + imat[1]*pc.y + imat[2]*pc.z + imat[3],
                            imat[4]*pc.x + imat[5]*pc.y + imat[6]*pc.z + imat[7],
                            imat[8]*pc.x + imat[9]*pc.y + imat[10]*pc.z + imat[11]);
                }

            if (opts->mode == BOBC_RENDER_SECTION && pa.z > sec_z && pb.z > sec_z && pc.z > sec_z) continue;

            float ax, ay, az, bx, by, bz, cx, cy, cz;
            if (!project_pt(cb, pa, &ax, &ay, &az) ||
                !project_pt(cb, pb, &bx, &by, &bz) ||
                !project_pt(cb, pc, &cx, &cy, &cz)) continue;

            float area = edge_fn(ax, ay, bx, by, cx, cy);
            if (fabsf(area) < 1e-4f) continue;

            /* Face normal & directional studio shading */
            bobc_v3 n = v3_cross(v3_sub(pb, pa), v3_sub(pc, pa));
            bobc_v3 cen = v3_mul(v3_add(pa, v3_add(pb, pc)), 1.0 / 3.0);
            bobc_v3 view_dir = v3_sub(cb->eye, cen);
            double ndv = v3_dot(n, view_dir);
            if (cull_back && ndv < 0.0) continue;

            /* Ensure consistent positive area for edge tests */
            if (area < 0.0f) {
                float tx = bx, ty = by, tz = bz;
                bx = cx; by = cy; bz = cz;
                cx = tx; cy = ty; cz = tz;
                bobc_v3 tp = pb; pb = pc; pc = tp;
                area = -area;
            }

            int x0 = (int)floorf(fminf(ax, fminf(bx, cx)));
            int y0 = (int)floorf(fminf(ay, fminf(by, cy)));
            int x1 = (int)ceilf(fmaxf(ax, fmaxf(bx, cx)));
            int y1 = (int)ceilf(fmaxf(ay, fmaxf(by, cy)));
            if (x1 < xmin_clip || x0 > xmax_clip || y1 < ymin_clip || y0 > ymax_clip) continue;
            if (x0 < xmin_clip) x0 = xmin_clip;
            if (x1 > xmax_clip) x1 = xmax_clip;
            if (y0 < ymin_clip) y0 = ymin_clip;
            if (y1 > ymax_clip) y1 = ymax_clip;

            n = v3_norm(n);
            view_dir = v3_norm(view_dir);
            if (ndv < 0.0) n = v3_neg(n);

            double ndl1 = v3_dot(n, key_dir);  if (ndl1 < 0.0) ndl1 = 0.0;
            double ndl2 = v3_dot(n, fill_dir); if (ndl2 < 0.0) ndl2 = 0.0;
            double ndl3 = v3_dot(n, rim_dir);  if (ndl3 < 0.0) ndl3 = 0.0;
            double hemi = 0.5 + 0.5 * n.z;

            bobc_v3 h1 = v3_norm(v3_add(key_dir, view_dir));
            double ndh = v3_dot(n, h1); if (ndh < 0.0) ndh = 0.0;
            float spec = (float)pow(ndh, (double)spec_pow) * (0.25f + 0.75f * metal);

            float diff_l = (float)(0.22 * hemi + 0.10 + 0.72 * ndl1 + 0.28 * ndl2 + 0.18 * ndl3);
            float vmr = 1.0f, vmg = 1.0f, vmb = 1.0f;
            if (m->has_vcol && m->vc_r && m->vc_g && m->vc_b) {
                double ar = ((double)m->vc_r[ia] + (double)m->vc_r[ib] + (double)m->vc_r[ic]) * (1.0 / 3.0);
                double ag = ((double)m->vc_g[ia] + (double)m->vc_g[ib] + (double)m->vc_g[ic]) * (1.0 / 3.0);
                double ab = ((double)m->vc_b[ia] + (double)m->vc_b[ib] + (double)m->vc_b[ic]) * (1.0 / 3.0);
                vmr = (float)sqrt(ar > 0.0 ? ar : 0.0);
                vmg = (float)sqrt(ag > 0.0 ? ag : 0.0);
                vmb = (float)sqrt(ab > 0.0 ? ab : 0.0);
            }
            float br = base_r * vmr, bg = base_g * vmg, bb = base_b * vmb;
            float fr, fg, fb;
            if (m->mat.unlit) {
                fr = br; fg = bg; fb = bb;
            } else {
                fr = br * diff_l * (1.0f - 0.35f * metal) + spec * (metal * br + (1.0f - metal));
                fg = bg * diff_l * (1.0f - 0.35f * metal) + spec * (metal * bg + (1.0f - metal));
                fb = bb * diff_l * (1.0f - 0.35f * metal) + spec * (metal * bb + (1.0f - metal));
            }

            if (m->mat.emission > 0.0f) {
                fr += m->mat.emissive[0] * m->mat.emission * 0.25f;
                fg += m->mat.emissive[1] * m->mat.emission * 0.25f;
                fb += m->mat.emissive[2] * m->mat.emission * 0.25f;
            }
            /* Subtle Reinhard highlight compression */
            fr = fr / (1.0f + fr * 0.25f);
            fg = fg / (1.0f + fg * 0.25f);
            fb = fb / (1.0f + fb * 0.25f);

            uint8_t cr = f2u8(fr), cg = f2u8(fg), cb_u8 = f2u8(fb);
            if (opts->mode == BOBC_RENDER_MASK) {
                /* High-contrast deterministic part-ID color (golden-ratio hue + level) */
                static const uint8_t PAL[16][3] = {
                    {239,68,68},{59,130,246},{34,197,94},{245,158,11},
                    {168,85,247},{20,184,166},{236,72,153},{132,204,22},
                    {14,165,233},{249,115,22},{99,102,241},{234,179,8},
                    {6,182,212},{244,63,94},{16,185,129},{139,92,246}
                };
                cr = PAL[pi & 15u][0];
                cg = PAL[pi & 15u][1];
                cb_u8 = PAL[pi & 15u][2];
            } else if (opts->mode == BOBC_RENDER_NORMAL) {
                cr = f2u8((float)(n.x * 0.5 + 0.5));
                cg = f2u8((float)(n.y * 0.5 + 0.5));
                cb_u8 = f2u8((float)(n.z * 0.5 + 0.5));
            }
            float inv_area = 1.0f / area;

            /* Incremental edge-function stepping: 3 adds per pixel instead of 9 muls + 12 subs! */
            float dw0_dx = (cy - by), dw0_dy = (bx - cx);
            float dw1_dx = (ay - cy), dw1_dy = (cx - ax);
            float dw2_dx = (by - ay), dw2_dy = (ax - bx);
            float fx0 = (float)x0 + 0.5f, fy0 = (float)y0 + 0.5f;
            float w0_row = edge_fn(bx, by, cx, cy, fx0, fy0);
            float w1_row = edge_fn(cx, cy, ax, ay, fx0, fy0);
            float w2_row = edge_fn(ax, ay, bx, by, fx0, fy0);

            if (is_diag || (opts->mode != BOBC_RENDER_WIRE && alpha >= 0.99f && !m->mat.tex)) {
                float dz_dx = (dw0_dx * az + dw1_dx * bz + dw2_dx * cz) * inv_area;
                float dz_dy = (dw0_dy * az + dw1_dy * bz + dw2_dy * cz) * inv_area;
                float z_row = (w0_row * az + w1_row * bz + w2_row * cz) * inv_area;
                for (int py = y0; py <= y1; ++py) {
                    size_t row = (size_t)py * full_w;
                    float w0 = w0_row, w1 = w1_row, w2 = w2_row, z = z_row;
                    for (int px = x0; px <= x1; ++px) {
                        if (w0 >= 0.0f && w1 >= 0.0f && w2 >= 0.0f) {
                            size_t idx = row + (size_t)px;
                            if (z < zbuf[idx]) {
                                zbuf[idx] = z;
                                uint8_t *dst = rgba + idx * 4u;
                                dst[0] = cr; dst[1] = cg; dst[2] = cb_u8; dst[3] = 255u;
                            }
                        }
                        w0 += dw0_dx; w1 += dw1_dx; w2 += dw2_dx; z += dz_dx;
                    }
                    w0_row += dw0_dy; w1_row += dw1_dy; w2_row += dw2_dy; z_row += dz_dy;
                }
                continue;
            }

            for (int py = y0; py <= y1; ++py) {
                size_t row = (size_t)py * full_w;
                float w0 = w0_row, w1 = w1_row, w2 = w2_row;
                for (int px = x0; px <= x1; ++px, w0 += dw0_dx, w1 += dw1_dx, w2 += dw2_dx) {
                    if (w0 < 0.0f || w1 < 0.0f || w2 < 0.0f) continue;

                    float l0 = w0 * inv_area, l1 = w1 * inv_area, l2 = w2 * inv_area;
                    float z = l0 * az + l1 * bz + l2 * cz;
                    size_t idx = row + (size_t)px;
                    if (z >= zbuf[idx]) continue;

                    if (opts->mode == BOBC_RENDER_WIRE) {
                        bool is_edge = (l0 < 0.05f || l1 < 0.05f || l2 < 0.05f);
                        if (!is_edge) {
                            zbuf[idx] = z;
                            rgba[idx * 4 + 0] = (uint8_t)(cr / 2 + 120);
                            rgba[idx * 4 + 1] = (uint8_t)(cg / 2 + 122);
                            rgba[idx * 4 + 2] = (uint8_t)(cb_u8 / 2 + 126);
                            rgba[idx * 4 + 3] = 255u;
                        } else {
                            zbuf[idx] = z - 1e-4f;
                            rgba[idx * 4 + 0] = 24u; rgba[idx * 4 + 1] = 32u; rgba[idx * 4 + 2] = 48u; rgba[idx * 4 + 3] = 255u;
                        }
                    } else if (alpha < 0.99f) {
                        float a = alpha, ia_f = 1.0f - a;
                        rgba[idx * 4 + 0] = (uint8_t)(cr * a + rgba[idx * 4 + 0] * ia_f);
                        rgba[idx * 4 + 1] = (uint8_t)(cg * a + rgba[idx * 4 + 1] * ia_f);
                        rgba[idx * 4 + 2] = (uint8_t)(cb_u8 * a + rgba[idx * 4 + 2] * ia_f);
                        rgba[idx * 4 + 3] = 255u;
                    } else {
                        if (m->mat.tex) {
                            double ia_z = (az > 1e-4f) ? (double)l0 / (double)az : (double)l0;
                            double ib_z = (bz > 1e-4f) ? (double)l1 / (double)bz : (double)l1;
                            double ic_z = (cz > 1e-4f) ? (double)l2 / (double)cz : (double)l2;
                            double isum = ia_z + ib_z + ic_z;
                            if (isum > 1e-12) { ia_z /= isum; ib_z /= isum; ic_z /= isum; }
                            bobc_v3 wp = v3(ia_z * pa.x + ib_z * pb.x + ic_z * pc.x,
                                            ia_z * pa.y + ib_z * pb.y + ic_z * pc.y,
                                            ia_z * pa.z + ib_z * pb.z + ic_z * pc.z);
                            double dx = m->bbox_max[0] - m->bbox_min[0]; if (dx < 1e-6) dx = 1.0;
                            double dy = m->bbox_max[1] - m->bbox_min[1]; if (dy < 1e-6) dy = 1.0;
                            double dz = m->bbox_max[2] - m->bbox_min[2]; if (dz < 1e-6) dz = 1.0;
                            double axn = fabs(n.x), ayn = fabs(n.y), azn = fabs(n.z);
                            double tu, tv;
                            if (ayn >= axn && ayn >= azn) {
                                tu = (wp.x - m->bbox_min[0]) / dx;
                                tv = 1.0 - (wp.z - m->bbox_min[2]) / dz;
                            } else if (azn >= axn) {
                                tu = (wp.x - m->bbox_min[0]) / dx;
                                tv = 1.0 - (wp.y - m->bbox_min[1]) / dy;
                            } else {
                                tu = (wp.y - m->bbox_min[1]) / dy;
                                tv = 1.0 - (wp.z - m->bbox_min[2]) / dz;
                            }
                            float trgb[4];
                            bobc_texture_sample_bilinear(m->mat.tex, tu, tv, trgb);
                            if (trgb[3] < 0.5f) continue;
                            zbuf[idx] = z;
                            float shade = (m->mat.emission > 0.0f) ? 1.0f : (0.28f + 0.72f * diff_l);
                            rgba[idx * 4 + 0] = f2u8(trgb[0] * base_r * shade);
                            rgba[idx * 4 + 1] = f2u8(trgb[1] * base_g * shade);
                            rgba[idx * 4 + 2] = f2u8(trgb[2] * base_b * shade);
                            rgba[idx * 4 + 3] = 255u;
                        } else {
                            zbuf[idx] = z;
                            rgba[idx * 4 + 0] = cr;
                            rgba[idx * 4 + 1] = cg;
                            rgba[idx * 4 + 2] = cb_u8;
                            rgba[idx * 4 + 3] = 255u;
                        }
                    }
                }
                w0_row += dw0_dy; w1_row += dw1_dy; w2_row += dw2_dy;
            }
        }
        }
    }

    if (opts->mode == BOBC_RENDER_DEPTH) {
        float zmin = 1e30f, zmax = -1e30f;
        for (uint32_t y = cb->vy0; y < cb->vy0 + cb->vh; ++y) {
            for (uint32_t x = cb->vx0; x < cb->vx0 + cb->vw; ++x) {
                float zv = zbuf[(size_t)y * full_w + x];
                if (zv < 1e20f) {
                    if (zv < zmin) zmin = zv;
                    if (zv > zmax) zmax = zv;
                }
            }
        }
        float inv_span = (zmax > zmin + 1e-5f) ? (1.0f / (zmax - zmin)) : 0.0f;
        for (uint32_t y = cb->vy0; y < cb->vy0 + cb->vh; ++y) {
            for (uint32_t x = cb->vx0; x < cb->vx0 + cb->vw; ++x) {
                size_t idx = (size_t)y * full_w + x;
                float zv = zbuf[idx];
                uint8_t g = 0u;
                if (zv < 1e20f) {
                    float t = (inv_span > 0.0f) ? (1.0f - (zv - zmin) * inv_span) : 1.0f;
                    g = f2u8(0.10f + 0.88f * t);
                }
                rgba[idx * 4 + 0] = g;
                rgba[idx * 4 + 1] = g;
                rgba[idx * 4 + 2] = g;
                rgba[idx * 4 + 3] = 255u;
            }
        }
    }
    (void)full_h;
}

bobc_status_t bobc_render_draft_rgba8(
    bobc_ctx_t *ctx, const bobc_scene_t *scene, const bobc_render_opts_t *opts,
    bobc_job_t *job, uint8_t *out_rgba8)
{
    if (job && bobc_job_is_canceled(job)) return BOBC_ERR_CANCELED;
    uint32_t w = opts->width, h = opts->height;
    if (opts->aa_2x && w > 0u && h > 0u && w <= 2048u && h <= 2048u) {
        uint32_t sw = w * 2u, sh = h * 2u;
        size_t sbytes = (size_t)sw * (size_t)sh * 4u;
        uint8_t *hi = (uint8_t *)bobc_alloc(ctx, sbytes);
        if (hi) {
            bobc_render_opts_t sub = *opts;
            sub.width = sw;
            sub.height = sh;
            sub.aa_2x = false;
            bobc_status_t st = bobc_render_draft_rgba8(ctx, scene, &sub, job, hi);
            if (st == BOBC_OK) {
                for (uint32_t y = 0; y < h; ++y) {
                    const uint8_t *r0 = hi + ((size_t)(y * 2u) * sw) * 4u;
                    const uint8_t *r1 = hi + ((size_t)(y * 2u + 1u) * sw) * 4u;
                    uint8_t *dst = out_rgba8 + ((size_t)y * w) * 4u;
                    for (uint32_t x = 0; x < w; ++x) {
                        size_t i0 = (size_t)(x * 2u) * 4u;
                        size_t i1 = i0 + 4u;
                        for (int c = 0; c < 4; ++c) {
                            unsigned sum = (unsigned)r0[i0 + c] + (unsigned)r0[i1 + c]
                                         + (unsigned)r1[i0 + c] + (unsigned)r1[i1 + c] + 2u;
                            dst[x * 4u + (size_t)c] = (uint8_t)(sum >> 2u);
                        }
                    }
                }
            }
            bobc_free(ctx, hi, sbytes);
            return st;
        }
    }

    size_t npix = 0;
    if (!bobc_checked_mul_sz(w, h, &npix)) return BOBC_ERR_OVERFLOW;
    float *zbuf = (float *)bobc_alloc(ctx, npix * sizeof(float));
    if (!zbuf) return BOBC_ERR_OOM;

    if (opts->view == BOBC_VIEW_QUAD) {
        uint32_t hw = w / 2u, hh = h / 2u;
        bobc_view_preset_t vps[4] = { BOBC_VIEW_FRONT, BOBC_VIEW_RIGHT, BOBC_VIEW_TOP, BOBC_VIEW_ISO };
        uint32_t xs[4] = { 0, hw, 0, hw };
        uint32_t ys[4] = { 0, 0, hh, hh };
        for (int q = 0; q < 4; ++q) {
            if (job && bobc_job_is_canceled(job)) { bobc_free(ctx, zbuf, npix * sizeof(float)); return BOBC_ERR_CANCELED; }
            bobc_camera_t cam = preset_camera(scene, vps[q]);
            cam_basis_t cb;
            build_cam_basis(&cam, xs[q], ys[q], (q % 2 == 0) ? hw : (w - hw), (q < 2) ? hh : (h - hh), &cb);
            render_viewport(scene, opts, &cb, w, h, zbuf, out_rgba8);
            if (job) {
                float p = (float)(q + 1) * 0.25f;
                uint32_t bits = 0; memcpy(&bits, &p, sizeof(bits));
                BOBC_ATOMIC_STORE_U32(&job->progress_bits, bits);
            }
        }
        /* Draw 1px crisp divider cross */
        for (uint32_t x = 0; x < w; ++x) {
            size_t idx = (size_t)hh * w + x;
            out_rgba8[idx*4+0] = 160; out_rgba8[idx*4+1] = 168; out_rgba8[idx*4+2] = 178; out_rgba8[idx*4+3] = 255;
        }
        for (uint32_t y = 0; y < h; ++y) {
            size_t idx = (size_t)y * w + hw;
            out_rgba8[idx*4+0] = 160; out_rgba8[idx*4+1] = 168; out_rgba8[idx*4+2] = 178; out_rgba8[idx*4+3] = 255;
        }
    } else {
        bobc_camera_t cam = opts->camera_override.valid ? opts->camera_override : preset_camera(scene, opts->view);
        cam_basis_t cb;
        build_cam_basis(&cam, 0, 0, w, h, &cb);
        render_viewport(scene, opts, &cb, w, h, zbuf, out_rgba8);
        if (job) {
            float p = 1.0f;
            uint32_t bits = 0; memcpy(&bits, &p, sizeof(bits));
            BOBC_ATOMIC_STORE_U32(&job->progress_bits, bits);
        }
    }

    bobc_free(ctx, zbuf, npix * sizeof(float));
    return BOBC_OK;
}

bobc_status_t bobc_scene_visibility(
    bobc_ctx_t *ctx, const bobc_scene_t *scene, bobc_view_preset_t view,
    uint32_t w, uint32_t h, bobc_part_visibility_t *out_vis)
{
    if (!ctx || !scene || !out_vis || w == 0 || h == 0) return BOBC_ERR_INVALID_ARG;
    for (size_t i = 0; i < scene->part_count; ++i) {
        out_vis[i].pixels = 0;
        out_vis[i].min_x = w; out_vis[i].min_y = h;
        out_vis[i].max_x = 0; out_vis[i].max_y = 0;
    }
    if (scene->part_count == 0) return BOBC_OK;

    size_t npix = 0;
    if (!bobc_checked_mul_sz(w, h, &npix)) return BOBC_ERR_OVERFLOW;
    float *zbuf = (float *)bobc_alloc(ctx, npix * sizeof(float));
    int32_t *idbuf = (int32_t *)bobc_alloc(ctx, npix * sizeof(int32_t));
    if (!zbuf || !idbuf) {
        if (zbuf) bobc_free(ctx, zbuf, npix * sizeof(float));
        if (idbuf) bobc_free(ctx, idbuf, npix * sizeof(int32_t));
        return BOBC_ERR_OOM;
    }
    for (size_t i = 0; i < npix; ++i) { zbuf[i] = 1e30f; idbuf[i] = -1; }

    bobc_camera_t cam = preset_camera(scene, view);
    cam_basis_t cb;
    build_cam_basis(&cam, 0, 0, w, h, &cb);
    int xmax_clip = (int)w - 1, ymax_clip = (int)h - 1;

    for (size_t pi = 0; pi < scene->part_count; ++pi) {
        const bobc_mesh_t *m = scene->parts[pi].mesh;
        if (!m || m->tri_count == 0) continue;
        for (uint32_t ti = 0; ti < m->tri_count; ++ti) {
            uint32_t ia = m->i0[ti], ib = m->i1[ti], ic = m->i2[ti];
            float ax, ay, az, bx, by, bz, cx, cy, cz;
            if (!project_pt(&cb, v3(m->vx[ia], m->vy[ia], m->vz[ia]), &ax, &ay, &az) ||
                !project_pt(&cb, v3(m->vx[ib], m->vy[ib], m->vz[ib]), &bx, &by, &bz) ||
                !project_pt(&cb, v3(m->vx[ic], m->vy[ic], m->vz[ic]), &cx, &cy, &cz)) continue;
            float area = edge_fn(ax, ay, bx, by, cx, cy);
            if (fabsf(area) < 1e-4f) continue;
            if (area < 0.0f) {
                float tx = bx, ty = by, tz = bz;
                bx = cx; by = cy; bz = cz;
                cx = tx; cy = ty; cz = tz;
                area = -area;
            }
            int x0 = (int)floorf(fminf(ax, fminf(bx, cx)));
            int y0 = (int)floorf(fminf(ay, fminf(by, cy)));
            int x1 = (int)ceilf(fmaxf(ax, fmaxf(bx, cx)));
            int y1 = (int)ceilf(fmaxf(ay, fmaxf(by, cy)));
            if (x1 < 0 || x0 > xmax_clip || y1 < 0 || y0 > ymax_clip) continue;
            if (x0 < 0) x0 = 0;
            if (x1 > xmax_clip) x1 = xmax_clip;
            if (y0 < 0) y0 = 0;
            if (y1 > ymax_clip) y1 = ymax_clip;
            float inv_area = 1.0f / area;
            for (int py = y0; py <= y1; ++py) {
                float fy = (float)py + 0.5f;
                size_t row = (size_t)py * w;
                for (int px = x0; px <= x1; ++px) {
                    float fx = (float)px + 0.5f;
                    float w0 = edge_fn(bx, by, cx, cy, fx, fy);
                    float w1 = edge_fn(cx, cy, ax, ay, fx, fy);
                    float w2 = edge_fn(ax, ay, bx, by, fx, fy);
                    if (w0 < 0.0f || w1 < 0.0f || w2 < 0.0f) continue;
                    float z = (w0 * az + w1 * bz + w2 * cz) * inv_area;
                    size_t idx = row + (size_t)px;
                    if (z < zbuf[idx]) {
                        zbuf[idx] = z;
                        idbuf[idx] = (int32_t)pi;
                    }
                }
            }
        }
    }

    for (uint32_t py = 0; py < h; ++py) {
        size_t row = (size_t)py * w;
        for (uint32_t px = 0; px < w; ++px) {
            int32_t id = idbuf[row + px];
            if (id >= 0 && (size_t)id < scene->part_count) {
                bobc_part_visibility_t *v = &out_vis[id];
                v->pixels++;
                if (px < v->min_x) v->min_x = px;
                if (px > v->max_x) v->max_x = px;
                if (py < v->min_y) v->min_y = py;
                if (py > v->max_y) v->max_y = py;
            }
        }
    }

    bobc_free(ctx, zbuf, npix * sizeof(float));
    bobc_free(ctx, idbuf, npix * sizeof(int32_t));
    return BOBC_OK;
}
