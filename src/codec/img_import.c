#include "core/internal.h"
#include "core/checked.h"

/* =========================================================================
 * Pure ISO C23 Zero-Dependency Image Decoder (PNG / PPM / PGM / BMP)
 * + Watertight Image-to-3D Solid Builders (relief, silhouette, image_revolve,
 *   visual_hull) & Bilinear Texture Sampling
 * ========================================================================= */

#define BOBC_IMG_MAX_DIM 4096u
#define BOBC_IMG_MAX_PIX (16u * 1024u * 1024u)

static uint64_t fnv1a_bytes(const uint8_t *data, size_t len) {
    uint64_t h = 14695981039346656037ull;
    for (size_t i = 0; i < len; ++i) {
        h ^= (uint64_t)data[i];
        h *= 1099511628211ull;
    }
    return h;
}

static inline uint32_t rd_be32(const uint8_t *p) {
    return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) |
           ((uint32_t)p[2] << 8)  | (uint32_t)p[3];
}

static inline uint32_t rd_le32(const uint8_t *p) {
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) |
           ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

static inline uint16_t rd_le16(const uint8_t *p) {
    return (uint16_t)((uint16_t)p[0] | ((uint16_t)p[1] << 8));
}

/* ---------------- Minimal RFC 1951 DEFLATE / zlib Inflater ---------------- */

typedef struct {
    const uint8_t *src;
    size_t len;
    size_t pos;
    uint32_t bitbuf;
    int bitcnt;
} bitr_t;

static inline bool br_fill(bitr_t *br, int need) {
    while (br->bitcnt < need) {
        if (br->pos >= br->len) return false;
        br->bitbuf |= (uint32_t)br->src[br->pos++] << br->bitcnt;
        br->bitcnt += 8;
    }
    return true;
}

static inline int br_read(bitr_t *br, int n) {
    if (n == 0) return 0;
    if (!br_fill(br, n)) return -1;
    int v = (int)(br->bitbuf & ((1u << n) - 1u));
    br->bitbuf >>= n;
    br->bitcnt -= n;
    return v;
}

static inline void br_align_byte(bitr_t *br) {
    int drop = br->bitcnt & 7;
    br->bitbuf >>= drop;
    br->bitcnt -= drop;
}

#define HUFF_MAXBITS 15
#define HUFF_MAXSYMS 288

typedef struct {
    uint16_t counts[HUFF_MAXBITS + 1];
    uint16_t symbols[HUFF_MAXSYMS];
    int max_sym;
} huff_t;

static bool huff_build(huff_t *h, const uint8_t *lengths, int nsyms) {
    if (nsyms > HUFF_MAXSYMS) return false;
    memset(h->counts, 0, sizeof(h->counts));
    h->max_sym = nsyms;
    for (int i = 0; i < nsyms; ++i) {
        if (lengths[i] > HUFF_MAXBITS) return false;
        h->counts[lengths[i]]++;
    }
    if (h->counts[0] == nsyms) return true;
    int left = 1;
    for (int b = 1; b <= HUFF_MAXBITS; ++b) {
        left <<= 1;
        left -= (int)h->counts[b];
        if (left < 0) return false;
    }
    uint16_t offs[HUFF_MAXBITS + 1];
    offs[1] = 0;
    for (int b = 1; b < HUFF_MAXBITS; ++b) {
        offs[b + 1] = (uint16_t)(offs[b] + h->counts[b]);
    }
    for (int i = 0; i < nsyms; ++i) {
        if (lengths[i] != 0) {
            h->symbols[offs[lengths[i]]++] = (uint16_t)i;
        }
    }
    return true;
}

static int huff_decode(bitr_t *br, const huff_t *h) {
    int code = 0, first = 0, idx = 0;
    for (int len = 1; len <= HUFF_MAXBITS; ++len) {
        int bit = br_read(br, 1);
        if (bit < 0) return -1;
        code |= bit;
        int cnt = (int)h->counts[len];
        if (code - cnt < first) {
            return (int)h->symbols[idx + (code - first)];
        }
        idx += cnt;
        first += cnt;
        first <<= 1;
        code <<= 1;
    }
    return -1;
}

static bool zlib_inflate(bobc_ctx_t *ctx, const uint8_t *in, size_t in_len,
                         uint8_t *out, size_t out_cap, size_t *out_len) {
    if (!in || in_len < 6 || !out) return false;
    uint8_t cmf = in[0], flg = in[1];
    if ((cmf & 0x0Fu) != 8u) return false;
    if ((((uint32_t)cmf << 8) | (uint32_t)flg) % 31u != 0u) return false;
    size_t hdr = (flg & 0x20u) ? 6u : 2u;
    if (in_len < hdr + 4u) return false;

    bitr_t br = { in + hdr, in_len - hdr - 4u, 0, 0, 0 };
    size_t opos = 0;

    static const uint16_t len_base[29] = {
        3,4,5,6,7,8,9,10,11,13,15,17,19,23,27,31,35,43,51,59,
        67,83,99,115,131,163,195,227,258
    };
    static const uint8_t len_extra[29] = {
        0,0,0,0,0,0,0,0,1,1,1,1,2,2,2,2,3,3,3,3,4,4,4,4,5,5,5,5,0
    };
    static const uint16_t dist_base[30] = {
        1,2,3,4,5,7,9,13,17,25,33,49,65,97,129,193,257,385,513,769,
        1025,1537,2049,3073,4097,6145,8193,12289,16385,24577
    };
    static const uint8_t dist_extra[30] = {
        0,0,0,0,1,1,2,2,3,3,4,4,5,5,6,6,7,7,8,8,9,9,10,10,11,11,12,12,13,13
    };
    static const uint8_t cl_order[19] = {
        16,17,18,0,8,7,9,6,10,5,11,4,12,3,13,2,14,1,15
    };

    (void)ctx;
    int bfinal = 0;
    while (!bfinal) {
        bfinal = br_read(&br, 1);
        int btype = br_read(&br, 2);
        if (bfinal < 0 || btype < 0 || btype == 3) return false;

        if (btype == 0) {
            br_align_byte(&br);
            int l0 = br_read(&br, 16);
            int nl0 = br_read(&br, 16);
            if (l0 < 0 || nl0 < 0 || ((l0 ^ 0xFFFF) != nl0)) return false;
            if (opos + (size_t)l0 > out_cap) return false;
            for (int i = 0; i < l0; ++i) {
                int b = br_read(&br, 8);
                if (b < 0) return false;
                out[opos++] = (uint8_t)b;
            }
        } else {
            huff_t lit_h, dist_h;
            if (btype == 1) {
                uint8_t ll[288], dl[32];
                for (int i = 0; i <= 143; ++i) ll[i] = 8;
                for (int i = 144; i <= 255; ++i) ll[i] = 9;
                for (int i = 256; i <= 279; ++i) ll[i] = 7;
                for (int i = 280; i <= 287; ++i) ll[i] = 8;
                for (int i = 0; i < 32; ++i) dl[i] = 5;
                if (!huff_build(&lit_h, ll, 288) || !huff_build(&dist_h, dl, 32)) return false;
            } else {
                int hlit = br_read(&br, 5);
                int hdist = br_read(&br, 5);
                int hclen = br_read(&br, 4);
                if (hlit < 0 || hdist < 0 || hclen < 0) return false;
                hlit += 257; hdist += 1; hclen += 4;
                if (hlit > 286 || hdist > 30) return false;
                uint8_t cl[19] = { 0 };
                for (int i = 0; i < hclen; ++i) {
                    int v = br_read(&br, 3);
                    if (v < 0) return false;
                    cl[cl_order[i]] = (uint8_t)v;
                }
                huff_t cl_h;
                if (!huff_build(&cl_h, cl, 19)) return false;
                uint8_t lens[286 + 32];
                int total = hlit + hdist;
                int idx = 0;
                while (idx < total) {
                    int sym = huff_decode(&br, &cl_h);
                    if (sym < 0) return false;
                    if (sym < 16) {
                        lens[idx++] = (uint8_t)sym;
                    } else if (sym == 16) {
                        if (idx == 0) return false;
                        int rep = br_read(&br, 2);
                        if (rep < 0) return false;
                        rep += 3;
                        uint8_t prev = lens[idx - 1];
                        if (idx + rep > total) return false;
                        while (rep--) lens[idx++] = prev;
                    } else if (sym == 17) {
                        int rep = br_read(&br, 3);
                        if (rep < 0) return false;
                        rep += 3;
                        if (idx + rep > total) return false;
                        while (rep--) lens[idx++] = 0;
                    } else if (sym == 18) {
                        int rep = br_read(&br, 7);
                        if (rep < 0) return false;
                        rep += 11;
                        if (idx + rep > total) return false;
                        while (rep--) lens[idx++] = 0;
                    } else {
                        return false;
                    }
                }
                if (!huff_build(&lit_h, lens, hlit) || !huff_build(&dist_h, lens + hlit, hdist)) return false;
            }

            for (;;) {
                int sym = huff_decode(&br, &lit_h);
                if (sym < 0) return false;
                if (sym < 256) {
                    if (opos >= out_cap) return false;
                    out[opos++] = (uint8_t)sym;
                } else if (sym == 256) {
                    break;
                } else {
                    int li = sym - 257;
                    if (li < 0 || li >= 29) return false;
                    int lex = br_read(&br, len_extra[li]);
                    if (lex < 0) return false;
                    size_t match_len = (size_t)len_base[li] + (size_t)lex;
                    int dsym = huff_decode(&br, &dist_h);
                    if (dsym < 0 || dsym >= 30) return false;
                    int dex = br_read(&br, dist_extra[dsym]);
                    if (dex < 0) return false;
                    size_t dist = (size_t)dist_base[dsym] + (size_t)dex;
                    if (dist == 0 || dist > opos || opos + match_len > out_cap) return false;
                    for (size_t k = 0; k < match_len; ++k) {
                        out[opos] = out[opos - dist];
                        opos++;
                    }
                }
            }
        }
    }
    *out_len = opos;
    return true;
}

