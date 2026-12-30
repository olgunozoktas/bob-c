#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <stdlib.h>
#ifndef PATH_MAX
#define PATH_MAX MAX_PATH
#endif
#else
#ifndef _XOPEN_SOURCE
#define _XOPEN_SOURCE 700
#endif
#include <limits.h>
#include <sys/stat.h>
#ifndef PATH_MAX
#define PATH_MAX 4096
#endif
#endif
#include "core/internal.h"

/* =========================================================================
 * Agent-First Node-Free Native Stdio JSON-RPC 2.0 MCP Server (`bobc mcp`)
 *
 * Transport:
 *   Auto-detects both newline-delimited JSON-RPC (MCP 2025-06-18 stdio)
 *   AND `Content-Length: N\r\n\r\n` framed stdio (LSP/legacy MCP clients).
 *   Protocol JSON stays strictly on stdout; diagnostics go to stderr.
 *
 * Parser:
 *   Full recursive-descent JSON parser (objects, arrays, numbers, booleans,
 *   null, strings with full escape + \uXXXX UTF-8 decoding, arbitrary key
 *   ordering, recursion depth guard).
 *
 * 10 Agent-First CAD Tools:
 *   1. spec         — language reference, topics, and GBNF grammar
 *   2. eval         — full script / incremental patch / parametric `set`
 *                     overrides + structured semantic diff vs previous rev
 *   3. tx           — O(1) checkpoint / rollback / undo / list / reset
 *   4. inspect      — full JSON diagnostics + center of mass + FDM overhang %
 *   5. measure      — part-to-part clearance, collision matrix, Z-slice
 *   6. verify       — DFM & design-contract gate with actionable repair hints
 *   7. render       — draft/wire/section/pbr + inline MCP base64 PNG `image`
 *   8. export       — export to any of 15+ CAD/mesh/SVG formats
 *   9. sweep        — parametric sweep & binary-search target-volume solver
 *  10. live_preview — offline loopback WASM studio info
 * ========================================================================= */

/* ---- Minimal Recursive-Descent JSON Parser ---- */

typedef enum {
    J_NULL = 0, J_BOOL, J_NUM, J_STR, J_ARR, J_OBJ
} jtype_t;

typedef struct jval jval_t;
typedef struct {
    char *key;
    jval_t *val;
} jkv_t;

struct jval {
    jtype_t type;
    bool bval;
    double nval;
    char *sval;
    size_t slen;
    jval_t **items;
    size_t count;
    jkv_t *kvs;
};

static void jval_free(jval_t *v) {
    if (!v) return;
    if (v->type == J_STR) free(v->sval);
    else if (v->type == J_ARR) {
        for (size_t i = 0; i < v->count; ++i) jval_free(v->items[i]);
        free(v->items);
    } else if (v->type == J_OBJ) {
        for (size_t i = 0; i < v->count; ++i) {
            free(v->kvs[i].key);
            jval_free(v->kvs[i].val);
        }
        free(v->kvs);
    }
    free(v);
}

typedef struct {
    const char *p;
    int depth;
} jparse_t;

static void jp_ws(jparse_t *jp) {
    while (*jp->p == ' ' || *jp->p == '\t' || *jp->p == '\r' || *jp->p == '\n') jp->p++;
}

