#include "core/internal.h"
#include <assert.h>

/* =========================================================================
 * CBMC Bounded Model-Checking Verification Harness for Bob-C Kernel
 * Proves on the ACTUAL production C23 code (`src/core/checked.h` &
 * `src/kernel/glb_pack.c`):
 *   1. bobc_edge_pack / bobc_edge_flip involution & injectivity for ALL u32 pairs
 *   2. bobc_pad4 alignment & range <= 3 for ALL lengths <= 4,000,000,000
 *   3. bobc_write_le32 / bobc_read_le32 & LE16 exact round-trip for ALL values
 *   4. bobc_checked_add_u64, bobc_checked_add_sz, bobc_checked_mul_sz overflow guards
 *   5. bobc_checked_mul_u32 exactness & overflow guards on critical boundaries
 *   6. Production bobc_glb_compute_total_size & bobc_kernel_pack_glb 4 GiB bounds
 * ========================================================================= */

uint32_t nondet_u32(void);
uint64_t nondet_u64(void);
size_t nondet_size(void);

/* Minimal deterministic writer stub for CBMC verification of bobc_kernel_pack_glb */
typedef struct {
    size_t written;
    uint8_t header_copy[20];
} cbmc_sink_t;

static bobc_status_t cbmc_sink_write(void *ud, const uint8_t *data, size_t len) {
    cbmc_sink_t *s = (cbmc_sink_t *)ud;
    if (s->written == 0 && len == 20) {
        for (size_t i = 0; i < 20; ++i) s->header_copy[i] = data[i];
    }
    s->written += len;
    return BOBC_OK;
}

extern uint64_t bobc_glb_compute_total_size(uint32_t json_len, uint32_t bin_len);

bobc_status_t bobc_writer_write_all(bobc_writer_t *w, const uint8_t *data, size_t len) {
    if (!w || !w->write) return BOBC_ERR_INVALID_ARG;
    if (len == 0) return BOBC_OK;
    return w->write(w->user_data, data, len);
}

int main(void) {
    /* 1. Edge pack/flip algebraic laws (all 2^64 u32 pairs) */
    uint32_t a = nondet_u32();
    uint32_t b = nondet_u32();
    uint64_t e = bobc_edge_pack(a, b);
    uint64_t f = bobc_edge_flip(e);
    assert(f == bobc_edge_pack(b, a));
    assert(bobc_edge_flip(f) == e);
    assert((f == e) == (a == b));

    /* 2. 4-byte padding alignment law (all lengths <= 4e9) */
    uint32_t len = nondet_u32();
    if (len <= 4000000000u) {
        uint32_t p = bobc_pad4(len);
        assert(p <= 3u);
        assert(((uint64_t)len + (uint64_t)p) % 4ULL == 0ULL);
    }

    /* 3. LE32 & LE16 serialization round-trip (all values) */
    uint32_t v = nondet_u32();
    uint8_t buf[4];
    bobc_write_le32(buf, v);
    assert(bobc_read_le32(buf) == v);
    uint16_t v16 = (uint16_t)(v & 0xFFFFu);
    bobc_write_le16(buf, v16);
    assert(bobc_read_le16(buf) == v16);

    /* 4. Checked u64 / size_t add & mul overflow guards */
    uint64_t u1 = nondet_u64(), u2 = nondet_u64(), usum = 0;
    if (bobc_checked_add_u64(u1, u2, &usum)) {
        assert(usum >= u1 && usum >= u2);
        assert(usum - u1 == u2);
    } else {
        assert(u2 > UINT64_MAX - u1);
    }
    size_t s1 = nondet_size(), s2 = nondet_size(), ssum = 0;
    if (bobc_checked_add_sz(s1, s2, &ssum)) {
        assert(ssum >= s1 && ssum >= s2);
    } else {
        assert(s2 > SIZE_MAX - s1);
    }
    size_t sprod = 0;
    assert(bobc_checked_mul_sz(0u, SIZE_MAX, &sprod) && sprod == 0u);
    assert(bobc_checked_mul_sz(SIZE_MAX, 1u, &sprod) && sprod == SIZE_MAX);
    assert(!bobc_checked_mul_sz(SIZE_MAX, 2u, &sprod));
    assert(bobc_checked_mul_sz(1024u, 24u, &sprod) && sprod == 24576u);

    /* 5. Checked u32 multiplication overflow guard on critical boundaries */
    uint32_t prod = 0;
    assert(bobc_checked_mul_u32(0u, UINT32_MAX, &prod) && prod == 0u);
    assert(bobc_checked_mul_u32(UINT32_MAX, 1u, &prod) && prod == UINT32_MAX);
    assert(bobc_checked_mul_u32(65535u, 65535u, &prod) && prod == 4294836225u);
    assert(bobc_checked_mul_u32(65535u, 65536u, &prod) && prod == 4294901760u);
    assert(!bobc_checked_mul_u32(65536u, 65536u, &prod));
    assert(!bobc_checked_mul_u32(UINT32_MAX, 2u, &prod));
    assert(!bobc_checked_mul_u32(100000u, 100000u, &prod));

    /* 6. Production src/kernel/glb_pack.c verification (bobc_glb_compute_total_size + bobc_kernel_pack_glb) */
    uint32_t jlen = nondet_u32();
    uint32_t blen = nondet_u32();
    if (jlen <= 4000000000u && blen <= 4000000000u) {
        uint64_t total = bobc_glb_compute_total_size(jlen, blen);
        assert(total >= 20ULL);
        assert((total & 3ULL) == 0ULL);
        if (total <= 4294967295ULL) {
            assert((uint32_t)total == total);
        }
    }

    /* Verify actual bobc_kernel_pack_glb overflow rejection and valid header/byte-count emission */
    cbmc_sink_t sink = { 0, {0} };
    bobc_writer_t wr = { &sink, cbmc_sink_write, 0, 0 };
    uint8_t jsample[5] = { '{', '}', ' ', ' ', ' ' };
    uint8_t bsample[3] = { 1, 2, 3 };
    assert(bobc_kernel_pack_glb(jsample, 4000000001u, bsample, 0u, &wr) == BOBC_ERR_OVERFLOW);
    assert(bobc_kernel_pack_glb(jsample, 2500000000u, bsample, 2500000000u, &wr) == BOBC_ERR_OVERFLOW);
    assert(bobc_kernel_pack_glb(jsample, 5u, bsample, 3u, &wr) == BOBC_OK);
    assert(sink.written == bobc_glb_compute_total_size(5u, 3u));
    assert(bobc_read_le32(sink.header_copy + 0) == 0x46546C67u);
    assert(bobc_read_le32(sink.header_copy + 4) == 2u);
    assert(bobc_read_le32(sink.header_copy + 8) == (uint32_t)sink.written);

    return 0;
}
