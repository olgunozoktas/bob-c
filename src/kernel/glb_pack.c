#include "core/internal.h"

/* =========================================================================
 * Formally Contracted glTF 2.0 Binary Container Packer
 * Mirrors Bndrwe/bob/kernel/specs/Lib.antt `specs.glb`:
 *   - Rejects json_len > 4,000,000,000 or bin_len > 4,000,000,000
 *   - Pads JSON chunk with ASCII space (0x20) to 4-byte boundary
 *   - Pads BIN chunk with NUL (0x00) to 4-byte boundary (omitted if empty)
 *   - Rejects total size > UINT32_MAX (4,294,967,295)
 *   - Writes 12-byte header: "glTF" (0x46546C67), version 2, total_len
 *   - Writes JSON chunk: padded_len, "JSON" (0x4E4F534A), bytes + pad
 *   - Writes optional BIN chunk: padded_len, "BIN\0" (0x004E4942), bytes + pad
 * ========================================================================= */

// @antt requires: json_len <= 4000000000 && bin_len <= 4000000000
// @antt ensures: result >= 20
uint64_t bobc_glb_compute_total_size(uint32_t json_len, uint32_t bin_len) {
    uint64_t j_pad = (uint64_t)bobc_pad4(json_len);
    uint64_t b_pad = (uint64_t)bobc_pad4(bin_len);
    uint64_t j_total = (uint64_t)json_len + j_pad;
    uint64_t b_total = (uint64_t)bin_len + b_pad;
    uint64_t bin_chunk = (b_total > 0) ? (8ULL + b_total) : 0ULL;
    return 12ULL + 8ULL + j_total + bin_chunk;
}

bobc_status_t bobc_kernel_pack_glb(
    const uint8_t *json, uint32_t json_len,
    const uint8_t *bin, uint32_t bin_len,
    bobc_writer_t *writer)
{
    if (!writer || !writer->write || (!json && json_len > 0) || (!bin && bin_len > 0)) {
        return BOBC_ERR_INVALID_ARG;
    }
    if (json_len > 4000000000u || bin_len > 4000000000u) {
        return BOBC_ERR_OVERFLOW;
    }

    uint32_t j_pad = bobc_pad4(json_len);
    uint32_t b_pad = bobc_pad4(bin_len);
    uint64_t j_chunk_len = (uint64_t)json_len + (uint64_t)j_pad;
    uint64_t b_chunk_len = (uint64_t)bin_len + (uint64_t)b_pad;
    uint64_t total = bobc_glb_compute_total_size(json_len, bin_len);

    if (total > 4294967295ULL) {
        return BOBC_ERR_OVERFLOW;
    }

    uint8_t hdr[20];
    bobc_write_le32(hdr + 0,  0x46546C67u); /* "glTF" */
    bobc_write_le32(hdr + 4,  2u);          /* version 2 */
    bobc_write_le32(hdr + 8,  (uint32_t)total);
    bobc_write_le32(hdr + 12, (uint32_t)j_chunk_len);
    bobc_write_le32(hdr + 16, 0x4E4F534Au); /* "JSON" */

    bobc_status_t st = bobc_writer_write_all(writer, hdr, sizeof(hdr));
    if (st != BOBC_OK) return st;

    if (json_len > 0) {
        st = bobc_writer_write_all(writer, json, json_len);
        if (st != BOBC_OK) return st;
    }
    if (j_pad > 0) {
        static const uint8_t spaces[4] = { 0x20u, 0x20u, 0x20u, 0x20u };
        st = bobc_writer_write_all(writer, spaces, j_pad);
        if (st != BOBC_OK) return st;
    }

    if (b_chunk_len > 0) {
        uint8_t bhdr[8];
        bobc_write_le32(bhdr + 0, (uint32_t)b_chunk_len);
        bobc_write_le32(bhdr + 4, 0x004E4942u); /* "BIN\0" */
        st = bobc_writer_write_all(writer, bhdr, sizeof(bhdr));
        if (st != BOBC_OK) return st;

        if (bin_len > 0) {
            st = bobc_writer_write_all(writer, bin, bin_len);
            if (st != BOBC_OK) return st;
        }
        if (b_pad > 0) {
            static const uint8_t zeros[4] = { 0u, 0u, 0u, 0u };
            st = bobc_writer_write_all(writer, zeros, b_pad);
            if (st != BOBC_OK) return st;
        }
    }

    return BOBC_OK;
}