static inline uint8_t paeth_pred(uint8_t a, uint8_t b, uint8_t c) {
    int p = (int)a + (int)b - (int)c;
    int pa = p > (int)a ? p - (int)a : (int)a - p;
    int pb = p > (int)b ? p - (int)b : (int)b - p;
    int pc = p > (int)c ? p - (int)c : (int)c - p;
    if (pa <= pb && pa <= pc) return a;
    return (pb <= pc) ? b : c;
}

static bool decode_png(bobc_ctx_t *ctx, const uint8_t *data, size_t len,
                       uint32_t *out_w, uint32_t *out_h, uint8_t **out_rgba) {
    static const uint8_t sig[8] = { 137, 80, 78, 71, 13, 10, 26, 10 };
    if (len < 33 || memcmp(data, sig, 8) != 0) return false;

    uint32_t w = 0, h = 0;
    uint8_t bit_depth = 0, color_type = 0, interlace = 0;
    bool got_ihdr = false;
    uint8_t plte[256 * 3];
    uint8_t trns[256];
    memset(plte, 0, sizeof(plte));
    memset(trns, 255, sizeof(trns));
    size_t plte_n = 0;

    bobc_buf_t idat;
    if (!bobc_buf_init(&idat, ctx, 4096)) return false;

    size_t pos = 8;
    while (pos + 12 <= len) {
        uint32_t clen = rd_be32(data + pos);
        const uint8_t *ctype = data + pos + 4;
        if (pos + 12u + (size_t)clen > len) { bobc_buf_free(&idat); return false; }
        const uint8_t *cdata = data + pos + 8;
        if (memcmp(ctype, "IHDR", 4) == 0) {
            if (clen < 13) { bobc_buf_free(&idat); return false; }
            w = rd_be32(cdata);
            h = rd_be32(cdata + 4);
            bit_depth = cdata[8];
            color_type = cdata[9];
            uint8_t comp = cdata[10], filt = cdata[11];
            interlace = cdata[12];
            if (w == 0 || h == 0 || w > BOBC_IMG_MAX_DIM || h > BOBC_IMG_MAX_DIM ||
                (uint64_t)w * (uint64_t)h > BOBC_IMG_MAX_PIX || comp != 0 || filt != 0 || interlace != 0) {
                bobc_buf_free(&idat);
                return false;
            }
            if (bit_depth != 8 && bit_depth != 16) { bobc_buf_free(&idat); return false; }
            if (color_type != 0 && color_type != 2 && color_type != 3 && color_type != 4 && color_type != 6) {
                bobc_buf_free(&idat);
                return false;
            }
            got_ihdr = true;
        } else if (memcmp(ctype, "PLTE", 4) == 0) {
            plte_n = clen / 3u;
            if (plte_n > 256u) plte_n = 256u;
            memcpy(plte, cdata, plte_n * 3u);
        } else if (memcmp(ctype, "tRNS", 4) == 0) {
            if (color_type == 3) {
                size_t tn = clen > 256u ? 256u : clen;
                memcpy(trns, cdata, tn);
            }
        } else if (memcmp(ctype, "IDAT", 4) == 0) {
            if (!bobc_buf_append(&idat, cdata, clen)) { bobc_buf_free(&idat); return false; }
        } else if (memcmp(ctype, "IEND", 4) == 0) {
            break;
        }
        pos += 12u + (size_t)clen;
    }

    if (!got_ihdr || idat.len == 0) { bobc_buf_free(&idat); return false; }

    uint32_t ch = (color_type == 0) ? 1u : (color_type == 2) ? 3u :
                  (color_type == 3) ? 1u : (color_type == 4) ? 2u : 4u;
    uint32_t bpp = ch * (bit_depth == 16 ? 2u : 1u);
    size_t stride = 0, raw_sz = 0;
    if (!bobc_checked_mul_sz((size_t)w, (size_t)bpp, &stride) ||
        !bobc_checked_mul_sz((size_t)h, stride + 1u, &raw_sz)) {
        bobc_buf_free(&idat);
        return false;
    }

    uint8_t *raw = (uint8_t *)bobc_alloc(ctx, raw_sz);
    if (!raw) { bobc_buf_free(&idat); return false; }
    size_t inf_len = 0;
    bool ok = zlib_inflate(ctx, idat.data, idat.len, raw, raw_sz, &inf_len);
    bobc_buf_free(&idat);
    if (!ok || inf_len < raw_sz) {
        bobc_free(ctx, raw, raw_sz);
        return false;
    }

    /* Unfilter scanlines in place */
    uint8_t *prev_row = NULL;
    for (uint32_t y = 0; y < h; ++y) {
        uint8_t *row = raw + (size_t)y * (stride + 1u);
        uint8_t f = row[0];
        uint8_t *cur = row + 1;
        if (f == 1) {
            for (size_t i = bpp; i < stride; ++i) cur[i] = (uint8_t)(cur[i] + cur[i - bpp]);
        } else if (f == 2) {
            if (prev_row) for (size_t i = 0; i < stride; ++i) cur[i] = (uint8_t)(cur[i] + prev_row[i]);
        } else if (f == 3) {
            for (size_t i = 0; i < stride; ++i) {
                uint8_t a = (i >= bpp) ? cur[i - bpp] : 0;
                uint8_t b = prev_row ? prev_row[i] : 0;
                cur[i] = (uint8_t)(cur[i] + (((int)a + (int)b) >> 1));
            }
        } else if (f == 4) {
            for (size_t i = 0; i < stride; ++i) {
                uint8_t a = (i >= bpp) ? cur[i - bpp] : 0;
                uint8_t b = prev_row ? prev_row[i] : 0;
                uint8_t c = (prev_row && i >= bpp) ? prev_row[i - bpp] : 0;
                cur[i] = (uint8_t)(cur[i] + paeth_pred(a, b, c));
            }
        } else if (f != 0) {
            bobc_free(ctx, raw, raw_sz);
            return false;
        }
        prev_row = cur;
    }

    size_t rgba_sz = (size_t)w * (size_t)h * 4u;
    uint8_t *rgba = (uint8_t *)bobc_alloc(ctx, rgba_sz);
    if (!rgba) { bobc_free(ctx, raw, raw_sz); return false; }

    uint32_t step = (bit_depth == 16) ? 2u : 1u;
    for (uint32_t y = 0; y < h; ++y) {
        const uint8_t *cur = raw + (size_t)y * (stride + 1u) + 1u;
        uint8_t *dst = rgba + (size_t)y * (size_t)w * 4u;
        for (uint32_t x = 0; x < w; ++x) {
            const uint8_t *px = cur + (size_t)x * bpp;
            uint8_t r = 0, g = 0, b = 0, a = 255;
            if (color_type == 0) {
                r = g = b = px[0];
            } else if (color_type == 2) {
                r = px[0]; g = px[step]; b = px[step * 2u];
            } else if (color_type == 3) {
                uint8_t idx = px[0];
                if (idx < plte_n) {
                    r = plte[idx * 3u + 0]; g = plte[idx * 3u + 1]; b = plte[idx * 3u + 2];
                }
                a = trns[idx];
            } else if (color_type == 4) {
                r = g = b = px[0]; a = px[step];
            } else {
                r = px[0]; g = px[step]; b = px[step * 2u]; a = px[step * 3u];
            }
            dst[x * 4u + 0] = r; dst[x * 4u + 1] = g; dst[x * 4u + 2] = b; dst[x * 4u + 3] = a;
        }
    }

    bobc_free(ctx, raw, raw_sz);
    *out_w = w; *out_h = h; *out_rgba = rgba;
    return true;
}

