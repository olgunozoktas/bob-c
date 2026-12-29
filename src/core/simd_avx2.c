#include <immintrin.h>
#include <math.h>
#include <stdint.h>

/* Isolated AVX2 + FMA translation unit (compiled with -mavx2 -mfma only) */

void bobc_avx2_transform_verts(
    double *vx, double *vy, double *vz, uint32_t count,
    const double m[12])
{
    __m256d m00 = _mm256_set1_pd(m[0]),  m01 = _mm256_set1_pd(m[1]),  m02 = _mm256_set1_pd(m[2]),  m03 = _mm256_set1_pd(m[3]);
    __m256d m10 = _mm256_set1_pd(m[4]),  m11 = _mm256_set1_pd(m[5]),  m12 = _mm256_set1_pd(m[6]),  m13 = _mm256_set1_pd(m[7]);
    __m256d m20 = _mm256_set1_pd(m[8]),  m21 = _mm256_set1_pd(m[9]),  m22 = _mm256_set1_pd(m[10]), m23 = _mm256_set1_pd(m[11]);

    uint32_t i = 0;
    for (; i + 4 <= count; i += 4) {
        __m256d x = _mm256_loadu_pd(vx + i);
        __m256d y = _mm256_loadu_pd(vy + i);
        __m256d z = _mm256_loadu_pd(vz + i);

        __m256d nx = _mm256_fmadd_pd(m00, x, _mm256_fmadd_pd(m01, y, _mm256_fmadd_pd(m02, z, m03)));
        __m256d ny = _mm256_fmadd_pd(m10, x, _mm256_fmadd_pd(m11, y, _mm256_fmadd_pd(m12, z, m13)));
        __m256d nz = _mm256_fmadd_pd(m20, x, _mm256_fmadd_pd(m21, y, _mm256_fmadd_pd(m22, z, m23)));

        _mm256_storeu_pd(vx + i, nx);
        _mm256_storeu_pd(vy + i, ny);
        _mm256_storeu_pd(vz + i, nz);
    }
    for (; i < count; ++i) {
        double x = vx[i], y = vy[i], z = vz[i];
        vx[i] = m[0]*x + m[1]*y + m[2]*z + m[3];
        vy[i] = m[4]*x + m[5]*y + m[6]*z + m[7];
        vz[i] = m[8]*x + m[9]*y + m[10]*z + m[11];
    }
}

void bobc_avx2_compute_bbox(
    const double *vx, const double *vy, const double *vz, uint32_t count,
    double out_min[3], double out_max[3])
{
    if (count < 4) {
        double lo0 = vx[0], hi0 = vx[0], lo1 = vy[0], hi1 = vy[0], lo2 = vz[0], hi2 = vz[0];
        for (uint32_t i = 1; i < count; ++i) {
            if (vx[i] < lo0) lo0 = vx[i]; if (vx[i] > hi0) hi0 = vx[i];
            if (vy[i] < lo1) lo1 = vy[i]; if (vy[i] > hi1) hi1 = vy[i];
            if (vz[i] < lo2) lo2 = vz[i]; if (vz[i] > hi2) hi2 = vz[i];
        }
        out_min[0] = lo0; out_min[1] = lo1; out_min[2] = lo2;
        out_max[0] = hi0; out_max[1] = hi1; out_max[2] = hi2;
        return;
    }
    __m256d minx = _mm256_loadu_pd(vx), maxx = minx;
    __m256d miny = _mm256_loadu_pd(vy), maxy = miny;
    __m256d minz = _mm256_loadu_pd(vz), maxz = minz;
    uint32_t i = 4;
    for (; i + 4 <= count; i += 4) {
        __m256d x = _mm256_loadu_pd(vx + i);
        __m256d y = _mm256_loadu_pd(vy + i);
        __m256d z = _mm256_loadu_pd(vz + i);
        minx = _mm256_min_pd(minx, x); maxx = _mm256_max_pd(maxx, x);
        miny = _mm256_min_pd(miny, y); maxy = _mm256_max_pd(maxy, y);
        minz = _mm256_min_pd(minz, z); maxz = _mm256_max_pd(maxz, z);
    }
    double lx[4], hx[4], ly[4], hy[4], lz[4], hz[4];
    _mm256_storeu_pd(lx, minx); _mm256_storeu_pd(hx, maxx);
    _mm256_storeu_pd(ly, miny); _mm256_storeu_pd(hy, maxy);
    _mm256_storeu_pd(lz, minz); _mm256_storeu_pd(hz, maxz);
    double lo0 = lx[0], hi0 = hx[0], lo1 = ly[0], hi1 = hy[0], lo2 = lz[0], hi2 = hz[0];
    for (int k = 1; k < 4; ++k) {
        if (lx[k] < lo0) lo0 = lx[k]; if (hx[k] > hi0) hi0 = hx[k];
        if (ly[k] < lo1) lo1 = ly[k]; if (hy[k] > hi1) hi1 = hy[k];
        if (lz[k] < lo2) lo2 = lz[k]; if (hz[k] > hi2) hi2 = hz[k];
    }
    for (; i < count; ++i) {
        if (vx[i] < lo0) lo0 = vx[i]; if (vx[i] > hi0) hi0 = vx[i];
        if (vy[i] < lo1) lo1 = vy[i]; if (vy[i] > hi1) hi1 = vy[i];
        if (vz[i] < lo2) lo2 = vz[i]; if (vz[i] > hi2) hi2 = vz[i];
    }
    out_min[0] = lo0; out_min[1] = lo1; out_min[2] = lo2;
    out_max[0] = hi0; out_max[1] = hi1; out_max[2] = hi2;
}

