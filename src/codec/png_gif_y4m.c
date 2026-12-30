#include "core/internal.h"

/* =========================================================================
 * Zero-Dependency Pure C23 Image & Video Encoders: PNG, Animated GIF89a, Y4M
 * ========================================================================= */

static uint32_t crc32_update(uint32_t crc, const uint8_t *data, size_t len) {
    static uint32_t tab[256];
    static bool tab_init = false;
    if (!tab_init) {
        for (uint32_t n = 0; n < 256u; ++n) {
            uint32_t c = n;
            for (int k = 0; k < 8; ++k) c = (c & 1u) ? (0xEDB88320u ^ (c >> 1)) : (c >> 1);
            tab[n] = c;
        }
        tab_init = true;
    }
    uint32_t c = crc ^ 0xFFFFFFFFu;
    for (size_t i = 0; i < len; ++i) {
        c = tab[(c ^ data[i]) & 0xFFu] ^ (c >> 8);
    }
    return c ^ 0xFFFFFFFFu;
}

static void write_be32(uint8_t dst[4], uint32_t v) {
    dst[0] = (uint8_t)((v >> 24) & 0xFFu);
    dst[1] = (uint8_t)((v >> 16) & 0xFFu);
    dst[2] = (uint8_t)((v >> 8) & 0xFFu);
    dst[3] = (uint8_t)(v & 0xFFu);
}

static bobc_status_t png_write_chunk(bobc_writer_t *w, const char type[4], const uint8_t *data, uint32_t len) {
    uint8_t hdr[8];
    write_be32(hdr, len);
    memcpy(hdr + 4, type, 4);
    bobc_status_t st = bobc_writer_write_all(w, hdr, 8);
    if (st != BOBC_OK) return st;
    uint32_t crc = crc32_update(0u, (const uint8_t *)type, 4);
    if (len > 0) {
        st = bobc_writer_write_all(w, data, len);
        if (st != BOBC_OK) return st;
        crc = crc32_update(crc, data, len);
    }
    uint8_t cbuf[4];
    write_be32(cbuf, crc);
    return bobc_writer_write_all(w, cbuf, 4);
}