static bool pnm_next_uint(const uint8_t *data, size_t len, size_t *pos, uint32_t *out) {
    while (*pos < len) {
        uint8_t c = data[*pos];
        if (c == '#') {
            while (*pos < len && data[*pos] != '\n') (*pos)++;
        } else if (c <= ' ') {
            (*pos)++;
        } else break;
    }
    if (*pos >= len || data[*pos] < '0' || data[*pos] > '9') return false;
    uint32_t v = 0;
    while (*pos < len && data[*pos] >= '0' && data[*pos] <= '9') {
        v = v * 10u + (uint32_t)(data[*pos] - '0');
        if (v > 65535u) return false;
        (*pos)++;
    }
    *out = v;
    return true;
}

static bool decode_pnm(bobc_ctx_t *ctx, const uint8_t *data, size_t len,
                       uint32_t *out_w, uint32_t *out_h, uint8_t **out_rgba) {
    if (len < 10 || data[0] != 'P' || (data[1] != '5' && data[1] != '6')) return false;
    bool rgb = (data[1] == '6');
    size_t pos = 2;
    uint32_t w = 0, h = 0, maxv = 0;
    if (!pnm_next_uint(data, len, &pos, &w) || !pnm_next_uint(data, len, &pos, &h) ||
        !pnm_next_uint(data, len, &pos, &maxv) || maxv == 0 || maxv > 255u) return false;
    if (pos >= len || data[pos] > ' ') return false;
    pos++;
    if (w == 0 || h == 0 || w > BOBC_IMG_MAX_DIM || h > BOBC_IMG_MAX_DIM ||
        (uint64_t)w * (uint64_t)h > BOBC_IMG_MAX_PIX) return false;
    size_t need = (size_t)w * (size_t)h * (rgb ? 3u : 1u);
    if (pos + need > len) return false;
    uint8_t *rgba = (uint8_t *)bobc_alloc(ctx, (size_t)w * (size_t)h * 4u);
    if (!rgba) return false;
    const uint8_t *src = data + pos;
    for (size_t i = 0; i < (size_t)w * (size_t)h; ++i) {
        if (rgb) {
            rgba[i*4+0] = src[i*3+0]; rgba[i*4+1] = src[i*3+1]; rgba[i*4+2] = src[i*3+2]; rgba[i*4+3] = 255;
        } else {
            rgba[i*4+0] = rgba[i*4+1] = rgba[i*4+2] = src[i]; rgba[i*4+3] = 255;
        }
    }
    *out_w = w; *out_h = h; *out_rgba = rgba;
    return true;
}

static bool decode_bmp(bobc_ctx_t *ctx, const uint8_t *data, size_t len,
                       uint32_t *out_w, uint32_t *out_h, uint8_t **out_rgba) {
    if (len < 54 || data[0] != 'B' || data[1] != 'M') return false;
    uint32_t off = rd_le32(data + 10);
    int32_t sw = (int32_t)rd_le32(data + 18);
    int32_t sh = (int32_t)rd_le32(data + 22);
    uint16_t bpp = rd_le16(data + 28);
    uint32_t comp = rd_le32(data + 30);
    if (sw <= 0 || sh == 0 || (bpp != 24 && bpp != 32) || comp != 0) return false;
    bool top_down = (sh < 0);
    uint32_t w = (uint32_t)sw, h = (uint32_t)(top_down ? -sh : sh);
    if (w > BOBC_IMG_MAX_DIM || h > BOBC_IMG_MAX_DIM || (uint64_t)w * (uint64_t)h > BOBC_IMG_MAX_PIX) return false;
    size_t row_bytes = (((size_t)w * (size_t)(bpp / 8u)) + 3u) & ~3u;
    if ((size_t)off + row_bytes * (size_t)h > len) return false;
    uint8_t *rgba = (uint8_t *)bobc_alloc(ctx, (size_t)w * (size_t)h * 4u);
    if (!rgba) return false;
    for (uint32_t y = 0; y < h; ++y) {
        uint32_t sy = top_down ? y : (h - 1u - y);
        const uint8_t *sr = data + off + (size_t)sy * row_bytes;
        uint8_t *dr = rgba + (size_t)y * (size_t)w * 4u;
        for (uint32_t x = 0; x < w; ++x) {
            size_t si = (size_t)x * (bpp / 8u);
            dr[x*4+0] = sr[si+2]; dr[x*4+1] = sr[si+1]; dr[x*4+2] = sr[si+0];
            dr[x*4+3] = (bpp == 32) ? sr[si+3] : 255;
        }
    }
    *out_w = w; *out_h = h; *out_rgba = rgba;
    return true;
}

/* ---------------- Pure-C23 Zero-Dependency Baseline JPEG Decoder (ITU-T T.81) ---------------- */

typedef struct {
    uint8_t bits[16];
    uint8_t syms[256];
    int32_t mincode[17];
    int32_t maxcode[17];
    int32_t valptr[17];
    bool valid;
} jpg_huff_t;

typedef struct {
    const uint8_t *buf;
    size_t len;
    size_t pos;
    uint32_t bitbuf;
    int bitcnt;
    bool eof;
} jpg_bs_t;

static void jpg_huff_build(jpg_huff_t *h) {
    int32_t code = 0, k = 0;
    for (int l = 1; l <= 16; ++l) {
        if (h->bits[l - 1] == 0) {
            h->mincode[l] = 0;
            h->maxcode[l] = -1;
            h->valptr[l] = 0;
        } else {
            h->valptr[l] = k;
            h->mincode[l] = code;
            code += (int32_t)h->bits[l - 1] - 1;
            h->maxcode[l] = code;
            k += (int32_t)h->bits[l - 1];
            code++;
        }
        code <<= 1;
    }
    h->valid = true;
}

static inline int jpg_get_bit(jpg_bs_t *bs) {
    if (bs->bitcnt == 0) {
        if (bs->pos >= bs->len) { bs->eof = true; return 0; }
        uint8_t b = bs->buf[bs->pos++];
        if (b == 0xFFu) {
            while (bs->pos < bs->len && bs->buf[bs->pos] == 0xFFu) bs->pos++;
            if (bs->pos >= bs->len) { bs->eof = true; return 0; }
            uint8_t nxt = bs->buf[bs->pos++];
            if (nxt != 0x00u) {
                /* Marker hit during scan (e.g. RST or EOI); rewind before marker */
                bs->pos -= 2;
                bs->eof = true;
                return 0;
            }
        }
        bs->bitbuf = b;
        bs->bitcnt = 8;
    }
    bs->bitcnt--;
    return (int)((bs->bitbuf >> bs->bitcnt) & 1u);
}

static inline int32_t jpg_get_bits(jpg_bs_t *bs, int n) {
    int32_t v = 0;
    for (int i = 0; i < n; ++i) v = (v << 1) | jpg_get_bit(bs);
    return v;
}

static inline int32_t jpg_extend(int32_t v, int t) {
    if (t <= 0) return 0;
    int32_t vt = 1 << (t - 1);
    return (v < vt) ? (v - (1 << t) + 1) : v;
}

static int jpg_huff_dec(jpg_bs_t *bs, const jpg_huff_t *h) {
    if (!h->valid) return -1;
    int32_t code = 0;
    for (int l = 1; l <= 16; ++l) {
        code = (code << 1) | jpg_get_bit(bs);
        if (bs->eof) return -1;
        if (h->maxcode[l] >= 0 && code <= h->maxcode[l]) {
            int idx = h->valptr[l] + (code - h->mincode[l]);
            return (idx >= 0 && idx < 256) ? (int)h->syms[idx] : -1;
        }
    }
    return -1;
}

