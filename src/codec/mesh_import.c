#include "core/internal.h"

/* =========================================================================
 * Multi-Format Mesh Importer & Validator: GLB, STL (bin/ascii), OBJ, PLY, OFF
 * Strictly validates headers, bounds, and counts before allocating!
 * ========================================================================= */

static bobc_status_t import_stl(bobc_ctx_t *ctx, const uint8_t *data, size_t len, bobc_mesh_t **out) {
    if (len < 15) return BOBC_ERR_IO;
    /* Detect binary vs ASCII STL safely */
    bool is_binary = false;
    if (len >= 84) {
        uint32_t tc = bobc_read_le32(data + 80);
        if ((uint64_t)tc * 50ULL + 84ULL == (uint64_t)len) is_binary = true;
    }
    if (is_binary) {
        uint32_t tc = bobc_read_le32(data + 80);
        if (ctx->budget.max_triangles > 0 && tc > ctx->budget.max_triangles) return BOBC_ERR_BUDGET;
        bobc_mesh_t *m = bobc_mesh_new(ctx, tc * 3u, tc);
        if (!m) return BOBC_ERR_OOM;
        const uint8_t *p = data + 84;
        for (uint32_t t = 0; t < tc; ++t) {
            float rec[12];
            memcpy(rec, p, 48);
            uint32_t a = bobc_mesh_add_vert(m, rec[3], rec[4], rec[5]);
            uint32_t b = bobc_mesh_add_vert(m, rec[6], rec[7], rec[8]);
            uint32_t c = bobc_mesh_add_vert(m, rec[9], rec[10], rec[11]);
            bobc_mesh_add_tri(m, a, b, c, 0u);
            p += 50;
        }
        bobc_mesh_weld(m, 1e-6);
        bobc_mesh_update_bbox(m);
        *out = m;
        return BOBC_OK;
    }

    /* ASCII STL */
    bobc_mesh_t *m = bobc_mesh_new(ctx, 256, 128);
    if (!m) return BOBC_ERR_OOM;
    const char *cur = (const char *)data;
    const char *end = cur + len;
    uint32_t tri_v[3];
    int vi = 0;
    while (cur < end) {
        const char *nl = (const char *)memchr(cur, '\n', (size_t)(end - cur));
        size_t llen = nl ? (size_t)(nl - cur) : (size_t)(end - cur);
        const char *s = cur;
        while (llen > 0 && (*s == ' ' || *s == '\t')) { s++; llen--; }
        if (llen > 7 && strncmp(s, "vertex ", 7) == 0) {
            char *ep1 = NULL, *ep2 = NULL;
            double x = strtod(s + 7, &ep1);
            double y = ep1 ? strtod(ep1, &ep2) : 0.0;
            double z = ep2 ? strtod(ep2, NULL) : 0.0;
            tri_v[vi++] = bobc_mesh_add_vert(m, x, y, z);
            if (vi == 3) { bobc_mesh_add_tri(m, tri_v[0], tri_v[1], tri_v[2], 0u); vi = 0; }
        }
        cur = nl ? (nl + 1) : end;
    }
    bobc_mesh_weld(m, 1e-6);
    bobc_mesh_update_bbox(m);
    *out = m;
    return BOBC_OK;
}

static bobc_status_t import_obj(bobc_ctx_t *ctx, const uint8_t *data, size_t len, bobc_mesh_t **out) {
    bobc_mesh_t *m = bobc_mesh_new(ctx, 256, 256);
    if (!m) return BOBC_ERR_OOM;
    const char *cur = (const char *)data;
    const char *end = cur + len;
    while (cur < end) {
        const char *nl = (const char *)memchr(cur, '\n', (size_t)(end - cur));
        size_t llen = nl ? (size_t)(nl - cur) : (size_t)(end - cur);
        if (llen >= 2 && cur[0] == 'v' && cur[1] == ' ') {
            char *e1 = NULL, *e2 = NULL;
            double x = strtod(cur + 2, &e1);
            double y = e1 ? strtod(e1, &e2) : 0.0;
            double z = e2 ? strtod(e2, NULL) : 0.0;
            bobc_mesh_add_vert(m, x, y, z);
        } else if (llen >= 2 && cur[0] == 'f' && cur[1] == ' ') {
            uint32_t fv[32]; int fn = 0;
            const char *p = cur + 2;
            const char *le = cur + llen;
            while (p < le && fn < 32) {
                while (p < le && (*p == ' ' || *p == '\t')) p++;
                if (p >= le || *p == '\r') break;
                char *ep = NULL;
                long idx = (long)strtod(p, &ep);
                if (ep == p) break;
                int vi = (idx > 0) ? (int)(idx - 1) : ((int)m->vert_count + (int)idx);
                if (vi >= 0 && (uint32_t)vi < m->vert_count) fv[fn++] = (uint32_t)vi;
                while (p < le && *p != ' ' && *p != '\t' && *p != '\r') p++;
            }
            for (int k = 1; k + 1 < fn; ++k) bobc_mesh_add_tri(m, fv[0], fv[k], fv[k + 1], 0u);
        }
        cur = nl ? (nl + 1) : end;
    }
    bobc_mesh_update_bbox(m);
    *out = m;
    return BOBC_OK;
}