bobc_status_t bobc_encode_png_rgba8(
    bobc_ctx_t *ctx, const uint8_t *rgba, uint32_t w, uint32_t h, bobc_writer_t *writer)
{
    if (!rgba || !writer || w == 0 || h == 0) return BOBC_ERR_INVALID_ARG;
    static const uint8_t SIG[8] = { 137, 80, 78, 71, 13, 10, 26, 10 };
    bobc_status_t st = bobc_writer_write_all(writer, SIG, 8);
    if (st != BOBC_OK) return st;

    uint8_t ihdr[13];
    write_be32(ihdr + 0, w);
    write_be32(ihdr + 4, h);
    ihdr[8] = 8;  /* bit depth */
    ihdr[9] = 6;  /* RGBA */
    ihdr[10] = 0; ihdr[11] = 0; ihdr[12] = 0;
    if ((st = png_write_chunk(writer, "IHDR", ihdr, 13)) != BOBC_OK) return st;

    /* Stream raw scanlines directly into stored zlib blocks (zero extra raw buffer!) */
    size_t row_bytes = (size_t)w * 4u + 1u;
    size_t raw_len = 0;
    if (!bobc_checked_mul_sz(row_bytes, h, &raw_len)) return BOBC_ERR_OVERFLOW;
    size_t nblocks = (raw_len + 65534u) / 65535u;
    size_t zcap = 2u + raw_len + nblocks * 5u + 4u;
    uint8_t *zbuf = (uint8_t *)bobc_alloc(ctx, zcap);
    if (!zbuf) return BOBC_ERR_OOM;

    size_t zp = 0;
    zbuf[zp++] = 0x78u; /* zlib CMF */
    zbuf[zp++] = 0x01u; /* zlib FLG */

    uint32_t s1 = 1u, s2 = 0u;
    size_t rem_total = raw_len;
    size_t blk_rem = 0;
    size_t adler_cnt = 0;

    for (uint32_t y = 0; y < h; ++y) {
        /* 1 filter byte (0 = None) + w*4 RGBA bytes */
        const uint8_t *src_row = rgba + (size_t)y * (size_t)w * 4u;
        size_t row_pos = 0;
        while (row_pos < row_bytes) {
            if (blk_rem == 0) {
                size_t chunk = rem_total < 65535u ? rem_total : 65535u;
                zbuf[zp++] = (chunk == rem_total) ? 1u : 0u;
                uint16_t len16 = (uint16_t)chunk;
                uint16_t nlen16 = (uint16_t)(~len16);
                zbuf[zp++] = (uint8_t)(len16 & 0xFFu);
                zbuf[zp++] = (uint8_t)(len16 >> 8);
                zbuf[zp++] = (uint8_t)(nlen16 & 0xFFu);
                zbuf[zp++] = (uint8_t)(nlen16 >> 8);
                blk_rem = chunk;
            }
            if (row_pos == 0) {
                zbuf[zp++] = 0u;
                s2 += s1; /* s1 += 0 */
                if (++adler_cnt >= 5552u) { s1 %= 65521u; s2 %= 65521u; adler_cnt = 0; }
                row_pos = 1u;
                blk_rem--;
                rem_total--;
                continue;
            }
            size_t avail_row = row_bytes - row_pos;
            size_t take = avail_row < blk_rem ? avail_row : blk_rem;
            const uint8_t *p = src_row + (row_pos - 1u);
            memcpy(zbuf + zp, p, take);
            zp += take;
            /* Batched Adler32 over `take` bytes */
            size_t off_k = 0;
            while (off_k < take) {
                size_t nmax = 5552u - adler_cnt;
                size_t step = (take - off_k) < nmax ? (take - off_k) : nmax;
                const uint8_t *q = p + off_k;
                size_t k = 0;
                for (; k + 4u <= step; k += 4u) {
                    s1 += q[k];     s2 += s1;
                    s1 += q[k + 1]; s2 += s1;
                    s1 += q[k + 2]; s2 += s1;
                    s1 += q[k + 3]; s2 += s1;
                }
                for (; k < step; ++k) {
                    s1 += q[k]; s2 += s1;
                }
                adler_cnt += step;
                if (adler_cnt >= 5552u) { s1 %= 65521u; s2 %= 65521u; adler_cnt = 0; }
                off_k += step;
            }
            row_pos += take;
            blk_rem -= take;
            rem_total -= take;
        }
    }
    s1 %= 65521u;
    s2 %= 65521u;
    uint32_t adler = (s2 << 16) | s1;
    write_be32(zbuf + zp, adler);
    zp += 4u;

    st = png_write_chunk(writer, "IDAT", zbuf, (uint32_t)zp);
    bobc_free(ctx, zbuf, zcap);
    if (st != BOBC_OK) return st;
    return png_write_chunk(writer, "IEND", NULL, 0);
}

/* =========================================================================
 * Animated GIF89a Encoder (256-color RGB332 palette + uncompressed clear-code LZW)
 * ========================================================================= */