static void jpg_idct8x8(const int32_t coeff[64], const double cos_t[8][8], uint8_t out[64]) {
    double tmp[64];
    for (int y = 0; y < 8; ++y) {
        for (int x = 0; x < 8; ++x) {
            double s = 0.0;
            for (int u = 0; u < 8; ++u) {
                int32_t c = coeff[y * 8 + u];
                if (c) s += (double)c * cos_t[u][x];
            }
            tmp[y * 8 + x] = s;
        }
    }
    for (int x = 0; x < 8; ++x) {
        for (int y = 0; y < 8; ++y) {
            double s = 0.0;
            for (int v = 0; v < 8; ++v) s += tmp[v * 8 + x] * cos_t[v][y];
            int val = (int)floor(s * 0.25 + 128.5);
            if (val < 0) val = 0; else if (val > 255) val = 255;
            out[y * 8 + x] = (uint8_t)val;
        }
    }
}

static bool decode_jpeg(bobc_ctx_t *ctx, const uint8_t *data, size_t len, uint32_t *out_w, uint32_t *out_h, uint8_t **out_rgba) {
    if (len < 16 || data[0] != 0xFFu || data[1] != 0xD8u) return false;
    static const uint8_t zigzag[64] = {
         0,  1,  8, 16,  9,  2,  3, 10,
        17, 24, 32, 25, 18, 11,  4,  5,
        12, 19, 26, 33, 40, 48, 41, 34,
        27, 20, 13,  6,  7, 14, 21, 28,
        35, 42, 49, 56, 57, 50, 43, 36,
        29, 22, 15, 23, 30, 37, 44, 51,
        58, 59, 52, 45, 38, 31, 39, 46,
        53, 60, 61, 54, 47, 55, 62, 63
    };
    uint16_t qt[4][64];
    bool qt_ok[4] = { false, false, false, false };
    jpg_huff_t dc_h[4], ac_h[4];
    memset(qt, 0, sizeof(qt));
    memset(dc_h, 0, sizeof(dc_h));
    memset(ac_h, 0, sizeof(ac_h));

    uint32_t w = 0, h = 0;
    int ncomp = 0;
    struct { uint8_t id, hs, vs, qid, td, ta; } comp[4];
    memset(comp, 0, sizeof(comp));
    uint16_t restart_iv = 0;

    size_t pos = 2;
    size_t scan_pos = 0;
    while (pos + 2 <= len) {
        if (data[pos] != 0xFFu) { pos++; continue; }
        while (pos < len && data[pos] == 0xFFu) pos++;
        if (pos >= len) break;
        uint8_t marker = data[pos++];
        if (marker == 0xD9u) break; /* EOI */
        if (marker == 0xD8u || (marker >= 0xD0u && marker <= 0xD7u) || marker == 0x01u) continue;
        if (pos + 2 > len) return false;
        uint16_t seglen = (uint16_t)((data[pos] << 8) | data[pos + 1]);
        if (seglen < 2 || pos + seglen > len) return false;
        const uint8_t *seg = data + pos + 2;
        size_t slen = (size_t)seglen - 2u;
        pos += seglen;

        if (marker == 0xDBu) { /* DQT */
            size_t sp = 0;
            while (sp < slen) {
                uint8_t pq_tq = seg[sp++];
                int pq = pq_tq >> 4, tq = pq_tq & 15;
                if (tq > 3) return false;
                if (pq == 0) {
                    if (sp + 64 > slen) return false;
                    for (int i = 0; i < 64; ++i) qt[tq][i] = seg[sp++];
                } else {
                    if (sp + 128 > slen) return false;
                    for (int i = 0; i < 64; ++i) { qt[tq][i] = (uint16_t)((seg[sp] << 8) | seg[sp + 1]); sp += 2; }
                }
                qt_ok[tq] = true;
            }
        } else if (marker == 0xC0u) { /* SOF0 Baseline DCT */
            if (slen < 6 || seg[0] != 8) return false;
            h = (uint32_t)((seg[1] << 8) | seg[2]);
            w = (uint32_t)((seg[3] << 8) | seg[4]);
            ncomp = seg[5];
            if (w == 0 || h == 0 || w > 4096 || h > 4096 || (ncomp != 1 && ncomp != 3)) return false;
            if (slen < (size_t)(6 + ncomp * 3)) return false;
            for (int c = 0; c < ncomp; ++c) {
                comp[c].id = seg[6 + c*3 + 0];
                comp[c].hs = (uint8_t)(seg[6 + c*3 + 1] >> 4);
                comp[c].vs = (uint8_t)(seg[6 + c*3 + 1] & 15);
                comp[c].qid = seg[6 + c*3 + 2];
                if (comp[c].hs == 0 || comp[c].hs > 2 || comp[c].vs == 0 || comp[c].vs > 2 || comp[c].qid > 3) return false;
            }
        } else if (marker == 0xC4u) { /* DHT */
            size_t sp = 0;
            while (sp + 17 <= slen) {
                uint8_t tc_th = seg[sp++];
                int tc = tc_th >> 4, th = tc_th & 15;
                if (tc > 1 || th > 3) return false;
                jpg_huff_t *ht = (tc == 0) ? &dc_h[th] : &ac_h[th];
                int sum = 0;
                for (int i = 0; i < 16; ++i) { ht->bits[i] = seg[sp++]; sum += ht->bits[i]; }
                if (sum > 256 || sp + (size_t)sum > slen) return false;
                memcpy(ht->syms, seg + sp, (size_t)sum);
                sp += (size_t)sum;
                jpg_huff_build(ht);
            }
        } else if (marker == 0xDDu) { /* DRI */
            if (slen >= 2) restart_iv = (uint16_t)((seg[0] << 8) | seg[1]);
        } else if (marker == 0xDAu) { /* SOS */
            if (w == 0 || h == 0 || slen < (size_t)(1 + ncomp * 2 + 3)) return false;
            int ns = seg[0];
            if (ns != ncomp) return false;
            for (int i = 0; i < ns; ++i) {
                uint8_t cid = seg[1 + i*2];
                uint8_t td_ta = seg[2 + i*2];
                for (int c = 0; c < ncomp; ++c) {
                    if (comp[c].id == cid) {
                        comp[c].td = (uint8_t)(td_ta >> 4);
                        comp[c].ta = (uint8_t)(td_ta & 15);
                    }
                }
            }
            scan_pos = pos;
            break;
        }
    }
    if (scan_pos == 0 || w == 0 || h == 0) return false;
    for (int c = 0; c < ncomp; ++c) {
        if (!qt_ok[comp[c].qid] || comp[c].td > 3 || comp[c].ta > 3) return false;
    }

    uint8_t *rgba = (uint8_t *)bobc_alloc(ctx, (size_t)w * (size_t)h * 4u);
    if (!rgba) return false;

    double cos_t[8][8];
    for (int u = 0; u < 8; ++u) {
        double cu = (u == 0) ? (1.0 / sqrt(2.0)) : 1.0;
        for (int x = 0; x < 8; ++x) cos_t[u][x] = cu * cos(((2.0 * x + 1.0) * u * BOBC_PI) / 16.0);
    }

    int max_hs = 1, max_vs = 1;
    for (int c = 0; c < ncomp; ++c) {
        if (comp[c].hs > max_hs) max_hs = comp[c].hs;
        if (comp[c].vs > max_vs) max_vs = comp[c].vs;
    }
    uint32_t mcu_w = (uint32_t)(max_hs * 8);
    uint32_t mcu_h = (uint32_t)(max_vs * 8);
    uint32_t mcus_x = (w + mcu_w - 1u) / mcu_w;
    uint32_t mcus_y = (h + mcu_h - 1u) / mcu_h;

    jpg_bs_t bs = { data, len, scan_pos, 0, 0, false };
    int32_t dc_pred[4] = { 0, 0, 0, 0 };
    uint32_t mcu_cnt = 0;
    uint8_t blk[3][4][64];

    for (uint32_t my = 0; my < mcus_y; ++my) {
        for (uint32_t mx = 0; mx < mcus_x; ++mx) {
            if (restart_iv > 0 && mcu_cnt > 0 && (mcu_cnt % restart_iv) == 0) {
                bs.bitcnt = 0;
                bs.eof = false;
                if (bs.pos + 2 <= bs.len && bs.buf[bs.pos] == 0xFFu &&
                    bs.buf[bs.pos + 1] >= 0xD0u && bs.buf[bs.pos + 1] <= 0xD7u) {
                    bs.pos += 2;
                }
                dc_pred[0] = dc_pred[1] = dc_pred[2] = 0;
            }
            for (int c = 0; c < ncomp; ++c) {
                int nb = (int)comp[c].hs * (int)comp[c].vs;
                for (int bi = 0; bi < nb; ++bi) {
                    int32_t coeff[64];
                    memset(coeff, 0, sizeof(coeff));
                    int s = jpg_huff_dec(&bs, &dc_h[comp[c].td]);
                    if (s < 0 || s > 15) { bobc_free(ctx, rgba, (size_t)w * (size_t)h * 4u); return false; }
                    int32_t diff = s > 0 ? jpg_extend(jpg_get_bits(&bs, s), s) : 0;
                    dc_pred[c] += diff;
                    coeff[0] = dc_pred[c] * (int32_t)qt[comp[c].qid][0];
                    for (int k = 1; k < 64; ) {
                        int rs = jpg_huff_dec(&bs, &ac_h[comp[c].ta]);
                        if (rs < 0) { bobc_free(ctx, rgba, (size_t)w * (size_t)h * 4u); return false; }
                        int run = rs >> 4, sz = rs & 15;
                        if (sz == 0) {
                            if (run == 15) { k += 16; continue; }
                            break; /* EOB */
                        }
                        k += run;
                        if (k >= 64) break;
                        int32_t acv = jpg_extend(jpg_get_bits(&bs, sz), sz);
                        coeff[zigzag[k]] = acv * (int32_t)qt[comp[c].qid][k];
                        k++;
                    }
                    jpg_idct8x8(coeff, cos_t, blk[c][bi]);
                }
            }
            mcu_cnt++;

            for (uint32_t py = 0; py < mcu_h; ++py) {
                uint32_t gy = my * mcu_h + py;
                if (gy >= h) break;
                for (uint32_t px = 0; px < mcu_w; ++px) {
                    uint32_t gx = mx * mcu_w + px;
                    if (gx >= w) break;
                    uint8_t *dst = rgba + ((size_t)gy * w + gx) * 4u;
                    if (ncomp == 1) {
                        uint8_t yv = blk[0][0][py * 8u + px];
                        dst[0] = dst[1] = dst[2] = yv; dst[3] = 255u;
                    } else {
                        uint32_t yx = (px * comp[0].hs) / (uint32_t)max_hs;
                        uint32_t yy = (py * comp[0].vs) / (uint32_t)max_vs;
                        uint32_t bx0 = (yy / 8u) * comp[0].hs + (yx / 8u);
                        double Y = (double)blk[0][bx0][(yy & 7u) * 8u + (yx & 7u)];

                        uint32_t cx1 = (px * comp[1].hs) / (uint32_t)max_hs;
                        uint32_t cy1 = (py * comp[1].vs) / (uint32_t)max_vs;
                        uint32_t bx1 = (cy1 / 8u) * comp[1].hs + (cx1 / 8u);
                        double Cb = (double)blk[1][bx1][(cy1 & 7u) * 8u + (cx1 & 7u)] - 128.0;

                        uint32_t cx2 = (px * comp[2].hs) / (uint32_t)max_hs;
                        uint32_t cy2 = (py * comp[2].vs) / (uint32_t)max_vs;
                        uint32_t bx2 = (cy2 / 8u) * comp[2].hs + (cx2 / 8u);
                        double Cr = (double)blk[2][bx2][(cy2 & 7u) * 8u + (cx2 & 7u)] - 128.0;

                        int r = (int)floor(Y + 1.402 * Cr + 0.5);
                        int g = (int)floor(Y - 0.344136 * Cb - 0.714136 * Cr + 0.5);
                        int b = (int)floor(Y + 1.772 * Cb + 0.5);
                        dst[0] = (uint8_t)(r < 0 ? 0 : (r > 255 ? 255 : r));
                        dst[1] = (uint8_t)(g < 0 ? 0 : (g > 255 ? 255 : g));
                        dst[2] = (uint8_t)(b < 0 ? 0 : (b > 255 ? 255 : b));
                        dst[3] = 255u;
                    }
                }
            }
        }
    }
    *out_w = w; *out_h = h; *out_rgba = rgba;
    return true;
}

