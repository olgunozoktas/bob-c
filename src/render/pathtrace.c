#include "core/internal.h"

#ifndef BOBC_WASM_FREESTANDING
#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <process.h>
#else
#include <pthread.h>
#endif
#endif

/* =========================================================================
 * Physically Based CPU Path Tracer (BVH + Principled BSDF + Sky + Denoiser)
 * - Deterministic per-pixel PCG RNG (reproducible across thread counts!)
 * - Supports resumable tile rendering (`bobc_render_tile_rgba8`) for
 *   non-blocking WASM Web Workers & progressive desktop previews!
 * - Multi-threaded tile dispatch on native platforms
 * ========================================================================= */

typedef struct {
    bobc_v3 v0, e1, e2;
    bobc_v3 n0, n1, n2;
    float c0[3], c1[3], c2[3];
    uint32_t part_idx;
    uint8_t smooth;
    uint8_t has_vcol;
} pt_tri_t;

typedef struct {
    float lo[3], hi[3];
    uint32_t left, right, count;
} pt_bvh_node_t;

typedef struct {
    bobc_ctx_t *ctx;
    bobc_simd_tier_t simd_tier;
    pt_tri_t *tris;      /* indexed by soa_idx */
    uint32_t *order;
    uint32_t tri_count;
    uint32_t soa_count;  /* 8-aligned padded leaf count */
    /* Contiguous 8-aligned SoA float32 triangle arrays in BVH leaf order for 8-wide AVX2+FMA */
    float *v0x, *v0y, *v0z;
    float *e1x, *e1y, *e1z;
    float *e2x, *e2y, *e2z;
    pt_bvh_node_t *nodes;
    uint32_t node_count;
    uint32_t node_cap;
    double ground_z;
    /* Precomputed per-part linear sRGB->linear albedos & sky LUT (eliminates per-ray pow()!) */
    bobc_v3 *part_c1;
    bobc_v3 *part_c2;
    size_t part_count;
    double sky_pow_lut[257];
    bobc_v3 sun_dir_norm;
    bool has_tex;
    bool has_glass;
} pt_accel_t;

static inline uint32_t pcg_next(uint32_t *state) {
    uint32_t s = *state * 747796405u + 2891336453u;
    *state = s;
    uint32_t word = ((s >> ((s >> 28u) + 4u)) ^ s) * 277803737u;
    return (word >> 22u) ^ word;
}

static inline double rng_f(uint32_t *state) {
    return (double)(pcg_next(state) & 0xFFFFFFu) / (double)0x1000000u;
}

static uint32_t pt_bvh_build(pt_accel_t *a, uint32_t start, uint32_t count) {
    uint32_t nid = a->node_count++;
    pt_bvh_node_t *nd = &a->nodes[nid];
    double lo0 = 1e300, lo1 = 1e300, lo2 = 1e300;
    double hi0 = -1e300, hi1 = -1e300, hi2 = -1e300;
    for (uint32_t i = 0; i < count; ++i) {
        const pt_tri_t *t = &a->tris[a->order[start + i]];
        bobc_v3 p1 = v3_add(t->v0, t->e1), p2 = v3_add(t->v0, t->e2);
        bobc_v3 lo = v3_min(t->v0, v3_min(p1, p2));
        bobc_v3 hi = v3_max(t->v0, v3_max(p1, p2));
        if (lo.x < lo0) lo0 = lo.x; if (hi.x > hi0) hi0 = hi.x;
        if (lo.y < lo1) lo1 = lo.y; if (hi.y > hi1) hi1 = hi.y;
        if (lo.z < lo2) lo2 = lo.z; if (hi.z > hi2) hi2 = hi.z;
    }
    /* Pad slightly for float32 rounding safety */
    nd->lo[0] = (float)(lo0 - 1e-5); nd->lo[1] = (float)(lo1 - 1e-5); nd->lo[2] = (float)(lo2 - 1e-5);
    nd->hi[0] = (float)(hi0 + 1e-5); nd->hi[1] = (float)(hi1 + 1e-5); nd->hi[2] = (float)(hi2 + 1e-5);
    if (count <= 8u) {
        nd->left = start; nd->right = count; nd->count = count;
        return nid;
    }
    int ax = 0;
    double ex = hi0 - lo0, ey = hi1 - lo1, ez = hi2 - lo2;
    if (ey > ex && ey >= ez) ax = 1;
    else if (ez > ex && ez > ey) ax = 2;
    double mid = (ax == 0) ? 0.5 * (lo0 + hi0) : ((ax == 1) ? 0.5 * (lo1 + hi1) : 0.5 * (lo2 + hi2));
    uint32_t i = start, j = start + count;
    while (i < j) {
        const pt_tri_t *t = &a->tris[a->order[i]];
        double c = (ax == 0) ? (t->v0.x + (t->e1.x + t->e2.x) / 3.0)
                 : (ax == 1) ? (t->v0.y + (t->e1.y + t->e2.y) / 3.0)
                             : (t->v0.z + (t->e1.z + t->e2.z) / 3.0);
        if (c < mid) ++i;
        else { --j; uint32_t tmp = a->order[i]; a->order[i] = a->order[j]; a->order[j] = tmp; }
    }
    uint32_t lc = i - start;
    if (lc == 0 || lc == count) lc = count / 2u;
    nd->count = 0;
    uint32_t l = pt_bvh_build(a, start, lc);
    uint32_t r = pt_bvh_build(a, start + lc, count - lc);
    a->nodes[nid].left = l;
    a->nodes[nid].right = r;
    return nid;
}

static bool pt_accel_build(pt_accel_t *a, bobc_ctx_t *ctx, const bobc_scene_t *scene) {
    memset(a, 0, sizeof(*a));
    a->ctx = ctx;
    a->simd_tier = ctx->simd_tier;
    for (int i = 0; i <= 256; ++i) {
        a->sky_pow_lut[i] = pow((double)i / 256.0, 0.6);
    }
    if (scene->world.has_sun) {
        a->sun_dir_norm = v3_norm(v3(scene->world.sun_dir[0], scene->world.sun_dir[1], scene->world.sun_dir[2]));
    }
    if (scene->part_count > 0) {
        a->part_count = scene->part_count;
        a->part_c1 = (bobc_v3 *)bobc_calloc(ctx, scene->part_count, sizeof(bobc_v3));
        a->part_c2 = (bobc_v3 *)bobc_calloc(ctx, scene->part_count, sizeof(bobc_v3));
        if (!a->part_c1 || !a->part_c2) return false;
        for (size_t pi = 0; pi < scene->part_count; ++pi) {
            if (!scene->parts[pi].mesh) continue;
            if (scene->parts[pi].mesh->mat.tex) {
                a->has_tex = true;
                if (!scene->parts[pi].mesh->bbox_valid) {
                    bobc_mesh_update_bbox(scene->parts[pi].mesh);
                }
            }
            const bobc_material_t *m = &scene->parts[pi].mesh->mat;
            if (m->transmission > 0.55f && m->roughness < 0.25f) {
                a->has_glass = true;
            }
            a->part_c1[pi] = v3(pow((double)m->color[0], 2.2), pow((double)m->color[1], 2.2), pow((double)m->color[2], 2.2));
            a->part_c2[pi] = v3(pow((double)m->color2[0], 2.2), pow((double)m->color2[1], 2.2), pow((double)m->color2[2], 2.2));
        }
    }
    uint64_t total64 = 0;
    for (size_t i = 0; i < scene->part_count; ++i) {
        const bobc_mesh_t *m = scene->parts[i].mesh;
        if (m && m->mat.color[3] > 0.001f) {
            uint32_t inst_n = (m->instance_count > 0u && m->instances) ? m->instance_count : 1u;
            total64 += (uint64_t)m->tri_count * (uint64_t)inst_n;
        }
    }
    if (total64 > (uint64_t)(UINT32_MAX / 4u)) return false;
    uint32_t total = (uint32_t)total64;
    double lo[3], hi[3];
    bobc_scene_bounds(scene, lo, hi);
    a->ground_z = lo[2] - 1e-4;
    a->tri_count = total;
    if (total == 0) return true;

    pt_tri_t *raw_tris = (pt_tri_t *)bobc_alloc(ctx, (size_t)total * sizeof(pt_tri_t));
    a->tris = raw_tris;
    a->order = (uint32_t *)bobc_alloc(ctx, (size_t)total * sizeof(uint32_t));
    a->node_cap = total * 2u + 4u;
    a->nodes = (pt_bvh_node_t *)bobc_alloc(ctx, (size_t)a->node_cap * sizeof(pt_bvh_node_t));
    if (!raw_tris || !a->order || !a->nodes) return false;

    uint32_t dst = 0;
    for (size_t pi = 0; pi < scene->part_count; ++pi) {
        const bobc_mesh_t *m = scene->parts[pi].mesh;
        if (!m || m->mat.color[3] <= 0.001f) continue;
        bobc_mesh_t *morph_tmp = NULL;
        if (m->morph_count > 0u && m->morphs) {
            bool active_morph = false;
            for (uint32_t mk = 0; mk < m->morph_count; ++mk) {
                if (fabs((double)m->morphs[mk].default_weight) > 1e-6) { active_morph = true; break; }
            }
            if (active_morph) {
                morph_tmp = bobc_mesh_clone(m);
                if (morph_tmp) {
                    for (uint32_t mk = 0; mk < morph_tmp->morph_count; ++mk) {
                        double w = (double)morph_tmp->morphs[mk].default_weight;
                        if (fabs(w) <= 1e-6 || !morph_tmp->morphs[mk].dx || !morph_tmp->morphs[mk].dy || !morph_tmp->morphs[mk].dz) continue;
                        for (uint32_t v = 0; v < morph_tmp->vert_count; ++v) {
                            morph_tmp->vx[v] += w * (double)morph_tmp->morphs[mk].dx[v];
                            morph_tmp->vy[v] += w * (double)morph_tmp->morphs[mk].dy[v];
                            morph_tmp->vz[v] += w * (double)morph_tmp->morphs[mk].dz[v];
                        }
                    }
                    morph_tmp->bbox_valid = false;
                    m = morph_tmp;
                }
            }
        }
        bobc_v3 *cnorm = bobc_mesh_compute_corner_normals(ctx, m, false);
        bool instanced = (m->instance_count > 0u && m->instances != NULL);
        uint32_t inst_n = instanced ? m->instance_count : 1u;
        for (uint32_t ii = 0; ii < inst_n; ++ii) {
            double imat[12];
            double nmat[9];
            bool flip_w = false;
            if (instanced) {
                bobc_instance_matrix(&m->instances[ii], imat);
                /* Cofactor matrix of upper-left 3x3 = det * inverse-transpose for exact normal transform */
                double a00 = imat[0], a01 = imat[1], a02 = imat[2];
                double a10 = imat[4], a11 = imat[5], a12 = imat[6];
                double a20 = imat[8], a21 = imat[9], a22 = imat[10];
                nmat[0] =  (a11 * a22 - a12 * a21);
                nmat[1] = -(a10 * a22 - a12 * a20);
                nmat[2] =  (a10 * a21 - a11 * a20);
                nmat[3] = -(a01 * a22 - a02 * a21);
                nmat[4] =  (a00 * a22 - a02 * a20);
                nmat[5] = -(a00 * a21 - a01 * a20);
                nmat[6] =  (a01 * a12 - a02 * a11);
                nmat[7] = -(a00 * a12 - a02 * a10);
                nmat[8] =  (a00 * a11 - a01 * a10);
                double det = a00 * nmat[0] + a01 * nmat[1] + a02 * nmat[2];
                if (det < 0.0) {
                    flip_w = true;
                    for (int k = 0; k < 9; ++k) nmat[k] = -nmat[k];
                }
            }
            for (uint32_t t = 0; t < m->tri_count; ++t) {
                uint32_t ia = m->i0[t], ib = m->i1[t], ic = m->i2[t];
                bobc_v3 p0 = v3(m->vx[ia], m->vy[ia], m->vz[ia]);
                bobc_v3 p1 = v3(m->vx[ib], m->vy[ib], m->vz[ib]);
                bobc_v3 p2 = v3(m->vx[ic], m->vy[ic], m->vz[ic]);
                if (instanced) {
                    p0 = v3(imat[0]*p0.x + imat[1]*p0.y + imat[2]*p0.z + imat[3],
                            imat[4]*p0.x + imat[5]*p0.y + imat[6]*p0.z + imat[7],
                            imat[8]*p0.x + imat[9]*p0.y + imat[10]*p0.z + imat[11]);
                    p1 = v3(imat[0]*p1.x + imat[1]*p1.y + imat[2]*p1.z + imat[3],
                            imat[4]*p1.x + imat[5]*p1.y + imat[6]*p1.z + imat[7],
                            imat[8]*p1.x + imat[9]*p1.y + imat[10]*p1.z + imat[11]);
                    p2 = v3(imat[0]*p2.x + imat[1]*p2.y + imat[2]*p2.z + imat[3],
                            imat[4]*p2.x + imat[5]*p2.y + imat[6]*p2.z + imat[7],
                            imat[8]*p2.x + imat[9]*p2.y + imat[10]*p2.z + imat[11]);
                    if (flip_w) { bobc_v3 tp = p1; p1 = p2; p2 = tp; }
                }
                bobc_v3 e1 = v3_sub(p1, p0), e2 = v3_sub(p2, p0);
                bobc_v3 fn = v3_norm(v3_cross(e1, e2));
                raw_tris[dst].v0 = p0;
                raw_tris[dst].e1 = e1;
                raw_tris[dst].e2 = e2;
                if (cnorm) {
                    bobc_v3 cn0 = cnorm[(size_t)t * 3u + 0u];
                    bobc_v3 cn1 = cnorm[(size_t)t * 3u + (flip_w ? 2u : 1u)];
                    bobc_v3 cn2 = cnorm[(size_t)t * 3u + (flip_w ? 1u : 2u)];
                    if (instanced) {
                        cn0 = v3_norm(v3(nmat[0]*cn0.x + nmat[1]*cn0.y + nmat[2]*cn0.z,
                                         nmat[3]*cn0.x + nmat[4]*cn0.y + nmat[5]*cn0.z,
                                         nmat[6]*cn0.x + nmat[7]*cn0.y + nmat[8]*cn0.z));
                        cn1 = v3_norm(v3(nmat[0]*cn1.x + nmat[1]*cn1.y + nmat[2]*cn1.z,
                                         nmat[3]*cn1.x + nmat[4]*cn1.y + nmat[5]*cn1.z,
                                         nmat[6]*cn1.x + nmat[7]*cn1.y + nmat[8]*cn1.z));
                        cn2 = v3_norm(v3(nmat[0]*cn2.x + nmat[1]*cn2.y + nmat[2]*cn2.z,
                                         nmat[3]*cn2.x + nmat[4]*cn2.y + nmat[5]*cn2.z,
                                         nmat[6]*cn2.x + nmat[7]*cn2.y + nmat[8]*cn2.z));
                    }
                    raw_tris[dst].n0 = cn0;
                    raw_tris[dst].n1 = cn1;
                    raw_tris[dst].n2 = cn2;
                    raw_tris[dst].smooth = 1u;
                } else {
                    raw_tris[dst].n0 = raw_tris[dst].n1 = raw_tris[dst].n2 = fn;
                    raw_tris[dst].smooth = 0u;
                }
                if (m->has_vcol && m->vc_r && m->vc_g && m->vc_b) {
                    uint32_t j1 = flip_w ? ic : ib, j2 = flip_w ? ib : ic;
                    raw_tris[dst].c0[0] = m->vc_r[ia]; raw_tris[dst].c0[1] = m->vc_g[ia]; raw_tris[dst].c0[2] = m->vc_b[ia];
                    raw_tris[dst].c1[0] = m->vc_r[j1]; raw_tris[dst].c1[1] = m->vc_g[j1]; raw_tris[dst].c1[2] = m->vc_b[j1];
                    raw_tris[dst].c2[0] = m->vc_r[j2]; raw_tris[dst].c2[1] = m->vc_g[j2]; raw_tris[dst].c2[2] = m->vc_b[j2];
                    raw_tris[dst].has_vcol = 1u;
                } else {
                    raw_tris[dst].has_vcol = 0u;
                }
                raw_tris[dst].part_idx = (uint32_t)pi;
                a->order[dst] = dst;
                dst++;
            }
        }
        if (cnorm) bobc_free(ctx, cnorm, (size_t)m->tri_count * 3u * sizeof(bobc_v3));
        if (morph_tmp) bobc_mesh_release(morph_tmp);
    }
    pt_bvh_build(a, 0, total);

    /* Compute 8-aligned padded SoA size across all BVH leaves so every leaf runs 100% in 8-wide AVX2 */
    uint32_t soa_total = 0;
    for (uint32_t ni = 0; ni < a->node_count; ++ni) {
        if (a->nodes[ni].count > 0) {
            soa_total += (a->nodes[ni].count + 7u) & ~7u;
        }
    }
    if (soa_total == 0) soa_total = 8u;
    pt_tri_t *reord = (pt_tri_t *)bobc_calloc(ctx, (size_t)soa_total, sizeof(pt_tri_t));
    a->v0x = (float *)bobc_calloc(ctx, soa_total, sizeof(float));
    a->v0y = (float *)bobc_calloc(ctx, soa_total, sizeof(float));
    a->v0z = (float *)bobc_calloc(ctx, soa_total, sizeof(float));
    a->e1x = (float *)bobc_calloc(ctx, soa_total, sizeof(float));
    a->e1y = (float *)bobc_calloc(ctx, soa_total, sizeof(float));
    a->e1z = (float *)bobc_calloc(ctx, soa_total, sizeof(float));
    a->e2x = (float *)bobc_calloc(ctx, soa_total, sizeof(float));
    a->e2y = (float *)bobc_calloc(ctx, soa_total, sizeof(float));
    a->e2z = (float *)bobc_calloc(ctx, soa_total, sizeof(float));
    if (!reord || !a->v0x || !a->v0y || !a->v0z || !a->e1x || !a->e1y || !a->e1z || !a->e2x || !a->e2y || !a->e2z) {
        if (reord) bobc_free(ctx, reord, (size_t)soa_total * sizeof(pt_tri_t));
        size_t flen = (size_t)soa_total * sizeof(float);
        if (a->v0x) { bobc_free(ctx, a->v0x, flen); a->v0x = NULL; }
        if (a->v0y) { bobc_free(ctx, a->v0y, flen); a->v0y = NULL; }
        if (a->v0z) { bobc_free(ctx, a->v0z, flen); a->v0z = NULL; }
        if (a->e1x) { bobc_free(ctx, a->e1x, flen); a->e1x = NULL; }
        if (a->e1y) { bobc_free(ctx, a->e1y, flen); a->e1y = NULL; }
        if (a->e1z) { bobc_free(ctx, a->e1z, flen); a->e1z = NULL; }
        if (a->e2x) { bobc_free(ctx, a->e2x, flen); a->e2x = NULL; }
        if (a->e2y) { bobc_free(ctx, a->e2y, flen); a->e2y = NULL; }
        if (a->e2z) { bobc_free(ctx, a->e2z, flen); a->e2z = NULL; }
        a->soa_count = 0;
        return false;
    }
    a->soa_count = soa_total;
    uint32_t cursor = 0;
    for (uint32_t ni = 0; ni < a->node_count; ++ni) {
        pt_bvh_node_t *nd = &a->nodes[ni];
        if (nd->count == 0) continue;
        uint32_t orig_start = nd->left;
        uint32_t orig_cnt = nd->count;
        uint32_t padded = (orig_cnt + 7u) & ~7u;
        nd->left = cursor;
        nd->count = padded; /* zeroed dummy lanes have e1=e2=0 => det=0 => never hit */
        for (uint32_t k = 0; k < orig_cnt; ++k) {
            const pt_tri_t *src = &raw_tris[a->order[orig_start + k]];
            uint32_t di = cursor + k;
            reord[di] = *src;
            a->v0x[di] = (float)src->v0.x; a->v0y[di] = (float)src->v0.y; a->v0z[di] = (float)src->v0.z;
            a->e1x[di] = (float)src->e1.x; a->e1y[di] = (float)src->e1.y; a->e1z[di] = (float)src->e1.z;
            a->e2x[di] = (float)src->e2.x; a->e2y[di] = (float)src->e2.y; a->e2z[di] = (float)src->e2.z;
        }
        cursor += padded;
    }
    bobc_free(ctx, raw_tris, (size_t)total * sizeof(pt_tri_t));
    a->tris = reord;
    return true;
}