bobc_status_t bobc_encode_gif_rgba8(
    bobc_ctx_t *ctx, const uint8_t *const *frames, uint32_t n_frames,
    uint32_t w, uint32_t h, uint32_t delay_cs, bobc_writer_t *writer)
{
    (void)ctx;
    if (!frames || n_frames == 0 || !writer || w == 0 || h == 0) return BOBC_ERR_INVALID_ARG;
    uint8_t hdr[13] = { 'G','I','F','8','9','a', 0,0, 0,0, 0xF7u, 0, 0 };
    bobc_write_le16(hdr + 6, (uint16_t)w);
    bobc_write_le16(hdr + 8, (uint16_t)h);
    bobc_status_t st = bobc_writer_write_all(writer, hdr, 13);
    if (st != BOBC_OK) return st;

    /* Global 256-color RGB332 palette */
    uint8_t pal[768];
    for (int i = 0; i < 256; ++i) {
        pal[i * 3 + 0] = (uint8_t)(((i >> 5) & 7) * 36);
        pal[i * 3 + 1] = (uint8_t)(((i >> 2) & 7) * 36);
        pal[i * 3 + 2] = (uint8_t)((i & 3) * 85);
    }
    if ((st = bobc_writer_write_all(writer, pal, 768)) != BOBC_OK) return st;

    /* NETSCAPE2.0 infinite loop application extension */
    if (n_frames > 1) {
        static const uint8_t LOOP_EXT[19] = {
            0x21, 0xFF, 0x0B, 'N','E','T','S','C','A','P','E','2','.','0',
            0x03, 0x01, 0x00, 0x00, 0x00
        };
        if ((st = bobc_writer_write_all(writer, LOOP_EXT, sizeof(LOOP_EXT))) != BOBC_OK) return st;
    }

    for (uint32_t f = 0; f < n_frames; ++f) {
        uint8_t gce[8] = { 0x21, 0xF9, 0x04, 0x04, 0, 0, 0, 0 };
        bobc_write_le16(gce + 4, (uint16_t)(delay_cs ? delay_cs : 4u));
        if ((st = bobc_writer_write_all(writer, gce, 8)) != BOBC_OK) return st;

        uint8_t idesc[10] = { 0x2C, 0,0, 0,0, 0,0, 0,0, 0x00 };
        bobc_write_le16(idesc + 5, (uint16_t)w);
        bobc_write_le16(idesc + 7, (uint16_t)h);
        if ((st = bobc_writer_write_all(writer, idesc, 10)) != BOBC_OK) return st;

        /* Valid GIF LZW stream using 9-bit codes with periodic Clear (256) so table never overflows 512 */
        uint8_t min_code = 8u;
        if ((st = bobc_writer_write_all(writer, &min_code, 1)) != BOBC_OK) return st;

        uint8_t sub[256];
        uint32_t sub_len = 0;
        uint32_t bitbuf = 0;
        int bitcnt = 0;
        uint32_t since_clear = 0;

        const uint8_t *rgba = frames[f];
        size_t npix = (size_t)w * h;

        /* Emit initial Clear code (256) in 9 bits */
        bitbuf |= (256u << bitcnt); bitcnt += 9;
        for (size_t i = 0; i < npix; ++i) {
            uint8_t r = rgba[i * 4 + 0] >> 5;
            uint8_t g = rgba[i * 4 + 1] >> 5;
            uint8_t b = rgba[i * 4 + 2] >> 6;
            uint32_t code = (uint32_t)((r << 5) | (g << 2) | b);

            bitbuf |= (code << bitcnt); bitcnt += 9;
            if (++since_clear >= 250u) {
                while (bitcnt >= 8) {
                    sub[sub_len++] = (uint8_t)(bitbuf & 0xFFu);
                    bitbuf >>= 8; bitcnt -= 8;
                    if (sub_len == 255u) {
                        uint8_t bl = 255u;
                        bobc_writer_write_all(writer, &bl, 1);
                        bobc_writer_write_all(writer, sub, 255u);
                        sub_len = 0;
                    }
                }
                bitbuf |= (256u << bitcnt); bitcnt += 9;
                since_clear = 0;
            }
            while (bitcnt >= 8) {
                sub[sub_len++] = (uint8_t)(bitbuf & 0xFFu);
                bitbuf >>= 8; bitcnt -= 8;
                if (sub_len == 255u) {
                    uint8_t bl = 255u;
                    bobc_writer_write_all(writer, &bl, 1);
                    bobc_writer_write_all(writer, sub, 255u);
                    sub_len = 0;
                }
            }
        }
        /* Emit EOI code (257) */
        bitbuf |= (257u << bitcnt); bitcnt += 9;
        while (bitcnt > 0) {
            sub[sub_len++] = (uint8_t)(bitbuf & 0xFFu);
            bitbuf >>= 8; bitcnt -= 8;
            if (sub_len == 255u) {
                uint8_t bl = 255u;
                bobc_writer_write_all(writer, &bl, 1);
                bobc_writer_write_all(writer, sub, 255u);
                sub_len = 0;
            }
        }
        if (sub_len > 0) {
            uint8_t bl = (uint8_t)sub_len;
            bobc_writer_write_all(writer, &bl, 1);
            bobc_writer_write_all(writer, sub, sub_len);
        }
        uint8_t zero = 0u;
        if ((st = bobc_writer_write_all(writer, &zero, 1)) != BOBC_OK) return st;
    }

    uint8_t trailer = 0x3Bu;
    return bobc_writer_write_all(writer, &trailer, 1);
}

/* =========================================================================
 * YUV4MPEG2 (.y4m) Raw Video Encoder (4:2:0)
 * ========================================================================= */

