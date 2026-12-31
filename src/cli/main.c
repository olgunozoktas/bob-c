#if defined(__APPLE__) && !defined(_DARWIN_C_SOURCE)
#define _DARWIN_C_SOURCE 1
#endif
#ifndef _POSIX_C_SOURCE
#define _POSIX_C_SOURCE 200809L
#endif
#include "core/internal.h"
#include <errno.h>
#ifndef _WIN32
#include <signal.h>
#include <sys/types.h>
#include <sys/stat.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <arpa/inet.h>
#include <unistd.h>
#ifndef INADDR_LOOPBACK
#define INADDR_LOOPBACK 0x7f000001u
#endif
#endif

/* Built-in Node-free stdio MCP server & fast NDJSON batch runner (src/mcp/mcp_server.c) */
int bobc_mcp_run_stdio(void);
int bobc_mcp_run_stdio_opts(const char *root_dir, size_t max_mem_mb);
int bobc_batch_run_stdio_opts(const char *root_dir, size_t max_mem_mb);

#define CLI_MAX_BUF_BYTES (128u * 1024u * 1024u)

typedef struct {
    uint8_t *buf;
    size_t len;
    size_t cap;
    bool oom;
} cli_mem_buf_t;

static bobc_status_t mem_writer_fn(void *ud, const uint8_t *data, size_t len) {
    cli_mem_buf_t *m = (cli_mem_buf_t *)ud;
    if (m->oom) return BOBC_ERR_OOM;
    if (len > CLI_MAX_BUF_BYTES || m->len > CLI_MAX_BUF_BYTES - len - 1u) {
        m->oom = true;
        return BOBC_ERR_OOM;
    }
    size_t need = m->len + len + 1u;
    if (need > m->cap) {
        size_t nc = m->cap ? m->cap : 4096u;
        while (nc < need) {
            if (nc > CLI_MAX_BUF_BYTES / 2u) { nc = need; break; }
            nc *= 2u;
        }
        uint8_t *nb = (uint8_t *)realloc(m->buf, nc);
        if (!nb) { m->oom = true; return BOBC_ERR_OOM; }
        m->buf = nb;
        m->cap = nc;
    }
    memcpy(m->buf + m->len, data, len);
    m->len += len;
    m->buf[m->len] = 0;
    return BOBC_OK;
}

static bobc_status_t file_writer_fn(void *ud, const uint8_t *data, size_t len) {
    FILE *f = (FILE *)ud;
    if (fwrite(data, 1, len, f) != len) return BOBC_ERR_IO;
    return BOBC_OK;
}

static bobc_status_t stdout_writer_fn(void *ud, const uint8_t *data, size_t len) {
    (void)ud;
    if (fwrite(data, 1, len, stdout) != len) return BOBC_ERR_IO;
    return BOBC_OK;
}

static void print_json_escaped(const char *s) {
    putchar('"');
    if (s) {
        for (const unsigned char *p = (const unsigned char *)s; *p; ++p) {
            if (*p == '"' || *p == '\\') { putchar('\\'); putchar(*p); }
            else if (*p == '\n') fputs("\\n", stdout);
            else if (*p == '\r') fputs("\\r", stdout);
            else if (*p == '\t') fputs("\\t", stdout);
            else if (*p < 0x20) printf("\\u%04x", (unsigned)*p);
            else putchar(*p);
        }
    }
    putchar('"');
}

static bool cli_source_has_ident(const char *src, const char *ident) {
    if (!src || !ident || !ident[0]) return false;
    size_t n = strlen(ident);
    const char *p = src;
    while ((p = strstr(p, ident)) != NULL) {
        bool l = (p == src) || !(isalnum((unsigned char)p[-1]) || p[-1] == '_');
        bool r = !(isalnum((unsigned char)p[n]) || p[n] == '_');
        if (l && r) return true;
        p += n;
    }
    return false;
}

/* Atomic write: write to <path>.tmp then rename so previous file stays intact on failure! */
static bobc_status_t write_via_temp(const char *path, bobc_status_t (*cb)(bobc_writer_t *, void *), void *ud) {
    char tmp_path[1024];
    snprintf(tmp_path, sizeof(tmp_path), "%s.bobc.tmp", path);
    FILE *f = fopen(tmp_path, "wb");
    if (!f) return BOBC_ERR_IO;
    bobc_writer_t w = { f, file_writer_fn, 0, 0 };
    bobc_status_t st = cb(&w, ud);
    if (fclose(f) != 0 && st == BOBC_OK) st = BOBC_ERR_IO;
    if (st != BOBC_OK) { remove(tmp_path); return st; }
#ifdef _WIN32
    remove(path);
#endif
    if (rename(tmp_path, path) != 0) { remove(tmp_path); return BOBC_ERR_IO; }
    return BOBC_OK;
}

static bobc_format_t detect_format_ext(const char *path) {
    if (!path) return BOBC_FMT_GLB;
    const char *dot = strrchr(path, '.');
    if (!dot) return BOBC_FMT_GLB;
    dot++;
    if (strcmp(dot, "glb") == 0)  return BOBC_FMT_GLB;
    if (strcmp(dot, "gltf") == 0) return BOBC_FMT_GLTF;
    if (strcmp(dot, "stl") == 0)  return BOBC_FMT_STL;
    if (strcmp(dot, "obj") == 0)  return BOBC_FMT_OBJ;
    if (strcmp(dot, "3mf") == 0)  return BOBC_FMT_3MF;
    if (strcmp(dot, "step") == 0 || strcmp(dot, "stp") == 0) return BOBC_FMT_STEP;
    if (strcmp(dot, "usdz") == 0) return BOBC_FMT_USDZ;
    if (strcmp(dot, "usda") == 0) return BOBC_FMT_USDA;
    if (strcmp(dot, "ply") == 0)  return BOBC_FMT_PLY;
    if (strcmp(dot, "off") == 0)  return BOBC_FMT_OFF;
    if (strcmp(dot, "amf") == 0)  return BOBC_FMT_AMF;
    if (strcmp(dot, "dae") == 0)  return BOBC_FMT_DAE;
    if (strcmp(dot, "x3d") == 0)  return BOBC_FMT_X3D;
    if (strcmp(dot, "wrl") == 0)  return BOBC_FMT_WRL;
    if (strcmp(dot, "fbx") == 0)  return BOBC_FMT_FBX;
    if (strcmp(dot, "svg") == 0)  return BOBC_FMT_SVG;
    if (strcmp(dot, "png") == 0)  return BOBC_FMT_PNG;
    if (strcmp(dot, "gif") == 0)  return BOBC_FMT_GIF;
    if (strcmp(dot, "y4m") == 0)  return BOBC_FMT_Y4M;
    return BOBC_FMT_GLB;
}

static char *read_all_file(const char *path, size_t *out_len) {
    FILE *f = (path && strcmp(path, "-") != 0) ? fopen(path, "rb") : stdin;
    if (!f) return NULL;
    size_t cap = 4096u, len = 0u;
    char *buf = (char *)malloc(cap);
    if (!buf) { if (f != stdin) fclose(f); return NULL; }
    for (;;) {
        if (len + 4096u + 1u > cap) {
            if (cap >= CLI_MAX_BUF_BYTES) { free(buf); if (f != stdin) fclose(f); return NULL; }
            size_t nc = (cap <= CLI_MAX_BUF_BYTES / 2u) ? (cap * 2u) : CLI_MAX_BUF_BYTES;
            char *nb = (char *)realloc(buf, nc);
            if (!nb) { free(buf); if (f != stdin) fclose(f); return NULL; }
            buf = nb;
            cap = nc;
        }
        size_t n = fread(buf + len, 1, 4096u, f);
        len += n;
        if (n < 4096u) break;
    }
    if (f != stdin) fclose(f);
    buf[len] = '\0';
    *out_len = len;
    return buf;
}

static bobc_status_t fs_asset_load(void *ud, const char *path, uint8_t **out_data, size_t *out_len) {
    (void)ud;
    if (!path || strstr(path, "..") != NULL) return BOBC_ERR_IO;
    size_t len = 0;
    char *d = read_all_file(path, &len);
    if (!d) return BOBC_ERR_IO;
    *out_data = (uint8_t *)d;
    *out_len = len;
    return BOBC_OK;
}

static void fs_asset_release(void *ud, uint8_t *data, size_t len) {
    (void)ud; (void)len;
    free(data);
}

typedef struct {
    bobc_ctx_t *ctx;
    const bobc_scene_t *scene;
    bobc_export_opts_t eopts;
    bobc_render_opts_t ropts;
    bobc_format_t img_fmt;
} export_cb_ctx_t;

static bobc_status_t export_mesh_cb(bobc_writer_t *w, void *ud) {
    export_cb_ctx_t *c = (export_cb_ctx_t *)ud;
    return bobc_scene_export(c->ctx, c->scene, &c->eopts, w);
}

static bobc_status_t render_img_cb(bobc_writer_t *w, void *ud) {
    export_cb_ctx_t *c = (export_cb_ctx_t *)ud;
    return bobc_scene_render_to_writer(c->ctx, c->scene, &c->ropts, c->img_fmt, NULL, w);
}

typedef struct {
    bobc_ctx_t *ctx;
    const bobc_scene_t *scene;
    bobc_render_opts_t ropts;
    bobc_format_t img_fmt;
    uint32_t frames;
    double fps;
    bool orbit;
    bool animate;
    const char *anim_clip;
} turntable_cb_ctx_t;

static bobc_status_t render_turntable_cb(bobc_writer_t *w, void *ud) {
    turntable_cb_ctx_t *c = (turntable_cb_ctx_t *)ud;
    uint32_t nf = c->frames >= 2u ? c->frames : 24u;
    if (nf > 360u) nf = 360u;
    double fps = c->fps > 0.5 ? c->fps : 15.0;
    uint32_t rw = c->ropts.width ? c->ropts.width : 320u;
    uint32_t rh = c->ropts.height ? c->ropts.height : 240u;
    size_t fbytes = (size_t)rw * (size_t)rh * 4u;

    bobc_camera_t base_cam;
    if (c->ropts.camera_override.valid) base_cam = c->ropts.camera_override;
    else bobc_scene_default_camera(c->scene, &base_cam);
    double dx = base_cam.eye[0] - base_cam.look[0];
    double dy = base_cam.eye[1] - base_cam.look[1];
    double dz = base_cam.eye[2] - base_cam.look[2];
    double horiz_r = sqrt(dx * dx + dy * dy);
    if (horiz_r < 1e-4) horiz_r = fabs(dz) > 1e-4 ? fabs(dz) : 3.0;
    double base_ang = atan2(dy, dx);

    double clip_dur = (c->animate && c->scene->anim_track_count > 0u)
        ? bobc_scene_clip_duration(c->scene, c->anim_clip)
        : 0.0;

    uint8_t **fptrs = (uint8_t **)calloc(nf, sizeof(uint8_t *));
    if (!fptrs) return BOBC_ERR_OOM;
    bobc_status_t st = BOBC_OK;
    for (uint32_t fi = 0; fi < nf; ++fi) {
        fptrs[fi] = (uint8_t *)malloc(fbytes);
        if (!fptrs[fi]) { st = BOBC_ERR_OOM; break; }
        bobc_mesh_t **saved_pose = NULL;
        if (c->animate && clip_dur > 1e-6) {
            double t_fi = clip_dur * (double)fi / (double)nf;
            saved_pose = bobc_scene_apply_anim_pose(c->ctx, (bobc_scene_t *)c->scene, c->anim_clip, t_fi);
        }
        bobc_render_opts_t ro = c->ropts;
        ro.width = rw; ro.height = rh;
        ro.camera_override = base_cam;
        ro.camera_override.valid = true;
        if (c->orbit) {
            double ang = base_ang + (2.0 * BOBC_PI * (double)fi) / (double)nf;
            ro.camera_override.eye[0] = base_cam.look[0] + horiz_r * cos(ang);
            ro.camera_override.eye[1] = base_cam.look[1] + horiz_r * sin(ang);
            ro.camera_override.eye[2] = base_cam.look[2] + dz;
        }
        st = bobc_render_rgba8(c->ctx, c->scene, &ro, NULL, fptrs[fi]);
        if (saved_pose) {
            bobc_scene_restore_anim_pose(c->ctx, (bobc_scene_t *)c->scene, saved_pose);
        }
        if (st != BOBC_OK) break;
    }
    if (st == BOBC_OK) {
        if (c->img_fmt == BOBC_FMT_Y4M) {
            st = bobc_encode_y4m_rgba8(c->ctx, (const uint8_t *const *)fptrs, nf, rw, rh, fps, w);
        } else {
            uint32_t delay_cs = (uint32_t)(100.0 / fps + 0.5);
            if (delay_cs < 2u) delay_cs = 2u;
            st = bobc_encode_gif_rgba8(c->ctx, (const uint8_t *const *)fptrs, nf, rw, rh, delay_cs, w);
        }
    }
    for (uint32_t fi = 0; fi < nf; ++fi) free(fptrs[fi]);
    free(fptrs);
    return st;
}

typedef struct {
    char path[512];
    double ratio;
    size_t parts_written;
    uint64_t orig_tris;
    uint64_t out_tris;
    uint64_t target_tris;
    size_t fallback_parts;
} lod_info_t;

static int export_lod_chain(bobc_ctx_t *ctx, const bobc_scene_t *scene, const bobc_export_opts_t *xopts,
                            const char *base_path, const char *lod_spec,
                            lod_info_t *out_infos, int max_infos, int *out_count) {
    if (!lod_spec || !lod_spec[0] || !base_path || !base_path[0]) return 0;
    const char *dot = strrchr(base_path, '.');
    size_t stem_len = dot ? (size_t)(dot - base_path) : strlen(base_path);
    const char *ext = dot ? dot : ".glb";
    if (stem_len >= 460u) return 1;

    size_t sp = 0, ep = scene->part_count;
    if (!xopts->scene_all && !xopts->merge_single_mesh && scene->part_count > 0) {
        sp = scene->last_part_idx;
        ep = sp + 1;
    }

    int rc = 0, lod_idx = 1;
    const char *p = lod_spec;
    while (p && *p) {
        const char *comma = strchr(p, ',');
        double ratio = atof(p);
        if (ratio > 0.02 && ratio < 0.99) {
            bobc_scene_t *lsc = bobc_scene_new(ctx, (ep > sp) ? (ep - sp) : 1u);
            if (!lsc) return 1;
            lsc->unit = scene->unit;
            lsc->quantize_glb = scene->quantize_glb;
            lsc->meta = scene->meta;
            lsc->has_meta = scene->has_meta;
            lsc->camera = scene->camera;
            lsc->extra_camera_count = scene->extra_camera_count;
            if (scene->extra_camera_count > 0u) {
                memcpy(lsc->extra_cameras, scene->extra_cameras,
                       scene->extra_camera_count * sizeof(bobc_named_camera_t));
            }
            if (scene->light_count > 0u && scene->lights) {
                lsc->lights = (bobc_light_t *)bobc_alloc(ctx, scene->light_count * sizeof(bobc_light_t));
                if (lsc->lights) {
                    memcpy(lsc->lights, scene->lights, scene->light_count * sizeof(bobc_light_t));
                    lsc->light_count = scene->light_count;
                    lsc->light_cap = scene->light_count;
                }
            }
            for (size_t ai = 0; ai < scene->anim_track_count; ++ai) {
                const bobc_anim_track_t *tr = &scene->anim_tracks[ai];
                bobc_scene_add_anim_track_ex(lsc, tr->clip, tr->target, tr->path, tr->times, tr->vals, tr->count,
                                             tr->val_stride ? tr->val_stride : 3u, tr->relative, tr->interp);
            }
            uint64_t orig_tris = 0, out_tris = 0;
            size_t fallback_parts = 0, written_parts = 0;
            for (size_t i = sp; i < ep; ++i) {
                const bobc_mesh_t *m = scene->parts[i].mesh;
                if (!m) continue;
                if (m->is_anchor && m->tri_count == 0) {
                    bobc_scene_set_part(lsc, scene->parts[i].name, (bobc_mesh_t *)m, 0.0);
                    written_parts++;
                    continue;
                }
                if (m->tri_count == 0) continue;
                orig_tris += m->tri_count;
                bobc_mesh_t *dm = bobc_op_decimate(ctx, m, ratio, 0u);
                if (!dm || dm->tri_count < 4u) {
                    if (dm) bobc_mesh_release(dm);
                    dm = bobc_op_decimate(ctx, m, 0.5 * (ratio + 1.0), 0u);
                }
                const bobc_mesh_t *use_m = (dm && dm->tri_count >= 4u) ? dm : m;
                if (use_m == m || (m->tri_count > 12u && use_m->tri_count == m->tri_count)) {
                    fallback_parts++;
                }
                out_tris += use_m->tri_count;
                written_parts++;
                bobc_scene_set_part(lsc, scene->parts[i].name, (bobc_mesh_t *)use_m, 0.0);
                if (dm) bobc_mesh_release(dm);
            }
            char lpath[512];
            snprintf(lpath, sizeof(lpath), "%.*s_LOD%d%s", (int)stem_len, base_path, lod_idx, ext);
            export_cb_ctx_t ec = { ctx, lsc, *xopts, bobc_render_opts_default(), BOBC_FMT_PNG };
            ec.eopts.scene_all = true;
            ec.eopts.format = detect_format_ext(lpath);
            if (write_via_temp(lpath, export_mesh_cb, &ec) != BOBC_OK) {
                fprintf(stderr, "error: failed to export LOD %s\n", lpath);
                rc = 1;
            } else if (out_infos && out_count && *out_count < max_infos) {
                lod_info_t *li = &out_infos[(*out_count)++];
                snprintf(li->path, sizeof(li->path), "%s", lpath);
                li->ratio = ratio;
                li->parts_written = written_parts;
                li->orig_tris = orig_tris;
                li->out_tris = out_tris;
                li->target_tris = (uint64_t)((double)orig_tris * ratio + 0.5);
                li->fallback_parts = fallback_parts;
            }
            bobc_scene_destroy(lsc);
            lod_idx++;
        }
        p = comma ? (comma + 1) : NULL;
    }
    return rc;
}