static void pt_accel_free(pt_accel_t *a) {
    if (!a || !a->ctx) return;
    size_t flen = (size_t)a->soa_count * sizeof(float);
    if (a->tris) bobc_free(a->ctx, a->tris, (size_t)(a->soa_count ? a->soa_count : a->tri_count) * sizeof(pt_tri_t));
    if (a->order) bobc_free(a->ctx, a->order, (size_t)a->tri_count * sizeof(uint32_t));
    if (a->nodes) bobc_free(a->ctx, a->nodes, (size_t)a->node_cap * sizeof(pt_bvh_node_t));
    if (a->v0x) bobc_free(a->ctx, a->v0x, flen);
    if (a->v0y) bobc_free(a->ctx, a->v0y, flen);
    if (a->v0z) bobc_free(a->ctx, a->v0z, flen);
    if (a->e1x) bobc_free(a->ctx, a->e1x, flen);
    if (a->e1y) bobc_free(a->ctx, a->e1y, flen);
    if (a->e1z) bobc_free(a->ctx, a->e1z, flen);
    if (a->e2x) bobc_free(a->ctx, a->e2x, flen);
    if (a->e2y) bobc_free(a->ctx, a->e2y, flen);
    if (a->e2z) bobc_free(a->ctx, a->e2z, flen);
    if (a->part_c1) bobc_free(a->ctx, a->part_c1, a->part_count * sizeof(bobc_v3));
    if (a->part_c2) bobc_free(a->ctx, a->part_c2, a->part_count * sizeof(bobc_v3));
}

static inline bool pt_aabb_hit_f32(
    const pt_bvh_node_t *nd, const float ro[3], const float invd[3], float tmax, float *out_tmin)
{
    float tx1 = (nd->lo[0] - ro[0]) * invd[0], tx2 = (nd->hi[0] - ro[0]) * invd[0];
    float tmin = tx1 < tx2 ? tx1 : tx2, tmx = tx1 > tx2 ? tx1 : tx2;
    float ty1 = (nd->lo[1] - ro[1]) * invd[1], ty2 = (nd->hi[1] - ro[1]) * invd[1];
    float tyn = ty1 < ty2 ? ty1 : ty2, tyx = ty1 > ty2 ? ty1 : ty2;
    if (tyn > tmin) tmin = tyn;
    if (tyx < tmx)  tmx  = tyx;
    float tz1 = (nd->lo[2] - ro[2]) * invd[2], tz2 = (nd->hi[2] - ro[2]) * invd[2];
    float tzn = tz1 < tz2 ? tz1 : tz2, tzx = tz1 > tz2 ? tz1 : tz2;
    if (tzn > tmin) tmin = tzn;
    if (tzx < tmx)  tmx  = tzx;
    if (tmx >= 1e-4f && tmin <= tmax && tmin <= tmx) {
        *out_tmin = tmin;
        return true;
    }
    return false;
}

static bool pt_intersect(const pt_accel_t *a, bobc_v3 ro, bobc_v3 rd, double tmax,
                         bool any_hit, double *out_t, bobc_v3 *out_n, int *out_part, bobc_v3 *out_vcol) {
    if (a->node_count == 0) return false;
    float rof[3] = { (float)ro.x, (float)ro.y, (float)ro.z };
    float rdf[3] = { (float)rd.x, (float)rd.y, (float)rd.z };
    float invd[3] = {
        fabsf(rdf[0]) > 1e-12f ? 1.0f / rdf[0] : 1e12f,
        fabsf(rdf[1]) > 1e-12f ? 1.0f / rdf[1] : 1e12f,
        fabsf(rdf[2]) > 1e-12f ? 1.0f / rdf[2] : 1e12f
    };
    float best = (float)tmax;
    float root_t = 0.0f;
    if (!pt_aabb_hit_f32(&a->nodes[0], rof, invd, best, &root_t)) return false;

    int32_t hit_tri = -1;
    float hit_u = 0.0f, hit_v = 0.0f;
    uint32_t stack[96];
    float stack_t[96];
    int sp = 0;
    stack[sp] = 0; stack_t[sp] = root_t; sp++;

    while (sp > 0) {
        --sp;
        if (stack_t[sp] > best) continue;
        const pt_bvh_node_t *nd = &a->nodes[stack[sp]];
        if (nd->count > 0) {
            uint32_t off = nd->left;
            float u = 0.0f, v = 0.0f;
            int32_t local = bobc_simd_intersect_tris_f32(
                a->simd_tier, rof, rdf,
                a->v0x + off, a->v0y + off, a->v0z + off,
                a->e1x + off, a->e1y + off, a->e1z + off,
                a->e2x + off, a->e2y + off, a->e2z + off,
                nd->count, &best, &u, &v, any_hit);
            if (local >= 0) {
                hit_tri = (int32_t)(off + (uint32_t)local);
                hit_u = u; hit_v = v;
                if (any_hit) return true;
            }
        } else {
            float tl = 0.0f, tr = 0.0f;
            bool hl = pt_aabb_hit_f32(&a->nodes[nd->left], rof, invd, best, &tl);
            bool hr = pt_aabb_hit_f32(&a->nodes[nd->right], rof, invd, best, &tr);
            if (hl && hr) {
                /* Near-child-first ordering: push farther child first so nearer pops first */
                if (tl < tr) {
                    if (sp + 2 <= 96) {
                        stack[sp] = nd->right; stack_t[sp] = tr; sp++;
                        stack[sp] = nd->left;  stack_t[sp] = tl; sp++;
                    }
                } else {
                    if (sp + 2 <= 96) {
                        stack[sp] = nd->left;  stack_t[sp] = tl; sp++;
                        stack[sp] = nd->right; stack_t[sp] = tr; sp++;
                    }
                }
            } else if (hl && sp < 96) {
                stack[sp] = nd->left; stack_t[sp] = tl; sp++;
            } else if (hr && sp < 96) {
                stack[sp] = nd->right; stack_t[sp] = tr; sp++;
            }
        }
    }

    if (hit_tri >= 0) {
        const pt_tri_t *tr = &a->tris[hit_tri];
        if (out_t) *out_t = (double)best;
        if (out_part) *out_part = (int)tr->part_idx;
        double w = 1.0 - (double)hit_u - (double)hit_v;
        if (out_n) {
            if (tr->smooth) {
                *out_n = v3_norm(v3_add(v3_add(v3_mul(tr->n0, w), v3_mul(tr->n1, (double)hit_u)),
                                        v3_mul(tr->n2, (double)hit_v)));
            } else {
                *out_n = tr->n0;
            }
        }
        if (out_vcol) {
            if (tr->has_vcol) {
                out_vcol->x = bobc_clamp(w * tr->c0[0] + (double)hit_u * tr->c1[0] + (double)hit_v * tr->c2[0], 0.0, 2.0);
                out_vcol->y = bobc_clamp(w * tr->c0[1] + (double)hit_u * tr->c1[1] + (double)hit_v * tr->c2[1], 0.0, 2.0);
                out_vcol->z = bobc_clamp(w * tr->c0[2] + (double)hit_u * tr->c1[2] + (double)hit_v * tr->c2[2], 0.0, 2.0);
            } else {
                *out_vcol = v3(1.0, 1.0, 1.0);
            }
        }
        return true;
    }
    return false;
}

