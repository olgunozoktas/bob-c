#include "core/internal.h"

#if defined(__wasm_simd128__)
#include <wasm_simd128.h>
#endif
#if defined(__ARM_NEON) || defined(__aarch64__) || defined(_M_ARM64)
#include <arm_neon.h>
#define BOBC_HAS_NEON 1
#endif
#if defined(_MSC_VER) && (defined(_M_X64) || defined(_M_AMD64))
#include <intrin.h>
#endif

#if defined(BOBC_HAS_AVX2_TU)
void bobc_avx2_transform_verts(double *vx, double *vy, double *vz, uint32_t count, const double m[12]);
void bobc_avx2_compute_bbox(const double *vx, const double *vy, const double *vz, uint32_t count,
                            double out_min[3], double out_max[3]);
void bobc_avx2_tonemap_rgba8(const float *hdr_rgba, uint8_t *out_rgba8, uint32_t pixel_count,
                             float exposure, int tonemap_mode);
int32_t bobc_avx2_intersect_tris_f32(
    const float ro[3], const float rd[3],
    const float *v0x, const float *v0y, const float *v0z,
    const float *e1x, const float *e1y, const float *e1z,
    const float *e2x, const float *e2y, const float *e2z,
    uint32_t count,
    float *io_best_t, float *out_u, float *out_v, int any_hit);
#endif

bobc_simd_tier_t bobc_detect_simd(void) {
#if defined(BOBC_FORCE_SCALAR)
    return BOBC_SIMD_SCALAR;
#elif defined(__wasm_simd128__)
    return BOBC_SIMD_WASM128;
#elif defined(__wasm__)
    return BOBC_SIMD_SCALAR;
#else
    const char *force_scalar = getenv("BOBC_FORCE_SCALAR");
    if (force_scalar && force_scalar[0] == '1' && force_scalar[1] == '\0') {
        return BOBC_SIMD_SCALAR;
    }
#if defined(BOBC_HAS_NEON)
    return BOBC_SIMD_NEON;
#elif defined(BOBC_HAS_AVX2_TU) && (defined(__x86_64__) || defined(_M_X64))
#if defined(__GNUC__) || defined(__clang__)
    __builtin_cpu_init();
    if (__builtin_cpu_supports("avx2") && __builtin_cpu_supports("fma")) {
        return BOBC_SIMD_AVX2;
    }
#elif defined(_MSC_VER)
    int regs[4] = {0};
    __cpuid(regs, 1);
    bool has_osxsave = (regs[2] & (1 << 27)) != 0;
    bool has_fma     = (regs[2] & (1 << 12)) != 0;
    if (has_osxsave && has_fma && ((_xgetbv(0) & 6) == 6)) {
        __cpuidex(regs, 7, 0);
        if ((regs[1] & (1 << 5)) != 0) return BOBC_SIMD_AVX2;
    }
#endif
#endif
    return BOBC_SIMD_SCALAR;
#endif
}

const char *bobc_simd_name(bobc_simd_tier_t tier) {
    switch (tier) {
        case BOBC_SIMD_SCALAR:  return "scalar";
        case BOBC_SIMD_SSE42:   return "sse4.2";
        case BOBC_SIMD_AVX2:    return "avx2+fma";
        case BOBC_SIMD_AVX512:  return "avx512";
        case BOBC_SIMD_NEON:    return "neon";
        case BOBC_SIMD_WASM128: return "wasm-simd128";
    }
    return "scalar";
}