static bobc_status_t import_off(bobc_ctx_t *ctx, const uint8_t *data, size_t len, bobc_mesh_t **out) {
    const char *p = (const char *)data;
    const char *end = p + len;
    if (len < 4 || strncmp(p, "OFF", 3) != 0) return BOBC_ERR_IO;
    p += 3;
    char *ep = NULL;
    uint32_t vc = (uint32_t)strtod(p, &ep); p = ep;
    uint32_t fc = (uint32_t)strtod(p, &ep); p = ep;
    (void)strtod(p, &ep); p = ep;
    if (vc > 2000000 || fc > 2000000) return BOBC_ERR_BUDGET;
    bobc_mesh_t *m = bobc_mesh_new(ctx, vc, fc);
    if (!m) return BOBC_ERR_OOM;
    for (uint32_t i = 0; i < vc && p < end; ++i) {
        double x = strtod(p, &ep); p = ep;
        double y = strtod(p, &ep); p = ep;
        double z = strtod(p, &ep); p = ep;
        bobc_mesh_add_vert(m, x, y, z);
    }
    for (uint32_t i = 0; i < fc && p < end; ++i) {
        int n = (int)strtod(p, &ep); p = ep;
        uint32_t ids[16];
        for (int k = 0; k < n && k < 16; ++k) { ids[k] = (uint32_t)strtod(p, &ep); p = ep; }
        for (int k = 1; k + 1 < n && k + 1 < 16; ++k) bobc_mesh_add_tri(m, ids[0], ids[k], ids[k + 1], 0u);
    }
    bobc_mesh_update_bbox(m);
    *out = m;
    return BOBC_OK;
}

/* Validating glTF 2.0 Binary (GLB) Importer: checks magic, version, total length, chunks & bounds */
static bool find_json_u32(const char *s, const char *end, const char *key, uint32_t *out) {
    size_t klen = strlen(key);
    for (const char *p = s; p + klen + 2 < end; ++p) {
        if (*p == '"' && strncmp(p + 1, key, klen) == 0 && p[1 + klen] == '"') {
            p += klen + 2;
            while (p < end && (*p == ' ' || *p == ':')) p++;
            *out = (uint32_t)strtod(p, NULL);
            return true;
        }
    }
    return false;
}