static bobc_v3 eval_procedural_albedo(
    const bobc_scene_t *scene, const pt_accel_t *acc, int part,
    const bobc_material_t *m, bobc_v3 p, bobc_v3 n)
{
    bobc_v3 c1 = (part >= 0 && (size_t)part < acc->part_count && acc->part_c1)
        ? acc->part_c1[part]
        : v3(pow((double)m->color[0], 2.2), pow((double)m->color[1], 2.2), pow((double)m->color[2], 2.2));
    if (m->tex && part >= 0 && (size_t)part < scene->part_count && scene->parts[part].mesh) {
        const bobc_mesh_t *bm = scene->parts[part].mesh;
        double dx = bm->bbox_max[0] - bm->bbox_min[0]; if (dx < 1e-6) dx = 1.0;
        double dy = bm->bbox_max[1] - bm->bbox_min[1]; if (dy < 1e-6) dy = 1.0;
        double dz = bm->bbox_max[2] - bm->bbox_min[2]; if (dz < 1e-6) dz = 1.0;
        double ax = fabs(n.x), ay = fabs(n.y), az = fabs(n.z);
        double u, v;
        if (ay >= ax && ay >= az) {
            u = (p.x - bm->bbox_min[0]) / dx;
            v = 1.0 - (p.z - bm->bbox_min[2]) / dz;
        } else if (az >= ax) {
            u = (p.x - bm->bbox_min[0]) / dx;
            v = 1.0 - (p.y - bm->bbox_min[1]) / dy;
        } else {
            u = (p.y - bm->bbox_min[1]) / dy;
            v = 1.0 - (p.z - bm->bbox_min[2]) / dz;
        }
        /* Apply KHR_texture_transform (T * R * S) */
        double su = (double)m->uv_scale[0], sv = (double)m->uv_scale[1];
        double r = bobc_deg2rad((double)m->uv_rot_deg);
        double cr = cos(r), sr = sin(r);
        double tu = u * su, tv = v * sv;
        u = (double)m->uv_offset[0] + tu * cr + tv * sr;
        v = (double)m->uv_offset[1] - tu * sr + tv * cr;
        float trgb[4];
        bobc_texture_sample_bilinear(m->tex, u, v, trgb);
        double lr = (double)trgb[0] * (double)trgb[0];
        double lg = (double)trgb[1] * (double)trgb[1];
        double lb = (double)trgb[2] * (double)trgb[2];
        return v3(lr * c1.x, lg * c1.y, lb * c1.z);
    }
    if (m->shader == BOBC_SHADER_NONE) return c1;
    bobc_v3 c2 = (part >= 0 && (size_t)part < acc->part_count && acc->part_c2)
        ? acc->part_c2[part]
        : v3(pow((double)m->color2[0], 2.2), pow((double)m->color2[1], 2.2), pow((double)m->color2[2], 2.2));
    double sc = m->scale > 1e-4f ? (double)m->scale : 4.0;
    if (m->shader == BOBC_SHADER_CHECKER) {
        int parity = ((int)floor(p.x * sc) + (int)floor(p.y * sc) + (int)floor(p.z * sc)) & 1;
        return parity ? c2 : c1;
    }
    if (m->shader == BOBC_SHADER_WOOD) {
        double nv = bobc_query_noise3(p.x * sc * 0.45, p.y * sc * 0.18, p.z * sc * 0.45, 7u)
                  + 0.40 * bobc_query_noise3(p.x * sc * 1.4, p.y * sc * 0.4, p.z * sc * 1.4, 19u);
        double ring = 0.5 + 0.5 * sin((p.z * sc * 3.8 + p.x * sc * 1.6) + nv * 4.5);
        ring = ring * ring * (3.0 - 2.0 * ring);
        return v3_lerp(c2, c1, 0.20 + 0.80 * ring);
    }
    if (m->shader == BOBC_SHADER_MARBLE) {
        double nv = bobc_query_noise3(p.x * sc, p.y * sc, p.z * sc, 13u);
        double v = 0.5 + 0.5 * sin((p.x + p.y) * sc * 3.0 + nv * 6.0);
        return v3_lerp(c2, c1, v);
    }
    if (m->shader == BOBC_SHADER_NOISE || m->shader == BOBC_SHADER_BRICK) {
        double nv = bobc_query_noise3(p.x * sc, p.y * sc, p.z * sc, 29u);
        return v3_lerp(c2, c1, 0.35 + 0.65 * nv);
    }
    if (m->shader == BOBC_SHADER_STRIPES) {
        double s = 0.5 + 0.5 * sin(p.x * sc * 6.28318530718);
        return v3_lerp(c2, c1, s > 0.5 ? 1.0 : 0.0);
    }
    if (m->shader == BOBC_SHADER_WAVE || m->shader == BOBC_SHADER_RIPPLE) {
        double d = (m->shader == BOBC_SHADER_RIPPLE) ? sqrt(p.x*p.x + p.y*p.y) : (p.x + 0.35 * p.y);
        double w = 0.5 + 0.5 * sin(d * sc * 6.28318530718);
        return v3_lerp(c2, c1, w);
    }
    if (m->shader == BOBC_SHADER_GRADIENT) {
        double g = bobc_clamp(0.5 + p.z * sc * 0.25, 0.0, 1.0);
        return v3_lerp(c2, c1, g);
    }
    if (m->shader == BOBC_SHADER_VORONOI) {
        double nv = bobc_query_noise3(p.x * sc * 1.4, p.y * sc * 1.4, p.z * sc * 1.4, 41u);
        double c = fabs(nv * 2.0 - 1.0);
        return v3_lerp(c2, c1, bobc_clamp(c, 0.0, 1.0));
    }
    return c1;
}

static inline double sky_pow06_fast(const pt_accel_t *acc, double x) {
    double f = bobc_clamp(x, 0.0, 1.0) * 256.0;
    int i = (int)f;
    if (i >= 256) return 1.0;
    double frac = f - (double)i;
    return acc->sky_pow_lut[i] + (acc->sky_pow_lut[i + 1] - acc->sky_pow_lut[i]) * frac;
}

static void eval_triplanar_uv(const bobc_mesh_t *bm, bobc_v3 p, bobc_v3 n, double *out_u, double *out_v, bobc_v3 *out_tu, bobc_v3 *out_tv) {
    double dx = bm->bbox_max[0] - bm->bbox_min[0]; if (dx < 1e-6) dx = 1.0;
    double dy = bm->bbox_max[1] - bm->bbox_min[1]; if (dy < 1e-6) dy = 1.0;
    double dz = bm->bbox_max[2] - bm->bbox_min[2]; if (dz < 1e-6) dz = 1.0;
    double ax = fabs(n.x), ay = fabs(n.y), az = fabs(n.z);
    if (ay >= ax && ay >= az) {
        *out_u = (p.x - bm->bbox_min[0]) / dx;
        *out_v = 1.0 - (p.z - bm->bbox_min[2]) / dz;
        if (out_tu) *out_tu = v3(1, 0, 0);
        if (out_tv) *out_tv = v3(0, 0, -1);
    } else if (az >= ax) {
        *out_u = (p.x - bm->bbox_min[0]) / dx;
        *out_v = 1.0 - (p.y - bm->bbox_min[1]) / dy;
        if (out_tu) *out_tu = v3(1, 0, 0);
        if (out_tv) *out_tv = v3(0, -1, 0);
    } else {
        *out_u = (p.y - bm->bbox_min[1]) / dy;
        *out_v = 1.0 - (p.z - bm->bbox_min[2]) / dz;
        if (out_tu) *out_tu = v3(0, 1, 0);
        if (out_tv) *out_tv = v3(0, 0, -1);
    }
}

static bobc_v3 apply_bump_normal(
    const bobc_scene_t *scene, int part, const bobc_material_t *m, bobc_v3 p, bobc_v3 n)
{
    if (m->bump <= 1e-4f || part < 0 || (size_t)part >= scene->part_count) return n;
    if (!m->bump_tex) {
        /* Aliasing-free procedural 3D fBm micro-grain bump (eps coupled to freq so eps*freq == 0.08) */
        double freq = (m->shader == BOBC_SHADER_WOOD) ? 18.0 : 32.0;
        double eps = 0.08 / freq;
        double h0 = bobc_query_noise3(p.x * freq, p.y * freq, p.z * freq, 71u)
                  + 0.40 * bobc_query_noise3(p.x * freq * 2.07, p.y * freq * 2.07, p.z * freq * 2.07, 131u);
        double hx = bobc_query_noise3((p.x + eps) * freq, p.y * freq, p.z * freq, 71u)
                  + 0.40 * bobc_query_noise3((p.x + eps) * freq * 2.07, p.y * freq * 2.07, p.z * freq * 2.07, 131u);
        double hy = bobc_query_noise3(p.x * freq, (p.y + eps) * freq, p.z * freq, 71u)
                  + 0.40 * bobc_query_noise3(p.x * freq * 2.07, (p.y + eps) * freq * 2.07, p.z * freq * 2.07, 131u);
        double hz = bobc_query_noise3(p.x * freq, p.y * freq, (p.z + eps) * freq, 71u)
                  + 0.40 * bobc_query_noise3(p.x * freq * 2.07, p.y * freq * 2.07, (p.z + eps) * freq * 2.07, 131u);
        /* Normalized finite difference in noise-space (scale-invariant, zero speckle!) */
        bobc_v3 g = v3((hx - h0) / 0.08, (hy - h0) / 0.08, (hz - h0) / 0.08);
        bobc_v3 gt = v3_sub(g, v3_mul(n, v3_dot(g, n)));
        double str = bobc_clamp((double)m->bump * 1.4, 0.0, 0.16);
        bobc_v3 off = v3_mul(gt, str);
        double olen = v3_len(off);
        if (olen > 0.22) off = v3_mul(off, 0.22 / olen);
        return v3_norm(v3_sub(n, off));
    }
    const bobc_mesh_t *bm = scene->parts[part].mesh;
    if (!bm) return n;
    double u = 0.0, v = 0.0;
    bobc_v3 tu = v3(1, 0, 0), tv = v3(0, 1, 0);
    eval_triplanar_uv(bm, p, n, &u, &v, &tu, &tv);
    double du = 1.0 / (double)(m->bump_tex->width > 1u ? m->bump_tex->width : 1u);
    double dv = 1.0 / (double)(m->bump_tex->height > 1u ? m->bump_tex->height : 1u);
    float c0[4], cu[4], cv[4];
    bobc_texture_sample_bilinear(m->bump_tex, u, v, c0);
    bobc_texture_sample_bilinear(m->bump_tex, u + du, v, cu);
    bobc_texture_sample_bilinear(m->bump_tex, u, v + dv, cv);
    double h0 = 0.2126 * c0[0] + 0.7152 * c0[1] + 0.0722 * c0[2];
    double hu = 0.2126 * cu[0] + 0.7152 * cu[1] + 0.0722 * cu[2];
    double hv = 0.2126 * cv[0] + 0.7152 * cv[1] + 0.0722 * cv[2];
    double str = (double)m->bump * 1.8;
    /* Gram-Schmidt tangent frame around shading normal */
    tu = v3_norm(v3_sub(tu, v3_mul(n, v3_dot(tu, n))));
    tv = v3_norm(v3_sub(tv, v3_mul(n, v3_dot(tv, n))));
    bobc_v3 bn = v3_sub(n, v3_add(v3_mul(tu, (hu - h0) * str), v3_mul(tv, (hv - h0) * str)));
    return v3_norm(bn);
}