void bobc_simd_transform_verts(
    bobc_simd_tier_t tier,
    double *vx, double *vy, double *vz, uint32_t count,
    const double m[12])
{
    if (count == 0) return;
#if defined(BOBC_HAS_AVX2_TU)
    if (count >= 256u && (tier == BOBC_SIMD_AVX2 || tier == BOBC_SIMD_AVX512)) {
        bobc_avx2_transform_verts(vx, vy, vz, count, m);
        return;
    }
#endif
#if defined(BOBC_HAS_NEON) && (defined(__aarch64__) || defined(_M_ARM64))
    if (count >= 64u && tier == BOBC_SIMD_NEON) {
        float64x2_t m00 = vdupq_n_f64(m[0]), m01 = vdupq_n_f64(m[1]), m02 = vdupq_n_f64(m[2]), m03 = vdupq_n_f64(m[3]);
        float64x2_t m10 = vdupq_n_f64(m[4]), m11 = vdupq_n_f64(m[5]), m12 = vdupq_n_f64(m[6]), m13 = vdupq_n_f64(m[7]);
        float64x2_t m20 = vdupq_n_f64(m[8]), m21 = vdupq_n_f64(m[9]), m22 = vdupq_n_f64(m[10]), m23 = vdupq_n_f64(m[11]);
        uint32_t i = 0;
        for (; i + 2 <= count; i += 2) {
            float64x2_t x = vld1q_f64(vx + i), y = vld1q_f64(vy + i), z = vld1q_f64(vz + i);
            float64x2_t nx = vfmaq_f64(vfmaq_f64(vfmaq_f64(m03, m00, x), m01, y), m02, z);
            float64x2_t ny = vfmaq_f64(vfmaq_f64(vfmaq_f64(m13, m10, x), m11, y), m12, z);
            float64x2_t nz = vfmaq_f64(vfmaq_f64(vfmaq_f64(m23, m20, x), m21, y), m22, z);
            vst1q_f64(vx + i, nx); vst1q_f64(vy + i, ny); vst1q_f64(vz + i, nz);
        }
        for (; i < count; ++i) {
            double x = vx[i], y = vy[i], z = vz[i];
            vx[i] = m[0]*x + m[1]*y + m[2]*z + m[3];
            vy[i] = m[4]*x + m[5]*y + m[6]*z + m[7];
            vz[i] = m[8]*x + m[9]*y + m[10]*z + m[11];
        }
        return;
    }
#endif
#if defined(__wasm_simd128__)
    if (tier == BOBC_SIMD_WASM128) {
        v128_t m00 = wasm_f64x2_splat(m[0]), m01 = wasm_f64x2_splat(m[1]), m02 = wasm_f64x2_splat(m[2]), m03 = wasm_f64x2_splat(m[3]);
        v128_t m10 = wasm_f64x2_splat(m[4]), m11 = wasm_f64x2_splat(m[5]), m12 = wasm_f64x2_splat(m[6]), m13 = wasm_f64x2_splat(m[7]);
        v128_t m20 = wasm_f64x2_splat(m[8]), m21 = wasm_f64x2_splat(m[9]), m22 = wasm_f64x2_splat(m[10]), m23 = wasm_f64x2_splat(m[11]);
        uint32_t i = 0;
        for (; i + 2 <= count; i += 2) {
            v128_t x = wasm_v128_load(vx + i);
            v128_t y = wasm_v128_load(vy + i);
            v128_t z = wasm_v128_load(vz + i);
            v128_t nx = wasm_f64x2_add(wasm_f64x2_add(wasm_f64x2_mul(m00, x), wasm_f64x2_mul(m01, y)), wasm_f64x2_add(wasm_f64x2_mul(m02, z), m03));
            v128_t ny = wasm_f64x2_add(wasm_f64x2_add(wasm_f64x2_mul(m10, x), wasm_f64x2_mul(m11, y)), wasm_f64x2_add(wasm_f64x2_mul(m12, z), m13));
            v128_t nz = wasm_f64x2_add(wasm_f64x2_add(wasm_f64x2_mul(m20, x), wasm_f64x2_mul(m21, y)), wasm_f64x2_add(wasm_f64x2_mul(m22, z), m23));
            wasm_v128_store(vx + i, nx);
            wasm_v128_store(vy + i, ny);
            wasm_v128_store(vz + i, nz);
        }
        for (; i < count; ++i) {
            double x = vx[i], y = vy[i], z = vz[i];
            vx[i] = m[0]*x + m[1]*y + m[2]*z + m[3];
            vy[i] = m[4]*x + m[5]*y + m[6]*z + m[7];
            vz[i] = m[8]*x + m[9]*y + m[10]*z + m[11];
        }
        return;
    }
#endif
    (void)tier;
    for (uint32_t i = 0; i < count; ++i) {
        double x = vx[i], y = vy[i], z = vz[i];
        vx[i] = m[0]*x + m[1]*y + m[2]*z + m[3];
        vy[i] = m[4]*x + m[5]*y + m[6]*z + m[7];
        vz[i] = m[8]*x + m[9]*y + m[10]*z + m[11];
    }
}