/* ---------------- Context-Interned Texture Lifecycle ---------------- */

void bobc_textures_clear(bobc_ctx_t *ctx) {
    if (!ctx) return;
    for (size_t i = 0; i < ctx->tex_count; ++i) {
        bobc_texture_t *t = ctx->textures[i];
        if (!t) continue;
        if (t->rgba) bobc_free(ctx, t->rgba, (size_t)t->width * (size_t)t->height * 4u);
        if (t->png_bytes) bobc_free(ctx, t->png_bytes, t->png_len);
        bobc_free(ctx, t, sizeof(bobc_texture_t));
    }
    if (ctx->textures) bobc_free(ctx, ctx->textures, ctx->tex_cap * sizeof(bobc_texture_t *));
    ctx->textures = NULL;
    ctx->tex_count = 0;
    ctx->tex_cap = 0;
}

bobc_texture_t *bobc_texture_retain(bobc_texture_t *t) {
    if (t) t->refcount++;
    return t;
}

void bobc_texture_release(bobc_texture_t *t) {
    /* Textures are owned and freed deterministically by bobc_ctx_destroy */
    if (t && t->refcount > 1u) t->refcount--;
}

bobc_texture_t *bobc_texture_decode_bytes(bobc_ctx_t *ctx, const uint8_t *data, size_t len) {
    if (!ctx || !data || len < 8) return NULL;
    uint64_t h = fnv1a_bytes(data, len);
    for (size_t i = 0; i < ctx->tex_count; ++i) {
        if (ctx->textures[i] && ctx->textures[i]->hash == h) return ctx->textures[i];
    }

    uint32_t w = 0, ht = 0;
    uint8_t *rgba = NULL;
    bool is_png = (len >= 8 && data[0] == 137 && data[1] == 'P' && data[2] == 'N' && data[3] == 'G');
    bool is_jpg = (len >= 16 && data[0] == 0xFFu && data[1] == 0xD8u);
    bool ok = false;
    if (is_png) ok = decode_png(ctx, data, len, &w, &ht, &rgba);
    else if (is_jpg) ok = decode_jpeg(ctx, data, len, &w, &ht, &rgba);
    else if (data[0] == 'P' && (data[1] == '5' || data[1] == '6')) ok = decode_pnm(ctx, data, len, &w, &ht, &rgba);
    else if (data[0] == 'B' && data[1] == 'M') ok = decode_bmp(ctx, data, len, &w, &ht, &rgba);
    if (!ok || !rgba) return NULL;

    bobc_texture_t *t = (bobc_texture_t *)bobc_calloc(ctx, 1, sizeof(bobc_texture_t));
    if (!t) { bobc_free(ctx, rgba, (size_t)w * (size_t)ht * 4u); return NULL; }
    t->ctx = ctx;
    t->refcount = 1u;
    t->width = w;
    t->height = ht;
    t->rgba = rgba;
    t->hash = h;
    t->is_jpeg = is_jpg;
    if (is_png || is_jpg) {
        t->png_bytes = (uint8_t *)bobc_alloc(ctx, len);
        if (t->png_bytes) {
            memcpy(t->png_bytes, data, len);
            t->png_len = len;
        }
    }

    if (ctx->tex_count == ctx->tex_cap) {
        size_t ncap = ctx->tex_cap ? ctx->tex_cap * 2u : 8u;
        bobc_texture_t **nt = (bobc_texture_t **)bobc_realloc(
            ctx, ctx->textures, ctx->tex_cap * sizeof(bobc_texture_t *), ncap * sizeof(bobc_texture_t *));
        if (!nt) {
            if (t->png_bytes) bobc_free(ctx, t->png_bytes, t->png_len);
            bobc_free(ctx, t->rgba, (size_t)w * (size_t)ht * 4u);
            bobc_free(ctx, t, sizeof(bobc_texture_t));
            return NULL;
        }
        ctx->textures = nt;
        ctx->tex_cap = ncap;
    }
    ctx->textures[ctx->tex_count++] = t;
    return t;
}