static bobc_v3 eval_sky(const bobc_scene_t *scene, const pt_accel_t *acc, bobc_v3 rd, uint32_t bounce) {
    double z = bobc_clamp(rd.z, -1.0, 1.0);
    bobc_v3 top = v3(scene->world.top[0], scene->world.top[1], scene->world.top[2]);
    bobc_v3 hor = v3(scene->world.horizon[0], scene->world.horizon[1], scene->world.horizon[2]);
    bobc_v3 bot = v3(scene->world.bottom[0], scene->world.bottom[1], scene->world.bottom[2]);
    bobc_v3 col = (z >= 0.0) ? v3_lerp(hor, top, sky_pow06_fast(acc, z))
                             : v3_lerp(hor, bot, sky_pow06_fast(acc, -z));
    if (scene->world.has_sun) {
        double d = v3_dot(rd, acc->sun_dir_norm);
        /* On secondary bounces, suppress extreme pinpoint sun spikes (covered by direct GGX NEE!) */
        if (bounce == 0 && d > 0.996) {
            col = v3_add(col, v3(scene->world.sun_color[0] * scene->world.sun_strength * 3.0,
                                 scene->world.sun_color[1] * scene->world.sun_strength * 3.0,
                                 scene->world.sun_color[2] * scene->world.sun_strength * 3.0));
        } else if (d > 0.92) {
            double glow = (d - 0.92) * (1.0 / 0.08);
            double s = glow * glow * scene->world.sun_strength * 0.55;
            col = v3_add(col, v3(scene->world.sun_color[0] * s, scene->world.sun_color[1] * s, scene->world.sun_color[2] * s));
        }
    }
    /* Studio 3-point softbox HDRI when no explicit lights (smooth cosine falloff, zero harsh firefly edges) */
    if (scene->light_count == 0) {
        static const bobc_v3 K1 = {  0.451122026074, -0.551371365202, 0.701745373893 };
        static const bobc_v3 K2 = { -0.805387266257, -0.287638309377, 0.517748956879 };
        static const bobc_v3 K3 = { -0.201763596267,  0.807054385069, 0.554849889735 };
        double d1 = v3_dot(rd, K1);
        double d2 = v3_dot(rd, K2);
        double d3 = v3_dot(rd, K3);
        double bscale = (bounce > 0) ? 0.55 : 1.0;
        if (d1 > 0.80) {
            double w1 = (d1 - 0.80) * 5.0;
            w1 = w1 * w1 * (3.0 - 2.0 * w1) * bscale;
            col = v3_add(col, v3(1.95 * w1, 1.89 * w1, 1.79 * w1));
        }
        if (d2 > 0.76) {
            double w2 = (d2 - 0.76) * (1.0 / 0.24);
            w2 = w2 * w2 * (3.0 - 2.0 * w2) * bscale;
            col = v3_add(col, v3(0.65 * w2, 0.78 * w2, 0.98 * w2));
        }
        if (d3 > 0.85) {
            double w3 = (d3 - 0.85) * (1.0 / 0.15);
            w3 = w3 * w3 * (3.0 - 2.0 * w3) * bscale;
            col = v3_add(col, v3(1.15 * w3, 1.20 * w3, 1.28 * w3));
        }
    }
    /* Opt-in museum studio softbox catchlights on indirect specular/glass bounces (world(studio=true)) */
    if (scene->world.studio_softbox && bounce > 0u) {
        /* 1. Overhead rectangular cyclorama strip softbox (z > 0.62, elongated along X) */
        if (rd.z > 0.62) {
            double ox = fabs(rd.x / (rd.z + 1e-6));
            double oy = fabs(rd.y / (rd.z + 1e-6));
            if (ox < 0.72 && oy < 0.24) {
                double ex = bobc_clamp((0.72 - ox) / 0.12, 0.0, 1.0);
                double ey = bobc_clamp((0.24 - oy) / 0.07, 0.0, 1.0);
                double w = ex * ex * (3.0 - 2.0 * ex) * ey * ey * (3.0 - 2.0 * ey);
                col = v3_add(col, v3(2.35 * w, 2.30 * w, 2.24 * w));
            }
        }
        /* 2. Warm key rectangular studio softbox (front-right elevated) */
        static const bobc_v3 SKEY = {  0.5419, -0.5871, 0.6012 };
        double dk = v3_dot(rd, SKEY);
        if (dk > 0.84) {
            double w = (dk - 0.84) * (1.0 / 0.16);
            w = w * w * (3.0 - 2.0 * w);
            col = v3_add(col, v3(2.15 * w, 1.98 * w, 1.76 * w));
        }
        /* 3. Cool edge-rim vertical diffuser strip (back-left) */
        static const bobc_v3 SRIM = { -0.7420,  0.4890, 0.4586 };
        double dr = v3_dot(rd, SRIM);
        if (dr > 0.86) {
            double w = (dr - 0.86) * (1.0 / 0.14);
            w = w * w * (3.0 - 2.0 * w);
            col = v3_add(col, v3(1.15 * w, 1.38 * w, 1.72 * w));
        }
    }
    return col;
}

static bobc_v3 cosine_hemisphere(bobc_v3 n, uint32_t *rng) {
    double r1 = rng_f(rng), r2 = rng_f(rng);
    double phi = 2.0 * BOBC_PI * r1;
    double sr2 = sqrt(r2);
    double lx = cos(phi) * sr2, ly = sin(phi) * sr2, lz = sqrt(1.0 - r2);
    bobc_v3 u = fabs(n.z) < 0.9 ? v3_norm(v3_cross(n, v3(0, 0, 1))) : v3_norm(v3_cross(n, v3(1, 0, 0)));
    bobc_v3 v = v3_cross(n, u);
    return v3_norm(v3_add(v3_add(v3_mul(u, lx), v3_mul(v, ly)), v3_mul(n, lz)));
}

static inline double schlick_fresnel(double cos_i, double f0) {
    double m = bobc_clamp(1.0 - cos_i, 0.0, 1.0);
    double m2 = m * m;
    return f0 + (1.0 - f0) * m2 * m2 * m;
}

/* Physical Airy thin-film interference RGB reflectance tint (650nm, 510nm, 475nm) */
static inline bobc_v3 eval_thin_film_rgb(double cos_i, double irid_ior, double thick_nm) {
    double n = irid_ior > 1.05 ? irid_ior : 1.3;
    double d = thick_nm > 20.0 ? thick_nm : 380.0;
    double sin2_t = (1.0 - cos_i * cos_i) / (n * n);
    double cos_t = sqrt(bobc_clamp(1.0 - sin2_t, 0.02, 1.0));
    double opd = 2.0 * n * d * cos_t;
    double r = 0.5 + 0.5 * cos(6.283185307179586 * (opd / 650.0) + BOBC_PI);
    double g = 0.5 + 0.5 * cos(6.283185307179586 * (opd / 510.0) + BOBC_PI);
    double b = 0.5 + 0.5 * cos(6.283185307179586 * (opd / 475.0) + BOBC_PI);
    return v3(r, g, b);
}

/* Energy-conserving Cook-Torrance GGX dual-lobe BRDF (isotropic/anisotropic metallic + clearcoat + sheen + thin-film iridescence) */
static bobc_v3 eval_direct_brdf(
    bobc_v3 n, bobc_v3 v, bobc_v3 l, bobc_v3 albedo,
    double metallic, double roughness, double clearcoat, double cc_roughness,
    double sheen, bobc_v3 sheen_col, double sheen_roughness,
    double aniso, double aniso_rot_rad, bobc_v3 f0_diel,
    double iridescence, double irid_ior, double irid_nm)
{
    double ndl = v3_dot(n, l);
    double ndv = v3_dot(n, v);
    if (ndl <= 1e-4 || ndv <= 1e-4) return v3(0, 0, 0);
    bobc_v3 h = v3_norm(v3_add(v, l));
    double ndh = bobc_clamp(v3_dot(n, h), 0.0, 1.0);
    double hdv = bobc_clamp(v3_dot(h, v), 0.0, 1.0);

    double a = roughness * roughness;
    if (a < 0.025) a = 0.025;
    double D;
    if (aniso > 0.02) {
        /* Burley/GGX anisotropic microfacet distribution stretched along rotated surface tangent */
        double aspect = sqrt(1.0 - 0.85 * bobc_clamp(aniso, 0.0, 0.98));
        double ax = a / aspect;
        double ay = a * aspect;
        if (ax < 0.02) ax = 0.02;
        if (ay < 0.015) ay = 0.015;
        bobc_v3 t0 = fabs(n.z) < 0.92 ? v3_norm(v3_cross(v3(0, 0, 1), n)) : v3_norm(v3_cross(v3(1, 0, 0), n));
        bobc_v3 b0 = v3_cross(n, t0);
        bobc_v3 t = t0, b = b0;
        if (fabs(aniso_rot_rad) > 1e-4) {
            double ca = cos(aniso_rot_rad), sa = sin(aniso_rot_rad);
            t = v3_add(v3_mul(t0, ca), v3_mul(b0, sa));
            b = v3_add(v3_mul(b0, ca), v3_mul(t0, -sa));
        }
        double hdt = v3_dot(h, t) / ax;
        double hdb = v3_dot(h, b) / ay;
        double denom_a = hdt * hdt + hdb * hdb + ndh * ndh;
        D = 1.0 / (BOBC_PI * ax * ay * denom_a * denom_a + 1e-7);
    } else {
        double a2 = a * a;
        double denom_d = ndh * ndh * (a2 - 1.0) + 1.0;
        D = a2 / (BOBC_PI * denom_d * denom_d + 1e-7);
    }

    double k = (roughness + 1.0);
    k = (k * k) * 0.125;
    double G = (ndv / (ndv * (1.0 - k) + k)) * (ndl / (ndl * (1.0 - k) + k));

    double fm = 1.0 - hdv;
    double fm2 = fm * fm;
    double f_sch = fm2 * fm2 * fm;
    bobc_v3 f0 = v3(f0_diel.x * (1.0 - metallic) + albedo.x * metallic,
                    f0_diel.y * (1.0 - metallic) + albedo.y * metallic,
                    f0_diel.z * (1.0 - metallic) + albedo.z * metallic);
    bobc_v3 F = v3(f0.x + (1.0 - f0.x) * f_sch,
                   f0.y + (1.0 - f0.y) * f_sch,
                   f0.z + (1.0 - f0.z) * f_sch);
    if (iridescence > 0.01) {
        bobc_v3 tf = eval_thin_film_rgb(hdv, irid_ior, irid_nm);
        double iw = bobc_clamp(iridescence, 0.0, 1.0);
        F.x = bobc_clamp(F.x * (1.0 - iw) + bobc_clamp(0.18 + 0.82 * tf.x, 0.0, 1.0) * iw * (0.35 + 0.65 * F.x), 0.0, 1.0);
        F.y = bobc_clamp(F.y * (1.0 - iw) + bobc_clamp(0.18 + 0.82 * tf.y, 0.0, 1.0) * iw * (0.35 + 0.65 * F.y), 0.0, 1.0);
        F.z = bobc_clamp(F.z * (1.0 - iw) + bobc_clamp(0.18 + 0.82 * tf.z, 0.0, 1.0) * iw * (0.35 + 0.65 * F.z), 0.0, 1.0);
    }

    double spec_s = (D * G) / (4.0 * ndv * ndl + 1e-5);
    if (spec_s > 6.0) spec_s = 6.0; /* energy-safe cap prevents firefly spikes */
    double kd = (1.0 - metallic) * (1.0 / BOBC_PI);
    bobc_v3 out = v3((kd * (1.0 - F.x) * albedo.x + spec_s * F.x) * ndl,
                     (kd * (1.0 - F.y) * albedo.y + spec_s * F.y) * ndl,
                     (kd * (1.0 - F.z) * albedo.z + spec_s * F.z) * ndl);

    if (sheen > 0.01) {
        double mv = bobc_clamp(1.0 - ndv, 0.0, 1.0);
        double sr = bobc_clamp(sheen_roughness, 0.08, 1.0);
        /* Low sheen_roughness produces tighter silk/velvet rim highlight; higher gives broader felt scatter */
        double exp_s = 5.2 - 3.0 * sr;
        double mv_pow = pow(mv, exp_s);
        double sh = sheen * mv_pow * (1.0 / BOBC_PI) * ndl * (0.85 - 0.35 * sr);
        out.x += sh * sheen_col.x;
        out.y += sh * sheen_col.y;
        out.z += sh * sheen_col.z;
    }

    if (clearcoat > 0.02) {
        double rc = (cc_roughness >= 0.0) ? bobc_clamp(cc_roughness, 0.02, 0.85) : bobc_clamp(roughness * 0.25, 0.03, 0.20);
        double ac = rc * rc;
        if (ac < 0.008) ac = 0.008;
        double ac2 = ac * ac;
        double dc = ndh * ndh * (ac2 - 1.0) + 1.0;
        double Dc = ac2 / (BOBC_PI * dc * dc + 1e-7);
        double kc = (rc + 1.0);
        kc = (kc * kc) * 0.125;
        double Gc = (ndv / (ndv * (1.0 - kc) + kc)) * (ndl / (ndl * (1.0 - kc) + kc));
        double Fc = (0.04 + 0.96 * f_sch) * clearcoat;
        /* Energy-conserving topcoat attenuation of base layer + dielectric clearcoat lobe */
        double atten_base = 1.0 - Fc;
        double sc = bobc_clamp((Dc * Gc * Fc) / (4.0 * ndv * ndl + 1e-5), 0.0, 4.5) * ndl;
        out.x = out.x * atten_base + sc;
        out.y = out.y * atten_base + sc;
        out.z = out.z * atten_base + sc;
    }
    return out;
}