void bobc_simd_compute_bbox(
    bobc_simd_tier_t tier,
    const double *vx, const double *vy, const double *vz, uint32_t count,
    double out_min[3], double out_max[3])
{
    if (count == 0) {
        out_min[0] = out_min[1] = out_min[2] = 0.0;
        out_max[0] = out_max[1] = out_max[2] = 0.0;
        return;
    }
#if defined(BOBC_HAS_AVX2_TU)
    if (count >= 256u && (tier == BOBC_SIMD_AVX2 || tier == BOBC_SIMD_AVX512)) {
        bobc_avx2_compute_bbox(vx, vy, vz, count, out_min, out_max);
        return;
    }
#endif
#if defined(BOBC_HAS_NEON) && (defined(__aarch64__) || defined(_M_ARM64))
    if (count >= 64u && tier == BOBC_SIMD_NEON) {
        float64x2_t minx = vdupq_n_f64(vx[0]), maxx = minx;
        float64x2_t miny = vdupq_n_f64(vy[0]), maxy = miny;
        float64x2_t minz = vdupq_n_f64(vz[0]), maxz = minz;
        uint32_t i = 0;
        for (; i + 2 <= count; i += 2) {
            float64x2_t x = vld1q_f64(vx + i), y = vld1q_f64(vy + i), z = vld1q_f64(vz + i);
            minx = vminq_f64(minx, x); maxx = vmaxq_f64(maxx, x);
            miny = vminq_f64(miny, y); maxy = vmaxq_f64(maxy, y);
            minz = vminq_f64(minz, z); maxz = vmaxq_f64(maxz, z);
        }
        double lo0 = vminvq_f64(minx), hi0 = vmaxvq_f64(maxx);
        double lo1 = vminvq_f64(miny), hi1 = vmaxvq_f64(maxy);
        double lo2 = vminvq_f64(minz), hi2 = vmaxvq_f64(maxz);
        for (; i < count; ++i) {
            if (vx[i] < lo0) lo0 = vx[i]; if (vx[i] > hi0) hi0 = vx[i];
            if (vy[i] < lo1) lo1 = vy[i]; if (vy[i] > hi1) hi1 = vy[i];
            if (vz[i] < lo2) lo2 = vz[i]; if (vz[i] > hi2) hi2 = vz[i];
        }
        out_min[0] = lo0; out_min[1] = lo1; out_min[2] = lo2;
        out_max[0] = hi0; out_max[1] = hi1; out_max[2] = hi2;
        return;
    }
#endif
#if defined(__wasm_simd128__)
    if (tier == BOBC_SIMD_WASM128 && count >= 2) {
        v128_t minx = wasm_f64x2_splat(vx[0]), maxx = minx;
        v128_t miny = wasm_f64x2_splat(vy[0]), maxy = miny;
        v128_t minz = wasm_f64x2_splat(vz[0]), maxz = minz;
        uint32_t i = 0;
        for (; i + 2 <= count; i += 2) {
            v128_t x = wasm_v128_load(vx + i);
            v128_t y = wasm_v128_load(vy + i);
            v128_t z = wasm_v128_load(vz + i);
            minx = wasm_f64x2_pmin(minx, x); maxx = wasm_f64x2_pmax(maxx, x);
            miny = wasm_f64x2_pmin(miny, y); maxy = wasm_f64x2_pmax(maxy, y);
            minz = wasm_f64x2_pmin(minz, z); maxz = wasm_f64x2_pmax(maxz, z);
        }
        double a[2], b[2];
        wasm_v128_store(a, minx); wasm_v128_store(b, maxx);
        double lo0 = a[0] < a[1] ? a[0] : a[1], hi0 = b[0] > b[1] ? b[0] : b[1];
        wasm_v128_store(a, miny); wasm_v128_store(b, maxy);
        double lo1 = a[0] < a[1] ? a[0] : a[1], hi1 = b[0] > b[1] ? b[0] : b[1];
        wasm_v128_store(a, minz); wasm_v128_store(b, maxz);
        double lo2 = a[0] < a[1] ? a[0] : a[1], hi2 = b[0] > b[1] ? b[0] : b[1];
        for (; i < count; ++i) {
            if (vx[i] < lo0) lo0 = vx[i]; if (vx[i] > hi0) hi0 = vx[i];
            if (vy[i] < lo1) lo1 = vy[i]; if (vy[i] > hi1) hi1 = vy[i];
            if (vz[i] < lo2) lo2 = vz[i]; if (vz[i] > hi2) hi2 = vz[i];
        }
        out_min[0] = lo0; out_min[1] = lo1; out_min[2] = lo2;
        out_max[0] = hi0; out_max[1] = hi1; out_max[2] = hi2;
        return;
    }
#endif
    (void)tier;
    double lo0 = vx[0], hi0 = vx[0];
    double lo1 = vy[0], hi1 = vy[0];
    double lo2 = vz[0], hi2 = vz[0];
    for (uint32_t i = 1; i < count; ++i) {
        if (vx[i] < lo0) lo0 = vx[i]; if (vx[i] > hi0) hi0 = vx[i];
        if (vy[i] < lo1) lo1 = vy[i]; if (vy[i] > hi1) hi1 = vy[i];
        if (vz[i] < lo2) lo2 = vz[i]; if (vz[i] > hi2) hi2 = vz[i];
    }
    out_min[0] = lo0; out_min[1] = lo1; out_min[2] = lo2;
    out_max[0] = hi0; out_max[1] = hi1; out_max[2] = hi2;
}

