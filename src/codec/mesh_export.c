#include "core/internal.h"

/* =========================================================================
 * Multi-Format 3D Exporters:
 * GLB (via formally contracted bobc_kernel_pack_glb), glTF, STL (bin/ascii),
 * OBJ, 3MF (valid stored ZIP + XML), STEP (AP214 faceted B-rep), USDA/USDZ,
 * PLY, OFF, AMF, DAE (Collada), X3D, WRL (VRML), SVG
 * ========================================================================= */

static bobc_status_t w_str(bobc_writer_t *w, const char *s) {
    return bobc_writer_write_all(w, (const uint8_t *)s, strlen(s));
}

static uint32_t zip_crc32(const uint8_t *data, size_t len) {
    uint32_t c = 0xFFFFFFFFu;
    for (size_t i = 0; i < len; ++i) {
        c ^= data[i];
        for (int k = 0; k < 8; ++k) c = (c & 1u) ? (0xEDB88320u ^ (c >> 1)) : (c >> 1);
    }
    return c ^ 0xFFFFFFFFu;
}

typedef struct {
    const char *name;
    const uint8_t *data;
    size_t len;
    uint32_t local_off;
    uint32_t crc;
} zip_entry_t;

/* Pure C23 uncompressed ZIP writer (3MF & 64-byte-aligned Apple/Pixar USDZ containers!) */
static bobc_status_t write_stored_zip_ex(bobc_writer_t *w, zip_entry_t *entries, uint32_t count, bool align64) {
    uint64_t start_off = w->bytes_written;
    bobc_status_t st;
    for (uint32_t i = 0; i < count; ++i) {
        entries[i].local_off = (uint32_t)(w->bytes_written - start_off);
        entries[i].crc = zip_crc32(entries[i].data, entries[i].len);
        uint16_t nlen = (uint16_t)strlen(entries[i].name);
        uint16_t xlen = 0u;
        uint8_t extra[68] = {0};
        if (align64) {
            uint64_t data_off = (w->bytes_written - start_off) + 30u + (uint64_t)nlen;
            uint32_t rem = (uint32_t)(data_off & 63u);
            if (rem != 0u) {
                uint32_t pad = 64u - rem;
                if (pad < 4u) pad += 64u;
                xlen = (uint16_t)pad;
                bobc_write_le16(extra + 0, 0x1986u); /* Official Pixar USDZ alignment extra field ID */
                bobc_write_le16(extra + 2, (uint16_t)(pad - 4u));
            }
        }
        uint8_t lfh[30] = {0};
        bobc_write_le32(lfh + 0,  0x04034B50u);
        bobc_write_le16(lfh + 4,  20u);
        bobc_write_le32(lfh + 14, entries[i].crc);
        bobc_write_le32(lfh + 18, (uint32_t)entries[i].len);
        bobc_write_le32(lfh + 22, (uint32_t)entries[i].len);
        bobc_write_le16(lfh + 26, nlen);
        bobc_write_le16(lfh + 28, xlen);
        if ((st = bobc_writer_write_all(w, lfh, 30)) != BOBC_OK) return st;
        if ((st = bobc_writer_write_all(w, (const uint8_t *)entries[i].name, nlen)) != BOBC_OK) return st;
        if (xlen > 0u && (st = bobc_writer_write_all(w, extra, xlen)) != BOBC_OK) return st;
        if ((st = bobc_writer_write_all(w, entries[i].data, entries[i].len)) != BOBC_OK) return st;
    }
    uint32_t cd_off = (uint32_t)(w->bytes_written - start_off);
    for (uint32_t i = 0; i < count; ++i) {
        uint16_t nlen = (uint16_t)strlen(entries[i].name);
        uint8_t cdfh[46] = {0};
        bobc_write_le32(cdfh + 0,  0x02014B50u);
        bobc_write_le16(cdfh + 4,  20u);
        bobc_write_le16(cdfh + 6,  20u);
        bobc_write_le32(cdfh + 16, entries[i].crc);
        bobc_write_le32(cdfh + 20, (uint32_t)entries[i].len);
        bobc_write_le32(cdfh + 24, (uint32_t)entries[i].len);
        bobc_write_le16(cdfh + 28, nlen);
        bobc_write_le32(cdfh + 42, entries[i].local_off);
        if ((st = bobc_writer_write_all(w, cdfh, 46)) != BOBC_OK) return st;
        if ((st = bobc_writer_write_all(w, (const uint8_t *)entries[i].name, nlen)) != BOBC_OK) return st;
    }
    uint32_t cd_sz = (uint32_t)(w->bytes_written - start_off) - cd_off;
    uint8_t eocd[22] = {0};
    bobc_write_le32(eocd + 0,  0x06054B50u);
    bobc_write_le16(eocd + 8,  (uint16_t)count);
    bobc_write_le16(eocd + 10, (uint16_t)count);
    bobc_write_le32(eocd + 12, cd_sz);
    bobc_write_le32(eocd + 16, cd_off);
    return bobc_writer_write_all(w, eocd, 22);
}

static bobc_status_t write_stored_zip(bobc_writer_t *w, zip_entry_t *entries, uint32_t count) {
    return write_stored_zip_ex(w, entries, count, false);
}

static void get_part_range(const bobc_scene_t *scene, const bobc_export_opts_t *opts, size_t *s, size_t *e) {
    if (scene->part_count == 0) { *s = 0; *e = 0; return; }
    if (opts->scene_all || opts->merge_single_mesh) { *s = 0; *e = scene->part_count; }
    else { *s = scene->last_part_idx; *e = scene->last_part_idx + 1; }
}

static inline float srgb_to_lin(float c) {
    return (c <= 0.04045f) ? (c / 12.92f) : (float)pow(((double)c + 0.055) / 1.055, 2.4);
}