static inline float aces_f(float x) {
    if (x < 0.0f) x = 0.0f;
    float y = (x * (2.51f * x + 0.03f)) / (x * (2.43f * x + 0.59f) + 0.14f);
    return y < 0.0f ? 0.0f : (y > 1.0f ? 1.0f : y);
}

static inline uint8_t srgb_u8(float x) {
    if (x <= 0.0f) return 0u;
    if (x >= 1.0f) return 255u;
    float s = (x <= 0.0031308f) ? (x * 12.92f) : (1.055f * powf(x, 1.0f / 2.4f) - 0.055f);
    int v = (int)(s * 255.0f + 0.5f);
    return (uint8_t)(v < 0 ? 0 : (v > 255 ? 255 : v));
}

void bobc_avx2_tonemap_rgba8(
    const float *hdr_rgba, uint8_t *out_rgba8, uint32_t pixel_count,
    float exposure, int tonemap_mode)
{
    float gain = powf(2.0f, exposure);
    __m256 vgain = _mm256_set1_ps(gain);
    __m256 vzero = _mm256_setzero_ps();
    __m256 vone  = _mm256_set1_ps(1.0f);
    __m256 va = _mm256_set1_ps(2.51f), vb = _mm256_set1_ps(0.03f);
    __m256 vc = _mm256_set1_ps(2.43f), vd = _mm256_set1_ps(0.59f), ve = _mm256_set1_ps(0.14f);

    uint32_t i = 0;
    for (; i + 2 <= pixel_count; i += 2) {
        __m256 p = _mm256_loadu_ps(hdr_rgba + i * 4);
        __m256 s = _mm256_max_ps(_mm256_mul_ps(p, vgain), vzero);
        if (tonemap_mode != 0) {
            __m256 num = _mm256_mul_ps(s, _mm256_fmadd_ps(va, s, vb));
            __m256 den = _mm256_fmadd_ps(s, _mm256_fmadd_ps(vc, s, vd), ve);
            s = _mm256_min_ps(_mm256_max_ps(_mm256_div_ps(num, den), vzero), vone);
        }
        float tmp[8];
        _mm256_storeu_ps(tmp, s);
        for (int k = 0; k < 2; ++k) {
            out_rgba8[(i + k) * 4 + 0] = srgb_u8(tmp[k * 4 + 0]);
            out_rgba8[(i + k) * 4 + 1] = srgb_u8(tmp[k * 4 + 1]);
            out_rgba8[(i + k) * 4 + 2] = srgb_u8(tmp[k * 4 + 2]);
            int ai = (int)(hdr_rgba[(i + k) * 4 + 3] * 255.0f + 0.5f);
            out_rgba8[(i + k) * 4 + 3] = (uint8_t)(ai < 0 ? 0 : (ai > 255 ? 255 : ai));
        }
    }
    for (; i < pixel_count; ++i) {
        float r = hdr_rgba[i * 4 + 0] * gain;
        float g = hdr_rgba[i * 4 + 1] * gain;
        float b = hdr_rgba[i * 4 + 2] * gain;
        if (tonemap_mode != 0) { r = aces_f(r); g = aces_f(g); b = aces_f(b); }
        out_rgba8[i * 4 + 0] = srgb_u8(r);
        out_rgba8[i * 4 + 1] = srgb_u8(g);
        out_rgba8[i * 4 + 2] = srgb_u8(b);
        int ai = (int)(hdr_rgba[i * 4 + 3] * 255.0f + 0.5f);
        out_rgba8[i * 4 + 3] = (uint8_t)(ai < 0 ? 0 : (ai > 255 ? 255 : ai));
    }
}