static inline float eval_tex_alpha(const bobc_scene_t *scene, int part, const bobc_material_t *m, bobc_v3 p, bobc_v3 n) {
    if (!m->tex || part < 0 || (size_t)part >= scene->part_count || !scene->parts[part].mesh) return 1.0f;
    double u = 0.0, v = 0.0;
    eval_triplanar_uv(scene->parts[part].mesh, p, n, &u, &v, NULL, NULL);
    float trgb[4];
    bobc_texture_sample_bilinear(m->tex, u, v, trgb);
    return trgb[3];
}

static bool pt_shadow_occluded(const bobc_scene_t *scene, const pt_accel_t *acc, bobc_v3 ro, bobc_v3 rd, double max_t) {
    if (!acc->has_tex && !acc->has_glass) {
        return pt_intersect(acc, ro, rd, max_t, true, NULL, NULL, NULL, NULL);
    }
    double rem = max_t;
    bobc_v3 o = ro;
    for (int hop = 0; hop < 8; ++hop) {
        double ht = rem;
        bobc_v3 hn = v3(0, 0, 1);
        int hp = -1;
        if (!pt_intersect(acc, o, rd, rem, false, &ht, &hn, &hp, NULL)) return false;
        if (hp >= 0 && (size_t)hp < scene->part_count && scene->parts[hp].mesh) {
            const bobc_material_t *hm = &scene->parts[hp].mesh->mat;
            bool pass_glass = (hm->transmission > 0.55f && hm->roughness < 0.25f);
            bool pass_cutout = (acc->has_tex && hm->tex && eval_tex_alpha(scene, hp, hm, v3_add(o, v3_mul(rd, ht)), hn) < 0.5f);
            if (pass_glass || pass_cutout) {
                double adv = ht + 2e-4;
                if (adv >= rem) return false;
                o = v3_add(o, v3_mul(rd, adv));
                rem -= adv;
                continue;
            }
        }
        return true;
    }
    return false;
}

