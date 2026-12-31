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

static bool find_json_f32(const char *s, const char *end, const char *key, float *out) {
    size_t klen = strlen(key);
    for (const char *p = s; p + klen + 2 < end; ++p) {
        if (*p == '"' && strncmp(p + 1, key, klen) == 0 && p[1 + klen] == '"') {
            p += klen + 2;
            while (p < end && (*p == ' ' || *p == ':')) p++;
            *out = (float)strtod(p, NULL);
            return true;
        }
    }
    return false;
}

static bool find_json_vec4(const char *s, const char *end, const char *key, float out[4]) {
    size_t klen = strlen(key);
    for (const char *p = s; p + klen + 2 < end; ++p) {
        if (*p == '"' && strncmp(p + 1, key, klen) == 0 && p[1 + klen] == '"') {
            p += klen + 2;
            while (p < end && *p != '[' && *p != '}') p++;
            if (p >= end || *p != '[') return false;
            p++;
            for (int k = 0; k < 4; ++k) {
                while (p < end && (*p == ' ' || *p == ',')) p++;
                char *ep = NULL;
                out[k] = (float)strtod(p, &ep);
                if (!ep || ep == p) return k >= 3;
                p = ep;
            }
            return true;
        }
    }
    return false;
}

static bool find_json_vec3(const char *s, const char *end, const char *key, float out[3]) {
    float tmp[4] = { 0, 0, 0, 0 };
    if (!find_json_vec4(s, end, key, tmp)) return false;
    out[0] = tmp[0]; out[1] = tmp[1]; out[2] = tmp[2];
    return true;
}

static bool find_json_vec2(const char *s, const char *end, const char *key, float out[2]) {
    size_t klen = strlen(key);
    for (const char *p = s; p + klen + 2 < end; ++p) {
        if (*p == '"' && strncmp(p + 1, key, klen) == 0 && p[1 + klen] == '"') {
            p += klen + 2;
            while (p < end && *p != '[' && *p != '}') p++;
            if (p >= end || *p != '[') return false;
            p++;
            for (int k = 0; k < 2; ++k) {
                while (p < end && (*p == ' ' || *p == ',')) p++;
                char *ep = NULL;
                out[k] = (float)strtod(p, &ep);
                if (!ep || ep == p) return false;
                p = ep;
            }
            return true;
        }
    }
    return false;
}