int32_t bobc_avx2_intersect_tris_f32(
    const float ro[3], const float rd[3],
    const float *v0x, const float *v0y, const float *v0z,
    const float *e1x, const float *e1y, const float *e1z,
    const float *e2x, const float *e2y, const float *e2z,
    uint32_t count,
    float *io_best_t, float *out_u, float *out_v, int any_hit)
{
    int32_t best_idx = -1;
    float best_t = *io_best_t;
    float best_u = 0.0f, best_v = 0.0f;

    __m256 rox = _mm256_set1_ps(ro[0]), roy = _mm256_set1_ps(ro[1]), roz = _mm256_set1_ps(ro[2]);
    __m256 rdx = _mm256_set1_ps(rd[0]), rdy = _mm256_set1_ps(rd[1]), rdz = _mm256_set1_ps(rd[2]);
    __m256 vzero = _mm256_setzero_ps();
    __m256 vone  = _mm256_set1_ps(1.0f);
    __m256 veps  = _mm256_set1_ps(1e-7f);
    __m256 vtmin = _mm256_set1_ps(1e-4f);
    __m256 vabs_mask = _mm256_castsi256_ps(_mm256_set1_epi32(0x7FFFFFFF));

    uint32_t i = 0;
    for (; i + 8u <= count; i += 8u) {
        __m256 e1_x = _mm256_loadu_ps(e1x + i);
        __m256 e1_y = _mm256_loadu_ps(e1y + i);
        __m256 e1_z = _mm256_loadu_ps(e1z + i);
        __m256 e2_x = _mm256_loadu_ps(e2x + i);
        __m256 e2_y = _mm256_loadu_ps(e2y + i);
        __m256 e2_z = _mm256_loadu_ps(e2z + i);

        /* h = cross(rd, e2) */
        __m256 hx = _mm256_fmsub_ps(rdy, e2_z, _mm256_mul_ps(rdz, e2_y));
        __m256 hy = _mm256_fmsub_ps(rdz, e2_x, _mm256_mul_ps(rdx, e2_z));
        __m256 hz = _mm256_fmsub_ps(rdx, e2_y, _mm256_mul_ps(rdy, e2_x));

        /* det = dot(e1, h) */
        __m256 det = _mm256_fmadd_ps(e1_x, hx, _mm256_fmadd_ps(e1_y, hy, _mm256_mul_ps(e1_z, hz)));
        __m256 m_det = _mm256_cmp_ps(_mm256_and_ps(det, vabs_mask), veps, _CMP_GT_OQ);
        if (_mm256_movemask_ps(m_det) == 0) continue;

        __m256 inv_det = _mm256_div_ps(vone, _mm256_blendv_ps(vone, det, m_det));

        /* s = ro - v0 */
        __m256 sx = _mm256_sub_ps(rox, _mm256_loadu_ps(v0x + i));
        __m256 sy = _mm256_sub_ps(roy, _mm256_loadu_ps(v0y + i));
        __m256 sz = _mm256_sub_ps(roz, _mm256_loadu_ps(v0z + i));

        /* u = dot(s, h) * inv_det */
        __m256 u = _mm256_mul_ps(_mm256_fmadd_ps(sx, hx, _mm256_fmadd_ps(sy, hy, _mm256_mul_ps(sz, hz))), inv_det);
        __m256 m_u = _mm256_and_ps(m_det, _mm256_and_ps(_mm256_cmp_ps(u, vzero, _CMP_GE_OQ),
                                                        _mm256_cmp_ps(u, vone, _CMP_LE_OQ)));
        if (_mm256_movemask_ps(m_u) == 0) continue;

        /* q = cross(s, e1) */
        __m256 qx = _mm256_fmsub_ps(sy, e1_z, _mm256_mul_ps(sz, e1_y));
        __m256 qy = _mm256_fmsub_ps(sz, e1_x, _mm256_mul_ps(sx, e1_z));
        __m256 qz = _mm256_fmsub_ps(sx, e1_y, _mm256_mul_ps(sy, e1_x));

        /* v = dot(rd, q) * inv_det */
        __m256 v = _mm256_mul_ps(_mm256_fmadd_ps(rdx, qx, _mm256_fmadd_ps(rdy, qy, _mm256_mul_ps(rdz, qz))), inv_det);
        __m256 m_uv = _mm256_and_ps(m_u, _mm256_and_ps(_mm256_cmp_ps(v, vzero, _CMP_GE_OQ),
                                                       _mm256_cmp_ps(_mm256_add_ps(u, v), vone, _CMP_LE_OQ)));
        if (_mm256_movemask_ps(m_uv) == 0) continue;

        /* t = dot(e2, q) * inv_det */
        __m256 t = _mm256_mul_ps(_mm256_fmadd_ps(e2_x, qx, _mm256_fmadd_ps(e2_y, qy, _mm256_mul_ps(e2_z, qz))), inv_det);
        __m256 vbest = _mm256_set1_ps(best_t);
        __m256 m_hit = _mm256_and_ps(m_uv, _mm256_and_ps(_mm256_cmp_ps(t, vtmin, _CMP_GT_OQ),
                                                         _mm256_cmp_ps(t, vbest, _CMP_LT_OQ)));
        int mask = _mm256_movemask_ps(m_hit);
        if (mask != 0) {
            float ts[8], us[8], vs[8];
            _mm256_storeu_ps(ts, t);
            _mm256_storeu_ps(us, u);
            _mm256_storeu_ps(vs, v);
            for (int k = 0; k < 8; ++k) {
                if ((mask & (1 << k)) && ts[k] < best_t) {
                    best_t = ts[k];
                    best_u = us[k];
                    best_v = vs[k];
                    best_idx = (int32_t)(i + (uint32_t)k);
                    if (any_hit) {
                        *io_best_t = best_t;
                        if (out_u) *out_u = best_u;
                        if (out_v) *out_v = best_v;
                        return best_idx;
                    }
                }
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