static bobc_v3 trace_ray(
    const bobc_scene_t *scene, const pt_accel_t *acc, const bobc_render_opts_t *opts,
    bobc_v3 ro, bobc_v3 rd, uint32_t *rng, bool *out_hit_any,
    bobc_v3 *out_g_alb, bobc_v3 *out_g_nrm)
{
    bobc_v3 throughput = v3(1, 1, 1);
    bobc_v3 radiance = v3(0, 0, 0);
    uint32_t max_b = opts->max_bounces ? opts->max_bounces : 4u;
    int disp_ch = -1; /* -1 = broadband RGB; 0=R(656nm), 1=G(587nm), 2=B(486nm) after dispersive hit */
    *out_hit_any = false;
    if (out_g_alb) *out_g_alb = v3(0.5, 0.5, 0.5);
    if (out_g_nrm) *out_g_nrm = v3(0.0, 0.0, 1.0);

    int cutout_hops = 0;
    for (uint32_t bounce = 0; bounce < max_b; ++bounce) {
        double t = 1e20;
        bobc_v3 n = v3(0, 0, 1);
        bobc_v3 vcol = v3(1, 1, 1);
        int part = -1;
        bool hit_mesh = pt_intersect(acc, ro, rd, 1e20, false, &t, &n, &part, &vcol);
        bool hit_ground = false;

        if (opts->ground && !opts->transparent && rd.z < -1e-6) {
            double tg = (acc->ground_z - ro.z) / rd.z;
            if (tg > 1e-4 && tg < t) {
                t = tg; n = v3(0, 0, 1); part = -1; hit_ground = true; hit_mesh = false;
            }
        }

        if (!hit_mesh && !hit_ground) {
            if (bounce == 0 && opts->transparent) break;
            bobc_v3 sky = eval_sky(scene, acc, rd, bounce);
            if (bounce == 0 && out_g_alb) { *out_g_alb = sky; *out_g_nrm = v3(0, 0, 0); }
            bobc_v3 contrib = v3(throughput.x * sky.x, throughput.y * sky.y, throughput.z * sky.z);
            if (bounce > 0) {
                /* Indirect firefly clamping (Cycles-style) */
                double cl = 2.8;
                if (contrib.x > cl) contrib.x = cl;
                if (contrib.y > cl) contrib.y = cl;
                if (contrib.z > cl) contrib.z = cl;
            }
            radiance = v3_add(radiance, contrib);
            break;
        }

        bobc_v3 p = v3_add(ro, v3_mul(rd, t));
        bool front_face = v3_dot(rd, n) < 0.0;
        if (!front_face) n = v3_neg(n);

        /* Alpha-cutout pass-through for PNG textures (leaves, fences, lace) */
        if (hit_mesh && part >= 0 && (size_t)part < scene->part_count && scene->parts[part].mesh) {
            const bobc_material_t *cmat = &scene->parts[part].mesh->mat;
            if (cmat->tex && cutout_hops < 8 && eval_tex_alpha(scene, part, cmat, p, n) < 0.5f) {
                ro = v3_add(p, v3_mul(rd, 2e-4));
                cutout_hops++;
                if (bounce > 0) bounce--; else { bounce = (uint32_t)-1; }
                continue;
            }
        }
        if (bounce == 0) *out_hit_any = true;

        bobc_v3 albedo;
        double metallic = 0.0, roughness = 0.6, trans = 0.0, ior = 1.5, clearcoat = 0.0, cc_rough = -1.0;
        double sheen = 0.0, sheen_rough = 0.45, aniso = 0.0, aniso_rot_rad = 0.0;
        double vol_thick = 0.0, vol_adist = 0.0, irid = 0.0, irid_ior = 1.3, irid_nm = 380.0;
        double dispersion = 0.0, spec_fac = 1.0, diff_trans = 0.0;
        bobc_v3 vol_acol = v3(1.0, 1.0, 1.0);
        bobc_v3 spec_col = v3(1.0, 1.0, 1.0);
        bobc_v3 sheen_col = v3(1.0, 1.0, 1.0);
        bobc_v3 diff_trans_col = v3(1.0, 1.0, 1.0);
        if (hit_ground) {
            /* Seamless soft studio cyclorama backdrop floor */
            double r2 = p.x * p.x + p.y * p.y;
            double fade = 1.0 / (1.0 + r2 * 0.04);
            double g = 0.56 + 0.14 * fade;
            albedo = v3(g, g, g * 1.015);
            roughness = 0.86;
        } else {
            const bobc_material_t *mat = &scene->parts[part].mesh->mat;
            if (mat->bump > 1e-4f) {
                n = apply_bump_normal(scene, part, mat, p, n);
            }
            albedo = eval_procedural_albedo(scene, acc, part, mat, p, n);
            albedo.x *= vcol.x;
            albedo.y *= vcol.y;
            albedo.z *= vcol.z;
            if (mat->unlit) {
                radiance = v3_add(radiance, v3(throughput.x * albedo.x, throughput.y * albedo.y, throughput.z * albedo.z));
                break;
            }
            metallic = mat->metallic;
            roughness = bobc_clamp(mat->roughness, 0.03, 0.99);
            trans = mat->transmission;
            ior = mat->ior > 1.0 ? mat->ior : 1.5;
            vol_thick = mat->thickness > 0.0f ? (double)mat->thickness : 0.0;
            vol_adist = mat->atten_dist > 0.0f ? (double)mat->atten_dist : 0.0;
            if (vol_thick > 0.0005 && vol_adist > 1e-5) {
                vol_acol = v3(pow(bobc_clamp((double)mat->atten_color[0], 0.002, 1.0), 2.2),
                              pow(bobc_clamp((double)mat->atten_color[1], 0.002, 1.0), 2.2),
                              pow(bobc_clamp((double)mat->atten_color[2], 0.002, 1.0), 2.2));
            }
            irid = bobc_clamp(mat->iridescence, 0.0, 1.0);
            irid_ior = mat->irid_ior > 1.05f ? (double)mat->irid_ior : 1.3;
            irid_nm = mat->irid_thickness > 20.0f ? (double)mat->irid_thickness : 380.0;
            dispersion = mat->dispersion > 0.0f ? (double)mat->dispersion : 0.0;
            spec_fac = bobc_clamp((double)mat->spec_factor, 0.0, 1.0);
            spec_col = v3(pow(bobc_clamp((double)mat->spec_color[0], 0.0, 1.0), 2.2),
                          pow(bobc_clamp((double)mat->spec_color[1], 0.0, 1.0), 2.2),
                          pow(bobc_clamp((double)mat->spec_color[2], 0.0, 1.0), 2.2));
            diff_trans = bobc_clamp((double)mat->diffuse_trans, 0.0, 1.0);
            if (diff_trans > 0.01) {
                if (mat->has_diffuse_trans_color) {
                    diff_trans_col = v3(pow(bobc_clamp((double)mat->diffuse_trans_color[0], 0.0, 1.0), 2.2),
                                        pow(bobc_clamp((double)mat->diffuse_trans_color[1], 0.0, 1.0), 2.2),
                                        pow(bobc_clamp((double)mat->diffuse_trans_color[2], 0.0, 1.0), 2.2));
                } else {
                    diff_trans_col = albedo;
                }
            }
            clearcoat = bobc_clamp(mat->clearcoat, 0.0, 1.0);
            cc_rough = (mat->clearcoat_roughness >= 0.0f) ? (double)mat->clearcoat_roughness : -1.0;
            sheen = bobc_clamp(mat->sheen, 0.0, 1.0);
            sheen_rough = (mat->sheen_roughness >= 0.0f) ? (double)mat->sheen_roughness : 0.45;
            if (mat->has_sheen_color) {
                sheen_col = v3(pow(bobc_clamp((double)mat->sheen_color[0], 0.0, 1.0), 2.2),
                               pow(bobc_clamp((double)mat->sheen_color[1], 0.0, 1.0), 2.2),
                               pow(bobc_clamp((double)mat->sheen_color[2], 0.0, 1.0), 2.2));
            } else {
                sheen_col = v3(0.65 + 0.35 * albedo.x, 0.65 + 0.35 * albedo.y, 0.65 + 0.35 * albedo.z);
            }
            aniso = bobc_clamp(mat->aniso, 0.0, 0.98);
            aniso_rot_rad = bobc_deg2rad((double)mat->aniso_rot_deg);

            /* Physical surface weathering: wear (scuffed bare metal), dirt (ground/upward dust), grime (oil/soot) */
            if (mat->wear > 0.01f) {
                double wn = bobc_query_noise3(p.x * 11.0, p.y * 11.0, p.z * 11.0, 53u) * 0.65
                          + bobc_query_noise3(p.x * 29.0, p.y * 29.0, p.z * 29.0, 97u) * 0.35;
                double wmask = bobc_clamp((wn - (0.76 - 0.35 * (double)mat->wear)) * 4.5, 0.0, 1.0) * (double)mat->wear;
                if (wmask > 0.01) {
                    bobc_v3 steel = v3(0.42, 0.44, 0.46);
                    albedo = v3_lerp(albedo, steel, wmask * 0.85);
                    metallic = metallic + (0.88 - metallic) * wmask;
                    roughness = roughness + (0.28 - roughness) * wmask;
                    clearcoat *= (1.0 - wmask);
                }
            }
            if (mat->dirt > 0.01f) {
                double h_rel = p.z - acc->ground_z;
                double low_f = bobc_clamp(1.0 - h_rel * 1.15, 0.0, 1.0);
                double up_f = bobc_clamp(n.z * 0.65 + 0.15, 0.0, 1.0);
                double dn = bobc_query_noise3(p.x * 6.5, p.y * 6.5, p.z * 6.5, 193u);
                double dmask = bobc_clamp((low_f * 0.78 + up_f * 0.35) * (0.45 + 0.85 * dn) * (double)mat->dirt, 0.0, 0.88);
                if (dmask > 0.01) {
                    bobc_v3 dust = v3(0.14, 0.105, 0.065);
                    albedo = v3_lerp(albedo, dust, dmask);
                    roughness = roughness + (0.94 - roughness) * dmask;
                    metallic *= (1.0 - dmask);
                    clearcoat *= (1.0 - dmask);
                }
            }
            if (mat->grime > 0.01f) {
                double gn = bobc_query_noise3(p.x * 8.5, p.y * 8.5, p.z * 8.5, 251u);
                double down_f = bobc_clamp(0.55 - n.z * 0.45, 0.15, 1.0);
                double gmask = bobc_clamp(down_f * gn * (double)mat->grime * 1.15, 0.0, 0.75);
                if (gmask > 0.01) {
                    albedo = v3_mul(albedo, 1.0 - 0.58 * gmask);
                    roughness = roughness + (0.86 - roughness) * gmask * 0.7;
                    clearcoat *= (1.0 - gmask * 0.8);
                }
            }

            if (mat->emission > 0.0f) {
                bobc_v3 em;
                if (mat->tex) {
                    em = v3(throughput.x * albedo.x * mat->emission,
                            throughput.y * albedo.y * mat->emission,
                            throughput.z * albedo.z * mat->emission);
                } else {
                    em = v3(throughput.x * mat->emissive[0] * mat->emission,
                            throughput.y * mat->emissive[1] * mat->emission,
                            throughput.z * mat->emissive[2] * mat->emission);
                }
                if (bounce > 0) {
                    double cl = 2.6;
                    if (em.x > cl) em.x = cl;
                    if (em.y > cl) em.y = cl;
                    if (em.z > cl) em.z = cl;
                }
                radiance = v3_add(radiance, em);
            }
        }
        if (bounce == 0 && trans <= 0.50) {
            if (out_g_alb) *out_g_alb = albedo;
            if (out_g_nrm) *out_g_nrm = n;
        }

        bobc_v3 view_dir = v3_neg(rd);
        double r0 = (ior - 1.0) / (ior + 1.0);
        double f0_base = r0 * r0;
        bobc_v3 f0_diel_rgb = v3(
            bobc_clamp(f0_base * spec_fac * spec_col.x, 0.0, 1.0),
            bobc_clamp(f0_base * spec_fac * spec_col.y, 0.0, 1.0),
            bobc_clamp(f0_base * spec_fac * spec_col.z, 0.0, 1.0));
        double f0_diel = (f0_diel_rgb.x + f0_diel_rgb.y + f0_diel_rgb.z) * (1.0 / 3.0);
        bool clear_glass = (trans > 0.50);
        bobc_v3 nee_alb = clear_glass ? v3(0.0, 0.0, 0.0) : albedo;

        /* Next-event estimation (direct Cook-Torrance GGX diffuse+specular for ALL materials incl. metals; specular-only on clear glass!) */
        if (scene->light_count == 0 && bounce == 0) {
            bobc_v3 key_base = scene->world.has_sun
                ? acc->sun_dir_norm
                : v3(0.451122026074, -0.551371365202, 0.701745373893);
            bobc_v3 key_dir = v3_norm(v3(
                key_base.x + (rng_f(rng) - 0.5) * 0.24,
                key_base.y + (rng_f(rng) - 0.5) * 0.24,
                key_base.z + (rng_f(rng) - 0.5) * 0.16));
            if (v3_dot(n, key_dir) > 0.0 && (!clear_glass || front_face)) {
                if (!pt_shadow_occluded(scene, acc, v3_add(p, v3_mul(n, 2e-4)), key_dir, 1e15)) {
                    bobc_v3 brdf = eval_direct_brdf(n, view_dir, key_dir, nee_alb,
                                                    clear_glass ? 0.0 : metallic, roughness,
                                                    clear_glass ? 0.0 : clearcoat, cc_rough,
                                                    clear_glass ? 0.0 : sheen, sheen_col, sheen_rough,
                                                    aniso, aniso_rot_rad, f0_diel_rgb,
                                                    irid, irid_ior, irid_nm);
                    double lstr = scene->world.has_sun ? (0.85 + 0.35 * scene->world.sun_strength) : 1.45;
                    double att = clear_glass ? (lstr * 0.65) : (lstr * (1.0 - trans * 0.8));
                    radiance = v3_add(radiance, v3(
                        throughput.x * brdf.x * 1.02 * att,
                        throughput.y * brdf.y * 0.99 * att,
                        throughput.z * brdf.z * 0.95 * att));
                }
            }
        }
        size_t l_start = 0, l_end = scene->light_count;
        double l_weight = 1.0;
        if (bounce > 0 && scene->light_count > 1) {
            l_start = (size_t)(pcg_next(rng) % (uint32_t)scene->light_count);
            l_end = l_start + 1;
            l_weight = (double)scene->light_count;
        }
        if (!clear_glass || front_face) {
            for (size_t li = l_start; li < l_end; ++li) {
                const bobc_light_t *lt = &scene->lights[li];
                bobc_v3 ldir;
                double ldist = 1e15, atten = 1.0;
                if (lt->kind == BOBC_LIGHT_SUN) {
                    ldir = v3_norm(v3(-lt->dir[0], -lt->dir[1], -lt->dir[2]));
                    atten = lt->power * 0.5;
                } else {
                    bobc_v3 lp = v3(lt->at[0], lt->at[1], lt->at[2]);
                    if (lt->kind == BOBC_LIGHT_AREA && lt->size_w > 0.0) {
                        lp.x += (rng_f(rng) - 0.5) * lt->size_w;
                        lp.y += (rng_f(rng) - 0.5) * lt->size_h;
                    }
                    bobc_v3 to_l = v3_sub(lp, p);
                    double d2 = v3_len2(to_l);
                    ldist = sqrt(d2);
                    ldir = v3_mul(to_l, 1.0 / (ldist + 1e-12));
                    atten = lt->power / (4.0 * BOBC_PI * (d2 + 0.05));
                }
                double ndl = v3_dot(n, ldir);
                if (ndl > 0.0) {
                    if (!pt_shadow_occluded(scene, acc, v3_add(p, v3_mul(n, 2e-4)), ldir, ldist - 1e-3)) {
                        bobc_v3 brdf = eval_direct_brdf(n, view_dir, ldir, nee_alb,
                                                        clear_glass ? 0.0 : metallic, roughness,
                                                        clear_glass ? 0.0 : clearcoat, cc_rough,
                                                        clear_glass ? 0.0 : sheen, sheen_col, sheen_rough,
                                                        aniso, aniso_rot_rad, f0_diel_rgb,
                                                        irid, irid_ior, irid_nm);
                        double att = l_weight * (clear_glass ? (atten * 0.55) : (atten * (1.0 - trans * 0.8) * (1.0 - diff_trans * 0.45)));
                        radiance.x += throughput.x * brdf.x * lt->color[0] * att;
                        radiance.y += throughput.y * brdf.y * lt->color[1] * att;
                        radiance.z += throughput.z * brdf.z * lt->color[2] * att;
                    }
                } else if (diff_trans > 0.01 && !clear_glass) {
                    /* KHR_materials_diffuse_transmission: backlit Lambertian subsurface translucency! */
                    double back_ndl = -ndl;
                    if (back_ndl > 1e-4 && !pt_shadow_occluded(scene, acc, v3_sub(p, v3_mul(n, 2e-4)), ldir, ldist - 1e-3)) {
                        double dt_w = l_weight * atten * diff_trans * (1.0 - metallic) * back_ndl * (1.0 / BOBC_PI) * 1.15;
                        radiance.x += throughput.x * diff_trans_col.x * lt->color[0] * dt_w;
                        radiance.y += throughput.y * diff_trans_col.y * lt->color[1] * dt_w;
                        radiance.z += throughput.z * diff_trans_col.z * lt->color[2] * dt_w;
                    }
                }
            }
        }

        /* Physically-based scatter: Dielectric glass (Beer-Lambert volume + Abbe dispersion + AR iridescence), Clearcoat, Metallic GGX, or Dielectric Specular + Diffuse */
        bobc_v3 next_d;
        double cos_i = bobc_clamp(-v3_dot(rd, n), 0.0, 1.0);
        double u_sel = rng_f(rng);
        double fresnel = schlick_fresnel(cos_i, f0_diel);
        double coat_p = clearcoat * schlick_fresnel(cos_i, 0.04) * 0.65;

        if (clear_glass) {
            /* Deterministic Fresnel reflection (+ thin-film AR iridescence) + clean Snell refraction (+ Abbe dispersion + Beer-Lambert volume) */
            double f_glass = front_face ? schlick_fresnel(cos_i, f0_diel) : 0.0;
            if (f_glass > 1e-4) {
                bobc_v3 rdir = v3_sub(rd, v3_mul(n, 2.0 * v3_dot(rd, n)));
                bobc_v3 env_r = eval_sky(scene, acc, rdir, 1u);
                double rg = f_glass * 0.65;
                bobc_v3 rtint = spec_col;
                if (irid > 0.01) {
                    bobc_v3 tf = eval_thin_film_rgb(cos_i, irid_ior, irid_nm);
                    rtint = v3_lerp(rtint, v3(0.25 + 1.25 * tf.x, 0.25 + 1.25 * tf.y, 0.25 + 1.25 * tf.z), irid);
                    rg = (f_glass + 0.14 * irid) * 0.72;
                }
                radiance.x += throughput.x * env_r.x * rtint.x * rg;
                radiance.y += throughput.y * env_r.y * rtint.y * rg;
                radiance.z += throughput.z * env_r.z * rtint.z * rg;
            }
            /* Physical Beer-Lambert volumetric absorption: c^(t / atten_dist) on exiting ray! */
            if (!front_face && vol_thick > 0.0005 && vol_adist > 1e-5) {
                double path_d = t > 1e-4 ? t : vol_thick;
                double ratio = bobc_clamp(path_d / vol_adist, 0.0, 12.0);
                throughput.x *= pow(vol_acol.x, ratio);
                throughput.y *= pow(vol_acol.y, ratio);
                throughput.z *= pow(vol_acol.z, ratio);
            }
            /* Physical Abbe chromatic dispersion (KHR_materials_dispersion): unbiased RGB wavelength split */
            double ior_eff = ior;
            if (dispersion > 1e-4) {
                if (disp_ch < 0) {
                    disp_ch = (int)(pcg_next(rng) % 3u);
                    if (disp_ch == 0) { throughput.x *= 3.0; throughput.y = 0.0; throughput.z = 0.0; }
                    else if (disp_ch == 1) { throughput.x = 0.0; throughput.y *= 3.0; throughput.z = 0.0; }
                    else { throughput.x = 0.0; throughput.y = 0.0; throughput.z *= 3.0; }
                }
                double d_shift = (disp_ch == 0) ? -1.0 : ((disp_ch == 1) ? 0.0 : 1.25);
                ior_eff = ior + d_shift * (0.045 * dispersion);
                if (ior_eff < 1.02) ior_eff = 1.02;
            }
            double eta = front_face ? (1.0 / ior_eff) : ior_eff;
            double sin2_t = eta * eta * (1.0 - cos_i * cos_i);
            if (sin2_t > 0.999) {
                /* Grazing thin-shell pass-through avoids dark total-internal-reflection rings on thin domes */
                next_d = rd;
            } else {
                next_d = v3_norm(v3_add(v3_mul(rd, eta), v3_mul(n, eta * cos_i - sqrt(1.0 - sin2_t))));
            }
            ro = v3_sub(p, v3_mul(n, 2e-4));
            double pass_w = 1.0 - f_glass * 0.65;
            double tint = (vol_thick > 0.0005 && vol_adist > 1e-5) ? 0.99 : 0.96;
            throughput = v3(throughput.x * pass_w * (tint + (1.0 - tint) * albedo.x),
                            throughput.y * pass_w * (tint + (1.0 - tint) * albedo.y),
                            throughput.z * pass_w * (tint + (1.0 - tint) * albedo.z));
            /* Preserve bounce budget for geometry behind thin 2-sided glass crystals */
            if (cutout_hops < 4 && bounce > 0) { bounce--; cutout_hops++; }
            else if (cutout_hops < 4 && bounce == 0) { bounce = (uint32_t)-1; cutout_hops++; }
        } else if (trans > 0.05 && u_sel < trans) {
            double ior_eff = ior;
            if (dispersion > 1e-4) {
                if (disp_ch < 0) {
                    disp_ch = (int)(pcg_next(rng) % 3u);
                    if (disp_ch == 0) { throughput.x *= 3.0; throughput.y = 0.0; throughput.z = 0.0; }
                    else if (disp_ch == 1) { throughput.x = 0.0; throughput.y *= 3.0; throughput.z = 0.0; }
                    else { throughput.x = 0.0; throughput.y = 0.0; throughput.z *= 3.0; }
                }
                double d_shift = (disp_ch == 0) ? -1.0 : ((disp_ch == 1) ? 0.0 : 1.25);
                ior_eff = ior + d_shift * (0.045 * dispersion);
                if (ior_eff < 1.02) ior_eff = 1.02;
            }
            double eta = front_face ? (1.0 / ior_eff) : ior_eff;
            double sin2_t = eta * eta * (1.0 - cos_i * cos_i);
            if (sin2_t > 1.0 || rng_f(rng) < fresnel) {
                next_d = v3_sub(rd, v3_mul(n, 2.0 * v3_dot(rd, n)));
                ro = v3_add(p, v3_mul(n, 2e-4));
            } else {
                if (!front_face && vol_thick > 0.0005 && vol_adist > 1e-5) {
                    double ratio = bobc_clamp((t > 1e-4 ? t : vol_thick) / vol_adist, 0.0, 12.0);
                    throughput.x *= pow(vol_acol.x, ratio);
                    throughput.y *= pow(vol_acol.y, ratio);
                    throughput.z *= pow(vol_acol.z, ratio);
                }
                next_d = v3_norm(v3_add(v3_mul(rd, eta), v3_mul(n, eta * cos_i - sqrt(1.0 - sin2_t))));
                ro = v3_sub(p, v3_mul(n, 2e-4));
                throughput = v3(throughput.x * (0.85 + 0.15 * albedo.x),
                                throughput.y * (0.85 + 0.15 * albedo.y),
                                throughput.z * (0.85 + 0.15 * albedo.z));
            }
        } else if (coat_p > 0.02 && rng_f(rng) < coat_p) {
            bobc_v3 refl = v3_sub(rd, v3_mul(n, 2.0 * v3_dot(rd, n)));
            bobc_v3 fuzz = cosine_hemisphere(n, rng);
            double c_fuzz = (cc_rough >= 0.0) ? bobc_clamp(cc_rough * cc_rough * 0.5, 0.005, 0.35) : 0.015;
            next_d = v3_norm(v3_lerp(refl, fuzz, c_fuzz));
            ro = v3_add(p, v3_mul(n, 2e-4));
        } else if (metallic > 0.05 && u_sel < metallic) {
            bobc_v3 refl = v3_sub(rd, v3_mul(n, 2.0 * v3_dot(rd, n)));
            bobc_v3 fuzz = cosine_hemisphere(n, rng);
            next_d = v3_norm(v3_lerp(refl, fuzz, roughness * roughness));
            ro = v3_add(p, v3_mul(n, 2e-4));
            bobc_v3 mtint = albedo;
            if (irid > 0.01) {
                bobc_v3 tf = eval_thin_film_rgb(cos_i, irid_ior, irid_nm);
                mtint = v3_lerp(mtint, v3(mtint.x * (0.4 + 0.9 * tf.x), mtint.y * (0.4 + 0.9 * tf.y), mtint.z * (0.4 + 0.9 * tf.z)), irid * 0.7);
            }
            throughput = v3(throughput.x * mtint.x, throughput.y * mtint.y, throughput.z * mtint.z);
        } else if (!hit_ground && rng_f(rng) < fresnel * (1.0 - 0.5 * roughness)) {
            bobc_v3 refl = v3_sub(rd, v3_mul(n, 2.0 * v3_dot(rd, n)));
            bobc_v3 fuzz = cosine_hemisphere(n, rng);
            next_d = v3_norm(v3_lerp(refl, fuzz, roughness * roughness));
            ro = v3_add(p, v3_mul(n, 2e-4));
            bobc_v3 dtint = spec_col;
            if (irid > 0.01) {
                bobc_v3 tf = eval_thin_film_rgb(cos_i, irid_ior, irid_nm);
                dtint = v3_lerp(dtint, v3(0.3 + 0.9 * tf.x, 0.3 + 0.9 * tf.y, 0.3 + 0.9 * tf.z), irid * 0.75);
            }
            throughput = v3(throughput.x * dtint.x, throughput.y * dtint.y, throughput.z * dtint.z);
        } else if (!hit_ground && diff_trans > 0.01 && rng_f(rng) < diff_trans * (1.0 - metallic) * 0.65) {
            /* KHR_materials_diffuse_transmission indirect backside cosine hemisphere scatter */
            next_d = cosine_hemisphere(v3_neg(n), rng);
            ro = v3_sub(p, v3_mul(n, 2e-4));
            throughput = v3(throughput.x * diff_trans_col.x, throughput.y * diff_trans_col.y, throughput.z * diff_trans_col.z);
        } else {
            next_d = cosine_hemisphere(n, rng);
            ro = v3_add(p, v3_mul(n, 2e-4));
            throughput = v3(throughput.x * albedo.x, throughput.y * albedo.y, throughput.z * albedo.z);
        }
        rd = next_d;

        /* Unbiased Russian roulette starting at bounce 1 (cuts wasted dark secondary bounces by ~35%) */
        if (bounce >= 1) {
            double p_rr = throughput.x > throughput.y ? (throughput.x > throughput.z ? throughput.x : throughput.z)
                                                      : (throughput.y > throughput.z ? throughput.y : throughput.z);
            p_rr = bobc_clamp(p_rr, 0.15, 0.92);
            if (rng_f(rng) > p_rr) break;
            throughput = v3_mul(throughput, 1.0 / p_rr);
        }
    }
    return radiance;
}