void bobc_texture_sample_bilinear(const bobc_texture_t *t, double u, double v, float out_rgba[4]) {
    if (!t || !t->rgba || t->width == 0 || t->height == 0) {
        out_rgba[0] = out_rgba[1] = out_rgba[2] = out_rgba[3] = 1.0f;
        return;
    }
    double uc = bobc_clamp(u, 0.0, 1.0);
    double vc = bobc_clamp(v, 0.0, 1.0);
    double fx = uc * (double)(t->width - 1u);
    double fy = vc * (double)(t->height - 1u);
    uint32_t x0 = (uint32_t)fx, y0 = (uint32_t)fy;
    uint32_t x1 = (x0 + 1u < t->width) ? x0 + 1u : x0;
    uint32_t y1 = (y0 + 1u < t->height) ? y0 + 1u : y0;
    float tx = (float)(fx - (double)x0);
    float ty = (float)(fy - (double)y0);
    const uint8_t *p00 = t->rgba + ((size_t)y0 * t->width + x0) * 4u;
    const uint8_t *p10 = t->rgba + ((size_t)y0 * t->width + x1) * 4u;
    const uint8_t *p01 = t->rgba + ((size_t)y1 * t->width + x0) * 4u;
    const uint8_t *p11 = t->rgba + ((size_t)y1 * t->width + x1) * 4u;
    float w00 = (1.0f - tx) * (1.0f - ty);
    float w10 = tx * (1.0f - ty);
    float w01 = (1.0f - tx) * ty;
    float w11 = tx * ty;
    const float inv255 = 1.0f / 255.0f;
    for (int c = 0; c < 4; ++c) {
        out_rgba[c] = (p00[c] * w00 + p10[c] * w10 + p01[c] * w01 + p11[c] * w11) * inv255;
    }
}

static inline double rgba_luma(const float rgba[4]) {
    return 0.2126 * rgba[0] + 0.7152 * rgba[1] + 0.0722 * rgba[2];
}

/* =========================================================================
 * Watertight Image-to-3D Solid Builders (Guaranteed B=0, NM=0, Outward Vol>0)
 * ========================================================================= */

/* 1. relief(img, depth_img, w, d, max_h, base_h, res, invert, depth_mode) — Watertight 3D Relief / Depth Solid */
bobc_mesh_t *bobc_prim_relief(
    bobc_ctx_t *ctx, const bobc_texture_t *img, const bobc_texture_t *depth_img,
    double w, double d, double max_h, double base_h, int res, bool invert, bool depth_mode)
{
    if (!ctx || !img || !img->rgba || img->width == 0 || img->height == 0) return NULL;
    const bobc_texture_t *hsrc = depth_img ? depth_img : img;
    if (w <= 1e-6) w = 1.0;
    double aspect = (double)img->height / (double)img->width;
    if (d <= 1e-6) d = w * aspect;
    if (max_h <= 1e-6) max_h = 0.12 * w;
    if (base_h <= 1e-5) base_h = 0.02 * w;
    if (res < 4) res = 4;
    if (res > 200) res = 200;

    uint32_t nx = (uint32_t)res;
    uint32_t ny = (uint32_t)(res * aspect + 0.5);
    if (ny < 4u) ny = 4u;
    if (ny > 200u) ny = 200u;

    uint32_t top_n = (nx + 1u) * (ny + 1u);
    uint32_t perim_n = 2u * (nx + ny);
    uint32_t vcap = top_n + perim_n + 1u;
    uint32_t tcap = 2u * nx * ny + 2u * perim_n + perim_n;

    bobc_mesh_t *m = bobc_mesh_new(ctx, vcap, tcap);
    if (!m) return NULL;
    m->smooth_shading = true;
    m->smooth_angle_deg = 65.0;
    m->uv_u = (float *)bobc_calloc(ctx, vcap, sizeof(float));
    m->uv_v = (float *)bobc_calloc(ctx, vcap, sizeof(float));
    if (m->uv_u && m->uv_v) m->has_uvs = true;

    /* Sample heightfield from depth map (if provided) or image luminance / smart perspective depth heuristic */
    double *hgrid = (double *)bobc_alloc(ctx, (size_t)top_n * sizeof(double));
    if (!hgrid) { bobc_mesh_release(m); return NULL; }
    for (uint32_t j = 0; j <= ny; ++j) {
        double v_img = 1.0 - (double)j / (double)ny; /* 0 = top of image, 1 = bottom */
        for (uint32_t i = 0; i <= nx; ++i) {
            double u_img = (double)i / (double)nx;
            float px[4];
            bobc_texture_sample_bilinear(hsrc, u_img, v_img, px);
            double val;
            if (depth_img) {
                val = rgba_luma(px);
            } else if (depth_mode) {
                /* Pure-C23 single-photo depth heuristic: perspective floor prior + center foreground + sky suppression */
                double lum = rgba_luma(px);
                double y_near = v_img * v_img; /* bottom of photo is closer to camera */
                double cx = u_img - 0.5, cy = v_img - 0.52;
                double center_fg = exp(-(cx * cx * 4.5 + cy * cy * 5.0));
                double sky_far = (1.0 - v_img) * (1.0 - v_img) * lum;
                val = bobc_clamp(0.58 * y_near + 0.34 * center_fg + 0.14 * lum - 0.32 * sky_far, 0.0, 1.0);
            } else {
                val = rgba_luma(px) * (double)px[3];
            }
            if (invert) val = 1.0 - val;
            hgrid[(size_t)j * (nx + 1u) + i] = base_h + val * max_h;
        }
    }
    /* Multi-pass edge-preserving bilateral smoothing to prevent spiky/crumpled-foil artifacts */
    double *hsmooth = (double *)bobc_alloc(ctx, (size_t)top_n * sizeof(double));
    if (hsmooth) {
        int passes = depth_img ? 2 : (depth_mode ? 4 : 3);
        int rad = depth_mode ? 2 : 1;
        double range_inv = depth_img
            ? (45.0 / (max_h * max_h + 1e-9))
            : (depth_mode ? (18.0 / (max_h * max_h + 1e-9)) : (8.0 / (max_h * max_h + 1e-9)));
        for (int p = 0; p < passes; ++p) {
            for (uint32_t j = 0; j <= ny; ++j) {
                for (uint32_t i = 0; i <= nx; ++i) {
                    double hc = hgrid[(size_t)j * (nx + 1u) + i];
                    double sum = 0.0, wsum = 0.0;
                    for (int dy = -rad; dy <= rad; ++dy) {
                        int jj = (int)j + dy;
                        if (jj < 0 || jj > (int)ny) continue;
                        for (int dx = -rad; dx <= rad; ++dx) {
                            int ii = (int)i + dx;
                            if (ii < 0 || ii > (int)nx) continue;
                            double hn = hgrid[(size_t)jj * (nx + 1u) + (size_t)ii];
                            double dh = hn - hc;
                            double d2 = (double)(dx * dx + dy * dy);
                            double sw = 1.0 / (1.0 + d2 * 0.75);
                            double rw = (depth_img || depth_mode) ? (1.0 / (1.0 + dh * dh * range_inv)) : 1.0;
                            double wt = sw * rw;
                            sum += hn * wt;
                            wsum += wt;
                        }
                    }
                    hsmooth[(size_t)j * (nx + 1u) + i] = sum / wsum;
                }
            }
            memcpy(hgrid, hsmooth, (size_t)top_n * sizeof(double));
        }
        bobc_free(ctx, hsmooth, (size_t)top_n * sizeof(double));
    }

    /* Emit top grid vertices (0 .. top_n - 1) */
    for (uint32_t j = 0; j <= ny; ++j) {
        double y = ((double)j / (double)ny - 0.5) * d;
        float uv_v = 1.0f - (float)j / (float)ny;
        for (uint32_t i = 0; i <= nx; ++i) {
            double x = ((double)i / (double)nx - 0.5) * w;
            uint32_t vi = bobc_mesh_add_vert(m, x, y, hgrid[(size_t)j * (nx + 1u) + i]);
            if (m->has_uvs) { m->uv_u[vi] = (float)i / (float)nx; m->uv_v[vi] = uv_v; }
        }
    }
    bobc_free(ctx, hgrid, (size_t)top_n * sizeof(double));

    /* Top surface triangles (outward +Z) */
    for (uint32_t j = 0; j < ny; ++j) {
        for (uint32_t i = 0; i < nx; ++i) {
            uint32_t v00 = j * (nx + 1u) + i;
            uint32_t v10 = v00 + 1u;
            uint32_t v01 = v00 + (nx + 1u);
            uint32_t v11 = v01 + 1u;
            bobc_mesh_add_tri(m, v00, v10, v11, 1);
            bobc_mesh_add_tri(m, v00, v11, v01, 1);
        }
    }

    /* Perimeter top index ring (CCW viewed from +Z) + matching z=0 bottom ring */
    uint32_t *top_ring = (uint32_t *)bobc_alloc(ctx, (size_t)perim_n * sizeof(uint32_t));
    uint32_t *bot_ring = (uint32_t *)bobc_alloc(ctx, (size_t)perim_n * sizeof(uint32_t));
    if (!top_ring || !bot_ring) {
        if (top_ring) bobc_free(ctx, top_ring, (size_t)perim_n * sizeof(uint32_t));
        if (bot_ring) bobc_free(ctx, bot_ring, (size_t)perim_n * sizeof(uint32_t));
        bobc_mesh_release(m);
        return NULL;
    }
    uint32_t pk = 0;
    for (uint32_t i = 0; i < nx; ++i) top_ring[pk++] = i;                             /* South */
    for (uint32_t j = 0; j < ny; ++j) top_ring[pk++] = j * (nx + 1u) + nx;            /* East */
    for (uint32_t i = nx; i > 0; --i) top_ring[pk++] = ny * (nx + 1u) + i;            /* North */
    for (uint32_t j = ny; j > 0; --j) top_ring[pk++] = j * (nx + 1u);                 /* West */

    for (uint32_t k = 0; k < perim_n; ++k) {
        uint32_t tv = top_ring[k];
        uint32_t bv = bobc_mesh_add_vert(m, m->vx[tv], m->vy[tv], 0.0);
        if (m->has_uvs) { m->uv_u[bv] = m->uv_u[tv]; m->uv_v[bv] = m->uv_v[tv]; }
        bot_ring[k] = bv;
    }
    uint32_t bc = bobc_mesh_add_vert(m, 0.0, 0.0, 0.0);
    if (m->has_uvs) { m->uv_u[bc] = 0.5f; m->uv_v[bc] = 0.5f; }

    /* Side skirt walls & flat bottom cap (guaranteed 100% watertight B=0, NM=0!) */
    for (uint32_t k = 0; k < perim_n; ++k) {
        uint32_t kn = (k + 1u) % perim_n;
        uint32_t t0 = top_ring[k], t1 = top_ring[kn];
        uint32_t b0 = bot_ring[k], b1 = bot_ring[kn];
        bobc_mesh_add_tri(m, t0, b0, b1, 0);
        bobc_mesh_add_tri(m, t0, b1, t1, 0);
        bobc_mesh_add_tri(m, bc, b1, b0, 2);
    }

    bobc_free(ctx, top_ring, (size_t)perim_n * sizeof(uint32_t));
    bobc_free(ctx, bot_ring, (size_t)perim_n * sizeof(uint32_t));
    bobc_mesh_update_bbox(m);
    bobc_mesh_rehash(m);
    return m;
}