static void print_usage(void) {
    printf("bobc %s — High-performance local 3D modeling, rendering & CAD engine in ISO C23\n"
           "Compatible with Bob v1.3.3 (.pipe) and Sculta workflows.\n\n"
           "%s", BOBC_VERSION_STRING, bobc_spec_text("cli"));
}

static bobc_unit_t parse_unit_str(const char *s) {
    if (!s) return BOBC_UNIT_M;
    if (strcmp(s, "mm") == 0) return BOBC_UNIT_MM;
    if (strcmp(s, "cm") == 0) return BOBC_UNIT_CM;
    if (strcmp(s, "um") == 0) return BOBC_UNIT_UM;
    if (strcmp(s, "in") == 0) return BOBC_UNIT_IN;
    if (strcmp(s, "ft") == 0) return BOBC_UNIT_FT;
    return BOBC_UNIT_M;
}

static void apply_set_string(bobc_doc_t *doc, const char *spec) {
    char copy[512];
    snprintf(copy, sizeof(copy), "%s", spec);
    char *p = copy;
    while (p && *p) {
        char *semi = strchr(p, ';');
        if (semi) *semi = '\0';
        char *eq = strchr(p, '=');
        if (eq) {
            *eq = '\0';
            while (*p == ' ') p++;
            bobc_doc_set_override(doc, p, eq + 1);
        }
        p = semi ? (semi + 1) : NULL;
    }
}

static double unit_to_cm_info(bobc_unit_t u, const char **out_name) {
    switch (u) {
        case BOBC_UNIT_CM: if (out_name) *out_name = "cm"; return 1.0;
        case BOBC_UNIT_MM: if (out_name) *out_name = "mm"; return 0.1;
        case BOBC_UNIT_UM: if (out_name) *out_name = "um"; return 1e-4;
        case BOBC_UNIT_IN: if (out_name) *out_name = "in"; return 2.54;
        case BOBC_UNIT_FT: if (out_name) *out_name = "ft"; return 30.48;
        default:           if (out_name) *out_name = "m";  return 100.0;
    }
}

#ifndef _WIN32
static volatile sig_atomic_t g_serve_stop = 0;
static void serve_sig_handler(int sig) { (void)sig; g_serve_stop = 1; }

static void serve_write_all(int fd, const void *data, size_t len) {
    const uint8_t *p = (const uint8_t *)data;
    size_t sent = 0;
    while (sent < len) {
        ssize_t n = write(fd, p + sent, len - sent);
        if (n <= 0) {
            if (n < 0 && errno == EINTR) continue;
            break;
        }
        sent += (size_t)n;
    }
}

static void serve_send_http_ex(int fd, bool head_only, int status, const char *status_text,
                               const char *ctype, const void *body, size_t body_len) {
    char hdr[512];
    int hlen = snprintf(hdr, sizeof(hdr),
        "HTTP/1.1 %d %s\r\n"
        "Content-Type: %s\r\n"
        "Content-Length: %zu\r\n"
        "Cache-Control: no-store\r\n"
        "Connection: close\r\n\r\n",
        status, status_text, ctype, body_len);
    if (hlen > 0) serve_write_all(fd, hdr, (size_t)hlen);
    if (!head_only && body && body_len > 0) serve_write_all(fd, body, body_len);
}

static void serve_send_http(int fd, int status, const char *status_text,
                            const char *ctype, const void *body, size_t body_len) {
    serve_send_http_ex(fd, false, status, status_text, ctype, body, body_len);
}

static void serve_send_str(int fd, bool head_only, int status, const char *status_text,
                           const char *ctype, const char *lit) {
    serve_send_http_ex(fd, head_only, status, status_text, ctype, lit, lit ? strlen(lit) : 0u);
}

static bool serve_query_has(const char *query, const char *kv) {
    if (!query || !kv) return false;
    size_t klen = strlen(kv);
    const char *p = query;
    while (*p) {
        const char *amp = strchr(p, '&');
        size_t seg = amp ? (size_t)(amp - p) : strlen(p);
        if (seg == klen && memcmp(p, kv, klen) == 0) return true;
        if (!amp) break;
        p = amp + 1;
    }
    return false;
}

static void mem_puts(cli_mem_buf_t *m, const char *s) {
    if (s) mem_writer_fn(m, (const uint8_t *)s, strlen(s));
}

static void mem_json_str(cli_mem_buf_t *m, const char *s) {
    mem_puts(m, "\"");
    if (s) {
        for (const unsigned char *p = (const unsigned char *)s; *p; ++p) {
            char esc[8];
            if (*p == '"' || *p == '\\') { esc[0] = '\\'; esc[1] = (char)*p; mem_writer_fn(m, (const uint8_t *)esc, 2); }
            else if (*p == '\n') mem_puts(m, "\\n");
            else if (*p == '\r') mem_puts(m, "\\r");
            else if (*p == '\t') mem_puts(m, "\\t");
            else if (*p < 0x20) { snprintf(esc, sizeof(esc), "\\u%04x", (unsigned)*p); mem_puts(m, esc); }
            else mem_writer_fn(m, p, 1);
        }
    }
    mem_puts(m, "\"");
}

static const char SERVE_HTML_PAGE[] =
"<!doctype html><html lang='en'><head><meta charset='utf-8'>"
"<title>Bob-C Live Studio</title><style>"
"body{margin:0;background:#0d1117;color:#e6edf3;font:14px/1.45 system-ui,sans-serif;display:flex;flex-direction:column;height:100vh}"
"header{display:flex;align-items:center;gap:12px;padding:10px 16px;background:#161b22;border-bottom:1px solid #30363d;flex-wrap:wrap}"
"header h1{margin:0;font-size:16px;color:#58a6ff} .pill{padding:3px 9px;border-radius:12px;font-size:12px;background:#21262d}"
".ok{color:#3fb950}.err{color:#f85149} main{display:grid;grid-template-columns:1fr 340px;flex:1;min-height:0}"
".vp{display:flex;align-items:center;justify-content:center;background:#090c10;padding:12px;overflow:hidden}"
".vp img{max-width:100%;max-height:100%;border-radius:8px;box-shadow:0 8px 30px rgba(0,0,0,.6)}"
"aside{background:#161b22;border-left:1px solid #30363d;padding:14px;overflow:auto}"
".btns{display:flex;gap:6px;flex-wrap:wrap;margin:6px 0 12px} button,a.dl{background:#21262d;color:#e6edf3;border:1px solid #30363d;border-radius:6px;padding:5px 10px;cursor:pointer;text-decoration:none;font-size:12px}"
"button.active,button:hover,a.dl:hover{background:#1f6feb;border-color:#388bfd}"
"table{width:100%;border-collapse:collapse;font-size:12px} th,td{text-align:left;padding:5px 4px;border-bottom:1px solid #21262d}"
"#errbox{display:none;background:#3d1319;border:1px solid #f85149;padding:8px;border-radius:6px;margin-bottom:10px;font-size:12px;white-space:pre-wrap}"
"</style></head><body>"
"<header><h1>Bob-C Live Studio</h1><span id='file' class='pill'>...</span><span id='status' class='pill'>loading</span>"
"<div style='margin-left:auto;display:flex;gap:6px'>"
"<a class='dl' href='/api/model.glb' download>GLB</a>"
"<a class='dl' href='/api/model.stl' download>STL</a>"
"<a class='dl' href='/api/drawing.svg' download>SVG</a></div></header>"
"<main><div class='vp'><img id='img' alt='Bob-C render'/></div>"
"<aside><div id='errbox'></div>"
"<div>View</div><div class='btns' id='vbtns'>"
"<button data-v='iso'>Iso</button><button data-v='quad'>Quad</button>"
"<button data-v='front'>Front</button><button data-v='top'>Top</button><button data-v='right'>Right</button></div>"
"<div>Mode</div><div class='btns' id='mbtns'>"
"<button data-m='draft'>Draft</button><button data-m='wire'>Wire</button>"
"<button data-m='section'>Section</button><button data-m='pbr'>PBR</button></div>"
"<h3>Parts &amp; BOM</h3><table><thead><tr><th>Part</th><th>WT</th><th>Tris</th><th>Mass(g)</th></tr></thead>"
"<tbody id='parts'></tbody></table><p id='summary' style='font-size:12px;color:#8b949e'></p></aside></main>"
"<script>let rev=-1,view=null,mode=null;"
"function syncBtns(){document.querySelectorAll('#vbtns button').forEach(x=>x.classList.toggle('active',x.dataset.v===view));"
"document.querySelectorAll('#mbtns button').forEach(x=>x.classList.toggle('active',x.dataset.m===mode));}"
"function refreshImg(){document.getElementById('img').src='/api/render.png?view='+(view||'iso')+'&mode='+(mode||'draft')+'&r='+rev+'&t='+Date.now();}"
"document.querySelectorAll('#vbtns button').forEach(b=>b.onclick=()=>{view=b.dataset.v;syncBtns();refreshImg();});"
"document.querySelectorAll('#mbtns button').forEach(b=>b.onclick=()=>{mode=b.dataset.m;syncBtns();refreshImg();});"
"async function poll(){try{const r=await fetch('/api/state');const s=await r.json();"
"if(!view){view=s.default_view||'iso';mode=s.default_mode||'draft';syncBtns();}"
"document.getElementById('file').textContent=s.file||'';"
"const st=document.getElementById('status');st.textContent=s.stale?'stale (error)':('rev '+s.revision+' • '+(s.eval_ms||0).toFixed(1)+' ms');"
"st.className='pill '+(s.stale?'err':'ok');"
"const eb=document.getElementById('errbox');eb.style.display=s.error?'block':'none';eb.textContent=s.error||'';"
"if(s.revision!==rev){rev=s.revision;refreshImg();"
"const tb=document.getElementById('parts');tb.textContent='';"
"for(const p of (s.parts||[])){const tr=document.createElement('tr');"
"const td0=document.createElement('td');td0.textContent=String(p.name||'');"
"const td1=document.createElement('td');td1.className=p.watertight?'ok':'err';td1.textContent=p.watertight?'ok':'NO';"
"const td2=document.createElement('td');td2.textContent=String(p.tris||0);"
"const td3=document.createElement('td');td3.textContent=Number(p.mass_g||0).toFixed(1);"
"tr.append(td0,td1,td2,td3);tb.appendChild(tr);}"
"document.getElementById('summary').textContent='Total mass: '+Number(s.total_mass_g||0).toFixed(2)+' g • '+(s.parts||[]).length+' part(s)';}}"
"catch(e){} setTimeout(poll,450);} poll();</script></body></html>";

static const char *serve_view_name(bobc_view_preset_t v) {
    switch (v) {
        case BOBC_VIEW_QUAD:  return "quad";
        case BOBC_VIEW_FRONT: return "front";
        case BOBC_VIEW_TOP:   return "top";
        case BOBC_VIEW_RIGHT: return "right";
        default:              return "iso";
    }
}

static const char *serve_mode_name(bobc_render_mode_t m) {
    switch (m) {
        case BOBC_RENDER_WIRE:      return "wire";
        case BOBC_RENDER_SECTION:   return "section";
        case BOBC_RENDER_PATHTRACE: return "pbr";
        default:                    return "draft";
    }
}

static long serve_stat_nsec(const struct stat *st) {
#if defined(__APPLE__)
    return st->st_mtimespec.tv_nsec;
#elif defined(_POSIX_C_SOURCE) || defined(__linux__) || defined(__unix__)
    return st->st_mtim.tv_nsec;
#else
    (void)st;
    return 0L;
#endif
}