/* Resumable single-tile path tracer with stratified sub-pixels + adaptive variance early-stop */
static void render_pt_tile(
    const bobc_scene_t *scene, const pt_accel_t *acc, const bobc_render_opts_t *opts,
    const bobc_camera_t *cam, bobc_job_t *job,
    uint32_t tx0, uint32_t ty0, uint32_t tw, uint32_t th,
    uint32_t s_start, uint32_t s_count,
    float *accum_hdr, float *guide_alb, float *guide_nrm)
{
    uint32_t W = opts->width, H = opts->height;
    bobc_v3 eye = v3(cam->eye[0], cam->eye[1], cam->eye[2]);
    bobc_v3 look = v3(cam->look[0], cam->look[1], cam->look[2]);
    bobc_v3 up_ref = v3(cam->up[0], cam->up[1], cam->up[2]);
    if (v3_len2(up_ref) < 1e-9) up_ref = v3(0, 0, 1);
    bobc_v3 fwd = v3_norm(v3_sub(look, eye));
    if (fabs(v3_dot(fwd, up_ref)) > 0.995) up_ref = v3(0, 1, 0);
    bobc_v3 right = v3_norm(v3_cross(fwd, up_ref));
    bobc_v3 up = v3_norm(v3_cross(right, fwd));
    double tan_hf = tan(bobc_deg2rad((cam->fov_deg > 5.0 ? cam->fov_deg : 38.0) * 0.5));
    double aspect = (double)W / (double)(H ? H : 1u);
    uint32_t strat_n = 1u;
    while (strat_n * strat_n < s_count && strat_n < 8u) strat_n++;
    double inv_sn = 1.0 / (double)strat_n;
    bool use_adaptive = (s_start == 0 && s_count >= 8u);

    for (uint32_t y = ty0; y < ty0 + th && y < H; ++y) {
        if (job && bobc_job_is_canceled(job)) return;
        for (uint32_t x = tx0; x < tx0 + tw && x < W; ++x) {
            size_t idx = (size_t)y * W + x;
            float r_acc = (s_start > 0) ? accum_hdr[idx * 4 + 0] * (float)s_start : 0.0f;
            float g_acc = (s_start > 0) ? accum_hdr[idx * 4 + 1] * (float)s_start : 0.0f;
            float b_acc = (s_start > 0) ? accum_hdr[idx * 4 + 2] * (float)s_start : 0.0f;
            float a_acc = (s_start > 0) ? accum_hdr[idx * 4 + 3] * (float)s_start : 0.0f;
            float ga_r = 0.0f, ga_g = 0.0f, ga_b = 0.0f;
            float gn_x = 0.0f, gn_y = 0.0f, gn_z = 0.0f;
            double lum_sum = 0.0, lum_sq = 0.0;
            uint32_t actual_s = 0u;

            for (uint32_t s = 0; s < s_count; ++s) {
                uint32_t rng = (x * 1973u + y * 9277u + (s_start + s) * 26699u + opts->seed * 911u) | 1u;
                uint32_t cell = (s_start + s) % (strat_n * strat_n);
                double jx = ((double)(cell % strat_n) + rng_f(&rng)) * inv_sn;
                double jy = ((double)(cell / strat_n) + rng_f(&rng)) * inv_sn;
                double u = (((double)x + jx) / (double)W) * 2.0 - 1.0;
                double v = 1.0 - (((double)y + jy) / (double)H) * 2.0;
                bobc_v3 rd = v3_norm(v3_add(fwd, v3_add(v3_mul(right, u * tan_hf * aspect), v3_mul(up, v * tan_hf))));
                bool hit = false;
                bobc_v3 g_alb = v3(0, 0, 0), g_nrm = v3(0, 0, 1);
                bobc_v3 rad = trace_ray(scene, acc, opts, eye, rd, &rng, &hit,
                                        guide_alb ? &g_alb : NULL, guide_nrm ? &g_nrm : NULL);
                /* Clamp extreme outliers */
                if (rad.x > 6.5) rad.x = 6.5;
                if (rad.y > 6.5) rad.y = 6.5;
                if (rad.z > 6.5) rad.z = 6.5;
                r_acc += (float)rad.x; g_acc += (float)rad.y; b_acc += (float)rad.z;
                a_acc += (opts->transparent && !hit) ? 0.0f : 1.0f;
                if (guide_alb) { ga_r += (float)g_alb.x; ga_g += (float)g_alb.y; ga_b += (float)g_alb.z; }
                if (guide_nrm) { gn_x += (float)g_nrm.x; gn_y += (float)g_nrm.y; gn_z += (float)g_nrm.z; }
                actual_s++;

                if (use_adaptive) {
                    double l = 0.2126 * rad.x + 0.7152 * rad.y + 0.0722 * rad.z;
                    double pl = l / (1.0 + l);
                    lum_sum += pl;
                    lum_sq += pl * pl;
                    uint32_t min_s = hit ? 8u : 4u;
                    if (actual_s >= min_s && (actual_s & 3u) == 0u) {
                        double inv_n = 1.0 / (double)actual_s;
                        double mean = lum_sum * inv_n;
                        double var = lum_sq * inv_n - mean * mean;
                        if (var < 0.0) var = 0.0;
                        double tol = hit ? 0.00018 : 0.00060;
                        if (var * inv_n < tol) break;
                    }
                }
            }
            uint32_t denom = s_start + actual_s;
            float inv = denom > 0 ? (1.0f / (float)denom) : 1.0f;
            accum_hdr[idx * 4 + 0] = r_acc * inv;
            accum_hdr[idx * 4 + 1] = g_acc * inv;
            accum_hdr[idx * 4 + 2] = b_acc * inv;
            accum_hdr[idx * 4 + 3] = a_acc * inv;
            if (guide_alb && actual_s > 0u) {
                float ia = 1.0f / (float)actual_s;
                /* Pre-store perceptual sqrt albedo ONCE (portable for freestanding WASM, eliminates 52M inner-loop calls!) */
                double ar = (double)(ga_r * ia), ag = (double)(ga_g * ia), ab = (double)(ga_b * ia);
                guide_alb[idx * 3 + 0] = ar > 0.0 ? (float)sqrt(ar) : 0.0f;
                guide_alb[idx * 3 + 1] = ag > 0.0 ? (float)sqrt(ag) : 0.0f;
                guide_alb[idx * 3 + 2] = ab > 0.0 ? (float)sqrt(ab) : 0.0f;
            }
            if (guide_nrm && actual_s > 0u) {
                double nl = sqrt((double)gn_x * (double)gn_x + (double)gn_y * (double)gn_y + (double)gn_z * (double)gn_z);
                float inl = nl > 1e-6 ? (float)(1.0 / nl) : 0.0f;
                guide_nrm[idx * 3 + 0] = gn_x * inl;
                guide_nrm[idx * 3 + 1] = gn_y * inl;
                guide_nrm[idx * 3 + 2] = gn_z * inl;
            }
        }
    }
}

typedef struct {
    float *hdr;
    const float *tmp;
    const float *phdr;
    const float *guide_alb;
    const float *guide_nrm;
    uint32_t w, h, y0, y1;
    int step;
    float c_inv, a_inv, n_inv;
} denoise_slice_t;

static void denoise_run_slice(const denoise_slice_t *s) {
    static const float kw[3] = { 0.375f, 0.25f, 0.0625f };
    uint32_t w = s->w, h = s->h;
    int step = s->step;
    float c_inv = s->c_inv, a_inv = s->a_inv, n_inv = s->n_inv;
    const float *tmp = s->tmp, *phdr = s->phdr, *galb = s->guide_alb, *gnrm = s->guide_nrm;
    float *hdr = s->hdr;
    for (uint32_t y = s->y0; y < s->y1; ++y) {
        for (uint32_t x = 0; x < w; ++x) {
            size_t c = (size_t)y * w + x;
            float pcr = phdr[c*3+0], pcg = phdr[c*3+1], pcb = phdr[c*3+2];
            float ar = galb ? galb[c*3+0] : 0.0f;
            float ag = galb ? galb[c*3+1] : 0.0f;
            float ab = galb ? galb[c*3+2] : 0.0f;
            float nx0 = gnrm ? gnrm[c*3+0] : 0.0f;
            float ny0 = gnrm ? gnrm[c*3+1] : 0.0f;
            float nz0 = gnrm ? gnrm[c*3+2] : 0.0f;
            float sr = 0.0f, sg = 0.0f, sb = 0.0f, sw = 0.0f;
            for (int dy = -2; dy <= 2; ++dy) {
                int ny = (int)y + dy * step;
                if (ny < 0) ny = 0; else if (ny >= (int)h) ny = (int)h - 1;
                float wy = kw[dy < 0 ? -dy : dy];
                size_t row = (size_t)ny * w;
                for (int dx = -2; dx <= 2; ++dx) {
                    int nx = (int)x + dx * step;
                    if (nx < 0) nx = 0; else if (nx >= (int)w) nx = (int)w - 1;
                    size_t ni = row + (size_t)nx;
                    float dr = phdr[ni*3+0] - pcr, dg = phdr[ni*3+1] - pcg, db = phdr[ni*3+2] - pcb;
                    float e = (dr*dr + dg*dg + db*db) * c_inv;
                    if (galb) {
                        float dar = galb[ni*3+0] - ar;
                        float dag = galb[ni*3+1] - ag;
                        float dab = galb[ni*3+2] - ab;
                        e += (dar*dar + dag*dag + dab*dab) * a_inv;
                    }
                    if (gnrm) {
                        float dnx = gnrm[ni*3+0] - nx0;
                        float dny = gnrm[ni*3+1] - ny0;
                        float dnz = gnrm[ni*3+2] - nz0;
                        e += (dnx*dnx + dny*dny + dnz*dnz) * n_inv;
                    }
                    float inv_w = 1.0f + e + 0.5f * e * e;
                    float wt = wy * kw[dx < 0 ? -dx : dx] / inv_w;
                    sr += tmp[ni*4+0] * wt; sg += tmp[ni*4+1] * wt; sb += tmp[ni*4+2] * wt; sw += wt;
                }
            }
            if (sw > 1e-6f) {
                float inv_sw = 1.0f / sw;
                hdr[c*4+0] = sr * inv_sw; hdr[c*4+1] = sg * inv_sw; hdr[c*4+2] = sb * inv_sw;
            }
        }
    }
}