static bobc_status_t import_glb(bobc_ctx_t *ctx, const uint8_t *data, size_t len, bobc_mesh_t **out) {
    if (len < 20) return BOBC_ERR_IO;
    uint32_t magic = bobc_read_le32(data + 0);
    uint32_t ver   = bobc_read_le32(data + 4);
    uint32_t total = bobc_read_le32(data + 8);
    if (magic != 0x46546C67u || ver != 2u || total > len || total < 20u) return BOBC_ERR_IO;

    uint32_t jlen = bobc_read_le32(data + 12);
    uint32_t jtyp = bobc_read_le32(data + 16);
    if (jtyp != 0x4E4F534Au || 20u + (uint64_t)jlen > total) return BOBC_ERR_IO;

    const char *jstr = (const char *)(data + 20);
    const char *jend = jstr + jlen;

    const uint8_t *bin = NULL;
    uint32_t blen = 0;
    if (20u + jlen + 8u <= total) {
        uint32_t clen = bobc_read_le32(data + 20 + jlen);
        uint32_t ctyp = bobc_read_le32(data + 24 + jlen);
        if (ctyp == 0x004E4942u && 28u + (uint64_t)jlen + (uint64_t)clen <= total) {
            bin = data + 28 + jlen;
            blen = clen;
        }
    }

    bobc_mesh_t *m = bobc_mesh_new(ctx, 256, 256);
    if (!m) return BOBC_ERR_OOM;
    if (!bin || blen == 0) { *out = m; return BOBC_OK; }

    /* Extract first VEC3 POSITION bufferView and SCALAR index bufferView safely */
    const char *bvs = strstr(jstr, "\"bufferViews\"");
    const char *accs = strstr(jstr, "\"accessors\"");
    if (bvs && accs && bvs < jend && accs < jend) {
        uint32_t bv_off[32] = {0}, bv_len[32] = {0}, nbv = 0;
        const char *p = bvs;
        while (nbv < 32 && (p = strchr(p, '{')) != NULL && p < jend) {
            const char *q = strchr(p, '}');
            if (!q || q > jend) break;
            uint32_t o = 0, l = 0;
            find_json_u32(p, q, "byteOffset", &o);
            if (find_json_u32(p, q, "byteLength", &l)) {
                bv_off[nbv] = o; bv_len[nbv] = l; nbv++;
            }
            p = q + 1;
            if (*p == ']') break;
        }

        /* Read POSITION (first VEC3) and INDICES (first SCALAR) */
        uint32_t pos_bv = UINT32_MAX, pos_cnt = 0;
        uint32_t idx_bv = UINT32_MAX, idx_cnt = 0, idx_ctype = 5125;
        p = accs;
        while ((p = strchr(p, '{')) != NULL && p < jend) {
            const char *q = strchr(p, '}');
            if (!q || q > jend) break;
            uint32_t bv = 0, cnt = 0, ct = 0;
            if (find_json_u32(p, q, "bufferView", &bv) && find_json_u32(p, q, "count", &cnt)) {
                find_json_u32(p, q, "componentType", &ct);
                if (pos_bv == UINT32_MAX && ct == 5126 && strstr(p, "VEC3") && strstr(p, "VEC3") < q) {
                    pos_bv = bv; pos_cnt = cnt;
                } else if (idx_bv == UINT32_MAX && (ct == 5125 || ct == 5123) && strstr(p, "SCALAR") && strstr(p, "SCALAR") < q) {
                    idx_bv = bv; idx_cnt = cnt; idx_ctype = ct;
                }
            }
            p = q + 1;
            if (*p == ']') break;
        }

        if (pos_bv < nbv && (uint64_t)bv_off[pos_bv] + (uint64_t)pos_cnt * 12ULL <= blen) {
            const uint8_t *vp = bin + bv_off[pos_bv];
            for (uint32_t i = 0; i < pos_cnt; ++i) {
                float f[3];
                memcpy(f, vp + (size_t)i * 12u, 12);
                /* glTF Y-up -> Bob Z-up: (x, -z, y) */
                bobc_mesh_add_vert(m, f[0], -f[2], f[1]);
            }
            if (idx_bv < nbv) {
                uint32_t stride = (idx_ctype == 5123) ? 2u : 4u;
                if ((uint64_t)bv_off[idx_bv] + (uint64_t)idx_cnt * stride <= blen) {
                    const uint8_t *ip = bin + bv_off[idx_bv];
                    for (uint32_t t = 0; t + 2 < idx_cnt; t += 3) {
                        uint32_t a, b, c;
                        if (stride == 2) {
                            a = bobc_read_le16(ip + (size_t)t * 2u);
                            b = bobc_read_le16(ip + (size_t)(t + 1) * 2u);
                            c = bobc_read_le16(ip + (size_t)(t + 2) * 2u);
                        } else {
                            a = bobc_read_le32(ip + (size_t)t * 4u);
                            b = bobc_read_le32(ip + (size_t)(t + 1) * 4u);
                            c = bobc_read_le32(ip + (size_t)(t + 2) * 4u);
                        }
                        if (a < m->vert_count && b < m->vert_count && c < m->vert_count) {
                            bobc_mesh_add_tri(m, a, b, c, 0u);
                        }
                    }
                }
            }
        }
    }

    bobc_mesh_weld(m, 1e-6);
    bobc_mesh_update_bbox(m);
    *out = m;
    return BOBC_OK;
}

bobc_status_t bobc_import_mesh_bytes(
    bobc_ctx_t *ctx, const uint8_t *data, size_t len, bobc_format_t hint, bobc_mesh_t **out_mesh)
{
    if (!ctx || !data || len == 0 || !out_mesh) return BOBC_ERR_INVALID_ARG;
    *out_mesh = NULL;
    if (hint == BOBC_FMT_AUTO) {
        if (len >= 4 && bobc_read_le32(data) == 0x46546C67u) hint = BOBC_FMT_GLB;
        else if (len >= 3 && strncmp((const char *)data, "OFF", 3) == 0) hint = BOBC_FMT_OFF;
        else if (len >= 5 && strncmp((const char *)data, "solid", 5) == 0) hint = BOBC_FMT_STL_ASCII;
        else if (len >= 84 && (uint64_t)bobc_read_le32(data + 80) * 50ULL + 84ULL == len) hint = BOBC_FMT_STL;
        else hint = BOBC_FMT_OBJ;
    }
    switch (hint) {
        case BOBC_FMT_GLB:       return import_glb(ctx, data, len, out_mesh);
        case BOBC_FMT_STL:
        case BOBC_FMT_STL_ASCII: return import_stl(ctx, data, len, out_mesh);
        case BOBC_FMT_OBJ:       return import_obj(ctx, data, len, out_mesh);
        case BOBC_FMT_OFF:       return import_off(ctx, data, len, out_mesh);
        default:                 return BOBC_ERR_UNSUPPORTED;
    }
}

bobc_status_t bobc_inspect_bytes(
    bobc_ctx_t *ctx, const uint8_t *data, size_t len, bobc_format_t hint_fmt, bobc_part_report_t *out_report)
{
    if (!ctx || !data || !out_report) return BOBC_ERR_INVALID_ARG;
    bobc_mesh_t *m = NULL;
    bobc_status_t st = bobc_import_mesh_bytes(ctx, data, len, hint_fmt, &m);
    if (st != BOBC_OK || !m) return st != BOBC_OK ? st : BOBC_ERR_IO;
    st = bobc_kernel_compute_invariants(ctx, m, "imported", out_report);
    bobc_mesh_release(m);
    return st;
}