static int hex_val(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

static char *jp_string(jparse_t *jp, size_t *out_len) {
    if (*jp->p != '"') return NULL;
    jp->p++;
    size_t cap = 64, len = 0;
    char *buf = (char *)malloc(cap);
    if (!buf) return NULL;
    while (*jp->p && *jp->p != '"') {
        if (len + 8 >= cap) {
            cap *= 2;
            char *nb = (char *)realloc(buf, cap);
            if (!nb) { free(buf); return NULL; }
            buf = nb;
        }
        if (*jp->p == '\\') {
            jp->p++;
            char c = *jp->p;
            if (!c) { free(buf); return NULL; }
            jp->p++;
            switch (c) {
                case '"':  buf[len++] = '"'; break;
                case '\\': buf[len++] = '\\'; break;
                case '/':  buf[len++] = '/'; break;
                case 'b':  buf[len++] = '\b'; break;
                case 'f':  buf[len++] = '\f'; break;
                case 'n':  buf[len++] = '\n'; break;
                case 'r':  buf[len++] = '\r'; break;
                case 't':  buf[len++] = '\t'; break;
                case 'u': {
                    int h0 = hex_val(jp->p[0]), h1 = jp->p[0] ? hex_val(jp->p[1]) : -1;
                    int h2 = (h1 >= 0) ? hex_val(jp->p[2]) : -1;
                    int h3 = (h2 >= 0) ? hex_val(jp->p[3]) : -1;
                    if (h0 < 0 || h1 < 0 || h2 < 0 || h3 < 0) { free(buf); return NULL; }
                    unsigned cp = (unsigned)((h0 << 12) | (h1 << 8) | (h2 << 4) | h3);
                    jp->p += 4;
                    if (cp < 0x80) buf[len++] = (char)cp;
                    else if (cp < 0x800) {
                        buf[len++] = (char)(0xC0 | (cp >> 6));
                        buf[len++] = (char)(0x80 | (cp & 0x3F));
                    } else {
                        buf[len++] = (char)(0xE0 | (cp >> 12));
                        buf[len++] = (char)(0x80 | ((cp >> 6) & 0x3F));
                        buf[len++] = (char)(0x80 | (cp & 0x3F));
                    }
                    break;
                }
                default: buf[len++] = c; break;
            }
        } else {
            buf[len++] = *jp->p++;
        }
    }
    if (*jp->p != '"') { free(buf); return NULL; }
    jp->p++;
    buf[len] = '\0';
    if (out_len) *out_len = len;
    return buf;
}

static jval_t *jp_value(jparse_t *jp);

static jval_t *jp_array(jparse_t *jp) {
    jp->p++; /* '[' */
    jval_t *arr = (jval_t *)calloc(1, sizeof(jval_t));
    if (!arr) return NULL;
    arr->type = J_ARR;
    size_t cap = 0;
    jp_ws(jp);
    if (*jp->p == ']') { jp->p++; return arr; }
    for (;;) {
        jp_ws(jp);
        jval_t *item = jp_value(jp);
        if (!item) { jval_free(arr); return NULL; }
        if (arr->count == cap) {
            cap = cap ? cap * 2 : 8;
            jval_t **ni = (jval_t **)realloc(arr->items, cap * sizeof(jval_t *));
            if (!ni) { jval_free(item); jval_free(arr); return NULL; }
            arr->items = ni;
        }
        arr->items[arr->count++] = item;
        jp_ws(jp);
        if (*jp->p == ',') { jp->p++; continue; }
        if (*jp->p == ']') { jp->p++; return arr; }
        jval_free(arr);
        return NULL;
    }
}

static jval_t *jp_object(jparse_t *jp) {
    jp->p++; /* '{' */
    jval_t *obj = (jval_t *)calloc(1, sizeof(jval_t));
    if (!obj) return NULL;
    obj->type = J_OBJ;
    size_t cap = 0;
    jp_ws(jp);
    if (*jp->p == '}') { jp->p++; return obj; }
    for (;;) {
        jp_ws(jp);
        char *key = jp_string(jp, NULL);
        if (!key) { jval_free(obj); return NULL; }
        jp_ws(jp);
        if (*jp->p != ':') { free(key); jval_free(obj); return NULL; }
        jp->p++;
        jp_ws(jp);
        jval_t *val = jp_value(jp);
        if (!val) { free(key); jval_free(obj); return NULL; }
        if (obj->count == cap) {
            cap = cap ? cap * 2 : 8;
            jkv_t *nk = (jkv_t *)realloc(obj->kvs, cap * sizeof(jkv_t));
            if (!nk) { free(key); jval_free(val); jval_free(obj); return NULL; }
            obj->kvs = nk;
        }
        obj->kvs[obj->count].key = key;
        obj->kvs[obj->count].val = val;
        obj->count++;
        jp_ws(jp);
        if (*jp->p == ',') { jp->p++; continue; }
        if (*jp->p == '}') { jp->p++; return obj; }
        jval_free(obj);
        return NULL;
    }
}

static jval_t *jp_value(jparse_t *jp) {
    if (jp->depth > 64) return NULL;
    jp_ws(jp);
    char c = *jp->p;
    if (c == '{') { jp->depth++; jval_t *v = jp_object(jp); jp->depth--; return v; }
    if (c == '[') { jp->depth++; jval_t *v = jp_array(jp); jp->depth--; return v; }
    if (c == '"') {
        size_t slen = 0;
        char *s = jp_string(jp, &slen);
        if (!s) return NULL;
        jval_t *v = (jval_t *)calloc(1, sizeof(jval_t));
        if (!v) { free(s); return NULL; }
        v->type = J_STR; v->sval = s; v->slen = slen;
        return v;
    }
    if (strncmp(jp->p, "true", 4) == 0) {
        jp->p += 4;
        jval_t *v = (jval_t *)calloc(1, sizeof(jval_t));
        if (v) { v->type = J_BOOL; v->bval = true; }
        return v;
    }
    if (strncmp(jp->p, "false", 5) == 0) {
        jp->p += 5;
        jval_t *v = (jval_t *)calloc(1, sizeof(jval_t));
        if (v) { v->type = J_BOOL; v->bval = false; }
        return v;
    }
    if (strncmp(jp->p, "null", 4) == 0) {
        jp->p += 4;
        jval_t *v = (jval_t *)calloc(1, sizeof(jval_t));
        if (v) v->type = J_NULL;
        return v;
    }
    if (c == '-' || (c >= '0' && c <= '9')) {
        char *end = NULL;
        double d = strtod(jp->p, &end);
        if (end == jp->p) return NULL;
        jp->p = end;
        jval_t *v = (jval_t *)calloc(1, sizeof(jval_t));
        if (v) { v->type = J_NUM; v->nval = d; }
        return v;
    }
    return NULL;
}

static jval_t *json_parse(const char *src) {
    jparse_t jp = { src, 0 };
    return jp_value(&jp);
}

static const jval_t *j_get(const jval_t *obj, const char *key) {
    if (!obj || obj->type != J_OBJ) return NULL;
    for (size_t i = 0; i < obj->count; ++i) {
        if (strcmp(obj->kvs[i].key, key) == 0) return obj->kvs[i].val;
    }
    return NULL;
}

static const char *j_str(const jval_t *v) {
    return (v && v->type == J_STR) ? v->sval : NULL;
}

static double j_num(const jval_t *v, double def_val) {
    return (v && v->type == J_NUM) ? v->nval : def_val;
}

static int j_int(const jval_t *v, int def_val) {
    return (v && v->type == J_NUM) ? (int)v->nval : def_val;
}

static bool j_bool(const jval_t *v, bool def_val) {
    return (v && v->type == J_BOOL) ? v->bval : def_val;
}

/* ---- Dynamic Byte/String Buffer & Base64 ---- */

typedef struct {
    char *buf;
    size_t len;
    size_t cap;
} str_sink_t;

static bobc_status_t sink_write(void *ud, const uint8_t *data, size_t len) {
    str_sink_t *s = (str_sink_t *)ud;
    if (s->len + len + 1 > s->cap) {
        size_t nc = s->cap ? s->cap * 2 : 1024;
        while (nc < s->len + len + 1) nc *= 2;
        char *nb = (char *)realloc(s->buf, nc);
        if (!nb) return BOBC_ERR_OOM;
        s->buf = nb; s->cap = nc;
    }
    memcpy(s->buf + s->len, data, len);
    s->len += len;
    s->buf[s->len] = '\0';
    return BOBC_OK;
}

static void sink_puts(str_sink_t *s, const char *str) {
    if (str) sink_write(s, (const uint8_t *)str, strlen(str));
}

static void sink_printf(str_sink_t *s, const char *fmt, ...) {
    char tmp[1024];
    va_list ap, ap2;
    va_start(ap, fmt);
    va_copy(ap2, ap);
    int n = vsnprintf(tmp, sizeof(tmp), fmt, ap);
    va_end(ap);
    if (n > 0) {
        if ((size_t)n < sizeof(tmp)) {
            sink_write(s, (const uint8_t *)tmp, (size_t)n);
        } else {
            char *dyn = (char *)malloc((size_t)n + 1u);
            if (dyn) {
                vsnprintf(dyn, (size_t)n + 1u, fmt, ap2);
                sink_write(s, (const uint8_t *)dyn, (size_t)n);
                free(dyn);
            }
        }
    }
    va_end(ap2);
}

static bool ascii_ieq_prefix(const char *s, const char *lit, size_t n) {
    for (size_t i = 0; i < n; ++i) {
        unsigned char a = (unsigned char)s[i];
        unsigned char b = (unsigned char)lit[i];
        if (!a) return false;
        if (a >= 'A' && a <= 'Z') a = (unsigned char)(a - 'A' + 'a');
        if (b >= 'A' && b <= 'Z') b = (unsigned char)(b - 'A' + 'a');
        if (a != b) return false;
    }
    return true;
}

static bool source_has_ident(const char *src, const char *ident) {
    if (!src || !ident || !ident[0]) return false;
    size_t n = strlen(ident);
    const char *p = src;
    while ((p = strstr(p, ident)) != NULL) {
        bool left_ok = (p == src) || !(isalnum((unsigned char)p[-1]) || p[-1] == '_');
        bool right_ok = !(isalnum((unsigned char)p[n]) || p[n] == '_');
        if (left_ok && right_ok) return true;
        p += n;
    }
    return false;
}

static void sink_json_str(str_sink_t *s, const char *str) {
    sink_write(s, (const uint8_t *)"\"", 1);
    if (str) {
        for (const unsigned char *p = (const unsigned char *)str; *p; ++p) {
            if (*p == '"' || *p == '\\') {
                uint8_t esc[2] = { '\\', *p };
                sink_write(s, esc, 2);
            } else if (*p == '\n') sink_puts(s, "\\n");
            else if (*p == '\r') sink_puts(s, "\\r");
            else if (*p == '\t') sink_puts(s, "\\t");
            else if (*p < 0x20) sink_printf(s, "\\u%04x", (unsigned)*p);
            else sink_write(s, p, 1);
        }
    }
    sink_write(s, (const uint8_t *)"\"", 1);
}

static void sink_base64(str_sink_t *s, const uint8_t *data, size_t len) {
    static const char tbl[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    char blk[4];
    size_t i = 0;
    for (; i + 3 <= len; i += 3) {
        uint32_t v = ((uint32_t)data[i] << 16) | ((uint32_t)data[i + 1] << 8) | (uint32_t)data[i + 2];
        blk[0] = tbl[(v >> 18) & 63];
        blk[1] = tbl[(v >> 12) & 63];
        blk[2] = tbl[(v >> 6) & 63];
        blk[3] = tbl[v & 63];
        sink_write(s, (const uint8_t *)blk, 4);
    }
    if (i < len) {
        uint32_t v = (uint32_t)data[i] << 16;
        if (i + 1 < len) v |= (uint32_t)data[i + 1] << 8;
        blk[0] = tbl[(v >> 18) & 63];
        blk[1] = tbl[(v >> 12) & 63];
        blk[2] = (i + 1 < len) ? tbl[(v >> 6) & 63] : '=';
        blk[3] = '=';
        sink_write(s, (const uint8_t *)blk, 4);
    }
}

static void format_json_id(const jval_t *idv, str_sink_t *s) {
    if (!idv || idv->type == J_NULL) sink_puts(s, "null");
    else if (idv->type == J_STR) sink_json_str(s, idv->sval);
    else if (idv->type == J_NUM) {
        double d = idv->nval;
        if (d == (double)(int64_t)d) sink_printf(s, "%lld", (long long)(int64_t)d);
        else sink_printf(s, "%.17g", d);
    } else sink_puts(s, "null");
}

static void emit_frame(const str_sink_t *payload, bool use_content_length) {
    if (!payload || !payload->buf) return;
    if (use_content_length) {
        printf("Content-Length: %zu\r\n\r\n", payload->len);
        fwrite(payload->buf, 1, payload->len, stdout);
    } else {
        fwrite(payload->buf, 1, payload->len, stdout);
        putchar('\n');
    }
    fflush(stdout);
}

/* Read one message from stdin: supports both Content-Length framed and line-delimited JSON */
static char *read_mcp_message(bool *out_used_cl) {
    *out_used_cl = false;
    int ch;
    for (;;) {
        ch = fgetc(stdin);
        if (ch == EOF) return NULL;
        if (ch == ' ' || ch == '\t' || ch == '\r' || ch == '\n') continue;
        ungetc(ch, stdin);
        break;
    }

    if (ch == '{' || ch == '[') {
        size_t cap = 4096, len = 0;
        char *buf = (char *)malloc(cap);
        if (!buf) return NULL;
        while ((ch = fgetc(stdin)) != EOF && ch != '\n') {
            if (len + 2 >= cap) {
                cap *= 2;
                if (cap > 16u * 1024u * 1024u) { free(buf); return NULL; }
                char *nb = (char *)realloc(buf, cap);
                if (!nb) { free(buf); return NULL; }
                buf = nb;
            }
            buf[len++] = (char)ch;
        }
        buf[len] = '\0';
        return buf;
    }

    /* Header-framed MCP (`Content-Length: N\r\n\r\n`, case-insensitive per RFC 9110) */
    size_t content_len = 0;
    char hdr[512];
    while (fgets(hdr, sizeof(hdr), stdin)) {
        if (hdr[0] == '\r' || hdr[0] == '\n') break;
        if (ascii_ieq_prefix(hdr, "content-length:", 15)) {
            content_len = (size_t)strtoull(hdr + 15, NULL, 10);
        }
    }
    if (content_len == 0 || content_len > 16u * 1024u * 1024u) return NULL;
    char *buf = (char *)malloc(content_len + 1);
    if (!buf) return NULL;
    if (fread(buf, 1, content_len, stdin) != content_len) { free(buf); return NULL; }
    buf[content_len] = '\0';
    *out_used_cl = true;
    return buf;
}

/* ---- Snapshot for Semantic Diff across evals ---- */

typedef struct {
    char name[128];
    double volume;
    uint32_t tris;
    bool watertight;
} part_snap_t;

typedef struct {
    part_snap_t *parts;
    size_t count;
    double total_vol;
    uint32_t total_tris;
    bool valid;
} scene_snap_t;

static void snap_free(scene_snap_t *sn) {
    free(sn->parts);
    memset(sn, 0, sizeof(*sn));
}

static void snap_capture(const bobc_scene_t *sc, scene_snap_t *out) {
    snap_free(out);
    if (!sc) return;
    out->valid = true;
    out->count = sc->part_count;
    if (sc->part_count > 0) {
        out->parts = (part_snap_t *)calloc(sc->part_count, sizeof(part_snap_t));
        if (!out->parts) { out->count = 0; return; }
        for (size_t i = 0; i < sc->part_count; ++i) {
            snprintf(out->parts[i].name, sizeof(out->parts[i].name), "%s", sc->parts[i].name);
            out->parts[i].volume = sc->parts[i].report.volume;
            out->parts[i].tris = sc->parts[i].report.tris;
            out->parts[i].watertight = sc->parts[i].report.watertight;
            out->total_vol += sc->parts[i].report.volume;
            out->total_tris += sc->parts[i].report.tris;
        }
    }
}

static const bobc_scene_part_t *find_part(const bobc_scene_t *sc, const char *name) {
    if (!sc || !name) return NULL;
    for (size_t i = 0; i < sc->part_count; ++i) {
        if (strcmp(sc->parts[i].name, name) == 0) return &sc->parts[i];
    }
    return NULL;
}

static bobc_format_t detect_fmt_str(const char *fmt, const char *path) {
    const char *s = (fmt && fmt[0]) ? fmt : NULL;
    if (!s && path) {
        const char *dot = strrchr(path, '.');
        if (dot) s = dot + 1;
    }
    if (!s) return BOBC_FMT_GLB;
    if (strcmp(s, "glb") == 0) return BOBC_FMT_GLB;
    if (strcmp(s, "gltf") == 0) return BOBC_FMT_GLTF;
    if (strcmp(s, "stl") == 0) return BOBC_FMT_STL;
    if (strcmp(s, "obj") == 0) return BOBC_FMT_OBJ;
    if (strcmp(s, "3mf") == 0) return BOBC_FMT_3MF;
    if (strcmp(s, "step") == 0 || strcmp(s, "stp") == 0) return BOBC_FMT_STEP;
    if (strcmp(s, "usdz") == 0) return BOBC_FMT_USDZ;
    if (strcmp(s, "usda") == 0) return BOBC_FMT_USDA;
    if (strcmp(s, "ply") == 0) return BOBC_FMT_PLY;
    if (strcmp(s, "off") == 0) return BOBC_FMT_OFF;
    if (strcmp(s, "amf") == 0) return BOBC_FMT_AMF;
    if (strcmp(s, "dae") == 0) return BOBC_FMT_DAE;
    if (strcmp(s, "x3d") == 0) return BOBC_FMT_X3D;
    if (strcmp(s, "wrl") == 0) return BOBC_FMT_WRL;
    if (strcmp(s, "fbx") == 0) return BOBC_FMT_FBX;
    if (strcmp(s, "svg") == 0) return BOBC_FMT_SVG;
    return BOBC_FMT_GLB;
}

static bobc_status_t file_writer_cb(void *ud, const uint8_t *data, size_t len) {
    FILE *f = (FILE *)ud;
    return (fwrite(data, 1, len, f) == len) ? BOBC_OK : BOBC_ERR_IO;
}

static double eval_param_volume(bobc_ctx_t *ctx, const bobc_doc_t *src_doc,
                                const char *param, double val, const char *target_part,
                                bool *out_wt, uint32_t *out_tris, double out_sz[3]) {
    if (out_wt) *out_wt = false;
    if (out_tris) *out_tris = 0;
    if (out_sz) out_sz[0] = out_sz[1] = out_sz[2] = 0.0;
    if (!src_doc || !src_doc->source) return 0.0;

    bobc_doc_t *tmp = bobc_doc_create(ctx);
    if (!tmp) return 0.0;
    bobc_doc_set_source(tmp, src_doc->source, src_doc->source_len);
    for (size_t i = 0; i < src_doc->override_count; ++i) {
        bobc_doc_set_override(tmp, src_doc->overrides[i].name, src_doc->overrides[i].expr);
    }
    char vbuf[64];
    snprintf(vbuf, sizeof(vbuf), "%.9g", val);
    bobc_doc_set_override(tmp, param, vbuf);

    bobc_eval_opts_t eo = bobc_eval_opts_default();
    bobc_status_t st = bobc_doc_eval(tmp, &eo, NULL);
    double vol = 0.0;
    if (st == BOBC_OK && tmp->committed_scene) {
        const bobc_scene_t *sc = tmp->committed_scene;
        bool all_wt = (sc->part_count > 0);
        uint32_t tsum = 0;
        double lo[3], hi[3];
        bobc_scene_bounds(sc, lo, hi);
        if (out_sz) { out_sz[0] = hi[0] - lo[0]; out_sz[1] = hi[1] - lo[1]; out_sz[2] = hi[2] - lo[2]; }
        for (size_t i = 0; i < sc->part_count; ++i) {
            if (!sc->parts[i].report.watertight) all_wt = false;
            tsum += sc->parts[i].report.tris;
            if (!target_part || !target_part[0] || strcmp(sc->parts[i].name, target_part) == 0) {
                vol += sc->parts[i].report.volume;
            }
        }
        if (out_wt) *out_wt = all_wt;
        if (out_tris) *out_tris = tsum;
    }
    bobc_doc_destroy(tmp);
    return vol;
}

static void emit_tools_list(str_sink_t *resp, const jval_t *idv) {
    sink_puts(resp, "{\"jsonrpc\":\"2.0\",\"id\":");
    format_json_id(idv, resp);
    sink_puts(resp, ",\"result\":{\"tools\":["
        "{\"name\":\"spec\",\"description\":\"Bob-C language reference, topics (materials/scene/anim/rig/sculta/cli/agent/all), and GBNF grammar\",\"inputSchema\":{\"type\":\"object\",\"properties\":{\"topic\":{\"type\":\"string\"}}}},"
        "{\"name\":\"eval\",\"description\":\"Evaluate .pipe script, incremental old_text/new_text patch, or parametric `set` overrides; returns report plus structured semantic diff against previous valid revision\",\"inputSchema\":{\"type\":\"object\",\"properties\":{\"script\":{\"type\":\"string\"},\"source\":{\"type\":\"string\"},\"old_text\":{\"type\":\"string\"},\"new_text\":{\"type\":\"string\"},\"set\":{\"type\":\"object\"},\"json\":{\"type\":\"boolean\"}}}},"
        "{\"name\":\"audit\",\"description\":\"Automated 0-100 craftsmanship & game-readiness audit with optional fix=true auto-remediation (mesh repair + exact Z=0 ground seating), watertightness, hierarchy parents, animation targets, PBR richness & polygon budgets\",\"inputSchema\":{\"type\":\"object\",\"properties\":{\"script\":{\"type\":\"string\"},\"fix\":{\"type\":\"boolean\",\"description\":\"Repair open meshes and seat floating/sunk scenes onto Z=0 in place before scoring\"},\"max_tris\":{\"type\":\"integer\"},\"max_parts\":{\"type\":\"integer\"},\"ground_tol\":{\"type\":\"number\"}}}},"
        "{\"name\":\"tx\",\"description\":\"O(1) transactional history: checkpoint, rollback, undo, list, reset\",\"inputSchema\":{\"type\":\"object\",\"properties\":{\"action\":{\"type\":\"string\"},\"tag\":{\"type\":\"string\"}}}},"
        "{\"name\":\"inspect\",\"description\":\"Full engineering JSON diagnostics per part (watertight, genus, volume, wall thickness, bores, center_of_mass, overhang_pct, optional single-view or 4-view camera visibility coverage) or external mesh file\",\"inputSchema\":{\"type\":\"object\",\"properties\":{\"file\":{\"type\":\"string\"},\"visibility\":{\"type\":\"boolean\",\"description\":\"Include per-part pixel coverage and 2D screen bbox from the requested view (use view='all' for iso/front/top/right 4-view audit)\"},\"view\":{\"type\":\"string\",\"enum\":[\"iso\",\"front\",\"back\",\"left\",\"right\",\"top\",\"all\"]}}}},"
        "{\"name\":\"measure\",\"description\":\"Spatial metrology: part-to-part clearance/overlap, Z cross-section, or full pairwise interference matrix\",\"inputSchema\":{\"type\":\"object\",\"properties\":{\"part_a\":{\"type\":\"string\"},\"part_b\":{\"type\":\"string\"},\"part\":{\"type\":\"string\"},\"z\":{\"type\":\"number\"},\"all_pairs\":{\"type\":\"boolean\"}}}},"
        "{\"name\":\"verify\",\"description\":\"DFM & design-contract gate (watertight, min_wall, max_size, no_overlap, require_visible, volume bounds, max_overhang_pct) with actionable repair hints\",\"inputSchema\":{\"type\":\"object\",\"properties\":{\"require_watertight\":{\"type\":\"boolean\"},\"min_wall\":{\"type\":\"number\"},\"max_size\":{\"type\":\"array\",\"items\":{\"type\":\"number\"}},\"no_overlap\":{\"type\":\"boolean\"},\"require_visible\":{\"type\":\"boolean\",\"description\":\"Fail if any part is completely occluded (0 visible pixels) across iso, front, top, and right views\"},\"min_volume\":{\"type\":\"number\"},\"max_volume\":{\"type\":\"number\"},\"max_overhang_pct\":{\"type\":\"number\"}}}},"
        "{\"name\":\"render\",\"description\":\"Render current scene (draft/wire/section/pbr, iso/quad/front/top/right, optional 2x SSAA and transparent RGBA compositing) to optional PNG path and/or inline base64 PNG image block for multimodal vision\",\"inputSchema\":{\"type\":\"object\",\"properties\":{\"out\":{\"type\":\"string\"},\"mode\":{\"type\":\"string\"},\"view\":{\"type\":\"string\"},\"fast\":{\"type\":\"boolean\"},\"aa\":{\"type\":\"boolean\",\"description\":\"Enable 2x supersampled anti-aliasing for draft/wire/section renders\"},\"transparent\":{\"type\":\"boolean\",\"description\":\"Render transparent RGBA PNG backdrop (no sky/ground background; sky still lights PBR reflections)\"},\"width\":{\"type\":\"integer\"},\"height\":{\"type\":\"integer\"},\"spp\":{\"type\":\"integer\"},\"inline_image\":{\"type\":\"boolean\"}}}},"
        "{\"name\":\"export\",\"description\":\"Export current scene to GLB/glTF/STL/OBJ/3MF/STEP/USDZ/USDA/PLY/OFF/AMF/DAE/X3D/WRL/SVG\",\"inputSchema\":{\"type\":\"object\",\"properties\":{\"out\":{\"type\":\"string\"},\"format\":{\"type\":\"string\"},\"callouts\":{\"type\":\"boolean\"},\"fit\":{\"type\":\"string\"},\"merge\":{\"type\":\"boolean\"}}}},"
        "{\"name\":\"sweep\",\"description\":\"Parametric design-space sweep OR binary-search target-volume solver over any script parameter\",\"inputSchema\":{\"type\":\"object\",\"properties\":{\"param\":{\"type\":\"string\"},\"min\":{\"type\":\"number\"},\"max\":{\"type\":\"number\"},\"steps\":{\"type\":\"integer\"},\"target_volume\":{\"type\":\"number\"},\"part\":{\"type\":\"string\"},\"apply\":{\"type\":\"boolean\"}},\"required\":[\"param\",\"min\",\"max\"]}},"
        "{\"name\":\"bom\",\"description\":\"Engineering Bill of Materials & Mass Properties (per-part volume, material density, mass_g, center of mass, overhang_pct, assembly totals)\",\"inputSchema\":{\"type\":\"object\",\"properties\":{\"unit\":{\"type\":\"string\"},\"density_g_cm3\":{\"type\":\"number\"}}}},"
        "{\"name\":\"live_preview\",\"description\":\"Offline loopback WASM studio & `bobc serve` hot-reload preview info\",\"inputSchema\":{\"type\":\"object\",\"properties\":{}}},"
        "{\"name\":\"batch\",\"description\":\"Execute multiple tool calls sequentially in ONE single in-process round-trip with shared warm LRU cache (5-10x fewer agent turns!)\",\"inputSchema\":{\"type\":\"object\",\"properties\":{\"calls\":{\"type\":\"array\",\"items\":{\"type\":\"object\",\"properties\":{\"tool\":{\"type\":\"string\"},\"args\":{\"type\":\"object\"}},\"required\":[\"tool\"]}},\"stop_on_error\":{\"type\":\"boolean\"}},\"required\":[\"calls\"]}}"
        "]}}");
}

static bool mcp_path_within_root(const char *root_real, const char *cand_real) {
    size_t rlen = strlen(root_real);
#ifdef _WIN32
    for (size_t i = 0; i < rlen; ++i) {
        int a = tolower((unsigned char)root_real[i]);
        int b = tolower((unsigned char)cand_real[i]);
        if (a == '/') a = '\\';
        if (b == '/') b = '\\';
        if (a != b) return false;
    }
    return cand_real[rlen] == '\0' || cand_real[rlen] == '\\' || cand_real[rlen] == '/';
#else
    if (rlen == 1u && root_real[0] == '/') return cand_real[0] == '/';
    if (strncmp(cand_real, root_real, rlen) != 0) return false;
    return cand_real[rlen] == '\0' || cand_real[rlen] == '/';
#endif
}

static bool mcp_resolve_path(const char *root_real, const char *raw, bool for_write,
                             char *out_buf, size_t out_cap) {
    if (!raw || !raw[0] || strstr(raw, "..") != NULL) return false;
    if (!root_real || !root_real[0]) {
        int n = snprintf(out_buf, out_cap, "%s", raw);
        return n > 0 && (size_t)n < out_cap;
    }
#ifdef _WIN32
    bool is_abs = (raw[0] == '/' || raw[0] == '\\' || (isalpha((unsigned char)raw[0]) && raw[1] == ':'));
    char joined[PATH_MAX];
    int jn = is_abs
        ? snprintf(joined, sizeof(joined), "%s", raw)
        : snprintf(joined, sizeof(joined), "%s\\%s", root_real, raw);
    if (jn <= 0 || (size_t)jn >= sizeof(joined)) return false;
    char canon[PATH_MAX];
    if (!_fullpath(canon, joined, sizeof(canon))) return false;
    DWORD attr = GetFileAttributesA(canon);
    if (attr != INVALID_FILE_ATTRIBUTES && (attr & FILE_ATTRIBUTE_REPARSE_POINT)) return false;
    if (!for_write && attr == INVALID_FILE_ATTRIBUTES) return false;
    if (!mcp_path_within_root(root_real, canon)) return false;
    int n = snprintf(out_buf, out_cap, "%s", canon);
    return n > 0 && (size_t)n < out_cap;
#else
    char joined[PATH_MAX];
    int jn = (raw[0] == '/')
        ? snprintf(joined, sizeof(joined), "%s", raw)
        : snprintf(joined, sizeof(joined), "%s/%s", root_real, raw);
    if (jn <= 0 || (size_t)jn >= sizeof(joined)) return false;

    char canon[PATH_MAX];
    if (!for_write) {
        if (!realpath(joined, canon)) return false;
        if (!mcp_path_within_root(root_real, canon)) return false;
        int n = snprintf(out_buf, out_cap, "%s", canon);
        return n > 0 && (size_t)n < out_cap;
    }
    if (realpath(joined, canon)) {
        if (!mcp_path_within_root(root_real, canon)) return false;
        int n = snprintf(out_buf, out_cap, "%s", canon);
        return n > 0 && (size_t)n < out_cap;
    }
    struct stat lst;
    if (lstat(joined, &lst) == 0) return false; /* Reject dangling symlinks */
    const char *slash = strrchr(joined, '/');
    if (!slash || !slash[1]) return false;
    char parent[PATH_MAX];
    size_t plen = (size_t)(slash - joined);
    if (plen == 0) { parent[0] = '/'; parent[1] = '\0'; }
    else if (plen >= sizeof(parent)) return false;
    else { memcpy(parent, joined, plen); parent[plen] = '\0'; }
    const char *base = slash + 1;
    if (strcmp(base, ".") == 0 || strcmp(base, "..") == 0) return false;
    if (!realpath(parent, canon)) return false;
    if (!mcp_path_within_root(root_real, canon)) return false;
    int n = (canon[0] == '/' && canon[1] == '\0')
        ? snprintf(out_buf, out_cap, "/%s", base)
        : snprintf(out_buf, out_cap, "%s/%s", canon, base);
    return n > 0 && (size_t)n < out_cap;
#endif
}

static bool mcp_init_root(const char *root_dir, char root_real[PATH_MAX]) {
    root_real[0] = '\0';
    if (!root_dir || !root_dir[0]) return true;
#ifdef _WIN32
    if (!_fullpath(root_real, root_dir, PATH_MAX)) {
        fprintf(stderr, "error: invalid --root directory '%s'\n", root_dir);
        return false;
    }
    DWORD rattr = GetFileAttributesA(root_real);
    if (rattr == INVALID_FILE_ATTRIBUTES || !(rattr & FILE_ATTRIBUTE_DIRECTORY)) {
        fprintf(stderr, "error: --root '%s' is not a directory\n", root_dir);
        return false;
    }
#else
    if (!realpath(root_dir, root_real)) {
        fprintf(stderr, "error: invalid --root directory '%s'\n", root_dir);
        return false;
    }
    struct stat rst;
    if (stat(root_real, &rst) != 0 || !S_ISDIR(rst.st_mode)) {
        fprintf(stderr, "error: --root '%s' is not a directory\n", root_dir);
        return false;
    }
#endif
    return true;
}

static bool mcp_exec_tool(
    bobc_ctx_t *ctx, bobc_doc_t *doc, scene_snap_t *prev_snap_ptr,
    const char *root_real, const char *tool_raw, const jval_t *args,
    str_sink_t *out_ptr, str_sink_t *img_b64_ptr, int depth)
{
    const char *tname = tool_raw ? tool_raw : "";
    if (strncmp(tname, "bobc_", 5) == 0) tname += 5;
    bool is_err = false;
    str_sink_t out = { NULL, 0, 0 };
    str_sink_t img_b64 = { NULL, 0, 0 };
    scene_snap_t prev_snap = *prev_snap_ptr;

    if (strcmp(tname, "spec") == 0) {
                const char *topic = j_str(j_get(args, "topic"));
                const char *sp = bobc_spec_text((topic && topic[0]) ? topic : NULL);
                sink_puts(&out, sp);
            } else if (strcmp(tname, "eval") == 0) {
                const char *script = j_str(j_get(args, "script"));
                if (!script) script = j_str(j_get(args, "source"));
                const char *old_t = j_str(j_get(args, "old_text"));
                const char *new_t = j_str(j_get(args, "new_text"));
                const jval_t *set_obj = j_get(args, "set");
                bool want_json = j_bool(j_get(args, "json"), false);

                bobc_status_t st = BOBC_OK;
                if (script) st = bobc_doc_set_source(doc, script, strlen(script));
                else if (old_t && new_t) st = bobc_doc_apply_edit(doc, old_t, new_t);

                if (st == BOBC_OK && set_obj && set_obj->type == J_OBJ) {
                    for (size_t i = 0; i < set_obj->count; ++i) {
                        const jval_t *ov = set_obj->kvs[i].val;
                        char vbuf[128];
                        if (ov->type == J_STR) bobc_doc_set_override(doc, set_obj->kvs[i].key, ov->sval);
                        else if (ov->type == J_NUM) {
                            snprintf(vbuf, sizeof(vbuf), "%.9g", ov->nval);
                            bobc_doc_set_override(doc, set_obj->kvs[i].key, vbuf);
                        } else if (ov->type == J_BOOL) {
                            bobc_doc_set_override(doc, set_obj->kvs[i].key, ov->bval ? "1" : "0");
                        }
                    }
                }
                bool want_critique = j_bool(j_get(args, "critique"), false);
                if (st == BOBC_OK) {
                    bobc_eval_opts_t eo = bobc_eval_opts_default();
                    eo.critique = want_critique;
                    st = bobc_doc_eval(doc, &eo, NULL);
                }
                if (st != BOBC_OK) {
                    is_err = true;
                    const bobc_diag_t *dg = bobc_doc_diag_count(doc) ? bobc_doc_diag_at(doc, 0) : NULL;
                    if (dg) sink_printf(&out, "line %u col %u: %s%s%s", dg->line, dg->col, dg->message,
                                        dg->hint[0] ? " — " : "", dg->hint);
                    else sink_printf(&out, "error: %s", bobc_status_str(st));
                } else {
                    const bobc_scene_t *sc = bobc_doc_scene(doc);
                    bobc_writer_t w = { &out, sink_write, 0, 0 };
                    if (want_json) {
                        bobc_scene_format_report(sc, true, true, want_critique, &w);
                    } else {
                        bobc_scene_format_report(sc, false, false, want_critique, &w);
                        if (prev_snap.valid && sc) {
                            double cur_vol = 0.0;
                            uint32_t cur_tris = 0;
                            for (size_t i = 0; i < sc->part_count; ++i) {
                                cur_vol += sc->parts[i].report.volume;
                                cur_tris += sc->parts[i].report.tris;
                            }
                            sink_printf(&out, "diff(rev %llu): dVol=%+.4f dTris=%+d parts=%zu\n",
                                        (unsigned long long)sc->revision,
                                        cur_vol - prev_snap.total_vol,
                                        (int)cur_tris - (int)prev_snap.total_tris,
                                        sc->part_count);
                        }
                    }
                    snap_capture(sc, &prev_snap);
                }
            } else if (strcmp(tname, "tx") == 0) {
                const char *act = j_str(j_get(args, "action"));
                const char *tag = j_str(j_get(args, "tag"));
                if (!act) act = "";
                bobc_status_t st = BOBC_OK;
                if (strcmp(act, "checkpoint") == 0) {
                    st = bobc_doc_checkpoint(doc, (tag && tag[0]) ? tag : NULL);
                    sink_printf(&out, "{\"ok\":%s,\"action\":\"checkpoint\",\"tag\":",
                                st == BOBC_OK ? "true" : "false");
                    sink_json_str(&out, (tag && tag[0]) ? tag : "auto");
                    sink_printf(&out, ",\"count\":%zu}", doc->checkpoint_count);
                } else if (strcmp(act, "rollback") == 0 || strcmp(act, "undo") == 0) {
                    st = bobc_doc_rollback(doc, (tag && tag[0]) ? tag : NULL);
                    if (st == BOBC_OK) st = bobc_doc_eval(doc, NULL, NULL);
                    if (st == BOBC_OK) snap_capture(bobc_doc_scene(doc), &prev_snap);
                    sink_printf(&out, "{\"ok\":%s,\"action\":\"%s\",\"revision\":%llu}",
                                st == BOBC_OK ? "true" : "false", act, (unsigned long long)doc->valid_revision);
                } else if (strcmp(act, "list") == 0) {
                    sink_puts(&out, "{\"ok\":true,\"checkpoints\":[");
                    for (size_t i = 0; i < doc->checkpoint_count; ++i) {
                        if (i > 0) sink_puts(&out, ",");
                        sink_puts(&out, "{\"tag\":");
                        sink_json_str(&out, doc->checkpoints[i].tag);
                        sink_printf(&out, ",\"revision\":%llu}", (unsigned long long)doc->checkpoints[i].revision);
                    }
                    sink_puts(&out, "]}");
                } else if (strcmp(act, "reset") == 0) {
                    st = bobc_doc_set_source(doc, "", 0);
                    if (doc->committed_scene) {
                        bobc_scene_destroy(doc->committed_scene);
                        doc->committed_scene = NULL;
                    }
                    doc->valid_revision = 0;
                    snap_free(&prev_snap);
                    sink_puts(&out, "{\"ok\":true,\"action\":\"reset\"}");
                } else {
                    st = BOBC_ERR_INVALID_ARG;
                    sink_puts(&out, "invalid tx action (use checkpoint, rollback, undo, list, or reset)");
                }
                is_err = (st != BOBC_OK);
            } else if (strcmp(tname, "inspect") == 0) {
                const char *fpath = j_str(j_get(args, "file"));
                if (fpath && fpath[0]) {
                    char safe_path[PATH_MAX];
                    if (!mcp_resolve_path(root_real, fpath, false, safe_path, sizeof(safe_path))) {
                        is_err = true;
                        sink_puts(&out, root_real[0] ? "path outside --root sandbox or invalid" : "path traversal disallowed");
                    } else {
                        FILE *f = fopen(safe_path, "rb");
                        if (!f) {
                            is_err = true;
                            sink_puts(&out, "cannot open file");
                        } else {
                            fseek(f, 0, SEEK_END);
                            long fl = ftell(f);
                            fseek(f, 0, SEEK_SET);
                            if (fl <= 0 || fl > 64L * 1024L * 1024L) {
                                fclose(f);
                                is_err = true;
                                sink_puts(&out, "invalid file size");
                            } else {
                                uint8_t *buf = (uint8_t *)malloc((size_t)fl);
                                size_t rd = buf ? fread(buf, 1, (size_t)fl, f) : 0;
                                fclose(f);
                                bobc_part_report_t rep;
                                bobc_status_t st = (rd == (size_t)fl)
                                    ? bobc_inspect_bytes(ctx, buf, rd, detect_fmt_str(NULL, fpath), &rep)
                                    : BOBC_ERR_IO;
                                free(buf);
                                if (st != BOBC_OK) {
                                    is_err = true;
                                    sink_puts(&out, bobc_status_str(st));
                                } else {
                                    sink_printf(&out, "{\"ok\":true,\"file\":");
                                    sink_json_str(&out, fpath);
                                    sink_printf(&out, ",\"verts\":%u,\"tris\":%u,\"watertight\":%s,\"components\":%u,\"genus\":%d,\"volume\":%.6f,\"bbox_min\":[%.4f,%.4f,%.4f],\"bbox_max\":[%.4f,%.4f,%.4f]}",
                                                rep.verts, rep.tris, rep.watertight ? "true" : "false", rep.components, rep.genus, rep.volume,
                                                rep.bbox_min[0], rep.bbox_min[1], rep.bbox_min[2], rep.bbox_max[0], rep.bbox_max[1], rep.bbox_max[2]);
                                }
                            }
                        }
                    }
                } else {
                    const bobc_scene_t *sc = bobc_doc_scene(doc);
                    if (!sc) {
                        sink_puts(&out, "{\"ok\":false,\"error\":\"no committed scene yet\"}");
                    } else {
                        sink_printf(&out, "{\"ok\":true,\"revision\":%llu,\"eval_ms\":%.3f,\"parts\":[",
                                    (unsigned long long)sc->revision, sc->eval_ms);
                        for (size_t i = 0; i < sc->part_count; ++i) {
                            const bobc_scene_part_t *pt = &sc->parts[i];
                            const bobc_part_report_t *r = &pt->report;
                            double com[3] = {0, 0, 0};
                            double oh = 0.0;
                            if (pt->mesh) {
                                bobc_query_center_of_mass(pt->mesh, com);
                                oh = bobc_query_overhang_ratio(pt->mesh, 45.0) * 100.0;
                            }
                            if (i > 0) sink_puts(&out, ",");
                            sink_puts(&out, "{\"name\":");
                            sink_json_str(&out, pt->name);
                            sink_printf(&out,
                                ",\"verts\":%u,\"tris\":%u,\"watertight\":%s,\"components\":%u,\"genus\":%d,"
                                "\"volume\":%.6f,\"surface_area\":%.6f,\"min_wall\":%.6f,"
                                "\"bbox_min\":[%.4f,%.4f,%.4f],\"bbox_max\":[%.4f,%.4f,%.4f],"
                                "\"size\":[%.4f,%.4f,%.4f],\"center_of_mass\":[%.4f,%.4f,%.4f],"
                                "\"overhang_pct\":%.2f,\"bores\":%u,\"planar_faces\":%u}",
                                r->verts, r->tris, r->watertight ? "true" : "false", r->components, r->genus,
                                r->volume, r->surface_area, r->min_wall_thickness,
                                r->bbox_min[0], r->bbox_min[1], r->bbox_min[2],
                                r->bbox_max[0], r->bbox_max[1], r->bbox_max[2],
                                r->bbox_max[0] - r->bbox_min[0], r->bbox_max[1] - r->bbox_min[1], r->bbox_max[2] - r->bbox_min[2],
                                com[0], com[1], com[2], oh, r->bore_count, r->planar_faces);
                        }
                        sink_puts(&out, "]");
                        if (j_bool(j_get(args, "visibility"), false) && sc->part_count > 0) {
                            const char *vs = j_str(j_get(args, "view"));
                            const uint32_t vw = 320u, vh = 240u;
                            double total_px = (double)vw * (double)vh;
                            if (vs && strcmp(vs, "all") == 0) {
                                static const bobc_view_preset_t VLIST[4] = { BOBC_VIEW_ISO, BOBC_VIEW_FRONT, BOBC_VIEW_TOP, BOBC_VIEW_RIGHT };
                                static const char *VNAMES[4] = { "iso", "front", "top", "right" };
                                bobc_part_visibility_t *all_vis = (bobc_part_visibility_t *)bobc_calloc(ctx, sc->part_count * 4u, sizeof(bobc_part_visibility_t));
                                if (all_vis) {
                                    bool vok = true;
                                    for (int vi = 0; vi < 4; ++vi) {
                                        if (bobc_scene_visibility(ctx, sc, VLIST[vi], vw, vh, all_vis + (size_t)vi * sc->part_count) != BOBC_OK) {
                                            vok = false; break;
                                        }
                                    }
                                    if (vok) {
                                        sink_printf(&out, ",\"visibility\":{\"view\":\"all\",\"width\":%u,\"height\":%u,\"parts\":{", vw, vh);
                                        for (size_t i = 0; i < sc->part_count; ++i) {
                                            if (i > 0) sink_puts(&out, ",");
                                            sink_json_str(&out, sc->parts[i].name);
                                            double max_pct = 0.0;
                                            uint32_t max_px = 0;
                                            sink_puts(&out, ":{\"views\":{");
                                            for (int vi = 0; vi < 4; ++vi) {
                                                uint32_t px = all_vis[(size_t)vi * sc->part_count + i].pixels;
                                                double pct = total_px > 0.0 ? (100.0 * (double)px / total_px) : 0.0;
                                                if (px > max_px) { max_px = px; max_pct = pct; }
                                                if (vi > 0) sink_puts(&out, ",");
                                                sink_printf(&out, "\"%s\":%.2f", VNAMES[vi], pct);
                                            }
                                            sink_printf(&out, "},\"max_pixels\":%u,\"max_visible_pct\":%.2f,\"hidden_everywhere\":%s}",
                                                        max_px, max_pct, (max_px == 0u) ? "true" : "false");
                                        }
                                        sink_puts(&out, "}}");
                                    }
                                    bobc_free(ctx, all_vis, sc->part_count * 4u * sizeof(bobc_part_visibility_t));
                                }
                            } else {
                                bobc_view_preset_t vp = BOBC_VIEW_ISO;
                                const char *vname = "iso";
                                if (vs) {
                                    if (strcmp(vs, "front") == 0) { vp = BOBC_VIEW_FRONT; vname = "front"; }
                                    else if (strcmp(vs, "back") == 0) { vp = BOBC_VIEW_BACK; vname = "back"; }
                                    else if (strcmp(vs, "left") == 0) { vp = BOBC_VIEW_LEFT; vname = "left"; }
                                    else if (strcmp(vs, "right") == 0) { vp = BOBC_VIEW_RIGHT; vname = "right"; }
                                    else if (strcmp(vs, "top") == 0) { vp = BOBC_VIEW_TOP; vname = "top"; }
                                }
                                bobc_part_visibility_t *vis = (bobc_part_visibility_t *)bobc_calloc(ctx, sc->part_count, sizeof(bobc_part_visibility_t));
                                if (vis && bobc_scene_visibility(ctx, sc, vp, vw, vh, vis) == BOBC_OK) {
                                    sink_printf(&out, ",\"visibility\":{\"view\":\"%s\",\"width\":%u,\"height\":%u,\"parts\":{", vname, vw, vh);
                                    for (size_t i = 0; i < sc->part_count; ++i) {
                                        if (i > 0) sink_puts(&out, ",");
                                        sink_json_str(&out, sc->parts[i].name);
                                        double pct = total_px > 0.0 ? (100.0 * (double)vis[i].pixels / total_px) : 0.0;
                                        if (vis[i].pixels > 0u) {
                                            sink_printf(&out, ":{\"pixels\":%u,\"visible_pct\":%.2f,\"bbox_2d\":[%u,%u,%u,%u]}",
                                                        vis[i].pixels, pct, vis[i].min_x, vis[i].min_y, vis[i].max_x, vis[i].max_y);
                                        } else {
                                            sink_puts(&out, ":{\"pixels\":0,\"visible_pct\":0.00,\"bbox_2d\":null}");
                                        }
                                    }
                                    sink_puts(&out, "}}");
                                }
                                if (vis) bobc_free(ctx, vis, sc->part_count * sizeof(bobc_part_visibility_t));
                            }
                        }
                        sink_puts(&out, "}");
                    }
                }
            } else if (strcmp(tname, "measure") == 0) {
                const bobc_scene_t *sc = bobc_doc_scene(doc);
                if (!sc || sc->part_count == 0) {
                    is_err = true;
                    sink_puts(&out, "no committed scene parts to measure");
                } else {
                    const char *pa_name = j_str(j_get(args, "part_a"));
                    const char *pb_name = j_str(j_get(args, "part_b"));
                    const char *ps_name = j_str(j_get(args, "part"));
                    const jval_t *zv = j_get(args, "z");

                    if (pa_name && pb_name) {
                        const bobc_scene_part_t *pa = find_part(sc, pa_name);
                        const bobc_scene_part_t *pb = find_part(sc, pb_name);
                        if (!pa || !pb || !pa->mesh || !pb->mesh) {
                            is_err = true;
                            sink_puts(&out, "part_a or part_b not found");
                        } else {
                            double clr = bobc_query_clearance(pa->mesh, pb->mesh);
                            sink_puts(&out, "{\"ok\":true,\"part_a\":");
                            sink_json_str(&out, pa_name);
                            sink_puts(&out, ",\"part_b\":");
                            sink_json_str(&out, pb_name);
                            sink_printf(&out, ",\"clearance\":%.6f,\"overlapping\":%s}", clr, clr < -1e-6 ? "true" : "false");
                        }
                    } else if (zv && zv->type == J_NUM) {
                        const bobc_scene_part_t *ps = ps_name ? find_part(sc, ps_name) : &sc->parts[sc->last_part_idx];
                        if (!ps || !ps->mesh) {
                            is_err = true;
                            sink_puts(&out, "part not found for section");
                        } else {
                            uint32_t loops = 0; double area = 0.0, perim = 0.0;
                            bobc_query_section(ps->mesh, zv->nval, &loops, &area, &perim);
                            sink_puts(&out, "{\"ok\":true,\"part\":");
                            sink_json_str(&out, ps->name);
                            sink_printf(&out, ",\"z\":%.6f,\"loops\":%u,\"area\":%.6f,\"perimeter\":%.6f}",
                                        zv->nval, loops, area, perim);
                        }
                    } else {
                        /* Full pairwise clearance & interference matrix */
                        sink_puts(&out, "{\"ok\":true,\"pairs\":[");
                        bool first = true;
                        int overlaps = 0;
                        for (size_t i = 0; i < sc->part_count; ++i) {
                            for (size_t j = i + 1; j < sc->part_count; ++j) {
                                if (!sc->parts[i].mesh || !sc->parts[j].mesh) continue;
                                double clr = bobc_query_clearance(sc->parts[i].mesh, sc->parts[j].mesh);
                                bool ov = (clr < -1e-6);
                                if (ov) overlaps++;
                                if (!first) sink_puts(&out, ",");
                                first = false;
                                sink_puts(&out, "{\"a\":");
                                sink_json_str(&out, sc->parts[i].name);
                                sink_puts(&out, ",\"b\":");
                                sink_json_str(&out, sc->parts[j].name);
                                sink_printf(&out, ",\"clearance\":%.6f,\"overlapping\":%s}", clr, ov ? "true" : "false");
                            }
                        }
                        sink_printf(&out, "],\"overlap_count\":%d}", overlaps);
                    }
                }
            } else if (strcmp(tname, "audit") == 0) {
                const char *scr = j_str(j_get(args, "script"));
                if (!scr) scr = j_str(j_get(args, "source"));
                if (scr && scr[0]) {
                    bobc_doc_set_source(doc, scr, strlen(scr));
                    bobc_eval_opts_t eo = bobc_eval_opts_default();
                    if (bobc_doc_eval(doc, &eo, NULL) != BOBC_OK) {
                        is_err = true;
                        sink_puts(&out, "{\"ok\":false,\"passed\":false,\"score\":0,\"error\":\"eval failed\"}");
                    }
                }
                bobc_scene_t *sc = (bobc_scene_t *)bobc_doc_scene(doc);
                if (!is_err && (!sc || sc->part_count == 0)) {
                    is_err = true;
                    sink_puts(&out, "{\"ok\":false,\"passed\":false,\"score\":0,\"error\":\"no committed scene to audit\"}");
                } else if (!is_err) {
                    uint64_t max_tris = (uint64_t)j_num(j_get(args, "max_tris"), 50000.0);
                    uint32_t max_parts = (uint32_t)j_num(j_get(args, "max_parts"), 64.0);
                    double ground_tol = j_num(j_get(args, "ground_tol"), 0.006);
                    bool do_fix = j_bool(j_get(args, "fix"), false);
                    uint32_t repaired_parts = 0u;
                    double ground_shift_z = 0.0;
                    bool did_fix = false;
                    if (do_fix) {
                        did_fix = bobc_scene_autofix(ctx, sc, ground_tol, &repaired_parts, &ground_shift_z);
                    }
                    uint64_t total_tris = 0u;
                    uint32_t mesh_parts = 0u, anchor_parts = 0u, open_parts = 0u, dangling_parents = 0u, dangling_anims = 0u;
                    uint32_t smooth_parts = 0u, clearcoat_parts = 0u, normal_parts = 0u, orm_parts = 0u;
                    double min_z = 1e30;
                    for (size_t i = 0; i < sc->part_count; ++i) {
                        const bobc_scene_part_t *pt = &sc->parts[i];
                        const bobc_mesh_t *m = pt->mesh;
                        if (!m) continue;
                        if (m->node_parent[0]) {
                            bool found = false;
                            for (size_t j = 0; j < sc->part_count; ++j) {
                                if (j != i && strcmp(sc->parts[j].name, m->node_parent) == 0) { found = true; break; }
                            }
                            if (!found) dangling_parents++;
                        }
                        if (m->is_anchor && m->tri_count == 0) { anchor_parts++; continue; }
                        if (m->tri_count == 0) continue;
                        mesh_parts++;
                        total_tris += m->tri_count;
                        if (!pt->report.watertight) open_parts++;
                        if (m->smooth_shading) smooth_parts++;
                        if (m->mat.clearcoat > 0.01f) clearcoat_parts++;
                        if (m->mat.bump > 0.005f || m->mat.bump_tex) normal_parts++;
                        if (m->mat.wear > 0.01f || m->mat.dirt > 0.01f || m->mat.grime > 0.01f) orm_parts++;
                        if (m->mat.color[3] > 0.01f && pt->report.bbox_min[2] < min_z) min_z = pt->report.bbox_min[2];
                    }
                    for (size_t ai = 0; ai < sc->anim_track_count; ++ai) {
                        bool found = false;
                        for (size_t j = 0; j < sc->part_count; ++j) {
                            if (strcmp(sc->parts[j].name, sc->anim_tracks[ai].target) == 0) { found = true; break; }
                            const bobc_mesh_t *bm = sc->parts[j].mesh;
                            if (bm && bm->has_skin && bm->bound_rig) {
                                for (uint32_t bi = 0; bi < bm->bound_rig->bone_count; ++bi) {
                                    if (strcmp(bm->bound_rig->bones[bi].name, sc->anim_tracks[ai].target) == 0) { found = true; break; }
                                }
                                if (found) break;
                            }
                        }
                        if (!found) dangling_anims++;
                    }
                    bool ground_ok = (mesh_parts > 0u && fabs(min_z) <= ground_tol);
                    bool budget_ok = (total_tris <= max_tris && mesh_parts <= max_parts);
                    int score = 100;
                    if (mesh_parts == 0u) score = 0;
                    score -= (int)(open_parts * 20u + dangling_parents * 15u + dangling_anims * 15u);
                    if (!ground_ok) score -= 12;
                    if (!budget_ok) score -= 10;
                    if (score < 0) score = 0;
                    bool passed = (mesh_parts > 0u && open_parts == 0u && dangling_parents == 0u && dangling_anims == 0u && ground_ok && budget_ok);
                    sink_printf(&out,
                        "{\"ok\":true,\"passed\":%s,\"score\":%d,\"mesh_parts\":%u,\"anchors\":%u,\"total_tris\":%llu,"
                        "\"watertight_all\":%s,\"open_parts\":%u,\"ground_z\":%.5f,\"ground_ok\":%s,"
                        "\"dangling_parents\":%u,\"anim_tracks\":%zu,\"dangling_anims\":%u,"
                        "\"smooth_parts\":%u,\"clearcoat_parts\":%u,\"normal_map_parts\":%u,\"orm_parts\":%u,"
                        "\"budget_ok\":%s,\"fixed\":%s,\"repaired_parts\":%u,\"ground_shift_z\":%.5f}",
                        passed ? "true" : "false", score, mesh_parts, anchor_parts, (unsigned long long)total_tris,
                        open_parts == 0u ? "true" : "false", open_parts, (mesh_parts ? min_z : 0.0), ground_ok ? "true" : "false",
                        dangling_parents, sc->anim_track_count, dangling_anims,
                        smooth_parts, clearcoat_parts, normal_parts, orm_parts,
                        budget_ok ? "true" : "false", did_fix ? "true" : "false", repaired_parts, ground_shift_z);
                }
            } else if (strcmp(tname, "verify") == 0) {
                const bobc_scene_t *sc = bobc_doc_scene(doc);
                if (!sc || sc->part_count == 0) {
                    is_err = true;
                    sink_puts(&out, "no committed scene to verify");
                } else {
                    bool req_wt = j_bool(j_get(args, "require_watertight"), true);
                    double min_wall = j_num(j_get(args, "min_wall"), 0.0);
                    bool no_overlap = j_bool(j_get(args, "no_overlap"), false);
                    bool req_vis = j_bool(j_get(args, "require_visible"), false);
                    double min_vol = j_num(j_get(args, "min_volume"), -1.0);
                    double max_vol = j_num(j_get(args, "max_volume"), -1.0);
                    double max_oh = j_num(j_get(args, "max_overhang_pct"), -1.0);
                    const jval_t *max_sz = j_get(args, "max_size");
                    double max_dims[3] = { -1.0, -1.0, -1.0 };
                    if (max_sz && max_sz->type == J_ARR && max_sz->count >= 3) {
                        max_dims[0] = j_num(max_sz->items[0], -1.0);
                        max_dims[1] = j_num(max_sz->items[1], -1.0);
                        max_dims[2] = j_num(max_sz->items[2], -1.0);
                    }

                    bool passed = true;
                    str_sink_t checks = { NULL, 0, 0 };
                    str_sink_t fixes = { NULL, 0, 0 };
                    bool first_c = true, first_f = true;
                    double total_vol = 0.0;

                    for (size_t i = 0; i < sc->part_count; ++i) {
                        const bobc_scene_part_t *pt = &sc->parts[i];
                        const bobc_part_report_t *r = &pt->report;
                        total_vol += r->volume;
                        if (req_wt) {
                            bool ok = r->watertight;
                            if (!ok) passed = false;
                            if (!first_c) sink_puts(&checks, ","); first_c = false;
                            sink_puts(&checks, "{\"check\":\"watertight\",\"part\":");
                            sink_json_str(&checks, pt->name);
                            sink_printf(&checks, ",\"passed\":%s}", ok ? "true" : "false");
                            if (!ok) {
                                if (!first_f) sink_puts(&fixes, ","); first_f = false;
                                char hb[256];
                                snprintf(hb, sizeof(hb), "Part '%s' is not watertight; pipe through | repair() or avoid coplanar coincident cuts.", pt->name);
                                sink_json_str(&fixes, hb);
                            }
                        }
                        if (min_wall > 0.0 && r->tris > 0) {
                            bool ok = (r->min_wall_thickness + 1e-6 >= min_wall);
                            if (!ok) passed = false;
                            if (!first_c) sink_puts(&checks, ","); first_c = false;
                            sink_puts(&checks, "{\"check\":\"min_wall\",\"part\":");
                            sink_json_str(&checks, pt->name);
                            sink_printf(&checks, ",\"actual\":%.4f,\"required\":%.4f,\"passed\":%s}",
                                        r->min_wall_thickness, min_wall, ok ? "true" : "false");
                            if (!ok) {
                                if (!first_f) sink_puts(&fixes, ","); first_f = false;
                                char hb[256];
                                snprintf(hb, sizeof(hb), "Increase wall thickness of '%s' from %.4f to >= %.4f (adjust shell() or bore radius).",
                                         pt->name, r->min_wall_thickness, min_wall);
                                sink_json_str(&fixes, hb);
                            }
                        }
                        if (max_dims[0] > 0.0 && max_dims[1] > 0.0 && max_dims[2] > 0.0) {
                            double sx = r->bbox_max[0] - r->bbox_min[0];
                            double sy = r->bbox_max[1] - r->bbox_min[1];
                            double sz = r->bbox_max[2] - r->bbox_min[2];
                            bool ok = (sx <= max_dims[0] + 1e-6 && sy <= max_dims[1] + 1e-6 && sz <= max_dims[2] + 1e-6);
                            if (!ok) passed = false;
                            if (!first_c) sink_puts(&checks, ","); first_c = false;
                            sink_puts(&checks, "{\"check\":\"max_size\",\"part\":");
                            sink_json_str(&checks, pt->name);
                            sink_printf(&checks, ",\"actual\":[%.4f,%.4f,%.4f],\"limit\":[%.4f,%.4f,%.4f],\"passed\":%s}",
                                        sx, sy, sz, max_dims[0], max_dims[1], max_dims[2], ok ? "true" : "false");
                            if (!ok) {
                                if (!first_f) sink_puts(&fixes, ","); first_f = false;
                                char hb[256];
                                snprintf(hb, sizeof(hb), "Part '%s' dimensions [%.3f,%.3f,%.3f] exceed limit [%.3f,%.3f,%.3f]; scale or trim.",
                                         pt->name, sx, sy, sz, max_dims[0], max_dims[1], max_dims[2]);
                                sink_json_str(&fixes, hb);
                            }
                        }
                        if (max_oh >= 0.0 && pt->mesh) {
                            double oh = bobc_query_overhang_ratio(pt->mesh, 45.0) * 100.0;
                            bool ok = (oh <= max_oh + 1e-6);
                            if (!ok) passed = false;
                            if (!first_c) sink_puts(&checks, ","); first_c = false;
                            sink_puts(&checks, "{\"check\":\"overhang_pct\",\"part\":");
                            sink_json_str(&checks, pt->name);
                            sink_printf(&checks, ",\"actual\":%.2f,\"limit\":%.2f,\"passed\":%s}", oh, max_oh, ok ? "true" : "false");
                            if (!ok) {
                                if (!first_f) sink_puts(&fixes, ","); first_f = false;
                                char hb[256];
                                snprintf(hb, sizeof(hb), "Part '%s' has %.1f%% overhangs >45 deg; add chamfers/bevels or reorient flat face to Z=0.",
                                         pt->name, oh);
                                sink_json_str(&fixes, hb);
                            }
                        }
                    }
                    if (min_vol >= 0.0 || max_vol >= 0.0) {
                        bool ok = (min_vol < 0.0 || total_vol >= min_vol) && (max_vol < 0.0 || total_vol <= max_vol);
                        if (!ok) passed = false;
                        if (!first_c) sink_puts(&checks, ","); first_c = false;
                        sink_printf(&checks, "{\"check\":\"volume_bounds\",\"actual\":%.6f,\"passed\":%s}",
                                    total_vol, ok ? "true" : "false");
                        if (!ok) {
                            if (!first_f) sink_puts(&fixes, ","); first_f = false;
                            sink_json_str(&fixes, "Use `sweep` with target_volume to solve a parameter hitting the target volume.");
                        }
                    }
                    if (no_overlap && sc->part_count >= 2) {
                        for (size_t i = 0; i < sc->part_count; ++i) {
                            for (size_t j = i + 1; j < sc->part_count; ++j) {
                                if (!sc->parts[i].mesh || !sc->parts[j].mesh) continue;
                                double clr = bobc_query_clearance(sc->parts[i].mesh, sc->parts[j].mesh);
                                bool ok = (clr >= -1e-6);
                                if (!ok) passed = false;
                                if (!first_c) sink_puts(&checks, ","); first_c = false;
                                sink_puts(&checks, "{\"check\":\"no_overlap\",\"parts\":[");
                                sink_json_str(&checks, sc->parts[i].name); sink_puts(&checks, ",");
                                sink_json_str(&checks, sc->parts[j].name);
                                sink_printf(&checks, "],\"clearance\":%.6f,\"passed\":%s}", clr, ok ? "true" : "false");
                                if (!ok) {
                                    if (!first_f) sink_puts(&fixes, ","); first_f = false;
                                    char hb[384];
                                    snprintf(hb, sizeof(hb), "Parts '%s' and '%s' overlap by %.4f; move() apart or boolean cut() clearance.",
                                             sc->parts[i].name, sc->parts[j].name, -clr);
                                    sink_json_str(&fixes, hb);
                                }
                            }
                        }
                    }
                    if (req_vis && sc->part_count > 0) {
                        static const bobc_view_preset_t VLIST[4] = { BOBC_VIEW_ISO, BOBC_VIEW_FRONT, BOBC_VIEW_TOP, BOBC_VIEW_RIGHT };
                        uint32_t *max_px = (uint32_t *)bobc_calloc(ctx, sc->part_count, sizeof(uint32_t));
                        bobc_part_visibility_t *vis = (bobc_part_visibility_t *)bobc_calloc(ctx, sc->part_count, sizeof(bobc_part_visibility_t));
                        if (max_px && vis) {
                            for (int vi = 0; vi < 4; ++vi) {
                                if (bobc_scene_visibility(ctx, sc, VLIST[vi], 240u, 180u, vis) == BOBC_OK) {
                                    for (size_t i = 0; i < sc->part_count; ++i) {
                                        if (vis[i].pixels > max_px[i]) max_px[i] = vis[i].pixels;
                                    }
                                }
                            }
                            double total_px = 240.0 * 180.0;
                            for (size_t i = 0; i < sc->part_count; ++i) {
                                bool ok = (max_px[i] > 0u);
                                if (!ok) passed = false;
                                double pct = 100.0 * (double)max_px[i] / total_px;
                                if (!first_c) sink_puts(&checks, ","); first_c = false;
                                sink_puts(&checks, "{\"check\":\"visible\",\"part\":");
                                sink_json_str(&checks, sc->parts[i].name);
                                sink_printf(&checks, ",\"max_visible_pct\":%.2f,\"passed\":%s}", pct, ok ? "true" : "false");
                                if (!ok) {
                                    if (!first_f) sink_puts(&fixes, ","); first_f = false;
                                    char hb[256];
                                    snprintf(hb, sizeof(hb), "Part '%s' is 0%% visible across iso/front/top/right views; check placement or cut an opening.", sc->parts[i].name);
                                    sink_json_str(&fixes, hb);
                                }
                            }
                        } else {
                            passed = false;
                            if (!first_c) sink_puts(&checks, ","); first_c = false;
                            sink_puts(&checks, "{\"check\":\"visible\",\"passed\":false,\"error\":\"oom\"}");
                        }
                        if (max_px) bobc_free(ctx, max_px, sc->part_count * sizeof(uint32_t));
                        if (vis) bobc_free(ctx, vis, sc->part_count * sizeof(bobc_part_visibility_t));
                    }
                    sink_printf(&out, "{\"ok\":true,\"passed\":%s,\"checks\":[", passed ? "true" : "false");
                    if (checks.buf) sink_puts(&out, checks.buf);
                    sink_puts(&out, "],\"fixes\":[");
                    if (fixes.buf) sink_puts(&out, fixes.buf);
                    sink_puts(&out, "]}");
                    free(checks.buf);
                    free(fixes.buf);
                }
            } else if (strcmp(tname, "render") == 0) {
                const bobc_scene_t *sc = bobc_doc_scene(doc);
                const char *out_path = j_str(j_get(args, "out"));
                char safe_out[PATH_MAX];
                safe_out[0] = '\0';
                if (!sc) {
                    is_err = true;
                    sink_puts(&out, "no committed scene to render");
                } else if (out_path && out_path[0] &&
                           !mcp_resolve_path(root_real, out_path, true, safe_out, sizeof(safe_out))) {
                    is_err = true;
                    sink_puts(&out, root_real[0] ? "output path outside --root sandbox or invalid" : "path traversal disallowed in `out`");
                } else {
                    const char *mode_s = j_str(j_get(args, "mode"));
                    const char *view_s = j_str(j_get(args, "view"));
                    bool inline_img = j_bool(j_get(args, "inline_image"), out_path == NULL);
                    int w = j_int(j_get(args, "width"), 320);
                    int h = j_int(j_get(args, "height"), 240);
                    int spp = j_int(j_get(args, "spp"), 8);
                    if (w < 16) w = 16; if (w > 2048) w = 2048;
                    if (h < 16) h = 16; if (h > 2048) h = 2048;
                    if (spp < 1) spp = 1; if (spp > 128) spp = 128;

                    bobc_render_opts_t ro = bobc_render_opts_default();
                    ro.width = (uint32_t)w;
                    ro.height = (uint32_t)h;
                    ro.spp = (uint32_t)spp;
                    ro.aa_2x = j_bool(j_get(args, "aa"), false);
                    ro.transparent = j_bool(j_get(args, "transparent"), false);
                    if (mode_s) {
                        if (strcmp(mode_s, "pbr") == 0 || strcmp(mode_s, "pathtrace") == 0) ro.mode = BOBC_RENDER_PATHTRACE;
                        else if (strcmp(mode_s, "wire") == 0) ro.mode = BOBC_RENDER_WIRE;
                        else if (strcmp(mode_s, "section") == 0) ro.mode = BOBC_RENDER_SECTION;
                        else if (strcmp(mode_s, "mask") == 0) ro.mode = BOBC_RENDER_MASK;
                        else if (strcmp(mode_s, "normal") == 0) ro.mode = BOBC_RENDER_NORMAL;
                        else if (strcmp(mode_s, "depth") == 0) ro.mode = BOBC_RENDER_DEPTH;
                        else ro.mode = BOBC_RENDER_DRAFT;
                    } else {
                        ro.mode = j_bool(j_get(args, "fast"), true) ? BOBC_RENDER_DRAFT : BOBC_RENDER_PATHTRACE;
                    }
                    if (view_s) {
                        if (strcmp(view_s, "quad") == 0) ro.view = BOBC_VIEW_QUAD;
                        else if (strcmp(view_s, "front") == 0) ro.view = BOBC_VIEW_FRONT;
                        else if (strcmp(view_s, "back") == 0) ro.view = BOBC_VIEW_BACK;
                        else if (strcmp(view_s, "right") == 0) ro.view = BOBC_VIEW_RIGHT;
                        else if (strcmp(view_s, "left") == 0) ro.view = BOBC_VIEW_LEFT;
                        else if (strcmp(view_s, "top") == 0) ro.view = BOBC_VIEW_TOP;
                        else ro.view = BOBC_VIEW_ISO;
                    }

                    str_sink_t png_buf = { NULL, 0, 0 };
                    bobc_writer_t wr = { &png_buf, sink_write, 0, 0 };
                    bobc_status_t st = bobc_scene_render_to_writer(ctx, sc, &ro, BOBC_FMT_PNG, NULL, &wr);
                    if (st != BOBC_OK) {
                        is_err = true;
                        sink_puts(&out, bobc_status_str(st));
                    } else {
                        if (safe_out[0]) {
                            FILE *f = fopen(safe_out, "wb");
                            if (!f || fwrite(png_buf.buf, 1, png_buf.len, f) != png_buf.len) {
                                if (f) fclose(f);
                                is_err = true;
                                sink_puts(&out, "failed to write output PNG");
                            } else {
                                fclose(f);
                            }
                        }
                        if (!is_err) {
                            sink_printf(&out, "rendered %dx%d PNG (%zu bytes)%s%s",
                                        w, h, png_buf.len,
                                        safe_out[0] ? " to " : " (inline)",
                                        safe_out[0] ? safe_out : "");
                            if (inline_img && png_buf.buf && png_buf.len > 0) {
                                sink_base64(&img_b64, (const uint8_t *)png_buf.buf, png_buf.len);
                            }
                        }
                    }
                    free(png_buf.buf);
                }
            } else if (strcmp(tname, "export") == 0) {
                const bobc_scene_t *sc = bobc_doc_scene(doc);
                const char *out_path = j_str(j_get(args, "out"));
                const char *fmt_s = j_str(j_get(args, "format"));
                char safe_out[PATH_MAX];
                safe_out[0] = '\0';
                if (!sc) {
                    is_err = true;
                    sink_puts(&out, "no committed scene to export");
                } else if (!out_path || !out_path[0] ||
                           !mcp_resolve_path(root_real, out_path, true, safe_out, sizeof(safe_out))) {
                    is_err = true;
                    sink_puts(&out, root_real[0] ? "output path outside --root sandbox or invalid" : "valid output path `out` required");
                } else {
                    bobc_export_opts_t xo = bobc_export_opts_default();
                    xo.format = detect_fmt_str(fmt_s, safe_out);
                    xo.callouts = j_bool(j_get(args, "callouts"), false);
                    xo.fit_spec = j_str(j_get(args, "fit"));
                    if (xo.fit_spec && xo.fit_spec[0]) xo.callouts = true;
                    xo.merge_single_mesh = j_bool(j_get(args, "merge"), false);
                    FILE *f = fopen(safe_out, "wb");
                    if (!f) {
                        is_err = true;
                        sink_puts(&out, "failed to open export path");
                    } else {
                        bobc_writer_t wr = { f, file_writer_cb, 0, 0 };
                        bobc_status_t st = bobc_scene_export(ctx, sc, &xo, &wr);
                        long sz = ftell(f);
                        fclose(f);
                        if (st != BOBC_OK) {
                            is_err = true;
                            sink_puts(&out, bobc_status_str(st));
                        } else {
                            sink_printf(&out, "{\"ok\":true,\"out\":");
                            sink_json_str(&out, safe_out);
                            sink_printf(&out, ",\"bytes\":%ld}", sz);
                        }
                    }
                }
            } else if (strcmp(tname, "sweep") == 0) {
                const char *param = j_str(j_get(args, "param"));
                const jval_t *vmin_j = j_get(args, "min");
                const jval_t *vmax_j = j_get(args, "max");
                const jval_t *tvol_j = j_get(args, "target_volume");
                const char *part_filter = j_str(j_get(args, "part"));
                bool apply_best = j_bool(j_get(args, "apply"), false);

                if (!doc->source || doc->source_len == 0 || !param || !param[0] ||
                    !vmin_j || vmin_j->type != J_NUM || !vmax_j || vmax_j->type != J_NUM) {
                    is_err = true;
                    sink_puts(&out, "sweep requires active script + param, min, max");
                } else if (!source_has_ident(doc->source, param)) {
                    is_err = true;
                    sink_puts(&out, "parameter not found in active script");
                } else if (tvol_j && tvol_j->type == J_NUM) {
                    /* Deterministic binary-search target-volume solver */
                    double lo = vmin_j->nval, hi = vmax_j->nval;
                    double target = tvol_j->nval;
                    bool wt_lo = false, wt_hi = false;
                    uint32_t t_lo = 0, t_hi = 0;
                    double v_lo = eval_param_volume(ctx, doc, param, lo, part_filter, &wt_lo, &t_lo, NULL);
                    double v_hi = eval_param_volume(ctx, doc, param, hi, part_filter, &wt_hi, &t_hi, NULL);
                    if (t_lo == 0 && t_hi == 0) {
                        is_err = true;
                        sink_puts(&out, "sweep evaluation produced no valid geometry");
                    } else {
                        bool asc = (v_hi >= v_lo);
                        double best_x = lo, best_v = v_lo, best_err = fabs(v_lo - target);
                        if (fabs(v_hi - target) < best_err) { best_x = hi; best_v = v_hi; best_err = fabs(v_hi - target); }

                        double a = lo, b = hi;
                        for (int iter = 0; iter < 16; ++iter) {
                            double mid = 0.5 * (a + b);
                            bool wt = false;
                            double vm = eval_param_volume(ctx, doc, param, mid, part_filter, &wt, NULL, NULL);
                            double err = fabs(vm - target);
                            if (err < best_err) { best_x = mid; best_v = vm; best_err = err; }
                            if ((asc && vm < target) || (!asc && vm > target)) a = mid;
                            else b = mid;
                        }
                        if (apply_best) {
                            char vbuf[64];
                            snprintf(vbuf, sizeof(vbuf), "%.9g", best_x);
                            bobc_doc_set_override(doc, param, vbuf);
                            bobc_doc_eval(doc, NULL, NULL);
                            snap_capture(bobc_doc_scene(doc), &prev_snap);
                        }
                        sink_puts(&out, "{\"ok\":true,\"mode\":\"solve\",\"param\":");
                        sink_json_str(&out, param);
                        sink_printf(&out, ",\"target_volume\":%.6f,\"solved_value\":%.6f,\"achieved_volume\":%.6f,\"abs_error\":%.6f,\"applied\":%s}",
                                    target, best_x, best_v, best_err, apply_best ? "true" : "false");
                    }
                } else {
                    int steps = j_int(j_get(args, "steps"), 5);
                    if (steps < 2) steps = 2;
                    if (steps > 32) steps = 32;
                    double lo = vmin_j->nval, hi = vmax_j->nval;
                    str_sink_t samples = { NULL, 0, 0 };
                    bool any_ok = false;
                    for (int k = 0; k < steps; ++k) {
                        double x = lo + (hi - lo) * ((double)k / (double)(steps - 1));
                        bool wt = false; uint32_t tris = 0; double sz[3] = {0,0,0};
                        double vol = eval_param_volume(ctx, doc, param, x, part_filter, &wt, &tris, sz);
                        if (tris > 0) any_ok = true;
                        if (k > 0) sink_puts(&samples, ",");
                        sink_printf(&samples, "{\"value\":%.6f,\"volume\":%.6f,\"tris\":%u,\"watertight\":%s,\"size\":[%.4f,%.4f,%.4f]}",
                                    x, vol, tris, wt ? "true" : "false", sz[0], sz[1], sz[2]);
                    }
                    if (!any_ok) {
                        is_err = true;
                        sink_puts(&out, "sweep evaluation produced no valid geometry");
                    } else {
                        sink_puts(&out, "{\"ok\":true,\"mode\":\"sweep\",\"param\":");
                        sink_json_str(&out, param);
                        sink_puts(&out, ",\"samples\":[");
                        if (samples.buf) sink_puts(&out, samples.buf);
                        sink_puts(&out, "]}");
                    }
                    free(samples.buf);
                }
            } else if (strcmp(tname, "bom") == 0) {
                const bobc_scene_t *sc = bobc_doc_scene(doc);
                if (!sc || sc->part_count == 0) {
                    is_err = true;
                    sink_puts(&out, "no committed scene for BOM calculation");
                } else {
                    const char *unit_s = j_str(j_get(args, "unit"));
                    const jval_t *dens_j = j_get(args, "density_g_cm3");
                    double override_dens = -1.0;
                    bool bad_arg = false;
                    if (dens_j && dens_j->type != J_NULL) {
                        if (dens_j->type != J_NUM || !(dens_j->nval > 0.0) || !isfinite(dens_j->nval)) {
                            bad_arg = true;
                            sink_puts(&out, "density_g_cm3 must be a positive finite number");
                        } else {
                            override_dens = dens_j->nval;
                        }
                    }
                    bobc_unit_t unit = sc->unit;
                    if (!bad_arg && unit_s && unit_s[0]) {
                        if (strcmp(unit_s, "m") == 0) unit = BOBC_UNIT_M;
                        else if (strcmp(unit_s, "mm") == 0) unit = BOBC_UNIT_MM;
                        else if (strcmp(unit_s, "cm") == 0) unit = BOBC_UNIT_CM;
                        else if (strcmp(unit_s, "um") == 0) unit = BOBC_UNIT_UM;
                        else if (strcmp(unit_s, "in") == 0) unit = BOBC_UNIT_IN;
                        else if (strcmp(unit_s, "ft") == 0) unit = BOBC_UNIT_FT;
                        else {
                            bad_arg = true;
                            sink_puts(&out, "invalid unit (expected m, cm, mm, um, in, or ft)");
                        }
                    }
                    if (bad_arg) {
                        is_err = true;
                    } else {
                    double u2cm = 100.0;
                    const char *uname = "m";
                    switch (unit) {
                        case BOBC_UNIT_CM: u2cm = 1.0; uname = "cm"; break;
                        case BOBC_UNIT_MM: u2cm = 0.1; uname = "mm"; break;
                        case BOBC_UNIT_UM: u2cm = 1e-4; uname = "um"; break;
                        case BOBC_UNIT_IN: u2cm = 2.54; uname = "in"; break;
                        case BOBC_UNIT_FT: u2cm = 30.48; uname = "ft"; break;
                        default:           u2cm = 100.0; uname = "m"; break;
                    }
                    double u2cm2 = u2cm * u2cm;
                    double u2cm3 = u2cm2 * u2cm;
                    double total_vol_cm3 = 0.0, total_area_cm2 = 0.0, total_mass_g = 0.0;
                    double com_num[3] = {0.0, 0.0, 0.0};
                    bool all_wt = true;

                    sink_printf(&out, "{\"ok\":true,\"unit\":\"%s\",\"part_count\":%zu,\"parts\":[", uname, sc->part_count);
                    for (size_t i = 0; i < sc->part_count; ++i) {
                        const bobc_scene_part_t *pt = &sc->parts[i];
                        const bobc_part_report_t *r = &pt->report;
                        double dens = (override_dens > 0.0) ? override_dens
                                    : (pt->mesh ? bobc_material_density_g_cm3(&pt->mesh->mat) : 1.24);
                        double vol_cm3 = r->volume * u2cm3;
                        double area_cm2 = r->surface_area * u2cm2;
                        double mass_g = vol_cm3 * dens;
                        double com[3] = {0.0, 0.0, 0.0};
                        double oh_pct = 0.0;
                        if (pt->mesh) {
                            bobc_query_center_of_mass(pt->mesh, com);
                            oh_pct = bobc_query_overhang_ratio(pt->mesh, 45.0) * 100.0;
                        }
                        if (!r->watertight) all_wt = false;
                        total_vol_cm3 += vol_cm3;
                        total_area_cm2 += area_cm2;
                        total_mass_g += mass_g;
                        com_num[0] += mass_g * com[0];
                        com_num[1] += mass_g * com[1];
                        com_num[2] += mass_g * com[2];

                        if (i > 0) sink_puts(&out, ",");
                        sink_puts(&out, "{\"name\":");
                        sink_json_str(&out, pt->name);
                        sink_puts(&out, ",\"material\":");
                        sink_json_str(&out, r->material[0] ? r->material : "default");
                        sink_printf(&out, ",\"density_g_cm3\":%.3f,\"volume_cm3\":%.4f,\"surface_area_cm2\":%.4f,"
                                    "\"mass_g\":%.4f,\"watertight\":%s,\"overhang_pct\":%.2f,"
                                    "\"size\":[%.4f,%.4f,%.4f],\"center_of_mass\":[%.4f,%.4f,%.4f]}",
                                    dens, vol_cm3, area_cm2, mass_g, r->watertight ? "true" : "false", oh_pct,
                                    r->bbox_max[0] - r->bbox_min[0], r->bbox_max[1] - r->bbox_min[1], r->bbox_max[2] - r->bbox_min[2],
                                    com[0], com[1], com[2]);
                    }
                    double acom[3] = {0.0, 0.0, 0.0};
                    if (total_mass_g > 1e-12) {
                        acom[0] = com_num[0] / total_mass_g;
                        acom[1] = com_num[1] / total_mass_g;
                        acom[2] = com_num[2] / total_mass_g;
                    }
                    sink_printf(&out, "],\"total_volume_cm3\":%.4f,\"total_surface_area_cm2\":%.4f,"
                                "\"total_mass_g\":%.4f,\"total_mass_kg\":%.6f,"
                                "\"assembly_com\":[%.4f,%.4f,%.4f],\"all_watertight\":%s}",
                                total_vol_cm3, total_area_cm2, total_mass_g, total_mass_g * 0.001,
                                acom[0], acom[1], acom[2], all_wt ? "true" : "false");
                    }
                }
            } else if (strcmp(tname, "live_preview") == 0) {
                sink_puts(&out, "{\"ok\":true,\"url\":\"http://127.0.0.1:8080/\",\"studio\":\"docs/index.html\",\"offline_wasm\":true}");
            } else if (strcmp(tname, "batch") == 0) {
                const jval_t *calls = j_get(args, "calls");
                bool stop_on_err = j_bool(j_get(args, "stop_on_error"), true);
                if (depth >= 1) {
                    is_err = true;
                    sink_puts(&out, "nested batch calls are disallowed");
                } else if (!calls || calls->type != J_ARR || calls->count == 0) {
                    is_err = true;
                    sink_puts(&out, "batch requires non-empty `calls` array");
                } else {
                    str_sink_t results = { NULL, 0, 0 };
                    size_t executed = 0;
                    double t0_all = BOBC_NOW_MS();
                    for (size_t ci = 0; ci < calls->count; ++ci) {
                        const jval_t *item = calls->items[ci];
                        const char *ctool = j_str(j_get(item, "tool"));
                        if (!ctool) ctool = j_str(j_get(item, "name"));
                        if (!ctool) ctool = j_str(j_get(item, "cmd"));
                        const jval_t *cargs = j_get(item, "args");
                        if (!cargs) cargs = j_get(item, "arguments");
                        if (!cargs) cargs = item;
                        str_sink_t sub_out = { NULL, 0, 0 };
                        str_sink_t sub_img = { NULL, 0, 0 };
                        double ts0 = BOBC_NOW_MS();
                        bool sub_err = mcp_exec_tool(ctx, doc, &prev_snap, root_real, ctool, cargs, &sub_out, &sub_img, depth + 1);
                        double ts_ms = BOBC_NOW_MS() - ts0;
                        executed++;
                        if (ci > 0) sink_puts(&results, ",");
                        sink_puts(&results, "{\"tool\":");
                        sink_json_str(&results, ctool ? ctool : "");
                        sink_printf(&results, ",\"ok\":%s,\"elapsed_ms\":%.3f,\"output\":", sub_err ? "false" : "true", ts_ms);
                        const char *sbuf = sub_out.buf ? sub_out.buf : "";
                        size_t slen_b = strlen(sbuf);
                        while (slen_b > 0 && (sbuf[slen_b - 1] == '\n' || sbuf[slen_b - 1] == '\r' || sbuf[slen_b - 1] == ' ' || sbuf[slen_b - 1] == '\t')) slen_b--;
                        bool raw_ok = false;
                        if (slen_b > 0 && (sbuf[0] == '{' || sbuf[0] == '[') && !memchr(sbuf, '\n', slen_b) && !memchr(sbuf, '\r', slen_b)) {
                            char *jtmp = (char *)malloc(slen_b + 1u);
                            if (jtmp) {
                                memcpy(jtmp, sbuf, slen_b); jtmp[slen_b] = '\0';
                                jparse_t jp_chk = { jtmp, 0 };
                                jval_t *jv_chk = jp_value(&jp_chk);
                                while (*jp_chk.p == ' ' || *jp_chk.p == '\t' || *jp_chk.p == '\n' || *jp_chk.p == '\r') jp_chk.p++;
                                if (jv_chk && *jp_chk.p == '\0') {
                                    sink_write(&results, (const uint8_t *)jtmp, slen_b);
                                    raw_ok = true;
                                }
                                jval_free(jv_chk);
                                free(jtmp);
                            }
                        }
                        if (!raw_ok) sink_json_str(&results, sbuf);
                        sink_puts(&results, "}");
                        free(sub_out.buf);
                        if (sub_img.buf && sub_img.len > 0) {
                            free(img_b64.buf);
                            img_b64 = sub_img;
                        } else {
                            free(sub_img.buf);
                        }
                        if (sub_err) {
                            is_err = true;
                            if (stop_on_err) break;
                        }
                    }
                    double tot_ms = BOBC_NOW_MS() - t0_all;
                    sink_printf(&out, "{\"ok\":%s,\"executed\":%zu,\"total\":%zu,\"elapsed_ms\":%.3f,\"results\":[",
                                is_err ? "false" : "true", executed, calls->count, tot_ms);
                    if (results.buf) sink_puts(&out, results.buf);
                    sink_puts(&out, "]}");
                    free(results.buf);
                }
            } else {
                is_err = true;
                sink_printf(&out, "unknown tool '%s'", tname);
            }

    *prev_snap_ptr = prev_snap;
    *out_ptr = out;
    *img_b64_ptr = img_b64;
    return is_err;
}

static bobc_status_t mcp_asset_load(void *ud, const char *path, uint8_t **out_data, size_t *out_len) {
    const char *root_real = (const char *)ud;
    if (!path || !out_data || !out_len) return BOBC_ERR_INVALID_ARG;
    char safe_path[PATH_MAX];
    if (!mcp_resolve_path(root_real, path, false, safe_path, sizeof(safe_path))) return BOBC_ERR_IO;
    FILE *f = fopen(safe_path, "rb");
    if (!f) return BOBC_ERR_IO;
    if (fseek(f, 0, SEEK_END) != 0) { fclose(f); return BOBC_ERR_IO; }
    long sz = ftell(f);
    if (sz <= 0 || sz > 32L * 1024L * 1024L) { fclose(f); return BOBC_ERR_IO; }
    rewind(f);
    uint8_t *buf = (uint8_t *)malloc((size_t)sz);
    if (!buf) { fclose(f); return BOBC_ERR_OOM; }
    if (fread(buf, 1, (size_t)sz, f) != (size_t)sz) { free(buf); fclose(f); return BOBC_ERR_IO; }
    fclose(f);
    *out_data = buf;
    *out_len = (size_t)sz;
    return BOBC_OK;
}

static void mcp_asset_release(void *ud, uint8_t *data, size_t len) {
    (void)ud; (void)len;
    free(data);
}

int bobc_mcp_run_stdio_opts(const char *root_dir, size_t max_mem_mb) {
    char root_real[PATH_MAX];
    if (!mcp_init_root(root_dir, root_real)) return 1;

    bobc_budget_t budget = bobc_budget_default();
    if (max_mem_mb > 0u) {
        size_t bytes = max_mem_mb * 1024u * 1024u;
        budget.max_memory_bytes = bytes;
        if (budget.max_cache_bytes > bytes / 4u) budget.max_cache_bytes = bytes / 4u;
    }
    bobc_ctx_t *ctx = bobc_ctx_create(NULL, &budget);
    bobc_doc_t *doc = bobc_doc_create(ctx);
    if (!ctx || !doc) { bobc_doc_destroy(doc); bobc_ctx_destroy(ctx); return 1; }
    bobc_asset_loader_t al = { root_real, mcp_asset_load, mcp_asset_release };
    bobc_ctx_set_asset_loader(ctx, &al);

    scene_snap_t prev_snap;
    memset(&prev_snap, 0, sizeof(prev_snap));

    for (;;) {
        bool used_cl = false;
        char *msg = read_mcp_message(&used_cl);
        if (!msg) break;

        jval_t *req = json_parse(msg);
        free(msg);
        if (!req || req->type != J_OBJ) {
            str_sink_t errp = { NULL, 0, 0 };
            sink_puts(&errp, "{\"jsonrpc\":\"2.0\",\"id\":null,\"error\":{\"code\":-32700,\"message\":\"Parse error\"}}");
            emit_frame(&errp, used_cl);
            free(errp.buf);
            jval_free(req);
            continue;
        }

        const jval_t *idv = j_get(req, "id");
        const char *method = j_str(j_get(req, "method"));
        const jval_t *params = j_get(req, "params");
        if (!method) { jval_free(req); continue; }

        str_sink_t resp = { NULL, 0, 0 };

        if (strcmp(method, "initialize") == 0) {
            sink_puts(&resp, "{\"jsonrpc\":\"2.0\",\"id\":");
            format_json_id(idv, &resp);
            sink_printf(&resp, ",\"result\":{\"protocolVersion\":\"2025-06-18\","
                "\"capabilities\":{\"tools\":{}},\"serverInfo\":{\"name\":\"bobc-mcp\",\"version\":\"%s\"}}}",
                BOBC_VERSION_STRING);
            emit_frame(&resp, used_cl);
        } else if (strcmp(method, "notifications/initialized") == 0) {
            /* Notification — no response required */
        } else if (strcmp(method, "ping") == 0) {
            sink_puts(&resp, "{\"jsonrpc\":\"2.0\",\"id\":");
            format_json_id(idv, &resp);
            sink_puts(&resp, ",\"result\":{}}");
            emit_frame(&resp, used_cl);
        } else if (strcmp(method, "tools/list") == 0) {
            emit_tools_list(&resp, idv);
            emit_frame(&resp, used_cl);
        } else if (strcmp(method, "tools/call") == 0) {
            const char *tool_raw = j_str(j_get(params, "name"));
            const jval_t *args = j_get(params, "arguments");
            str_sink_t out = { NULL, 0, 0 };
            str_sink_t img_b64 = { NULL, 0, 0 };
            bool is_err = mcp_exec_tool(ctx, doc, &prev_snap, root_real, tool_raw, args, &out, &img_b64, 0);

            sink_puts(&resp, "{\"jsonrpc\":\"2.0\",\"id\":");
            format_json_id(idv, &resp);
            sink_printf(&resp, ",\"result\":{\"isError\":%s,\"content\":[{\"type\":\"text\",\"text\":",
                        is_err ? "true" : "false");
            sink_json_str(&resp, out.buf ? out.buf : "");
            sink_puts(&resp, "}");
            if (img_b64.buf && img_b64.len > 0) {
                sink_puts(&resp, ",{\"type\":\"image\",\"data\":\"");
                sink_write(&resp, (const uint8_t *)img_b64.buf, img_b64.len);
                sink_puts(&resp, "\",\"mimeType\":\"image/png\"}");
            }
            sink_puts(&resp, "]}}");
            emit_frame(&resp, used_cl);
            free(out.buf);
            free(img_b64.buf);
        } else if (idv && idv->type != J_NULL) {
            sink_puts(&resp, "{\"jsonrpc\":\"2.0\",\"id\":");
            format_json_id(idv, &resp);
            sink_puts(&resp, ",\"error\":{\"code\":-32601,\"message\":\"Method not found\"}}");
            emit_frame(&resp, used_cl);
        }

        free(resp.buf);
        jval_free(req);
    }

    snap_free(&prev_snap);
    bobc_doc_destroy(doc);
    bobc_ctx_destroy(ctx);
    return 0;
}

int bobc_mcp_run_stdio(void) {
    return bobc_mcp_run_stdio_opts(NULL, 0u);
}

/* Strict single-line JSON splicer: trims trailing whitespace/newlines, validates whole-string
 * JSON with zero embedded CR/LF; falls back to JSON string escaping on non-JSON text. */
static void sink_json_or_str(str_sink_t *dst, const char *s) {
    if (!s || !s[0]) { sink_puts(dst, "\"\""); return; }
    size_t len = strlen(s);
    while (len > 0 && (s[len - 1] == '\n' || s[len - 1] == '\r' || s[len - 1] == ' ' || s[len - 1] == '\t')) {
        len--;
    }
    if (len > 0 && (s[0] == '{' || s[0] == '[') && !memchr(s, '\n', len) && !memchr(s, '\r', len)) {
        char *tmp = (char *)malloc(len + 1u);
        if (tmp) {
            memcpy(tmp, s, len);
            tmp[len] = '\0';
            jparse_t jp = { tmp, 0 };
            jval_t *v = jp_value(&jp);
            while (*jp.p == ' ' || *jp.p == '\t' || *jp.p == '\n' || *jp.p == '\r') jp.p++;
            bool valid = (v != NULL && *jp.p == '\0');
            jval_free(v);
            if (valid) {
                sink_write(dst, (const uint8_t *)tmp, len);
                free(tmp);
                return;
            }
            free(tmp);
        }
    }
    sink_json_str(dst, s);
}

static char *read_ndjson_line(void) {
    size_t cap = 4096u, len = 0u;
    const size_t max_line = 16u * 1024u * 1024u;
    char *buf = (char *)malloc(cap);
    if (!buf) return NULL;
    for (;;) {
        int c = fgetc(stdin);
        if (c == EOF) {
            if (len == 0u) { free(buf); return NULL; }
            break;
        }
        if (c == '\n') {
            if (len == 0u) continue; /* skip blank lines */
            break;
        }
        if (len + 2u >= cap) {
            if (cap >= max_line) {
                /* Drain rest of oversized line */
                while ((c = fgetc(stdin)) != EOF && c != '\n') {}
                buf[0] = '\0';
                return buf;
            }
            size_t nc = cap * 2u;
            if (nc > max_line) nc = max_line;
            char *nb = (char *)realloc(buf, nc);
            if (!nb) { free(buf); return NULL; }
            buf = nb; cap = nc;
        }
        buf[len++] = (char)c;
    }
    while (len > 0u && buf[len - 1u] == '\r') len--;
    buf[len] = '\0';
    return buf;
}

/* Ultra-fast zero-boilerplate Shell NDJSON batch runner (`bobc batch [--root DIR] [--max-mem MB]`)
 * Input line: {"cmd":"eval","script":"..."} or {"tool":"verify","args":{...}}
 * Output line: {"ok":true,"cmd":"eval","elapsed_ms":0.42,"result":...} */
int bobc_batch_run_stdio_opts(const char *root_dir, size_t max_mem_mb) {
    char root_real[PATH_MAX];
    if (!mcp_init_root(root_dir, root_real)) return 1;

    bobc_budget_t budget = bobc_budget_default();
    if (max_mem_mb > 0u) {
        size_t bytes = max_mem_mb * 1024u * 1024u;
        budget.max_memory_bytes = bytes;
        if (budget.max_cache_bytes > bytes / 4u) budget.max_cache_bytes = bytes / 4u;
    }
    bobc_ctx_t *ctx = bobc_ctx_create(NULL, &budget);
    bobc_doc_t *doc = bobc_doc_create(ctx);
    if (!ctx || !doc) { bobc_doc_destroy(doc); bobc_ctx_destroy(ctx); return 1; }
    bobc_asset_loader_t al = { root_real, mcp_asset_load, mcp_asset_release };
    bobc_ctx_set_asset_loader(ctx, &al);

    scene_snap_t prev_snap;
    memset(&prev_snap, 0, sizeof(prev_snap));

    for (;;) {
        char *msg = read_ndjson_line();
        if (!msg) break;
        jparse_t jp = { msg, 0 };
        jval_t *req = jp_value(&jp);
        while (*jp.p == ' ' || *jp.p == '\t' || *jp.p == '\n' || *jp.p == '\r') jp.p++;
        bool valid_obj = (req != NULL && req->type == J_OBJ && *jp.p == '\0');
        free(msg);
        if (!valid_obj) {
            printf("{\"ok\":false,\"error\":\"invalid JSON line\"}\n");
            fflush(stdout);
            jval_free(req);
            continue;
        }
        const char *cmd = j_str(j_get(req, "cmd"));
        if (!cmd) cmd = j_str(j_get(req, "tool"));
        if (!cmd) cmd = j_str(j_get(req, "name"));
        const jval_t *args = j_get(req, "args");
        if (!args) args = j_get(req, "arguments");
        if (!args) args = req;

        str_sink_t out = { NULL, 0, 0 };
        str_sink_t img_b64 = { NULL, 0, 0 };
        double t0 = BOBC_NOW_MS();
        bool is_err = mcp_exec_tool(ctx, doc, &prev_snap, root_real, cmd, args, &out, &img_b64, 0);
        double elapsed_ms = BOBC_NOW_MS() - t0;

        str_sink_t line = { NULL, 0, 0 };
        sink_printf(&line, "{\"ok\":%s,\"cmd\":", is_err ? "false" : "true");
        sink_json_str(&line, cmd ? cmd : "");
        sink_printf(&line, ",\"elapsed_ms\":%.3f,\"result\":", elapsed_ms);
        sink_json_or_str(&line, out.buf ? out.buf : "");
        if (img_b64.buf && img_b64.len > 0) {
            sink_puts(&line, ",\"image_png_base64\":\"");
            sink_write(&line, (const uint8_t *)img_b64.buf, img_b64.len);
            sink_puts(&line, "\"");
        }
        sink_puts(&line, "}\n");
        if (line.buf) fwrite(line.buf, 1, line.len, stdout);
        fflush(stdout);
        free(line.buf);
        free(out.buf);
        free(img_b64.buf);
        jval_free(req);
    }

    snap_free(&prev_snap);
    bobc_doc_destroy(doc);
    bobc_ctx_destroy(ctx);
    return 0;
}