static const char *find_json_array_end(const char *arr_start, const char *jend) {
    const char *p = arr_start;
    while (p < jend && *p != '[') p++;
    if (p >= jend) return jend;
    int depth = 0;
    bool in_str = false;
    for (; p < jend; ++p) {
        if (*p == '"' && (p == arr_start || p[-1] != '\\')) in_str = !in_str;
        if (in_str) continue;
        if (*p == '[') depth++;
        else if (*p == ']') {
            depth--;
            if (depth == 0) return p + 1;
        }
    }
    return jend;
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

    /* Parse bufferViews (up to 256) */
    uint32_t bv_off[256] = {0}, bv_len[256] = {0}, bv_stride[256] = {0}, nbv = 0;
    const char *bvs = strstr(jstr, "\"bufferViews\"");
    if (bvs && bvs < jend) {
        const char *bv_end = find_json_array_end(bvs, jend);
        const char *p = bvs;
        while (nbv < 256 && (p = strchr(p, '{')) != NULL && p < bv_end) {
            const char *q = strchr(p, '}');
            if (!q || q > bv_end) break;
            uint32_t o = 0, l = 0, st_b = 0;
            find_json_u32(p, q, "byteOffset", &o);
            find_json_u32(p, q, "byteStride", &st_b);
            if (find_json_u32(p, q, "byteLength", &l)) {
                bv_off[nbv] = o; bv_len[nbv] = l; bv_stride[nbv] = st_b; nbv++;
            }
            p = q + 1;
        }
    }

    /* Parse accessors (up to 256) */
    uint32_t acc_bv[256] = {0}, acc_cnt[256] = {0}, acc_ct[256] = {0}, acc_off[256] = {0};
    uint8_t acc_type[256] = {0}; /* 1=SCALAR, 2=VEC2, 3=VEC3 */
    uint32_t nacc = 0;
    const char *accs = strstr(jstr, "\"accessors\"");
    if (accs && accs < jend) {
        const char *acc_end = find_json_array_end(accs, jend);
        const char *p = accs;
        while (nacc < 256 && (p = strchr(p, '{')) != NULL && p < acc_end) {
            const char *q = strchr(p, '}');
            if (!q || q > acc_end) break;
            uint32_t bv = 0, cnt = 0, ct = 0, bo = 0;
            find_json_u32(p, q, "bufferView", &bv);
            find_json_u32(p, q, "count", &cnt);
            find_json_u32(p, q, "componentType", &ct);
            find_json_u32(p, q, "byteOffset", &bo);
            acc_bv[nacc] = bv; acc_cnt[nacc] = cnt; acc_ct[nacc] = ct; acc_off[nacc] = bo;
            if (strstr(p, "VEC4") && strstr(p, "VEC4") < q) acc_type[nacc] = 4;
            else if (strstr(p, "VEC3") && strstr(p, "VEC3") < q) acc_type[nacc] = 3;
            else if (strstr(p, "VEC2") && strstr(p, "VEC2") < q) acc_type[nacc] = 2;
            else if (strstr(p, "SCALAR") && strstr(p, "SCALAR") < q) acc_type[nacc] = 1;
            nacc++;
            p = q + 1;
        }
    }

    /* Parse glTF 2.0 nodes[] hierarchy so local-pivot / parented meshes transform cleanly to world space */
    typedef struct {
        int32_t mesh_idx;
        int32_t parent_idx;
        double  t[3];
        double  r[4]; /* quaternion x,y,z,w */
        double  s[3];
        uint32_t inst_t;
        uint32_t inst_r;
        uint32_t inst_s;
    } glb_node_t;
    glb_node_t *gnodes = NULL;
    uint32_t nnode = 0;
    const char *nodes_s = NULL;
    for (const char *ns = jstr; ns && ns < jend; ) {
        ns = strstr(ns, "\"nodes\"");
        if (!ns || ns >= jend) break;
        const char *br = strchr(ns + 7, '[');
        if (br && br < jend) {
            const char *c = br + 1;
            while (c < jend && (*c == ' ' || *c == '\t' || *c == '\n' || *c == '\r')) c++;
            if (c < jend && *c == '{') { nodes_s = ns; break; }
        }
        ns += 7;
    }
    if (nodes_s && nodes_s < jend) {
        const char *n_end = find_json_array_end(nodes_s, jend);
        gnodes = (glb_node_t *)calloc(512, sizeof(glb_node_t));
        if (gnodes) {
            const char *p = nodes_s;
            while (nnode < 512 && (p = strchr(p, '{')) != NULL && p < n_end) {
                int depth = 0;
                const char *q = p;
                for (; q < n_end; ++q) {
                    if (*q == '{') depth++;
                    else if (*q == '}') { if (--depth == 0) break; }
                }
                if (q >= n_end) break;
                glb_node_t *nd = &gnodes[nnode];
                nd->mesh_idx = -1;
                nd->parent_idx = -1;
                nd->r[3] = 1.0;
                nd->s[0] = nd->s[1] = nd->s[2] = 1.0;
                nd->inst_t = nd->inst_r = nd->inst_s = UINT32_MAX;
                uint32_t mi = 0;
                if (find_json_u32(p, q, "mesh", &mi)) nd->mesh_idx = (int32_t)mi;
                float tv[4] = {0, 0, 0, 0};
                if (find_json_vec4(p, q, "translation", tv)) { nd->t[0] = tv[0]; nd->t[1] = tv[1]; nd->t[2] = tv[2]; }
                float rv[4] = {0, 0, 0, 1};
                if (find_json_vec4(p, q, "rotation", rv)) { nd->r[0] = rv[0]; nd->r[1] = rv[1]; nd->r[2] = rv[2]; nd->r[3] = rv[3]; }
                float sv[4] = {1, 1, 1, 1};
                if (find_json_vec4(p, q, "scale", sv)) { nd->s[0] = sv[0]; nd->s[1] = sv[1]; nd->s[2] = sv[2]; }
                const char *ge = strstr(p, "\"EXT_mesh_gpu_instancing\"");
                if (ge && ge < q) {
                    uint32_t acc_v = UINT32_MAX;
                    if (find_json_u32(ge, q, "TRANSLATION", &acc_v)) nd->inst_t = acc_v;
                    if (find_json_u32(ge, q, "ROTATION", &acc_v))    nd->inst_r = acc_v;
                    if (find_json_u32(ge, q, "SCALE", &acc_v))       nd->inst_s = acc_v;
                }
                nnode++;
                p = q + 1;
            }
            /* Second pass over nodes[] to link parent_idx from "children":[...] */
            const char *cp = nodes_s;
            uint32_t ni = 0;
            while (ni < nnode && (cp = strchr(cp, '{')) != NULL && cp < n_end) {
                int depth = 0;
                const char *cq = cp;
                for (; cq < n_end; ++cq) {
                    if (*cq == '{') depth++;
                    else if (*cq == '}') { if (--depth == 0) break; }
                }
                if (cq >= n_end) break;
                const char *ch = strstr(cp, "\"children\"");
                if (ch && ch < cq) {
                    const char *arr = strchr(ch, '[');
                    const char *aend = arr ? strchr(arr, ']') : NULL;
                    if (arr && aend && aend < cq) {
                        const char *sp = arr + 1;
                        while (sp < aend) {
                            while (sp < aend && (*sp == ' ' || *sp == ',' || *sp == '\t' || *sp == '\n' || *sp == '\r')) sp++;
                            if (sp >= aend) break;
                            char *ep = NULL;
                            long ci = (long)strtod(sp, &ep);
                            if (!ep || ep == sp) break;
                            if (ci >= 0 && (uint32_t)ci < nnode) gnodes[ci].parent_idx = (int32_t)ni;
                            sp = ep;
                        }
                    }
                }
                ni++;
                cp = cq + 1;
            }
        }
    }

    /* Import geometry primitives from "meshes" applying glTF node hierarchy world transforms */
    bool imported_any = false;
    bool has_uv = false;
    bool has_vcol = false;
    uint32_t cur_mesh_idx = 0;
    const char *meshes_s = strstr(jstr, "\"meshes\"");
    if (meshes_s && meshes_s < jend && nbv > 0 && nacc > 0) {
        const char *m_end = find_json_array_end(meshes_s, jend);
        /* Walk each mesh object in meshes[] by index */
        const char *mp = strchr(meshes_s, '[');
        if (mp && mp < m_end) mp++;
        while (mp && mp < m_end) {
            while (mp < m_end && *mp != '{') mp++;
            if (mp >= m_end) break;
            int mdepth = 0;
            const char *mobj_end = mp;
            for (; mobj_end < m_end; ++mobj_end) {
                if (*mobj_end == '{') mdepth++;
                else if (*mobj_end == '}') { if (--mdepth == 0) { mobj_end++; break; } }
            }

            /* Find first node referencing cur_mesh_idx and build its glTF Y-up world matrix (row-major 3x4) */
            double wm[3][4] = {{1,0,0,0},{0,1,0,0},{0,0,1,0}};
            if (gnodes && nnode > 0) {
                int32_t node_for_mesh = -1;
                for (uint32_t ni = 0; ni < nnode; ++ni) {
                    if (gnodes[ni].mesh_idx == (int32_t)cur_mesh_idx) { node_for_mesh = (int32_t)ni; break; }
                }
                if (node_for_mesh >= 0) {
                    int32_t chain[64];
                    int clen = 0;
                    int32_t cur = node_for_mesh;
                    while (cur >= 0 && clen < 64) {
                        chain[clen++] = cur;
                        cur = gnodes[cur].parent_idx;
                    }
                    for (int ci = clen - 1; ci >= 0; --ci) {
                        const glb_node_t *nd = &gnodes[chain[ci]];
                        double qx = nd->r[0], qy = nd->r[1], qz = nd->r[2], qw = nd->r[3];
                        double lm[3][4] = {
                            { (1.0 - 2.0*(qy*qy + qz*qz)) * nd->s[0], 2.0*(qx*qy - qz*qw) * nd->s[1], 2.0*(qx*qz + qy*qw) * nd->s[2], nd->t[0] },
                            { 2.0*(qx*qy + qz*qw) * nd->s[0], (1.0 - 2.0*(qx*qx + qz*qz)) * nd->s[1], 2.0*(qy*qz - qx*qw) * nd->s[2], nd->t[1] },
                            { 2.0*(qx*qz - qy*qw) * nd->s[0], 2.0*(qy*qz + qx*qw) * nd->s[1], (1.0 - 2.0*(qx*qx + qy*qy)) * nd->s[2], nd->t[2] }
                        };
                        double nm[3][4];
                        for (int r = 0; r < 3; ++r) {
                            for (int c = 0; c < 3; ++c) {
                                nm[r][c] = wm[r][0]*lm[0][c] + wm[r][1]*lm[1][c] + wm[r][2]*lm[2][c];
                            }
                            nm[r][3] = wm[r][0]*lm[0][3] + wm[r][1]*lm[1][3] + wm[r][2]*lm[2][3] + wm[r][3];
                        }
                        memcpy(wm, nm, sizeof(wm));
                    }
                }
            }

            /* Optional glTF 2.0 mesh.weights[] and mesh.extras.targetNames[] for morph targets */
            float m_weights[BOBC_MAX_MORPH_TARGETS] = {0};
            char m_tnames[BOBC_MAX_MORPH_TARGETS][48];
            for (uint32_t k = 0; k < BOBC_MAX_MORPH_TARGETS; ++k) snprintf(m_tnames[k], 48, "morph_%u", k);
            const char *ws = strstr(mp, "\"weights\"");
            if (ws && ws < mobj_end) {
                const char *wb = strchr(ws + 9, '[');
                const char *we = wb ? find_json_array_end(wb, mobj_end) : NULL;
                if (wb && we && wb < mobj_end) {
                    const char *wp = wb + 1;
                    for (uint32_t wi = 0; wi < BOBC_MAX_MORPH_TARGETS && wp < we; ++wi) {
                        while (wp < we && (*wp == ' ' || *wp == ',' || *wp == '\t' || *wp == '\n' || *wp == '\r')) wp++;
                        if (wp >= we || *wp == ']') break;
                        char *ep = NULL;
                        m_weights[wi] = (float)strtod(wp, &ep);
                        if (!ep || ep == wp) break;
                        wp = ep;
                    }
                }
            }
            const char *tns = strstr(mp, "\"targetNames\"");
            if (tns && tns < mobj_end) {
                const char *tb = strchr(tns + 13, '[');
                const char *te = tb ? find_json_array_end(tb, mobj_end) : NULL;
                if (tb && te && tb < mobj_end) {
                    const char *tp = tb + 1;
                    for (uint32_t ti = 0; ti < BOBC_MAX_MORPH_TARGETS && tp < te; ++ti) {
                        while (tp < te && *tp != '"' && *tp != ']') tp++;
                        if (tp >= te || *tp == ']') break;
                        tp++;
                        uint32_t cl = 0;
                        while (tp < te && *tp != '"') {
                            if (*tp == '\\' && tp + 1 < te) tp++;
                            if (cl + 1u < 48u) m_tnames[ti][cl++] = *tp;
                            tp++;
                        }
                        m_tnames[ti][cl] = '\0';
                        if (tp < te && *tp == '"') tp++;
                    }
                }
            }

            const char *p = mp;
            while ((p = strstr(p, "\"POSITION\"")) != NULL && p < mobj_end) {
                const char *prim_end = p;
                int depth = 1;
                const char *prim_start = p;
                int bdepth = 0;
                while (prim_start > mp) {
                    if (*prim_start == '}') bdepth++;
                    else if (*prim_start == '{') {
                        if (bdepth == 0) break;
                        bdepth--;
                    }
                    prim_start--;
                }
                const char *outer = prim_start;
                if (outer > mp) {
                    outer--;
                    while (outer > mp && *outer != '{') outer--;
                }
                const char *scan = outer;
                depth = 0;
                for (; scan < mobj_end; ++scan) {
                    if (*scan == '{') depth++;
                    else if (*scan == '}') {
                        depth--;
                        if (depth == 0) { prim_end = scan + 1; break; }
                    }
                }

                uint32_t pos_a = UINT32_MAX, uv_a = UINT32_MAX, col_a = UINT32_MAX, idx_a = UINT32_MAX;
                find_json_u32(outer, prim_end, "POSITION", &pos_a);
                find_json_u32(outer, prim_end, "TEXCOORD_0", &uv_a);
                find_json_u32(outer, prim_end, "COLOR_0", &col_a);
                find_json_u32(outer, prim_end, "indices", &idx_a);

                if (pos_a < nacc && acc_bv[pos_a] < nbv && acc_ct[pos_a] == 5126) {
                    uint32_t pbv = acc_bv[pos_a];
                    uint32_t pcnt = acc_cnt[pos_a];
                    uint64_t poff = (uint64_t)bv_off[pbv] + (uint64_t)acc_off[pos_a];
                    if (poff + (uint64_t)pcnt * 12ULL <= blen) {
                        uint32_t vbase = m->vert_count;
                        const uint8_t *vp = bin + poff;
                        for (uint32_t i = 0; i < pcnt; ++i) {
                            float f[3];
                            memcpy(f, vp + (size_t)i * 12u, 12);
                            double gx = wm[0][0]*f[0] + wm[0][1]*f[1] + wm[0][2]*f[2] + wm[0][3];
                            double gy = wm[1][0]*f[0] + wm[1][1]*f[1] + wm[1][2]*f[2] + wm[1][3];
                            double gz = wm[2][0]*f[0] + wm[2][1]*f[1] + wm[2][2]*f[2] + wm[2][3];
                            bobc_mesh_add_vert(m, gx, -gz, gy);
                        }
                        if (uv_a < nacc && acc_bv[uv_a] < nbv && acc_cnt[uv_a] == pcnt &&
                            (acc_ct[uv_a] == 5126 || acc_ct[uv_a] == 5123 || acc_ct[uv_a] == 5121)) {
                            if (!m->uv_u && m->vert_cap > 0u) {
                                m->uv_u = (float *)bobc_calloc(ctx, m->vert_cap, sizeof(float));
                                m->uv_v = (float *)bobc_calloc(ctx, m->vert_cap, sizeof(float));
                            }
                            uint32_t ubv = acc_bv[uv_a];
                            uint32_t u_cbytes = (acc_ct[uv_a] == 5126) ? 4u : ((acc_ct[uv_a] == 5123) ? 2u : 1u);
                            size_t u_stride = bv_stride[ubv] >= (u_cbytes * 2u) ? (size_t)bv_stride[ubv] : (size_t)(u_cbytes * 2u);
                            uint64_t uoff = (uint64_t)bv_off[ubv] + (uint64_t)acc_off[uv_a];
                            if (m->uv_u && m->uv_v && pcnt > 0u &&
                                uoff + (uint64_t)(pcnt - 1u) * (uint64_t)u_stride + (uint64_t)(u_cbytes * 2u) <= blen) {
                                const uint8_t *up = bin + uoff;
                                for (uint32_t i = 0; i < pcnt; ++i) {
                                    const uint8_t *el = up + (size_t)i * u_stride;
                                    if (u_cbytes == 4u) {
                                        float uv[2];
                                        memcpy(uv, el, 8);
                                        m->uv_u[vbase + i] = uv[0];
                                        m->uv_v[vbase + i] = uv[1];
                                    } else if (u_cbytes == 2u) {
                                        m->uv_u[vbase + i] = (float)bobc_read_le16(el + 0) / 65535.0f;
                                        m->uv_v[vbase + i] = (float)bobc_read_le16(el + 2) / 65535.0f;
                                    } else {
                                        m->uv_u[vbase + i] = (float)el[0] / 255.0f;
                                        m->uv_v[vbase + i] = (float)el[1] / 255.0f;
                                    }
                                }
                                has_uv = true;
                            }
                        }
                        if (col_a < nacc && acc_bv[col_a] < nbv && acc_cnt[col_a] == pcnt &&
                            (acc_type[col_a] == 3 || acc_type[col_a] == 4)) {
                            uint32_t comps = (uint32_t)acc_type[col_a];
                            uint32_t cbytes = (acc_ct[col_a] == 5126) ? 4u : ((acc_ct[col_a] == 5123) ? 2u : ((acc_ct[col_a] == 5121) ? 1u : 0u));
                            uint64_t coff = (uint64_t)bv_off[acc_bv[col_a]] + (uint64_t)acc_off[col_a];
                            if (cbytes > 0u && coff + (uint64_t)pcnt * (uint64_t)comps * (uint64_t)cbytes <= blen) {
                                if (!m->vc_r && m->vert_cap > 0u) {
                                    m->vc_r = (float *)bobc_alloc(ctx, (size_t)m->vert_cap * sizeof(float));
                                    m->vc_g = (float *)bobc_alloc(ctx, (size_t)m->vert_cap * sizeof(float));
                                    m->vc_b = (float *)bobc_alloc(ctx, (size_t)m->vert_cap * sizeof(float));
                                    if (m->vc_r && m->vc_g && m->vc_b) {
                                        for (uint32_t k = 0; k < m->vert_cap; ++k) {
                                            m->vc_r[k] = 1.0f; m->vc_g[k] = 1.0f; m->vc_b[k] = 1.0f;
                                        }
                                    }
                                }
                                if (m->vc_r && m->vc_g && m->vc_b) {
                                    const uint8_t *cp = bin + coff;
                                    size_t stride = (size_t)comps * (size_t)cbytes;
                                    for (uint32_t i = 0; i < pcnt; ++i) {
                                        const uint8_t *el = cp + (size_t)i * stride;
                                        float cr = 1.0f, cg = 1.0f, cb = 1.0f;
                                        if (cbytes == 4u) {
                                            memcpy(&cr, el + 0, 4); memcpy(&cg, el + 4, 4); memcpy(&cb, el + 8, 4);
                                        } else if (cbytes == 2u) {
                                            cr = (float)bobc_read_le16(el + 0) / 65535.0f;
                                            cg = (float)bobc_read_le16(el + 2) / 65535.0f;
                                            cb = (float)bobc_read_le16(el + 4) / 65535.0f;
                                        } else {
                                            cr = (float)el[0] / 255.0f;
                                            cg = (float)el[1] / 255.0f;
                                            cb = (float)el[2] / 255.0f;
                                        }
                                        m->vc_r[vbase + i] = cr;
                                        m->vc_g[vbase + i] = cg;
                                        m->vc_b[vbase + i] = cb;
                                    }
                                    has_vcol = true;
                                }
                            }
                        }
                        /* Round-trip glTF 2.0 primitive.targets[] morph target POSITION deltas */
                        const char *tgs = strstr(outer, "\"targets\"");
                        if (tgs && tgs < prim_end && cur_mesh_idx == 0u) {
                            const char *tb = strchr(tgs + 9, '[');
                            const char *te = tb ? find_json_array_end(tb, prim_end) : NULL;
                            if (tb && te && tb < prim_end) {
                                uint32_t t_accs[BOBC_MAX_MORPH_TARGETS];
                                uint32_t t_cnt = 0u;
                                const char *tp = tb;
                                while (t_cnt < BOBC_MAX_MORPH_TARGETS && (tp = strchr(tp, '{')) != NULL && tp < te) {
                                    const char *tq = strchr(tp, '}');
                                    if (!tq || tq > te) break;
                                    uint32_t ma = UINT32_MAX;
                                    if (find_json_u32(tp, tq, "POSITION", &ma) && ma < nacc && acc_bv[ma] < nbv &&
                                        acc_ct[ma] == 5126 && acc_type[ma] == 3 && acc_cnt[ma] == pcnt) {
                                        t_accs[t_cnt++] = ma;
                                    }
                                    tp = tq + 1;
                                }
                                if (t_cnt > 0u && !m->morphs && m->vert_cap > 0u) {
                                    m->morphs = (bobc_morph_target_t *)bobc_calloc(ctx, t_cnt, sizeof(bobc_morph_target_t));
                                    if (m->morphs) {
                                        m->morph_count = t_cnt;
                                        for (uint32_t mi = 0; mi < t_cnt; ++mi) {
                                            memcpy(m->morphs[mi].name, m_tnames[mi], 48);
                                            m->morphs[mi].default_weight = m_weights[mi];
                                            m->morphs[mi].dx = (float *)bobc_calloc(ctx, m->vert_cap, sizeof(float));
                                            m->morphs[mi].dy = (float *)bobc_calloc(ctx, m->vert_cap, sizeof(float));
                                            m->morphs[mi].dz = (float *)bobc_calloc(ctx, m->vert_cap, sizeof(float));
                                            uint32_t ma = t_accs[mi];
                                            uint64_t moff = (uint64_t)bv_off[acc_bv[ma]] + (uint64_t)acc_off[ma];
                                            if (m->morphs[mi].dx && m->morphs[mi].dy && m->morphs[mi].dz &&
                                                moff + (uint64_t)pcnt * 12ULL <= blen) {
                                                const uint8_t *mpb = bin + moff;
                                                for (uint32_t i = 0; i < pcnt; ++i) {
                                                    float df[3];
                                                    memcpy(df, mpb + (size_t)i * 12u, 12);
                                                    double gx = wm[0][0]*df[0] + wm[0][1]*df[1] + wm[0][2]*df[2];
                                                    double gy = wm[1][0]*df[0] + wm[1][1]*df[1] + wm[1][2]*df[2];
                                                    double gz = wm[2][0]*df[0] + wm[2][1]*df[1] + wm[2][2]*df[2];
                                                    m->morphs[mi].dx[vbase + i] = (float)gx;
                                                    m->morphs[mi].dy[vbase + i] = (float)(-gz);
                                                    m->morphs[mi].dz[vbase + i] = (float)gy;
                                                }
                                            }
                                        }
                                    }
                                }
                            }
                        }
                        if (idx_a < nacc && acc_bv[idx_a] < nbv) {
                            uint32_t icnt = acc_cnt[idx_a];
                            uint32_t stride = (acc_ct[idx_a] == 5123) ? 2u : 4u;
                            uint64_t ioff = (uint64_t)bv_off[acc_bv[idx_a]] + (uint64_t)acc_off[idx_a];
                            if (ioff + (uint64_t)icnt * stride <= blen) {
                                const uint8_t *ip = bin + ioff;
                                for (uint32_t t = 0; t + 2 < icnt; t += 3) {
                                    uint32_t a = (stride == 2) ? bobc_read_le16(ip + (size_t)t * 2u) : bobc_read_le32(ip + (size_t)t * 4u);
                                    uint32_t b = (stride == 2) ? bobc_read_le16(ip + (size_t)(t + 1) * 2u) : bobc_read_le32(ip + (size_t)(t + 1) * 4u);
                                    uint32_t c = (stride == 2) ? bobc_read_le16(ip + (size_t)(t + 2) * 2u) : bobc_read_le32(ip + (size_t)(t + 2) * 4u);
                                    if (vbase + a < m->vert_count && vbase + b < m->vert_count && vbase + c < m->vert_count) {
                                        bobc_mesh_add_tri(m, vbase + a, vbase + b, vbase + c, 0u);
                                    }
                                }
                            }
                        } else {
                            for (uint32_t t = 0; t + 2 < pcnt; t += 3) {
                                bobc_mesh_add_tri(m, vbase + t, vbase + t + 1, vbase + t + 2, 0u);
                            }
                        }
                        imported_any = true;
                    }
                }
                p = (prim_end > p) ? prim_end : (p + 10);
            }
            cur_mesh_idx++;
            mp = mobj_end;
        }
    }
    /* Round-trip EXT_mesh_gpu_instancing when the imported GLB contains a single instanced node */
    if (gnodes && nnode > 0u && imported_any && cur_mesh_idx == 1u) {
        for (uint32_t ni = 0; ni < nnode; ++ni) {
            if (gnodes[ni].mesh_idx == 0 && gnodes[ni].inst_t < nacc && acc_bv[gnodes[ni].inst_t] < nbv &&
                acc_type[gnodes[ni].inst_t] == 3 && acc_ct[gnodes[ni].inst_t] == 5126) {
                uint32_t icnt = acc_cnt[gnodes[ni].inst_t];
                if (icnt > 0u && icnt <= 4096u) {
                    uint64_t toff = (uint64_t)bv_off[acc_bv[gnodes[ni].inst_t]] + (uint64_t)acc_off[gnodes[ni].inst_t];
                    bool has_r = (gnodes[ni].inst_r < nacc && acc_bv[gnodes[ni].inst_r] < nbv &&
                                  acc_cnt[gnodes[ni].inst_r] == icnt && acc_type[gnodes[ni].inst_r] == 4 && acc_ct[gnodes[ni].inst_r] == 5126);
                    bool has_s = (gnodes[ni].inst_s < nacc && acc_bv[gnodes[ni].inst_s] < nbv &&
                                  acc_cnt[gnodes[ni].inst_s] == icnt && acc_type[gnodes[ni].inst_s] == 3 && acc_ct[gnodes[ni].inst_s] == 5126);
                    uint64_t roff = has_r ? ((uint64_t)bv_off[acc_bv[gnodes[ni].inst_r]] + (uint64_t)acc_off[gnodes[ni].inst_r]) : 0ULL;
                    uint64_t soff = has_s ? ((uint64_t)bv_off[acc_bv[gnodes[ni].inst_s]] + (uint64_t)acc_off[gnodes[ni].inst_s]) : 0ULL;
                    if (toff + (uint64_t)icnt * 12ULL <= blen &&
                        (!has_r || roff + (uint64_t)icnt * 16ULL <= blen) &&
                        (!has_s || soff + (uint64_t)icnt * 12ULL <= blen)) {
                        bobc_instance_t *insts = (bobc_instance_t *)bobc_alloc(ctx, (size_t)icnt * sizeof(bobc_instance_t));
                        if (insts) {
                            const uint8_t *tp = bin + toff;
                            const uint8_t *rp = has_r ? (bin + roff) : NULL;
                            const uint8_t *sp = has_s ? (bin + soff) : NULL;
                            for (uint32_t k = 0; k < icnt; ++k) {
                                float gt[3], gr[4] = {0,0,0,1}, gs[3] = {1,1,1};
                                memcpy(gt, tp + (size_t)k * 12u, 12);
                                if (rp) memcpy(gr, rp + (size_t)k * 16u, 16);
                                if (sp) memcpy(gs, sp + (size_t)k * 12u, 12);
                                /* glTF Y-up -> Bob-C Z-up: (x, -z, y) */
                                insts[k].pos[0] = gt[0];
                                insts[k].pos[1] = -gt[2];
                                insts[k].pos[2] = gt[1];
                                double qx = gr[0], qy = -gr[2], qz = gr[1], qw = gr[3];
                                double rx = atan2(2.0 * (qw * qx + qy * qz), 1.0 - 2.0 * (qx * qx + qy * qy));
                                double ry = asin(bobc_clamp(2.0 * (qw * qy - qz * qx), -1.0, 1.0));
                                double rz = atan2(2.0 * (qw * qz + qx * qy), 1.0 - 2.0 * (qy * qy + qz * qz));
                                insts[k].rot_deg[0] = (float)(rx * (180.0 / BOBC_PI));
                                insts[k].rot_deg[1] = (float)(ry * (180.0 / BOBC_PI));
                                insts[k].rot_deg[2] = (float)(rz * (180.0 / BOBC_PI));
                                insts[k].scale[0] = gs[0];
                                insts[k].scale[1] = gs[2];
                                insts[k].scale[2] = gs[1];
                            }
                            m->instances = insts;
                            m->instance_count = icnt;
                        }
                    }
                }
                break;
            }
        }
    }
    free(gnodes);

    if (!imported_any && nbv > 0 && nacc > 0) {
        /* Fallback: first VEC3 + first SCALAR */
        uint32_t pos_a = UINT32_MAX, idx_a = UINT32_MAX;
        for (uint32_t i = 0; i < nacc; ++i) {
            if (pos_a == UINT32_MAX && acc_type[i] == 3 && acc_ct[i] == 5126) pos_a = i;
            else if (idx_a == UINT32_MAX && acc_type[i] == 1 && (acc_ct[i] == 5123 || acc_ct[i] == 5125)) idx_a = i;
        }
        if (pos_a < nacc && acc_bv[pos_a] < nbv) {
            uint64_t poff = (uint64_t)bv_off[acc_bv[pos_a]] + (uint64_t)acc_off[pos_a];
            uint32_t pcnt = acc_cnt[pos_a];
            if (poff + (uint64_t)pcnt * 12ULL <= blen) {
                const uint8_t *vp = bin + poff;
                for (uint32_t i = 0; i < pcnt; ++i) {
                    float f[3]; memcpy(f, vp + (size_t)i * 12u, 12);
                    bobc_mesh_add_vert(m, f[0], -f[2], f[1]);
                }
                if (idx_a < nacc && acc_bv[idx_a] < nbv) {
                    uint32_t stride = (acc_ct[idx_a] == 5123) ? 2u : 4u;
                    uint32_t icnt = acc_cnt[idx_a];
                    uint64_t ioff = (uint64_t)bv_off[acc_bv[idx_a]] + (uint64_t)acc_off[idx_a];
                    if (ioff + (uint64_t)icnt * stride <= blen) {
                        const uint8_t *ip = bin + ioff;
                        for (uint32_t t = 0; t + 2 < icnt; t += 3) {
                            uint32_t a = (stride == 2) ? bobc_read_le16(ip + (size_t)t * 2u) : bobc_read_le32(ip + (size_t)t * 4u);
                            uint32_t b = (stride == 2) ? bobc_read_le16(ip + (size_t)(t + 1) * 2u) : bobc_read_le32(ip + (size_t)(t + 1) * 4u);
                            uint32_t c = (stride == 2) ? bobc_read_le16(ip + (size_t)(t + 2) * 2u) : bobc_read_le32(ip + (size_t)(t + 2) * 4u);
                            if (a < m->vert_count && b < m->vert_count && c < m->vert_count) {
                                bobc_mesh_add_tri(m, a, b, c, 0u);
                            }
                        }
                    }
                }
            }
        }
    }

    /* Helper-inline style: collect all top-level material objects from "materials":[...] */
    typedef struct { const char *s; const char *e; } glb_slice_t;
    glb_slice_t mat_slices[128];
    uint32_t nmat_slices = 0u;
    const char *mats_s = strstr(jstr, "\"materials\"");
    if (mats_s && mats_s < jend) {
        const char *mat_end = find_json_array_end(mats_s, jend);
        const char *p = strchr(mats_s, '[');
        if (p && p < mat_end) {
            p++;
            while (p < mat_end && nmat_slices < 128u) {
                const char *o = strchr(p, '{');
                if (!o || o >= mat_end) break;
                int depth = 0;
                const char *oe = mat_end;
                for (const char *s = o; s < mat_end; ++s) {
                    if (*s == '{') depth++;
                    else if (*s == '}') { if (--depth == 0) { oe = s + 1; break; } }
                }
                mat_slices[nmat_slices].s = o;
                mat_slices[nmat_slices].e = oe;
                nmat_slices++;
                p = oe;
            }
        }
    }

    /* Decode a GLB material slice into a bobc_material_t (gamma-exact sRGB + full 15-extension round-trip) */
    uint32_t tex_idx = UINT32_MAX;
    #define BOBC_PARSE_GLB_MAT(MS_, ME_, DST_, TEX_OUT_) do { \
        const char *_ms = (MS_), *_me = (ME_); \
        bobc_material_t *_dm = (DST_); \
        float _bc[4] = { 1, 1, 1, 1 }; \
        if (find_json_vec4(_ms, _me, "baseColorFactor", _bc)) { \
            for (int _k = 0; _k < 3; ++_k) { \
                double _v = bobc_clamp((double)_bc[_k], 0.0, 1.0); \
                double _sv = (_v <= 0.0031308) ? (12.92 * _v) : (1.055 * pow(_v, 1.0 / 2.4) - 0.055); \
                _dm->color[_k] = (float)bobc_clamp(_sv, 0.0, 1.0); \
            } \
            _dm->color[3] = _bc[3]; \
            _dm->is_set = true; \
        } \
        float _mf = 0.0f, _rf = 0.5f, _cf = 0.0f, _ccr = -1.0f, _tf = 0.0f, _iorf = 1.5f, _af = 0.0f, _arot = 0.0f, _ef = 1.0f; \
        if (find_json_f32(_ms, _me, "metallicFactor", &_mf)) { _dm->metallic = _mf; _dm->is_set = true; } \
        if (find_json_f32(_ms, _me, "roughnessFactor", &_rf)) { _dm->roughness = _rf; _dm->is_set = true; } \
        if (find_json_f32(_ms, _me, "clearcoatFactor", &_cf)) { _dm->clearcoat = _cf; _dm->is_set = true; } \
        if (find_json_f32(_ms, _me, "clearcoatRoughnessFactor", &_ccr)) { _dm->clearcoat_roughness = _ccr; _dm->is_set = true; } \
        if (find_json_f32(_ms, _me, "transmissionFactor", &_tf)) { _dm->transmission = _tf; _dm->is_set = true; } \
        if (find_json_f32(_ms, _me, "ior", &_iorf)) { _dm->ior = _iorf; _dm->is_set = true; } \
        float _thf = 0.0f, _adf = 0.0f, _irf = 0.0f, _irior = 1.3f, _irnm = 380.0f, _dispf = 0.0f, _spf = 1.0f, _shr = -1.0f; \
        if (find_json_f32(_ms, _me, "thicknessFactor", &_thf)) { _dm->thickness = _thf; _dm->is_set = true; } \
        if (find_json_f32(_ms, _me, "attenuationDistance", &_adf)) { _dm->atten_dist = _adf; _dm->is_set = true; } \
        float _ac[3] = { 1, 1, 1 }; \
        if (find_json_vec3(_ms, _me, "attenuationColor", _ac)) { \
            for (int _k = 0; _k < 3; ++_k) { \
                double _v = bobc_clamp((double)_ac[_k], 0.0, 1.0); \
                double _sv = (_v <= 0.0031308) ? (12.92 * _v) : (1.055 * pow(_v, 1.0 / 2.4) - 0.055); \
                _dm->atten_color[_k] = (float)bobc_clamp(_sv, 0.0, 1.0); \
            } \
            _dm->is_set = true; \
        } \
        if (find_json_f32(_ms, _me, "iridescenceFactor", &_irf)) { _dm->iridescence = _irf; _dm->is_set = true; } \
        if (find_json_f32(_ms, _me, "iridescenceIor", &_irior)) { _dm->irid_ior = _irior; _dm->is_set = true; } \
        if (find_json_f32(_ms, _me, "iridescenceThicknessMaximum", &_irnm)) { _dm->irid_thickness = _irnm; _dm->is_set = true; } \
        if (find_json_f32(_ms, _me, "dispersion", &_dispf)) { _dm->dispersion = _dispf; _dm->is_set = true; } \
        if (find_json_f32(_ms, _me, "specularFactor", &_spf)) { _dm->spec_factor = _spf; _dm->is_set = true; } \
        float _spc[3] = { 1, 1, 1 }; \
        if (find_json_vec3(_ms, _me, "specularColorFactor", _spc)) { \
            for (int _k = 0; _k < 3; ++_k) { \
                double _v = bobc_clamp((double)_spc[_k], 0.0, 1.0); \
                double _sv = (_v <= 0.0031308) ? (12.92 * _v) : (1.055 * pow(_v, 1.0 / 2.4) - 0.055); \
                _dm->spec_color[_k] = (float)bobc_clamp(_sv, 0.0, 1.0); \
            } \
            _dm->is_set = true; \
        } \
        if (find_json_f32(_ms, _me, "anisotropyStrength", &_af)) { _dm->aniso = _af; _dm->is_set = true; } \
        if (find_json_f32(_ms, _me, "anisotropyRotation", &_arot)) { _dm->aniso_rot_deg = (float)((double)_arot * (180.0 / BOBC_PI)); _dm->is_set = true; } \
        float _sc[3] = { 0, 0, 0 }; \
        if (find_json_vec3(_ms, _me, "sheenColorFactor", _sc)) { \
            float _smax = _sc[0] > _sc[1] ? _sc[0] : _sc[1]; \
            if (_sc[2] > _smax) _smax = _sc[2]; \
            if (_smax > 0.001f) { \
                _dm->sheen = _smax; \
                for (int _k = 0; _k < 3; ++_k) { \
                    double _v = bobc_clamp((double)_sc[_k] / (double)_smax, 0.0, 1.0); \
                    double _sv = (_v <= 0.0031308) ? (12.92 * _v) : (1.055 * pow(_v, 1.0 / 2.4) - 0.055); \
                    _dm->sheen_color[_k] = (float)bobc_clamp(_sv, 0.0, 1.0); \
                } \
                _dm->has_sheen_color = true; \
                _dm->is_set = true; \
            } \
        } \
        if (find_json_f32(_ms, _me, "sheenRoughnessFactor", &_shr)) { _dm->sheen_roughness = _shr; _dm->is_set = true; } \
        float _em[3] = { 0, 0, 0 }; \
        if (find_json_vec3(_ms, _me, "emissiveFactor", _em)) { \
            float _emax = _em[0] > _em[1] ? _em[0] : _em[1]; \
            if (_em[2] > _emax) _emax = _em[2]; \
            if (_emax > 0.001f) { \
                for (int _k = 0; _k < 3; ++_k) { \
                    double _v = bobc_clamp((double)_em[_k], 0.0, 1.0); \
                    double _sv = (_v <= 0.0031308) ? (12.92 * _v) : (1.055 * pow(_v, 1.0 / 2.4) - 0.055); \
                    _dm->emissive[_k] = (float)bobc_clamp(_sv, 0.0, 1.0); \
                } \
                _dm->emission = find_json_f32(_ms, _me, "emissiveStrength", &_ef) ? _ef : 1.0f; \
                _dm->is_set = true; \
            } \
        } \
        float _dtf = 0.0f; \
        if (find_json_f32(_ms, _me, "diffuseTransmissionFactor", &_dtf)) { _dm->diffuse_trans = _dtf; _dm->is_set = true; } \
        float _dtc[3] = { 1, 1, 1 }; \
        if (find_json_vec3(_ms, _me, "diffuseTransmissionColorFactor", _dtc)) { \
            for (int _k = 0; _k < 3; ++_k) { \
                double _v = bobc_clamp((double)_dtc[_k], 0.0, 1.0); \
                double _sv = (_v <= 0.0031308) ? (12.92 * _v) : (1.055 * pow(_v, 1.0 / 2.4) - 0.055); \
                _dm->diffuse_trans_color[_k] = (float)bobc_clamp(_sv, 0.0, 1.0); \
            } \
            _dm->has_diffuse_trans_color = true; \
            _dm->is_set = true; \
        } \
        const char *_unlit_s = strstr(_ms, "\"KHR_materials_unlit\""); \
        if (_unlit_s && _unlit_s < _me) { _dm->unlit = true; _dm->is_set = true; } \
        const char *_ktt = strstr(_ms, "\"KHR_texture_transform\""); \
        if (_ktt && _ktt < _me) { \
            const char *_kb = strchr(_ktt + 23, '{'); \
            const char *_ke = _kb ? strchr(_kb, '}') : NULL; \
            if (_kb && _ke && _ke < _me) { \
                float _off2[2] = { 0.0f, 0.0f }, _sc2[2] = { 1.0f, 1.0f }, _rotr = 0.0f; \
                if (find_json_vec2(_kb, _ke, "offset", _off2)) { _dm->uv_offset[0] = _off2[0]; _dm->uv_offset[1] = _off2[1]; } \
                if (find_json_vec2(_kb, _ke, "scale", _sc2)) { _dm->uv_scale[0] = _sc2[0]; _dm->uv_scale[1] = _sc2[1]; } \
                if (find_json_f32(_kb, _ke, "rotation", &_rotr)) { _dm->uv_rot_deg = (float)((double)_rotr * (180.0 / BOBC_PI)); } \
                _dm->is_set = true; \
            } \
        } \
        if ((TEX_OUT_) != NULL) { \
            const char *_bct = strstr(_ms, "\"baseColorTexture\""); \
            if (_bct && _bct < _me) find_json_u32(_bct, _me, "index", (TEX_OUT_)); \
        } \
    } while (0)

    if (nmat_slices > 0u) {
        BOBC_PARSE_GLB_MAT(mat_slices[0].s, mat_slices[0].e, &m->mat, &tex_idx);
    }

    /* Lossless KHR_materials_variants import: root variants[] + primitive mappings[] */
    if (nmat_slices > 0u) {
        char var_names[BOBC_MAX_MAT_VARIANTS][64];
        uint32_t nvars = 0u;
        /* Root "variants" array contains objects {"name":...}, whereas primitive mappings have "variants":[0,1] */
        for (const char *scan = jstr; scan && scan < jend && nvars == 0u; ) {
            const char *vs_s = strstr(scan, "\"variants\"");
            if (!vs_s || vs_s >= jend) break;
            const char *va_s = strchr(vs_s + 10, '[');
            const char *va_e = va_s ? find_json_array_end(va_s, jend) : NULL;
            if (va_s && va_e && va_e <= jend) {
                const char *first_nonws = va_s + 1;
                while (first_nonws < va_e && (*first_nonws == ' ' || *first_nonws == '\t' || *first_nonws == '\n' || *first_nonws == '\r')) first_nonws++;
                if (first_nonws < va_e && *first_nonws == '{') {
                    const char *vp = first_nonws;
                    while (vp < va_e && nvars < BOBC_MAX_MAT_VARIANTS) {
                        const char *vo = strchr(vp, '{');
                        if (!vo || vo >= va_e) break;
                        const char *ve = strchr(vo, '}');
                        if (!ve || ve > va_e) break;
                        const char *nk = strstr(vo, "\"name\"");
                        if (nk && nk < ve) {
                            const char *col = strchr(nk + 6, ':');
                            const char *q1 = col ? strchr(col + 1, '"') : NULL;
                            const char *q2 = q1 ? strchr(q1 + 1, '"') : NULL;
                            if (q1 && q2 && q2 < ve) {
                                size_t nl = (size_t)(q2 - (q1 + 1));
                                if (nl >= 64u) nl = 63u;
                                memcpy(var_names[nvars], q1 + 1, nl);
                                var_names[nvars][nl] = '\0';
                                nvars++;
                            }
                        }
                        vp = ve + 1;
                    }
                    break;
                }
            }
            scan = vs_s + 10;
        }
        const char *mp_s = (nvars > 0u) ? strstr(jstr, "\"mappings\"") : NULL;
        if (mp_s && mp_s < jend) {
            const char *ma_s = strchr(mp_s + 10, '[');
            const char *ma_e = ma_s ? find_json_array_end(ma_s, jend) : NULL;
            if (ma_s && ma_e && ma_e <= jend) {
                const char *mp = ma_s + 1;
                while (mp < ma_e && m->mat_variant_count < BOBC_MAX_MAT_VARIANTS) {
                    const char *mo = strchr(mp, '{');
                    if (!mo || mo >= ma_e) break;
                    int depth = 0;
                    const char *me = ma_e;
                    for (const char *s = mo; s < ma_e; ++s) {
                        if (*s == '{') depth++;
                        else if (*s == '}') { if (--depth == 0) { me = s + 1; break; } }
                    }
                    uint32_t mat_i = UINT32_MAX;
                    const char *mvar_s = strstr(mo, "\"variants\"");
                    if (find_json_u32(mo, me, "material", &mat_i) && mat_i < nmat_slices && mvar_s && mvar_s < me) {
                        const char *vb = strchr(mvar_s + 10, '[');
                        const char *ve = vb ? strchr(vb, ']') : NULL;
                        if (vb && ve && ve < me) {
                            const char *np = vb + 1;
                            while (np < ve && m->mat_variant_count < BOBC_MAX_MAT_VARIANTS) {
                                while (np < ve && (*np == ' ' || *np == ',' || *np == '\t' || *np == '\n')) np++;
                                if (np >= ve || *np < '0' || *np > '9') break;
                                uint32_t vi = 0u;
                                while (np < ve && *np >= '0' && *np <= '9') {
                                    vi = vi * 10u + (uint32_t)(*np - '0');
                                    np++;
                                }
                                if (vi < nvars) {
                                    bool dup = false;
                                    for (uint32_t k = 0; k < m->mat_variant_count; ++k) {
                                        if (strcmp(m->mat_variants[k].name, var_names[vi]) == 0) { dup = true; break; }
                                    }
                                    if (!dup) {
                                        bobc_mat_variant_t *nv = (bobc_mat_variant_t *)bobc_realloc(
                                            ctx, m->mat_variants,
                                            (size_t)m->mat_variant_count * sizeof(bobc_mat_variant_t),
                                            (size_t)(m->mat_variant_count + 1u) * sizeof(bobc_mat_variant_t));
                                        if (nv) {
                                            m->mat_variants = nv;
                                            bobc_mat_variant_t *dstv = &m->mat_variants[m->mat_variant_count++];
                                            memset(dstv, 0, sizeof(*dstv));
                                            snprintf(dstv->name, sizeof(dstv->name), "%s", var_names[vi]);
                                            bobc_material_default(&dstv->mat);
                                            BOBC_PARSE_GLB_MAT(mat_slices[mat_i].s, mat_slices[mat_i].e, &dstv->mat, (uint32_t *)NULL);
                                        }
                                    }
                                }
                            }
                        }
                    }
                    mp = me;
                }
            }
        }
    }
    #undef BOBC_PARSE_GLB_MAT

    /* Decode embedded GLB PNG/JPEG texture via images[] / textures[] */
    uint32_t img_idx = UINT32_MAX;
    if (tex_idx != UINT32_MAX) {
        const char *texs_s = strstr(jstr, "\"textures\"");
        if (texs_s && texs_s < jend) {
            const char *t_end = find_json_array_end(texs_s, jend);
            const char *p = texs_s;
            uint32_t cur = 0;
            while ((p = strchr(p, '{')) != NULL && p < t_end) {
                const char *q = strchr(p, '}');
                if (!q || q > t_end) break;
                if (cur == tex_idx) { find_json_u32(p, q, "source", &img_idx); break; }
                cur++; p = q + 1;
            }
        }
    }
    const char *imgs_s = strstr(jstr, "\"images\"");
    if (imgs_s && imgs_s < jend && nbv > 0) {
        if (img_idx == UINT32_MAX && tex_idx != UINT32_MAX) img_idx = 0;
        if (img_idx != UINT32_MAX) {
            const char *i_end = find_json_array_end(imgs_s, jend);
            const char *p = imgs_s;
            uint32_t cur = 0;
            while ((p = strchr(p, '{')) != NULL && p < i_end) {
                const char *q = strchr(p, '}');
                if (!q || q > i_end) break;
                if (cur == img_idx) {
                    uint32_t ibv = UINT32_MAX;
                    if (find_json_u32(p, q, "bufferView", &ibv) && ibv < nbv) {
                        uint64_t ioff = bv_off[ibv];
                        uint64_t ilen = bv_len[ibv];
                        if (ioff + ilen <= blen && ilen > 8) {
                            bobc_texture_t *tex = bobc_texture_decode_bytes(ctx, bin + ioff, (size_t)ilen);
                            if (tex) {
                                if (m->mat.tex) bobc_texture_release(m->mat.tex);
                                m->mat.tex = tex;
                            }
                        }
                    }
                    break;
                }
                cur++; p = q + 1;
            }
        }
    }

    if (has_uv) m->has_uvs = true;
    if (has_vcol) m->has_vcol = true;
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