static bool append_base64(bobc_buf_t *dst, const uint8_t *src, size_t len) {
    static const char B64[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    for (size_t i = 0; i < len; i += 3) {
        uint32_t v = ((uint32_t)src[i]) << 16;
        if (i + 1 < len) v |= ((uint32_t)src[i + 1]) << 8;
        if (i + 2 < len) v |= (uint32_t)src[i + 2];
        char out[4];
        out[0] = B64[(v >> 18) & 63u];
        out[1] = B64[(v >> 12) & 63u];
        out[2] = (i + 1 < len) ? B64[(v >> 6) & 63u] : '=';
        out[3] = (i + 2 < len) ? B64[v & 63u] : '=';
        if (!bobc_buf_append(dst, out, 4)) return false;
    }
    return true;
}

static bool append_json_escaped(bobc_buf_t *b, const char *s) {
    if (!bobc_buf_append(b, "\"", 1)) return false;
    if (s) {
        for (; *s; ++s) {
            unsigned char c = (unsigned char)*s;
            if (c == '"' || c == '\\') {
                char esc[2] = { '\\', (char)c };
                if (!bobc_buf_append(b, esc, 2)) return false;
            } else if (c >= 0x20u) {
                if (!bobc_buf_append(b, s, 1)) return false;
            }
        }
    }
    return bobc_buf_append(b, "\"", 1);
}

static bobc_status_t glb_buf_writer_fn(void *user, const uint8_t *data, size_t len) {
    bobc_buf_t *b = (bobc_buf_t *)user;
    return bobc_buf_append(b, data, len) ? BOBC_OK : BOBC_ERR_OOM;
}

static inline double glb_hash2d(int ix, int iy, int period) {
    int px = ((ix % period) + period) % period;
    int py = ((iy % period) + period) % period;
    uint64_t h = bobc_hash_mix64((uint64_t)(uint32_t)px, (uint64_t)(uint32_t)py ^ 0x9E3779B97F4A7C15ULL);
    return (double)(h & 0xFFFFFFULL) / (double)0x1000000ULL;
}

static double glb_tile_noise(double u, double v, int period) {
    double x = u * (double)period;
    double y = v * (double)period;
    int ix = (int)floor(x), iy = (int)floor(y);
    double fx = x - floor(x), fy = y - floor(y);
    double sx = fx * fx * (3.0 - 2.0 * fx);
    double sy = fy * fy * (3.0 - 2.0 * fy);
    double a = glb_hash2d(ix,     iy,     period);
    double b = glb_hash2d(ix + 1, iy,     period);
    double c = glb_hash2d(ix,     iy + 1, period);
    double d = glb_hash2d(ix + 1, iy + 1, period);
    return (a + (b - a) * sx) + ((c + (d - c) * sx) - (a + (b - a) * sx)) * sy;
}

static double glb_tile_fbm(double u, double v, int base_period) {
    double sum = 0.0, amp = 0.5;
    int p = base_period < 2 ? 2 : base_period;
    for (int oct = 0; oct < 4; ++oct) {
        sum += amp * glb_tile_noise(u, v, p);
        p *= 2;
        amp *= 0.5;
    }
    return sum;
}

static bool glb_has_weathering(const bobc_material_t *mat) {
    return mat && (mat->wear > 0.01f || mat->dirt > 0.01f || mat->grime > 0.01f);
}

static bool glb_bake_procedural_albedo_png(bobc_ctx_t *ctx, const bobc_material_t *mat, bobc_buf_t *out_png) {
    bool has_w = glb_has_weathering(mat);
    if (!ctx || !mat || (mat->shader == BOBC_SHADER_NONE && !has_w)) return false;
    const uint32_t W = 128u, H = 128u;
    uint8_t *rgba = (uint8_t *)bobc_alloc(ctx, (size_t)W * (size_t)H * 4u);
    if (!rgba) return false;
    double sc = mat->scale > 1e-4f ? (double)mat->scale : 4.0;
    int per = (int)bobc_clamp(floor(sc + 0.5), 2.0, 32.0);
    for (uint32_t y = 0; y < H; ++y) {
        double v = ((double)y + 0.5) / (double)H;
        for (uint32_t x = 0; x < W; ++x) {
            double u = ((double)x + 0.5) / (double)W;
            double r = mat->color[0], g = mat->color[1], b = mat->color[2];
            if (mat->shader != BOBC_SHADER_NONE) {
                double t = 0.5;
                switch (mat->shader) {
                    case BOBC_SHADER_CHECKER: {
                        int cx = (int)floor(u * (double)per), cy = (int)floor(v * (double)per);
                        t = ((cx + cy) & 1) ? 1.0 : 0.0;
                        break;
                    }
                    case BOBC_SHADER_NOISE:
                        t = glb_tile_fbm(u, v, per);
                        break;
                    case BOBC_SHADER_MARBLE:
                        t = 0.5 + 0.5 * sin(2.0 * BOBC_PI * (u * (double)per + 1.8 * glb_tile_fbm(u, v, per)));
                        break;
                    case BOBC_SHADER_WOOD: {
                        double n = glb_tile_fbm(u, v, per);
                        double rings = (u * (double)per + 0.65 * n);
                        t = rings - floor(rings);
                        break;
                    }
                    case BOBC_SHADER_GRADIENT:
                        t = v;
                        break;
                    case BOBC_SHADER_BRICK: {
                        int row = (int)floor(v * (double)per);
                        double bx = u * (double)per + ((row & 1) ? 0.5 : 0.0);
                        double fx = bx - floor(bx), fy = (v * (double)per) - floor(v * (double)per);
                        t = (fx < 0.06 || fy < 0.08) ? 1.0 : 0.15 * glb_tile_noise(u, v, per * 2);
                        break;
                    }
                    case BOBC_SHADER_STRIPES:
                        t = ((int)floor(u * (double)per * 2.0) & 1) ? 1.0 : 0.0;
                        break;
                    case BOBC_SHADER_WAVE:
                    case BOBC_SHADER_RIPPLE:
                        t = 0.5 + 0.5 * sin(2.0 * BOBC_PI * (u * (double)per + 0.35 * sin(2.0 * BOBC_PI * v * (double)per)));
                        break;
                    default:
                        t = glb_tile_fbm(u, v, per);
                        break;
                }
                t = bobc_clamp(t, 0.0, 1.0);
                r = mat->color[0] * (1.0 - t) + mat->color2[0] * t;
                g = mat->color[1] * (1.0 - t) + mat->color2[1] * t;
                b = mat->color[2] * (1.0 - t) + mat->color2[2] * t;
            }
            if (has_w) {
                if (mat->wear > 0.01f) {
                    double wn = glb_tile_fbm(u + 0.17, v + 0.31, 6);
                    double wmask = bobc_clamp((wn - (0.68 - 0.30 * (double)mat->wear)) * 4.2, 0.0, 1.0) * (double)mat->wear;
                    r = r * (1.0 - wmask * 0.85) + 0.68 * wmask * 0.85;
                    g = g * (1.0 - wmask * 0.85) + 0.70 * wmask * 0.85;
                    b = b * (1.0 - wmask * 0.85) + 0.72 * wmask * 0.85;
                }
                if (mat->dirt > 0.01f) {
                    double dn = glb_tile_fbm(u + 0.53, v + 0.11, 5);
                    double dmask = bobc_clamp((0.35 + 0.75 * dn) * (double)mat->dirt * 0.75, 0.0, 0.85);
                    r = r * (1.0 - dmask) + 0.40 * dmask;
                    g = g * (1.0 - dmask) + 0.33 * dmask;
                    b = b * (1.0 - dmask) + 0.24 * dmask;
                }
                if (mat->grime > 0.01f) {
                    double gn = glb_tile_fbm(u + 0.79, v + 0.61, 7);
                    double gmask = bobc_clamp(gn * (double)mat->grime * 0.95, 0.0, 0.72);
                    double dark = 1.0 - 0.55 * gmask;
                    r *= dark; g *= dark; b *= dark;
                }
            }
            size_t idx = ((size_t)y * W + x) * 4u;
            rgba[idx + 0] = (uint8_t)bobc_clamp(r * 255.0 + 0.5, 0.0, 255.0);
            rgba[idx + 1] = (uint8_t)bobc_clamp(g * 255.0 + 0.5, 0.0, 255.0);
            rgba[idx + 2] = (uint8_t)bobc_clamp(b * 255.0 + 0.5, 0.0, 255.0);
            rgba[idx + 3] = 255u;
        }
    }
    bobc_writer_t w = { out_png, glb_buf_writer_fn, 0, 0 };
    bobc_status_t st = bobc_encode_png_rgba8(ctx, rgba, W, H, &w);
    bobc_free(ctx, rgba, (size_t)W * (size_t)H * 4u);
    return (st == BOBC_OK && out_png->len > 0);
}

/* Bake glTF 2.0 packed ORM texture (R=Occlusion, G=Roughness, B=Metallic) matching path-tracer wear/dirt/grime */
static bool glb_bake_orm_png(bobc_ctx_t *ctx, const bobc_material_t *mat, bobc_buf_t *out_png) {
    if (!ctx || !glb_has_weathering(mat)) return false;
    const uint32_t W = 128u, H = 128u;
    uint8_t *rgba = (uint8_t *)bobc_alloc(ctx, (size_t)W * (size_t)H * 4u);
    if (!rgba) return false;
    for (uint32_t y = 0; y < H; ++y) {
        double v = ((double)y + 0.5) / (double)H;
        for (uint32_t x = 0; x < W; ++x) {
            double u = ((double)x + 0.5) / (double)W;
            double occ = 1.0;
            double rough = bobc_clamp((double)mat->roughness, 0.04, 1.0);
            double metal = bobc_clamp((double)mat->metallic, 0.0, 1.0);
            if (mat->wear > 0.01f) {
                double wn = glb_tile_fbm(u + 0.17, v + 0.31, 6);
                double wmask = bobc_clamp((wn - (0.68 - 0.30 * (double)mat->wear)) * 4.2, 0.0, 1.0) * (double)mat->wear;
                metal = metal + (0.88 - metal) * wmask;
                rough = rough + (0.28 - rough) * wmask;
            }
            if (mat->dirt > 0.01f) {
                double dn = glb_tile_fbm(u + 0.53, v + 0.11, 5);
                double dmask = bobc_clamp((0.35 + 0.75 * dn) * (double)mat->dirt * 0.75, 0.0, 0.85);
                rough = rough + (0.94 - rough) * dmask;
                metal *= (1.0 - dmask);
                occ *= (1.0 - 0.18 * dmask);
            }
            if (mat->grime > 0.01f) {
                double gn = glb_tile_fbm(u + 0.79, v + 0.61, 7);
                double gmask = bobc_clamp(gn * (double)mat->grime * 0.95, 0.0, 0.72);
                rough = rough + (0.86 - rough) * gmask * 0.70;
                occ *= (1.0 - 0.42 * gmask);
            }
            size_t idx = ((size_t)y * W + x) * 4u;
            rgba[idx + 0] = (uint8_t)bobc_clamp(occ * 255.0 + 0.5, 0.0, 255.0);
            rgba[idx + 1] = (uint8_t)bobc_clamp(rough * 255.0 + 0.5, 0.0, 255.0);
            rgba[idx + 2] = (uint8_t)bobc_clamp(metal * 255.0 + 0.5, 0.0, 255.0);
            rgba[idx + 3] = 255u;
        }
    }
    bobc_writer_t w = { out_png, glb_buf_writer_fn, 0, 0 };
    bobc_status_t st = bobc_encode_png_rgba8(ctx, rgba, W, H, &w);
    bobc_free(ctx, rgba, (size_t)W * (size_t)H * 4u);
    return (st == BOBC_OK && out_png->len > 0);
}

static bool glb_bake_bump_normal_png(bobc_ctx_t *ctx, const bobc_material_t *mat, bobc_buf_t *out_png) {
    if (!ctx || !mat || (mat->bump <= 0.005f && !mat->bump_tex)) return false;
    const uint32_t W = 128u, H = 128u;
    float *hmap = (float *)bobc_alloc(ctx, (size_t)W * (size_t)H * sizeof(float));
    uint8_t *rgba = (uint8_t *)bobc_alloc(ctx, (size_t)W * (size_t)H * 4u);
    if (!hmap || !rgba) {
        if (hmap) bobc_free(ctx, hmap, (size_t)W * (size_t)H * sizeof(float));
        if (rgba) bobc_free(ctx, rgba, (size_t)W * (size_t)H * 4u);
        return false;
    }
    for (uint32_t y = 0; y < H; ++y) {
        double v = ((double)y + 0.5) / (double)H;
        for (uint32_t x = 0; x < W; ++x) {
            double u = ((double)x + 0.5) / (double)W;
            if (mat->bump_tex && mat->bump_tex->rgba && mat->bump_tex->width > 0 && mat->bump_tex->height > 0) {
                uint32_t tx = (uint32_t)(u * (double)mat->bump_tex->width) % mat->bump_tex->width;
                uint32_t ty = (uint32_t)(v * (double)mat->bump_tex->height) % mat->bump_tex->height;
                const uint8_t *p = &mat->bump_tex->rgba[((size_t)ty * mat->bump_tex->width + tx) * 4u];
                hmap[(size_t)y * W + x] = (0.299f * p[0] + 0.587f * p[1] + 0.114f * p[2]) / 255.0f;
            } else {
                hmap[(size_t)y * W + x] = (float)glb_tile_fbm(u, v, 8);
            }
        }
    }
    double str = bobc_clamp((double)(mat->bump > 0.0f ? mat->bump : 0.05f) * 32.0, 0.25, 6.0);
    for (uint32_t y = 0; y < H; ++y) {
        uint32_t ym = (y + H - 1u) % H, yp = (y + 1u) % H;
        for (uint32_t x = 0; x < W; ++x) {
            uint32_t xm = (x + W - 1u) % W, xp = (x + 1u) % W;
            double dx = ((double)hmap[(size_t)y * W + xp] - (double)hmap[(size_t)y * W + xm]) * str;
            double dy = ((double)hmap[(size_t)yp * W + x] - (double)hmap[(size_t)ym * W + x]) * str;
            double nx = -dx, ny = -dy, nz = 1.0;
            double inv = 1.0 / sqrt(nx * nx + ny * ny + nz * nz);
            nx *= inv; ny *= inv; nz *= inv;
            size_t idx = ((size_t)y * W + x) * 4u;
            rgba[idx + 0] = (uint8_t)bobc_clamp((nx * 0.5 + 0.5) * 255.0 + 0.5, 0.0, 255.0);
            rgba[idx + 1] = (uint8_t)bobc_clamp((ny * 0.5 + 0.5) * 255.0 + 0.5, 0.0, 255.0);
            rgba[idx + 2] = (uint8_t)bobc_clamp((nz * 0.5 + 0.5) * 255.0 + 0.5, 0.0, 255.0);
            rgba[idx + 3] = 255u;
        }
    }
    bobc_free(ctx, hmap, (size_t)W * (size_t)H * sizeof(float));
    bobc_writer_t w = { out_png, glb_buf_writer_fn, 0, 0 };
    bobc_status_t st = bobc_encode_png_rgba8(ctx, rgba, W, H, &w);
    bobc_free(ctx, rgba, (size_t)W * (size_t)H * 4u);
    return (st == BOBC_OK && out_png->len > 0);
}

static inline float glb_norm_zero(float f) { return (f == 0.0f) ? 0.0f : f; }

static inline uint32_t glb_f32_bits(float f) {
    f = glb_norm_zero(f);
    uint32_t u = 0;
    memcpy(&u, &f, 4);
    return u;
}

static void glb_euler_zup_to_quat(double rx_deg, double ry_deg, double rz_deg, float out_q[4]) {
    double rx = bobc_deg2rad(rx_deg);
    double ry = bobc_deg2rad(ry_deg);
    double rz = bobc_deg2rad(rz_deg);
    double cx = cos(rx * 0.5), sx = sin(rx * 0.5);
    double cy = cos(-ry * 0.5), sy = sin(-ry * 0.5);
    double cz = cos(rz * 0.5), sz = sin(rz * 0.5);
    double q1w = cy * cx, q1x = cy * sx, q1y = sy * sx, q1z = sy * cx;
    double qw = cz * q1w - sz * q1y;
    double qx = cz * q1x + sz * q1z;
    double qy = cz * q1y + sz * q1w;
    double qz = cz * q1z - sz * q1x;
    double ql = sqrt(qx*qx + qy*qy + qz*qz + qw*qw);
    if (ql > 1e-12) { qx /= ql; qy /= ql; qz /= ql; qw /= ql; }
    else { qx = 0.0; qy = 0.0; qz = 0.0; qw = 1.0; }
    out_q[0] = glb_norm_zero((float)qx);
    out_q[1] = glb_norm_zero((float)qy);
    out_q[2] = glb_norm_zero((float)qz);
    out_q[3] = glb_norm_zero((float)qw);
}

/* Unit quaternion rotating glTF local -Z forward onto unit target direction dir_yup (Y-up) */
static void glb_look_quat_yup(const double dir_yup[3], float out_q[4]) {
    double fl = sqrt(dir_yup[0]*dir_yup[0] + dir_yup[1]*dir_yup[1] + dir_yup[2]*dir_yup[2]);
    if (fl < 1e-12) { out_q[0] = 0.0f; out_q[1] = 0.0f; out_q[2] = 0.0f; out_q[3] = 1.0f; return; }
    double fx = dir_yup[0] / fl, fy = dir_yup[1] / fl, fz = dir_yup[2] / fl;
    double upx = 0.0, upy = 1.0, upz = 0.0;
    if (fabs(fy) > 0.999) { upx = 0.0; upy = 0.0; upz = 1.0; }
    /* r = normalize(cross(f, up)) */
    double rx = fy * upz - fz * upy;
    double ry = fz * upx - fx * upz;
    double rz = fx * upy - fy * upx;
    double rl = sqrt(rx*rx + ry*ry + rz*rz);
    if (rl > 1e-12) { rx /= rl; ry /= rl; rz /= rl; } else { rx = 1.0; ry = 0.0; rz = 0.0; }
    /* u = cross(r, f) */
    double ux = ry * fz - rz * fy;
    double uy = rz * fx - rx * fz;
    double uz = rx * fy - ry * fx;
    /* Columns [r, u, -f] */
    double m00 = rx, m01 = ux, m02 = -fx;
    double m10 = ry, m11 = uy, m12 = -fy;
    double m20 = rz, m21 = uz, m22 = -fz;
    double tr = m00 + m11 + m22;
    double qx, qy, qz, qw;
    if (tr > 0.0) {
        double s = sqrt(tr + 1.0) * 2.0;
        qw = 0.25 * s;
        qx = (m21 - m12) / s;
        qy = (m02 - m20) / s;
        qz = (m10 - m01) / s;
    } else if (m00 > m11 && m00 > m22) {
        double s = sqrt(1.0 + m00 - m11 - m22) * 2.0;
        qw = (m21 - m12) / s;
        qx = 0.25 * s;
        qy = (m01 + m10) / s;
        qz = (m02 + m20) / s;
    } else if (m11 > m22) {
        double s = sqrt(1.0 + m11 - m00 - m22) * 2.0;
        qw = (m02 - m20) / s;
        qx = (m01 + m10) / s;
        qy = 0.25 * s;
        qz = (m12 + m21) / s;
    } else {
        double s = sqrt(1.0 + m22 - m00 - m11) * 2.0;
        qw = (m10 - m01) / s;
        qx = (m02 + m20) / s;
        qy = (m12 + m21) / s;
        qz = 0.25 * s;
    }
    double ql = sqrt(qx*qx + qy*qy + qz*qz + qw*qw);
    if (ql > 1e-12) { qx /= ql; qy /= ql; qz /= ql; qw /= ql; }
    else { qx = 0.0; qy = 0.0; qz = 0.0; qw = 1.0; }
    out_q[0] = glb_norm_zero((float)qx);
    out_q[1] = glb_norm_zero((float)qy);
    out_q[2] = glb_norm_zero((float)qz);
    out_q[3] = glb_norm_zero((float)qw);
}

typedef struct {
    uint64_t hash;
    size_t bin_off;
    size_t byte_len;
    uint32_t tex_idx;
} glb_tex_dedup_t;

static int32_t glb_emit_image_dedup(
    const uint8_t *bytes, size_t len, const char *mime,
    bobc_buf_t *bin, bobc_buf_t *imgs_json, bobc_buf_t *texs_json, bobc_buf_t *bvs_json,
    uint32_t *bv_idx, uint32_t *tex_emitted,
    glb_tex_dedup_t *dedup, uint32_t *dedup_n, uint32_t dedup_cap, bool *oom)
{
    if (!bytes || len == 0u) return -1;
    uint64_t h = bobc_fnv1a64(bytes, len);
    for (uint32_t k = 0; k < *dedup_n; ++k) {
        if (dedup[k].hash == h && dedup[k].byte_len == len &&
            dedup[k].bin_off + len <= bin->len &&
            memcmp(bin->data + dedup[k].bin_off, bytes, len) == 0) {
            return (int32_t)dedup[k].tex_idx;
        }
    }
    while (bin->len & 3u) {
        uint8_t z0 = 0;
        if (!bobc_buf_append(bin, &z0, 1)) { *oom = true; return -1; }
    }
    size_t img_off = bin->len;
    if (!bobc_buf_append(bin, bytes, len)) { *oom = true; return -1; }
    while (bin->len & 3u) {
        uint8_t z0 = 0;
        if (!bobc_buf_append(bin, &z0, 1)) { *oom = true; return -1; }
    }
    uint32_t img_bv = (*bv_idx)++;
    uint32_t tidx = (*tex_emitted)++;
    char tmp[160];
    snprintf(tmp, sizeof(tmp), ",{\"bufferView\":%u,\"mimeType\":\"%s\"}", img_bv, mime);
    if (!bobc_buf_append(imgs_json, tidx ? tmp : tmp + 1, strlen(tidx ? tmp : tmp + 1))) { *oom = true; return -1; }
    snprintf(tmp, sizeof(tmp), ",{\"source\":%u}", tidx);
    if (!bobc_buf_append(texs_json, tidx ? tmp : tmp + 1, strlen(tidx ? tmp : tmp + 1))) { *oom = true; return -1; }
    snprintf(tmp, sizeof(tmp), ",{\"buffer\":0,\"byteOffset\":%zu,\"byteLength\":%zu}", img_off, len);
    if (!bobc_buf_append(bvs_json, tmp, strlen(tmp))) { *oom = true; return -1; }
    if (*dedup_n < dedup_cap) {
        dedup[*dedup_n].hash = h;
        dedup[*dedup_n].bin_off = img_off;
        dedup[*dedup_n].byte_len = len;
        dedup[*dedup_n].tex_idx = tidx;
        (*dedup_n)++;
    }
    return (int32_t)tidx;
}

typedef struct {
    bobc_ctx_t *ctx;
    bobc_buf_t *bin;
    bobc_buf_t *imgs_json;
    bobc_buf_t *texs_json;
    bobc_buf_t *bvs_json;
    bobc_buf_t *mats_json;
    uint32_t *bv_idx;
    uint32_t *tex_emitted;
    uint32_t *mat_emitted;
    glb_tex_dedup_t *tex_dedup;
    uint32_t *tex_dedup_n;
    bool *used_ext_clearcoat;
    bool *used_ext_transmission;
    bool *used_ext_ior;
    bool *used_ext_volume;
    bool *used_ext_iridescence;
    bool *used_ext_dispersion;
    bool *used_ext_specular;
    bool *used_ext_aniso;
    bool *used_ext_sheen;
    bool *used_ext_emissive_strength;
    bool *used_ext_diffuse_trans;
    bool *used_ext_unlit;
    bool *used_ext_tex_transform;
} glb_mat_emit_ctx_t;

static int32_t glb_emit_material_json(
    glb_mat_emit_ctx_t *mc,
    const bobc_material_t *mat,
    const char *fallback_name)
{
    uint32_t midx = *mc->mat_emitted;
    bool ok = true;
    if (midx > 0u) ok = bobc_buf_append(mc->mats_json, ",", 1);
    if (!ok) return -1;

    float r = srgb_to_lin(mat->color[0]);
    float g = srgb_to_lin(mat->color[1]);
    float b = srgb_to_lin(mat->color[2]);
    float a = mat->color[3];
    bool has_cc = (mat->clearcoat > 0.01f && a > 0.01f);
    bool has_tr = (mat->transmission > 0.05f && a > 0.01f);
    bool has_ior = (has_tr && fabs((double)mat->ior - 1.5) > 0.005 && mat->ior >= 1.0f);
    bool has_vol = (has_tr && mat->thickness > 0.0005f);
    bool has_irid = (mat->iridescence > 0.01f && a > 0.01f);
    bool has_disp = (has_tr && mat->dispersion > 0.0005f);
    bool has_spec = (a > 0.01f && (mat->spec_factor < 0.995f ||
                     mat->spec_color[0] < 0.995f || mat->spec_color[1] < 0.995f || mat->spec_color[2] < 0.995f));
    bool has_aniso = (mat->aniso > 0.01f && a > 0.01f);
    bool has_sheen = (mat->sheen > 0.01f && a > 0.01f);
    bool has_em_str = (mat->emission > 1.001f);
    bool has_diff_trans = (mat->diffuse_trans > 0.01f && a > 0.01f);
    bool has_unlit = (mat->unlit && a > 0.01f);
    bool has_uv_xform = (fabs((double)mat->uv_offset[0]) > 1e-5 || fabs((double)mat->uv_offset[1]) > 1e-5 ||
                         fabs((double)mat->uv_scale[0] - 1.0) > 1e-4 || fabs((double)mat->uv_scale[1] - 1.0) > 1e-4 ||
                         fabs((double)mat->uv_rot_deg) > 1e-3);
    bool is_blend = (a < 0.999f);
    if (has_cc) *mc->used_ext_clearcoat = true;
    if (has_tr) *mc->used_ext_transmission = true;
    if (has_ior) *mc->used_ext_ior = true;
    if (has_vol) *mc->used_ext_volume = true;
    if (has_irid) *mc->used_ext_iridescence = true;
    if (has_disp) *mc->used_ext_dispersion = true;
    if (has_spec) *mc->used_ext_specular = true;
    if (has_aniso) *mc->used_ext_aniso = true;
    if (has_sheen) *mc->used_ext_sheen = true;
    if (has_em_str) *mc->used_ext_emissive_strength = true;
    if (has_diff_trans) *mc->used_ext_diffuse_trans = true;
    if (has_unlit) *mc->used_ext_unlit = true;

    int32_t mat_tex_idx = -1, norm_tex_idx = -1, orm_tex_idx = -1;
    bool baked_albedo = false, img_oom = false;
    if (mat->tex && mat->tex->png_bytes && mat->tex->png_len > 0) {
        mat_tex_idx = glb_emit_image_dedup(
            mat->tex->png_bytes, mat->tex->png_len,
            mat->tex->is_jpeg ? "image/jpeg" : "image/png",
            mc->bin, mc->imgs_json, mc->texs_json, mc->bvs_json, mc->bv_idx, mc->tex_emitted,
            mc->tex_dedup, mc->tex_dedup_n, 256u, &img_oom);
        if (img_oom) return -1;
    } else if (mat->shader != BOBC_SHADER_NONE || glb_has_weathering(mat)) {
        bobc_buf_t baked = {0};
        bobc_buf_init(&baked, mc->ctx, 4096u);
        if (glb_bake_procedural_albedo_png(mc->ctx, mat, &baked)) {
            mat_tex_idx = glb_emit_image_dedup(
                baked.data, baked.len, "image/png",
                mc->bin, mc->imgs_json, mc->texs_json, mc->bvs_json, mc->bv_idx, mc->tex_emitted,
                mc->tex_dedup, mc->tex_dedup_n, 256u, &img_oom);
            if (mat_tex_idx >= 0) baked_albedo = true;
        }
        bobc_buf_free(&baked);
        if (img_oom) return -1;
    }
    if (glb_has_weathering(mat)) {
        bobc_buf_t obaked = {0};
        bobc_buf_init(&obaked, mc->ctx, 4096u);
        if (glb_bake_orm_png(mc->ctx, mat, &obaked)) {
            orm_tex_idx = glb_emit_image_dedup(
                obaked.data, obaked.len, "image/png",
                mc->bin, mc->imgs_json, mc->texs_json, mc->bvs_json, mc->bv_idx, mc->tex_emitted,
                mc->tex_dedup, mc->tex_dedup_n, 256u, &img_oom);
        }
        bobc_buf_free(&obaked);
        if (img_oom) return -1;
    }
    if (mat->bump > 0.005f || mat->bump_tex) {
        bobc_buf_t nbaked = {0};
        bobc_buf_init(&nbaked, mc->ctx, 4096u);
        if (glb_bake_bump_normal_png(mc->ctx, mat, &nbaked)) {
            norm_tex_idx = glb_emit_image_dedup(
                nbaked.data, nbaked.len, "image/png",
                mc->bin, mc->imgs_json, mc->texs_json, mc->bvs_json, mc->bv_idx, mc->tex_emitted,
                mc->tex_dedup, mc->tex_dedup_n, 256u, &img_oom);
        }
        bobc_buf_free(&nbaked);
        if (img_oom) return -1;
    }

    char tx_ext[192];
    tx_ext[0] = '\0';
    if (has_uv_xform && (mat_tex_idx >= 0 || orm_tex_idx >= 0 || norm_tex_idx >= 0)) {
        double rot_rad = bobc_deg2rad((double)mat->uv_rot_deg);
        snprintf(tx_ext, sizeof(tx_ext),
            ",\"extensions\":{\"KHR_texture_transform\":{\"offset\":[%.5g,%.5g],\"rotation\":%.6g,\"scale\":[%.5g,%.5g]}}",
            (double)glb_norm_zero(mat->uv_offset[0]), (double)glb_norm_zero(mat->uv_offset[1]),
            rot_rad,
            (double)glb_norm_zero(mat->uv_scale[0]), (double)glb_norm_zero(mat->uv_scale[1]));
        *mc->used_ext_tex_transform = true;
    }

    char tmp[512];
    ok = bobc_buf_append(mc->mats_json, "{\"name\":", 8) &&
         append_json_escaped(mc->mats_json, mat->name[0] ? mat->name : fallback_name);
    float mf = (orm_tex_idx >= 0) ? 1.0f : mat->metallic;
    float rf = (orm_tex_idx >= 0) ? 1.0f : mat->roughness;
    if (mat_tex_idx >= 0) {
        float br = baked_albedo ? 1.0f : r, bg = baked_albedo ? 1.0f : g, bb = baked_albedo ? 1.0f : b;
        snprintf(tmp, sizeof(tmp),
            ",\"pbrMetallicRoughness\":{\"baseColorFactor\":[%.5g,%.5g,%.5g,%.5g],\"baseColorTexture\":{\"index\":%d%s}",
            br, bg, bb, a, mat_tex_idx, tx_ext);
    } else {
        snprintf(tmp, sizeof(tmp),
            ",\"pbrMetallicRoughness\":{\"baseColorFactor\":[%.5g,%.5g,%.5g,%.5g]",
            r, g, b, a);
    }
    if (ok) ok = bobc_buf_append(mc->mats_json, tmp, strlen(tmp));
    if (ok && orm_tex_idx >= 0) {
        snprintf(tmp, sizeof(tmp), ",\"metallicRoughnessTexture\":{\"index\":%d%s}", orm_tex_idx, tx_ext);
        ok = bobc_buf_append(mc->mats_json, tmp, strlen(tmp));
    }
    if (ok) {
        snprintf(tmp, sizeof(tmp), ",\"metallicFactor\":%.4g,\"roughnessFactor\":%.4g}", mf, rf);
        ok = bobc_buf_append(mc->mats_json, tmp, strlen(tmp));
    }
    if (ok && orm_tex_idx >= 0) {
        snprintf(tmp, sizeof(tmp), ",\"occlusionTexture\":{\"index\":%d,\"strength\":0.85%s}", orm_tex_idx, tx_ext);
        ok = bobc_buf_append(mc->mats_json, tmp, strlen(tmp));
    }
    if (ok && norm_tex_idx >= 0) {
        snprintf(tmp, sizeof(tmp), ",\"normalTexture\":{\"index\":%d,\"scale\":%.3g%s}",
                 norm_tex_idx, (double)bobc_clamp(mat->bump > 0.0f ? mat->bump * 15.0f : 1.0f, 0.25, 2.0), tx_ext);
        ok = bobc_buf_append(mc->mats_json, tmp, strlen(tmp));
    }
    if (ok && mat->emission > 0.001f) {
        float em_scale = has_em_str ? 1.0f : mat->emission;
        float er = (float)bobc_clamp(srgb_to_lin(mat->emissive[0]) * em_scale, 0.0, 1.0);
        float eg = (float)bobc_clamp(srgb_to_lin(mat->emissive[1]) * em_scale, 0.0, 1.0);
        float eb = (float)bobc_clamp(srgb_to_lin(mat->emissive[2]) * em_scale, 0.0, 1.0);
        if (mat_tex_idx >= 0 && !baked_albedo) {
            snprintf(tmp, sizeof(tmp), ",\"emissiveFactor\":[1,1,1],\"emissiveTexture\":{\"index\":%d%s}", mat_tex_idx, tx_ext);
        } else {
            snprintf(tmp, sizeof(tmp), ",\"emissiveFactor\":[%.5g,%.5g,%.5g]", er, eg, eb);
        }
        ok = bobc_buf_append(mc->mats_json, tmp, strlen(tmp));
    }
    if (ok && is_blend) {
        ok = bobc_buf_append(mc->mats_json, ",\"alphaMode\":\"BLEND\"", 20);
    }
    if (ok && (has_cc || has_tr || has_ior || has_vol || has_irid || has_disp || has_spec || has_aniso || has_sheen || has_em_str || has_diff_trans || has_unlit)) {
        bool ext_sep = false;
        ok = bobc_buf_append(mc->mats_json, ",\"extensions\":{", 15);
        if (ok && has_cc) {
            float cc_r = (mat->clearcoat_roughness >= 0.0f)
                ? (float)bobc_clamp((double)mat->clearcoat_roughness, 0.0, 1.0)
                : (float)bobc_clamp(mat->roughness * 0.25f, 0.03, 0.25);
            snprintf(tmp, sizeof(tmp), "\"KHR_materials_clearcoat\":{\"clearcoatFactor\":%.4g,\"clearcoatRoughnessFactor\":%.4g}",
                     (double)bobc_clamp(mat->clearcoat, 0.0, 1.0), (double)cc_r);
            ok = bobc_buf_append(mc->mats_json, tmp, strlen(tmp));
            ext_sep = true;
        }
        if (ok && has_tr) {
            snprintf(tmp, sizeof(tmp), "%s\"KHR_materials_transmission\":{\"transmissionFactor\":%.4g}",
                     ext_sep ? "," : "", (double)bobc_clamp(mat->transmission, 0.0, 1.0));
            ok = bobc_buf_append(mc->mats_json, tmp, strlen(tmp));
            ext_sep = true;
        }
        if (ok && has_ior) {
            snprintf(tmp, sizeof(tmp), "%s\"KHR_materials_ior\":{\"ior\":%.4g}",
                     ext_sep ? "," : "", (double)mat->ior);
            ok = bobc_buf_append(mc->mats_json, tmp, strlen(tmp));
            ext_sep = true;
        }
        if (ok && has_vol) {
            float ar = srgb_to_lin(mat->atten_color[0]);
            float ag = srgb_to_lin(mat->atten_color[1]);
            float ab = srgb_to_lin(mat->atten_color[2]);
            if (mat->atten_dist > 1e-5f) {
                snprintf(tmp, sizeof(tmp),
                    "%s\"KHR_materials_volume\":{\"thicknessFactor\":%.4g,\"attenuationDistance\":%.4g,\"attenuationColor\":[%.5g,%.5g,%.5g]}",
                    ext_sep ? "," : "", (double)mat->thickness, (double)mat->atten_dist, (double)ar, (double)ag, (double)ab);
            } else {
                snprintf(tmp, sizeof(tmp),
                    "%s\"KHR_materials_volume\":{\"thicknessFactor\":%.4g,\"attenuationColor\":[%.5g,%.5g,%.5g]}",
                    ext_sep ? "," : "", (double)mat->thickness, (double)ar, (double)ag, (double)ab);
            }
            ok = bobc_buf_append(mc->mats_json, tmp, strlen(tmp));
            ext_sep = true;
        }
        if (ok && has_irid) {
            float ir_ior = mat->irid_ior > 1.0f ? mat->irid_ior : 1.3f;
            float ir_nm = mat->irid_thickness > 10.0f ? mat->irid_thickness : 380.0f;
            snprintf(tmp, sizeof(tmp),
                "%s\"KHR_materials_iridescence\":{\"iridescenceFactor\":%.4g,\"iridescenceIor\":%.4g,\"iridescenceThicknessMaximum\":%.4g}",
                ext_sep ? "," : "", (double)bobc_clamp(mat->iridescence, 0.0, 1.0), (double)ir_ior, (double)ir_nm);
            ok = bobc_buf_append(mc->mats_json, tmp, strlen(tmp));
            ext_sep = true;
        }
        if (ok && has_disp) {
            snprintf(tmp, sizeof(tmp),
                "%s\"KHR_materials_dispersion\":{\"dispersion\":%.4g}",
                ext_sep ? "," : "", (double)mat->dispersion);
            ok = bobc_buf_append(mc->mats_json, tmp, strlen(tmp));
            ext_sep = true;
        }
        if (ok && has_spec) {
            float sr = srgb_to_lin(mat->spec_color[0]);
            float sg = srgb_to_lin(mat->spec_color[1]);
            float sb = srgb_to_lin(mat->spec_color[2]);
            snprintf(tmp, sizeof(tmp),
                "%s\"KHR_materials_specular\":{\"specularFactor\":%.4g,\"specularColorFactor\":[%.5g,%.5g,%.5g]}",
                ext_sep ? "," : "", (double)bobc_clamp(mat->spec_factor, 0.0, 1.0), (double)sr, (double)sg, (double)sb);
            ok = bobc_buf_append(mc->mats_json, tmp, strlen(tmp));
            ext_sep = true;
        }
        if (ok && has_aniso) {
            double arot_rad = bobc_deg2rad((double)mat->aniso_rot_deg);
            snprintf(tmp, sizeof(tmp), "%s\"KHR_materials_anisotropy\":{\"anisotropyStrength\":%.4g,\"anisotropyRotation\":%.6g}",
                     ext_sep ? "," : "", (double)bobc_clamp(mat->aniso, 0.0, 1.0), arot_rad);
            ok = bobc_buf_append(mc->mats_json, tmp, strlen(tmp));
            ext_sep = true;
        }
        if (ok && has_sheen) {
            double s = bobc_clamp((double)mat->sheen, 0.0, 1.0);
            double sr, sg, sb;
            if (mat->has_sheen_color) {
                sr = bobc_clamp((double)srgb_to_lin(mat->sheen_color[0]) * s, 0.0, 1.0);
                sg = bobc_clamp((double)srgb_to_lin(mat->sheen_color[1]) * s, 0.0, 1.0);
                sb = bobc_clamp((double)srgb_to_lin(mat->sheen_color[2]) * s, 0.0, 1.0);
            } else {
                sr = bobc_clamp((0.55 + 0.45 * (double)r) * s, 0.0, 1.0);
                sg = bobc_clamp((0.55 + 0.45 * (double)g) * s, 0.0, 1.0);
                sb = bobc_clamp((0.55 + 0.45 * (double)b) * s, 0.0, 1.0);
            }
            double shr = (mat->sheen_roughness >= 0.0f) ? bobc_clamp((double)mat->sheen_roughness, 0.0, 1.0) : 0.45;
            snprintf(tmp, sizeof(tmp), "%s\"KHR_materials_sheen\":{\"sheenColorFactor\":[%.4g,%.4g,%.4g],\"sheenRoughnessFactor\":%.4g}",
                     ext_sep ? "," : "", sr, sg, sb, shr);
            ok = bobc_buf_append(mc->mats_json, tmp, strlen(tmp));
            ext_sep = true;
        }
        if (ok && has_em_str) {
            snprintf(tmp, sizeof(tmp), "%s\"KHR_materials_emissive_strength\":{\"emissiveStrength\":%.4g}",
                     ext_sep ? "," : "", (double)mat->emission);
            ok = bobc_buf_append(mc->mats_json, tmp, strlen(tmp));
            ext_sep = true;
        }
        if (ok && has_diff_trans) {
            float dtr = mat->has_diffuse_trans_color ? srgb_to_lin(mat->diffuse_trans_color[0]) : r;
            float dtg = mat->has_diffuse_trans_color ? srgb_to_lin(mat->diffuse_trans_color[1]) : g;
            float dtb = mat->has_diffuse_trans_color ? srgb_to_lin(mat->diffuse_trans_color[2]) : b;
            snprintf(tmp, sizeof(tmp),
                "%s\"KHR_materials_diffuse_transmission\":{\"diffuseTransmissionFactor\":%.4g,\"diffuseTransmissionColorFactor\":[%.5g,%.5g,%.5g]}",
                ext_sep ? "," : "", (double)bobc_clamp(mat->diffuse_trans, 0.0, 1.0), (double)dtr, (double)dtg, (double)dtb);
            ok = bobc_buf_append(mc->mats_json, tmp, strlen(tmp));
            ext_sep = true;
        }
        if (ok && has_unlit) {
            snprintf(tmp, sizeof(tmp), "%s\"KHR_materials_unlit\":{}", ext_sep ? "," : "");
            ok = bobc_buf_append(mc->mats_json, tmp, strlen(tmp));
        }
        if (ok) ok = bobc_buf_append(mc->mats_json, "}", 1);
    }
    if (ok) ok = bobc_buf_append(mc->mats_json, "}", 1);
    if (!ok) return -1;
    (*mc->mat_emitted)++;
    return (int32_t)midx;
}

/* =========================================================================
 * glTF 2.0 Binary (GLB) & JSON (glTF) Exporter — Z-up model units -> Y-up metres
 * Game-engine optimized (Blender, Unity, Unreal Engine, Godot, Defold, Three.js):
 *   - Crease-angle smooth vertex normals + shared (pos, normal, uv) deduplication
 *   - Automatic TEXCOORD_0 UVs (authored unwrap or triplanar box projection)
 *   - Automatic 16-bit UNSIGNED_SHORT indices when unique_verts <= 65534
 *   - Full PBR metallic-roughness + packed ORM + content-deduplicated PNGs + animations[]
 * ========================================================================= */
static bobc_status_t export_glb(
    bobc_ctx_t *ctx, const bobc_scene_t *scene, const bobc_export_opts_t *opts, bobc_writer_t *writer, bool as_gltf_json)
{
    size_t sp = 0, ep = 0;
    get_part_range(scene, opts, &sp, &ep);
    double to_m = bobc_unit_to_meters(opts->has_unit_override ? opts->unit_override : scene->unit);

    bobc_buf_t bin = {0}, json = {0};
    bobc_buf_t bvs_json = {0}, accs_json = {0}, meshes_json = {0}, nodes_json = {0}, mats_json = {0};
    bobc_buf_t anims_json = {0}, skins_json = {0}, lights_json = {0}, cams_json = {0};
    bobc_status_t st = BOBC_OK;

    typedef struct {
        size_t part_idx;
        int32_t mesh_idx;
        int32_t parent_ni;
        int32_t skin_idx;
        double piv[3];
        double rot_deg[3];
    } glb_node_rec_t;
    size_t n_range = (ep > sp) ? (ep - sp) : 0u;
    glb_node_rec_t *nrecs = NULL;
    const bobc_rig_t *skin_rig = NULL;

    bobc_buf_t imgs_json, texs_json;
    memset(&imgs_json, 0, sizeof(imgs_json));
    memset(&texs_json, 0, sizeof(texs_json));
    if (!bobc_buf_init(&bin, ctx, 4096) || !bobc_buf_init(&json, ctx, 2048) ||
        !bobc_buf_init(&bvs_json, ctx, 512) || !bobc_buf_init(&accs_json, ctx, 1024) ||
        !bobc_buf_init(&meshes_json, ctx, 512) || !bobc_buf_init(&nodes_json, ctx, 512) ||
        !bobc_buf_init(&mats_json, ctx, 512) || !bobc_buf_init(&imgs_json, ctx, 256) ||
        !bobc_buf_init(&texs_json, ctx, 256) || !bobc_buf_init(&anims_json, ctx, 256) ||
        !bobc_buf_init(&skins_json, ctx, 256) || !bobc_buf_init(&lights_json, ctx, 256) ||
        !bobc_buf_init(&cams_json, ctx, 128)) {
        st = BOBC_ERR_OOM;
        goto cleanup;
    }

    nrecs = n_range ? (glb_node_rec_t *)bobc_calloc(ctx, n_range, sizeof(glb_node_rec_t)) : NULL;
    if (n_range && !nrecs) { st = BOBC_ERR_OOM; goto cleanup; }
    uint32_t n_nodes = 0;

    for (size_t i = sp; i < ep; ++i) {
        const bobc_mesh_t *m = scene->parts[i].mesh;
        if (!m || (m->tri_count == 0 && !m->is_anchor)) continue;
        if (!m->bbox_valid && m->tri_count > 0) bobc_mesh_update_bbox((bobc_mesh_t *)m);
        glb_node_rec_t *nr = &nrecs[n_nodes++];
        nr->part_idx = i;
        nr->mesh_idx = -1;
        nr->parent_ni = -1;
        nr->skin_idx = -1;
        if (m->has_skin && m->bone_idx && m->bone_weight && m->bound_rig && m->bound_rig->bone_count > 0) {
            if (!skin_rig) skin_rig = m->bound_rig;
            /* Skinned meshes bind in world coordinates with identity node transform per glTF 2.0 spec */
            nr->skin_idx = 0;
        } else if (m->instance_count > 0u && m->instances) {
            /* GPU-instanced meshes keep local prototype at (0,0,0); EXT_mesh_gpu_instancing carries world TRS */
        } else if (m->has_custom_pivot) {
            nr->piv[0] = m->custom_pivot[0]; nr->piv[1] = m->custom_pivot[1]; nr->piv[2] = m->custom_pivot[2];
        } else if (m->tri_count > 0 && m->pivot_mode == BOBC_PIVOT_CENTER) {
            nr->piv[0] = 0.5 * (m->bbox_min[0] + m->bbox_max[0]);
            nr->piv[1] = 0.5 * (m->bbox_min[1] + m->bbox_max[1]);
            nr->piv[2] = 0.5 * (m->bbox_min[2] + m->bbox_max[2]);
        } else if (m->tri_count > 0 && m->pivot_mode == BOBC_PIVOT_BASE) {
            nr->piv[0] = 0.5 * (m->bbox_min[0] + m->bbox_max[0]);
            nr->piv[1] = 0.5 * (m->bbox_min[1] + m->bbox_max[1]);
            nr->piv[2] = m->bbox_min[2];
        }
        if (!(m->instance_count > 0u && m->instances)) {
            nr->rot_deg[0] = m->node_rot_deg[0];
            nr->rot_deg[1] = m->node_rot_deg[1];
            nr->rot_deg[2] = m->node_rot_deg[2];
        }
    }
    for (uint32_t ni = 0; ni < n_nodes; ++ni) {
        const bobc_mesh_t *m = scene->parts[nrecs[ni].part_idx].mesh;
        if (!m || !m->node_parent[0]) continue;
        for (uint32_t pj = 0; pj < n_nodes; ++pj) {
            if (pj == ni) continue;
            if (strcmp(scene->parts[nrecs[pj].part_idx].name, m->node_parent) == 0) {
                int32_t cur = (int32_t)pj;
                bool cycle = false;
                for (uint32_t step = 0; step < n_nodes && cur >= 0; ++step) {
                    if (cur == (int32_t)ni) { cycle = true; break; }
                    cur = nrecs[cur].parent_ni;
                }
                if (!cycle) nrecs[ni].parent_ni = (int32_t)pj;
                break;
            }
        }
    }

    uint32_t bv_idx = 0, acc_idx = 0, tex_emitted = 0, mat_emitted = 0;
    glb_tex_dedup_t tex_dedup[256];
    uint32_t tex_dedup_n = 0u;
    char var_names[16][48];
    uint32_t var_count = 0u;
    uint32_t emitted = 0;
    bool used_ext_clearcoat = false, used_ext_transmission = false, used_ext_ior = false;
    bool used_ext_volume = false, used_ext_iridescence = false;
    bool used_ext_dispersion = false, used_ext_specular = false;
    bool used_ext_aniso = false, used_ext_sheen = false, used_ext_emissive_strength = false, used_ext_lights = false;
    bool used_ext_gpu_instancing = false, used_ext_diffuse_trans = false, used_ext_unlit = false, used_ext_tex_transform = false, used_ext_variants = false, used_ext_quantization = false;
    glb_mat_emit_ctx_t mat_ctx = {
        ctx, &bin, &imgs_json, &texs_json, &bvs_json, &mats_json,
        &bv_idx, &tex_emitted, &mat_emitted, tex_dedup, &tex_dedup_n,
        &used_ext_clearcoat, &used_ext_transmission, &used_ext_ior,
        &used_ext_volume, &used_ext_iridescence, &used_ext_dispersion,
        &used_ext_specular, &used_ext_aniso, &used_ext_sheen,
        &used_ext_emissive_strength, &used_ext_diffuse_trans, &used_ext_unlit, &used_ext_tex_transform
    };
    for (uint32_t ni = 0; ni < n_nodes; ++ni) {
        size_t i = nrecs[ni].part_idx;
        const bobc_mesh_t *m = scene->parts[i].mesh;
        if (!m || m->tri_count == 0) continue;
        nrecs[ni].mesh_idx = (int32_t)emitted;
        double px0 = nrecs[ni].piv[0], py0 = nrecs[ni].piv[1], pz0 = nrecs[ni].piv[2];

        bool has_skin = (nrecs[ni].skin_idx >= 0 && m->has_skin && m->bone_idx && m->bone_weight);
        bool has_vcol = (m->has_vcol && m->vc_r && m->vc_g && m->vc_b);
        bool need_tangent = (m->mat.bump > 0.005f || m->mat.bump_tex != NULL || m->mat.aniso > 0.01f);
        for (uint32_t vi = 0; !need_tangent && vi < m->mat_variant_count && m->mat_variants; ++vi) {
            const bobc_material_t *vm = &m->mat_variants[vi].mat;
            if (vm->bump > 0.005f || vm->bump_tex != NULL || vm->aniso > 0.01f) need_tangent = true;
        }
        uint32_t morph_n = (m->morph_count > 0u && m->morphs)
            ? (m->morph_count > BOBC_MAX_MORPH_TARGETS ? BOBC_MAX_MORPH_TARGETS : m->morph_count)
            : 0u;
        bool has_morphs = (morph_n > 0u);

        uint32_t max_vc = 0, ic = 0, max_pos_len = 0, max_uv_len = 0, max_idx_len = 0;
        if (!bobc_checked_mul_u32(m->tri_count, 3u, &max_vc) ||
            !bobc_checked_mul_u32(max_vc, 12u, &max_pos_len) ||
            !bobc_checked_mul_u32(max_vc, 8u, &max_uv_len) ||
            !bobc_checked_mul_u32(max_vc, 4u, &max_idx_len)) {
            st = BOBC_ERR_OVERFLOW;
            goto cleanup;
        }
        ic = max_vc;

        /* Precompute true crease-angle split corner normals in glTF Y-up space when smooth_shading is active */
        bobc_v3 *cnorm = bobc_mesh_compute_corner_normals(ctx, m, true);

        float *pos = (float *)bobc_alloc(ctx, (size_t)max_pos_len);
        float *nrm = (float *)bobc_alloc(ctx, (size_t)max_pos_len);
        float *uvs = (float *)bobc_alloc(ctx, (size_t)max_uv_len);
        uint32_t *idx32 = (uint32_t *)bobc_alloc(ctx, (size_t)max_idx_len);
        float *vcol = has_vcol ? (float *)bobc_alloc(ctx, (size_t)max_vc * 4u * sizeof(float)) : NULL;
        uint16_t *jnt = has_skin ? (uint16_t *)bobc_alloc(ctx, (size_t)max_vc * 4u * sizeof(uint16_t)) : NULL;
        float *wgt = has_skin ? (float *)bobc_alloc(ctx, (size_t)max_vc * 4u * sizeof(float)) : NULL;
        uint32_t *orig_vid = has_morphs ? (uint32_t *)bobc_alloc(ctx, (size_t)max_vc * sizeof(uint32_t)) : NULL;
        uint32_t hcap = 64u;
        while (hcap < max_vc * 2u && hcap < (1u << 26)) hcap <<= 1u;
        uint32_t *htab = (uint32_t *)bobc_alloc(ctx, (size_t)hcap * sizeof(uint32_t));
        if (!pos || !nrm || !uvs || !idx32 || !htab || (has_vcol && !vcol) || (has_skin && (!jnt || !wgt)) || (has_morphs && !orig_vid)) {
            if (cnorm) bobc_free(ctx, cnorm, (size_t)m->tri_count * 3u * sizeof(bobc_v3));
            if (pos) bobc_free(ctx, pos, (size_t)max_pos_len);
            if (nrm) bobc_free(ctx, nrm, (size_t)max_pos_len);
            if (uvs) bobc_free(ctx, uvs, (size_t)max_uv_len);
            if (idx32) bobc_free(ctx, idx32, (size_t)max_idx_len);
            if (vcol) bobc_free(ctx, vcol, (size_t)max_vc * 4u * sizeof(float));
            if (jnt) bobc_free(ctx, jnt, (size_t)max_vc * 4u * sizeof(uint16_t));
            if (wgt) bobc_free(ctx, wgt, (size_t)max_vc * 4u * sizeof(float));
            if (orig_vid) bobc_free(ctx, orig_vid, (size_t)max_vc * sizeof(uint32_t));
            if (htab) bobc_free(ctx, htab, (size_t)hcap * sizeof(uint32_t));
            st = BOBC_ERR_OOM;
            goto cleanup;
        }
        memset(htab, 0xFF, (size_t)hcap * sizeof(uint32_t));
        uint32_t hmask = hcap - 1u;
        uint32_t vc = 0;

        float mn[3] = { 1e30f, 1e30f, 1e30f }, mx[3] = { -1e30f, -1e30f, -1e30f };
        for (uint32_t t = 0; t < m->tri_count; ++t) {
            uint32_t ids[3] = { m->i0[t], m->i1[t], m->i2[t] };
            bobc_v3 p[3];
            for (int k = 0; k < 3; ++k) {
                /* Local to node pivot, Z-up -> glTF Y-up: (x, z, -y) * to_m */
                p[k] = v3((m->vx[ids[k]] - px0) * to_m, (m->vz[ids[k]] - pz0) * to_m, -(m->vy[ids[k]] - py0) * to_m);
            }
            bobc_v3 fn = v3_norm(v3_cross(v3_sub(p[1], p[0]), v3_sub(p[2], p[0])));
            double ax = fabs(fn.x), ay = fabs(fn.y), az = fabs(fn.z);
            for (int k = 0; k < 3; ++k) {
                uint32_t vid = ids[k];
                float px = glb_norm_zero((float)p[k].x);
                float py = glb_norm_zero((float)p[k].y);
                float pz = glb_norm_zero((float)p[k].z);
                bobc_v3 cn = cnorm ? cnorm[(size_t)t * 3u + (size_t)k] : fn;
                float nx = glb_norm_zero((float)cn.x);
                float ny = glb_norm_zero((float)cn.y);
                float nz = glb_norm_zero((float)cn.z);
                float tu = 0.0f, tv = 0.0f;
                if (m->has_uvs && m->uv_u && m->uv_v) {
                    tu = glb_norm_zero(m->uv_u[vid]);
                    tv = glb_norm_zero(m->uv_v[vid]);
                } else if (m->mat.tex) {
                    double bx = (m->bbox_max[0] - m->bbox_min[0]) * to_m; if (bx < 1e-6) bx = 1.0;
                    double by = (m->bbox_max[2] - m->bbox_min[2]) * to_m; if (by < 1e-6) by = 1.0;
                    double bz = (m->bbox_max[1] - m->bbox_min[1]) * to_m; if (bz < 1e-6) bz = 1.0;
                    double min_gx = (m->bbox_min[0] - px0) * to_m;
                    double min_gy = (m->bbox_min[2] - pz0) * to_m;
                    double min_gz = -(m->bbox_max[1] - py0) * to_m;
                    if (az >= ax && az >= ay) {
                        tu = glb_norm_zero((float)((px - min_gx) / bx));
                        tv = glb_norm_zero((float)(1.0 - (py - min_gy) / by));
                    } else if (ay >= ax) {
                        tu = glb_norm_zero((float)((px - min_gx) / bx));
                        tv = glb_norm_zero((float)((pz - min_gz) / bz));
                    } else {
                        tu = glb_norm_zero((float)((pz - min_gz) / bz));
                        tv = glb_norm_zero((float)(1.0 - (py - min_gy) / by));
                    }
                } else if (ax >= ay && ax >= az) {
                    tu = glb_norm_zero(pz); tv = glb_norm_zero(py);
                } else if (ay >= ax && ay >= az) {
                    tu = glb_norm_zero(px); tv = glb_norm_zero(pz);
                } else {
                    tu = glb_norm_zero(px); tv = glb_norm_zero(py);
                }

                float vcr = 1.0f, vcg = 1.0f, vcb = 1.0f;
                if (has_vcol) {
                    vcr = glb_norm_zero(m->vc_r[vid]);
                    vcg = glb_norm_zero(m->vc_g[vid]);
                    vcb = glb_norm_zero(m->vc_b[vid]);
                }

                uint16_t vj[4] = {0, 0, 0, 0};
                float vw[4] = {1.0f, 0.0f, 0.0f, 0.0f};
                if (has_skin) {
                    for (int s = 0; s < 4; ++s) {
                        vj[s] = m->bone_idx[(size_t)vid * 4u + (size_t)s];
                        vw[s] = glb_norm_zero(m->bone_weight[(size_t)vid * 4u + (size_t)s]);
                    }
                }

                /* Deduplicate exact (pos, normal, uv[, color][, skin][, morph vid]) vertices for optimal GPU vertex cache & size */
                uint64_t hk = bobc_hash_mix64(
                    bobc_hash_mix64(((uint64_t)glb_f32_bits(px) << 32) | glb_f32_bits(py),
                                    ((uint64_t)glb_f32_bits(pz) << 32) | glb_f32_bits(nx)),
                    bobc_hash_mix64(((uint64_t)glb_f32_bits(ny) << 32) | glb_f32_bits(nz),
                                    ((uint64_t)glb_f32_bits(tu) << 32) | glb_f32_bits(tv)));
                if (has_vcol) {
                    hk = bobc_hash_mix64(hk, ((uint64_t)glb_f32_bits(vcr) << 32) | glb_f32_bits(vcg));
                    hk = bobc_hash_mix64(hk, (uint64_t)glb_f32_bits(vcb));
                }
                if (has_skin) {
                    hk = bobc_hash_mix64(hk, ((uint64_t)vj[0] << 16) | (uint64_t)vj[1]);
                }
                if (has_morphs) {
                    hk = bobc_hash_mix64(hk, (uint64_t)vid);
                }
                uint32_t slot = (uint32_t)(hk & hmask);
                uint32_t found = UINT32_MAX;
                uint32_t probes = 0;
                while (htab[slot] != UINT32_MAX && probes < 64u) {
                    uint32_t e = htab[slot];
                    bool match = (pos[e*3+0] == px && pos[e*3+1] == py && pos[e*3+2] == pz &&
                                  nrm[e*3+0] == nx && nrm[e*3+1] == ny && nrm[e*3+2] == nz &&
                                  uvs[e*2+0] == tu && uvs[e*2+1] == tv);
                    if (match && has_vcol) {
                        match = (vcol[e*4+0] == vcr && vcol[e*4+1] == vcg && vcol[e*4+2] == vcb);
                    }
                    if (match && has_skin) {
                        for (int s = 0; s < 4; ++s) {
                            if (jnt[e*4+s] != vj[s] || wgt[e*4+s] != vw[s]) { match = false; break; }
                        }
                    }
                    if (match && has_morphs) {
                        match = (orig_vid[e] == vid);
                    }
                    if (match) { found = e; break; }
                    slot = (slot + 1u) & hmask;
                    probes++;
                }
                if (found == UINT32_MAX) {
                    found = vc++;
                    pos[found*3+0] = px; pos[found*3+1] = py; pos[found*3+2] = pz;
                    nrm[found*3+0] = nx; nrm[found*3+1] = ny; nrm[found*3+2] = nz;
                    uvs[found*2+0] = tu; uvs[found*2+1] = tv;
                    if (has_vcol) {
                        vcol[found*4+0] = vcr; vcol[found*4+1] = vcg; vcol[found*4+2] = vcb; vcol[found*4+3] = 1.0f;
                    }
                    if (has_skin) {
                        for (int s = 0; s < 4; ++s) {
                            jnt[found*4+s] = vj[s];
                            wgt[found*4+s] = vw[s];
                        }
                    }
                    if (orig_vid) orig_vid[found] = vid;
                    if (htab[slot] == UINT32_MAX) htab[slot] = found;
                    if (px < mn[0]) mn[0] = px; if (px > mx[0]) mx[0] = px;
                    if (py < mn[1]) mn[1] = py; if (py > mx[1]) mx[1] = py;
                    if (pz < mn[2]) mn[2] = pz; if (pz > mx[2]) mx[2] = pz;
                }
                idx32[t * 3u + (uint32_t)k] = found;
            }
        }
        if (cnorm) bobc_free(ctx, cnorm, (size_t)m->tri_count * 3u * sizeof(bobc_v3));
        bobc_free(ctx, htab, (size_t)hcap * sizeof(uint32_t));

        /* Compute Lengyel/MikkTSpace orthogonal VEC4 TANGENT when normalTexture will be emitted */
        float *tangents = NULL;
        uint32_t tan_len = 0u;
        if (need_tangent && vc > 0u) {
            float *tan1 = (float *)bobc_calloc(ctx, (size_t)vc * 3u, sizeof(float));
            float *tan2 = (float *)bobc_calloc(ctx, (size_t)vc * 3u, sizeof(float));
            tangents = (float *)bobc_alloc(ctx, (size_t)vc * 4u * sizeof(float));
            if (tan1 && tan2 && tangents) {
                for (uint32_t t = 0; t < m->tri_count; ++t) {
                    uint32_t i0 = idx32[t*3u+0u], i1 = idx32[t*3u+1u], i2 = idx32[t*3u+2u];
                    double x1 = pos[i1*3+0] - pos[i0*3+0], x2 = pos[i2*3+0] - pos[i0*3+0];
                    double y1 = pos[i1*3+1] - pos[i0*3+1], y2 = pos[i2*3+1] - pos[i0*3+1];
                    double z1 = pos[i1*3+2] - pos[i0*3+2], z2 = pos[i2*3+2] - pos[i0*3+2];
                    double s1 = uvs[i1*2+0] - uvs[i0*2+0], s2 = uvs[i2*2+0] - uvs[i0*2+0];
                    double t1 = uvs[i1*2+1] - uvs[i0*2+1], t2 = uvs[i2*2+1] - uvs[i0*2+1];
                    double det = s1 * t2 - s2 * t1;
                    if (fabs(det) > 1e-12) {
                        double invd = 1.0 / det;
                        float sx = (float)((t2 * x1 - t1 * x2) * invd);
                        float sy = (float)((t2 * y1 - t1 * y2) * invd);
                        float sz = (float)((t2 * z1 - t1 * z2) * invd);
                        float bx = (float)((s1 * x2 - s2 * x1) * invd);
                        float by = (float)((s1 * y2 - s2 * y1) * invd);
                        float bz = (float)((s1 * z2 - s2 * z1) * invd);
                        uint32_t vs[3] = { i0, i1, i2 };
                        for (int k = 0; k < 3; ++k) {
                            tan1[vs[k]*3+0] += sx; tan1[vs[k]*3+1] += sy; tan1[vs[k]*3+2] += sz;
                            tan2[vs[k]*3+0] += bx; tan2[vs[k]*3+1] += by; tan2[vs[k]*3+2] += bz;
                        }
                    }
                }
                for (uint32_t v = 0; v < vc; ++v) {
                    bobc_v3 nv = v3(nrm[v*3+0], nrm[v*3+1], nrm[v*3+2]);
                    bobc_v3 t1v = v3(tan1[v*3+0], tan1[v*3+1], tan1[v*3+2]);
                    bobc_v3 t2v = v3(tan2[v*3+0], tan2[v*3+1], tan2[v*3+2]);
                    /* Gram-Schmidt orthogonalize */
                    double ndt = v3_dot(nv, t1v);
                    bobc_v3 orth = v3_sub(t1v, v3_mul(nv, ndt));
                    double olen = sqrt(v3_len2(orth));
                    if (olen < 1e-8) {
                        bobc_v3 ref = fabs(nv.z) < 0.9 ? v3(0, 0, 1) : v3(1, 0, 0);
                        orth = v3_norm(v3_cross(ref, nv));
                    } else {
                        orth = v3_mul(orth, 1.0 / olen);
                    }
                    float handed = (v3_dot(v3_cross(nv, orth), t2v) < 0.0) ? -1.0f : 1.0f;
                    tangents[v*4+0] = glb_norm_zero((float)orth.x);
                    tangents[v*4+1] = glb_norm_zero((float)orth.y);
                    tangents[v*4+2] = glb_norm_zero((float)orth.z);
                    tangents[v*4+3] = handed;
                }
                tan_len = vc * 16u;
            } else {
                if (tangents) { bobc_free(ctx, tangents, (size_t)vc * 4u * sizeof(float)); tangents = NULL; }
                need_tangent = false;
            }
            if (tan1) bobc_free(ctx, tan1, (size_t)vc * 3u * sizeof(float));
            if (tan2) bobc_free(ctx, tan2, (size_t)vc * 3u * sizeof(float));
        } else {
            need_tangent = false;
        }

        bool do_quant = scene->quantize_glb && vc > 0u;
        bool q_uv = false;
        if (do_quant) {
            q_uv = true;
            for (uint32_t k = 0; k < vc * 2u; ++k) {
                if (uvs[k] < -1e-5f || uvs[k] > 1.00001f) { q_uv = false; break; }
            }
        }
        uint32_t pos_len  = vc * 12u;
        uint32_t nrm_len  = do_quant ? (vc * 8u) : (vc * 12u);
        uint32_t uv_len   = (do_quant && q_uv) ? (vc * 4u) : (vc * 8u);
        uint32_t vcol_len = has_vcol ? (do_quant ? (vc * 8u) : (vc * 16u)) : 0u;
        uint32_t qtan_len = need_tangent ? (do_quant ? (vc * 4u) : tan_len) : 0u;
        uint32_t jnt_len  = has_skin ? (vc * 8u) : 0u;
        uint32_t wgt_len  = has_skin ? (vc * 16u) : 0u;
        bool use_u16 = (vc <= 65534u); /* Avoid 0xFFFF WebGL primitive-restart sentinel */
        uint32_t idx_len = use_u16 ? (ic * 2u) : (ic * 4u);
        uint16_t *idx16 = NULL;
        if (use_u16) {
            idx16 = (uint16_t *)bobc_alloc(ctx, (size_t)idx_len);
            if (idx16) {
                for (uint32_t k = 0; k < ic; ++k) idx16[k] = (uint16_t)idx32[k];
            } else {
                use_u16 = false;
                idx_len = ic * 4u;
            }
        }

        /* Append POS, NORMAL, TEXCOORD_0[, COLOR_0][, TANGENT][, JOINTS_0, WEIGHTS_0], INDICES[, MORPH_TARGETS] to BIN */
        bool ok = true;
        while (ok && (bin.len & 3u)) { uint8_t z = 0; ok = bobc_buf_append(&bin, &z, 1); }
        size_t part_bin_need = (size_t)pos_len + (size_t)nrm_len + (size_t)uv_len + (size_t)vcol_len +
                               (size_t)qtan_len + (size_t)jnt_len + (size_t)wgt_len + (size_t)idx_len +
                               (size_t)morph_n * (size_t)pos_len + 16u;
        if (ok && (bin.len > 4000000000u || part_bin_need > 4000000000u - bin.len)) {
            if (idx16) bobc_free(ctx, idx16, (size_t)ic * 2u);
            if (tangents) bobc_free(ctx, tangents, (size_t)vc * 4u * sizeof(float));
            if (vcol) bobc_free(ctx, vcol, (size_t)max_vc * 4u * sizeof(float));
            if (jnt) bobc_free(ctx, jnt, (size_t)max_vc * 4u * sizeof(uint16_t));
            if (wgt) bobc_free(ctx, wgt, (size_t)max_vc * 4u * sizeof(float));
            if (orig_vid) bobc_free(ctx, orig_vid, (size_t)max_vc * sizeof(uint32_t));
            bobc_free(ctx, pos, (size_t)max_pos_len);
            bobc_free(ctx, nrm, (size_t)max_pos_len);
            bobc_free(ctx, uvs, (size_t)max_uv_len);
            bobc_free(ctx, idx32, (size_t)max_idx_len);
            st = BOBC_ERR_OVERFLOW;
            goto cleanup;
        }
        uint32_t pos_off = (uint32_t)bin.len;
        if (ok) ok = bobc_buf_append(&bin, pos, pos_len);

        uint32_t nrm_off = (uint32_t)bin.len;
        if (ok) {
            if (do_quant) {
                int16_t *qn = (int16_t *)bobc_alloc(ctx, (size_t)nrm_len);
                if (!qn) {
                    ok = false;
                } else {
                    for (uint32_t v = 0; v < vc; ++v) {
                        for (uint32_t c = 0; c < 3u; ++c) {
                            double val = bobc_clamp((double)nrm[v*3u + c], -1.0, 1.0) * 32767.0;
                            int iv = (int)(val >= 0.0 ? (val + 0.5) : (val - 0.5));
                            if (iv > 32767) iv = 32767;
                            if (iv < -32767) iv = -32767;
                            qn[v*4u + c] = (int16_t)iv;
                        }
                        qn[v*4u + 3u] = 0;
                    }
                    ok = bobc_buf_append(&bin, qn, nrm_len);
                    bobc_free(ctx, qn, (size_t)nrm_len);
                    used_ext_quantization = true;
                }
            } else {
                ok = bobc_buf_append(&bin, nrm, nrm_len);
            }
        }

        uint32_t uv_off = (uint32_t)bin.len;
        if (ok) {
            if (do_quant && q_uv) {
                uint16_t *qu = (uint16_t *)bobc_alloc(ctx, (size_t)uv_len);
                if (!qu) {
                    ok = false;
                } else {
                    for (uint32_t k = 0; k < vc * 2u; ++k) {
                        double val = bobc_clamp((double)uvs[k], 0.0, 1.0) * 65535.0;
                        int iv = (int)(val + 0.5);
                        if (iv < 0) iv = 0;
                        if (iv > 65535) iv = 65535;
                        qu[k] = (uint16_t)iv;
                    }
                    ok = bobc_buf_append(&bin, qu, uv_len);
                    bobc_free(ctx, qu, (size_t)uv_len);
                }
            } else {
                ok = bobc_buf_append(&bin, uvs, uv_len);
            }
        }

        uint32_t vcol_off = 0u;
        if (has_vcol && ok) {
            vcol_off = (uint32_t)bin.len;
            if (do_quant) {
                uint16_t *qc = (uint16_t *)bobc_alloc(ctx, (size_t)vcol_len);
                if (!qc) {
                    ok = false;
                } else {
                    for (uint32_t k = 0; k < vc * 4u; ++k) {
                        double val = bobc_clamp((double)vcol[k], 0.0, 1.0) * 65535.0;
                        int iv = (int)(val + 0.5);
                        if (iv < 0) iv = 0;
                        if (iv > 65535) iv = 65535;
                        qc[k] = (uint16_t)iv;
                    }
                    ok = bobc_buf_append(&bin, qc, vcol_len);
                    bobc_free(ctx, qc, (size_t)vcol_len);
                }
            } else {
                ok = bobc_buf_append(&bin, vcol, vcol_len);
            }
        }

        uint32_t tan_off = 0u;
        if (need_tangent && ok) {
            tan_off = (uint32_t)bin.len;
            if (do_quant) {
                int8_t *qt = (int8_t *)bobc_alloc(ctx, (size_t)qtan_len);
                if (!qt) {
                    ok = false;
                } else {
                    for (uint32_t k = 0; k < vc * 4u; ++k) {
                        double val = bobc_clamp((double)tangents[k], -1.0, 1.0) * 127.0;
                        int iv = (int)(val >= 0.0 ? (val + 0.5) : (val - 0.5));
                        if (iv > 127) iv = 127;
                        if (iv < -127) iv = -127;
                        qt[k] = (int8_t)iv;
                    }
                    ok = bobc_buf_append(&bin, qt, qtan_len);
                    bobc_free(ctx, qt, (size_t)qtan_len);
                }
            } else {
                ok = bobc_buf_append(&bin, tangents, tan_len);
            }
        }
        uint32_t jnt_off = 0u, wgt_off = 0u;
        if (has_skin && ok) {
            jnt_off = (uint32_t)bin.len;
            ok = bobc_buf_append(&bin, jnt, jnt_len);
            while (ok && (bin.len & 3u)) { uint8_t z = 0; ok = bobc_buf_append(&bin, &z, 1); }
            wgt_off = (uint32_t)bin.len;
            if (ok) ok = bobc_buf_append(&bin, wgt, wgt_len);
        }

        uint32_t idx_off = (uint32_t)bin.len;
        if (ok) ok = bobc_buf_append(&bin, use_u16 ? (const void *)idx16 : (const void *)idx32, idx_len);
        while (ok && (bin.len & 3u)) { uint8_t z = 0; ok = bobc_buf_append(&bin, &z, 1); }

        /* Emit glTF 2.0 morph target POSITION delta buffers (Z-up -> Y-up, meters) */
        uint32_t morph_offs[BOBC_MAX_MORPH_TARGETS];
        float morph_mn[BOBC_MAX_MORPH_TARGETS][3];
        float morph_mx[BOBC_MAX_MORPH_TARGETS][3];
        if (has_morphs && ok && vc > 0u) {
            float *md = (float *)bobc_alloc(ctx, (size_t)pos_len);
            if (!md) {
                ok = false;
            } else {
                for (uint32_t mi = 0; mi < morph_n && ok; ++mi) {
                    morph_mn[mi][0] = morph_mn[mi][1] = morph_mn[mi][2] = 1e30f;
                    morph_mx[mi][0] = morph_mx[mi][1] = morph_mx[mi][2] = -1e30f;
                    for (uint32_t v = 0; v < vc; ++v) {
                        uint32_t ov = orig_vid[v];
                        float dx = 0.0f, dy = 0.0f, dz = 0.0f;
                        if (m->morphs[mi].dx && m->morphs[mi].dy && m->morphs[mi].dz && ov < m->vert_count) {
                            dx = glb_norm_zero((float)((double)m->morphs[mi].dx[ov] * to_m));
                            dy = glb_norm_zero((float)((double)m->morphs[mi].dz[ov] * to_m));
                            dz = glb_norm_zero((float)(-(double)m->morphs[mi].dy[ov] * to_m));
                        }
                        md[v*3u+0u] = dx; md[v*3u+1u] = dy; md[v*3u+2u] = dz;
                        if (dx < morph_mn[mi][0]) morph_mn[mi][0] = dx;
                        if (dx > morph_mx[mi][0]) morph_mx[mi][0] = dx;
                        if (dy < morph_mn[mi][1]) morph_mn[mi][1] = dy;
                        if (dy > morph_mx[mi][1]) morph_mx[mi][1] = dy;
                        if (dz < morph_mn[mi][2]) morph_mn[mi][2] = dz;
                        if (dz > morph_mx[mi][2]) morph_mx[mi][2] = dz;
                    }
                    morph_offs[mi] = (uint32_t)bin.len;
                    ok = bobc_buf_append(&bin, md, pos_len);
                }
                bobc_free(ctx, md, (size_t)pos_len);
            }
        }

        if (idx16) bobc_free(ctx, idx16, (size_t)ic * 2u);
        if (tangents) bobc_free(ctx, tangents, (size_t)vc * 4u * sizeof(float));
        if (vcol) bobc_free(ctx, vcol, (size_t)max_vc * 4u * sizeof(float));
        if (jnt) bobc_free(ctx, jnt, (size_t)max_vc * 4u * sizeof(uint16_t));
        if (wgt) bobc_free(ctx, wgt, (size_t)max_vc * 4u * sizeof(float));
        if (orig_vid) bobc_free(ctx, orig_vid, (size_t)max_vc * sizeof(uint32_t));
        bobc_free(ctx, pos, (size_t)max_pos_len);
        bobc_free(ctx, nrm, (size_t)max_pos_len);
        bobc_free(ctx, uvs, (size_t)max_uv_len);
        bobc_free(ctx, idx32, (size_t)max_idx_len);
        if (!ok) { st = BOBC_ERR_OOM; goto cleanup; }

        char tmp[640];
        if (emitted > 0) {
            ok = bobc_buf_append(&bvs_json, ",", 1) &&
                 bobc_buf_append(&accs_json, ",", 1) &&
                 bobc_buf_append(&meshes_json, ",", 1);
            if (!ok) { st = BOBC_ERR_OOM; goto cleanup; }
        }

        uint32_t pos_bv = bv_idx++, nrm_bv = bv_idx++, uv_bv = bv_idx++;
        uint32_t pos_acc = acc_idx++, nrm_acc = acc_idx++, uv_acc = acc_idx++;
        snprintf(tmp, sizeof(tmp),
            "{\"buffer\":0,\"byteOffset\":%u,\"byteLength\":%u,\"target\":34962},"
            "{\"buffer\":0,\"byteOffset\":%u,\"byteLength\":%u%s,\"target\":34962},"
            "{\"buffer\":0,\"byteOffset\":%u,\"byteLength\":%u,\"target\":34962}",
            pos_off, pos_len,
            nrm_off, nrm_len, do_quant ? ",\"byteStride\":8" : "",
            uv_off, uv_len);
        if (!bobc_buf_append(&bvs_json, tmp, strlen(tmp))) { st = BOBC_ERR_OOM; goto cleanup; }

        snprintf(tmp, sizeof(tmp),
            "{\"bufferView\":%u,\"componentType\":5126,\"count\":%u,\"type\":\"VEC3\",\"min\":[%.7g,%.7g,%.7g],\"max\":[%.7g,%.7g,%.7g]},"
            "{\"bufferView\":%u,\"componentType\":%u%s,\"count\":%u,\"type\":\"VEC3\"},"
            "{\"bufferView\":%u,\"componentType\":%u%s,\"count\":%u,\"type\":\"VEC2\"}",
            pos_bv, vc, mn[0], mn[1], mn[2], mx[0], mx[1], mx[2],
            nrm_bv, do_quant ? 5122u : 5126u, do_quant ? ",\"normalized\":true" : "", vc,
            uv_bv, (do_quant && q_uv) ? 5123u : 5126u, (do_quant && q_uv) ? ",\"normalized\":true" : "", vc);
        if (!bobc_buf_append(&accs_json, tmp, strlen(tmp))) { st = BOBC_ERR_OOM; goto cleanup; }

        uint32_t vcol_acc = UINT32_MAX;
        if (has_vcol) {
            uint32_t vcol_bv = bv_idx++;
            vcol_acc = acc_idx++;
            snprintf(tmp, sizeof(tmp), ",{\"buffer\":0,\"byteOffset\":%u,\"byteLength\":%u,\"target\":34962}", vcol_off, vcol_len);
            if (!bobc_buf_append(&bvs_json, tmp, strlen(tmp))) { st = BOBC_ERR_OOM; goto cleanup; }
            snprintf(tmp, sizeof(tmp), ",{\"bufferView\":%u,\"componentType\":%u%s,\"count\":%u,\"type\":\"VEC4\"}",
                     vcol_bv, do_quant ? 5123u : 5126u, do_quant ? ",\"normalized\":true" : "", vc);
            if (!bobc_buf_append(&accs_json, tmp, strlen(tmp))) { st = BOBC_ERR_OOM; goto cleanup; }
        }
        uint32_t tan_acc = UINT32_MAX;
        if (need_tangent) {
            uint32_t tan_bv = bv_idx++;
            tan_acc = acc_idx++;
            snprintf(tmp, sizeof(tmp), ",{\"buffer\":0,\"byteOffset\":%u,\"byteLength\":%u,\"target\":34962}", tan_off, qtan_len);
            if (!bobc_buf_append(&bvs_json, tmp, strlen(tmp))) { st = BOBC_ERR_OOM; goto cleanup; }
            snprintf(tmp, sizeof(tmp), ",{\"bufferView\":%u,\"componentType\":%u%s,\"count\":%u,\"type\":\"VEC4\"}",
                     tan_bv, do_quant ? 5120u : 5126u, do_quant ? ",\"normalized\":true" : "", vc);
            if (!bobc_buf_append(&accs_json, tmp, strlen(tmp))) { st = BOBC_ERR_OOM; goto cleanup; }
        }
        uint32_t jnt_acc = UINT32_MAX, wgt_acc = UINT32_MAX;
        if (has_skin) {
            uint32_t jnt_bv = bv_idx++, wgt_bv = bv_idx++;
            jnt_acc = acc_idx++; wgt_acc = acc_idx++;
            snprintf(tmp, sizeof(tmp),
                ",{\"buffer\":0,\"byteOffset\":%u,\"byteLength\":%u,\"target\":34962},"
                "{\"buffer\":0,\"byteOffset\":%u,\"byteLength\":%u,\"target\":34962}",
                jnt_off, jnt_len, wgt_off, wgt_len);
            if (!bobc_buf_append(&bvs_json, tmp, strlen(tmp))) { st = BOBC_ERR_OOM; goto cleanup; }
            snprintf(tmp, sizeof(tmp),
                ",{\"bufferView\":%u,\"componentType\":5123,\"count\":%u,\"type\":\"VEC4\"},"
                "{\"bufferView\":%u,\"componentType\":5126,\"count\":%u,\"type\":\"VEC4\"}",
                jnt_bv, vc, wgt_bv, vc);
            if (!bobc_buf_append(&accs_json, tmp, strlen(tmp))) { st = BOBC_ERR_OOM; goto cleanup; }
        }
        uint32_t idx_bv = bv_idx++, idx_acc = acc_idx++;
        snprintf(tmp, sizeof(tmp), ",{\"buffer\":0,\"byteOffset\":%u,\"byteLength\":%u,\"target\":34963}", idx_off, idx_len);
        if (!bobc_buf_append(&bvs_json, tmp, strlen(tmp))) { st = BOBC_ERR_OOM; goto cleanup; }
        snprintf(tmp, sizeof(tmp), ",{\"bufferView\":%u,\"componentType\":%u,\"count\":%u,\"type\":\"SCALAR\"}",
                 idx_bv, use_u16 ? 5123u : 5125u, ic);
        if (!bobc_buf_append(&accs_json, tmp, strlen(tmp))) { st = BOBC_ERR_OOM; goto cleanup; }

        uint32_t morph_accs[BOBC_MAX_MORPH_TARGETS];
        if (has_morphs && vc > 0u) {
            for (uint32_t mi = 0; mi < morph_n; ++mi) {
                uint32_t mbv = bv_idx++;
                morph_accs[mi] = acc_idx++;
                snprintf(tmp, sizeof(tmp), ",{\"buffer\":0,\"byteOffset\":%u,\"byteLength\":%u,\"target\":34962}",
                         morph_offs[mi], pos_len);
                if (!bobc_buf_append(&bvs_json, tmp, strlen(tmp))) { st = BOBC_ERR_OOM; goto cleanup; }
                snprintf(tmp, sizeof(tmp),
                    ",{\"bufferView\":%u,\"componentType\":5126,\"count\":%u,\"type\":\"VEC3\",\"min\":[%.7g,%.7g,%.7g],\"max\":[%.7g,%.7g,%.7g]}",
                    mbv, vc,
                    morph_mn[mi][0], morph_mn[mi][1], morph_mn[mi][2],
                    morph_mx[mi][0], morph_mx[mi][1], morph_mx[mi][2]);
                if (!bobc_buf_append(&accs_json, tmp, strlen(tmp))) { st = BOBC_ERR_OOM; goto cleanup; }
            }
        }

        int32_t base_mat_idx = glb_emit_material_json(&mat_ctx, &m->mat, scene->parts[i].name);
        if (base_mat_idx < 0) { st = BOBC_ERR_OOM; goto cleanup; }

        uint32_t map_mat_idx[BOBC_MAX_MAT_VARIANTS];
        uint32_t map_var_idx[BOBC_MAX_MAT_VARIANTS];
        uint32_t map_count = 0u;
        if (m->mat_variant_count > 0u && m->mat_variants) {
            uint32_t vlim = m->mat_variant_count > BOBC_MAX_MAT_VARIANTS ? BOBC_MAX_MAT_VARIANTS : m->mat_variant_count;
            for (uint32_t vi = 0; vi < vlim; ++vi) {
                const char *vnm = m->mat_variants[vi].name;
                if (!vnm[0]) continue;
                uint32_t gvi = UINT32_MAX;
                for (uint32_t gi = 0; gi < var_count; ++gi) {
                    if (strcmp(var_names[gi], vnm) == 0) { gvi = gi; break; }
                }
                if (gvi == UINT32_MAX && var_count < 16u) {
                    gvi = var_count++;
                    snprintf(var_names[gvi], sizeof(var_names[gvi]), "%s", vnm);
                }
                if (gvi == UINT32_MAX) continue;
                char vfallback[192];
                snprintf(vfallback, sizeof(vfallback), "%s_%s", scene->parts[i].name, vnm);
                int32_t vmidx = glb_emit_material_json(&mat_ctx, &m->mat_variants[vi].mat, vfallback);
                if (vmidx < 0) { st = BOBC_ERR_OOM; goto cleanup; }
                map_mat_idx[map_count] = (uint32_t)vmidx;
                map_var_idx[map_count] = gvi;
                map_count++;
                used_ext_variants = true;
            }
        }

        ok = bobc_buf_append(&meshes_json, "{\"name\":", 8) &&
             append_json_escaped(&meshes_json, scene->parts[i].name);
        snprintf(tmp, sizeof(tmp),
            ",\"primitives\":[{\"attributes\":{\"POSITION\":%u,\"NORMAL\":%u,\"TEXCOORD_0\":%u",
            pos_acc, nrm_acc, uv_acc);
        ok = ok && bobc_buf_append(&meshes_json, tmp, strlen(tmp));
        if (ok && has_vcol) {
            snprintf(tmp, sizeof(tmp), ",\"COLOR_0\":%u", vcol_acc);
            ok = bobc_buf_append(&meshes_json, tmp, strlen(tmp));
        }
        if (ok && need_tangent) {
            snprintf(tmp, sizeof(tmp), ",\"TANGENT\":%u", tan_acc);
            ok = bobc_buf_append(&meshes_json, tmp, strlen(tmp));
        }
        if (ok && has_skin) {
            snprintf(tmp, sizeof(tmp), ",\"JOINTS_0\":%u,\"WEIGHTS_0\":%u", jnt_acc, wgt_acc);
            ok = bobc_buf_append(&meshes_json, tmp, strlen(tmp));
        }
        snprintf(tmp, sizeof(tmp), "},\"indices\":%u,\"material\":%u", idx_acc, (uint32_t)base_mat_idx);
        ok = ok && bobc_buf_append(&meshes_json, tmp, strlen(tmp));
        if (ok && has_morphs && vc > 0u) {
            ok = bobc_buf_append(&meshes_json, ",\"targets\":[", sizeof(",\"targets\":[") - 1u);
            for (uint32_t mi = 0; mi < morph_n && ok; ++mi) {
                snprintf(tmp, sizeof(tmp), "%s{\"POSITION\":%u}", mi ? "," : "", morph_accs[mi]);
                ok = bobc_buf_append(&meshes_json, tmp, strlen(tmp));
            }
            ok = ok && bobc_buf_append(&meshes_json, "]", 1);
        }
        if (ok && map_count > 0u) {
            ok = bobc_buf_append(&meshes_json, ",\"extensions\":{\"KHR_materials_variants\":{\"mappings\":[",
                                 sizeof(",\"extensions\":{\"KHR_materials_variants\":{\"mappings\":[") - 1u);
            for (uint32_t mi = 0; mi < map_count && ok; ++mi) {
                snprintf(tmp, sizeof(tmp), "%s{\"material\":%u,\"variants\":[%u]}",
                         mi ? "," : "", map_mat_idx[mi], map_var_idx[mi]);
                ok = bobc_buf_append(&meshes_json, tmp, strlen(tmp));
            }
            ok = ok && bobc_buf_append(&meshes_json, "]}}", sizeof("]}}") - 1u);
        }
        if (ok && has_morphs && vc > 0u) {
            ok = bobc_buf_append(&meshes_json, "}],\"weights\":[", sizeof("}],\"weights\":[") - 1u);
            for (uint32_t mi = 0; mi < morph_n && ok; ++mi) {
                snprintf(tmp, sizeof(tmp), "%s%.7g", mi ? "," : "", (double)glb_norm_zero(m->morphs[mi].default_weight));
                ok = bobc_buf_append(&meshes_json, tmp, strlen(tmp));
            }
            ok = ok && bobc_buf_append(&meshes_json, "],\"extras\":{\"targetNames\":[", sizeof("],\"extras\":{\"targetNames\":[") - 1u);
            for (uint32_t mi = 0; mi < morph_n && ok; ++mi) {
                if (mi) ok = bobc_buf_append(&meshes_json, ",", 1);
                ok = ok && append_json_escaped(&meshes_json, m->morphs[mi].name);
            }
            ok = ok && bobc_buf_append(&meshes_json, "]}}", sizeof("]}}") - 1u);
        } else {
            ok = ok && bobc_buf_append(&meshes_json, "}]}", sizeof("}]}") - 1u);
        }
        if (!ok) { st = BOBC_ERR_OOM; goto cleanup; }

        emitted++;
    }

    /* Pass 2: emit glTF 2.0 node hierarchy (translation, rotation quaternion, skin, children) */
    for (uint32_t ni = 0; ni < n_nodes; ++ni) {
        if (ni > 0 && !bobc_buf_append(&nodes_json, ",", 1)) { st = BOBC_ERR_OOM; goto cleanup; }
        bool ok = bobc_buf_append(&nodes_json, "{\"name\":", 8) &&
                  append_json_escaped(&nodes_json, scene->parts[nrecs[ni].part_idx].name);
        char ntmp[256];
        if (ok && nrecs[ni].mesh_idx >= 0) {
            snprintf(ntmp, sizeof(ntmp), ",\"mesh\":%d", nrecs[ni].mesh_idx);
            ok = bobc_buf_append(&nodes_json, ntmp, strlen(ntmp));
        }
        if (ok && nrecs[ni].skin_idx >= 0 && skin_rig) {
            snprintf(ntmp, sizeof(ntmp), ",\"skin\":%d", nrecs[ni].skin_idx);
            ok = bobc_buf_append(&nodes_json, ntmp, strlen(ntmp));
        }
        double ppx = (nrecs[ni].parent_ni >= 0) ? nrecs[nrecs[ni].parent_ni].piv[0] : 0.0;
        double ppy = (nrecs[ni].parent_ni >= 0) ? nrecs[nrecs[ni].parent_ni].piv[1] : 0.0;
        double ppz = (nrecs[ni].parent_ni >= 0) ? nrecs[nrecs[ni].parent_ni].piv[2] : 0.0;
        double tx = (nrecs[ni].piv[0] - ppx) * to_m;
        double ty = (nrecs[ni].piv[2] - ppz) * to_m;
        double tz = -(nrecs[ni].piv[1] - ppy) * to_m;
        if (ok && (fabs(tx) > 1e-9 || fabs(ty) > 1e-9 || fabs(tz) > 1e-9)) {
            snprintf(ntmp, sizeof(ntmp), ",\"translation\":[%.7g,%.7g,%.7g]",
                     (double)glb_norm_zero((float)tx), (double)glb_norm_zero((float)ty), (double)glb_norm_zero((float)tz));
            ok = bobc_buf_append(&nodes_json, ntmp, strlen(ntmp));
        }
        if (ok && (fabs(nrecs[ni].rot_deg[0]) > 1e-7 || fabs(nrecs[ni].rot_deg[1]) > 1e-7 || fabs(nrecs[ni].rot_deg[2]) > 1e-7)) {
            float q[4];
            glb_euler_zup_to_quat(nrecs[ni].rot_deg[0], nrecs[ni].rot_deg[1], nrecs[ni].rot_deg[2], q);
            snprintf(ntmp, sizeof(ntmp), ",\"rotation\":[%.7g,%.7g,%.7g,%.7g]",
                     (double)q[0], (double)q[1], (double)q[2], (double)q[3]);
            ok = bobc_buf_append(&nodes_json, ntmp, strlen(ntmp));
        }
        const bobc_mesh_t *nm = scene->parts[nrecs[ni].part_idx].mesh;
        if (ok && nm && nm->instance_count > 0u && nm->instances && nrecs[ni].mesh_idx >= 0) {
            uint32_t icnt = nm->instance_count;
            float *it = (float *)bobc_alloc(ctx, (size_t)icnt * 3u * sizeof(float));
            float *ir = (float *)bobc_alloc(ctx, (size_t)icnt * 4u * sizeof(float));
            float *is = (float *)bobc_alloc(ctx, (size_t)icnt * 3u * sizeof(float));
            if (!it || !ir || !is) {
                if (it) bobc_free(ctx, it, (size_t)icnt * 3u * sizeof(float));
                if (ir) bobc_free(ctx, ir, (size_t)icnt * 4u * sizeof(float));
                if (is) bobc_free(ctx, is, (size_t)icnt * 3u * sizeof(float));
                st = BOBC_ERR_OOM;
                goto cleanup;
            }
            float tmin[3] = { 1e30f, 1e30f, 1e30f };
            float tmax[3] = { -1e30f, -1e30f, -1e30f };
            for (uint32_t k = 0; k < icnt; ++k) {
                const bobc_instance_t *in = &nm->instances[k];
                float gx = glb_norm_zero((float)((double)in->pos[0] * to_m));
                float gy = glb_norm_zero((float)((double)in->pos[2] * to_m));
                float gz = glb_norm_zero((float)(-(double)in->pos[1] * to_m));
                it[k * 3u + 0u] = gx; it[k * 3u + 1u] = gy; it[k * 3u + 2u] = gz;
                if (gx < tmin[0]) tmin[0] = gx; if (gx > tmax[0]) tmax[0] = gx;
                if (gy < tmin[1]) tmin[1] = gy; if (gy > tmax[1]) tmax[1] = gy;
                if (gz < tmin[2]) tmin[2] = gz; if (gz > tmax[2]) tmax[2] = gz;
                glb_euler_zup_to_quat((double)in->rot_deg[0], (double)in->rot_deg[1], (double)in->rot_deg[2], &ir[k * 4u]);
                is[k * 3u + 0u] = glb_norm_zero(in->scale[0]);
                is[k * 3u + 1u] = glb_norm_zero(in->scale[2]);
                is[k * 3u + 2u] = glb_norm_zero(in->scale[1]);
            }
            while (ok && (bin.len & 3u)) { uint8_t z0 = 0; ok = bobc_buf_append(&bin, &z0, 1); }
            size_t it_off = bin.len, it_len = (size_t)icnt * 3u * sizeof(float);
            if (ok) ok = bobc_buf_append(&bin, it, it_len);
            while (ok && (bin.len & 3u)) { uint8_t z0 = 0; ok = bobc_buf_append(&bin, &z0, 1); }
            size_t ir_off = bin.len, ir_len = (size_t)icnt * 4u * sizeof(float);
            if (ok) ok = bobc_buf_append(&bin, ir, ir_len);
            while (ok && (bin.len & 3u)) { uint8_t z0 = 0; ok = bobc_buf_append(&bin, &z0, 1); }
            size_t is_off = bin.len, is_len = (size_t)icnt * 3u * sizeof(float);
            if (ok) ok = bobc_buf_append(&bin, is, is_len);
            while (ok && (bin.len & 3u)) { uint8_t z0 = 0; ok = bobc_buf_append(&bin, &z0, 1); }
            bobc_free(ctx, it, it_len);
            bobc_free(ctx, ir, ir_len);
            bobc_free(ctx, is, is_len);

            uint32_t bv_t = bv_idx++, bv_r = bv_idx++, bv_s = bv_idx++;
            uint32_t ac_t = acc_idx++, ac_r = acc_idx++, ac_s = acc_idx++;
            char ibuf[512];
            snprintf(ibuf, sizeof(ibuf),
                "%s{\"buffer\":0,\"byteOffset\":%zu,\"byteLength\":%zu},"
                "{\"buffer\":0,\"byteOffset\":%zu,\"byteLength\":%zu},"
                "{\"buffer\":0,\"byteOffset\":%zu,\"byteLength\":%zu}",
                (bv_t > 0u) ? "," : "", it_off, it_len, ir_off, ir_len, is_off, is_len);
            if (ok) ok = bobc_buf_append(&bvs_json, ibuf, strlen(ibuf));

            snprintf(ibuf, sizeof(ibuf),
                "%s{\"bufferView\":%u,\"componentType\":5126,\"count\":%u,\"type\":\"VEC3\","
                "\"min\":[%.7g,%.7g,%.7g],\"max\":[%.7g,%.7g,%.7g]},"
                "{\"bufferView\":%u,\"componentType\":5126,\"count\":%u,\"type\":\"VEC4\"},"
                "{\"bufferView\":%u,\"componentType\":5126,\"count\":%u,\"type\":\"VEC3\"}",
                (ac_t > 0u) ? "," : "", bv_t, icnt,
                (double)tmin[0], (double)tmin[1], (double)tmin[2],
                (double)tmax[0], (double)tmax[1], (double)tmax[2],
                bv_r, icnt, bv_s, icnt);
            if (ok) ok = bobc_buf_append(&accs_json, ibuf, strlen(ibuf));

            snprintf(ibuf, sizeof(ibuf),
                ",\"extensions\":{\"EXT_mesh_gpu_instancing\":{\"attributes\":{\"TRANSLATION\":%u,\"ROTATION\":%u,\"SCALE\":%u}}}",
                ac_t, ac_r, ac_s);
            if (ok) ok = bobc_buf_append(&nodes_json, ibuf, strlen(ibuf));
            used_ext_gpu_instancing = true;
        }
        bool has_child = false;
        for (uint32_t ci = 0; ci < n_nodes; ++ci) {
            if (nrecs[ci].parent_ni == (int32_t)ni) {
                if (!has_child) {
                    ok = ok && bobc_buf_append(&nodes_json, ",\"children\":[", 13);
                    has_child = true;
                } else {
                    ok = ok && bobc_buf_append(&nodes_json, ",", 1);
                }
                snprintf(ntmp, sizeof(ntmp), "%u", ci);
                ok = ok && bobc_buf_append(&nodes_json, ntmp, strlen(ntmp));
            }
        }
        if (has_child) ok = ok && bobc_buf_append(&nodes_json, "]", 1);
        ok = ok && bobc_buf_append(&nodes_json, "}", 1);
        if (!ok) { st = BOBC_ERR_OOM; goto cleanup; }
    }

    /* Pass 2b: emit glTF 2.0 joint node tree, inverseBindMatrices (MAT4), and skins[] when rigged */
    uint32_t joint_base = n_nodes;
    uint32_t skin_emitted = 0u;
    if (skin_rig && skin_rig->bone_count > 0u) {
        uint32_t bc = skin_rig->bone_count;
        float *ibms = (float *)bobc_calloc(ctx, (size_t)bc * 16u, sizeof(float));
        if (!ibms) { st = BOBC_ERR_OOM; goto cleanup; }
        for (uint32_t bi = 0; bi < bc; ++bi) {
            const bobc_bone_t *bn = &skin_rig->bones[bi];
            bool ok = true;
            if (n_nodes > 0 || bi > 0) ok = bobc_buf_append(&nodes_json, ",", 1);
            ok = ok && bobc_buf_append(&nodes_json, "{\"name\":", 8) &&
                 append_json_escaped(&nodes_json, bn->name);
            double phx = (bn->parent >= 0 && (uint32_t)bn->parent < bc) ? skin_rig->bones[bn->parent].head[0] : 0.0;
            double phy = (bn->parent >= 0 && (uint32_t)bn->parent < bc) ? skin_rig->bones[bn->parent].head[1] : 0.0;
            double phz = (bn->parent >= 0 && (uint32_t)bn->parent < bc) ? skin_rig->bones[bn->parent].head[2] : 0.0;
            double btx = (bn->head[0] - phx) * to_m;
            double bty = (bn->head[2] - phz) * to_m;
            double btz = -(bn->head[1] - phy) * to_m;
            char ntmp[256];
            if (ok && (fabs(btx) > 1e-9 || fabs(bty) > 1e-9 || fabs(btz) > 1e-9)) {
                snprintf(ntmp, sizeof(ntmp), ",\"translation\":[%.7g,%.7g,%.7g]",
                         (double)glb_norm_zero((float)btx), (double)glb_norm_zero((float)bty), (double)glb_norm_zero((float)btz));
                ok = bobc_buf_append(&nodes_json, ntmp, strlen(ntmp));
            }
            bool has_bchild = false;
            for (uint32_t ci = 0; ci < bc; ++ci) {
                if (skin_rig->bones[ci].parent == (int32_t)bi) {
                    if (!has_bchild) {
                        ok = ok && bobc_buf_append(&nodes_json, ",\"children\":[", 13);
                        has_bchild = true;
                    } else {
                        ok = ok && bobc_buf_append(&nodes_json, ",", 1);
                    }
                    snprintf(ntmp, sizeof(ntmp), "%u", joint_base + ci);
                    ok = ok && bobc_buf_append(&nodes_json, ntmp, strlen(ntmp));
                }
            }
            if (has_bchild) ok = ok && bobc_buf_append(&nodes_json, "]", 1);
            ok = ok && bobc_buf_append(&nodes_json, "}", 1);
            if (!ok) { bobc_free(ctx, ibms, (size_t)bc * 16u * sizeof(float)); st = BOBC_ERR_OOM; goto cleanup; }

            /* Column-major MAT4 inverseBindMatrix = T(-joint_world_rest) */
            float *m4 = &ibms[(size_t)bi * 16u];
            m4[0] = 1.0f; m4[5] = 1.0f; m4[10] = 1.0f; m4[15] = 1.0f;
            m4[12] = glb_norm_zero((float)(-bn->head[0] * to_m));
            m4[13] = glb_norm_zero((float)(-bn->head[2] * to_m));
            m4[14] = glb_norm_zero((float)( bn->head[1] * to_m));
        }

        bool ok = true;
        while (ok && (bin.len & 3u)) { uint8_t z0 = 0; ok = bobc_buf_append(&bin, &z0, 1); }
        size_t ibm_off = bin.len;
        size_t ibm_len = (size_t)bc * 16u * sizeof(float);
        if (ok) ok = bobc_buf_append(&bin, ibms, ibm_len);
        bobc_free(ctx, ibms, ibm_len);
        while (ok && (bin.len & 3u)) { uint8_t z0 = 0; ok = bobc_buf_append(&bin, &z0, 1); }

        uint32_t ibm_bv = bv_idx++, ibm_acc = acc_idx++;
        char sbuf[256];
        snprintf(sbuf, sizeof(sbuf), "%s{\"buffer\":0,\"byteOffset\":%zu,\"byteLength\":%zu}",
                 (ibm_bv > 0u) ? "," : "", ibm_off, ibm_len);
        if (ok) ok = bobc_buf_append(&bvs_json, sbuf, strlen(sbuf));
        snprintf(sbuf, sizeof(sbuf), "%s{\"bufferView\":%u,\"componentType\":5126,\"count\":%u,\"type\":\"MAT4\"}",
                 (ibm_acc > 0u) ? "," : "", ibm_bv, bc);
        if (ok) ok = bobc_buf_append(&accs_json, sbuf, strlen(sbuf));

        snprintf(sbuf, sizeof(sbuf), "{\"name\":");
        ok = ok && bobc_buf_append(&skins_json, sbuf, strlen(sbuf)) &&
             append_json_escaped(&skins_json, skin_rig->kind[0] ? skin_rig->kind : "skeleton");
        snprintf(sbuf, sizeof(sbuf), ",\"skeleton\":%u,\"inverseBindMatrices\":%u,\"joints\":[", joint_base, ibm_acc);
        ok = ok && bobc_buf_append(&skins_json, sbuf, strlen(sbuf));
        for (uint32_t bi = 0; ok && bi < bc; ++bi) {
            snprintf(sbuf, sizeof(sbuf), "%s%u", bi ? "," : "", joint_base + bi);
            ok = bobc_buf_append(&skins_json, sbuf, strlen(sbuf));
        }
        ok = ok && bobc_buf_append(&skins_json, "]}", 2);
        if (!ok) { st = BOBC_ERR_OOM; goto cleanup; }
        skin_emitted = 1u;
    }

    /* Pass 3: emit glTF 2.0 animations[] grouped by clip name (targets scene nodes AND skeleton joints) */
    uint32_t anim_emitted = 0u;
    if (scene->anim_track_count > 0 && (n_nodes > 0 || skin_emitted > 0u)) {
        uint8_t *clip_done = (uint8_t *)bobc_calloc(ctx, scene->anim_track_count, sizeof(uint8_t));
        if (!clip_done) { st = BOBC_ERR_OOM; goto cleanup; }
        for (size_t ci = 0; ci < scene->anim_track_count; ++ci) {
            if (clip_done[ci]) continue;
            const char *clip_name = scene->anim_tracks[ci].clip;
            bobc_buf_t ch_json = {0}, smp_json = {0};
            if (!bobc_buf_init(&ch_json, ctx, 256) || !bobc_buf_init(&smp_json, ctx, 256)) {
                bobc_buf_free(&ch_json);
                bobc_buf_free(&smp_json);
                bobc_free(ctx, clip_done, scene->anim_track_count);
                st = BOBC_ERR_OOM;
                goto cleanup;
            }
            uint32_t clip_ch = 0u;
            for (size_t ti = ci; ti < scene->anim_track_count; ++ti) {
                if (clip_done[ti] || strcmp(scene->anim_tracks[ti].clip, clip_name) != 0) continue;
                clip_done[ti] = 1u;
                const bobc_anim_track_t *tr = &scene->anim_tracks[ti];
                if (tr->count < 2u) continue;
                /* Resolve target node index (regular scene part/anchor OR skeleton bone joint) */
                int32_t target_ni = -1;
                uint32_t target_morph_n = 0u;
                double base_tx = 0.0, base_ty = 0.0, base_tz = 0.0;
                double base_rx = 0.0, base_ry = 0.0, base_rz = 0.0;
                for (uint32_t ni = 0; ni < n_nodes; ++ni) {
                    if (strcmp(scene->parts[nrecs[ni].part_idx].name, tr->target) == 0) {
                        target_ni = (int32_t)ni;
                        const bobc_mesh_t *tm = scene->parts[nrecs[ni].part_idx].mesh;
                        if (tm && tm->morph_count > 0u && tm->morphs) {
                            target_morph_n = tm->morph_count > BOBC_MAX_MORPH_TARGETS ? BOBC_MAX_MORPH_TARGETS : tm->morph_count;
                        }
                        double ppx = (nrecs[ni].parent_ni >= 0) ? nrecs[nrecs[ni].parent_ni].piv[0] : 0.0;
                        double ppy = (nrecs[ni].parent_ni >= 0) ? nrecs[nrecs[ni].parent_ni].piv[1] : 0.0;
                        double ppz = (nrecs[ni].parent_ni >= 0) ? nrecs[nrecs[ni].parent_ni].piv[2] : 0.0;
                        base_tx = (nrecs[ni].piv[0] - ppx) * to_m;
                        base_ty = (nrecs[ni].piv[2] - ppz) * to_m;
                        base_tz = -(nrecs[ni].piv[1] - ppy) * to_m;
                        base_rx = nrecs[ni].rot_deg[0];
                        base_ry = nrecs[ni].rot_deg[1];
                        base_rz = nrecs[ni].rot_deg[2];
                        break;
                    }
                }
                if (target_ni < 0 && skin_rig) {
                    for (uint32_t bi = 0; bi < skin_rig->bone_count; ++bi) {
                        if (strcmp(skin_rig->bones[bi].name, tr->target) == 0) {
                            const bobc_bone_t *bn = &skin_rig->bones[bi];
                            target_ni = (int32_t)(joint_base + bi);
                            double phx = (bn->parent >= 0) ? skin_rig->bones[bn->parent].head[0] : 0.0;
                            double phy = (bn->parent >= 0) ? skin_rig->bones[bn->parent].head[1] : 0.0;
                            double phz = (bn->parent >= 0) ? skin_rig->bones[bn->parent].head[2] : 0.0;
                            base_tx = (bn->head[0] - phx) * to_m;
                            base_ty = (bn->head[2] - phz) * to_m;
                            base_tz = -(bn->head[1] - phy) * to_m;
                            break;
                        }
                    }
                }
                if (target_ni < 0) continue;
                if (tr->path == BOBC_ANIM_PATH_WEIGHTS && target_morph_n == 0u) continue;

                /* Compute expanded keyframe count (auto-subdivide non-STEP rotation steps > 120 deg for continuous 360-deg spin) */
                bool do_rot_subdiv = (tr->path == BOBC_ANIM_PATH_ROTATION && tr->interp != BOBC_ANIM_INTERP_STEP);
                uint32_t out_n = 1u;
                for (uint32_t k = 0; k + 1u < tr->count; ++k) {
                    uint32_t steps = 1u;
                    if (do_rot_subdiv) {
                        double dx = fabs(tr->vals[(k+1u)*3u+0] - tr->vals[k*3u+0]);
                        double dy = fabs(tr->vals[(k+1u)*3u+1] - tr->vals[k*3u+1]);
                        double dz = fabs(tr->vals[(k+1u)*3u+2] - tr->vals[k*3u+2]);
                        double md = dx > dy ? (dx > dz ? dx : dz) : (dy > dz ? dy : dz);
                        if (md > 120.0) {
                            steps = (uint32_t)(md / 90.0) + 1u;
                            if (steps > 64u) steps = 64u;
                        }
                    }
                    out_n += steps;
                }

                uint32_t vcomps = (tr->path == BOBC_ANIM_PATH_ROTATION) ? 4u
                                : (tr->path == BOBC_ANIM_PATH_WEIGHTS ? target_morph_n : 3u);
                uint32_t in_stride = tr->val_stride ? tr->val_stride : 3u;
                float *k_times = (float *)bobc_alloc(ctx, (size_t)out_n * sizeof(float));
                float *k_vals = (float *)bobc_alloc(ctx, (size_t)out_n * (size_t)vcomps * sizeof(float));
                if (!k_times || !k_vals) {
                    if (k_times) bobc_free(ctx, k_times, (size_t)out_n * sizeof(float));
                    if (k_vals) bobc_free(ctx, k_vals, (size_t)out_n * (size_t)vcomps * sizeof(float));
                    bobc_buf_free(&ch_json);
                    bobc_buf_free(&smp_json);
                    bobc_free(ctx, clip_done, scene->anim_track_count);
                    st = BOBC_ERR_OOM;
                    goto cleanup;
                }

                uint32_t wi = 0u;
                for (uint32_t k = 0; k < tr->count; ++k) {
                    if (tr->path == BOBC_ANIM_PATH_WEIGHTS) {
                        k_times[wi] = glb_norm_zero(tr->times[k]);
                        for (uint32_t mc = 0; mc < vcomps; ++mc) {
                            double wv = (mc < in_stride) ? tr->vals[(size_t)k * in_stride + mc] : 0.0;
                            k_vals[(size_t)wi * vcomps + mc] = glb_norm_zero((float)wv);
                        }
                        wi++;
                        continue;
                    }
                    uint32_t steps = 1u;
                    if (k + 1u < tr->count && do_rot_subdiv) {
                        double dx = fabs(tr->vals[(k+1u)*3u+0] - tr->vals[k*3u+0]);
                        double dy = fabs(tr->vals[(k+1u)*3u+1] - tr->vals[k*3u+1]);
                        double dz = fabs(tr->vals[(k+1u)*3u+2] - tr->vals[k*3u+2]);
                        double md = dx > dy ? (dx > dz ? dx : dz) : (dy > dz ? dy : dz);
                        if (md > 120.0) {
                            steps = (uint32_t)(md / 90.0) + 1u;
                            if (steps > 64u) steps = 64u;
                        }
                    }
                    uint32_t sub_end = (k + 1u < tr->count) ? steps : 1u;
                    for (uint32_t s = 0; s < sub_end; ++s) {
                        double u = (k + 1u < tr->count) ? ((double)s / (double)steps) : 0.0;
                        double t_val = (k + 1u < tr->count)
                            ? ((double)tr->times[k] + ((double)tr->times[k + 1u] - (double)tr->times[k]) * u)
                            : (double)tr->times[k];
                        double vx = (k + 1u < tr->count)
                            ? (tr->vals[k*3u+0] + (tr->vals[(k+1u)*3u+0] - tr->vals[k*3u+0]) * u)
                            : tr->vals[k*3u+0];
                        double vy = (k + 1u < tr->count)
                            ? (tr->vals[k*3u+1] + (tr->vals[(k+1u)*3u+1] - tr->vals[k*3u+1]) * u)
                            : tr->vals[k*3u+1];
                        double vz = (k + 1u < tr->count)
                            ? (tr->vals[k*3u+2] + (tr->vals[(k+1u)*3u+2] - tr->vals[k*3u+2]) * u)
                            : tr->vals[k*3u+2];
                        k_times[wi] = glb_norm_zero((float)t_val);
                        if (tr->path == BOBC_ANIM_PATH_ROTATION) {
                            double rx = tr->relative ? (base_rx + vx) : vx;
                            double ry = tr->relative ? (base_ry + vy) : vy;
                            double rz = tr->relative ? (base_rz + vz) : vz;
                            glb_euler_zup_to_quat(rx, ry, rz, &k_vals[wi * 4u]);
                        } else if (tr->path == BOBC_ANIM_PATH_TRANSLATION) {
                            double dxm = vx * to_m, dym = vz * to_m, dzm = -vy * to_m;
                            k_vals[wi * 3u + 0u] = glb_norm_zero((float)(tr->relative ? (base_tx + dxm) : dxm));
                            k_vals[wi * 3u + 1u] = glb_norm_zero((float)(tr->relative ? (base_ty + dym) : dym));
                            k_vals[wi * 3u + 2u] = glb_norm_zero((float)(tr->relative ? (base_tz + dzm) : dzm));
                        } else {
                            k_vals[wi * 3u + 0u] = glb_norm_zero((float)vx);
                            k_vals[wi * 3u + 1u] = glb_norm_zero((float)vz);
                            k_vals[wi * 3u + 2u] = glb_norm_zero((float)vy);
                        }
                        wi++;
                    }
                }

                /* Enforce quaternion hemisphere continuity for shortest-arc & smooth CUBICSPLINE */
                if (tr->path == BOBC_ANIM_PATH_ROTATION) {
                    for (uint32_t k = 1u; k < wi; ++k) {
                        float *pq = &k_vals[(size_t)(k - 1u) * 4u];
                        float *cq = &k_vals[(size_t)k * 4u];
                        double qdot = (double)pq[0]*cq[0] + (double)pq[1]*cq[1] + (double)pq[2]*cq[2] + (double)pq[3]*cq[3];
                        if (qdot < 0.0) {
                            cq[0] = glb_norm_zero(-cq[0]);
                            cq[1] = glb_norm_zero(-cq[1]);
                            cq[2] = glb_norm_zero(-cq[2]);
                            cq[3] = glb_norm_zero(-cq[3]);
                        }
                    }
                }

                bool ok = true;
                while (ok && (bin.len & 3u)) { uint8_t z0 = 0; ok = bobc_buf_append(&bin, &z0, 1); }
                size_t t_off = bin.len;
                size_t t_len = (size_t)wi * sizeof(float);
                if (ok) ok = bobc_buf_append(&bin, k_times, t_len);
                while (ok && (bin.len & 3u)) { uint8_t z0 = 0; ok = bobc_buf_append(&bin, &z0, 1); }
                size_t v_off = bin.len;
                size_t v_len = 0u;
                bool is_cubic = (tr->interp == BOBC_ANIM_INTERP_CUBICSPLINE);
                if (is_cubic) {
                    size_t cubic_bytes = (size_t)wi * 3u * (size_t)vcomps * sizeof(float);
                    float *k_cubic = (float *)bobc_alloc(ctx, cubic_bytes);
                    if (!k_cubic) {
                        ok = false;
                    } else {
                        for (uint32_t k = 0u; k < wi; ++k) {
                            size_t cbase = (size_t)k * 3u * (size_t)vcomps;
                            for (uint32_t c = 0u; c < vcomps; ++c) {
                                float in_t = 0.0f, out_t = 0.0f;
                                if (k > 0u && k + 1u < wi) {
                                    double vp = (double)k_vals[(size_t)(k - 1u) * vcomps + c];
                                    double vc = (double)k_vals[(size_t)k * vcomps + c];
                                    double vn = (double)k_vals[(size_t)(k + 1u) * vcomps + c];
                                    double dt0 = (double)k_times[k] - (double)k_times[k - 1u];
                                    double dt1 = (double)k_times[k + 1u] - (double)k_times[k];
                                    double m0 = (dt0 > 1e-5) ? ((vc - vp) / dt0) : 0.0;
                                    double m1 = (dt1 > 1e-5) ? ((vn - vc) / dt1) : 0.0;
                                    double slope = 0.0;
                                    if (m0 * m1 > 0.0) {
                                        /* Fritsch-Carlson monotone Hermite slope: C1 smooth & overshoot-free */
                                        double w1 = 2.0 * dt1 + dt0;
                                        double w2 = dt1 + 2.0 * dt0;
                                        slope = (w1 + w2) / (w1 / m0 + w2 / m1);
                                    }
                                    in_t = glb_norm_zero((float)slope);
                                    out_t = in_t;
                                }
                                k_cubic[cbase + c] = in_t;
                                k_cubic[cbase + (size_t)vcomps + c] = glb_norm_zero(k_vals[(size_t)k * vcomps + c]);
                                k_cubic[cbase + 2u * (size_t)vcomps + c] = out_t;
                            }
                        }
                        v_len = cubic_bytes;
                        if (ok) ok = bobc_buf_append(&bin, k_cubic, v_len);
                        bobc_free(ctx, k_cubic, cubic_bytes);
                    }
                } else {
                    v_len = (size_t)wi * (size_t)vcomps * sizeof(float);
                    if (ok) ok = bobc_buf_append(&bin, k_vals, v_len);
                }
                while (ok && (bin.len & 3u)) { uint8_t z0 = 0; ok = bobc_buf_append(&bin, &z0, 1); }

                float t_min = k_times[0], t_max = k_times[wi - 1u];
                bobc_free(ctx, k_times, (size_t)out_n * sizeof(float));
                bobc_free(ctx, k_vals, (size_t)out_n * (size_t)vcomps * sizeof(float));

                uint32_t t_bv = bv_idx++, v_bv = bv_idx++;
                uint32_t t_acc = acc_idx++, v_acc = acc_idx++;
                char abuf[320];
                snprintf(abuf, sizeof(abuf),
                    "%s{\"buffer\":0,\"byteOffset\":%zu,\"byteLength\":%zu},"
                    "{\"buffer\":0,\"byteOffset\":%zu,\"byteLength\":%zu}",
                    (t_bv > 0u) ? "," : "", t_off, t_len, v_off, v_len);
                if (ok) ok = bobc_buf_append(&bvs_json, abuf, strlen(abuf));

                const char *vtype = (tr->path == BOBC_ANIM_PATH_ROTATION) ? "VEC4"
                                  : (tr->path == BOBC_ANIM_PATH_WEIGHTS ? "SCALAR" : "VEC3");
                const char *pname = (tr->path == BOBC_ANIM_PATH_ROTATION) ? "rotation"
                                  : (tr->path == BOBC_ANIM_PATH_TRANSLATION ? "translation"
                                  : (tr->path == BOBC_ANIM_PATH_WEIGHTS ? "weights" : "scale"));
                const char *interp_str = (tr->interp == BOBC_ANIM_INTERP_STEP) ? "STEP"
                                       : (is_cubic ? "CUBICSPLINE" : "LINEAR");
                uint32_t mult = is_cubic ? 3u : 1u;
                uint32_t v_acc_count = (tr->path == BOBC_ANIM_PATH_WEIGHTS) ? (wi * mult * vcomps) : (wi * mult);
                snprintf(abuf, sizeof(abuf),
                    "%s{\"bufferView\":%u,\"componentType\":5126,\"count\":%u,\"type\":\"SCALAR\",\"min\":[%.7g],\"max\":[%.7g]},"
                    "{\"bufferView\":%u,\"componentType\":5126,\"count\":%u,\"type\":\"%s\"}",
                    (t_acc > 0u) ? "," : "", t_bv, wi, (double)t_min, (double)t_max, v_bv, v_acc_count, vtype);
                if (ok) ok = bobc_buf_append(&accs_json, abuf, strlen(abuf));

                snprintf(abuf, sizeof(abuf),
                    "%s{\"input\":%u,\"interpolation\":\"%s\",\"output\":%u}",
                    clip_ch ? "," : "", t_acc, interp_str, v_acc);
                if (ok) ok = bobc_buf_append(&smp_json, abuf, strlen(abuf));

                snprintf(abuf, sizeof(abuf),
                    "%s{\"sampler\":%u,\"target\":{\"node\":%d,\"path\":\"%s\"}}",
                    clip_ch ? "," : "", clip_ch, target_ni, pname);
                if (ok) ok = bobc_buf_append(&ch_json, abuf, strlen(abuf));

                if (!ok) {
                    bobc_buf_free(&ch_json);
                    bobc_buf_free(&smp_json);
                    bobc_free(ctx, clip_done, scene->anim_track_count);
                    st = BOBC_ERR_OOM;
                    goto cleanup;
                }
                clip_ch++;
            }

            if (clip_ch > 0u) {
                bool ok = true;
                if (anim_emitted > 0u) ok = bobc_buf_append(&anims_json, ",", 1);
                ok = ok && bobc_buf_append(&anims_json, "{\"name\":", 8) &&
                     append_json_escaped(&anims_json, clip_name) &&
                     bobc_buf_append(&anims_json, ",\"channels\":[", 13) &&
                     bobc_buf_append(&anims_json, ch_json.data, ch_json.len) &&
                     bobc_buf_append(&anims_json, "],\"samplers\":[", 14) &&
                     bobc_buf_append(&anims_json, smp_json.data, smp_json.len) &&
                     bobc_buf_append(&anims_json, "]}", 2);
                if (!ok) {
                    bobc_buf_free(&ch_json);
                    bobc_buf_free(&smp_json);
                    bobc_free(ctx, clip_done, scene->anim_track_count);
                    st = BOBC_ERR_OOM;
                    goto cleanup;
                }
                anim_emitted++;
            }
            bobc_buf_free(&ch_json);
            bobc_buf_free(&smp_json);
        }
        bobc_free(ctx, clip_done, scene->anim_track_count);
    }

    /* Pass 3.5: emit KHR_lights_punctual & glTF 2.0 cameras[] for full-scene exports */
    uint32_t next_node_idx = n_nodes + ((skin_emitted > 0u && skin_rig) ? skin_rig->bone_count : 0u);
    uint32_t extra_root_nodes[64];
    uint32_t extra_root_count = 0u;
    uint32_t lights_emitted = 0u;
    uint32_t cams_emitted = 0u;
    if (opts->scene_all && scene->light_count > 0u) {
        size_t nl = scene->light_count < 32u ? scene->light_count : 32u;
        for (size_t li = 0; li < nl; ++li) {
            const bobc_light_t *lt = &scene->lights[li];
            double lr = bobc_clamp(srgb_to_lin(lt->color[0]), 0.0, 1.0);
            double lg = bobc_clamp(srgb_to_lin(lt->color[1]), 0.0, 1.0);
            double lb = bobc_clamp(srgb_to_lin(lt->color[2]), 0.0, 1.0);
            const char *ltype = "point";
            double intensity = bobc_clamp(lt->power * 0.45, 0.1, 250.0);
            bool need_rot = false;
            double dir_zup[3] = {0.0, 0.0, -1.0};
            if (lt->kind == BOBC_LIGHT_SUN) {
                ltype = "directional";
                intensity = bobc_clamp(lt->power * 0.25, 0.2, 20.0);
                dir_zup[0] = lt->dir[0]; dir_zup[1] = lt->dir[1]; dir_zup[2] = lt->dir[2];
                need_rot = true;
            } else if (lt->kind == BOBC_LIGHT_SPOT || (lt->kind == BOBC_LIGHT_AREA && lt->has_look)) {
                ltype = "spot";
                if (lt->has_look) {
                    dir_zup[0] = lt->look[0] - lt->at[0];
                    dir_zup[1] = lt->look[1] - lt->at[1];
                    dir_zup[2] = lt->look[2] - lt->at[2];
                } else {
                    dir_zup[0] = lt->dir[0]; dir_zup[1] = lt->dir[1]; dir_zup[2] = lt->dir[2];
                }
                need_rot = true;
            }
            char lbuf[320];
            if (strcmp(ltype, "spot") == 0) {
                double outer_rad = bobc_clamp(bobc_deg2rad(lt->angle_deg > 2.0 ? lt->angle_deg * 0.5 : 42.0), 0.12, 1.48);
                double inner_rad = outer_rad * bobc_clamp(1.0 - (lt->blend > 0.0 ? lt->blend : 0.35), 0.1, 0.9);
                snprintf(lbuf, sizeof(lbuf),
                    "%s{\"name\":\"light_%u\",\"type\":\"spot\",\"color\":[%.4g,%.4g,%.4g],\"intensity\":%.4g,"
                    "\"spot\":{\"innerConeAngle\":%.4g,\"outerConeAngle\":%.4g}}",
                    lights_emitted ? "," : "", lights_emitted, lr, lg, lb, intensity, inner_rad, outer_rad);
            } else {
                snprintf(lbuf, sizeof(lbuf),
                    "%s{\"name\":\"light_%u\",\"type\":\"%s\",\"color\":[%.4g,%.4g,%.4g],\"intensity\":%.4g}",
                    lights_emitted ? "," : "", lights_emitted, ltype, lr, lg, lb, intensity);
            }
            if (!bobc_buf_append(&lights_json, lbuf, strlen(lbuf))) { st = BOBC_ERR_OOM; goto cleanup; }

            float tx = glb_norm_zero((float)(lt->at[0] * to_m));
            float ty = glb_norm_zero((float)(lt->at[2] * to_m));
            float tz = glb_norm_zero((float)(-lt->at[1] * to_m));
            if (need_rot) {
                double dir_yup[3] = { dir_zup[0], dir_zup[2], -dir_zup[1] };
                float q[4];
                glb_look_quat_yup(dir_yup, q);
                snprintf(lbuf, sizeof(lbuf),
                    "%s{\"name\":\"light_%u\",\"translation\":[%.7g,%.7g,%.7g],\"rotation\":[%.7g,%.7g,%.7g,%.7g],"
                    "\"extensions\":{\"KHR_lights_punctual\":{\"light\":%u}}}",
                    (nodes_json.len > 0u) ? "," : "", lights_emitted,
                    tx, ty, tz, q[0], q[1], q[2], q[3], lights_emitted);
            } else {
                snprintf(lbuf, sizeof(lbuf),
                    "%s{\"name\":\"light_%u\",\"translation\":[%.7g,%.7g,%.7g],"
                    "\"extensions\":{\"KHR_lights_punctual\":{\"light\":%u}}}",
                    (nodes_json.len > 0u) ? "," : "", lights_emitted, tx, ty, tz, lights_emitted);
            }
            if (!bobc_buf_append(&nodes_json, lbuf, strlen(lbuf))) { st = BOBC_ERR_OOM; goto cleanup; }
            if (extra_root_count < 64u) extra_root_nodes[extra_root_count++] = next_node_idx;
            next_node_idx++;
            lights_emitted++;
            used_ext_lights = true;
        }
    }
    if (opts->scene_all && (scene->camera.valid || scene->extra_camera_count > 0u)) {
        bobc_named_camera_t exp_cams[BOBC_MAX_CAMERAS + 1u];
        uint32_t exp_cam_n = 0u;
        if (scene->camera.valid) {
            bool dup_in_extras = false;
            for (uint32_t ei = 0; ei < scene->extra_camera_count; ++ei) {
                const bobc_camera_t *ec = &scene->extra_cameras[ei].cam;
                if (ec->valid &&
                    fabs(ec->eye[0] - scene->camera.eye[0]) < 1e-5 &&
                    fabs(ec->eye[1] - scene->camera.eye[1]) < 1e-5 &&
                    fabs(ec->eye[2] - scene->camera.eye[2]) < 1e-5 &&
                    fabs(ec->look[0] - scene->camera.look[0]) < 1e-5 &&
                    fabs(ec->look[1] - scene->camera.look[1]) < 1e-5 &&
                    fabs(ec->look[2] - scene->camera.look[2]) < 1e-5 &&
                    fabs(ec->fov_deg - scene->camera.fov_deg) < 1e-4 &&
                    ec->ortho == scene->camera.ortho) {
                    dup_in_extras = true;
                    break;
                }
            }
            if (!dup_in_extras) {
                snprintf(exp_cams[exp_cam_n].name, sizeof(exp_cams[exp_cam_n].name), "studio_camera");
                exp_cams[exp_cam_n].cam = scene->camera;
                exp_cam_n++;
            }
        }
        for (uint32_t ei = 0; ei < scene->extra_camera_count && exp_cam_n < (BOBC_MAX_CAMERAS + 1u); ++ei) {
            if (!scene->extra_cameras[ei].cam.valid) continue;
            exp_cams[exp_cam_n++] = scene->extra_cameras[ei];
        }
        for (uint32_t ci = 0; ci < exp_cam_n; ++ci) {
            const bobc_camera_t *cm = &exp_cams[ci].cam;
            const char *cname = exp_cams[ci].name[0] ? exp_cams[ci].name : "studio_camera";
            double fov = (cm->fov_deg > 5.0 && cm->fov_deg < 170.0) ? cm->fov_deg : 42.0;
            double yfov = bobc_deg2rad(fov);
            char cbuf[320];
            bool ok = true;
            if (cams_emitted > 0u) ok = bobc_buf_append(&cams_json, ",", 1);
            ok = ok && bobc_buf_append(&cams_json, "{\"name\":", 8) && append_json_escaped(&cams_json, cname);
            if (cm->ortho) {
                snprintf(cbuf, sizeof(cbuf),
                    ",\"type\":\"orthographic\",\"orthographic\":{\"xmag\":2,\"ymag\":2,\"znear\":0.01,\"zfar\":500}}");
            } else {
                snprintf(cbuf, sizeof(cbuf),
                    ",\"type\":\"perspective\",\"perspective\":{\"yfov\":%.6g,\"znear\":0.01,\"zfar\":500}}",
                    yfov);
            }
            ok = ok && bobc_buf_append(&cams_json, cbuf, strlen(cbuf));
            if (!ok) { st = BOBC_ERR_OOM; goto cleanup; }

            float cx = glb_norm_zero((float)(cm->eye[0] * to_m));
            float cy = glb_norm_zero((float)(cm->eye[2] * to_m));
            float cz = glb_norm_zero((float)(-cm->eye[1] * to_m));
            double cdir_yup[3] = {
                cm->look[0] - cm->eye[0],
                cm->look[2] - cm->eye[2],
                -(cm->look[1] - cm->eye[1])
            };
            float cq[4];
            glb_look_quat_yup(cdir_yup, cq);
            if (nodes_json.len > 0u) ok = bobc_buf_append(&nodes_json, ",", 1);
            ok = ok && bobc_buf_append(&nodes_json, "{\"name\":", 8) && append_json_escaped(&nodes_json, cname);
            snprintf(cbuf, sizeof(cbuf),
                ",\"camera\":%u,\"translation\":[%.7g,%.7g,%.7g],\"rotation\":[%.7g,%.7g,%.7g,%.7g]}",
                cams_emitted, cx, cy, cz, cq[0], cq[1], cq[2], cq[3]);
            ok = ok && bobc_buf_append(&nodes_json, cbuf, strlen(cbuf));
            if (!ok) { st = BOBC_ERR_OOM; goto cleanup; }
            if (extra_root_count < 64u) extra_root_nodes[extra_root_count++] = next_node_idx;
            next_node_idx++;
            cams_emitted++;
        }
    }

    /* Assemble glTF 2.0 JSON chunk (scenes[0].nodes lists only root nodes + skeleton root + lights/camera) */
    bool used_ext_xmp = scene->has_meta;
    if (used_ext_xmp) {
        static const char ahdr[] = "{\"asset\":{\"version\":\"2.0\",\"generator\":\"Bob-C 1.0.0\"";
        if (!bobc_buf_append(&json, ahdr, sizeof(ahdr) - 1u)) { st = BOBC_ERR_OOM; goto cleanup; }
        if (scene->meta.copyright[0]) {
            if (!bobc_buf_append(&json, ",\"copyright\":", 13) ||
                !append_json_escaped(&json, scene->meta.copyright)) { st = BOBC_ERR_OOM; goto cleanup; }
        }
        static const char axmp[] = ",\"extensions\":{\"KHR_xmp_json_ld\":{\"packet\":0}}},\"scene\":0,\"scenes\":[{\"nodes\":[";
        if (!bobc_buf_append(&json, axmp, sizeof(axmp) - 1u)) { st = BOBC_ERR_OOM; goto cleanup; }
    } else {
        const char *hdr = "{\"asset\":{\"version\":\"2.0\",\"generator\":\"Bob-C 1.0.0\"},\"scene\":0,\"scenes\":[{\"nodes\":[";
        if (!bobc_buf_append(&json, hdr, strlen(hdr))) { st = BOBC_ERR_OOM; goto cleanup; }
    }
    uint32_t root_emitted = 0;
    for (uint32_t k = 0; k < n_nodes; ++k) {
        if (nrecs[k].parent_ni >= 0) continue;
        char nbuf[32];
        snprintf(nbuf, sizeof(nbuf), "%s%u", root_emitted ? "," : "", k);
        if (!bobc_buf_append(&json, nbuf, strlen(nbuf))) { st = BOBC_ERR_OOM; goto cleanup; }
        root_emitted++;
    }
    if (skin_emitted > 0u && skin_rig) {
        for (uint32_t bi = 0; bi < skin_rig->bone_count; ++bi) {
            if (skin_rig->bones[bi].parent >= 0) continue;
            char nbuf[32];
            snprintf(nbuf, sizeof(nbuf), "%s%u", root_emitted ? "," : "", joint_base + bi);
            if (!bobc_buf_append(&json, nbuf, strlen(nbuf))) { st = BOBC_ERR_OOM; goto cleanup; }
            root_emitted++;
        }
    }
    for (uint32_t ei = 0; ei < extra_root_count; ++ei) {
        char nbuf[32];
        snprintf(nbuf, sizeof(nbuf), "%s%u", root_emitted ? "," : "", extra_root_nodes[ei]);
        if (!bobc_buf_append(&json, nbuf, strlen(nbuf))) { st = BOBC_ERR_OOM; goto cleanup; }
        root_emitted++;
    }
    char tail[256];
    snprintf(tail, sizeof(tail), "]}],\"nodes\":[");
    if (!bobc_buf_append(&json, tail, strlen(tail)) ||
        !bobc_buf_append(&json, nodes_json.data, nodes_json.len) ||
        !bobc_buf_append(&json, "],\"meshes\":[", 12) ||
        !bobc_buf_append(&json, meshes_json.data, meshes_json.len) ||
        !bobc_buf_append(&json, "],\"materials\":[", 15) ||
        !bobc_buf_append(&json, mats_json.data, mats_json.len) ||
        !bobc_buf_append(&json, "],\"accessors\":[", 15) ||
        !bobc_buf_append(&json, accs_json.data, accs_json.len) ||
        !bobc_buf_append(&json, "],\"bufferViews\":[", 17) ||
        !bobc_buf_append(&json, bvs_json.data, bvs_json.len)) {
        st = BOBC_ERR_OOM;
        goto cleanup;
    }
    if (tex_emitted > 0) {
        if (!bobc_buf_append(&json, "],\"images\":[", 12) ||
            !bobc_buf_append(&json, imgs_json.data, imgs_json.len) ||
            !bobc_buf_append(&json, "],\"textures\":[", 14) ||
            !bobc_buf_append(&json, texs_json.data, texs_json.len)) {
            st = BOBC_ERR_OOM;
            goto cleanup;
        }
    }
    if (skin_emitted > 0u) {
        if (!bobc_buf_append(&json, "],\"skins\":[", 11) ||
            !bobc_buf_append(&json, skins_json.data, skins_json.len)) {
            st = BOBC_ERR_OOM;
            goto cleanup;
        }
    }
    if (anim_emitted > 0u) {
        if (!bobc_buf_append(&json, "],\"animations\":[", 16) ||
            !bobc_buf_append(&json, anims_json.data, anims_json.len)) {
            st = BOBC_ERR_OOM;
            goto cleanup;
        }
    }
    if (cams_emitted > 0u) {
        if (!bobc_buf_append(&json, "],\"cameras\":[", 13) ||
            !bobc_buf_append(&json, cams_json.data, cams_json.len)) {
            st = BOBC_ERR_OOM;
            goto cleanup;
        }
    }
    if (used_ext_clearcoat || used_ext_transmission || used_ext_ior ||
        used_ext_volume || used_ext_iridescence ||
        used_ext_dispersion || used_ext_specular ||
        used_ext_aniso || used_ext_sheen || used_ext_emissive_strength ||
        used_ext_diffuse_trans || used_ext_unlit || used_ext_tex_transform ||
        used_ext_lights || used_ext_gpu_instancing || used_ext_variants ||
        used_ext_xmp || used_ext_quantization) {
        bool sep = false;
        if (!bobc_buf_append(&json, "],\"extensionsUsed\":[", 20)) { st = BOBC_ERR_OOM; goto cleanup; }
        if (used_ext_clearcoat) {
            if (!bobc_buf_append(&json, "\"KHR_materials_clearcoat\"", 25)) { st = BOBC_ERR_OOM; goto cleanup; }
            sep = true;
        }
        if (used_ext_transmission) {
            if (sep && !bobc_buf_append(&json, ",", 1)) { st = BOBC_ERR_OOM; goto cleanup; }
            if (!bobc_buf_append(&json, "\"KHR_materials_transmission\"", 28)) { st = BOBC_ERR_OOM; goto cleanup; }
            sep = true;
        }
        if (used_ext_ior) {
            if (sep && !bobc_buf_append(&json, ",", 1)) { st = BOBC_ERR_OOM; goto cleanup; }
            if (!bobc_buf_append(&json, "\"KHR_materials_ior\"", 19)) { st = BOBC_ERR_OOM; goto cleanup; }
            sep = true;
        }
        if (used_ext_volume) {
            static const char k_vol[] = "\"KHR_materials_volume\"";
            if (sep && !bobc_buf_append(&json, ",", 1)) { st = BOBC_ERR_OOM; goto cleanup; }
            if (!bobc_buf_append(&json, k_vol, sizeof(k_vol) - 1u)) { st = BOBC_ERR_OOM; goto cleanup; }
            sep = true;
        }
        if (used_ext_iridescence) {
            static const char k_irid[] = "\"KHR_materials_iridescence\"";
            if (sep && !bobc_buf_append(&json, ",", 1)) { st = BOBC_ERR_OOM; goto cleanup; }
            if (!bobc_buf_append(&json, k_irid, sizeof(k_irid) - 1u)) { st = BOBC_ERR_OOM; goto cleanup; }
            sep = true;
        }
        if (used_ext_dispersion) {
            static const char k_disp[] = "\"KHR_materials_dispersion\"";
            if (sep && !bobc_buf_append(&json, ",", 1)) { st = BOBC_ERR_OOM; goto cleanup; }
            if (!bobc_buf_append(&json, k_disp, sizeof(k_disp) - 1u)) { st = BOBC_ERR_OOM; goto cleanup; }
            sep = true;
        }
        if (used_ext_specular) {
            static const char k_spec[] = "\"KHR_materials_specular\"";
            if (sep && !bobc_buf_append(&json, ",", 1)) { st = BOBC_ERR_OOM; goto cleanup; }
            if (!bobc_buf_append(&json, k_spec, sizeof(k_spec) - 1u)) { st = BOBC_ERR_OOM; goto cleanup; }
            sep = true;
        }
        if (used_ext_aniso) {
            if (sep && !bobc_buf_append(&json, ",", 1)) { st = BOBC_ERR_OOM; goto cleanup; }
            if (!bobc_buf_append(&json, "\"KHR_materials_anisotropy\"", 26)) { st = BOBC_ERR_OOM; goto cleanup; }
            sep = true;
        }
        if (used_ext_sheen) {
            if (sep && !bobc_buf_append(&json, ",", 1)) { st = BOBC_ERR_OOM; goto cleanup; }
            if (!bobc_buf_append(&json, "\"KHR_materials_sheen\"", 21)) { st = BOBC_ERR_OOM; goto cleanup; }
            sep = true;
        }
        if (used_ext_emissive_strength) {
            if (sep && !bobc_buf_append(&json, ",", 1)) { st = BOBC_ERR_OOM; goto cleanup; }
            if (!bobc_buf_append(&json, "\"KHR_materials_emissive_strength\"", 33)) { st = BOBC_ERR_OOM; goto cleanup; }
            sep = true;
        }
        if (used_ext_diffuse_trans) {
            static const char k_dt[] = "\"KHR_materials_diffuse_transmission\"";
            if (sep && !bobc_buf_append(&json, ",", 1)) { st = BOBC_ERR_OOM; goto cleanup; }
            if (!bobc_buf_append(&json, k_dt, sizeof(k_dt) - 1u)) { st = BOBC_ERR_OOM; goto cleanup; }
            sep = true;
        }
        if (used_ext_unlit) {
            static const char k_unlit[] = "\"KHR_materials_unlit\"";
            if (sep && !bobc_buf_append(&json, ",", 1)) { st = BOBC_ERR_OOM; goto cleanup; }
            if (!bobc_buf_append(&json, k_unlit, sizeof(k_unlit) - 1u)) { st = BOBC_ERR_OOM; goto cleanup; }
            sep = true;
        }
        if (used_ext_tex_transform) {
            static const char k_tt[] = "\"KHR_texture_transform\"";
            if (sep && !bobc_buf_append(&json, ",", 1)) { st = BOBC_ERR_OOM; goto cleanup; }
            if (!bobc_buf_append(&json, k_tt, sizeof(k_tt) - 1u)) { st = BOBC_ERR_OOM; goto cleanup; }
            sep = true;
        }
        if (used_ext_lights) {
            if (sep && !bobc_buf_append(&json, ",", 1)) { st = BOBC_ERR_OOM; goto cleanup; }
            if (!bobc_buf_append(&json, "\"KHR_lights_punctual\"", 21)) { st = BOBC_ERR_OOM; goto cleanup; }
            sep = true;
        }
        if (used_ext_gpu_instancing) {
            static const char k_gpu[] = "\"EXT_mesh_gpu_instancing\"";
            if (sep && !bobc_buf_append(&json, ",", 1)) { st = BOBC_ERR_OOM; goto cleanup; }
            if (!bobc_buf_append(&json, k_gpu, sizeof(k_gpu) - 1u)) { st = BOBC_ERR_OOM; goto cleanup; }
            sep = true;
        }
        if (used_ext_variants) {
            static const char k_var[] = "\"KHR_materials_variants\"";
            if (sep && !bobc_buf_append(&json, ",", 1)) { st = BOBC_ERR_OOM; goto cleanup; }
            if (!bobc_buf_append(&json, k_var, sizeof(k_var) - 1u)) { st = BOBC_ERR_OOM; goto cleanup; }
            sep = true;
        }
        if (used_ext_xmp) {
            static const char k_xmp[] = "\"KHR_xmp_json_ld\"";
            if (sep && !bobc_buf_append(&json, ",", 1)) { st = BOBC_ERR_OOM; goto cleanup; }
            if (!bobc_buf_append(&json, k_xmp, sizeof(k_xmp) - 1u)) { st = BOBC_ERR_OOM; goto cleanup; }
            sep = true;
        }
        if (used_ext_quantization) {
            static const char k_qnt[] = "\"KHR_mesh_quantization\"";
            if (sep && !bobc_buf_append(&json, ",", 1)) { st = BOBC_ERR_OOM; goto cleanup; }
            if (!bobc_buf_append(&json, k_qnt, sizeof(k_qnt) - 1u)) { st = BOBC_ERR_OOM; goto cleanup; }
            static const char k_req[] = "],\"extensionsRequired\":[\"KHR_mesh_quantization\"";
            if (!bobc_buf_append(&json, k_req, sizeof(k_req) - 1u)) { st = BOBC_ERR_OOM; goto cleanup; }
        }
    }

    if (bin.len > 0) {
        if (as_gltf_json) {
            snprintf(tail, sizeof(tail), "],\"buffers\":[{\"byteLength\":%zu,\"uri\":\"data:application/octet-stream;base64,", bin.len);
            if (!bobc_buf_append(&json, tail, strlen(tail)) ||
                !append_base64(&json, bin.data, bin.len) ||
                !bobc_buf_append(&json, "\"}]", 3)) {
                st = BOBC_ERR_OOM;
                goto cleanup;
            }
        } else {
            snprintf(tail, sizeof(tail), "],\"buffers\":[{\"byteLength\":%zu}]", bin.len);
            if (!bobc_buf_append(&json, tail, strlen(tail))) { st = BOBC_ERR_OOM; goto cleanup; }
        }
    } else {
        if (!bobc_buf_append(&json, "]", 1)) { st = BOBC_ERR_OOM; goto cleanup; }
    }
    if (lights_emitted > 0u || var_count > 0u || used_ext_xmp) {
        static const char root_ext_hdr[] = ",\"extensions\":{";
        if (!bobc_buf_append(&json, root_ext_hdr, sizeof(root_ext_hdr) - 1u)) { st = BOBC_ERR_OOM; goto cleanup; }
        bool rext_sep = false;
        if (lights_emitted > 0u) {
            static const char khr_lp_hdr[] = "\"KHR_lights_punctual\":{\"lights\":[";
            if (!bobc_buf_append(&json, khr_lp_hdr, sizeof(khr_lp_hdr) - 1u) ||
                !bobc_buf_append(&json, lights_json.data, lights_json.len) ||
                !bobc_buf_append(&json, "]}", 2)) {
                st = BOBC_ERR_OOM;
                goto cleanup;
            }
            rext_sep = true;
        }
        if (var_count > 0u) {
            static const char khr_mv_hdr[] = "\"KHR_materials_variants\":{\"variants\":[";
            if ((rext_sep && !bobc_buf_append(&json, ",", 1)) ||
                !bobc_buf_append(&json, khr_mv_hdr, sizeof(khr_mv_hdr) - 1u)) {
                st = BOBC_ERR_OOM;
                goto cleanup;
            }
            for (uint32_t vi = 0; vi < var_count; ++vi) {
                if ((vi && !bobc_buf_append(&json, ",", 1)) ||
                    !bobc_buf_append(&json, "{\"name\":", 8) ||
                    !append_json_escaped(&json, var_names[vi]) ||
                    !bobc_buf_append(&json, "}", 1)) {
                    st = BOBC_ERR_OOM;
                    goto cleanup;
                }
            }
            if (!bobc_buf_append(&json, "]}", 2)) { st = BOBC_ERR_OOM; goto cleanup; }
            rext_sep = true;
        }
        if (used_ext_xmp) {
            static const char khr_xmp_hdr[] =
                "\"KHR_xmp_json_ld\":{\"packets\":[{\"@context\":{"
                "\"dc\":\"http://purl.org/dc/elements/1.1/\","
                "\"xmpRights\":\"http://ns.adobe.com/xap/1.0/rights/\"}";
            if ((rext_sep && !bobc_buf_append(&json, ",", 1)) ||
                !bobc_buf_append(&json, khr_xmp_hdr, sizeof(khr_xmp_hdr) - 1u)) {
                st = BOBC_ERR_OOM;
                goto cleanup;
            }
            if (scene->meta.title[0]) {
                if (!bobc_buf_append(&json, ",\"dc:title\":", 12) ||
                    !append_json_escaped(&json, scene->meta.title)) { st = BOBC_ERR_OOM; goto cleanup; }
            }
            if (scene->meta.creator[0]) {
                if (!bobc_buf_append(&json, ",\"dc:creator\":[", 15) ||
                    !append_json_escaped(&json, scene->meta.creator) ||
                    !bobc_buf_append(&json, "]", 1)) { st = BOBC_ERR_OOM; goto cleanup; }
            }
            if (scene->meta.description[0]) {
                if (!bobc_buf_append(&json, ",\"dc:description\":", 18) ||
                    !append_json_escaped(&json, scene->meta.description)) { st = BOBC_ERR_OOM; goto cleanup; }
            }
            if (scene->meta.copyright[0]) {
                if (!bobc_buf_append(&json, ",\"dc:rights\":", 13) ||
                    !append_json_escaped(&json, scene->meta.copyright)) { st = BOBC_ERR_OOM; goto cleanup; }
            }
            if (scene->meta.license[0]) {
                if (!bobc_buf_append(&json, ",\"xmpRights:UsageTerms\":", 24) ||
                    !append_json_escaped(&json, scene->meta.license)) { st = BOBC_ERR_OOM; goto cleanup; }
            }
            if (!bobc_buf_append(&json, "}]}", 3)) { st = BOBC_ERR_OOM; goto cleanup; }
        }
        if (!bobc_buf_append(&json, "}", 1)) { st = BOBC_ERR_OOM; goto cleanup; }
    }
    if (!bobc_buf_append(&json, "}", 1)) { st = BOBC_ERR_OOM; goto cleanup; }

    if (as_gltf_json) {
        st = writer->write(writer->user_data, json.data, json.len);
    } else {
        if (json.len > 4000000000u || bin.len > 4000000000u) {
            st = BOBC_ERR_OVERFLOW;
            goto cleanup;
        }
        st = bobc_kernel_pack_glb(json.data, (uint32_t)json.len, bin.data, (uint32_t)bin.len, writer);
    }

cleanup:
    if (nrecs) bobc_free(ctx, nrecs, n_range * sizeof(glb_node_rec_t));
    bobc_buf_free(&cams_json);
    bobc_buf_free(&lights_json);
    bobc_buf_free(&skins_json);
    bobc_buf_free(&anims_json);
    bobc_buf_free(&imgs_json);
    bobc_buf_free(&texs_json);
    bobc_buf_free(&bvs_json);
    bobc_buf_free(&accs_json);
    bobc_buf_free(&meshes_json);
    bobc_buf_free(&nodes_json);
    bobc_buf_free(&mats_json);
    bobc_buf_free(&bin);
    bobc_buf_free(&json);
    return st;
}

/* =========================================================================
 * Binary & ASCII STL Exporter
 * ========================================================================= */
static bobc_status_t export_stl(const bobc_scene_t *scene, const bobc_export_opts_t *opts, bobc_writer_t *w, bool ascii) {
    size_t sp = 0, ep = 0;
    get_part_range(scene, opts, &sp, &ep);
    bobc_status_t st;
    if (ascii) {
        if ((st = w_str(w, "solid bobc\n")) != BOBC_OK) return st;
        char buf[256];
        for (size_t i = sp; i < ep; ++i) {
            const bobc_mesh_t *m = scene->parts[i].mesh;
            if (!m) continue;
            for (uint32_t t = 0; t < m->tri_count; ++t) {
                bobc_v3 a = v3(m->vx[m->i0[t]], m->vy[m->i0[t]], m->vz[m->i0[t]]);
                bobc_v3 b = v3(m->vx[m->i1[t]], m->vy[m->i1[t]], m->vz[m->i1[t]]);
                bobc_v3 c = v3(m->vx[m->i2[t]], m->vy[m->i2[t]], m->vz[m->i2[t]]);
                bobc_v3 n = v3_norm(v3_cross(v3_sub(b, a), v3_sub(c, a)));
                snprintf(buf, sizeof(buf),
                    "  facet normal %.7g %.7g %.7g\n    outer loop\n"
                    "      vertex %.7g %.7g %.7g\n      vertex %.7g %.7g %.7g\n      vertex %.7g %.7g %.7g\n"
                    "    endloop\n  endfacet\n",
                    n.x, n.y, n.z, a.x, a.y, a.z, b.x, b.y, b.z, c.x, c.y, c.z);
                if ((st = w_str(w, buf)) != BOBC_OK) return st;
            }
        }
        return w_str(w, "endsolid bobc\n");
    }

    uint32_t total = 0;
    for (size_t i = sp; i < ep; ++i) if (scene->parts[i].mesh) total += scene->parts[i].mesh->tri_count;
    uint8_t hdr[84] = {0};
    memcpy(hdr, "Bob-C 1.0.0 binary STL", 22);
    bobc_write_le32(hdr + 80, total);
    if ((st = bobc_writer_write_all(w, hdr, 84)) != BOBC_OK) return st;

    for (size_t i = sp; i < ep; ++i) {
        const bobc_mesh_t *m = scene->parts[i].mesh;
        if (!m) continue;
        for (uint32_t t = 0; t < m->tri_count; ++t) {
            bobc_v3 a = v3(m->vx[m->i0[t]], m->vy[m->i0[t]], m->vz[m->i0[t]]);
            bobc_v3 b = v3(m->vx[m->i1[t]], m->vy[m->i1[t]], m->vz[m->i1[t]]);
            bobc_v3 c = v3(m->vx[m->i2[t]], m->vy[m->i2[t]], m->vz[m->i2[t]]);
            bobc_v3 n = v3_norm(v3_cross(v3_sub(b, a), v3_sub(c, a)));
            float rec[12] = {
                (float)n.x, (float)n.y, (float)n.z,
                (float)a.x, (float)a.y, (float)a.z,
                (float)b.x, (float)b.y, (float)b.z,
                (float)c.x, (float)c.y, (float)c.z
            };
            uint8_t raw[50];
            memcpy(raw, rec, 48);
            raw[48] = 0; raw[49] = 0;
            if ((st = bobc_writer_write_all(w, raw, 50)) != BOBC_OK) return st;
        }
    }
    return BOBC_OK;
}

/* =========================================================================
 * OBJ, PLY, OFF, 3MF, STEP, USDA/USDZ, AMF, DAE, X3D, WRL Exporters
 * ========================================================================= */
static bobc_status_t export_obj(const bobc_scene_t *scene, const bobc_export_opts_t *opts, bobc_writer_t *w) {
    size_t sp = 0, ep = 0; get_part_range(scene, opts, &sp, &ep);
    bobc_status_t st = w_str(w, "# Bob-C 1.0.0 OBJ export (game-ready v/vt/vn)\n");
    if (st != BOBC_OK) return st;
    uint32_t voff = 1, toff = 1, noff = 1;
    char buf[256];
    for (size_t i = sp; i < ep; ++i) {
        const bobc_mesh_t *m = scene->parts[i].mesh;
        if (!m || m->tri_count == 0) continue;
        snprintf(buf, sizeof(buf), "o %s\n", scene->parts[i].name);
        if ((st = w_str(w, buf)) != BOBC_OK) return st;
        for (uint32_t v = 0; v < m->vert_count; ++v) {
            snprintf(buf, sizeof(buf), "v %.9g %.9g %.9g\n", m->vx[v], m->vy[v], m->vz[v]);
            if ((st = w_str(w, buf)) != BOBC_OK) return st;
        }
        bool has_uv = (m->has_uvs && m->uv_u && m->uv_v);
        if (has_uv) {
            for (uint32_t v = 0; v < m->vert_count; ++v) {
                snprintf(buf, sizeof(buf), "vt %.6g %.6g\n", (double)m->uv_u[v], (double)m->uv_v[v]);
                if ((st = w_str(w, buf)) != BOBC_OK) return st;
            }
        }
        for (uint32_t t = 0; t < m->tri_count; ++t) {
            uint32_t i0 = m->i0[t], i1 = m->i1[t], i2 = m->i2[t];
            bobc_v3 a = v3(m->vx[i0], m->vy[i0], m->vz[i0]);
            bobc_v3 b = v3(m->vx[i1], m->vy[i1], m->vz[i1]);
            bobc_v3 c = v3(m->vx[i2], m->vy[i2], m->vz[i2]);
            bobc_v3 n = v3_norm(v3_cross(v3_sub(b, a), v3_sub(c, a)));
            snprintf(buf, sizeof(buf), "vn %.6g %.6g %.6g\n", n.x, n.y, n.z);
            if ((st = w_str(w, buf)) != BOBC_OK) return st;
            if (!has_uv) {
                double ax = fabs(n.x), ay = fabs(n.y), az = fabs(n.z);
                bobc_v3 ps[3] = { a, b, c };
                for (int k = 0; k < 3; ++k) {
                    double u = (ax >= ay && ax >= az) ? ps[k].y : ps[k].x;
                    double vv = (az >= ax && az >= ay) ? ps[k].y : ps[k].z;
                    snprintf(buf, sizeof(buf), "vt %.6g %.6g\n", u, vv);
                    if ((st = w_str(w, buf)) != BOBC_OK) return st;
                }
                snprintf(buf, sizeof(buf), "f %u/%u/%u %u/%u/%u %u/%u/%u\n",
                         i0 + voff, toff + t * 3u + 0u, noff + t,
                         i1 + voff, toff + t * 3u + 1u, noff + t,
                         i2 + voff, toff + t * 3u + 2u, noff + t);
            } else {
                snprintf(buf, sizeof(buf), "f %u/%u/%u %u/%u/%u %u/%u/%u\n",
                         i0 + voff, i0 + toff, noff + t,
                         i1 + voff, i1 + toff, noff + t,
                         i2 + voff, i2 + toff, noff + t);
            }
            if ((st = w_str(w, buf)) != BOBC_OK) return st;
        }
        voff += m->vert_count;
        toff += has_uv ? m->vert_count : (m->tri_count * 3u);
        noff += m->tri_count;
    }
    return BOBC_OK;
}

static bobc_status_t export_ply(const bobc_scene_t *scene, const bobc_export_opts_t *opts, bobc_writer_t *w) {
    size_t sp = 0, ep = 0; get_part_range(scene, opts, &sp, &ep);
    uint32_t tv = 0, tt = 0;
    for (size_t i = sp; i < ep; ++i) if (scene->parts[i].mesh) { tv += scene->parts[i].mesh->vert_count; tt += scene->parts[i].mesh->tri_count; }
    char buf[256];
    snprintf(buf, sizeof(buf), "ply\nformat ascii 1.0\nelement vertex %u\nproperty float x\nproperty float y\nproperty float z\nelement face %u\nproperty list uchar int vertex_indices\nend_header\n", tv, tt);
    bobc_status_t st = w_str(w, buf); if (st != BOBC_OK) return st;
    for (size_t i = sp; i < ep; ++i) {
        const bobc_mesh_t *m = scene->parts[i].mesh; if (!m) continue;
        for (uint32_t v = 0; v < m->vert_count; ++v) {
            snprintf(buf, sizeof(buf), "%.9g %.9g %.9g\n", m->vx[v], m->vy[v], m->vz[v]);
            if ((st = w_str(w, buf)) != BOBC_OK) return st;
        }
    }
    uint32_t voff = 0;
    for (size_t i = sp; i < ep; ++i) {
        const bobc_mesh_t *m = scene->parts[i].mesh; if (!m) continue;
        for (uint32_t t = 0; t < m->tri_count; ++t) {
            snprintf(buf, sizeof(buf), "3 %u %u %u\n", m->i0[t] + voff, m->i1[t] + voff, m->i2[t] + voff);
            if ((st = w_str(w, buf)) != BOBC_OK) return st;
        }
        voff += m->vert_count;
    }
    return BOBC_OK;
}

static bobc_status_t export_off(const bobc_scene_t *scene, const bobc_export_opts_t *opts, bobc_writer_t *w) {
    size_t sp = 0, ep = 0; get_part_range(scene, opts, &sp, &ep);
    uint32_t tv = 0, tt = 0;
    for (size_t i = sp; i < ep; ++i) if (scene->parts[i].mesh) { tv += scene->parts[i].mesh->vert_count; tt += scene->parts[i].mesh->tri_count; }
    char buf[128];
    snprintf(buf, sizeof(buf), "OFF\n%u %u 0\n", tv, tt);
    bobc_status_t st = w_str(w, buf); if (st != BOBC_OK) return st;
    for (size_t i = sp; i < ep; ++i) {
        const bobc_mesh_t *m = scene->parts[i].mesh; if (!m) continue;
        for (uint32_t v = 0; v < m->vert_count; ++v) {
            snprintf(buf, sizeof(buf), "%.9g %.9g %.9g\n", m->vx[v], m->vy[v], m->vz[v]);
            if ((st = w_str(w, buf)) != BOBC_OK) return st;
        }
    }
    uint32_t voff = 0;
    for (size_t i = sp; i < ep; ++i) {
        const bobc_mesh_t *m = scene->parts[i].mesh; if (!m) continue;
        for (uint32_t t = 0; t < m->tri_count; ++t) {
            snprintf(buf, sizeof(buf), "3 %u %u %u\n", m->i0[t] + voff, m->i1[t] + voff, m->i2[t] + voff);
            if ((st = w_str(w, buf)) != BOBC_OK) return st;
        }
        voff += m->vert_count;
    }
    return BOBC_OK;
}

static bobc_status_t export_3mf(bobc_ctx_t *ctx, const bobc_scene_t *scene, const bobc_export_opts_t *opts, bobc_writer_t *w) {
    size_t sp = 0, ep = 0; get_part_range(scene, opts, &sp, &ep);
    double to_mm = bobc_unit_to_meters(opts->has_unit_override ? opts->unit_override : scene->unit) * 1000.0;
    bobc_buf_t xml;
    if (!bobc_buf_init(&xml, ctx, 4096)) return BOBC_ERR_OOM;

    const char *hdr = "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n"
                      "<model unit=\"millimeter\" xmlns=\"http://schemas.microsoft.com/3dmanufacturing/core/2015/02\">\n"
                      " <resources>\n";
    bobc_buf_append(&xml, hdr, strlen(hdr));
    char buf[256];
    uint32_t oid = 1;
    for (size_t i = sp; i < ep; ++i) {
        const bobc_mesh_t *m = scene->parts[i].mesh; if (!m || m->tri_count == 0) continue;
        snprintf(buf, sizeof(buf), "  <object id=\"%u\" name=\"%s\" type=\"model\"><mesh><vertices>\n", oid, scene->parts[i].name);
        bobc_buf_append(&xml, buf, strlen(buf));
        for (uint32_t v = 0; v < m->vert_count; ++v) {
            snprintf(buf, sizeof(buf), "   <vertex x=\"%.7g\" y=\"%.7g\" z=\"%.7g\"/>\n", m->vx[v]*to_mm, m->vy[v]*to_mm, m->vz[v]*to_mm);
            bobc_buf_append(&xml, buf, strlen(buf));
        }
        bobc_buf_append(&xml, "  </vertices><triangles>\n", 25);
        for (uint32_t t = 0; t < m->tri_count; ++t) {
            snprintf(buf, sizeof(buf), "   <triangle v1=\"%u\" v2=\"%u\" v3=\"%u\"/>\n", m->i0[t], m->i1[t], m->i2[t]);
            bobc_buf_append(&xml, buf, strlen(buf));
        }
        bobc_buf_append(&xml, "  </triangles></mesh></object>\n", 31);
        oid++;
    }
    bobc_buf_append(&xml, " </resources>\n <build>\n", 23);
    for (uint32_t k = 1; k < oid; ++k) {
        snprintf(buf, sizeof(buf), "  <item objectid=\"%u\"/>\n", k);
        bobc_buf_append(&xml, buf, strlen(buf));
    }
    bobc_buf_append(&xml, " </build>\n</model>\n", 19);

    static const char CT[] = "<?xml version=\"1.0\" encoding=\"UTF-8\"?><Types xmlns=\"http://schemas.openxmlformats.org/package/2006/content-types\"><Default Extension=\"rels\" ContentType=\"application/vnd.openxmlformats-package.relationships+xml\"/><Default Extension=\"model\" ContentType=\"application/vnd.ms-package.3dmanufacturing-3dmodel+xml\"/></Types>";
    static const char RELS[] = "<?xml version=\"1.0\" encoding=\"UTF-8\"?><Relationships xmlns=\"http://schemas.openxmlformats.org/package/2006/relationships\"><Relationship Target=\"/3D/3dmodel.model\" Id=\"rel0\" Type=\"http://schemas.microsoft.com/3dmanufacturing/2013/01/3dmodel\"/></Relationships>";

    zip_entry_t ents[3] = {
        { "[Content_Types].xml", (const uint8_t *)CT, sizeof(CT) - 1, 0, 0 },
        { "_rels/.rels",         (const uint8_t *)RELS, sizeof(RELS) - 1, 0, 0 },
        { "3D/3dmodel.model",    xml.data, xml.len, 0, 0 }
    };
    bobc_status_t st = write_stored_zip(w, ents, 3);
    bobc_buf_free(&xml);
    return st;
}

/* ISO-10303-21 AP214 Faceted B-Rep STEP Exporter (explicitly documented as faceted planar faces, mm) */
static bobc_status_t export_step(const bobc_scene_t *scene, const bobc_export_opts_t *opts, bobc_writer_t *w) {
    size_t sp = 0, ep = 0; get_part_range(scene, opts, &sp, &ep);
    double to_mm = bobc_unit_to_meters(opts->has_unit_override ? opts->unit_override : scene->unit) * 1000.0;
    bobc_status_t st = w_str(w,
        "ISO-10303-21;\nHEADER;\nFILE_DESCRIPTION(('Bob-C Faceted B-Rep STEP'),'2;1');\n"
        "FILE_NAME('bobc.step','2026-12-28T00:00:00',('Bob-C'),('Bob-C'),'Bob-C 1.0.0','','');\n"
        "FILE_SCHEMA(('AUTOMOTIVE_DESIGN'));\nENDSEC;\nDATA;\n"
        "#1=(LENGTH_UNIT()NAMED_UNIT(*)SI_UNIT(.MILLI.,.METRE.));\n");
    if (st != BOBC_OK) return st;

    uint32_t eid = 10;
    char buf[256];
    for (size_t i = sp; i < ep; ++i) {
        const bobc_mesh_t *m = scene->parts[i].mesh; if (!m || m->tri_count == 0) continue;
        uint32_t v_start = eid;
        for (uint32_t v = 0; v < m->vert_count; ++v) {
            snprintf(buf, sizeof(buf), "#%u=CARTESIAN_POINT('',(%.7g,%.7g,%.7g));\n", eid++, m->vx[v]*to_mm, m->vy[v]*to_mm, m->vz[v]*to_mm);
            if ((st = w_str(w, buf)) != BOBC_OK) return st;
        }
        uint32_t f_start = eid;
        for (uint32_t t = 0; t < m->tri_count; ++t) {
            uint32_t pl = eid++;
            snprintf(buf, sizeof(buf), "#%u=POLY_LOOP('',(#%u,#%u,#%u));\n", pl, v_start + m->i0[t], v_start + m->i1[t], v_start + m->i2[t]);
            if ((st = w_str(w, buf)) != BOBC_OK) return st;
            uint32_t fob = eid++;
            snprintf(buf, sizeof(buf), "#%u=FACE_OUTER_BOUND('',#%u,.T.);\n", fob, pl);
            if ((st = w_str(w, buf)) != BOBC_OK) return st;
            uint32_t ff = eid++;
            snprintf(buf, sizeof(buf), "#%u=FACE_SURFACE('',#%u,.T.);\n", ff, fob);
            if ((st = w_str(w, buf)) != BOBC_OK) return st;
        }
        uint32_t sh = eid++;
        snprintf(buf, sizeof(buf), "#%u=CLOSED_SHELL('%s',(", sh, scene->parts[i].name);
        if ((st = w_str(w, buf)) != BOBC_OK) return st;
        for (uint32_t t = 0; t < m->tri_count; ++t) {
            snprintf(buf, sizeof(buf), "%s#%u", t ? "," : "", f_start + t * 3u + 2u);
            if ((st = w_str(w, buf)) != BOBC_OK) return st;
        }
        snprintf(buf, sizeof(buf), "));\n#%u=FACETED_BREP('%s',#%u);\n", eid++, scene->parts[i].name, sh);
        if ((st = w_str(w, buf)) != BOBC_OK) return st;
    }
    return w_str(w, "ENDSEC;\nEND-ISO-10303-21;\n");
}

static void usd_sanitize_id(const char *src, char *dst, size_t cap) {
    if (cap < 2u) return;
    size_t o = 0u;
    if (!src || !src[0] || (src[0] >= '0' && src[0] <= '9')) dst[o++] = '_';
    for (const char *p = src ? src : ""; *p && o + 1u < cap; ++p) {
        char c = *p;
        if ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_') dst[o++] = c;
        else dst[o++] = '_';
    }
    if (o == 0u) dst[o++] = '_';
    dst[o] = '\0';
}

static void usd_append_str(bobc_buf_t *b, const char *s) {
    if (s && s[0]) bobc_buf_append(b, s, strlen(s));
}

static void usd_emit_preview_surface(bobc_buf_t *txt, const char *mat_id, const bobc_material_t *mat) {
    char buf[512];
    float r = srgb_to_lin(mat->color[0]);
    float g = srgb_to_lin(mat->color[1]);
    float b = srgb_to_lin(mat->color[2]);
    float alpha = mat->color[3];
    float opacity = alpha;
    if (mat->transmission > 0.05f) {
        double op = (double)alpha * (1.0 - 0.85 * (double)bobc_clamp(mat->transmission, 0.0, 1.0));
        opacity = (float)bobc_clamp(op, 0.08, 1.0);
    }
    snprintf(buf, sizeof(buf),
        "        def Material \"%s\"\n"
        "        {\n"
        "            token outputs:surface.connect = </World/Materials/%s/PreviewSurface.outputs:surface>\n"
        "            def Shader \"PreviewSurface\"\n"
        "            {\n"
        "                uniform token info:id = \"UsdPreviewSurface\"\n"
        "                color3f inputs:diffuseColor = (%.5g, %.5g, %.5g)\n"
        "                float inputs:metallic = %.4g\n"
        "                float inputs:roughness = %.4g\n"
        "                float inputs:ior = %.4g\n"
        "                float inputs:opacity = %.4g\n",
        mat_id, mat_id,
        (double)r, (double)g, (double)b,
        (double)bobc_clamp(mat->metallic, 0.0, 1.0),
        (double)bobc_clamp(mat->roughness, 0.02, 1.0),
        (double)(mat->ior > 1.0f ? mat->ior : 1.5f),
        (double)bobc_clamp(opacity, 0.0, 1.0));
    usd_append_str(txt, buf);
    if (mat->clearcoat > 0.01f) {
        float ccr = (mat->clearcoat_roughness >= 0.0f)
            ? (float)bobc_clamp((double)mat->clearcoat_roughness, 0.0, 1.0)
            : (float)bobc_clamp((double)mat->roughness * 0.25, 0.03, 0.25);
        snprintf(buf, sizeof(buf),
            "                float inputs:clearcoat = %.4g\n"
            "                float inputs:clearcoatRoughness = %.4g\n",
            (double)bobc_clamp(mat->clearcoat, 0.0, 1.0), (double)ccr);
        usd_append_str(txt, buf);
    }
    if (mat->emission > 0.001f) {
        double er = (double)srgb_to_lin(mat->emissive[0]) * (double)mat->emission;
        double eg = (double)srgb_to_lin(mat->emissive[1]) * (double)mat->emission;
        double eb = (double)srgb_to_lin(mat->emissive[2]) * (double)mat->emission;
        snprintf(buf, sizeof(buf),
            "                color3f inputs:emissiveColor = (%.5g, %.5g, %.5g)\n",
            er, eg, eb);
        usd_append_str(txt, buf);
    }
    usd_append_str(txt,
        "                token outputs:surface\n"
        "            }\n"
        "        }\n");
}

static void usd_indent(bobc_buf_t *txt, int depth) {
    for (int i = 0; i < depth; ++i) bobc_buf_append(txt, "    ", 4);
}

typedef struct {
    char id[80];
    char path[320];
    int32_t parent;
    double piv[3]; /* Z-up model units */
} usd_node_t;

static void usd_emit_part_rec(
    bobc_ctx_t *ctx, const bobc_scene_t *scene, const usd_node_t *nodes,
    size_t sp, size_t ep, size_t idx, double to_m, double fps,
    bobc_buf_t *txt, int depth)
{
    const bobc_scene_part_t *pt = &scene->parts[idx];
    const bobc_mesh_t *m = pt->mesh;
    const usd_node_t *nd = &nodes[idx];
    char buf[512];

    /* Compute local pivot relative to parent pivot, Z-up -> USD Y-up */
    double par_piv[3] = {0.0, 0.0, 0.0};
    if (nd->parent >= 0) {
        par_piv[0] = nodes[nd->parent].piv[0];
        par_piv[1] = nodes[nd->parent].piv[1];
        par_piv[2] = nodes[nd->parent].piv[2];
    }
    double tx = (nd->piv[0] - par_piv[0]) * to_m;
    double ty = (nd->piv[2] - par_piv[2]) * to_m;
    double tz = -(nd->piv[1] - par_piv[1]) * to_m;
    double nrot[3] = {
        m ? m->node_rot_deg[0] : 0.0,
        m ? m->node_rot_deg[1] : 0.0,
        m ? m->node_rot_deg[2] : 0.0
    };
    float q_rest[4];
    glb_euler_zup_to_quat(nrot[0], nrot[1], nrot[2], q_rest);

    /* Find animation tracks targeting this part (first clip) */
    const bobc_anim_track_t *ch_pos = NULL, *ch_rot = NULL, *ch_scl = NULL;
    if (scene->anim_track_count > 0u && scene->anim_tracks) {
        const char *clip0 = scene->anim_tracks[0].clip;
        for (size_t ci = 0; ci < scene->anim_track_count; ++ci) {
            const bobc_anim_track_t *tr = &scene->anim_tracks[ci];
            if (strcmp(tr->clip, clip0) != 0) continue;
            if (strcmp(tr->target, pt->name) == 0 && tr->count > 0u && tr->vals && tr->times) {
                if (tr->path == BOBC_ANIM_PATH_TRANSLATION) ch_pos = tr;
                else if (tr->path == BOBC_ANIM_PATH_ROTATION) ch_rot = tr;
                else if (tr->path == BOBC_ANIM_PATH_SCALE) ch_scl = tr;
            }
        }
    }

    usd_indent(txt, depth);
    snprintf(buf, sizeof(buf), "def Xform \"%s\"\n", nd->id);
    usd_append_str(txt, buf);
    usd_indent(txt, depth); usd_append_str(txt, "{\n");

    /* Emit transform ops (static + optional timeSamples) */
    bool has_t = (fabs(tx) > 1e-7 || fabs(ty) > 1e-7 || fabs(tz) > 1e-7 || ch_pos != NULL);
    bool has_r = (fabs(nrot[0]) > 1e-6 || fabs(nrot[1]) > 1e-6 || fabs(nrot[2]) > 1e-6 || ch_rot != NULL);
    bool has_s = (ch_scl != NULL);
    if (has_t) {
        usd_indent(txt, depth + 1);
        snprintf(buf, sizeof(buf), "double3 xformOp:translate = (%.7g, %.7g, %.7g)\n", tx, ty, tz);
        usd_append_str(txt, buf);
        if (ch_pos) {
            usd_indent(txt, depth + 1);
            usd_append_str(txt, "double3 xformOp:translate.timeSamples = {\n");
            for (uint32_t k = 0; k < ch_pos->count; ++k) {
                double f = (double)ch_pos->times[k] * fps;
                double kx = tx + ch_pos->vals[k*3u+0u] * to_m;
                double ky = ty + ch_pos->vals[k*3u+2u] * to_m;
                double kz = tz - ch_pos->vals[k*3u+1u] * to_m;
                usd_indent(txt, depth + 2);
                snprintf(buf, sizeof(buf), "%.4g: (%.7g, %.7g, %.7g)%s\n", f, kx, ky, kz, (k + 1u < ch_pos->count) ? "," : "");
                usd_append_str(txt, buf);
            }
            usd_indent(txt, depth + 1); usd_append_str(txt, "}\n");
        }
    }
    if (has_r) {
        usd_indent(txt, depth + 1);
        snprintf(buf, sizeof(buf), "quatf xformOp:orient = (%.6g, %.6g, %.6g, %.6g)\n",
                 (double)q_rest[3], (double)q_rest[0], (double)q_rest[1], (double)q_rest[2]);
        usd_append_str(txt, buf);
        if (ch_rot) {
            usd_indent(txt, depth + 1);
            usd_append_str(txt, "quatf xformOp:orient.timeSamples = {\n");
            for (uint32_t k = 0; k < ch_rot->count; ++k) {
                double f = (double)ch_rot->times[k] * fps;
                float qk[4];
                glb_euler_zup_to_quat(
                    nrot[0] + ch_rot->vals[k*3u+0u],
                    nrot[1] + ch_rot->vals[k*3u+1u],
                    nrot[2] + ch_rot->vals[k*3u+2u], qk);
                usd_indent(txt, depth + 2);
                snprintf(buf, sizeof(buf), "%.4g: (%.6g, %.6g, %.6g, %.6g)%s\n",
                         f, (double)qk[3], (double)qk[0], (double)qk[1], (double)qk[2],
                         (k + 1u < ch_rot->count) ? "," : "");
                usd_append_str(txt, buf);
            }
            usd_indent(txt, depth + 1); usd_append_str(txt, "}\n");
        }
    }
    if (has_s) {
        usd_indent(txt, depth + 1);
        usd_append_str(txt, "float3 xformOp:scale = (1, 1, 1)\n");
        usd_indent(txt, depth + 1);
        usd_append_str(txt, "float3 xformOp:scale.timeSamples = {\n");
        for (uint32_t k = 0; k < ch_scl->count; ++k) {
            double f = (double)ch_scl->times[k] * fps;
            usd_indent(txt, depth + 2);
            snprintf(buf, sizeof(buf), "%.4g: (%.6g, %.6g, %.6g)%s\n",
                     f, ch_scl->vals[k*3u+0u], ch_scl->vals[k*3u+2u], ch_scl->vals[k*3u+1u],
                     (k + 1u < ch_scl->count) ? "," : "");
            usd_append_str(txt, buf);
        }
        usd_indent(txt, depth + 1); usd_append_str(txt, "}\n");
    }
    if (has_t || has_r || has_s) {
        usd_indent(txt, depth + 1);
        usd_append_str(txt, "uniform token[] xformOpOrder = [");
        bool sep = false;
        if (has_t) { usd_append_str(txt, "\"xformOp:translate\""); sep = true; }
        if (has_r) { if (sep) usd_append_str(txt, ", "); usd_append_str(txt, "\"xformOp:orient\""); sep = true; }
        if (has_s) { if (sep) usd_append_str(txt, ", "); usd_append_str(txt, "\"xformOp:scale\""); }
        usd_append_str(txt, "]\n");
    }

    if (m && m->tri_count > 0u) {
        bool is_inst = (m->instance_count > 0u && m->instances != NULL);
        int md = is_inst ? (depth + 2) : (depth + 1);
        if (is_inst) {
            usd_indent(txt, depth + 1);
            snprintf(buf, sizeof(buf), "def PointInstancer \"%s_Instancer\"\n", nd->id);
            usd_append_str(txt, buf);
            usd_indent(txt, depth + 1); usd_append_str(txt, "{\n");
            usd_indent(txt, depth + 2);
            snprintf(buf, sizeof(buf), "rel prototypes = [<%s/%s_Instancer/Proto>]\n", nd->path, nd->id);
            usd_append_str(txt, buf);
            usd_indent(txt, depth + 2); usd_append_str(txt, "int[] protoIndices = [");
            for (uint32_t k = 0; k < m->instance_count; ++k) {
                snprintf(buf, sizeof(buf), "%s0", k ? "," : "");
                usd_append_str(txt, buf);
            }
            usd_append_str(txt, "]\n");
            usd_indent(txt, depth + 2); usd_append_str(txt, "point3f[] positions = [");
            for (uint32_t k = 0; k < m->instance_count; ++k) {
                snprintf(buf, sizeof(buf), "%s(%.7g,%.7g,%.7g)", k ? "," : "",
                         (double)m->instances[k].pos[0] * to_m,
                         (double)m->instances[k].pos[2] * to_m,
                         -(double)m->instances[k].pos[1] * to_m);
                usd_append_str(txt, buf);
            }
            usd_append_str(txt, "]\n");
            usd_indent(txt, depth + 2); usd_append_str(txt, "quath[] orientations = [");
            for (uint32_t k = 0; k < m->instance_count; ++k) {
                float qi[4];
                glb_euler_zup_to_quat(m->instances[k].rot_deg[0], m->instances[k].rot_deg[1], m->instances[k].rot_deg[2], qi);
                snprintf(buf, sizeof(buf), "%s(%.5g,%.5g,%.5g,%.5g)", k ? "," : "",
                         (double)qi[3], (double)qi[0], (double)qi[1], (double)qi[2]);
                usd_append_str(txt, buf);
            }
            usd_append_str(txt, "]\n");
            usd_indent(txt, depth + 2); usd_append_str(txt, "float3[] scales = [");
            for (uint32_t k = 0; k < m->instance_count; ++k) {
                snprintf(buf, sizeof(buf), "%s(%.5g,%.5g,%.5g)", k ? "," : "",
                         (double)m->instances[k].scale[0],
                         (double)m->instances[k].scale[2],
                         (double)m->instances[k].scale[1]);
                usd_append_str(txt, buf);
            }
            usd_append_str(txt, "]\n");
        }

        const char *mesh_name = is_inst ? "Proto" : "Geom";
        bool has_usd_skin = (!is_inst && m->has_skin && m->bone_idx && m->bone_weight &&
                             m->bound_rig && m->bound_rig->bone_count > 0u);
        usd_indent(txt, md);
        if (has_usd_skin) {
            snprintf(buf, sizeof(buf), "def Mesh \"%s\" (prepend apiSchemas = [\"MaterialBindingAPI\", \"SkelBindingAPI\"])\n", mesh_name);
        } else {
            snprintf(buf, sizeof(buf), "def Mesh \"%s\" (prepend apiSchemas = [\"MaterialBindingAPI\"])\n", mesh_name);
        }
        usd_append_str(txt, buf);
        usd_indent(txt, md); usd_append_str(txt, "{\n");
        usd_indent(txt, md + 1);
        snprintf(buf, sizeof(buf), "rel material:binding = </World/Materials/mat_%s>\n", nd->id);
        usd_append_str(txt, buf);
        if (has_usd_skin) {
            usd_indent(txt, md + 1);
            usd_append_str(txt, "rel skel:skeleton = </World/Scene/Rig>\n");
            usd_indent(txt, md + 1);
            snprintf(buf, sizeof(buf),
                "matrix4d primvars:skel:geomBindTransform = ( (1, 0, 0, 0), (0, 1, 0, 0), (0, 0, 1, 0), (%.7g, %.7g, %.7g, 1) )\n",
                nd->piv[0] * to_m, nd->piv[2] * to_m, -nd->piv[1] * to_m);
            usd_append_str(txt, buf);
        }
        usd_indent(txt, md + 1); usd_append_str(txt, "uniform token subdivisionScheme = \"none\"\n");

        usd_indent(txt, md + 1); usd_append_str(txt, "int[] faceVertexCounts = [");
        for (uint32_t t = 0; t < m->tri_count; ++t) {
            usd_append_str(txt, t ? ",3" : "3");
        }
        usd_append_str(txt, "]\n");

        usd_indent(txt, md + 1); usd_append_str(txt, "int[] faceVertexIndices = [");
        for (uint32_t t = 0; t < m->tri_count; ++t) {
            snprintf(buf, sizeof(buf), "%s%u,%u,%u", t ? "," : "", m->i0[t], m->i1[t], m->i2[t]);
            usd_append_str(txt, buf);
        }
        usd_append_str(txt, "]\n");

        usd_indent(txt, md + 1); usd_append_str(txt, "point3f[] points = [");
        for (uint32_t v = 0; v < m->vert_count; ++v) {
            double px = (m->vx[v] - nd->piv[0]) * to_m;
            double py = (m->vz[v] - nd->piv[2]) * to_m;
            double pz = -(m->vy[v] - nd->piv[1]) * to_m;
            snprintf(buf, sizeof(buf), "%s(%.7g,%.7g,%.7g)", v ? "," : "", px, py, pz);
            usd_append_str(txt, buf);
        }
        usd_append_str(txt, "]\n");

        /* Smooth crease-angle corner normals (faceVarying) */
        bobc_v3 *cnorm = bobc_mesh_compute_corner_normals(ctx, m, true);
        if (cnorm) {
            usd_indent(txt, md + 1);
            usd_append_str(txt, "normal3f[] normals = [");
            uint32_t ncnt = m->tri_count * 3u;
            for (uint32_t k = 0; k < ncnt; ++k) {
                snprintf(buf, sizeof(buf), "%s(%.5g,%.5g,%.5g)", k ? "," : "",
                         cnorm[k].x, cnorm[k].y, cnorm[k].z);
                usd_append_str(txt, buf);
            }
            usd_append_str(txt, "] (\n");
            usd_indent(txt, md + 2); usd_append_str(txt, "interpolation = \"faceVarying\"\n");
            usd_indent(txt, md + 1); usd_append_str(txt, ")\n");
            bobc_free(ctx, cnorm, (size_t)ncnt * sizeof(bobc_v3));
        }

        /* Baked vertex colors / crevice AO (COLOR_0 -> primvars:displayColor) */
        if (m->has_vcol && m->vc_r && m->vc_g && m->vc_b) {
            usd_indent(txt, md + 1);
            usd_append_str(txt, "color3f[] primvars:displayColor = [");
            for (uint32_t v = 0; v < m->vert_count; ++v) {
                snprintf(buf, sizeof(buf), "%s(%.4g,%.4g,%.4g)", v ? "," : "",
                         (double)m->vc_r[v], (double)m->vc_g[v], (double)m->vc_b[v]);
                usd_append_str(txt, buf);
            }
            usd_append_str(txt, "] (\n");
            usd_indent(txt, md + 2); usd_append_str(txt, "interpolation = \"vertex\"\n");
            usd_indent(txt, md + 1); usd_append_str(txt, ")\n");
        }

        /* Authored UVs (primvars:st) */
        if (m->has_uvs && m->uv_u && m->uv_v) {
            usd_indent(txt, md + 1);
            usd_append_str(txt, "texCoord2f[] primvars:st = [");
            for (uint32_t v = 0; v < m->vert_count; ++v) {
                snprintf(buf, sizeof(buf), "%s(%.5g,%.5g)", v ? "," : "",
                         (double)m->uv_u[v], (double)(1.0f - m->uv_v[v]));
                usd_append_str(txt, buf);
            }
            usd_append_str(txt, "] (\n");
            usd_indent(txt, md + 2); usd_append_str(txt, "interpolation = \"vertex\"\n");
            usd_indent(txt, md + 1); usd_append_str(txt, ")\n");
        }

        /* Skeletal skinning weights (UsdSkel: jointIndices + jointWeights, elementSize = 4) */
        if (has_usd_skin) {
            usd_indent(txt, md + 1);
            usd_append_str(txt, "int[] primvars:skel:jointIndices = [");
            for (uint32_t v = 0; v < m->vert_count; ++v) {
                const uint16_t *bi = &m->bone_idx[(size_t)v * 4u];
                snprintf(buf, sizeof(buf), "%s%u,%u,%u,%u", v ? "," : "", bi[0], bi[1], bi[2], bi[3]);
                usd_append_str(txt, buf);
            }
            usd_append_str(txt, "] (\n");
            usd_indent(txt, md + 2); usd_append_str(txt, "elementSize = 4\n");
            usd_indent(txt, md + 2); usd_append_str(txt, "interpolation = \"vertex\"\n");
            usd_indent(txt, md + 1); usd_append_str(txt, ")\n");

            usd_indent(txt, md + 1);
            usd_append_str(txt, "float[] primvars:skel:jointWeights = [");
            for (uint32_t v = 0; v < m->vert_count; ++v) {
                const float *bw = &m->bone_weight[(size_t)v * 4u];
                snprintf(buf, sizeof(buf), "%s%.5g,%.5g,%.5g,%.5g", v ? "," : "",
                         (double)bw[0], (double)bw[1], (double)bw[2], (double)bw[3]);
                usd_append_str(txt, buf);
            }
            usd_append_str(txt, "] (\n");
            usd_indent(txt, md + 2); usd_append_str(txt, "elementSize = 4\n");
            usd_indent(txt, md + 2); usd_append_str(txt, "interpolation = \"vertex\"\n");
            usd_indent(txt, md + 1); usd_append_str(txt, ")\n");
        }

        usd_indent(txt, md); usd_append_str(txt, "}\n");
        if (is_inst) {
            usd_indent(txt, depth + 1); usd_append_str(txt, "}\n");
        }
    }

    /* Recurse into direct child parts */
    for (size_t ci = sp; ci < ep; ++ci) {
        if (nodes[ci].parent == (int32_t)idx) {
            usd_emit_part_rec(ctx, scene, nodes, sp, ep, ci, to_m, fps, txt, depth + 1);
        }
    }

    usd_indent(txt, depth); usd_append_str(txt, "}\n");
}

static void usd_append_escaped(bobc_buf_t *txt, const char *s) {
    usd_append_str(txt, "\"");
    if (s) {
        for (const char *p = s; *p; ++p) {
            if (*p == '"' || *p == '\\') {
                char esc[2] = { '\\', *p };
                bobc_buf_append(txt, esc, 2);
            } else if (*p == '\n') {
                bobc_buf_append(txt, "\\n", 2);
            } else if (*p == '\r') {
                bobc_buf_append(txt, "\\r", 2);
            } else {
                bobc_buf_append(txt, p, 1);
            }
        }
    }
    usd_append_str(txt, "\"");
}

static void usd_joint_path(const bobc_rig_t *rig, uint32_t bi, char *out, size_t out_cap) {
    int32_t chain[32];
    int clen = 0;
    int32_t cur = (int32_t)bi;
    while (cur >= 0 && (uint32_t)cur < rig->bone_count && clen < 32) {
        bool cyc = false;
        for (int k = 0; k < clen; ++k) if (chain[k] == cur) { cyc = true; break; }
        if (cyc) break;
        chain[clen++] = cur;
        cur = rig->bones[cur].parent;
    }
    out[0] = '\0';
    for (int k = clen - 1; k >= 0; --k) {
        char jid[64];
        usd_sanitize_id(rig->bones[chain[k]].name, jid, sizeof(jid));
        size_t len = strlen(out);
        snprintf(out + len, out_cap - len, "%s%s", len ? "/" : "", jid);
    }
}

static void usd_emit_skeleton(const bobc_scene_t *scene, const bobc_rig_t *rig, double to_m, double fps, bobc_buf_t *txt) {
    char buf[512];
    uint32_t bc = rig->bone_count;
    if (bc == 0u) return;

    /* Check if any bone in rig has animation tracks in clip 0 */
    const char *clip0 = (scene->anim_track_count > 0u && scene->anim_tracks) ? scene->anim_tracks[0].clip : NULL;
    const bobc_anim_track_t *bpos[BOBC_MAX_BONES];
    const bobc_anim_track_t *brot[BOBC_MAX_BONES];
    memset(bpos, 0, sizeof(bpos));
    memset(brot, 0, sizeof(brot));
    bool has_bone_anim = false;
    float key_times[64];
    uint32_t n_kt = 0u;
    if (clip0) {
        for (size_t ci = 0; ci < scene->anim_track_count; ++ci) {
            const bobc_anim_track_t *tr = &scene->anim_tracks[ci];
            if (strcmp(tr->clip, clip0) != 0 || !tr->times || !tr->vals || tr->count == 0u) continue;
            for (uint32_t bi = 0; bi < bc && bi < BOBC_MAX_BONES; ++bi) {
                if (strcmp(rig->bones[bi].name, tr->target) == 0) {
                    if (tr->path == BOBC_ANIM_PATH_TRANSLATION) { bpos[bi] = tr; has_bone_anim = true; }
                    else if (tr->path == BOBC_ANIM_PATH_ROTATION) { brot[bi] = tr; has_bone_anim = true; }
                    for (uint32_t k = 0; k < tr->count; ++k) {
                        bool dup = false;
                        for (uint32_t u = 0; u < n_kt; ++u) {
                            if (fabs((double)key_times[u] - (double)tr->times[k]) < 1e-4) { dup = true; break; }
                        }
                        if (!dup && n_kt < 64u) key_times[n_kt++] = tr->times[k];
                    }
                    break;
                }
            }
        }
        /* Insertion-sort key_times ascending */
        for (uint32_t i = 1; i < n_kt; ++i) {
            float kv = key_times[i];
            uint32_t j = i;
            while (j > 0 && key_times[j - 1u] > kv) { key_times[j] = key_times[j - 1u]; j--; }
            key_times[j] = kv;
        }
    }

    if (has_bone_anim && n_kt > 0u) {
        usd_append_str(txt, "        def Skeleton \"Rig\" (prepend apiSchemas = [\"SkelBindingAPI\"])\n        {\n");
        usd_append_str(txt, "            rel skel:animationSource = </World/Scene/Rig/Anim>\n");
    } else {
        usd_append_str(txt, "        def Skeleton \"Rig\"\n        {\n");
    }

    usd_append_str(txt, "            uniform token[] joints = [");
    for (uint32_t bi = 0; bi < bc; ++bi) {
        char jp[256];
        usd_joint_path(rig, bi, jp, sizeof(jp));
        snprintf(buf, sizeof(buf), "%s\"%s\"", bi ? ", " : "", jp);
        usd_append_str(txt, buf);
    }
    usd_append_str(txt, "]\n");

    usd_append_str(txt, "            uniform matrix4d[] bindTransforms = [");
    for (uint32_t bi = 0; bi < bc; ++bi) {
        const bobc_bone_t *bn = &rig->bones[bi];
        snprintf(buf, sizeof(buf), "%s( (1,0,0,0), (0,1,0,0), (0,0,1,0), (%.7g,%.7g,%.7g,1) )",
                 bi ? ", " : "", bn->head[0] * to_m, bn->head[2] * to_m, -bn->head[1] * to_m);
        usd_append_str(txt, buf);
    }
    usd_append_str(txt, "]\n");

    usd_append_str(txt, "            uniform matrix4d[] restTransforms = [");
    for (uint32_t bi = 0; bi < bc; ++bi) {
        const bobc_bone_t *bn = &rig->bones[bi];
        double phx = (bn->parent >= 0 && (uint32_t)bn->parent < bc) ? rig->bones[bn->parent].head[0] : 0.0;
        double phy = (bn->parent >= 0 && (uint32_t)bn->parent < bc) ? rig->bones[bn->parent].head[1] : 0.0;
        double phz = (bn->parent >= 0 && (uint32_t)bn->parent < bc) ? rig->bones[bn->parent].head[2] : 0.0;
        snprintf(buf, sizeof(buf), "%s( (1,0,0,0), (0,1,0,0), (0,0,1,0), (%.7g,%.7g,%.7g,1) )",
                 bi ? ", " : "", (bn->head[0] - phx) * to_m, (bn->head[2] - phz) * to_m, -(bn->head[1] - phy) * to_m);
        usd_append_str(txt, buf);
    }
    usd_append_str(txt, "]\n");

    if (has_bone_anim && n_kt > 0u) {
        usd_append_str(txt, "\n            def SkelAnimation \"Anim\"\n            {\n");
        usd_append_str(txt, "                uniform token[] joints = [");
        for (uint32_t bi = 0; bi < bc; ++bi) {
            char jp[256];
            usd_joint_path(rig, bi, jp, sizeof(jp));
            snprintf(buf, sizeof(buf), "%s\"%s\"", bi ? ", " : "", jp);
            usd_append_str(txt, buf);
        }
        usd_append_str(txt, "]\n");

        usd_append_str(txt, "                float3[] translations.timeSamples = {\n");
        for (uint32_t ti = 0; ti < n_kt; ++ti) {
            double t = (double)key_times[ti];
            snprintf(buf, sizeof(buf), "                    %.4g: [", t * fps);
            usd_append_str(txt, buf);
            for (uint32_t bi = 0; bi < bc; ++bi) {
                const bobc_bone_t *bn = &rig->bones[bi];
                double phx = (bn->parent >= 0 && (uint32_t)bn->parent < bc) ? rig->bones[bn->parent].head[0] : 0.0;
                double phy = (bn->parent >= 0 && (uint32_t)bn->parent < bc) ? rig->bones[bn->parent].head[1] : 0.0;
                double phz = (bn->parent >= 0 && (uint32_t)bn->parent < bc) ? rig->bones[bn->parent].head[2] : 0.0;
                double lx = (bn->head[0] - phx) * to_m;
                double ly = (bn->head[2] - phz) * to_m;
                double lz = -(bn->head[1] - phy) * to_m;
                if (bpos[bi]) {
                    const bobc_anim_track_t *tr = bpos[bi];
                    uint32_t k0 = 0u;
                    while (k0 + 1u < tr->count && (double)tr->times[k0 + 1u] <= t + 1e-5) k0++;
                    double dx = tr->vals[k0 * 3u + 0u], dy = tr->vals[k0 * 3u + 1u], dz = tr->vals[k0 * 3u + 2u];
                    if (k0 + 1u < tr->count && t > (double)tr->times[k0] + 1e-6) {
                        double span = (double)tr->times[k0 + 1u] - (double)tr->times[k0];
                        double u = (span > 1e-7) ? bobc_clamp((t - (double)tr->times[k0]) / span, 0.0, 1.0) : 0.0;
                        dx += (tr->vals[(k0 + 1u) * 3u + 0u] - dx) * u;
                        dy += (tr->vals[(k0 + 1u) * 3u + 1u] - dy) * u;
                        dz += (tr->vals[(k0 + 1u) * 3u + 2u] - dz) * u;
                    }
                    lx += dx * to_m; ly += dz * to_m; lz -= dy * to_m;
                }
                snprintf(buf, sizeof(buf), "%s(%.6g,%.6g,%.6g)", bi ? "," : "", lx, ly, lz);
                usd_append_str(txt, buf);
            }
            snprintf(buf, sizeof(buf), "]%s\n", (ti + 1u < n_kt) ? "," : "");
            usd_append_str(txt, buf);
        }
        usd_append_str(txt, "                }\n");

        usd_append_str(txt, "                quatf[] rotations.timeSamples = {\n");
        for (uint32_t ti = 0; ti < n_kt; ++ti) {
            double t = (double)key_times[ti];
            snprintf(buf, sizeof(buf), "                    %.4g: [", t * fps);
            usd_append_str(txt, buf);
            for (uint32_t bi = 0; bi < bc; ++bi) {
                double rx = 0.0, ry = 0.0, rz = 0.0;
                if (brot[bi]) {
                    const bobc_anim_track_t *tr = brot[bi];
                    uint32_t k0 = 0u;
                    while (k0 + 1u < tr->count && (double)tr->times[k0 + 1u] <= t + 1e-5) k0++;
                    rx = tr->vals[k0 * 3u + 0u]; ry = tr->vals[k0 * 3u + 1u]; rz = tr->vals[k0 * 3u + 2u];
                    if (k0 + 1u < tr->count && t > (double)tr->times[k0] + 1e-6) {
                        double span = (double)tr->times[k0 + 1u] - (double)tr->times[k0];
                        double u = (span > 1e-7) ? bobc_clamp((t - (double)tr->times[k0]) / span, 0.0, 1.0) : 0.0;
                        rx += (tr->vals[(k0 + 1u) * 3u + 0u] - rx) * u;
                        ry += (tr->vals[(k0 + 1u) * 3u + 1u] - ry) * u;
                        rz += (tr->vals[(k0 + 1u) * 3u + 2u] - rz) * u;
                    }
                }
                float q[4];
                glb_euler_zup_to_quat(rx, ry, rz, q);
                snprintf(buf, sizeof(buf), "%s(%.6g,%.6g,%.6g,%.6g)", bi ? "," : "",
                         (double)q[3], (double)q[0], (double)q[1], (double)q[2]);
                usd_append_str(txt, buf);
            }
            snprintf(buf, sizeof(buf), "]%s\n", (ti + 1u < n_kt) ? "," : "");
            usd_append_str(txt, buf);
        }
        usd_append_str(txt, "                }\n");

        usd_append_str(txt, "                half3[] scales.timeSamples = {\n");
        for (uint32_t ti = 0; ti < n_kt; ++ti) {
            snprintf(buf, sizeof(buf), "                    %.4g: [", (double)key_times[ti] * fps);
            usd_append_str(txt, buf);
            for (uint32_t bi = 0; bi < bc; ++bi) {
                usd_append_str(txt, bi ? ",(1,1,1)" : "(1,1,1)");
            }
            snprintf(buf, sizeof(buf), "]%s\n", (ti + 1u < n_kt) ? "," : "");
            usd_append_str(txt, buf);
        }
        usd_append_str(txt, "                }\n");
        usd_append_str(txt, "            }\n");
    }
    usd_append_str(txt, "        }\n");
}

static bobc_status_t export_usda(bobc_ctx_t *ctx, const bobc_scene_t *scene, const bobc_export_opts_t *opts, bobc_writer_t *w, bool as_usdz) {
    size_t sp = 0, ep = 0; get_part_range(scene, opts, &sp, &ep);
    double to_m = bobc_unit_to_meters(opts->has_unit_override ? opts->unit_override : scene->unit);
    bobc_buf_t txt;
    if (!bobc_buf_init(&txt, ctx, 8192)) return BOBC_ERR_OOM;

    /* Prepare hierarchy metadata for all parts in range */
    size_t nparts = scene->part_count;
    usd_node_t *nodes = (nparts > 0u) ? (usd_node_t *)bobc_alloc(ctx, nparts * sizeof(usd_node_t)) : NULL;
    if (nparts > 0u && !nodes) { bobc_buf_free(&txt); return BOBC_ERR_OOM; }
    if (nodes) memset(nodes, 0, nparts * sizeof(usd_node_t));

    const bobc_rig_t *usd_skin_rig = NULL;
    for (size_t i = sp; i < ep; ++i) {
        usd_sanitize_id(scene->parts[i].name, nodes[i].id, sizeof(nodes[i].id));
        nodes[i].parent = -1;
        bobc_mesh_t *m = scene->parts[i].mesh;
        if (m) {
            if (!usd_skin_rig && m->has_skin && m->bone_idx && m->bone_weight &&
                m->bound_rig && m->bound_rig->bone_count > 0u) {
                usd_skin_rig = m->bound_rig;
            }
            if (m->has_custom_pivot) {
                nodes[i].piv[0] = m->custom_pivot[0];
                nodes[i].piv[1] = m->custom_pivot[1];
                nodes[i].piv[2] = m->custom_pivot[2];
            } else if (m->pivot_mode == BOBC_PIVOT_CENTER || m->pivot_mode == BOBC_PIVOT_BASE) {
                bobc_mesh_update_bbox(m);
                nodes[i].piv[0] = 0.5 * (m->bbox_min[0] + m->bbox_max[0]);
                nodes[i].piv[1] = 0.5 * (m->bbox_min[1] + m->bbox_max[1]);
                nodes[i].piv[2] = (m->pivot_mode == BOBC_PIVOT_BASE) ? m->bbox_min[2] : (0.5 * (m->bbox_min[2] + m->bbox_max[2]));
            }
        }
    }
    for (size_t i = sp; i < ep; ++i) {
        const bobc_mesh_t *m = scene->parts[i].mesh;
        if (m && m->node_parent[0]) {
            for (size_t j = sp; j < ep; ++j) {
                if (j != i && strcmp(scene->parts[j].name, m->node_parent) == 0) {
                    nodes[i].parent = (int32_t)j;
                    break;
                }
            }
        }
    }
    /* Compute full USD prim paths (/World/Scene/...) with cycle guard */
    for (size_t i = sp; i < ep; ++i) {
        int32_t chain[32];
        int clen = 0;
        int32_t cur = (int32_t)i;
        while (cur >= 0 && clen < 32) {
            bool cyc = false;
            for (int k = 0; k < clen; ++k) if (chain[k] == cur) { cyc = true; break; }
            if (cyc) break;
            chain[clen++] = cur;
            cur = nodes[cur].parent;
        }
        char pbuf[320] = "/World/Scene";
        for (int k = clen - 1; k >= 0; --k) {
            size_t len = strlen(pbuf);
            snprintf(pbuf + len, sizeof(pbuf) - len, "/%s", nodes[chain[k]].id);
        }
        snprintf(nodes[i].path, sizeof(nodes[i].path), "%s", pbuf);
    }

    /* Collect unique material variant names (KHR_materials_variants -> OpenUSD variantSet "livery") */
    char var_names[BOBC_MAX_MAT_VARIANTS][64];
    uint32_t nvars = 0u;
    for (size_t i = sp; i < ep; ++i) {
        const bobc_mesh_t *m = scene->parts[i].mesh;
        if (!m || !m->mat_variants) continue;
        for (uint32_t vi = 0; vi < m->mat_variant_count; ++vi) {
            bool dup = false;
            for (uint32_t k = 0; k < nvars; ++k) {
                if (strcmp(var_names[k], m->mat_variants[vi].name) == 0) { dup = true; break; }
            }
            if (!dup && nvars < BOBC_MAX_MAT_VARIANTS) {
                snprintf(var_names[nvars++], 64, "%s", m->mat_variants[vi].name);
            }
        }
    }

    /* Animation time range from first clip in anim_tracks */
    double fps = 30.0;
    double max_t = 0.0;
    if (scene->anim_track_count > 0u && scene->anim_tracks) {
        const char *clip0 = scene->anim_tracks[0].clip;
        for (size_t ci = 0; ci < scene->anim_track_count; ++ci) {
            const bobc_anim_track_t *tr = &scene->anim_tracks[ci];
            if (strcmp(tr->clip, clip0) != 0 || !tr->times) continue;
            for (uint32_t k = 0; k < tr->count; ++k) {
                if ((double)tr->times[k] > max_t) max_t = (double)tr->times[k];
            }
        }
    }

    char buf[512];
    usd_append_str(&txt, "#usda 1.0\n(\n    defaultPrim = \"World\"\n    metersPerUnit = 1\n    upAxis = \"Y\"\n");
    if (scene->has_meta) {
        const char *doc_str = scene->meta.description[0] ? scene->meta.description : scene->meta.title;
        if (doc_str && doc_str[0]) {
            usd_append_str(&txt, "    doc = ");
            usd_append_escaped(&txt, doc_str);
            usd_append_str(&txt, "\n");
        }
        usd_append_str(&txt, "    customLayerData = {\n");
        if (scene->meta.title[0]) {
            usd_append_str(&txt, "        string title = "); usd_append_escaped(&txt, scene->meta.title); usd_append_str(&txt, "\n");
        }
        if (scene->meta.creator[0]) {
            usd_append_str(&txt, "        string creator = "); usd_append_escaped(&txt, scene->meta.creator); usd_append_str(&txt, "\n");
        }
        if (scene->meta.copyright[0]) {
            usd_append_str(&txt, "        string copyright = "); usd_append_escaped(&txt, scene->meta.copyright); usd_append_str(&txt, "\n");
        }
        if (scene->meta.license[0]) {
            usd_append_str(&txt, "        string license = "); usd_append_escaped(&txt, scene->meta.license); usd_append_str(&txt, "\n");
        }
        usd_append_str(&txt, "    }\n");
    }
    if (max_t > 1e-4) {
        snprintf(buf, sizeof(buf),
            "    startTimeCode = 0\n"
            "    endTimeCode = %.4g\n"
            "    timeCodesPerSecond = %.4g\n",
            max_t * fps, fps);
        usd_append_str(&txt, buf);
    }
    usd_append_str(&txt, ")\n\n");

    if (nvars > 0u) {
        usd_append_str(&txt,
            "def Xform \"World\" (\n"
            "    variants = {\n"
            "        string livery = \"Default\"\n"
            "    }\n"
            "    prepend variantSets = \"livery\"\n"
            ")\n{\n");
    } else {
        usd_append_str(&txt, "def Xform \"World\"\n{\n");
    }

    /* 1. UsdShade Materials Scope (base materials + all variant override materials) */
    usd_append_str(&txt, "    def Scope \"Materials\"\n    {\n");
    for (size_t i = sp; i < ep; ++i) {
        const bobc_mesh_t *m = scene->parts[i].mesh;
        if (!m || m->tri_count == 0u) continue;
        char mid[96];
        snprintf(mid, sizeof(mid), "mat_%s", nodes[i].id);
        usd_emit_preview_surface(&txt, mid, &m->mat);
        if (m->mat_variants) {
            for (uint32_t vi = 0; vi < m->mat_variant_count; ++vi) {
                char vmid[112];
                snprintf(vmid, sizeof(vmid), "mat_%s_v%u", nodes[i].id, vi);
                usd_emit_preview_surface(&txt, vmid, &m->mat_variants[vi].mat);
            }
        }
    }
    usd_append_str(&txt, "    }\n\n");

    /* 2. Hierarchical Scene Geometry (promoted to UsdSkel SkelRoot when rigged) */
    if (usd_skin_rig) {
        usd_append_str(&txt, "    def SkelRoot \"Scene\"\n    {\n");
        usd_emit_skeleton(scene, usd_skin_rig, to_m, fps, &txt);
    } else {
        usd_append_str(&txt, "    def Xform \"Scene\"\n    {\n");
    }
    for (size_t i = sp; i < ep; ++i) {
        if (nodes[i].parent < 0) {
            usd_emit_part_rec(ctx, scene, nodes, sp, ep, i, to_m, fps, &txt, 2);
        }
    }
    usd_append_str(&txt, "    }\n");

    /* 3. Named Cameras (UsdGeom.Camera) */
    size_t ncam = scene->extra_camera_count > 0u ? scene->extra_camera_count : (scene->camera.valid ? 1u : 0u);
    if (ncam > 0u) {
        usd_append_str(&txt, "\n    def Scope \"Cameras\"\n    {\n");
        for (size_t ci = 0; ci < ncam; ++ci) {
            const bobc_camera_t *cam = (scene->extra_camera_count > 0u) ? &scene->extra_cameras[ci].cam : &scene->camera;
            const char *cname_raw = (scene->extra_camera_count > 0u && scene->extra_cameras[ci].name[0])
                ? scene->extra_cameras[ci].name : "studio_camera";
            char cid[80];
            usd_sanitize_id(cname_raw, cid, sizeof(cid));
            /* Look-at basis in USD Y-up metres */
            bobc_v3 eye = v3(cam->eye[0] * to_m, cam->eye[2] * to_m, -cam->eye[1] * to_m);
            bobc_v3 tgt = v3(cam->look[0] * to_m, cam->look[2] * to_m, -cam->look[1] * to_m);
            bobc_v3 fwd = v3_norm(v3_sub(tgt, eye));
            if (v3_len2(fwd) < 1e-12) fwd = v3(0, 0, -1);
            bobc_v3 zax = v3_neg(fwd);
            bobc_v3 wup = (fabs(zax.y) > 0.99) ? v3(0, 0, -1) : v3(0, 1, 0);
            bobc_v3 xax = v3_norm(v3_cross(wup, zax));
            bobc_v3 yax = v3_cross(zax, xax);
            double fov_rad = bobc_deg2rad(cam->fov_deg > 1.0 ? cam->fov_deg : 40.0);
            double tfov = sin(fov_rad * 0.5) / (cos(fov_rad * 0.5) + 1e-12);
            double focal_mm = 12.0 / (tfov + 1e-9); /* 24mm vertical aperture -> exact vertical FOV */
            snprintf(buf, sizeof(buf),
                "        def Camera \"%s\"\n"
                "        {\n"
                "            float2 clippingRange = (0.01, 1000)\n"
                "            float focalLength = %.5g\n"
                "            float horizontalAperture = 36\n"
                "            float verticalAperture = 24\n"
                "            token projection = \"%s\"\n"
                "            matrix4d xformOp:transform = ( (%.6g, %.6g, %.6g, 0), (%.6g, %.6g, %.6g, 0), (%.6g, %.6g, %.6g, 0), (%.6g, %.6g, %.6g, 1) )\n"
                "            uniform token[] xformOpOrder = [\"xformOp:transform\"]\n"
                "        }\n",
                cid, focal_mm, cam->ortho ? "orthographic" : "perspective",
                xax.x, xax.y, xax.z,
                yax.x, yax.y, yax.z,
                zax.x, zax.y, zax.z,
                eye.x, eye.y, eye.z);
            usd_append_str(&txt, buf);
        }
        usd_append_str(&txt, "    }\n");
    }

    /* 4. Lights (UsdLux) */
    if (scene->light_count > 0u) {
        usd_append_str(&txt, "\n    def Scope \"Lights\"\n    {\n");
        for (size_t li = 0; li < scene->light_count; ++li) {
            const bobc_light_t *lt = &scene->lights[li];
            const char *ltype = (lt->kind == BOBC_LIGHT_SUN) ? "DistantLight" :
                                ((lt->kind == BOBC_LIGHT_AREA) ? "RectLight" : "SphereLight");
            snprintf(buf, sizeof(buf),
                "        def %s \"light_%zu\"\n"
                "        {\n"
                "            color3f inputs:color = (%.4g, %.4g, %.4g)\n"
                "            float inputs:intensity = %.5g\n"
                "            double3 xformOp:translate = (%.6g, %.6g, %.6g)\n"
                "            uniform token[] xformOpOrder = [\"xformOp:translate\"]\n"
                "        }\n",
                ltype, li,
                (double)lt->color[0], (double)lt->color[1], (double)lt->color[2],
                lt->power,
                lt->at[0] * to_m, lt->at[2] * to_m, -lt->at[1] * to_m);
            usd_append_str(&txt, buf);
        }
        usd_append_str(&txt, "    }\n");
    }

    /* 5. OpenUSD variantSet "livery" switching material bindings natively */
    if (nvars > 0u) {
        usd_append_str(&txt, "\n    variantSet \"livery\" = {\n");
        usd_append_str(&txt, "        \"Default\" {\n        }\n");
        for (uint32_t vi = 0; vi < nvars; ++vi) {
            snprintf(buf, sizeof(buf), "        \"%s\" {\n", var_names[vi]);
            usd_append_str(&txt, buf);
            for (size_t i = sp; i < ep; ++i) {
                const bobc_mesh_t *m = scene->parts[i].mesh;
                if (!m || m->tri_count == 0u || !m->mat_variants) continue;
                for (uint32_t k = 0; k < m->mat_variant_count; ++k) {
                    if (strcmp(m->mat_variants[k].name, var_names[vi]) == 0) {
                        bool is_inst = (m->instance_count > 0u && m->instances != NULL);
                        /* Emit nested over block along /Scene/<path> */
                        const char *rel = nodes[i].path + 7; /* skip "/World/" */
                        usd_append_str(&txt, "            over \"Scene\" {\n");
                        /* Walk segments after Scene/ */
                        const char *seg = rel + 6; /* skip "Scene/" */
                        int ovd = 0;
                        while (*seg) {
                            const char *sl = strchr(seg, '/');
                            size_t slen = sl ? (size_t)(sl - seg) : strlen(seg);
                            char sname[80];
                            if (slen >= sizeof(sname)) slen = sizeof(sname) - 1u;
                            memcpy(sname, seg, slen); sname[slen] = '\0';
                            usd_indent(&txt, 4 + ovd);
                            snprintf(buf, sizeof(buf), "over \"%s\" {\n", sname);
                            usd_append_str(&txt, buf);
                            ovd++;
                            if (!sl) break;
                            seg = sl + 1;
                        }
                        if (is_inst) {
                            usd_indent(&txt, 4 + ovd);
                            snprintf(buf, sizeof(buf), "over \"%s_Instancer\" {\n", nodes[i].id);
                            usd_append_str(&txt, buf);
                            ovd++;
                        }
                        usd_indent(&txt, 4 + ovd);
                        snprintf(buf, sizeof(buf), "over \"%s\" {\n", is_inst ? "Proto" : "Geom");
                        usd_append_str(&txt, buf);
                        usd_indent(&txt, 5 + ovd);
                        snprintf(buf, sizeof(buf), "rel material:binding = </World/Materials/mat_%s_v%u>\n", nodes[i].id, k);
                        usd_append_str(&txt, buf);
                        usd_indent(&txt, 4 + ovd); usd_append_str(&txt, "}\n");
                        while (ovd > 0) {
                            ovd--;
                            usd_indent(&txt, 4 + ovd); usd_append_str(&txt, "}\n");
                        }
                        usd_append_str(&txt, "            }\n");
                        break;
                    }
                }
            }
            usd_append_str(&txt, "        }\n");
        }
        usd_append_str(&txt, "    }\n");
    }

    usd_append_str(&txt, "}\n");
    if (nodes) bobc_free(ctx, nodes, nparts * sizeof(usd_node_t));

    bobc_status_t st;
    if (as_usdz) {
        zip_entry_t ent = { "scene.usda", txt.data, txt.len, 0, 0 };
        st = write_stored_zip_ex(w, &ent, 1, true);
    } else {
        st = bobc_writer_write_all(w, txt.data, txt.len);
    }
    bobc_buf_free(&txt);
    return st;
}

static bobc_status_t export_xml_mesh_fmt(const bobc_scene_t *scene, const bobc_export_opts_t *opts, bobc_writer_t *w, bobc_format_t fmt) {
    size_t sp = 0, ep = 0; get_part_range(scene, opts, &sp, &ep);
    double to_mm = bobc_unit_to_meters(opts->has_unit_override ? opts->unit_override : scene->unit) * 1000.0;
    double to_m  = to_mm * 0.001;
    char buf[256];
    bobc_status_t st;

    if (fmt == BOBC_FMT_AMF) {
        if ((st = w_str(w, "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n<amf unit=\"millimeter\">\n")) != BOBC_OK) return st;
        for (size_t i = sp; i < ep; ++i) {
            const bobc_mesh_t *m = scene->parts[i].mesh; if (!m) continue;
            snprintf(buf, sizeof(buf), " <object id=\"%zu\"><mesh><vertices>\n", i);
            if ((st = w_str(w, buf)) != BOBC_OK) return st;
            for (uint32_t v = 0; v < m->vert_count; ++v) {
                snprintf(buf, sizeof(buf), "  <vertex><coordinates><x>%.7g</x><y>%.7g</y><z>%.7g</z></coordinates></vertex>\n", m->vx[v]*to_mm, m->vy[v]*to_mm, m->vz[v]*to_mm);
                if ((st = w_str(w, buf)) != BOBC_OK) return st;
            }
            if ((st = w_str(w, " </vertices><volume>\n")) != BOBC_OK) return st;
            for (uint32_t t = 0; t < m->tri_count; ++t) {
                snprintf(buf, sizeof(buf), "  <triangle><v1>%u</v1><v2>%u</v2><v3>%u</v3></triangle>\n", m->i0[t], m->i1[t], m->i2[t]);
                if ((st = w_str(w, buf)) != BOBC_OK) return st;
            }
            if ((st = w_str(w, " </volume></mesh></object>\n")) != BOBC_OK) return st;
        }
        return w_str(w, "</amf>\n");
    }

    if (fmt == BOBC_FMT_X3D) {
        if ((st = w_str(w, "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n<X3D profile=\"Interchange\" version=\"3.3\"><Scene>\n")) != BOBC_OK) return st;
        for (size_t i = sp; i < ep; ++i) {
            const bobc_mesh_t *m = scene->parts[i].mesh; if (!m) continue;
            if ((st = w_str(w, " <Shape><IndexedFaceSet coordIndex=\"")) != BOBC_OK) return st;
            for (uint32_t t = 0; t < m->tri_count; ++t) {
                snprintf(buf, sizeof(buf), "%u %u %u -1 ", m->i0[t], m->i1[t], m->i2[t]);
                if ((st = w_str(w, buf)) != BOBC_OK) return st;
            }
            if ((st = w_str(w, "\"><Coordinate point=\"")) != BOBC_OK) return st;
            for (uint32_t v = 0; v < m->vert_count; ++v) {
                snprintf(buf, sizeof(buf), "%.7g %.7g %.7g ", m->vx[v]*to_m, m->vz[v]*to_m, -m->vy[v]*to_m);
                if ((st = w_str(w, buf)) != BOBC_OK) return st;
            }
            if ((st = w_str(w, "\"/></IndexedFaceSet></Shape>\n")) != BOBC_OK) return st;
        }
        return w_str(w, "</Scene></X3D>\n");
    }

    if (fmt == BOBC_FMT_WRL) {
        if ((st = w_str(w, "#VRML V2.0 utf8\n")) != BOBC_OK) return st;
        for (size_t i = sp; i < ep; ++i) {
            const bobc_mesh_t *m = scene->parts[i].mesh; if (!m) continue;
            if ((st = w_str(w, "Shape { geometry IndexedFaceSet { coord Coordinate { point [\n")) != BOBC_OK) return st;
            for (uint32_t v = 0; v < m->vert_count; ++v) {
                snprintf(buf, sizeof(buf), " %.7g %.7g %.7g,\n", m->vx[v]*to_m, m->vz[v]*to_m, -m->vy[v]*to_m);
                if ((st = w_str(w, buf)) != BOBC_OK) return st;
            }
            if ((st = w_str(w, "] } coordIndex [\n")) != BOBC_OK) return st;
            for (uint32_t t = 0; t < m->tri_count; ++t) {
                snprintf(buf, sizeof(buf), " %u %u %u -1,\n", m->i0[t], m->i1[t], m->i2[t]);
                if ((st = w_str(w, buf)) != BOBC_OK) return st;
            }
            if ((st = w_str(w, "] } }\n")) != BOBC_OK) return st;
        }
        return BOBC_OK;
    }

    /* Collada DAE */
    if ((st = w_str(w, "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n<COLLADA xmlns=\"http://www.collada.org/2005/11/COLLADASchema\" version=\"1.4.1\">\n<asset><up_axis>Y_UP</up_axis></asset>\n<library_geometries>\n")) != BOBC_OK) return st;
    for (size_t i = sp; i < ep; ++i) {
        const bobc_mesh_t *m = scene->parts[i].mesh; if (!m) continue;
        snprintf(buf, sizeof(buf), " <geometry id=\"%s\"><mesh><source id=\"%s-pos\"><float_array id=\"%s-arr\" count=\"%u\">",
                 scene->parts[i].name, scene->parts[i].name, scene->parts[i].name, m->vert_count * 3u);
        if ((st = w_str(w, buf)) != BOBC_OK) return st;
        for (uint32_t v = 0; v < m->vert_count; ++v) {
            snprintf(buf, sizeof(buf), "%.7g %.7g %.7g ", m->vx[v]*to_m, m->vz[v]*to_m, -m->vy[v]*to_m);
            if ((st = w_str(w, buf)) != BOBC_OK) return st;
        }
        snprintf(buf, sizeof(buf), "</float_array></source><triangles count=\"%u\"><p>", m->tri_count);
        if ((st = w_str(w, buf)) != BOBC_OK) return st;
        for (uint32_t t = 0; t < m->tri_count; ++t) {
            snprintf(buf, sizeof(buf), "%u %u %u ", m->i0[t], m->i1[t], m->i2[t]);
            if ((st = w_str(w, buf)) != BOBC_OK) return st;
        }
        if ((st = w_str(w, "</p></triangles></mesh></geometry>\n")) != BOBC_OK) return st;
    }
    return w_str(w, "</library_geometries>\n</COLLADA>\n");
}

/* Autodesk FBX 7.4.0 ASCII Exporter (Unity, Unreal Engine 5, Blender, Maya, Godot ready) */
static bobc_status_t export_fbx(const bobc_scene_t *scene, const bobc_export_opts_t *opts, bobc_writer_t *w) {
    size_t sp = 0, ep = 0; get_part_range(scene, opts, &sp, &ep);
    double to_cm = bobc_unit_to_meters(opts->has_unit_override ? opts->unit_override : scene->unit) * 100.0;
    size_t nparts = 0;
    for (size_t i = sp; i < ep; ++i) {
        if (scene->parts[i].mesh && scene->parts[i].mesh->tri_count > 0) nparts++;
    }

    char buf[1024];
    bobc_status_t st;
    if ((st = w_str(w,
        "; FBX 7.4.0 project file\n"
        "; Exported by Bob-C (Zero-Dependency ISO C23 + Freestanding WASM Engine)\n"
        "FBXHeaderExtension:  {\n"
        "\tFBXHeaderVersion: 1003\n"
        "\tFBXVersion: 7400\n"
        "\tCreator: \"Bob-C Procedural 3D Engine\"\n"
        "}\n"
        "GlobalSettings:  {\n"
        "\tVersion: 1000\n"
        "\tProperties70:  {\n"
        "\t\tP: \"UpAxis\", \"int\", \"Integer\", \"\",1\n"
        "\t\tP: \"UpAxisSign\", \"int\", \"Integer\", \"\",1\n"
        "\t\tP: \"FrontAxis\", \"int\", \"Integer\", \"\",2\n"
        "\t\tP: \"FrontAxisSign\", \"int\", \"Integer\", \"\",1\n"
        "\t\tP: \"CoordAxis\", \"int\", \"Integer\", \"\",0\n"
        "\t\tP: \"CoordAxisSign\", \"int\", \"Integer\", \"\",1\n"
        "\t\tP: \"UnitScaleFactor\", \"double\", \"Number\", \"\",1\n"
        "\t}\n"
        "}\n")) != BOBC_OK) return st;

    snprintf(buf, sizeof(buf),
        "Definitions:  {\n"
        "\tVersion: 100\n"
        "\tCount: %zu\n"
        "\tObjectType: \"Geometry\" { Count: %zu }\n"
        "\tObjectType: \"Model\" { Count: %zu }\n"
        "\tObjectType: \"Material\" { Count: %zu }\n"
        "}\n"
        "Objects:  {\n", nparts * 3u, nparts, nparts, nparts);
    if ((st = w_str(w, buf)) != BOBC_OK) return st;

    for (size_t i = sp; i < ep; ++i) {
        const bobc_mesh_t *m = scene->parts[i].mesh;
        if (!m || m->tri_count == 0) continue;
        unsigned long long gid = 100000ULL + (unsigned long long)i * 10ULL + 1ULL;
        unsigned long long mid = 100000ULL + (unsigned long long)i * 10ULL + 2ULL;
        unsigned long long tid = 100000ULL + (unsigned long long)i * 10ULL + 3ULL;
        const char *pname = scene->parts[i].name[0] ? scene->parts[i].name : "part";

        /* Geometry node (Y-up cm: x, z, -y) */
        snprintf(buf, sizeof(buf),
            "\tGeometry: %llu, \"Geometry::%s\", \"Mesh\" {\n"
            "\t\tVertices: *%u {\n\t\t\ta: ", gid, pname, m->vert_count * 3u);
        if ((st = w_str(w, buf)) != BOBC_OK) return st;
        for (uint32_t v = 0; v < m->vert_count; ++v) {
            snprintf(buf, sizeof(buf), "%s%.7g,%.7g,%.7g",
                     v ? "," : "", m->vx[v] * to_cm, m->vz[v] * to_cm, -m->vy[v] * to_cm);
            if ((st = w_str(w, buf)) != BOBC_OK) return st;
        }
        snprintf(buf, sizeof(buf), "\n\t\t}\n\t\tPolygonVertexIndex: *%u {\n\t\t\ta: ", m->tri_count * 3u);
        if ((st = w_str(w, buf)) != BOBC_OK) return st;
        for (uint32_t t = 0; t < m->tri_count; ++t) {
            int c_xor = -(int)(m->i2[t] + 1u);
            snprintf(buf, sizeof(buf), "%s%u,%u,%d", t ? "," : "", m->i0[t], m->i1[t], c_xor);
            if ((st = w_str(w, buf)) != BOBC_OK) return st;
        }
        /* Normals (ByPolygonVertex) */
        snprintf(buf, sizeof(buf),
            "\n\t\t}\n"
            "\t\tGeometryVersion: 124\n"
            "\t\tLayerElementNormal: 0 {\n"
            "\t\t\tVersion: 101\n"
            "\t\t\tName: \"\"\n"
            "\t\t\tMappingInformationType: \"ByPolygonVertex\"\n"
            "\t\t\tReferenceInformationType: \"Direct\"\n"
            "\t\t\tNormals: *%u {\n\t\t\t\ta: ", m->tri_count * 9u);
        if ((st = w_str(w, buf)) != BOBC_OK) return st;
        for (uint32_t t = 0; t < m->tri_count; ++t) {
            uint32_t a = m->i0[t], b = m->i1[t], c = m->i2[t];
            bobc_v3 pa = v3(m->vx[a], m->vz[a], -m->vy[a]);
            bobc_v3 pb = v3(m->vx[b], m->vz[b], -m->vy[b]);
            bobc_v3 pc = v3(m->vx[c], m->vz[c], -m->vy[c]);
            bobc_v3 n = v3_norm(v3_cross(v3_sub(pb, pa), v3_sub(pc, pa)));
            snprintf(buf, sizeof(buf), "%s%.5g,%.5g,%.5g,%.5g,%.5g,%.5g,%.5g,%.5g,%.5g",
                     t ? "," : "", n.x, n.y, n.z, n.x, n.y, n.z, n.x, n.y, n.z);
            if ((st = w_str(w, buf)) != BOBC_OK) return st;
        }
        /* UV channel */
        snprintf(buf, sizeof(buf),
            "\n\t\t\t}\n\t\t}\n"
            "\t\tLayerElementUV: 0 {\n"
            "\t\t\tVersion: 101\n"
            "\t\t\tName: \"UVMap\"\n"
            "\t\t\tMappingInformationType: \"ByPolygonVertex\"\n"
            "\t\t\tReferenceInformationType: \"Direct\"\n"
            "\t\t\tUV: *%u {\n\t\t\t\ta: ", m->tri_count * 6u);
        if ((st = w_str(w, buf)) != BOBC_OK) return st;
        for (uint32_t t = 0; t < m->tri_count; ++t) {
            uint32_t idx[3] = { m->i0[t], m->i1[t], m->i2[t] };
            for (int k = 0; k < 3; ++k) {
                float u = m->uv_u ? m->uv_u[idx[k]] : (float)(m->vx[idx[k]] * 0.5 + 0.5);
                float v = m->uv_v ? m->uv_v[idx[k]] : (float)(m->vy[idx[k]] * 0.5 + 0.5);
                snprintf(buf, sizeof(buf), "%s%.5g,%.5g", (t == 0 && k == 0) ? "" : ",", (double)u, (double)v);
                if ((st = w_str(w, buf)) != BOBC_OK) return st;
            }
        }
        if ((st = w_str(w,
            "\n\t\t\t}\n\t\t}\n"
            "\t\tLayerElementMaterial: 0 {\n"
            "\t\t\tVersion: 101\n"
            "\t\t\tName: \"\"\n"
            "\t\t\tMappingInformationType: \"AllSame\"\n"
            "\t\t\tReferenceInformationType: \"IndexToDirect\"\n"
            "\t\t\tMaterials: *1 { a: 0 }\n"
            "\t\t}\n"
            "\t\tLayer: 0 {\n"
            "\t\t\tVersion: 100\n"
            "\t\t\tLayerElement: { Type: \"LayerElementNormal\", TypedIndex: 0 }\n"
            "\t\t\tLayerElement: { Type: \"LayerElementMaterial\", TypedIndex: 0 }\n"
            "\t\t\tLayerElement: { Type: \"LayerElementUV\", TypedIndex: 0 }\n"
            "\t\t}\n"
            "\t}\n")) != BOBC_OK) return st;

        /* Model node */
        snprintf(buf, sizeof(buf),
            "\tModel: %llu, \"Model::%s\", \"Mesh\" {\n"
            "\t\tVersion: 232\n"
            "\t\tProperties70:  {\n"
            "\t\t\tP: \"Lcl Translation\", \"Lcl Translation\", \"\", \"A\",0,0,0\n"
            "\t\t\tP: \"Lcl Rotation\", \"Lcl Rotation\", \"\", \"A\",0,0,0\n"
            "\t\t\tP: \"Lcl Scaling\", \"Lcl Scaling\", \"\", \"A\",1,1,1\n"
            "\t\t}\n"
            "\t\tShading: T\n"
            "\t\tCulling: \"CullingOff\"\n"
            "\t}\n", mid, pname);
        if ((st = w_str(w, buf)) != BOBC_OK) return st;

        /* Material node */
        double shininess = 2.0 + (1.0 - (double)m->mat.roughness) * 96.0;
        double transp = (double)m->mat.transmission;
        snprintf(buf, sizeof(buf),
            "\tMaterial: %llu, \"Material::%s_mat\", \"\" {\n"
            "\t\tVersion: 102\n"
            "\t\tShadingModel: \"phong\"\n"
            "\t\tProperties70:  {\n"
            "\t\t\tP: \"DiffuseColor\", \"Color\", \"\", \"A\",%.5g,%.5g,%.5g\n"
            "\t\t\tP: \"SpecularColor\", \"Color\", \"\", \"A\",%.5g,%.5g,%.5g\n"
            "\t\t\tP: \"ShininessExponent\", \"Number\", \"\", \"A\",%.4g\n"
            "\t\t\tP: \"Reflectivity\", \"Number\", \"\", \"A\",%.4g\n"
            "\t\t\tP: \"EmissiveColor\", \"Color\", \"\", \"A\",%.5g,%.5g,%.5g\n"
            "\t\t\tP: \"EmissiveFactor\", \"Number\", \"\", \"A\",%.4g\n"
            "\t\t\tP: \"TransparencyFactor\", \"Number\", \"\", \"A\",%.4g\n"
            "\t\t}\n"
            "\t}\n",
            tid, pname,
            (double)m->mat.color[0], (double)m->mat.color[1], (double)m->mat.color[2],
            (double)(0.2f + 0.8f * m->mat.metallic), (double)(0.2f + 0.8f * m->mat.metallic), (double)(0.2f + 0.8f * m->mat.metallic),
            shininess, (double)m->mat.metallic,
            (double)m->mat.emissive[0], (double)m->mat.emissive[1], (double)m->mat.emissive[2],
            (double)m->mat.emission, transp);
        if ((st = w_str(w, buf)) != BOBC_OK) return st;
    }

    if ((st = w_str(w, "}\nConnections:  {\n")) != BOBC_OK) return st;
    for (size_t i = sp; i < ep; ++i) {
        const bobc_mesh_t *m = scene->parts[i].mesh;
        if (!m || m->tri_count == 0) continue;
        unsigned long long gid = 100000ULL + (unsigned long long)i * 10ULL + 1ULL;
        unsigned long long mid = 100000ULL + (unsigned long long)i * 10ULL + 2ULL;
        unsigned long long tid = 100000ULL + (unsigned long long)i * 10ULL + 3ULL;
        snprintf(buf, sizeof(buf),
            "\tC: \"OO\",%llu,%llu\n"
            "\tC: \"OO\",%llu,%llu\n"
            "\tC: \"OO\",%llu,0\n", gid, mid, tid, mid, mid);
        if ((st = w_str(w, buf)) != BOBC_OK) return st;
    }
    return w_str(w, "}\n");
}

bobc_status_t bobc_scene_export(
    bobc_ctx_t *ctx, const bobc_scene_t *scene, const bobc_export_opts_t *opts, bobc_writer_t *writer)
{
    if (!ctx || !scene || !writer) return BOBC_ERR_INVALID_ARG;
    bobc_export_opts_t o = opts ? *opts : bobc_export_opts_default();
    switch (o.format) {
        case BOBC_FMT_GLB:       return export_glb(ctx, scene, &o, writer, false);
        case BOBC_FMT_GLTF:      return export_glb(ctx, scene, &o, writer, true);
        case BOBC_FMT_STL:       return export_stl(scene, &o, writer, o.ascii);
        case BOBC_FMT_STL_ASCII: return export_stl(scene, &o, writer, true);
        case BOBC_FMT_OBJ:       return export_obj(scene, &o, writer);
        case BOBC_FMT_PLY:       return export_ply(scene, &o, writer);
        case BOBC_FMT_OFF:       return export_off(scene, &o, writer);
        case BOBC_FMT_3MF:       return export_3mf(ctx, scene, &o, writer);
        case BOBC_FMT_STEP:      return export_step(scene, &o, writer);
        case BOBC_FMT_USDA:      return export_usda(ctx, scene, &o, writer, false);
        case BOBC_FMT_USDZ:      return export_usda(ctx, scene, &o, writer, true);
        case BOBC_FMT_FBX:       return export_fbx(scene, &o, writer);
        case BOBC_FMT_AMF:
        case BOBC_FMT_DAE:
        case BOBC_FMT_X3D:
        case BOBC_FMT_WRL:       return export_xml_mesh_fmt(scene, &o, writer, o.format);
        case BOBC_FMT_SVG:       return bobc_export_svg_blueprint(ctx, scene, &o, writer);
        default:                 return BOBC_ERR_UNSUPPORTED;
    }
}