static inline float aces_curve(float x) {
    if (x < 0.0f) x = 0.0f;
    float a = 2.51f, b = 0.03f, c = 2.43f, d = 0.59f, e = 0.14f;
    float y = (x * (a * x + b)) / (x * (c * x + d) + e);
    return y < 0.0f ? 0.0f : (y > 1.0f ? 1.0f : y);
}

static inline uint8_t linear_to_srgb_u8(float x) {
    if (x <= 0.0f) return 0u;
    if (x >= 1.0f) return 255u;
    float s = (x <= 0.0031308f) ? (x * 12.92f) : (1.055f * (float)pow((double)x, 1.0 / 2.4) - 0.055f);
    int v = (int)(s * 255.0f + 0.5f);
    return (uint8_t)(v < 0 ? 0 : (v > 255 ? 255 : v));
}

void bobc_simd_tonemap_rgba8(
    bobc_simd_tier_t tier,
    const float *hdr_rgba, uint8_t *out_rgba8, uint32_t pixel_count,
    float exposure, int tonemap_mode)
{
#if defined(BOBC_HAS_AVX2_TU)
    if (tier == BOBC_SIMD_AVX2 || tier == BOBC_SIMD_AVX512) {
        bobc_avx2_tonemap_rgba8(hdr_rgba, out_rgba8, pixel_count, exposure, tonemap_mode);
        return;
    }
#endif
    (void)tier;
    float gain = (float)pow(2.0, (double)exposure);
    for (uint32_t i = 0; i < pixel_count; ++i) {
        float r = hdr_rgba[i * 4 + 0] * gain;
        float g = hdr_rgba[i * 4 + 1] * gain;
        float b = hdr_rgba[i * 4 + 2] * gain;
        float a = hdr_rgba[i * 4 + 3];
        if (tonemap_mode != 0) {
            r = aces_curve(r);
            g = aces_curve(g);
            b = aces_curve(b);
        }
        out_rgba8[i * 4 + 0] = linear_to_srgb_u8(r);
        out_rgba8[i * 4 + 1] = linear_to_srgb_u8(g);
        out_rgba8[i * 4 + 2] = linear_to_srgb_u8(b);
        int ai = (int)(a * 255.0f + 0.5f);
        out_rgba8[i * 4 + 3] = (uint8_t)(ai < 0 ? 0 : (ai > 255 ? 255 : ai));
    }
}