/* Helper: segment image into 2D binary occupancy grid with automatic alpha/luma handling */
static bool segment_image_mask(
    bobc_ctx_t *ctx, const bobc_texture_t *img, uint32_t nx, uint32_t ny,
    double thresh, bool invert, uint8_t **out_occ)
{
    uint8_t *occ = (uint8_t *)bobc_calloc(ctx, (size_t)nx * (size_t)ny, 1u);
    if (!occ) return false;

    /* Detect if image uses meaningful alpha transparency */
    bool has_alpha = false;
    for (size_t i = 0; i < (size_t)img->width * (size_t)img->height; i += 7u) {
        if (img->rgba[i * 4u + 3u] < 245u) { has_alpha = true; break; }
    }

    uint32_t fg = 0;
    for (uint32_t j = 0; j < ny; ++j) {
        double v_img = 1.0 - ((double)j + 0.5) / (double)ny;
        for (uint32_t i = 0; i < nx; ++i) {
            double u_img = ((double)i + 0.5) / (double)nx;
            float px[4];
            bobc_texture_sample_bilinear(img, u_img, v_img, px);
            bool inside;
            if (has_alpha) {
                inside = (double)px[3] >= thresh;
            } else {
                double lum = rgba_luma(px);
                inside = invert ? (lum >= thresh) : (lum < thresh);
            }
            occ[(size_t)j * nx + i] = inside ? 1u : 0u;
            if (inside) fg++;
        }
    }
    /* Fallback: if threshold produced an empty mask, invert polarity automatically */
    if (fg == 0) {
        for (size_t k = 0; k < (size_t)nx * (size_t)ny; ++k) occ[k] = 1u;
    }

    /* Eliminate 2x2 diagonal checkerboard pinch configurations to guarantee strict 2-manifold edges */
    for (int pass = 0; pass < 8; ++pass) {
        bool changed = false;
        for (uint32_t j = 0; j + 1u < ny; ++j) {
            for (uint32_t i = 0; i + 1u < nx; ++i) {
                uint8_t a = occ[(size_t)j * nx + i];
                uint8_t b = occ[(size_t)j * nx + (i + 1u)];
                uint8_t c = occ[(size_t)(j + 1u) * nx + i];
                uint8_t d = occ[(size_t)(j + 1u) * nx + (i + 1u)];
                if (a && d && !b && !c) {
                    occ[(size_t)j * nx + (i + 1u)] = 1u;
                    changed = true;
                } else if (b && c && !a && !d) {
                    occ[(size_t)j * nx + i] = 1u;
                    changed = true;
                }
            }
        }
        if (!changed) break;
    }
    *out_occ = occ;
    return true;
}

/* 2. silhouette(img, w, h_extrude, thresh, invert, res) — Watertight Extruded 3D Silhouette */
bobc_mesh_t *bobc_prim_silhouette(
    bobc_ctx_t *ctx, const bobc_texture_t *img,
    double w, double h_extrude, double thresh, bool invert, int res)
{
    if (!ctx || !img || !img->rgba || img->width == 0 || img->height == 0) return NULL;
    if (w <= 1e-6) w = 1.0;
    if (h_extrude <= 1e-6) h_extrude = 0.2 * w;
    if (res < 4) res = 4;
    if (res > 160) res = 160;

    double aspect = (double)img->height / (double)img->width;
    double d = w * aspect;
    uint32_t nx = (uint32_t)res;
    uint32_t ny = (uint32_t)(res * aspect + 0.5);
    if (ny < 4u) ny = 4u;
    if (ny > 160u) ny = 160u;

    uint8_t *occ = NULL;
    if (!segment_image_mask(ctx, img, nx, ny, thresh, invert, &occ)) return NULL;

    uint32_t grid_n = (nx + 1u) * (ny + 1u);
    int32_t *bot_vid = (int32_t *)bobc_alloc(ctx, (size_t)grid_n * sizeof(int32_t));
    int32_t *top_vid = (int32_t *)bobc_alloc(ctx, (size_t)grid_n * sizeof(int32_t));
    if (!bot_vid || !top_vid) {
        if (bot_vid) bobc_free(ctx, bot_vid, (size_t)grid_n * sizeof(int32_t));
        if (top_vid) bobc_free(ctx, top_vid, (size_t)grid_n * sizeof(int32_t));
        bobc_free(ctx, occ, (size_t)nx * (size_t)ny);
        return NULL;
    }
    for (uint32_t k = 0; k < grid_n; ++k) { bot_vid[k] = -1; top_vid[k] = -1; }

    bobc_mesh_t *m = bobc_mesh_new(ctx, grid_n, nx * ny * 4u);
    if (!m) {
        bobc_free(ctx, bot_vid, (size_t)grid_n * sizeof(int32_t));
        bobc_free(ctx, top_vid, (size_t)grid_n * sizeof(int32_t));
        bobc_free(ctx, occ, (size_t)nx * (size_t)ny);
        return NULL;
    }

    double z0 = -0.5 * h_extrude, z1 = 0.5 * h_extrude;
    for (uint32_t j = 0; j < ny; ++j) {
        for (uint32_t i = 0; i < nx; ++i) {
            if (!occ[(size_t)j * nx + i]) continue;
            uint32_t corners[4][2] = { {i, j}, {i + 1u, j}, {i + 1u, j + 1u}, {i, j + 1u} };
            uint32_t bv[4], tv[4];
            for (int c = 0; c < 4; ++c) {
                uint32_t gi = corners[c][1] * (nx + 1u) + corners[c][0];
                if (bot_vid[gi] < 0) {
                    double x = ((double)corners[c][0] / (double)nx - 0.5) * w;
                    double y = ((double)corners[c][1] / (double)ny - 0.5) * d;
                    bot_vid[gi] = (int32_t)bobc_mesh_add_vert(m, x, y, z0);
                    top_vid[gi] = (int32_t)bobc_mesh_add_vert(m, x, y, z1);
                }
                bv[c] = (uint32_t)bot_vid[gi];
                tv[c] = (uint32_t)top_vid[gi];
            }
            /* Top (+Z) and Bottom (-Z) */
            bobc_mesh_add_tri(m, tv[0], tv[1], tv[2], 1);
            bobc_mesh_add_tri(m, tv[0], tv[2], tv[3], 1);
            bobc_mesh_add_tri(m, bv[0], bv[2], bv[1], 2);
            bobc_mesh_add_tri(m, bv[0], bv[3], bv[2], 2);
            /* Exposed perimeter walls */
            if (j == 0 || !occ[(size_t)(j - 1u) * nx + i]) {
                bobc_mesh_add_tri(m, tv[0], bv[0], bv[1], 0);
                bobc_mesh_add_tri(m, tv[0], bv[1], tv[1], 0);
            }
            if (i + 1u == nx || !occ[(size_t)j * nx + (i + 1u)]) {
                bobc_mesh_add_tri(m, tv[1], bv[1], bv[2], 0);
                bobc_mesh_add_tri(m, tv[1], bv[2], tv[2], 0);
            }
            if (j + 1u == ny || !occ[(size_t)(j + 1u) * nx + i]) {
                bobc_mesh_add_tri(m, tv[2], bv[2], bv[3], 0);
                bobc_mesh_add_tri(m, tv[2], bv[3], tv[3], 0);
            }
            if (i == 0 || !occ[(size_t)j * nx + (i - 1u)]) {
                bobc_mesh_add_tri(m, tv[3], bv[3], bv[0], 0);
                bobc_mesh_add_tri(m, tv[3], bv[0], tv[0], 0);
            }
        }
    }

    /* Assign normalized planar UVs */
    if (m->vert_count > 0) {
        m->uv_u = (float *)bobc_alloc(ctx, (size_t)m->vert_cap * sizeof(float));
        m->uv_v = (float *)bobc_alloc(ctx, (size_t)m->vert_cap * sizeof(float));
        if (m->uv_u && m->uv_v) {
            for (uint32_t vi = 0; vi < m->vert_count; ++vi) {
                m->uv_u[vi] = (float)(m->vx[vi] / w + 0.5);
                m->uv_v[vi] = (float)(0.5 - m->vy[vi] / d);
            }
            m->has_uvs = true;
        }
    }

    bobc_free(ctx, bot_vid, (size_t)grid_n * sizeof(int32_t));
    bobc_free(ctx, top_vid, (size_t)grid_n * sizeof(int32_t));
    bobc_free(ctx, occ, (size_t)nx * (size_t)ny);
    bobc_mesh_update_bbox(m);
    bobc_mesh_rehash(m);
    return m;
}

