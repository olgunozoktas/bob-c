#include "core/internal.h"

/* =========================================================================
 * Formally Contracted Closed-Edge Check (mirrors Bndrwe/bob/kernel/src/lib.rt)
 *
 * Contract specs.Closed(vert_count, tris):
 *   1. InRange: every triangle corner index < vert_count
 *   2. Nodup(edges(tris)): no directed edge (a -> b) appears twice
 *   3. Mate & no self-loop: every directed edge (a -> b) has a != b and
 *      its reverse mate (b -> a) is present in edges(tris)
 *
 * Implemented with O(V + E) counting sort by source vertex followed by
 * small insertion sort per vertex bucket (typically degree 4..12), plus
 * linear cursor matching matching kernel/src/lib.rt `starts`/`meets`.
 * ========================================================================= */

static void sort_bucket_u64(uint64_t *arr, uint32_t lo, uint32_t hi) {
    for (uint32_t i = lo + 1; i < hi; ++i) {
        uint64_t key = arr[i];
        uint32_t j = i;
        while (j > lo && arr[j - 1] > key) {
            arr[j] = arr[j - 1];
            --j;
        }
        arr[j] = key;
    }
}

// @antt requires: tri_count <= 100000000 && vert_count <= 100000000
// @antt ensures: result.in_range == true || result.closed == false
bobc_closed_result_t bobc_kernel_check_closed(
    bobc_ctx_t *ctx,
    const uint32_t *i0, const uint32_t *i1, const uint32_t *i2,
    uint32_t tri_count, uint32_t vert_count)
{
    bobc_closed_result_t res;
    memset(&res, 0, sizeof(res));

    if (tri_count == 0) {
        res.in_range = true;
        res.closed = false;
        return res;
    }
    if (!i0 || !i1 || !i2) {
        res.in_range = false;
        res.closed = false;
        return res;
    }

    /* 1. Independent InRange + degenerate triangle check */
    res.in_range = true;
    for (uint32_t t = 0; t < tri_count; ++t) {
        uint32_t a = i0[t], b = i1[t], c = i2[t];
        if (a >= vert_count || b >= vert_count || c >= vert_count) {
            res.in_range = false;
            res.closed = false;
            return res;
        }
        if (a == b || b == c || c == a) {
            res.degenerate_tris++;
        }
    }

    uint32_t edge_count = 0;
    if (!bobc_checked_mul_u32(tri_count, 3u, &edge_count)) {
        res.closed = false;
        return res;
    }

    size_t v_plus1 = 0, cnt_bytes = 0, edge_bytes = 0;
    if (!bobc_checked_add_sz((size_t)vert_count, 1u, &v_plus1) ||
        !bobc_checked_mul_sz(v_plus1, sizeof(uint32_t), &cnt_bytes) ||
        !bobc_checked_mul_sz((size_t)edge_count, sizeof(uint64_t), &edge_bytes)) {
        res.closed = false;
        return res;
    }

    uint32_t *counts = (uint32_t *)bobc_calloc(ctx, v_plus1, sizeof(uint32_t));
    uint32_t *offsets = (uint32_t *)bobc_alloc(ctx, cnt_bytes);
    uint64_t *sorted = (uint64_t *)bobc_alloc(ctx, edge_bytes);
    if (!counts || !offsets || !sorted) {
        if (counts) bobc_free(ctx, counts, cnt_bytes);
        if (offsets) bobc_free(ctx, offsets, cnt_bytes);
        if (sorted) bobc_free(ctx, sorted, edge_bytes);
        res.closed = false;
        return res;
    }

    /* Count outgoing directed edges per source vertex */
    for (uint32_t t = 0; t < tri_count; ++t) {
        counts[i0[t]]++;
        counts[i1[t]]++;
        counts[i2[t]]++;
    }

    /* Prefix sum into bucket offsets */
    uint32_t sum = 0;
    for (uint32_t v = 0; v < vert_count; ++v) {
        offsets[v] = sum;
        sum += counts[v];
        counts[v] = offsets[v]; /* write cursor */
    }
    offsets[vert_count] = sum;

    /* Scatter 3 directed edges per triangle: a->b, b->c, c->a */
    for (uint32_t t = 0; t < tri_count; ++t) {
        uint32_t a = i0[t], b = i1[t], c = i2[t];
        sorted[counts[a]++] = bobc_edge_pack(a, b);
        sorted[counts[b]++] = bobc_edge_pack(b, c);
        sorted[counts[c]++] = bobc_edge_pack(c, a);
    }

    /* Sort each vertex's outgoing bucket so `sorted` is globally ascending */
    for (uint32_t v = 0; v < vert_count; ++v) {
        uint32_t lo = offsets[v];
        uint32_t hi = offsets[v + 1];
        if (hi - lo > 1u) {
            sort_bucket_u64(sorted, lo, hi);
        }
    }

    /* 2. Check Nodup(sorted): adjacent equal directed edges => non-manifold */
    bool has_dup = false;
    for (uint32_t i = 1; i < edge_count; ++i) {
        if (sorted[i - 1] == sorted[i]) {
            has_dup = true;
            res.non_manifold_edges++;
            if (!res.has_open_edge) {
                res.has_open_edge = true;
                res.open_edge_v0 = (uint32_t)(sorted[i] >> 32);
                res.open_edge_v1 = (uint32_t)(sorted[i] & 0xFFFFFFFFULL);
            }
        }
    }

    /* 3. Check reverse mate for every directed edge (binary search in destination bucket) */
    bool has_self_loop = false;
    for (uint32_t i = 0; i < edge_count; ++i) {
        uint64_t e = sorted[i];
        uint64_t back = bobc_edge_flip(e);
        if (back == e) {
            has_self_loop = true;
            res.boundary_edges++;
            continue;
        }
        uint32_t dst = (uint32_t)(back >> 32);
        uint32_t lo = offsets[dst];
        uint32_t hi = offsets[dst + 1];
        bool found = false;
        while (lo < hi) {
            uint32_t mid = lo + (hi - lo) / 2u;
            if (sorted[mid] == back) { found = true; break; }
            if (sorted[mid] < back) lo = mid + 1u;
            else hi = mid;
        }
        if (!found) {
            res.boundary_edges++;
            if (!res.has_open_edge) {
                res.has_open_edge = true;
                res.open_edge_v0 = (uint32_t)(e >> 32);
                res.open_edge_v1 = (uint32_t)(e & 0xFFFFFFFFULL);
            }
        }
    }

    bobc_free(ctx, counts, ((size_t)vert_count + 1u) * sizeof(uint32_t));
    bobc_free(ctx, offsets, ((size_t)vert_count + 1u) * sizeof(uint32_t));
    bobc_free(ctx, sorted, (size_t)edge_count * sizeof(uint64_t));

    res.closed = res.in_range && !has_dup && !has_self_loop &&
                 (res.boundary_edges == 0) && (res.non_manifold_edges == 0);
    return res;
}