bobc_status_t bobc_encode_y4m_rgba8(
    bobc_ctx_t *ctx, const uint8_t *const *frames, uint32_t n_frames,
    uint32_t w, uint32_t h, double fps, bobc_writer_t *writer)
{
    if (!frames || n_frames == 0 || !writer || w < 2 || h < 2) return BOBC_ERR_INVALID_ARG;
    uint32_t ew = w & ~1u, eh = h & ~1u;
    int ifps = (int)(fps + 0.5); if (ifps < 1) ifps = 30;
    char hdr[128];
    snprintf(hdr, sizeof(hdr), "YUV4MPEG2 W%u H%u F%d:1 Ip A1:1 C420\n", ew, eh, ifps);
    bobc_status_t st = bobc_writer_write_all(writer, (const uint8_t *)hdr, strlen(hdr));
    if (st != BOBC_OK) return st;

    size_t ysz = (size_t)ew * eh;
    size_t uvsz = (size_t)(ew / 2u) * (eh / 2u);
    uint8_t *ybuf = (uint8_t *)bobc_alloc(ctx, ysz);
    uint8_t *ubuf = (uint8_t *)bobc_alloc(ctx, uvsz);
    uint8_t *vbuf = (uint8_t *)bobc_alloc(ctx, uvsz);
    if (!ybuf || !ubuf || !vbuf) {
        if (ybuf) bobc_free(ctx, ybuf, ysz);
        if (ubuf) bobc_free(ctx, ubuf, uvsz);
        if (vbuf) bobc_free(ctx, vbuf, uvsz);
        return BOBC_ERR_OOM;
    }

    for (uint32_t f = 0; f < n_frames; ++f) {
        const uint8_t *rgba = frames[f];
        if ((st = bobc_writer_write_all(writer, (const uint8_t *)"FRAME\n", 6)) != BOBC_OK) break;
        for (uint32_t y = 0; y < eh; ++y) {
            for (uint32_t x = 0; x < ew; ++x) {
                const uint8_t *p = rgba + ((size_t)y * w + x) * 4u;
                int Y = (66 * p[0] + 129 * p[1] + 25 * p[2] + 128) >> 8;
                ybuf[y * ew + x] = (uint8_t)(Y + 16);
            }
        }
        for (uint32_t y = 0; y < eh; y += 2) {
            for (uint32_t x = 0; x < ew; x += 2) {
                const uint8_t *p = rgba + ((size_t)y * w + x) * 4u;
                int U = ((-38 * p[0] - 74 * p[1] + 112 * p[2] + 128) >> 8) + 128;
                int V = ((112 * p[0] - 94 * p[1] - 18 * p[2] + 128) >> 8) + 128;
                size_t ui = (size_t)(y / 2) * (ew / 2) + (x / 2);
                ubuf[ui] = (uint8_t)(U < 0 ? 0 : (U > 255 ? 255 : U));
                vbuf[ui] = (uint8_t)(V < 0 ? 0 : (V > 255 ? 255 : V));
            }
        }
        if ((st = bobc_writer_write_all(writer, ybuf, ysz)) != BOBC_OK) break;
        if ((st = bobc_writer_write_all(writer, ubuf, uvsz)) != BOBC_OK) break;
        if ((st = bobc_writer_write_all(writer, vbuf, uvsz)) != BOBC_OK) break;
    }

    bobc_free(ctx, ybuf, ysz);
    bobc_free(ctx, ubuf, uvsz);
    bobc_free(ctx, vbuf, uvsz);
    return st;
}

bobc_status_t bobc_scene_render_to_writer(
    bobc_ctx_t *ctx, const bobc_scene_t *scene, const bobc_render_opts_t *ropts,
    bobc_format_t img_format, bobc_job_t *job, bobc_writer_t *writer)
{
    if (!ctx || !scene || !writer) return BOBC_ERR_INVALID_ARG;
    bobc_render_opts_t o = ropts ? *ropts : bobc_render_opts_default();
    size_t sz = 0;
    if (!bobc_checked_mul_sz((size_t)o.width * o.height, 4u, &sz)) return BOBC_ERR_OVERFLOW;
    uint8_t *rgba = (uint8_t *)bobc_alloc(ctx, sz);
    if (!rgba) return BOBC_ERR_OOM;

    bobc_status_t st = bobc_render_rgba8(ctx, scene, &o, job, rgba);
    if (st == BOBC_OK) {
        if (img_format == BOBC_FMT_GIF) {
            const uint8_t *f[1] = { rgba };
            st = bobc_encode_gif_rgba8(ctx, f, 1, o.width, o.height, 4, writer);
        } else if (img_format == BOBC_FMT_Y4M) {
            const uint8_t *f[1] = { rgba };
            st = bobc_encode_y4m_rgba8(ctx, f, 1, o.width, o.height, 30.0, writer);
        } else {
            st = bobc_encode_png_rgba8(ctx, rgba, o.width, o.height, writer);
        }
    }
    bobc_free(ctx, rgba, sz);
    return st;
}
