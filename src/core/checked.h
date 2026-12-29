#ifndef BOBC_CHECKED_H
#define BOBC_CHECKED_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* =========================================================================
 * Checked arithmetic & kernel bit-packing helpers.
 * Annotated with @antt contracts and verified via CBMC harnesses.
 * ========================================================================= */

// @antt requires: a <= 1000000000 && b <= 1000000000
// @antt ensures: result == a + b
static inline uint64_t bobc_add_u64_checked_val(uint64_t a, uint64_t b) {
    return a + b;
}

static inline bool bobc_checked_add_sz(size_t a, size_t b, size_t *out) {
    if (b > SIZE_MAX - a) return false;
    *out = a + b;
    return true;
}

static inline bool bobc_checked_mul_sz(size_t a, size_t b, size_t *out) {
    if (a != 0 && b > SIZE_MAX / a) return false;
    *out = a * b;
    return true;
}

static inline bool bobc_checked_add_u64(uint64_t a, uint64_t b, uint64_t *out) {
    if (b > UINT64_MAX - a) return false;
    *out = a + b;
    return true;
}

static inline bool bobc_checked_mul_u32(uint32_t a, uint32_t b, uint32_t *out) {
    uint64_t p = (uint64_t)a * (uint64_t)b;
    if (p > UINT32_MAX) return false;
    *out = (uint32_t)p;
    return true;
}

/* Matches Bndrwe/bob/kernel/specs/Lib.antt: pack a b = a * 2^32 + b */
// @antt requires: a <= 4294967295 && b <= 4294967295
// @antt ensures: result == a * 4294967296 + b
static inline uint64_t bobc_edge_pack(uint32_t a, uint32_t b) {
    return ((uint64_t)a << 32) | (uint64_t)b;
}

/* Matches Bndrwe/bob/kernel/specs/Lib.antt: flip e = (e % 2^32) * 2^32 + (e / 2^32) */
static inline uint64_t bobc_edge_flip(uint64_t e) {
    return ((e & 0xFFFFFFFFULL) << 32) | (e >> 32);
}

/* Padding to 4-byte alignment matching specs.padding */
// @antt requires: len <= 4000000000
// @antt ensures: result <= 3 && (len + result) % 4 == 0
static inline uint32_t bobc_pad4(uint32_t len) {
    return (4u - (len & 3u)) & 3u;
}

/* Write little-endian uint32 matching specs.le32 */
static inline void bobc_write_le32(uint8_t dst[4], uint32_t v) {
    dst[0] = (uint8_t)(v & 0xFFu);
    dst[1] = (uint8_t)((v >> 8) & 0xFFu);
    dst[2] = (uint8_t)((v >> 16) & 0xFFu);
    dst[3] = (uint8_t)((v >> 24) & 0xFFu);
}

static inline uint32_t bobc_read_le32(const uint8_t src[4]) {
    return (uint32_t)src[0] | ((uint32_t)src[1] << 8) |
           ((uint32_t)src[2] << 16) | ((uint32_t)src[3] << 24);
}

static inline void bobc_write_le16(uint8_t dst[2], uint16_t v) {
    dst[0] = (uint8_t)(v & 0xFFu);
    dst[1] = (uint8_t)((v >> 8) & 0xFFu);
}

static inline uint16_t bobc_read_le16(const uint8_t src[2]) {
    return (uint16_t)((uint32_t)src[0] | ((uint32_t)src[1] << 8));
}

static inline uint64_t bobc_fnv1a64(const void *data, size_t len) {
    const uint8_t *p = (const uint8_t *)data;
    uint64_t h = 14695981039346656037ULL;
    for (size_t i = 0; i < len; ++i) {
        h ^= (uint64_t)p[i];
        h *= 1099511628211ULL;
    }
    return h;
}

static inline uint64_t bobc_hash_mix64(uint64_t h, uint64_t v) {
    h ^= v + 0x9e3779b97f4a7c15ULL + (h << 6) + (h >> 2);
    return h;
}

#endif /* BOBC_CHECKED_H */