static int run_serve_loopback(bobc_ctx_t *ctx, const char *script_path, int port,
                              bobc_view_preset_t def_view, bobc_render_mode_t def_mode) {
    bobc_doc_t *doc = bobc_doc_create(ctx);
    if (!doc) { fprintf(stderr, "error: out of memory\n"); return 1; }

    time_t last_mtime = 0;
    long last_nsec = 0;
    off_t last_size = -1;
    uint64_t last_hash = 0;
    uint64_t rev = 0;
    char last_err[512] = "";
    bool stale = false;
    bobc_eval_opts_t eopts = bobc_eval_opts_default();

    /* Initial load */
    {
        struct stat st_buf;
        if (stat(script_path, &st_buf) == 0) {
            last_mtime = st_buf.st_mtime;
            last_nsec = serve_stat_nsec(&st_buf);
            last_size = st_buf.st_size;
        }
        size_t slen = 0;
        char *src = read_all_file(script_path, &slen);
        if (!src) {
            fprintf(stderr, "error: cannot read %s\n", script_path);
            bobc_doc_destroy(doc);
            return 1;
        }
        last_hash = bobc_fnv1a64(src, slen);
        bobc_doc_set_source(doc, src, slen);
        free(src);
        bobc_status_t st = bobc_doc_eval(doc, &eopts, NULL);
        if (st == BOBC_OK) { rev = 1; stale = false; last_err[0] = '\0'; }
        else {
            stale = true;
            const bobc_diag_t *dg = bobc_doc_diag_count(doc) ? bobc_doc_diag_at(doc, 0) : NULL;
            snprintf(last_err, sizeof(last_err), "%s", dg ? dg->message : bobc_status_str(st));
        }
    }

    signal(SIGPIPE, SIG_IGN);
    struct sigaction sa;
    memset(&sa, 0, sizeof(sa));
    sa.sa_handler = serve_sig_handler;
    sigemptyset(&sa.sa_mask);
    sa.sa_flags = 0; /* Explicitly omit SA_RESTART so accept() unblocks immediately on musl & glibc */
    sigaction(SIGINT, &sa, NULL);
    sigaction(SIGTERM, &sa, NULL);

    int sfd = socket(AF_INET, SOCK_STREAM, 0);
    if (sfd < 0) { fprintf(stderr, "error: socket() failed\n"); bobc_doc_destroy(doc); return 1; }
    int yes = 1;
    setsockopt(sfd, SOL_SOCKET, SO_REUSEADDR, &yes, sizeof(yes));

    struct sockaddr_in addr;
    memset(&addr, 0, sizeof(addr));
    addr.sin_family = AF_INET;
    addr.sin_port = htons((uint16_t)port);
    addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    if (bind(sfd, (struct sockaddr *)&addr, sizeof(addr)) != 0) {
        fprintf(stderr, "error: bind 127.0.0.1:%d failed (%s)\n", port, strerror(errno));
        close(sfd);
        bobc_doc_destroy(doc);
        return 1;
    }
    if (listen(sfd, 16) != 0) {
        fprintf(stderr, "error: listen() failed\n");
        close(sfd);
        bobc_doc_destroy(doc);
        return 1;
    }

    fprintf(stdout, "bobc serve listening on http://127.0.0.1:%d/ (watching %s)\n", port, script_path);
    fflush(stdout);

    while (!g_serve_stop) {
        int cfd = accept(sfd, NULL, NULL);
        if (cfd < 0) {
            if (errno == EINTR) continue;
            break;
        }
        struct timeval tv;
        tv.tv_sec = 5; tv.tv_usec = 0;
        setsockopt(cfd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
        setsockopt(cfd, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof(tv));
#ifdef TCP_NODELAY
        int nodelay = 1;
        setsockopt(cfd, IPPROTO_TCP, TCP_NODELAY, &nodelay, sizeof(nodelay));
#endif

        /* Read HTTP headers up to \r\n\r\n (max 16 KiB) */
        char req_hdr[16384];
        size_t h_read = 0;
        char *hdr_end = NULL;
        while (h_read + 1u < sizeof(req_hdr)) {
            ssize_t nr = read(cfd, req_hdr + h_read, sizeof(req_hdr) - 1u - h_read);
            if (nr < 0) {
                if (errno == EINTR) continue;
                break;
            }
            if (nr == 0) break;
            h_read += (size_t)nr;
            req_hdr[h_read] = '\0';
            hdr_end = strstr(req_hdr, "\r\n\r\n");
            if (hdr_end) break;
        }
        if (h_read == 0) { close(cfd); continue; }
        if (!hdr_end) {
            serve_send_str(cfd, false, 400, "Bad Request", "text/plain", "incomplete or oversized headers");
            close(cfd);
            continue;
        }

        char method[16] = "", target[512] = "";
        if (sscanf(req_hdr, "%15s %511s", method, target) != 2 || target[0] != '/') {
            serve_send_str(cfd, false, 400, "Bad Request", "text/plain", "bad request");
            close(cfd);
            continue;
        }

        char *query = strchr(target, '?');
        if (query) { *query = '\0'; query++; }

        bool is_head = (strcmp(method, "HEAD") == 0);
        bool is_eval_path = (strcmp(target, "/api/eval") == 0);
        bool is_verify_path = (strcmp(target, "/api/verify") == 0);
        bool is_get_head = ((strcmp(method, "GET") == 0 || is_head) && !is_eval_path);
        bool is_post_api = (strcmp(method, "POST") == 0 && (is_eval_path || is_verify_path));
        if (!is_get_head && !is_post_api) {
            serve_send_str(cfd, is_head, 405, "Method Not Allowed", "text/plain", "method not allowed");
            close(cfd);
            continue;
        }

        /* For POST endpoints, read exact Content-Length body up to 2 MiB */
        char *post_body = NULL;
        size_t post_len = 0;
        if (is_post_api) {
            const size_t max_body = 2u * 1024u * 1024u;
            size_t clen = 0;
            bool has_cl = false;
            for (char *p = req_hdr; p < hdr_end; ) {
                char *eol = strstr(p, "\r\n");
                if (!eol || eol > hdr_end) eol = hdr_end;
                if ((size_t)(eol - p) >= 15u) {
                    const char *cl_k = "content-length:";
                    bool match = true;
                    for (int k = 0; k < 15; ++k) {
                        if (tolower((unsigned char)p[k]) != cl_k[k]) { match = false; break; }
                    }
                    if (match) {
                        char *val = p + 15;
                        while (val < eol && (*val == ' ' || *val == '\t')) val++;
                        if (val >= eol || !isdigit((unsigned char)*val)) {
                            serve_send_str(cfd, false, 400, "Bad Request", "text/plain", "invalid content-length");
                            close(cfd);
                            goto serve_next_conn;
                        }
                        char *endp = NULL;
                        errno = 0;
                        unsigned long long parsed = strtoull(val, &endp, 10);
                        char *tail = endp;
                        while (tail && tail < eol && (*tail == ' ' || *tail == '\t')) tail++;
                        if (errno == ERANGE || parsed > (unsigned long long)max_body) {
                            serve_send_str(cfd, false, 413, "Payload Too Large", "text/plain", "payload too large");
                            close(cfd);
                            goto serve_next_conn;
                        }
                        if (!endp || tail != eol) {
                            serve_send_str(cfd, false, 400, "Bad Request", "text/plain", "invalid content-length");
                            close(cfd);
                            goto serve_next_conn;
                        }
                        clen = (size_t)parsed;
                        has_cl = true;
                        break;
                    }
                }
                p = (eol < hdr_end) ? (eol + 2) : hdr_end;
            }
            if (has_cl && clen > 0) {
                post_body = (char *)malloc(clen + 1u);
                if (!post_body) {
                    serve_send_str(cfd, false, 500, "Internal Server Error", "text/plain", "out of memory");
                    close(cfd);
                    continue;
                }
                size_t hdr_bytes = (size_t)((hdr_end + 4) - req_hdr);
                size_t already = (h_read > hdr_bytes) ? (h_read - hdr_bytes) : 0u;
                if (already > clen) already = clen;
                if (already > 0) memcpy(post_body, hdr_end + 4, already);
                post_len = already;
                while (post_len < clen) {
                    ssize_t nr = read(cfd, post_body + post_len, clen - post_len);
                    if (nr < 0) {
                        if (errno == EINTR) continue;
                        break;
                    }
                    if (nr == 0) break;
                    post_len += (size_t)nr;
                }
                if (post_len < clen) {
                    free(post_body);
                    serve_send_str(cfd, false, 400, "Bad Request", "application/json",
                                   "{\"ok\":false,\"error\":\"truncated request body\"}");
                    close(cfd);
                    continue;
                }
                post_body[post_len] = '\0';
            }
        }

        /* Hot-reload check using mtime + nsec + size + content hash (skip overwriting live POST) */
        if (!is_post_api) {
            struct stat st_buf;
            if (stat(script_path, &st_buf) == 0 &&
                (st_buf.st_mtime != last_mtime || serve_stat_nsec(&st_buf) != last_nsec || st_buf.st_size != last_size)) {
                last_mtime = st_buf.st_mtime;
                last_nsec = serve_stat_nsec(&st_buf);
                last_size = st_buf.st_size;
                size_t slen = 0;
                char *src = read_all_file(script_path, &slen);
                if (src) {
                    uint64_t h = bobc_fnv1a64(src, slen);
                    if (h != last_hash) {
                        last_hash = h;
                        bobc_doc_set_source(doc, src, slen);
                        bobc_status_t st = bobc_doc_eval(doc, &eopts, NULL);
                        if (st == BOBC_OK) { rev++; stale = false; last_err[0] = '\0'; }
                        else {
                            stale = true;
                            const bobc_diag_t *dg = bobc_doc_diag_count(doc) ? bobc_doc_diag_at(doc, 0) : NULL;
                            snprintf(last_err, sizeof(last_err), "%s", dg ? dg->message : bobc_status_str(st));
                        }
                    }
                    free(src);
                }
            }
        }

        const bobc_scene_t *sc = bobc_doc_scene(doc);

        if (strcmp(target, "/api/eval") == 0) {
            if (!post_body || post_len == 0) {
                serve_send_str(cfd, false, 400, "Bad Request", "application/json",
                               "{\"ok\":false,\"error\":\"empty script body\"}");
            } else {
                uint64_t h = bobc_fnv1a64(post_body, post_len);
                last_hash = h;
                bobc_doc_set_source(doc, post_body, post_len);
                bobc_status_t st = bobc_doc_eval(doc, &eopts, NULL);
                if (st == BOBC_OK) {
                    rev++; stale = false; last_err[0] = '\0';
                    sc = bobc_doc_scene(doc);
                    cli_mem_buf_t js = { NULL, 0, 0, false };
                    bobc_writer_t wr = { &js, mem_writer_fn, 0, 0 };
                    if (sc && bobc_scene_format_report(sc, true, false, false, &wr) == BOBC_OK && !js.oom && js.buf) {
                        serve_send_http(cfd, 200, "OK", "application/json", js.buf, js.len);
                    } else {
                        serve_send_str(cfd, false, 500, "Internal Server Error", "application/json",
                                       "{\"ok\":false,\"error\":\"format failed\"}");
                    }
                    free(js.buf);
                } else {
                    stale = true;
                    const bobc_diag_t *dg = bobc_doc_diag_count(doc) ? bobc_doc_diag_at(doc, 0) : NULL;
                    snprintf(last_err, sizeof(last_err), "%s", dg ? dg->message : bobc_status_str(st));
                    cli_mem_buf_t js = { NULL, 0, 0, false };
                    mem_puts(&js, "{\"ok\":false,\"error\":");
                    mem_json_str(&js, last_err);
                    mem_puts(&js, "}");
                    serve_send_http(cfd, 400, "Bad Request", "application/json",
                                    js.buf ? (const char *)js.buf : "{\"ok\":false}", js.buf ? js.len : 12);
                    free(js.buf);
                }
            }
        } else if (strcmp(target, "/api/verify") == 0) {
            if (post_body && post_len > 0) {
                bobc_doc_set_source(doc, post_body, post_len);
                bobc_status_t st = bobc_doc_eval(doc, &eopts, NULL);
                if (st != BOBC_OK) {
                    const bobc_diag_t *dg = bobc_doc_diag_count(doc) ? bobc_doc_diag_at(doc, 0) : NULL;
                    cli_mem_buf_t js = { NULL, 0, 0, false };
                    mem_puts(&js, "{\"ok\":false,\"error\":");
                    mem_json_str(&js, dg ? dg->message : bobc_status_str(st));
                    mem_puts(&js, "}");
                    serve_send_http(cfd, 400, "Bad Request", "application/json",
                                    js.buf ? (const char *)js.buf : "{\"ok\":false}", js.buf ? js.len : 12);
                    free(js.buf);
                    free(post_body);
                    close(cfd);
                    continue;
                }
                rev++; stale = false; last_err[0] = '\0';
                sc = bobc_doc_scene(doc);
            }
            if (!sc) {
                serve_send_str(cfd, is_head, 503, "Service Unavailable", "application/json",
                               "{\"ok\":false,\"error\":\"no valid scene\"}");
            } else {
                bool chk_overlap = !serve_query_has(query, "no_overlap=0");
                bool chk_visible = serve_query_has(query, "require_visible=1");
                bool all_wt = true;
                size_t overlaps = 0, occluded = 0;
                for (size_t i = 0; i < sc->part_count; ++i) {
                    if (!sc->parts[i].report.watertight) all_wt = false;
                }
                if (chk_overlap) {
                    for (size_t i = 0; i < sc->part_count; ++i) {
                        for (size_t j = i + 1; j < sc->part_count; ++j) {
                            if (sc->parts[i].mesh && sc->parts[j].mesh &&
                                bobc_query_clearance(sc->parts[i].mesh, sc->parts[j].mesh) < -1e-6) {
                                overlaps++;
                            }
                        }
                    }
                }
                bool vis_oom = false;
                if (chk_visible && sc->part_count > 0) {
                    static const bobc_view_preset_t vpresets[4] = {
                        BOBC_VIEW_ISO, BOBC_VIEW_FRONT, BOBC_VIEW_TOP, BOBC_VIEW_RIGHT
                    };
                    uint32_t *max_px = (uint32_t *)calloc(sc->part_count, sizeof(uint32_t));
                    bobc_part_visibility_t *vis = (bobc_part_visibility_t *)calloc(sc->part_count, sizeof(bobc_part_visibility_t));
                    if (!max_px || !vis) {
                        vis_oom = true;
                    } else {
                        for (int vi = 0; vi < 4; ++vi) {
                            if (bobc_scene_visibility(ctx, sc, vpresets[vi], 160u, 120u, vis) != BOBC_OK) {
                                vis_oom = true;
                                break;
                            }
                            for (size_t i = 0; i < sc->part_count; ++i) {
                                if (vis[i].pixels > max_px[i]) max_px[i] = vis[i].pixels;
                            }
                        }
                        if (!vis_oom) {
                            for (size_t i = 0; i < sc->part_count; ++i) {
                                if (max_px[i] == 0u) occluded++;
                            }
                        }
                    }
                    free(vis);
                    free(max_px);
                }
                bool ok = all_wt && (!chk_overlap || overlaps == 0u) && (!chk_visible || (!vis_oom && occluded == 0u));
                char buf[256];
                int nbuf = snprintf(buf, sizeof(buf),
                    "{\"ok\":%s,\"parts\":%zu,\"watertight\":%s,\"overlaps\":%zu,\"occluded\":%zu,\"eval_ms\":%.3f}",
                    ok ? "true" : "false", sc->part_count, all_wt ? "true" : "false",
                    overlaps, occluded, sc->eval_ms);
                serve_send_http_ex(cfd, is_head, ok ? 200 : 422, ok ? "OK" : "Unprocessable Entity",
                                   "application/json", buf, (size_t)(nbuf > 0 ? nbuf : 0));
            }
        } else if (strcmp(target, "/api/bom") == 0) {
            if (!sc) {
                serve_send_str(cfd, is_head, 503, "Service Unavailable", "application/json",
                               "{\"ok\":false,\"error\":\"no valid scene\"}");
            } else {
                bobc_unit_t u = sc->unit;
                if (serve_query_has(query, "unit=mm")) u = BOBC_UNIT_MM;
                else if (serve_query_has(query, "unit=cm")) u = BOBC_UNIT_CM;
                else if (serve_query_has(query, "unit=m")) u = BOBC_UNIT_M;
                else if (serve_query_has(query, "unit=um")) u = BOBC_UNIT_UM;
                else if (serve_query_has(query, "unit=in")) u = BOBC_UNIT_IN;
                else if (serve_query_has(query, "unit=ft")) u = BOBC_UNIT_FT;
                const char *uname = "m";
                double u2cm = unit_to_cm_info(u, &uname);
                double u2cm3 = u2cm * u2cm * u2cm;
                cli_mem_buf_t js = { NULL, 0, 0, false };
                char tmp[256];
                snprintf(tmp, sizeof(tmp), "{\"ok\":true,\"unit\":\"%s\",\"parts\":[", uname);
                mem_puts(&js, tmp);
                double total_mass_g = 0.0, total_vol = 0.0;
                for (size_t i = 0; i < sc->part_count; ++i) {
                    const bobc_scene_part_t *pt = &sc->parts[i];
                    const bobc_part_report_t *r = &pt->report;
                    double dens = pt->mesh ? bobc_material_density_g_cm3(&pt->mesh->mat) : 1.24;
                    double mg = r->volume * u2cm3 * dens;
                    total_mass_g += mg;
                    total_vol += r->volume;
                    if (i > 0) mem_puts(&js, ",");
                    mem_puts(&js, "{\"name\":");
                    mem_json_str(&js, pt->name);
                    snprintf(tmp, sizeof(tmp), ",\"tris\":%u,\"watertight\":%s,\"volume\":%.6f,\"area\":%.6f,\"density_g_cm3\":%.3f,\"mass_g\":%.3f}",
                             r->tris, r->watertight ? "true" : "false", r->volume, r->surface_area, dens, mg);
                    mem_puts(&js, tmp);
                }
                snprintf(tmp, sizeof(tmp), "],\"total_volume\":%.6f,\"total_mass_g\":%.3f}", total_vol, total_mass_g);
                mem_puts(&js, tmp);
                if (js.oom || !js.buf) serve_send_str(cfd, is_head, 500, "Internal Server Error", "text/plain", "out of memory");
                else serve_send_http_ex(cfd, is_head, 200, "OK", "application/json", js.buf, js.len);
                free(js.buf);
            }
        } else if (strcmp(target, "/") == 0 || strcmp(target, "/index.html") == 0) {
            serve_send_http_ex(cfd, is_head, 200, "OK", "text/html; charset=utf-8", SERVE_HTML_PAGE, sizeof(SERVE_HTML_PAGE) - 1);
        } else if (strcmp(target, "/api/state") == 0) {
            cli_mem_buf_t js = { NULL, 0, 0, false };
            char tmp[256];
            mem_puts(&js, "{\"ok\":true,\"file\":");
            mem_json_str(&js, script_path);
            snprintf(tmp, sizeof(tmp), ",\"revision\":%llu,\"stale\":%s,\"eval_ms\":%.3f,\"default_view\":\"%s\",\"default_mode\":\"%s\",\"error\":",
                     (unsigned long long)rev, stale ? "true" : "false", sc ? sc->eval_ms : 0.0,
                     serve_view_name(def_view), serve_mode_name(def_mode));
            mem_puts(&js, tmp);
            mem_json_str(&js, last_err);
            mem_puts(&js, ",\"parts\":[");
            double total_mass_g = 0.0;
            if (sc) {
                double u2cm = unit_to_cm_info(sc->unit, NULL);
                double u2cm3 = u2cm * u2cm * u2cm;
                for (size_t i = 0; i < sc->part_count; ++i) {
                    const bobc_scene_part_t *pt = &sc->parts[i];
                    const bobc_part_report_t *r = &pt->report;
                    double dens = pt->mesh ? bobc_material_density_g_cm3(&pt->mesh->mat) : 1.24;
                    double mg = r->volume * u2cm3 * dens;
                    total_mass_g += mg;
                    if (i > 0) mem_puts(&js, ",");
                    mem_puts(&js, "{\"name\":");
                    mem_json_str(&js, pt->name);
                    snprintf(tmp, sizeof(tmp), ",\"tris\":%u,\"watertight\":%s,\"volume\":%.6f,\"mass_g\":%.3f}",
                             r->tris, r->watertight ? "true" : "false", r->volume, mg);
                    mem_puts(&js, tmp);
                }
            }
            snprintf(tmp, sizeof(tmp), "],\"total_mass_g\":%.3f}", total_mass_g);
            mem_puts(&js, tmp);
            if (js.oom || !js.buf) serve_send_str(cfd, is_head, 500, "Internal Server Error", "text/plain", "out of memory");
            else serve_send_http_ex(cfd, is_head, 200, "OK", "application/json", js.buf, js.len);
            free(js.buf);
        } else if (strcmp(target, "/api/render.png") == 0) {
            if (!sc) {
                serve_send_str(cfd, is_head, 503, "Service Unavailable", "text/plain", "no valid scene");
            } else {
                bobc_render_opts_t ro = bobc_render_opts_default();
                ro.width = 640; ro.height = 420; ro.spp = 8;
                ro.view = def_view; ro.mode = def_mode;
                if (query) {
                    if (serve_query_has(query, "view=quad")) ro.view = BOBC_VIEW_QUAD;
                    else if (serve_query_has(query, "view=front")) ro.view = BOBC_VIEW_FRONT;
                    else if (serve_query_has(query, "view=top")) ro.view = BOBC_VIEW_TOP;
                    else if (serve_query_has(query, "view=right")) ro.view = BOBC_VIEW_RIGHT;
                    else if (serve_query_has(query, "view=iso")) ro.view = BOBC_VIEW_ISO;
                    if (serve_query_has(query, "mode=wire")) ro.mode = BOBC_RENDER_WIRE;
                    else if (serve_query_has(query, "mode=section")) ro.mode = BOBC_RENDER_SECTION;
                    else if (serve_query_has(query, "mode=pbr")) { ro.mode = BOBC_RENDER_PATHTRACE; ro.spp = 12; }
                    else if (serve_query_has(query, "mode=draft")) ro.mode = BOBC_RENDER_DRAFT;
                }
                cli_mem_buf_t png = { NULL, 0, 0, false };
                bobc_writer_t wr = { &png, mem_writer_fn, 0, 0 };
                if (bobc_scene_render_to_writer(ctx, sc, &ro, BOBC_FMT_PNG, NULL, &wr) == BOBC_OK && !png.oom && png.buf) {
                    serve_send_http_ex(cfd, is_head, 200, "OK", "image/png", png.buf, png.len);
                } else {
                    serve_send_str(cfd, is_head, 500, "Internal Server Error", "text/plain", "render failed");
                }
                free(png.buf);
            }
        } else if (strcmp(target, "/api/model.glb") == 0 ||
                   strcmp(target, "/api/model.stl") == 0 ||
                   strcmp(target, "/api/drawing.svg") == 0) {
            if (!sc) {
                serve_send_str(cfd, is_head, 503, "Service Unavailable", "text/plain", "no valid scene");
            } else {
                bobc_export_opts_t xo = bobc_export_opts_default();
                const char *ctype = "model/gltf-binary";
                if (strcmp(target, "/api/model.stl") == 0) { xo.format = BOBC_FMT_STL; ctype = "model/stl"; }
                else if (strcmp(target, "/api/drawing.svg") == 0) { xo.format = BOBC_FMT_SVG; xo.callouts = true; ctype = "image/svg+xml"; }
                else { xo.format = BOBC_FMT_GLB; }
                cli_mem_buf_t outb = { NULL, 0, 0, false };
                bobc_writer_t wr = { &outb, mem_writer_fn, 0, 0 };
                if (bobc_scene_export(ctx, sc, &xo, &wr) == BOBC_OK && !outb.oom && outb.buf) {
                    serve_send_http_ex(cfd, is_head, 200, "OK", ctype, outb.buf, outb.len);
                } else {
                    serve_send_str(cfd, is_head, 500, "Internal Server Error", "text/plain", "export failed");
                }
                free(outb.buf);
            }
        } else {
            serve_send_str(cfd, is_head, 404, "Not Found", "text/plain", "not found");
        }
        free(post_body);
        close(cfd);
    serve_next_conn:
        ;
    }

    close(sfd);
    bobc_doc_destroy(doc);
    return 0;
}
#endif

int main(int argc, char **argv) {
    if (argc < 2) { print_usage(); return 0; }
    const char *cmd = argv[1];

    if (strcmp(cmd, "version") == 0 || strcmp(cmd, "--version") == 0 || strcmp(cmd, "-V") == 0) {
        printf("bobc %s (ISO C23, SIMD: %s)\n", BOBC_VERSION_STRING, bobc_simd_name(bobc_detect_simd()));
        return 0;
    }
    if (strcmp(cmd, "doctor") == 0) {
        bool opt_json = false;
        for (int i = 2; i < argc; ++i) {
            if (strcmp(argv[i], "--json") == 0) opt_json = true;
        }
        const char *simd = bobc_simd_name(bobc_detect_simd());
#if defined(BOBC_STATIC_MUSL)
        const char *libc_mode = "static-musl-slab";
#else
        const char *libc_mode = "dynamic-glibc";
#endif
        if (opt_json) {
            printf("{\"ok\":true,\"version\":\"%s\",\"abi\":\"%d.%d\",\"simd\":\"%s\",\"build\":\"%s\",\"ptr_bits\":%u,\"mcp_tools\":12,\"batch_ndjson\":true,\"http_rest_api\":true,\"export_formats\":15,\"zero_node\":true}\n",
                   BOBC_VERSION_STRING, BOBC_ABI_MAJOR, BOBC_ABI_MINOR, simd, libc_mode, (unsigned)(sizeof(void *) * 8u));
        } else {
            printf("bobc %s | ABI v%d.%d | SIMD: %s | Build: %s (%u-bit) | MCP: 12 tools | Batch NDJSON + HTTP REST API | Codecs: 15+ | Zero Node.js: yes\n",
                   BOBC_VERSION_STRING, BOBC_ABI_MAJOR, BOBC_ABI_MINOR, simd, libc_mode, (unsigned)(sizeof(void *) * 8u));
        }
        return 0;
    }
    if (strcmp(cmd, "help") == 0 || strcmp(cmd, "--help") == 0 || strcmp(cmd, "-h") == 0) {
        print_usage();
        return 0;
    }
    if (strcmp(cmd, "spec") == 0) {
        if (argc >= 3 && strcmp(argv[2], "--gbnf") == 0) {
            printf("%s", bobc_gbnf_grammar());
            return 0;
        }
        if (argc >= 3 && strcmp(argv[2], "all") == 0) {
            printf("%s\n%s\n%s\n%s\n%s\n%s\n%s",
                   bobc_spec_text(NULL), bobc_spec_text("materials"),
                   bobc_spec_text("scene"), bobc_spec_text("anim"),
                   bobc_spec_text("sculta"), bobc_spec_text("agent"),
                   bobc_spec_text("cli"));
            return 0;
        }
        printf("%s", bobc_spec_text(argc >= 3 ? argv[2] : NULL));
        return 0;
    }
    if (strcmp(cmd, "mcp") == 0 || strcmp(cmd, "batch") == 0) {
        const char *root_dir = NULL;
        size_t max_mem_mb = 0u;
        for (int i = 2; i < argc; ++i) {
            if (strcmp(argv[i], "--root") == 0 && i + 1 < argc) root_dir = argv[++i];
            else if (strcmp(argv[i], "--max-mem") == 0 && i + 1 < argc) {
                long mb = atol(argv[++i]);
                if (mb > 0) max_mem_mb = (size_t)mb;
            }
        }
        if (strcmp(cmd, "batch") == 0) return bobc_batch_run_stdio_opts(root_dir, max_mem_mb);
        return bobc_mcp_run_stdio_opts(root_dir, max_mem_mb);
    }

    bobc_budget_t budget = bobc_budget_default();
    for (int i = 2; i < argc; ++i) {
        if (strcmp(argv[i], "--max-mem") == 0 && i + 1 < argc) {
            long mb = atol(argv[++i]);
            if (mb > 0) {
                size_t bytes = (size_t)mb * 1024u * 1024u;
                budget.max_memory_bytes = bytes;
                if (budget.max_cache_bytes > bytes / 4u) budget.max_cache_bytes = bytes / 4u;
            }
        }
    }
    bobc_ctx_t *ctx = bobc_ctx_create(NULL, &budget);
    if (!ctx) { fprintf(stderr, "error: out of memory\n"); return 1; }
    bobc_asset_loader_t al = { NULL, fs_asset_load, fs_asset_release };
    bobc_ctx_set_asset_loader(ctx, &al);

    /* ---- inspect <file> ---- */
    if (strcmp(cmd, "inspect") == 0) {
        bool json = false;
        const char *path = NULL;
        for (int i = 2; i < argc; ++i) {
            if (strcmp(argv[i], "--json") == 0) json = true;
            else if (strcmp(argv[i], "--max-mem") == 0 && i + 1 < argc) { ++i; }
            else path = argv[i];
        }
        if (!path) { fprintf(stderr, "usage: bobc inspect [--json] FILE\n"); bobc_ctx_destroy(ctx); return 1; }
        size_t len = 0;
        char *bytes = read_all_file(path, &len);
        if (!bytes) { fprintf(stderr, "error: cannot read %s\n", path); bobc_ctx_destroy(ctx); return 1; }
        bobc_part_report_t rep;
        bobc_status_t st = bobc_inspect_bytes(ctx, (const uint8_t *)bytes, len, detect_format_ext(path), &rep);
        free(bytes);
        if (st != BOBC_OK) {
            if (json) printf("{\"ok\":false,\"error\":\"%s\"}\n", bobc_status_str(st));
            else fprintf(stderr, "error: %s\n", bobc_status_str(st));
            bobc_ctx_destroy(ctx);
            return 1;
        }
        if (json) {
            printf("{\"ok\":true,\"verts\":%u,\"tris\":%u,\"watertight\":%s,\"components\":%u,\"genus\":%d,\"volume\":%.6f,\"bbox_min\":[%.4f,%.4f,%.4f],\"bbox_max\":[%.4f,%.4f,%.4f]}\n",
                   rep.verts, rep.tris, rep.watertight ? "true" : "false", rep.components, rep.genus, rep.volume,
                   rep.bbox_min[0], rep.bbox_min[1], rep.bbox_min[2], rep.bbox_max[0], rep.bbox_max[1], rep.bbox_max[2]);
        } else {
            printf("- %s: V=%u F=%u WT=%s comp=%u g=%d vol=%.4f bbox=[%.4g,%.4g,%.4g]..[%.4g,%.4g,%.4g]\n",
                   path, rep.verts, rep.tris, rep.watertight ? "ok" : "NO", rep.components, rep.genus, rep.volume,
                   rep.bbox_min[0], rep.bbox_min[1], rep.bbox_min[2], rep.bbox_max[0], rep.bbox_max[1], rep.bbox_max[2]);
        }
        bobc_ctx_destroy(ctx);
        return 0;
    }

    /* ---- convert IN [-o OUT1[,OUT2...]] [OUT...] [--repair] [--scale S] [--center] [--json] ---- */
    if (strcmp(cmd, "convert") == 0) {
        const char *in_path = NULL;
        const char *out_specs[32];
        const char *opt_lod = NULL;
        int n_specs = 0;
        bool opt_repair = false, opt_center = false, opt_json = false;
        double opt_scale = 1.0;
        for (int i = 2; i < argc; ++i) {
            if (strcmp(argv[i], "--repair") == 0) opt_repair = true;
            else if (strcmp(argv[i], "--center") == 0) opt_center = true;
            else if (strcmp(argv[i], "--json") == 0) opt_json = true;
            else if (strcmp(argv[i], "--scale") == 0 && i + 1 < argc) opt_scale = atof(argv[++i]);
            else if (strcmp(argv[i], "--lod") == 0 && i + 1 < argc) opt_lod = argv[++i];
            else if (strcmp(argv[i], "--max-mem") == 0 && i + 1 < argc) { ++i; }
            else if ((strcmp(argv[i], "-o") == 0 || strcmp(argv[i], "--out") == 0) && i + 1 < argc) {
                if (n_specs < 32) out_specs[n_specs++] = argv[++i];
            } else if (argv[i][0] != '-') {
                if (!in_path) in_path = argv[i];
                else if (n_specs < 32) out_specs[n_specs++] = argv[i];
            }
        }
        if (!in_path || n_specs == 0) {
            fprintf(stderr, "usage: bobc convert IN [-o OUT1[,OUT2...]] [OUT...] [--repair] [--scale S] [--center] [--lod 0.5,0.25] [--json]\n");
            bobc_ctx_destroy(ctx);
            return 1;
        }
        size_t len = 0;
        char *bytes = read_all_file(in_path, &len);
        if (!bytes) {
            if (opt_json) printf("{\"ok\":false,\"error\":\"cannot read input\"}\n");
            else fprintf(stderr, "error: cannot read %s\n", in_path);
            bobc_ctx_destroy(ctx);
            return 1;
        }
        bobc_mesh_t *m = NULL;
        bobc_status_t st = bobc_import_mesh_bytes(ctx, (const uint8_t *)bytes, len, detect_format_ext(in_path), &m);
        free(bytes);
        if (st != BOBC_OK || !m) {
            if (opt_json) printf("{\"ok\":false,\"error\":\"failed to import input\"}\n");
            else fprintf(stderr, "error: failed to import %s\n", in_path);
            bobc_ctx_destroy(ctx);
            return 1;
        }
        bobc_closed_result_t cr_before = bobc_kernel_check_closed(ctx, m->i0, m->i1, m->i2, m->tri_count, m->vert_count);
        if (opt_scale > 1e-12 && fabs(opt_scale - 1.0) > 1e-12) {
            bobc_mesh_t *sm = bobc_op_scale(ctx, m, opt_scale, opt_scale, opt_scale);
            if (sm) { bobc_mesh_release(m); m = sm; }
        }
        if (opt_center) {
            bobc_mesh_update_bbox(m);
            double cx = 0.5 * (m->bbox_min[0] + m->bbox_max[0]);
            double cy = 0.5 * (m->bbox_min[1] + m->bbox_max[1]);
            double cz = m->bbox_min[2]; /* ground on Z=0, centered in XY */
            bobc_mesh_t *cm = bobc_op_move(ctx, m, -cx, -cy, -cz);
            if (cm) { bobc_mesh_release(m); m = cm; }
        }
        if (opt_repair) {
            bobc_mesh_t *rm = bobc_op_repair(ctx, m, 1e-7);
            if (rm) { bobc_mesh_release(m); m = rm; }
        }
        bobc_scene_t *sc = bobc_scene_new(ctx, 1);
        bobc_scene_set_part(sc, "converted", m, 0.0);
        bobc_mesh_release(m);

        bobc_part_report_t rep;
        bobc_scene_part_report(sc, 0, &rep);

        int rc = 0;
        char written_list[64][512];
        int n_written = 0;
        for (int si = 0; si < n_specs; ++si) {
            const char *p = out_specs[si];
            while (p && *p) {
                const char *comma = strchr(p, ',');
                size_t slen = comma ? (size_t)(comma - p) : strlen(p);
                if (slen > 0 && slen < 512) {
                    char target[512];
                    memcpy(target, p, slen);
                    target[slen] = '\0';
                    export_cb_ctx_t ec = { ctx, sc, bobc_export_opts_default(), bobc_render_opts_default(), BOBC_FMT_PNG };
                    ec.eopts.format = detect_format_ext(target);
                    if (write_via_temp(target, export_mesh_cb, &ec) != BOBC_OK) {
                        if (!opt_json) fprintf(stderr, "error: failed to write %s\n", target);
                        rc = 1;
                    } else {
                        if (n_written < 64) memcpy(written_list[n_written++], target, slen + 1u);
                        if (opt_lod && export_lod_chain(ctx, sc, &ec.eopts, target, opt_lod, NULL, 0, NULL) != 0) rc = 1;
                    }
                }
                p = comma ? (comma + 1) : NULL;
            }
        }
        if (opt_json) {
            printf("{\"ok\":%s,\"repaired\":%s,\"watertight_before\":%s,\"watertight\":%s,\"verts\":%u,\"tris\":%u,\"genus\":%d,\"volume\":%.6f,\"outputs\":[",
                   rc == 0 ? "true" : "false", opt_repair ? "true" : "false",
                   cr_before.closed ? "true" : "false", rep.watertight ? "true" : "false",
                   rep.verts, rep.tris, rep.genus, rep.volume);
            for (int wi = 0; wi < n_written; ++wi) {
                if (wi > 0) putchar(',');
                print_json_escaped(written_list[wi]);
            }
            printf("]}\n");
        } else if (rc == 0) {
            printf("converted %s -> %d file(s): V=%u F=%u WT=%s g=%d vol=%.4f\n",
                   in_path, n_written, rep.verts, rep.tris, rep.watertight ? "ok" : "NO", rep.genus, rep.volume);
        }
        bobc_scene_destroy(sc);
        bobc_ctx_destroy(ctx);
        return rc;
    }

    /* ---- audit [--json] [--fix] [--out FILE] [--lod R1,R2] [--max-tris N] [--max-parts N] [--ground-tol M] [file|-] ---- */
    if (strcmp(cmd, "audit") == 0) {
        bool opt_json = false;
        bool opt_fix = false;
        uint64_t max_tris = 50000u;
        uint32_t max_parts = 64u;
        double ground_tol = 0.006;
        const char *out_path = NULL;
        const char *lod_spec = NULL;
        const char *script = "-";
        for (int i = 2; i < argc; ++i) {
            if (strcmp(argv[i], "--json") == 0) opt_json = true;
            else if (strcmp(argv[i], "--fix") == 0) opt_fix = true;
            else if ((strcmp(argv[i], "--out") == 0 || strcmp(argv[i], "-o") == 0) && i + 1 < argc) out_path = argv[++i];
            else if (strcmp(argv[i], "--lod") == 0 && i + 1 < argc) lod_spec = argv[++i];
            else if (strcmp(argv[i], "--max-tris") == 0 && i + 1 < argc) max_tris = (uint64_t)strtoull(argv[++i], NULL, 10);
            else if (strcmp(argv[i], "--max-parts") == 0 && i + 1 < argc) max_parts = (uint32_t)atoi(argv[++i]);
            else if (strcmp(argv[i], "--ground-tol") == 0 && i + 1 < argc) ground_tol = atof(argv[++i]);
            else if (argv[i][0] != '-' || argv[i][1] == '\0') script = argv[i];
        }
        size_t slen = 0;
        char *src = read_all_file(script, &slen);
        if (!src) { fprintf(stderr, "error: cannot read %s\n", script); bobc_ctx_destroy(ctx); return 1; }
        bobc_doc_t *doc = bobc_doc_create(ctx);
        bobc_doc_set_source(doc, src, slen); free(src);
        bobc_eval_opts_t eo = bobc_eval_opts_default();
        if (bobc_doc_eval(doc, &eo, NULL) != BOBC_OK || !bobc_doc_scene(doc)) {
            if (opt_json) printf("{\"ok\":false,\"passed\":false,\"score\":0,\"error\":\"eval failed\"}\n");
            else fprintf(stderr, "AUDIT FAIL: eval failed\n");
            bobc_doc_destroy(doc); bobc_ctx_destroy(ctx); return 2;
        }
        bobc_scene_t *sc = (bobc_scene_t *)bobc_doc_scene(doc);
        uint32_t repaired_parts = 0u;
        double ground_shift_z = 0.0;
        bool did_fix = false;
        if (opt_fix) {
            did_fix = bobc_scene_autofix(ctx, sc, ground_tol, &repaired_parts, &ground_shift_z);
        }
        uint64_t total_tris = 0u;
        uint32_t mesh_parts = 0u, anchor_parts = 0u, open_parts = 0u, dangling_parents = 0u, dangling_anims = 0u;
        uint32_t smooth_parts = 0u, clearcoat_parts = 0u, normal_parts = 0u, orm_parts = 0u;
        double min_z = 1e30, max_z = -1e30;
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
            if (m->mat.color[3] > 0.01f) {
                if (pt->report.bbox_min[2] < min_z) min_z = pt->report.bbox_min[2];
                if (pt->report.bbox_max[2] > max_z) max_z = pt->report.bbox_max[2];
            }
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
        score -= (int)(open_parts * 20u);
        score -= (int)(dangling_parents * 15u);
        score -= (int)(dangling_anims * 15u);
        if (!ground_ok) score -= 12;
        if (!budget_ok) score -= 10;
        if (score < 0) score = 0;
        bool passed = (mesh_parts > 0u && open_parts == 0u && dangling_parents == 0u && dangling_anims == 0u && ground_ok && budget_ok);

        bool exported_ok = true;
        if (out_path && out_path[0]) {
            bobc_export_opts_t xopts = bobc_export_opts_default();
            xopts.scene_all = true;
            xopts.format = detect_format_ext(out_path);
            export_cb_ctx_t ec = { ctx, sc, xopts, bobc_render_opts_default(), BOBC_FMT_PNG };
            if (write_via_temp(out_path, export_mesh_cb, &ec) != BOBC_OK) {
                exported_ok = false;
            } else if (lod_spec && lod_spec[0]) {
                lod_info_t lods[8];
                int lod_n = 0;
                if (export_lod_chain(ctx, sc, &xopts, out_path, lod_spec, lods, 8, &lod_n) != 0) {
                    exported_ok = false;
                }
            }
        }

        if (opt_json) {
            printf("{\"ok\":%s,\"passed\":%s,\"score\":%d,\"mesh_parts\":%u,\"anchors\":%u,\"total_tris\":%llu,"
                   "\"watertight_all\":%s,\"open_parts\":%u,\"ground_z\":%.5f,\"ground_ok\":%s,"
                   "\"dangling_parents\":%u,\"anim_tracks\":%zu,\"dangling_anims\":%u,"
                   "\"smooth_parts\":%u,\"clearcoat_parts\":%u,\"normal_map_parts\":%u,\"orm_parts\":%u,"
                   "\"budget_ok\":%s,\"fixed\":%s,\"repaired_parts\":%u,\"ground_shift_z\":%.5f}\n",
                   exported_ok ? "true" : "false",
                   passed ? "true" : "false", score, mesh_parts, anchor_parts, (unsigned long long)total_tris,
                   open_parts == 0u ? "true" : "false", open_parts, (mesh_parts ? min_z : 0.0), ground_ok ? "true" : "false",
                   dangling_parents, sc->anim_track_count, dangling_anims,
                   smooth_parts, clearcoat_parts, normal_parts, orm_parts,
                   budget_ok ? "true" : "false", did_fix ? "true" : "false", repaired_parts, ground_shift_z);
        } else {
            printf("AUDIT %s | score=%d/100 | parts=%u(+%u anchors) tris=%llu | WT=%s | ground_z=%.4fm(%s) | anim_tracks=%zu | smooth=%u clearcoat=%u normMap=%u orm=%u",
                   passed ? "PASS" : "FAIL", score, mesh_parts, anchor_parts, (unsigned long long)total_tris,
                   open_parts == 0u ? "ok" : "OPEN", (mesh_parts ? min_z : 0.0), ground_ok ? "ok" : "OFF",
                   sc->anim_track_count, smooth_parts, clearcoat_parts, normal_parts, orm_parts);
            if (opt_fix) {
                printf(" | fix(repaired=%u, shift_z=%.4fm)", repaired_parts, ground_shift_z);
            }
            if (out_path && out_path[0]) {
                printf(" | out=%s(%s)", out_path, exported_ok ? "ok" : "ERR");
            }
            printf("\n");
        }
        bobc_doc_destroy(doc);
        bobc_ctx_destroy(ctx);
        return (passed && exported_ok) ? 0 : 2;
    }

    /* ---- verify [--min-wall W] [--max-size XxYxZ] [--no-overlap] [--require-visible] [--max-overhang PCT] [--min-vol V] [--max-vol V] [--json] [file|-] ---- */
    if (strcmp(cmd, "verify") == 0) {
        bool opt_json = false, no_overlap = false, req_wt = true, req_vis = false;
        double min_wall = 0.0, max_oh = -1.0, min_vol = -1.0, max_vol = -1.0;
        double max_dims[3] = { -1.0, -1.0, -1.0 };
        const char *sets[32]; int n_sets = 0;
        const char *script = "-";
        for (int i = 2; i < argc; ++i) {
            if (strcmp(argv[i], "--json") == 0) opt_json = true;
            else if (strcmp(argv[i], "--no-overlap") == 0) no_overlap = true;
            else if (strcmp(argv[i], "--require-visible") == 0) req_vis = true;
            else if (strcmp(argv[i], "--no-watertight") == 0) req_wt = false;
            else if (strcmp(argv[i], "--min-wall") == 0 && i + 1 < argc) min_wall = atof(argv[++i]);
            else if (strcmp(argv[i], "--max-overhang") == 0 && i + 1 < argc) max_oh = atof(argv[++i]);
            else if (strcmp(argv[i], "--min-vol") == 0 && i + 1 < argc) min_vol = atof(argv[++i]);
            else if (strcmp(argv[i], "--max-vol") == 0 && i + 1 < argc) max_vol = atof(argv[++i]);
            else if (strcmp(argv[i], "--max-size") == 0 && i + 1 < argc) {
                sscanf(argv[++i], "%lfx%lfx%lf", &max_dims[0], &max_dims[1], &max_dims[2]);
            } else if (strcmp(argv[i], "--set") == 0 && i + 1 < argc) {
                if (n_sets < 32) sets[n_sets++] = argv[++i];
            } else if (argv[i][0] != '-' || argv[i][1] == '\0') script = argv[i];
        }
        size_t slen = 0;
        char *src = read_all_file(script, &slen);
        if (!src) { fprintf(stderr, "error: cannot read %s\n", script); bobc_ctx_destroy(ctx); return 1; }
        bobc_doc_t *doc = bobc_doc_create(ctx);
        bobc_doc_set_source(doc, src, slen); free(src);
        for (int k = 0; k < n_sets; ++k) apply_set_string(doc, sets[k]);
        bobc_eval_opts_t eo = bobc_eval_opts_default(); eo.critique = true;
        if (bobc_doc_eval(doc, &eo, NULL) != BOBC_OK || !bobc_doc_scene(doc)) {
            if (opt_json) printf("{\"ok\":false,\"passed\":false,\"error\":\"eval failed\"}\n");
            else fprintf(stderr, "FAIL: eval failed\n");
            bobc_doc_destroy(doc); bobc_ctx_destroy(ctx); return 1;
        }
        const bobc_scene_t *sc = bobc_doc_scene(doc);
        if (sc->part_count == 0) {
            if (opt_json) printf("{\"ok\":false,\"passed\":false,\"error\":\"no parts emitted\"}\n");
            else fprintf(stderr, "FAIL: no parts emitted\n");
            bobc_doc_destroy(doc); bobc_ctx_destroy(ctx); return 1;
        }
        bool passed = true;
        int fails = 0;
        double tot_vol = 0.0;
        if (opt_json) printf("{\"ok\":true,\"checks\":[");
        bool first = true;
        for (size_t i = 0; i < sc->part_count; ++i) {
            const bobc_scene_part_t *pt = &sc->parts[i];
            const bobc_part_report_t *r = &pt->report;
            tot_vol += r->volume;
            if (req_wt) {
                bool ok = r->watertight;
                if (!ok) { passed = false; fails++; }
                if (opt_json) { if (!first) putchar(','); first = false; printf("{\"check\":\"watertight\",\"part\":"); print_json_escaped(pt->name); printf(",\"passed\":%s}", ok ? "true" : "false"); }
                else if (!ok) fprintf(stderr, "FAIL [watertight] %s: not watertight\n", pt->name);
            }
            if (min_wall > 0.0 && r->tris > 0) {
                bool ok = r->min_wall_thickness + 1e-6 >= min_wall;
                if (!ok) { passed = false; fails++; }
                if (opt_json) { if (!first) putchar(','); first = false; printf("{\"check\":\"min_wall\",\"part\":"); print_json_escaped(pt->name); printf(",\"actual\":%.4f,\"required\":%.4f,\"passed\":%s}", r->min_wall_thickness, min_wall, ok ? "true" : "false"); }
                else if (!ok) fprintf(stderr, "FAIL [min_wall] %s: %.4f < %.4f\n", pt->name, r->min_wall_thickness, min_wall);
            }
            if (max_dims[0] > 0.0 && max_dims[1] > 0.0 && max_dims[2] > 0.0) {
                double sx = r->bbox_max[0] - r->bbox_min[0], sy = r->bbox_max[1] - r->bbox_min[1], sz = r->bbox_max[2] - r->bbox_min[2];
                bool ok = (sx <= max_dims[0] + 1e-6 && sy <= max_dims[1] + 1e-6 && sz <= max_dims[2] + 1e-6);
                if (!ok) { passed = false; fails++; }
                if (opt_json) { if (!first) putchar(','); first = false; printf("{\"check\":\"max_size\",\"part\":"); print_json_escaped(pt->name); printf(",\"actual\":[%.4f,%.4f,%.4f],\"passed\":%s}", sx, sy, sz, ok ? "true" : "false"); }
                else if (!ok) fprintf(stderr, "FAIL [max_size] %s: %.3fx%.3fx%.3f > %.3fx%.3fx%.3f\n", pt->name, sx, sy, sz, max_dims[0], max_dims[1], max_dims[2]);
            }
            if (max_oh >= 0.0 && pt->mesh) {
                double oh = bobc_query_overhang_ratio(pt->mesh, 45.0) * 100.0;
                bool ok = oh <= max_oh + 1e-6;
                if (!ok) { passed = false; fails++; }
                if (opt_json) { if (!first) putchar(','); first = false; printf("{\"check\":\"overhang_pct\",\"part\":"); print_json_escaped(pt->name); printf(",\"actual\":%.2f,\"limit\":%.2f,\"passed\":%s}", oh, max_oh, ok ? "true" : "false"); }
                else if (!ok) fprintf(stderr, "FAIL [overhang] %s: %.1f%% > %.1f%%\n", pt->name, oh, max_oh);
            }
        }
        if (min_vol >= 0.0 || max_vol >= 0.0) {
            bool ok = (min_vol < 0.0 || tot_vol >= min_vol) && (max_vol < 0.0 || tot_vol <= max_vol);
            if (!ok) { passed = false; fails++; }
            if (opt_json) { if (!first) putchar(','); first = false; printf("{\"check\":\"volume\",\"actual\":%.6f,\"passed\":%s}", tot_vol, ok ? "true" : "false"); }
            else if (!ok) fprintf(stderr, "FAIL [volume] %.6f outside bounds\n", tot_vol);
        }
        if (no_overlap && sc->part_count >= 2) {
            for (size_t i = 0; i < sc->part_count; ++i) {
                for (size_t j = i + 1; j < sc->part_count; ++j) {
                    if (!sc->parts[i].mesh || !sc->parts[j].mesh) continue;
                    double clr = bobc_query_clearance(sc->parts[i].mesh, sc->parts[j].mesh);
                    bool ok = clr >= -1e-6;
                    if (!ok) { passed = false; fails++; }
                    if (opt_json) { if (!first) putchar(','); first = false; printf("{\"check\":\"no_overlap\",\"a\":"); print_json_escaped(sc->parts[i].name); printf(",\"b\":"); print_json_escaped(sc->parts[j].name); printf(",\"clearance\":%.6f,\"passed\":%s}", clr, ok ? "true" : "false"); }
                    else if (!ok) fprintf(stderr, "FAIL [overlap] %s & %s overlap by %.4f\n", sc->parts[i].name, sc->parts[j].name, -clr);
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
                    if (!ok) { passed = false; fails++; }
                    double pct = 100.0 * (double)max_px[i] / total_px;
                    if (opt_json) {
                        if (!first) putchar(','); first = false;
                        printf("{\"check\":\"visible\",\"part\":"); print_json_escaped(sc->parts[i].name);
                        printf(",\"max_visible_pct\":%.2f,\"passed\":%s}", pct, ok ? "true" : "false");
                    } else if (!ok) {
                        fprintf(stderr, "FAIL [visible] %s: 0%% visible across iso/front/top/right views\n", sc->parts[i].name);
                    }
                }
            } else {
                passed = false; fails++;
                if (opt_json) {
                    if (!first) putchar(','); first = false;
                    printf("{\"check\":\"visible\",\"passed\":false,\"error\":\"oom\"}");
                } else {
                    fprintf(stderr, "FAIL [visible]: out of memory\n");
                }
            }
            if (max_px) bobc_free(ctx, max_px, sc->part_count * sizeof(uint32_t));
            if (vis) bobc_free(ctx, vis, sc->part_count * sizeof(bobc_part_visibility_t));
        }
        if (opt_json) printf("],\"passed\":%s,\"failures\":%d,\"total_volume\":%.6f}\n", passed ? "true" : "false", fails, tot_vol);
        else printf("%s (%zu parts, total_vol=%.4f, failures=%d)\n", passed ? "PASS" : "FAIL", sc->part_count, tot_vol, fails);
        bobc_doc_destroy(doc);
        bobc_ctx_destroy(ctx);
        return passed ? 0 : 1;
    }

    /* ---- diff [--json] OLD.pipe NEW.pipe ---- */
    if (strcmp(cmd, "diff") == 0) {
        bool opt_json = false;
        const char *paths[2] = { NULL, NULL }; int np = 0;
        for (int i = 2; i < argc; ++i) {
            if (strcmp(argv[i], "--json") == 0) opt_json = true;
            else if (np < 2) paths[np++] = argv[i];
        }
        if (np < 2) { fprintf(stderr, "usage: bobc diff [--json] OLD.pipe NEW.pipe\n"); bobc_ctx_destroy(ctx); return 1; }
        size_t l1 = 0, l2 = 0;
        char *s1 = read_all_file(paths[0], &l1), *s2 = read_all_file(paths[1], &l2);
        if (!s1 || !s2) { free(s1); free(s2); fprintf(stderr, "error: cannot read input files\n"); bobc_ctx_destroy(ctx); return 1; }
        bobc_doc_t *d1 = bobc_doc_create(ctx), *d2 = bobc_doc_create(ctx);
        bobc_doc_set_source(d1, s1, l1); bobc_doc_set_source(d2, s2, l2);
        free(s1); free(s2);
        if (bobc_doc_eval(d1, NULL, NULL) != BOBC_OK || bobc_doc_eval(d2, NULL, NULL) != BOBC_OK) {
            fprintf(stderr, "error: failed to evaluate one of the scripts\n");
            bobc_doc_destroy(d1); bobc_doc_destroy(d2); bobc_ctx_destroy(ctx); return 1;
        }
        const bobc_scene_t *sc1 = bobc_doc_scene(d1), *sc2 = bobc_doc_scene(d2);
        double v1 = 0, v2 = 0; uint32_t f1 = 0, f2 = 0;
        for (size_t i = 0; i < sc1->part_count; ++i) { v1 += sc1->parts[i].report.volume; f1 += sc1->parts[i].report.tris; }
        for (size_t i = 0; i < sc2->part_count; ++i) { v2 += sc2->parts[i].report.volume; f2 += sc2->parts[i].report.tris; }
        if (opt_json) {
            printf("{\"ok\":true,\"old_volume\":%.6f,\"new_volume\":%.6f,\"delta_volume\":%.6f,\"old_tris\":%u,\"new_tris\":%u,\"delta_tris\":%d,\"old_parts\":%zu,\"new_parts\":%zu,\"parts\":[",
                   v1, v2, v2 - v1, f1, f2, (int)f2 - (int)f1, sc1->part_count, sc2->part_count);
            bool first = true;
            for (size_t i = 0; i < sc2->part_count; ++i) {
                const bobc_scene_part_t *p2 = &sc2->parts[i];
                const bobc_scene_part_t *p1 = NULL;
                for (size_t j = 0; j < sc1->part_count; ++j) if (strcmp(sc1->parts[j].name, p2->name) == 0) p1 = &sc1->parts[j];
                if (!first) putchar(','); first = false;
                if (!p1) {
                    printf("{\"name\":"); print_json_escaped(p2->name);
                    printf(",\"status\":\"added\",\"volume\":%.6f,\"tris\":%u,\"watertight\":%s}", p2->report.volume, p2->report.tris, p2->report.watertight ? "true" : "false");
                } else {
                    double dv = p2->report.volume - p1->report.volume;
                    int dt = (int)p2->report.tris - (int)p1->report.tris;
                    const char *st_s = (fabs(dv) < 1e-9 && dt == 0 && p2->report.watertight == p1->report.watertight) ? "unchanged" : "modified";
                    printf("{\"name\":"); print_json_escaped(p2->name);
                    printf(",\"status\":\"%s\",\"delta_volume\":%.6f,\"delta_tris\":%d,\"watertight\":%s}", st_s, dv, dt, p2->report.watertight ? "true" : "false");
                }
            }
            for (size_t j = 0; j < sc1->part_count; ++j) {
                bool found = false;
                for (size_t i = 0; i < sc2->part_count; ++i) if (strcmp(sc2->parts[i].name, sc1->parts[j].name) == 0) found = true;
                if (!found) {
                    if (!first) putchar(','); first = false;
                    printf("{\"name\":"); print_json_escaped(sc1->parts[j].name);
                    printf(",\"status\":\"removed\",\"volume\":%.6f}", sc1->parts[j].report.volume);
                }
            }
            printf("]}\n");
        } else {
            printf("diff: vol %.4f -> %.4f (%+.4f), tris %u -> %u (%+d), parts %zu -> %zu\n",
                   v1, v2, v2 - v1, f1, f2, (int)f2 - (int)f1, sc1->part_count, sc2->part_count);
        }
        bobc_doc_destroy(d1); bobc_doc_destroy(d2); bobc_ctx_destroy(ctx);
        return 0;
    }

    /* ---- sweep --param NAME --range MIN:MAX[:STEPS] [--target-vol V] [--part NAME] [--json] [file|-] ---- */
    if (strcmp(cmd, "sweep") == 0) {
        bool opt_json = false, has_target = false;
        const char *param = NULL, *part_filter = NULL, *script = "-";
        double rmin = 0.0, rmax = 1.0, target_vol = 0.0;
        int steps = 5;
        for (int i = 2; i < argc; ++i) {
            if (strcmp(argv[i], "--json") == 0) opt_json = true;
            else if (strcmp(argv[i], "--param") == 0 && i + 1 < argc) param = argv[++i];
            else if (strcmp(argv[i], "--part") == 0 && i + 1 < argc) part_filter = argv[++i];
            else if (strcmp(argv[i], "--target-vol") == 0 && i + 1 < argc) { target_vol = atof(argv[++i]); has_target = true; }
            else if (strcmp(argv[i], "--range") == 0 && i + 1 < argc) {
                int parsed = sscanf(argv[++i], "%lf:%lf:%d", &rmin, &rmax, &steps);
                if (parsed < 2) { fprintf(stderr, "error: --range expects MIN:MAX[:STEPS]\n"); bobc_ctx_destroy(ctx); return 1; }
            } else if (argv[i][0] != '-' || argv[i][1] == '\0') script = argv[i];
        }
        if (!param) { fprintf(stderr, "usage: bobc sweep --param P --range A:B[:N] [--target-vol V] [--json] [file|-]\n"); bobc_ctx_destroy(ctx); return 1; }
        if (steps < 2) steps = 2; if (steps > 64) steps = 64;
        size_t slen = 0;
        char *src = read_all_file(script, &slen);
        if (!src) { fprintf(stderr, "error: cannot read %s\n", script); bobc_ctx_destroy(ctx); return 1; }
        if (!cli_source_has_ident(src, param)) {
            if (opt_json) { printf("{\"ok\":false,\"error\":\"parameter not found in script\",\"param\":"); print_json_escaped(param); printf("}\n"); }
            else fprintf(stderr, "error: parameter '%s' not found in %s\n", param, script);
            free(src); bobc_ctx_destroy(ctx); return 1;
        }
        if (has_target) {
            double a = rmin, b = rmax;
            double va = 0.0, vb = 0.0;
            bool ok_any = false;
            for (int ep = 0; ep < 2; ++ep) {
                bobc_doc_t *d = bobc_doc_create(ctx);
                bobc_doc_set_source(d, src, slen);
                char vb_s[64]; snprintf(vb_s, sizeof(vb_s), "%.9g", ep == 0 ? a : b);
                bobc_doc_set_override(d, param, vb_s);
                double vol = 0.0;
                if (bobc_doc_eval(d, NULL, NULL) == BOBC_OK && bobc_doc_scene(d) && bobc_doc_scene(d)->part_count > 0) {
                    ok_any = true;
                    const bobc_scene_t *sc = bobc_doc_scene(d);
                    for (size_t i = 0; i < sc->part_count; ++i)
                        if (!part_filter || strcmp(sc->parts[i].name, part_filter) == 0) vol += sc->parts[i].report.volume;
                }
                if (ep == 0) va = vol; else vb = vol;
                bobc_doc_destroy(d);
            }
            if (!ok_any) {
                if (opt_json) printf("{\"ok\":false,\"error\":\"sweep evaluation failed\"}\n");
                else fprintf(stderr, "error: sweep evaluation failed\n");
                free(src); bobc_ctx_destroy(ctx); return 1;
            }
            bool asc = (vb >= va);
            double best_x = a, best_v = va, best_err = fabs(va - target_vol);
            if (fabs(vb - target_vol) < best_err) { best_x = b; best_v = vb; best_err = fabs(vb - target_vol); }
            for (int it = 0; it < 16; ++it) {
                double mid = 0.5 * (a + b);
                bobc_doc_t *d = bobc_doc_create(ctx);
                bobc_doc_set_source(d, src, slen);
                char vb_s[64]; snprintf(vb_s, sizeof(vb_s), "%.9g", mid);
                bobc_doc_set_override(d, param, vb_s);
                double vm = 0.0;
                if (bobc_doc_eval(d, NULL, NULL) == BOBC_OK && bobc_doc_scene(d)) {
                    const bobc_scene_t *sc = bobc_doc_scene(d);
                    for (size_t i = 0; i < sc->part_count; ++i)
                        if (!part_filter || strcmp(sc->parts[i].name, part_filter) == 0) vm += sc->parts[i].report.volume;
                }
                bobc_doc_destroy(d);
                if (fabs(vm - target_vol) < best_err) { best_x = mid; best_v = vm; best_err = fabs(vm - target_vol); }
                if ((asc && vm < target_vol) || (!asc && vm > target_vol)) a = mid; else b = mid;
            }
            if (opt_json) {
                printf("{\"ok\":true,\"mode\":\"solve\",\"param\":"); print_json_escaped(param);
                printf(",\"target_volume\":%.6f,\"solved_value\":%.6f,\"achieved_volume\":%.6f,\"abs_error\":%.6f}\n",
                       target_vol, best_x, best_v, best_err);
            } else printf("solve %s = %.6f -> vol=%.6f (target=%.6f, err=%.6f)\n", param, best_x, best_v, target_vol, best_err);
        } else {
            double s_x[64], s_vol[64];
            uint32_t s_tris[64];
            bool s_wt[64];
            bool any_ok = false;
            for (int k = 0; k < steps; ++k) {
                double x = rmin + (rmax - rmin) * ((double)k / (double)(steps - 1));
                bobc_doc_t *d = bobc_doc_create(ctx);
                bobc_doc_set_source(d, src, slen);
                char vb_s[64]; snprintf(vb_s, sizeof(vb_s), "%.9g", x);
                bobc_doc_set_override(d, param, vb_s);
                double vol = 0.0; uint32_t tris = 0; bool wt = false;
                if (bobc_doc_eval(d, NULL, NULL) == BOBC_OK && bobc_doc_scene(d) && bobc_doc_scene(d)->part_count > 0) {
                    const bobc_scene_t *sc = bobc_doc_scene(d);
                    wt = true;
                    for (size_t i = 0; i < sc->part_count; ++i) {
                        if (!sc->parts[i].report.watertight) wt = false;
                        tris += sc->parts[i].report.tris;
                        if (!part_filter || strcmp(sc->parts[i].name, part_filter) == 0) vol += sc->parts[i].report.volume;
                    }
                    if (tris > 0) any_ok = true;
                }
                bobc_doc_destroy(d);
                s_x[k] = x; s_vol[k] = vol; s_tris[k] = tris; s_wt[k] = wt;
            }
            if (!any_ok) {
                if (opt_json) {
                    printf("{\"ok\":false,\"error\":\"sweep evaluation produced no valid geometry\",\"param\":");
                    print_json_escaped(param);
                    printf("}\n");
                } else fprintf(stderr, "error: sweep evaluation produced no valid geometry for '%s'\n", param);
                free(src);
                bobc_ctx_destroy(ctx);
                return 1;
            }
            if (opt_json) { printf("{\"ok\":true,\"mode\":\"sweep\",\"param\":"); print_json_escaped(param); printf(",\"samples\":["); }
            for (int k = 0; k < steps; ++k) {
                if (opt_json) {
                    if (k > 0) putchar(',');
                    printf("{\"value\":%.6f,\"volume\":%.6f,\"tris\":%u,\"watertight\":%s}", s_x[k], s_vol[k], s_tris[k], s_wt[k] ? "true" : "false");
                } else {
                    printf("  %s=%.4f -> vol=%.4f F=%u WT=%s\n", param, s_x[k], s_vol[k], s_tris[k], s_wt[k] ? "ok" : "NO");
                }
            }
            if (opt_json) printf("]}\n");
        }
        free(src);
        bobc_ctx_destroy(ctx);
        return 0;
    }

    /* ---- bom [--unit U] [--density D] [--json] [file|-] ---- */
    if (strcmp(cmd, "bom") == 0) {
        bool opt_json = false;
        bool has_unit = false;
        bool bad_arg = false;
        char bad_msg[160] = "";
        bobc_unit_t unit_ov = BOBC_UNIT_M;
        double override_dens = -1.0;
        const char *script = "-";
        for (int i = 2; i < argc; ++i) {
            if (strcmp(argv[i], "--json") == 0) opt_json = true;
            else if ((strcmp(argv[i], "--unit") == 0 || strcmp(argv[i], "-u") == 0) && i + 1 < argc) {
                const char *us = argv[++i];
                if (strcmp(us, "m") == 0) unit_ov = BOBC_UNIT_M;
                else if (strcmp(us, "cm") == 0) unit_ov = BOBC_UNIT_CM;
                else if (strcmp(us, "mm") == 0) unit_ov = BOBC_UNIT_MM;
                else if (strcmp(us, "um") == 0) unit_ov = BOBC_UNIT_UM;
                else if (strcmp(us, "in") == 0) unit_ov = BOBC_UNIT_IN;
                else if (strcmp(us, "ft") == 0) unit_ov = BOBC_UNIT_FT;
                else { bad_arg = true; snprintf(bad_msg, sizeof(bad_msg), "invalid unit '%s' (expected m, cm, mm, um, in, or ft)", us); }
                has_unit = true;
            } else if (strcmp(argv[i], "--density") == 0 && i + 1 < argc) {
                override_dens = atof(argv[++i]);
                if (!(override_dens > 0.0) || !isfinite(override_dens)) {
                    bad_arg = true;
                    snprintf(bad_msg, sizeof(bad_msg), "--density must be a positive finite number");
                }
            } else if (argv[i][0] != '-' || argv[i][1] == '\0') {
                script = argv[i];
            }
        }
        if (bad_arg) {
            if (opt_json) { printf("{\"ok\":false,\"error\":"); print_json_escaped(bad_msg); printf("}\n"); }
            else fprintf(stderr, "error: %s\n", bad_msg);
            bobc_ctx_destroy(ctx);
            return 1;
        }
        size_t slen = 0;
        char *src = read_all_file(script, &slen);
        if (!src) {
            if (opt_json) {
                char eb[512]; snprintf(eb, sizeof(eb), "cannot read %s", script);
                printf("{\"ok\":false,\"error\":"); print_json_escaped(eb); printf("}\n");
            } else fprintf(stderr, "error: cannot read %s\n", script);
            bobc_ctx_destroy(ctx);
            return 1;
        }
        bobc_doc_t *doc = bobc_doc_create(ctx);
        bobc_doc_set_source(doc, src, slen);
        free(src);
        bobc_eval_opts_t eo = bobc_eval_opts_default();
        if (has_unit) eo.default_unit = unit_ov;
        bobc_status_t st = bobc_doc_eval(doc, &eo, NULL);
        if (st != BOBC_OK || !bobc_doc_scene(doc) || bobc_doc_scene(doc)->part_count == 0) {
            if (opt_json) printf("{\"ok\":false,\"error\":\"evaluation produced no parts\"}\n");
            else fprintf(stderr, "error: evaluation produced no parts\n");
            bobc_doc_destroy(doc);
            bobc_ctx_destroy(ctx);
            return 1;
        }
        const bobc_scene_t *sc = bobc_doc_scene(doc);
        const char *uname = "m";
        double u2cm = unit_to_cm_info(has_unit ? unit_ov : sc->unit, &uname);
        double u2cm2 = u2cm * u2cm;
        double u2cm3 = u2cm2 * u2cm;
        double total_vol_cm3 = 0.0, total_area_cm2 = 0.0, total_mass_g = 0.0;
        double com_num[3] = {0.0, 0.0, 0.0};
        bool all_wt = true;

        if (opt_json) {
            printf("{\"ok\":true,\"unit\":\"%s\",\"part_count\":%zu,\"parts\":[", uname, sc->part_count);
        } else {
            printf("BOM (unit=%s, parts=%zu):\n", uname, sc->part_count);
        }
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
            const char *mat_name = r->material[0] ? r->material : "default";
            if (opt_json) {
                if (i > 0) putchar(',');
                printf("{\"name\":"); print_json_escaped(pt->name);
                printf(",\"material\":"); print_json_escaped(mat_name);
                printf(",\"density_g_cm3\":%.3f,\"volume_cm3\":%.4f,\"surface_area_cm2\":%.4f,"
                       "\"mass_g\":%.4f,\"watertight\":%s,\"overhang_pct\":%.2f,"
                       "\"size\":[%.4f,%.4f,%.4f],\"center_of_mass\":[%.4f,%.4f,%.4f]}",
                       dens, vol_cm3, area_cm2, mass_g, r->watertight ? "true" : "false", oh_pct,
                       r->bbox_max[0] - r->bbox_min[0], r->bbox_max[1] - r->bbox_min[1], r->bbox_max[2] - r->bbox_min[2],
                       com[0], com[1], com[2]);
            } else {
                printf("  - %-16s mat=%-12s rho=%.2f g/cm3  vol=%.3f cm3  mass=%.2f g  WT=%s  OH=%.1f%%\n",
                       pt->name, mat_name, dens, vol_cm3, mass_g, r->watertight ? "ok" : "NO", oh_pct);
            }
        }
        double acom[3] = {0.0, 0.0, 0.0};
        if (total_mass_g > 1e-12) {
            acom[0] = com_num[0] / total_mass_g;
            acom[1] = com_num[1] / total_mass_g;
            acom[2] = com_num[2] / total_mass_g;
        }
        if (opt_json) {
            printf("],\"total_volume_cm3\":%.4f,\"total_surface_area_cm2\":%.4f,"
                   "\"total_mass_g\":%.4f,\"total_mass_kg\":%.6f,"
                   "\"assembly_com\":[%.4f,%.4f,%.4f],\"all_watertight\":%s}\n",
                   total_vol_cm3, total_area_cm2, total_mass_g, total_mass_g * 0.001,
                   acom[0], acom[1], acom[2], all_wt ? "true" : "false");
        } else {
            printf("TOTAL: vol=%.3f cm3  area=%.2f cm2  mass=%.2f g (%.4f kg)  COM=[%.4f,%.4f,%.4f]  WT=%s\n",
                   total_vol_cm3, total_area_cm2, total_mass_g, total_mass_g * 0.001,
                   acom[0], acom[1], acom[2], all_wt ? "ok" : "NO");
        }
        bobc_doc_destroy(doc);
        bobc_ctx_destroy(ctx);
        return 0;
    }

    /* ---- serve FILE.pipe [--port 8080] [--view V] [--mode M] ---- */
    if (strcmp(cmd, "serve") == 0) {
#ifdef _WIN32
        fprintf(stderr, "error: bobc serve loopback HTTP server is supported on POSIX hosts\n");
        bobc_ctx_destroy(ctx);
        return 1;
#else
        const char *script = NULL;
        int port = 8080;
        bobc_view_preset_t view = BOBC_VIEW_ISO;
        bobc_render_mode_t mode = BOBC_RENDER_DRAFT;
        for (int i = 2; i < argc; ++i) {
            if ((strcmp(argv[i], "--port") == 0 || strcmp(argv[i], "-p") == 0) && i + 1 < argc) port = atoi(argv[++i]);
            else if (strcmp(argv[i], "--view") == 0 && i + 1 < argc) {
                const char *v = argv[++i];
                if (strcmp(v, "quad") == 0) view = BOBC_VIEW_QUAD;
                else if (strcmp(v, "front") == 0) view = BOBC_VIEW_FRONT;
                else if (strcmp(v, "top") == 0) view = BOBC_VIEW_TOP;
                else if (strcmp(v, "right") == 0) view = BOBC_VIEW_RIGHT;
                else view = BOBC_VIEW_ISO;
            } else if (strcmp(argv[i], "--mode") == 0 && i + 1 < argc) {
                const char *v = argv[++i];
                if (strcmp(v, "wire") == 0) mode = BOBC_RENDER_WIRE;
                else if (strcmp(v, "section") == 0) mode = BOBC_RENDER_SECTION;
                else if (strcmp(v, "pbr") == 0 || strcmp(v, "pathtrace") == 0) mode = BOBC_RENDER_PATHTRACE;
                else mode = BOBC_RENDER_DRAFT;
            } else if (argv[i][0] != '-') {
                script = argv[i];
            }
        }
        if (!script) {
            fprintf(stderr, "usage: bobc serve FILE.pipe [--port 8080] [--view iso|quad|front|top|right] [--mode draft|wire|section|pbr]\n");
            bobc_ctx_destroy(ctx);
            return 1;
        }
        if (port < 1 || port > 65535) port = 8080;
        int rc = run_serve_loopback(ctx, script, port, view, mode);
        bobc_ctx_destroy(ctx);
        return rc;
#endif
    }

    /* ---- eval / render / draw / lint ---- */
    bool is_render = (strcmp(cmd, "render") == 0);
    bool is_draw   = (strcmp(cmd, "draw") == 0);
    bool is_lint   = (strcmp(cmd, "lint") == 0);
    if (strcmp(cmd, "eval") != 0 && !is_render && !is_draw && !is_lint) {
        fprintf(stderr, "error: unknown command '%s'\n", cmd);
        bobc_ctx_destroy(ctx);
        return 1;
    }

    bool opt_json = false, opt_full = false, opt_quiet = false, opt_visibility = false;
    bobc_eval_opts_t eopts = bobc_eval_opts_default();
    bobc_render_opts_t ropts = bobc_render_opts_default();
    bobc_export_opts_t xopts = bobc_export_opts_default();
    if (is_lint) eopts.critique = true;
    if (is_render) ropts.mode = BOBC_RENDER_PATHTRACE;

    const char *outs[16]; int n_outs = 0;
    const char *render_out = NULL;
    const char *draw_out = NULL;
    const char *sets[32]; int n_sets = 0;
    const char *variants[32]; int n_variants = 0;
    const char *out_dir = NULL;
    const char *opt_lod = NULL;
    const char *opt_cam_name = NULL;
    const char *opt_mat_variant = NULL;
    const char *opt_anim_clip = NULL;
    double opt_anim_time = 0.0;
    bool opt_has_anim_time = false;
    const char *batch_exts[8]; int n_exts = 0;
    const char *scripts[64]; int n_scripts = 0;
    bool force_scalar = false;
    bool opt_turntable = false;
    bool opt_animate = false;
    bool opt_quantize = false;
    uint32_t opt_frames = 24u;
    double opt_fps = 15.0;

    for (int i = 2; i < argc; ++i) {
        const char *a = argv[i];
        if (strcmp(a, "--json") == 0) opt_json = true;
        else if (strcmp(a, "--full") == 0) { opt_json = true; opt_full = true; }
        else if (strcmp(a, "--visibility") == 0) opt_visibility = true;
        else if (strcmp(a, "-q") == 0 || strcmp(a, "--quiet") == 0) opt_quiet = true;
        else if (strcmp(a, "--strict") == 0) eopts.strict = true;
        else if (strcmp(a, "--no-strict") == 0) eopts.strict = false;
        else if (strcmp(a, "--critique") == 0) eopts.critique = true;
        else if (strcmp(a, "--report-disjoint") == 0) eopts.report_disjoint = true;
        else if (strcmp(a, "--scene") == 0) { eopts.scene_mode = true; xopts.scene_all = true; }
        else if (strcmp(a, "--merge") == 0) { eopts.merge_mode = true; xopts.merge_single_mesh = true; }
        else if (strcmp(a, "--fast") == 0) ropts.mode = BOBC_RENDER_DRAFT;
        else if (strcmp(a, "--aa") == 0) ropts.aa_2x = true;
        else if (strcmp(a, "--transparent") == 0) ropts.transparent = true;
        else if (strcmp(a, "--turntable") == 0) opt_turntable = true;
        else if (strcmp(a, "--animate") == 0) opt_animate = true;
        else if (strcmp(a, "--quantize") == 0) opt_quantize = true;
        else if (strcmp(a, "--max-mem") == 0 && i + 1 < argc) { ++i; }
        else if (strcmp(a, "--lod") == 0 && i + 1 < argc) opt_lod = argv[++i];
        else if (strcmp(a, "--frames") == 0 && i + 1 < argc) {
            int nf = atoi(argv[++i]);
            if (nf >= 1) { opt_frames = (uint32_t)nf; eopts.total_frames = opt_frames; }
        } else if (strcmp(a, "--fps") == 0 && i + 1 < argc) {
            double f = atof(argv[++i]);
            if (f > 0.5) { opt_fps = f; eopts.fps = f; }
        } else if (strcmp(a, "--preview") == 0) { ropts.width = 400; ropts.height = 300; ropts.spp = 8; }
        else if (strcmp(a, "--callouts") == 0) xopts.callouts = true;
        else if (strcmp(a, "--scalar") == 0) force_scalar = true;
        else if ((strcmp(a, "--out") == 0 || strcmp(a, "-o") == 0) && i + 1 < argc) {
            const char *p = argv[++i];
            if (is_render) render_out = p;
            else if (is_draw) draw_out = p;
            else if (n_outs < 16) outs[n_outs++] = p;
        } else if (strcmp(a, "--out-dir") == 0 && i + 1 < argc) {
            out_dir = argv[++i];
        } else if (strcmp(a, "--ext") == 0 && i + 1 < argc) {
            if (n_exts < 8) batch_exts[n_exts++] = argv[++i];
        } else if (strcmp(a, "--variant") == 0 && i + 1 < argc) {
            if (n_variants < 32) variants[n_variants++] = argv[++i];
        } else if (strcmp(a, "--camera") == 0 && i + 1 < argc) {
            opt_cam_name = argv[++i];
        } else if (strcmp(a, "--mat-variant") == 0 && i + 1 < argc) {
            opt_mat_variant = argv[++i];
        } else if (strcmp(a, "--anim-time") == 0 && i + 1 < argc) {
            opt_anim_time = atof(argv[++i]);
            opt_has_anim_time = true;
        } else if (strcmp(a, "--anim-clip") == 0 && i + 1 < argc) {
            opt_anim_clip = argv[++i];
        } else if (strcmp(a, "--render") == 0 && i + 1 < argc) {
            render_out = argv[++i];
        } else if (strcmp(a, "--draw") == 0 && i + 1 < argc) {
            draw_out = argv[++i];
        } else if (strcmp(a, "--fit") == 0 && i + 1 < argc) {
            xopts.fit_spec = argv[++i]; xopts.callouts = true;
        } else if (strcmp(a, "--spp") == 0 && i + 1 < argc) {
            ropts.spp = (uint32_t)atoi(argv[++i]);
        } else if (strcmp(a, "--size") == 0 && i + 1 < argc) {
            const char *sv = argv[++i];
            const char *x = strchr(sv, 'x');
            if (x) { ropts.width = (uint32_t)atoi(sv); ropts.height = (uint32_t)atoi(x + 1); }
            else { ropts.width = ropts.height = (uint32_t)atoi(sv); }
        } else if (strcmp(a, "--view") == 0 && i + 1 < argc) {
            const char *v = argv[++i];
            if (strcmp(v, "quad") == 0) ropts.view = BOBC_VIEW_QUAD;
            else if (strcmp(v, "front") == 0) ropts.view = BOBC_VIEW_FRONT;
            else if (strcmp(v, "back") == 0) ropts.view = BOBC_VIEW_BACK;
            else if (strcmp(v, "right") == 0) ropts.view = BOBC_VIEW_RIGHT;
            else if (strcmp(v, "left") == 0) ropts.view = BOBC_VIEW_LEFT;
            else if (strcmp(v, "top") == 0) ropts.view = BOBC_VIEW_TOP;
            else ropts.view = BOBC_VIEW_ISO;
        } else if (strcmp(a, "--mode") == 0 && i + 1 < argc) {
            const char *v = argv[++i];
            if (strcmp(v, "wire") == 0) ropts.mode = BOBC_RENDER_WIRE;
            else if (strcmp(v, "section") == 0) ropts.mode = BOBC_RENDER_SECTION;
            else if (strcmp(v, "mask") == 0) ropts.mode = BOBC_RENDER_MASK;
            else if (strcmp(v, "normal") == 0) ropts.mode = BOBC_RENDER_NORMAL;
            else if (strcmp(v, "depth") == 0) ropts.mode = BOBC_RENDER_DEPTH;
            else if (strcmp(v, "pathtrace") == 0 || strcmp(v, "pbr") == 0) ropts.mode = BOBC_RENDER_PATHTRACE;
            else ropts.mode = BOBC_RENDER_DRAFT;
        } else if (strcmp(a, "--eye") == 0 && i + 1 < argc) {
            double x = 0, y = 0, z = 0;
            if (sscanf(argv[++i], "%lf,%lf,%lf", &x, &y, &z) == 3) {
                ropts.camera_override.eye[0] = x;
                ropts.camera_override.eye[1] = y;
                ropts.camera_override.eye[2] = z;
                ropts.camera_override.up[0] = 0.0; ropts.camera_override.up[1] = 0.0; ropts.camera_override.up[2] = 1.0;
                if (ropts.camera_override.fov_deg <= 0.0) ropts.camera_override.fov_deg = 38.0;
                ropts.camera_override.valid = true;
            }
        } else if (strcmp(a, "--look") == 0 && i + 1 < argc) {
            double x = 0, y = 0, z = 0;
            if (sscanf(argv[++i], "%lf,%lf,%lf", &x, &y, &z) == 3) {
                ropts.camera_override.look[0] = x;
                ropts.camera_override.look[1] = y;
                ropts.camera_override.look[2] = z;
                ropts.camera_override.up[0] = 0.0; ropts.camera_override.up[1] = 0.0; ropts.camera_override.up[2] = 1.0;
                if (ropts.camera_override.fov_deg <= 0.0) ropts.camera_override.fov_deg = 38.0;
            }
        } else if (strcmp(a, "--fov") == 0 && i + 1 < argc) {
            ropts.camera_override.fov_deg = atof(argv[++i]);
        } else if (strcmp(a, "--ortho") == 0) {
            ropts.camera_override.ortho = true;
        } else if ((strcmp(a, "--unit") == 0 || strcmp(a, "-u") == 0) && i + 1 < argc) {
            eopts.default_unit = parse_unit_str(argv[++i]);
        } else if (strcmp(a, "--set") == 0 && i + 1 < argc) {
            if (n_sets < 32) sets[n_sets++] = argv[++i];
        } else if (a[0] == '-' && a[1] != '\0') {
            fprintf(stderr, "error: unsupported option '%s'\n", a);
            bobc_ctx_destroy(ctx);
            return 1;
        } else {
            if (n_scripts < 64) scripts[n_scripts++] = a;
        }
    }

    if (force_scalar) ctx->simd_tier = BOBC_SIMD_SCALAR;
    if (n_scripts == 0) { scripts[0] = "-"; n_scripts = 1; }
#ifndef _WIN32
    if (out_dir && out_dir[0]) (void)mkdir(out_dir, 0755);
#endif
    int total_runs_per_script = (n_variants > 0) ? n_variants : 1;

    int exit_code = 0;
    for (int si = 0; si < n_scripts; ++si) {
        size_t slen = 0;
        char *src = read_all_file(scripts[si], &slen);
        if (!src) {
            if (opt_json) {
                char eb[512]; snprintf(eb, sizeof(eb), "cannot read %s", scripts[si]);
                printf("{\"ok\":false,\"error\":"); print_json_escaped(eb); printf("}\n");
            } else fprintf(stderr, "error: cannot read %s\n", scripts[si]);
            exit_code = 1;
            continue;
        }

        /* Compute script stem for --out-dir batch output naming */
        char stem[128] = "scene";
        if (strcmp(scripts[si], "-") != 0) {
            const char *base = strrchr(scripts[si], '/');
            base = base ? (base + 1) : scripts[si];
            snprintf(stem, sizeof(stem), "%s", base);
            char *dot = strrchr(stem, '.');
            if (dot) *dot = '\0';
        }

        for (int vi = 0; vi < total_runs_per_script; ++vi) {
            bobc_doc_t *doc = bobc_doc_create(ctx);
            bobc_doc_set_source(doc, src, slen);
            for (int k = 0; k < n_sets; ++k) apply_set_string(doc, sets[k]);
            if (n_variants > 0) apply_set_string(doc, variants[vi]);

            bobc_status_t st = bobc_doc_eval(doc, &eopts, NULL);
            if (st != BOBC_OK) {
                const bobc_diag_t *dg = bobc_doc_diag_count(doc) ? bobc_doc_diag_at(doc, 0) : NULL;
                if (opt_json) {
                    char eb[512];
                    if (dg) snprintf(eb, sizeof(eb), "line %u col %u: %s", dg->line, dg->col, dg->message);
                    else    snprintf(eb, sizeof(eb), "%s", bobc_status_str(st));
                    printf("{\"ok\":false,\"error\":"); print_json_escaped(eb); printf("}\n");
                } else {
                    if (dg) fprintf(stderr, "error: line %u col %u: %s%s%s\n", dg->line, dg->col, dg->message, dg->hint[0] ? " — " : "", dg->hint);
                    else    fprintf(stderr, "error: %s\n", bobc_status_str(st));
                }
                bobc_doc_destroy(doc);
                exit_code = 1;
                continue;
            }

            const bobc_scene_t *scene = bobc_doc_scene(doc);
            if (opt_quantize && scene) ((bobc_scene_t *)scene)->quantize_glb = true;
            lod_info_t lod_infos[16];
            int lod_info_count = 0;

            for (int oi = 0; oi < n_outs; ++oi) {
                export_cb_ctx_t ec = { ctx, scene, xopts, ropts, BOBC_FMT_PNG };
                ec.eopts.format = detect_format_ext(outs[oi]);
                if (write_via_temp(outs[oi], export_mesh_cb, &ec) != BOBC_OK) {
                    fprintf(stderr, "error: failed to export %s\n", outs[oi]);
                    exit_code = 1;
                } else if (opt_lod && export_lod_chain(ctx, scene, &ec.eopts, outs[oi], opt_lod, lod_infos, 16, &lod_info_count) != 0) {
                    exit_code = 1;
                }
            }
            if (out_dir && out_dir[0]) {
                int eff_exts = (n_exts > 0) ? n_exts : 1;
                for (int ei = 0; ei < eff_exts; ++ei) {
                    const char *ext = (n_exts > 0) ? batch_exts[ei] : "glb";
                    if (ext[0] == '.') ext++;
                    char out_path[512];
                    if (n_variants > 0) snprintf(out_path, sizeof(out_path), "%s/%s_v%d.%s", out_dir, stem, vi, ext);
                    else                snprintf(out_path, sizeof(out_path), "%s/%s.%s", out_dir, stem, ext);
                    bobc_format_t fmt = detect_format_ext(out_path);
                    export_cb_ctx_t ec = { ctx, scene, xopts, ropts, fmt };
                    ec.eopts.format = fmt;
                    bobc_status_t wst = (fmt == BOBC_FMT_PNG || fmt == BOBC_FMT_GIF || fmt == BOBC_FMT_Y4M)
                        ? write_via_temp(out_path, render_img_cb, &ec)
                        : write_via_temp(out_path, export_mesh_cb, &ec);
                    if (wst != BOBC_OK) {
                        fprintf(stderr, "error: failed to write %s\n", out_path);
                        exit_code = 1;
                    } else if (opt_lod && fmt != BOBC_FMT_PNG && fmt != BOBC_FMT_GIF && fmt != BOBC_FMT_Y4M) {
                        if (export_lod_chain(ctx, scene, &ec.eopts, out_path, opt_lod, lod_infos, 16, &lod_info_count) != 0) exit_code = 1;
                    }
                }
            }

            if (!opt_quiet) {
                bool has_export_meta = (n_outs > 0 || (out_dir && out_dir[0]));
                size_t exp_parts = 0;
                if (scene->part_count > 0) {
                    if (xopts.scene_all || xopts.merge_single_mesh) {
                        for (size_t pi = 0; pi < scene->part_count; ++pi) {
                            if (scene->parts[pi].mesh && scene->parts[pi].mesh->tri_count > 0) exp_parts++;
                        }
                    } else if (scene->parts[scene->last_part_idx].mesh && scene->parts[scene->last_part_idx].mesh->tri_count > 0) {
                        exp_parts = 1;
                    }
                }
                if (opt_json && (opt_visibility || has_export_meta)) {
                    cli_mem_buf_t mb = {0};
                    bobc_writer_t mw = { &mb, mem_writer_fn, 0, 0 };
                    bobc_scene_format_report(scene, true, opt_full, eopts.critique, &mw);
                    while (mb.len > 0 && (mb.buf[mb.len - 1] == '\n' || mb.buf[mb.len - 1] == '\r' || mb.buf[mb.len - 1] == ' ')) mb.len--;
                    if (mb.len > 0 && mb.buf[mb.len - 1] == '}') mb.len--;
                    if (mb.buf && mb.len > 0) fwrite(mb.buf, 1, mb.len, stdout);
                    else printf("{");
                    free(mb.buf);

                    if (opt_visibility) {
                        const uint32_t vw = 320u, vh = 180u;
                        bobc_part_visibility_t *vis = scene->part_count
                            ? (bobc_part_visibility_t *)calloc(scene->part_count, sizeof(bobc_part_visibility_t))
                            : NULL;
                        if (vis) bobc_scene_visibility(ctx, scene, ropts.view, vw, vh, vis);
                        printf(",\"visibility\":{\"width\":%u,\"height\":%u,\"parts\":{", vw, vh);
                        double total_px = (double)vw * (double)vh;
                        for (size_t pi = 0; pi < scene->part_count; ++pi) {
                            if (pi > 0) putchar(',');
                            print_json_escaped(scene->parts[pi].name);
                            uint32_t px = vis ? vis[pi].pixels : 0u;
                            if (px > 0 && vis) {
                                printf(":{\"pixels\":%u,\"visible_pct\":%.2f,\"bbox_2d\":[%u,%u,%u,%u]}",
                                       px, 100.0 * (double)px / total_px,
                                       vis[pi].min_x, vis[pi].min_y, vis[pi].max_x, vis[pi].max_y);
                            } else {
                                printf(":{\"pixels\":0,\"visible_pct\":0.00,\"bbox_2d\":null}");
                            }
                        }
                        printf("}}");
                        free(vis);
                    }
                    if (has_export_meta) {
                        const char *scope_str = xopts.merge_single_mesh ? "merge" : (xopts.scene_all ? "scene" : "last_part");
                        printf(",\"export\":{\"scope\":\"%s\",\"exported_parts\":%zu,\"total_parts\":%zu",
                               scope_str, exp_parts, scene->part_count);
                        if (!xopts.scene_all && !xopts.merge_single_mesh && scene->part_count > 1) {
                            printf(",\"warning\":\"exported last part only (1 of %zu); pass --scene for full multi-part export\"", scene->part_count);
                        }
                        if (lod_info_count > 0) {
                            printf(",\"lods\":[");
                            for (int li = 0; li < lod_info_count; ++li) {
                                if (li > 0) putchar(',');
                                printf("{\"path\":");
                                print_json_escaped(lod_infos[li].path);
                                printf(",\"ratio\":%.3g,\"parts\":%zu,\"orig_tris\":%llu,\"tris\":%llu,\"target_tris\":%llu,\"preserved_parts\":%zu}",
                                       lod_infos[li].ratio, lod_infos[li].parts_written,
                                       (unsigned long long)lod_infos[li].orig_tris,
                                       (unsigned long long)lod_infos[li].out_tris,
                                       (unsigned long long)lod_infos[li].target_tris,
                                       lod_infos[li].fallback_parts);
                            }
                            putchar(']');
                        }
                        putchar('}');
                    }
                    printf("}\n");
                } else {
                    bobc_writer_t sw = { NULL, stdout_writer_fn, 0, 0 };
                    bobc_scene_format_report(scene, opt_json, opt_full, eopts.critique, &sw);
                    if (opt_visibility && !opt_json) {
                        const uint32_t vw = 320u, vh = 180u;
                        bobc_part_visibility_t *vis = scene->part_count
                            ? (bobc_part_visibility_t *)calloc(scene->part_count, sizeof(bobc_part_visibility_t))
                            : NULL;
                        if (vis) bobc_scene_visibility(ctx, scene, ropts.view, vw, vh, vis);
                        double total_px = (double)vw * (double)vh;
                        for (size_t pi = 0; pi < scene->part_count; ++pi) {
                            uint32_t px = vis ? vis[pi].pixels : 0u;
                            printf("  vis %-16s %u px (%.2f%%)\n", scene->parts[pi].name, px, 100.0 * (double)px / total_px);
                        }
                        free(vis);
                    }
                    if (!opt_json && has_export_meta) {
                        const char *scope_str = xopts.merge_single_mesh ? "merge" : (xopts.scene_all ? "scene" : "last_part");
                        printf("export: scope=%s parts=%zu/%zu\n", scope_str, exp_parts, scene->part_count);
                        for (int li = 0; li < lod_info_count; ++li) {
                            printf("  lod %.2f -> %s: parts=%zu tris=%llu/%llu (target=%llu, preserved=%zu)\n",
                                   lod_infos[li].ratio, lod_infos[li].path, lod_infos[li].parts_written,
                                   (unsigned long long)lod_infos[li].out_tris,
                                   (unsigned long long)lod_infos[li].orig_tris,
                                   (unsigned long long)lod_infos[li].target_tris,
                                   lod_infos[li].fallback_parts);
                        }
                    }
                }
            }
            if (draw_out) {
                export_cb_ctx_t ec = { ctx, scene, xopts, ropts, BOBC_FMT_SVG };
                ec.eopts.format = BOBC_FMT_SVG;
                if (write_via_temp(draw_out, export_mesh_cb, &ec) != BOBC_OK) {
                    fprintf(stderr, "error: failed to draw %s\n", draw_out);
                    exit_code = 1;
                }
            }
            if (render_out) {
                bobc_format_t rfmt = detect_format_ext(render_out);
                bobc_render_opts_t rro = ropts;
                if (scene->has_render_cfg && !is_render && rro.width == 640 && rro.height == 360) {
                    rro.width = scene->render_cfg.width;
                    rro.height = scene->render_cfg.height;
                    rro.spp = scene->render_cfg.spp;
                }
                if (opt_cam_name && opt_cam_name[0]) {
                    bool cam_found = false;
                    for (uint32_t ci = 0; ci < scene->extra_camera_count; ++ci) {
                        if (strcmp(scene->extra_cameras[ci].name, opt_cam_name) == 0 && scene->extra_cameras[ci].cam.valid) {
                            rro.camera_override = scene->extra_cameras[ci].cam;
                            cam_found = true;
                            break;
                        }
                    }
                    if (!cam_found && strcmp(opt_cam_name, "studio_camera") == 0 && scene->camera.valid) {
                        rro.camera_override = scene->camera;
                        cam_found = true;
                    }
                    if (!cam_found) {
                        fprintf(stderr, "warning: named camera '%s' not found; using default camera\n", opt_cam_name);
                    }
                }
                bool is_multi_frame_vid = (rfmt == BOBC_FMT_GIF || rfmt == BOBC_FMT_Y4M) &&
                    (opt_turntable || opt_animate || (opt_anim_clip && opt_anim_clip[0] && !opt_has_anim_time));
                bobc_mesh_t **saved_pose = NULL;
                if (!is_multi_frame_vid && opt_has_anim_time && scene->anim_track_count > 0u) {
                    saved_pose = bobc_scene_apply_anim_pose(ctx, (bobc_scene_t *)scene, opt_anim_clip, opt_anim_time);
                }
                bobc_material_t *saved_mats = NULL;
                if (opt_mat_variant && opt_mat_variant[0] && scene->part_count > 0u) {
                    saved_mats = (bobc_material_t *)malloc(scene->part_count * sizeof(bobc_material_t));
                    if (saved_mats) {
                        for (size_t pi = 0; pi < scene->part_count; ++pi) {
                            bobc_mesh_t *pm = scene->parts[pi].mesh;
                            if (!pm) continue;
                            saved_mats[pi] = pm->mat;
                            for (uint32_t vi = 0; vi < pm->mat_variant_count; ++vi) {
                                if (strcmp(pm->mat_variants[vi].name, opt_mat_variant) == 0) {
                                    pm->mat = pm->mat_variants[vi].mat;
                                    break;
                                }
                            }
                        }
                    }
                }
                bobc_status_t rst = BOBC_OK;
                if (is_multi_frame_vid) {
                    bool do_anim = opt_animate || (opt_anim_clip && opt_anim_clip[0]);
                    turntable_cb_ctx_t tc = { ctx, scene, rro, rfmt, opt_frames, opt_fps, opt_turntable, do_anim, opt_anim_clip };
                    rst = write_via_temp(render_out, render_turntable_cb, &tc);
                } else {
                    export_cb_ctx_t ec = { ctx, scene, xopts, rro, rfmt };
                    rst = write_via_temp(render_out, render_img_cb, &ec);
                }
                if (saved_mats) {
                    for (size_t pi = 0; pi < scene->part_count; ++pi) {
                        if (scene->parts[pi].mesh) scene->parts[pi].mesh->mat = saved_mats[pi];
                    }
                    free(saved_mats);
                }
                if (saved_pose) {
                    bobc_scene_restore_anim_pose(ctx, (bobc_scene_t *)scene, saved_pose);
                }
                if (rst != BOBC_OK) {
                    fprintf(stderr, "error: failed to render %s\n", render_out);
                    exit_code = 1;
                }
            }
            bobc_doc_destroy(doc);
        }
        free(src);
    }

    bobc_ctx_destroy(ctx);
    return exit_code;
}