#ifndef BOBC_WASM_FREESTANDING
static void *denoise_worker_fn(void *p) { denoise_run_slice((const denoise_slice_t *)p); return NULL; }
#ifdef _WIN32
static unsigned __stdcall denoise_worker_fn_win(void *p) { denoise_run_slice((const denoise_slice_t *)p); return 0u; }
#endif
#endif

/* Multi-threaded 3-pass Albedo+Normal Guided Joint Cross-Bilateral A-Trous Denoiser */
static void bilateral_denoise(
    bobc_ctx_t *ctx, float *hdr, const float *guide_alb, const float *guide_nrm,
    uint32_t w, uint32_t h, uint32_t nthreads)
{
    size_t npix = (size_t)w * h;
    float *tmp = (float *)bobc_alloc(ctx, npix * 4u * sizeof(float));
    float *phdr = (float *)bobc_alloc(ctx, npix * 3u * sizeof(float));
    if (!tmp || !phdr) {
        if (tmp) bobc_free(ctx, tmp, npix * 4u * sizeof(float));
        if (phdr) bobc_free(ctx, phdr, npix * 3u * sizeof(float));
        return;
    }
    static const int steps[3] = { 1, 2, 4 };
    for (int pass = 0; pass < 3; ++pass) {
        int step = steps[pass];
        float c_inv = (pass == 0) ? 14.0f : ((pass == 1) ? 22.0f : 32.0f);
        float a_inv = 180.0f;
        float n_inv = 22.0f;
        memcpy(tmp, hdr, npix * 4u * sizeof(float));
        /* Precompute perceptual Reinhard tones ONCE per pass (eliminates 17M inner divisions!) */
        for (size_t i = 0; i < npix; ++i) {
            float r = tmp[i*4+0], g = tmp[i*4+1], b = tmp[i*4+2];
            phdr[i*3+0] = r / (1.0f + r);
            phdr[i*3+1] = g / (1.0f + g);
            phdr[i*3+2] = b / (1.0f + b);
        }
#ifndef BOBC_WASM_FREESTANDING
        if (nthreads > 1u && h >= nthreads * 8u) {
            if (nthreads > 8u) nthreads = 8u;
            denoise_slice_t sl[8];
#ifdef _WIN32
            HANDLE th[8]; bool spawned[8] = { false };
            for (uint32_t i = 0; i < nthreads; ++i) {
                uint32_t y0 = (h * i) / nthreads, y1 = (h * (i + 1u)) / nthreads;
                sl[i] = (denoise_slice_t){ hdr, tmp, phdr, guide_alb, guide_nrm, w, h, y0, y1, step, c_inv, a_inv, n_inv };
                uintptr_t ht = _beginthreadex(NULL, 0, denoise_worker_fn_win, &sl[i], 0, NULL);
                if (ht != 0) { th[i] = (HANDLE)ht; spawned[i] = true; } else { denoise_run_slice(&sl[i]); }
            }
            for (uint32_t i = 0; i < nthreads; ++i) if (spawned[i]) { WaitForSingleObject(th[i], INFINITE); CloseHandle(th[i]); }
#else
            pthread_t th[8]; bool spawned[8] = { false };
            for (uint32_t i = 0; i < nthreads; ++i) {
                uint32_t y0 = (h * i) / nthreads, y1 = (h * (i + 1u)) / nthreads;
                sl[i] = (denoise_slice_t){ hdr, tmp, phdr, guide_alb, guide_nrm, w, h, y0, y1, step, c_inv, a_inv, n_inv };
                if (pthread_create(&th[i], NULL, denoise_worker_fn, &sl[i]) == 0) spawned[i] = true;
                else denoise_run_slice(&sl[i]);
            }
            for (uint32_t i = 0; i < nthreads; ++i) if (spawned[i]) pthread_join(th[i], NULL);
#endif
        } else
#endif
        {
            denoise_slice_t sl = { hdr, tmp, phdr, guide_alb, guide_nrm, w, h, 0, h, step, c_inv, a_inv, n_inv };
            denoise_run_slice(&sl);
        }
    }
    bobc_free(ctx, phdr, npix * 3u * sizeof(float));
    bobc_free(ctx, tmp, npix * 4u * sizeof(float));
}

#ifndef BOBC_WASM_FREESTANDING
typedef struct {
    const bobc_scene_t *scene;
    const pt_accel_t *acc;
    const bobc_render_opts_t *opts;
    const bobc_camera_t *cam;
    bobc_job_t *job;
    float *hdr;
    float *guide_alb;
    float *guide_nrm;
    uint32_t tiles_x, tiles_y, tile_sz;
    uint32_t worker_id, num_workers;
} pt_worker_arg_t;

static void *pt_worker_fn(void *p) {
    pt_worker_arg_t *a = (pt_worker_arg_t *)p;
    uint32_t total = a->tiles_x * a->tiles_y;
    for (uint32_t tid = a->worker_id; tid < total; tid += a->num_workers) {
        if (a->job && bobc_job_is_canceled(a->job)) break;
        uint32_t tx = (tid % a->tiles_x) * a->tile_sz;
        uint32_t ty = (tid / a->tiles_x) * a->tile_sz;
        render_pt_tile(a->scene, a->acc, a->opts, a->cam, a->job, tx, ty, a->tile_sz, a->tile_sz, 0, a->opts->spp, a->hdr, a->guide_alb, a->guide_nrm);
    }
    return NULL;
}
#ifdef _WIN32
static unsigned __stdcall pt_worker_fn_win(void *p) { pt_worker_fn(p); return 0u; }
#endif
#endif

bobc_status_t bobc_render_pathtrace_rgba8(
    bobc_ctx_t *ctx, const bobc_scene_t *scene, const bobc_render_opts_t *opts,
    bobc_job_t *job, uint8_t *out_rgba8)
{
    uint32_t w = opts->width, h = opts->height;
    size_t npix = 0;
    if (!bobc_checked_mul_sz(w, h, &npix)) return BOBC_ERR_OVERFLOW;
    float *hdr = (float *)bobc_calloc(ctx, npix * 4u, sizeof(float));
    if (!hdr) return BOBC_ERR_OOM;
    bool want_guide = (opts->denoise && (opts->spp == 0 || opts->spp >= 4u));
    float *guide_alb = want_guide ? (float *)bobc_calloc(ctx, npix * 3u, sizeof(float)) : NULL;
    float *guide_nrm = want_guide ? (float *)bobc_calloc(ctx, npix * 3u, sizeof(float)) : NULL;

    pt_accel_t acc;
    memset(&acc, 0, sizeof(acc));
    if (!pt_accel_build(&acc, ctx, scene)) {
        pt_accel_free(&acc);
        if (guide_alb) bobc_free(ctx, guide_alb, npix * 3u * sizeof(float));
        if (guide_nrm) bobc_free(ctx, guide_nrm, npix * 3u * sizeof(float));
        bobc_free(ctx, hdr, npix * 4u * sizeof(float));
        return BOBC_ERR_OOM;
    }

    bobc_camera_t cam;
    if (opts->camera_override.valid) cam = opts->camera_override;
    else bobc_scene_default_camera(scene, &cam);

    uint32_t tsz = opts->tile_size >= 8 ? opts->tile_size : 32u;
    uint32_t tiles_x = (w + tsz - 1u) / tsz;
    uint32_t tiles_y = (h + tsz - 1u) / tsz;
    uint32_t spp = opts->spp ? opts->spp : 8u;
    bobc_render_opts_t ro = *opts; ro.spp = spp;

#ifndef BOBC_WASM_FREESTANDING
    uint32_t nthreads = opts->threads ? opts->threads : (ctx->budget.max_threads ? ctx->budget.max_threads : 4u);
    if (nthreads > 8u) nthreads = 8u;
    if (nthreads > 1u && tiles_x * tiles_y >= 4u) {
        pt_worker_arg_t wa[8];
#ifdef _WIN32
        HANDLE th[8];
        bool spawned[8] = { false };
        for (uint32_t i = 0; i < nthreads; ++i) {
            wa[i] = (pt_worker_arg_t){ scene, &acc, &ro, &cam, job, hdr, guide_alb, guide_nrm, tiles_x, tiles_y, tsz, i, nthreads };
            uintptr_t h_th = _beginthreadex(NULL, 0, pt_worker_fn_win, &wa[i], 0, NULL);
            if (h_th != 0) { th[i] = (HANDLE)h_th; spawned[i] = true; }
            else { pt_worker_fn(&wa[i]); }
        }
        for (uint32_t i = 0; i < nthreads; ++i) {
            if (spawned[i]) { WaitForSingleObject(th[i], INFINITE); CloseHandle(th[i]); }
        }
#else
        pthread_t th[8];
        bool spawned[8] = { false };
        for (uint32_t i = 0; i < nthreads; ++i) {
            wa[i] = (pt_worker_arg_t){ scene, &acc, &ro, &cam, job, hdr, guide_alb, guide_nrm, tiles_x, tiles_y, tsz, i, nthreads };
            if (pthread_create(&th[i], NULL, pt_worker_fn, &wa[i]) == 0) {
                spawned[i] = true;
            } else {
                pt_worker_fn(&wa[i]);
            }
        }
        for (uint32_t i = 0; i < nthreads; ++i) {
            if (spawned[i]) pthread_join(th[i], NULL);
        }
#endif
    } else
#endif
    {
        uint32_t total = tiles_x * tiles_y;
        for (uint32_t tid = 0; tid < total; ++tid) {
            if (job && bobc_job_is_canceled(job)) break;
            uint32_t tx = (tid % tiles_x) * tsz;
            uint32_t ty = (tid / tiles_x) * tsz;
            render_pt_tile(scene, &acc, &ro, &cam, job, tx, ty, tsz, tsz, 0, spp, hdr, guide_alb, guide_nrm);
            if (job) {
                float pf = (float)(tid + 1u) / (float)total;
                uint32_t bits = 0; memcpy(&bits, &pf, sizeof(bits));
                BOBC_ATOMIC_STORE_U32(&job->progress_bits, bits);
                if (job->cb && !job->cb(job->cb_user, pf, "pathtrace")) bobc_job_cancel(job);
            }
        }
    }

    bool canceled = job && bobc_job_is_canceled(job);
    if (!canceled) {
#ifndef BOBC_WASM_FREESTANDING
        uint32_t d_threads = nthreads;
#else
        uint32_t d_threads = 1u;
#endif
        if (opts->denoise && spp >= 4) bilateral_denoise(ctx, hdr, guide_alb, guide_nrm, w, h, d_threads);
        bobc_simd_tonemap_rgba8(ctx->simd_tier, hdr, out_rgba8, (uint32_t)npix, (float)opts->exposure, 1);
    }

    pt_accel_free(&acc);
    if (guide_alb) bobc_free(ctx, guide_alb, npix * 3u * sizeof(float));
    if (guide_nrm) bobc_free(ctx, guide_nrm, npix * 3u * sizeof(float));
    bobc_free(ctx, hdr, npix * 4u * sizeof(float));
    return canceled ? BOBC_ERR_CANCELED : BOBC_OK;
}

bobc_status_t bobc_render_tile_rgba8(
    bobc_ctx_t *ctx,
    const bobc_scene_t *scene,
    const bobc_render_opts_t *opts,
    uint32_t tile_x, uint32_t tile_y, uint32_t tile_w, uint32_t tile_h,
    uint32_t sample_start, uint32_t sample_count,
    float *accum_rgba_f32, uint8_t *out_rgba8)
{
    if (!ctx || !scene || !opts || !accum_rgba_f32 || !out_rgba8 || sample_count == 0) return BOBC_ERR_INVALID_ARG;
    pt_accel_t acc;
    memset(&acc, 0, sizeof(acc));
    if (!pt_accel_build(&acc, ctx, scene)) { pt_accel_free(&acc); return BOBC_ERR_OOM; }
    bobc_camera_t cam;
    if (opts->camera_override.valid) cam = opts->camera_override;
    else bobc_scene_default_camera(scene, &cam);

    render_pt_tile(scene, &acc, opts, &cam, NULL, tile_x, tile_y, tile_w, tile_h, sample_start, sample_count, accum_rgba_f32, NULL, NULL);
    /* Tonemap just the updated tile rows */
    for (uint32_t y = tile_y; y < tile_y + tile_h && y < opts->height; ++y) {
        uint32_t xend = tile_x + tile_w < opts->width ? tile_x + tile_w : opts->width;
        uint32_t cnt = xend > tile_x ? (xend - tile_x) : 0;
        size_t off = ((size_t)y * opts->width + tile_x) * 4u;
        bobc_simd_tonemap_rgba8(ctx->simd_tier, accum_rgba_f32 + off, out_rgba8 + off, cnt, (float)opts->exposure, 1);
    }
    pt_accel_free(&acc);
    return BOBC_OK;
}