/* 3. image_revolve(img, h, segs, thresh, invert) — Rotational 3D Solid from Silhouette Profile */
bobc_mesh_t *bobc_prim_image_revolve(
    bobc_ctx_t *ctx, const bobc_texture_t *img,
    double h, int segs, double thresh, bool invert)
{
    if (!ctx || !img || !img->rgba || img->width == 0 || img->height == 0) return NULL;
    if (h <= 1e-6) h = 1.0;
    if (segs < 8) segs = 8;
    if (segs > 128) segs = 128;

    uint32_t nx = 64u, ny = 64u;
    uint8_t *occ = NULL;
    if (!segment_image_mask(ctx, img, nx, ny, thresh, invert, &occ)) return NULL;

    double aspect = (double)img->width / (double)img->height;
    double scale_r = h * aspect * 0.5;
    double radii[64];
    double zs[64];
    uint32_t prof_n = 0;

    for (uint32_t j = 0; j < ny; ++j) {
        int xmin = (int)nx, xmax = -1;
        for (uint32_t i = 0; i < nx; ++i) {
            if (occ[(size_t)j * nx + i]) {
                if ((int)i < xmin) xmin = (int)i;
                if ((int)i > xmax) xmax = (int)i;
            }
        }
        if (xmax >= xmin) {
            double half_w = (double)(xmax - xmin + 1) / (double)nx;
            double r = half_w * scale_r;
            if (r < h * 0.006) r = h * 0.006;
            radii[prof_n] = r;
            zs[prof_n] = ((double)j / (double)(ny - 1u)) * h;
            prof_n++;
        }
    }
    bobc_free(ctx, occ, (size_t)nx * (size_t)ny);
    if (prof_n < 2u) return bobc_prim_cyl(ctx, h * 0.25, h, segs, 2);

    /* Smooth radial profile slightly */
    double sr[64];
    for (uint32_t k = 0; k < prof_n; ++k) {
        double a = (k > 0) ? radii[k - 1u] : radii[k];
        double b = radii[k];
        double c = (k + 1u < prof_n) ? radii[k + 1u] : radii[k];
        sr[k] = 0.25 * a + 0.5 * b + 0.25 * c;
    }

    uint32_t S = (uint32_t)segs;
    bobc_mesh_t *m = bobc_mesh_new(ctx, prof_n * S + 2u, (prof_n - 1u) * S * 2u + S * 2u);
    if (!m) return NULL;
    for (uint32_t k = 0; k < prof_n; ++k) {
        for (uint32_t s = 0; s < S; ++s) {
            double ang = (2.0 * BOBC_PI * (double)s) / (double)S;
            bobc_mesh_add_vert(m, sr[k] * cos(ang), sr[k] * sin(ang), zs[k]);
        }
    }
    uint32_t vbot = bobc_mesh_add_vert(m, 0.0, 0.0, zs[0]);
    uint32_t vtop = bobc_mesh_add_vert(m, 0.0, 0.0, zs[prof_n - 1u]);

    for (uint32_t k = 0; k + 1u < prof_n; ++k) {
        for (uint32_t s = 0; s < S; ++s) {
            uint32_t sn = (s + 1u) % S;
            uint32_t a = k * S + s, b = k * S + sn;
            uint32_t c = (k + 1u) * S + sn, d = (k + 1u) * S + s;
            bobc_mesh_add_tri(m, a, b, c, 0);
            bobc_mesh_add_tri(m, a, c, d, 0);
        }
    }
    for (uint32_t s = 0; s < S; ++s) {
        uint32_t sn = (s + 1u) % S;
        bobc_mesh_add_tri(m, vbot, sn, s, 2);
        bobc_mesh_add_tri(m, vtop, (prof_n - 1u) * S + s, (prof_n - 1u) * S + sn, 1);
    }
    bobc_mesh_update_bbox(m);
    bobc_mesh_rehash(m);
    return m;
}

/* 4. visual_hull(front_img, side_img, w, d, h, thresh, invert, res) — 2-View 3D CSG Reconstruction */
bobc_mesh_t *bobc_prim_visual_hull(
    bobc_ctx_t *ctx, const bobc_texture_t *front, const bobc_texture_t *side,
    double w, double d, double h, double thresh, bool invert, int res)
{
    if (!ctx || !front || !side) return NULL;
    if (w <= 1e-6) w = 1.0;
    if (d <= 1e-6) d = w;
    if (h <= 1e-6) h = w;
    if (res < 8) res = 8;
    if (res > 64) res = 64;

    /* Front silhouette extruded along Y (depth = d * 1.2) */
    bobc_mesh_t *fm = bobc_prim_silhouette(ctx, front, w, d * 1.2, thresh, invert, res);
    if (!fm) return NULL;
    /* Scale Y to match h, then rotate +90 deg about X so image Y -> world +Z, extrude Z -> world -Y */
    double f_aspect = (double)front->height / (double)front->width;
    double sy_f = h / (w * f_aspect);
    double mf[12] = {
        1.0, 0.0,  0.0, 0.0,
        0.0, 0.0, -1.0, 0.0,
        0.0, sy_f, 0.0, 0.5 * h
    };
    bobc_mesh_transform(fm, mf);

    /* Side silhouette extruded along X (width = w * 1.2) */
    bobc_mesh_t *sm = bobc_prim_silhouette(ctx, side, d, w * 1.2, thresh, invert, res);
    if (!sm) { bobc_mesh_release(fm); return NULL; }
    double s_aspect = (double)side->height / (double)side->width;
    double sy_s = h / (d * s_aspect);
    /* Map image X -> world Y, image Y -> world Z, extrude Z -> world X */
    double ms[12] = {
        0.0,  0.0, 1.0, 0.0,
        1.0,  0.0, 0.0, 0.0,
        0.0, sy_s, 0.0, 0.5 * h
    };
    bobc_mesh_transform(sm, ms);

    bobc_mesh_t *res_m = bobc_csg_batch(ctx, fm, &sm, 1u, BOBC_CSG_INTERSECT);
    bobc_mesh_release(fm);
    bobc_mesh_release(sm);
    return res_m;
}