int32_t bobc_simd_intersect_tris_f32(
    bobc_simd_tier_t tier,
    const float ro[3], const float rd[3],
    const float *v0x, const float *v0y, const float *v0z,
    const float *e1x, const float *e1y, const float *e1z,
    const float *e2x, const float *e2y, const float *e2z,
    uint32_t count,
    float *io_best_t, float *out_u, float *out_v, bool any_hit)
{
    if (count == 0) return -1;
#if defined(BOBC_HAS_AVX2_TU)
    if (tier == BOBC_SIMD_AVX2 || tier == BOBC_SIMD_AVX512) {
        return bobc_avx2_intersect_tris_f32(ro, rd, v0x, v0y, v0z, e1x, e1y, e1z,
                                            e2x, e2y, e2z, count, io_best_t, out_u, out_v, any_hit ? 1 : 0);
    }
#endif
#if defined(BOBC_HAS_NEON) && (defined(__aarch64__) || defined(_M_ARM64))
    if (tier == BOBC_SIMD_NEON && count >= 4u) {
        int32_t best_idx = -1;
        float best_t = *io_best_t, best_u = 0.0f, best_v = 0.0f;
        float32x4_t rox = vdupq_n_f32(ro[0]), roy = vdupq_n_f32(ro[1]), roz = vdupq_n_f32(ro[2]);
        float32x4_t rdx = vdupq_n_f32(rd[0]), rdy = vdupq_n_f32(rd[1]), rdz = vdupq_n_f32(rd[2]);
        float32x4_t eps_v = vdupq_n_f32(1e-7f), zero_v = vdupq_n_f32(0.0f), one_v = vdupq_n_f32(1.0f), tmin_v = vdupq_n_f32(1e-4f);
        uint32_t i = 0;
        for (; i + 4u <= count; i += 4u) {
            float32x4_t vx = vld1q_f32(v0x + i), vy = vld1q_f32(v0y + i), vz = vld1q_f32(v0z + i);
            float32x4_t x1 = vld1q_f32(e1x + i), y1 = vld1q_f32(e1y + i), z1 = vld1q_f32(e1z + i);
            float32x4_t x2 = vld1q_f32(e2x + i), y2 = vld1q_f32(e2y + i), z2 = vld1q_f32(e2z + i);
            float32x4_t hx = vfmsq_f32(vmulq_f32(rdy, z2), rdz, y2);
            float32x4_t hy = vfmsq_f32(vmulq_f32(rdz, x2), rdx, z2);
            float32x4_t hz = vfmsq_f32(vmulq_f32(rdx, y2), rdy, x2);
            float32x4_t det = vfmaq_f32(vfmaq_f32(vmulq_f32(x1, hx), y1, hy), z1, hz);
            uint32x4_t m = vcgtq_f32(vabsq_f32(det), eps_v);
            if (vmaxvq_u32(m) == 0u) continue;
            float32x4_t f = vdivq_f32(one_v, det);
            float32x4_t sx = vsubq_f32(rox, vx), sy = vsubq_f32(roy, vy), sz = vsubq_f32(roz, vz);
            float32x4_t u = vmulq_f32(f, vfmaq_f32(vfmaq_f32(vmulq_f32(sx, hx), sy, hy), sz, hz));
            m = vandq_u32(m, vandq_u32(vcgeq_f32(u, zero_v), vcleq_f32(u, one_v)));
            if (vmaxvq_u32(m) == 0u) continue;
            float32x4_t qx = vfmsq_f32(vmulq_f32(sy, z1), sz, y1);
            float32x4_t qy = vfmsq_f32(vmulq_f32(sz, x1), sx, z1);
            float32x4_t qz = vfmsq_f32(vmulq_f32(sx, y1), sy, x1);
            float32x4_t v = vmulq_f32(f, vfmaq_f32(vfmaq_f32(vmulq_f32(rdx, qx), rdy, qy), rdz, qz));
            m = vandq_u32(m, vandq_u32(vcgeq_f32(v, zero_v), vcleq_f32(vaddq_f32(u, v), one_v)));
            if (vmaxvq_u32(m) == 0u) continue;
            float32x4_t t = vmulq_f32(f, vfmaq_f32(vfmaq_f32(vmulq_f32(x2, qx), y2, qy), z2, qz));
            m = vandq_u32(m, vandq_u32(vcgtq_f32(t, tmin_v), vcltq_f32(t, vdupq_n_f32(best_t))));
            if (vmaxvq_u32(m) == 0u) continue;
            uint32_t mv[4]; float tv[4], uv[4], vv[4];
            vst1q_u32(mv, m); vst1q_f32(tv, t); vst1q_f32(uv, u); vst1q_f32(vv, v);
            for (int k = 0; k < 4; ++k) {
                if (mv[k] && tv[k] < best_t) {
                    best_t = tv[k]; best_u = uv[k]; best_v = vv[k]; best_idx = (int32_t)(i + (uint32_t)k);
                    if (any_hit) { *io_best_t = best_t; if (out_u) *out_u = best_u; if (out_v) *out_v = best_v; return best_idx; }
                }
            }
        }
        for (; i < count; ++i) {
            float hx = rd[1] * e2z[i] - rd[2] * e2y[i];
            float hy = rd[2] * e2x[i] - rd[0] * e2z[i];
            float hz = rd[0] * e2y[i] - rd[1] * e2x[i];
            float det = e1x[i] * hx + e1y[i] * hy + e1z[i] * hz;
            if (fabsf(det) <= 1e-7f) continue;
            float f = 1.0f / det;
            float sx = ro[0] - v0x[i], sy = ro[1] - v0y[i], sz = ro[2] - v0z[i];
            float u = f * (sx * hx + sy * hy + sz * hz);
            if (u < 0.0f || u > 1.0f) continue;
            float qx = sy * e1z[i] - sz * e1y[i], qy = sz * e1x[i] - sx * e1z[i], qz = sx * e1y[i] - sy * e1x[i];
            float v = f * (rd[0] * qx + rd[1] * qy + rd[2] * qz);
            if (v < 0.0f || u + v > 1.0f) continue;
            float t = f * (e2x[i] * qx + e2y[i] * qy + e2z[i] * qz);
            if (t > 1e-4f && t < best_t) {
                best_t = t; best_u = u; best_v = v; best_idx = (int32_t)i;
                if (any_hit) break;
            }
        }
        if (best_idx >= 0) { *io_best_t = best_t; if (out_u) *out_u = best_u; if (out_v) *out_v = best_v; }
        return best_idx;
    }
#endif
    (void)tier;
    int32_t best_idx = -1;
    float best_t = *io_best_t;
    float best_u = 0.0f, best_v = 0.0f;
    for (uint32_t i = 0; i < count; ++i) {
        float hx = rd[1] * e2z[i] - rd[2] * e2y[i];
        float hy = rd[2] * e2x[i] - rd[0] * e2z[i];
        float hz = rd[0] * e2y[i] - rd[1] * e2x[i];
        float det = e1x[i] * hx + e1y[i] * hy + e1z[i] * hz;
        if (fabsf(det) <= 1e-7f) continue;
        float f = 1.0f / det;
        float sx = ro[0] - v0x[i], sy = ro[1] - v0y[i], sz = ro[2] - v0z[i];
        float u = f * (sx * hx + sy * hy + sz * hz);
        if (u < 0.0f || u > 1.0f) continue;
        float qx = sy * e1z[i] - sz * e1y[i];
        float qy = sz * e1x[i] - sx * e1z[i];
        float qz = sx * e1y[i] - sy * e1x[i];
        float v = f * (rd[0] * qx + rd[1] * qy + rd[2] * qz);
        if (v < 0.0f || u + v > 1.0f) continue;
        float t = f * (e2x[i] * qx + e2y[i] * qy + e2z[i] * qz);
        if (t > 1e-4f && t < best_t) {
            best_t = t;
            best_u = u;
            best_v = v;
            best_idx = (int32_t)i;
            if (any_hit) break;
        }
    }
    if (best_idx >= 0) {
        *io_best_t = best_t;
        if (out_u) *out_u = best_u;
        if (out_v) *out_v = best_v;
    }
    return best_idx;
}
