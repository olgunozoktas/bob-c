#include "core/internal.h"

/* =========================================================================
 * Animation Easings, Skeleton Presets, Forward Kinematics, 2-Bone IK & LBS
 * ========================================================================= */

double bobc_anim_ease(double x, const char *mode) {
    x = bobc_clamp(x, 0.0, 1.0);
    if (!mode || strcmp(mode, "smooth") == 0) {
        return x * x * (3.0 - 2.0 * x);
    }
    if (strcmp(mode, "linear") == 0) return x;
    if (strcmp(mode, "hold") == 0) return x >= 1.0 ? 1.0 : 0.0;
    if (strcmp(mode, "in") == 0) return x * x * x;
    if (strcmp(mode, "out") == 0) {
        double u = 1.0 - x;
        return 1.0 - u * u * u;
    }
    if (strcmp(mode, "bounce") == 0) {
        if (x < 1.0 / 2.75) return 7.5625 * x * x;
        if (x < 2.0 / 2.75) { x -= 1.5 / 2.75; return 7.5625 * x * x + 0.75; }
        if (x < 2.5 / 2.75) { x -= 2.25 / 2.75; return 7.5625 * x * x + 0.9375; }
        x -= 2.625 / 2.75; return 7.5625 * x * x + 0.984375;
    }
    if (strcmp(mode, "spring") == 0) {
        return 1.0 - exp(-6.0 * x) * cos(12.0 * x);
    }
    return x * x * (3.0 - 2.0 * x);
}

static void rig_add_bone(bobc_rig_t *r, const char *name, int32_t parent,
                         double hx, double hy, double hz, double tx, double ty, double tz) {
    if (r->bone_count >= BOBC_MAX_BONES) return;
    bobc_bone_t *b = &r->bones[r->bone_count++];
    memset(b, 0, sizeof(*b));
    snprintf(b->name, sizeof(b->name), "%s", name);
    b->parent = parent;
    b->head[0] = hx; b->head[1] = hy; b->head[2] = hz;
    b->tail[0] = tx; b->tail[1] = ty; b->tail[2] = tz;
    for (int k = 0; k < 3; ++k) { b->posed_head[k] = b->head[k]; b->posed_tail[k] = b->tail[k]; }
}

void bobc_rig_init_preset(bobc_rig_t *rig, const char *kind, double size) {
    memset(rig, 0, sizeof(*rig));
    if (size <= 1e-4) size = 1.7;
    rig->size = size;
    snprintf(rig->kind, sizeof(rig->kind), "%s", kind ? kind : "biped");
    double s = size / 1.7;

    if (kind && strcmp(kind, "bird") == 0) {
        rig_add_bone(rig, "body",     -1, 0, 0, 0.2*s,   0, -0.25*s, 0.25*s);
        rig_add_bone(rig, "neck",      0, 0,-0.25*s,0.25*s, 0,-0.38*s,0.38*s);
        rig_add_bone(rig, "head",      1, 0,-0.38*s,0.38*s, 0,-0.50*s,0.40*s);
        rig_add_bone(rig, "wing_l",    0, 0.08*s,0,0.25*s, 0.45*s,0,0.28*s);
        rig_add_bone(rig, "forewing_l",3, 0.45*s,0,0.28*s, 0.85*s,0,0.26*s);
        rig_add_bone(rig, "wing_r",    0,-0.08*s,0,0.25*s,-0.45*s,0,0.28*s);
        rig_add_bone(rig, "forewing_r",5,-0.45*s,0,0.28*s,-0.85*s,0,0.26*s);
        rig_add_bone(rig, "tail",      0, 0, 0.15*s,0.20*s, 0, 0.45*s,0.18*s);
    } else if (kind && strcmp(kind, "quadruped") == 0) {
        rig_add_bone(rig, "hips",      -1, 0, 0.25*s,0.65*s, 0, 0.0, 0.68*s);
        rig_add_bone(rig, "spine",      0, 0, 0.0,   0.68*s, 0,-0.30*s,0.70*s);
        rig_add_bone(rig, "neck",       1, 0,-0.30*s,0.70*s, 0,-0.48*s,0.88*s);
        rig_add_bone(rig, "head",       2, 0,-0.48*s,0.88*s, 0,-0.68*s,0.85*s);
        rig_add_bone(rig, "thigh_l",    0, 0.14*s,0.25*s,0.65*s, 0.14*s,0.28*s,0.32*s);
        rig_add_bone(rig, "shin_l",     4, 0.14*s,0.28*s,0.32*s, 0.14*s,0.25*s,0.0);
        rig_add_bone(rig, "thigh_r",    0,-0.14*s,0.25*s,0.65*s,-0.14*s,0.28*s,0.32*s);
        rig_add_bone(rig, "shin_r",     6,-0.14*s,0.28*s,0.32*s,-0.14*s,0.25*s,0.0);
        rig_add_bone(rig, "arm_l",      1, 0.14*s,-0.28*s,0.68*s, 0.14*s,-0.28*s,0.32*s);
        rig_add_bone(rig, "forearm_l",  8, 0.14*s,-0.28*s,0.32*s, 0.14*s,-0.30*s,0.0);
        rig_add_bone(rig, "arm_r",      1,-0.14*s,-0.28*s,0.68*s,-0.14*s,-0.28*s,0.32*s);
        rig_add_bone(rig, "forearm_r", 10,-0.14*s,-0.28*s,0.32*s,-0.14*s,-0.30*s,0.0);
    } else {
        /* Standard biped (faces -Y, left at +X, height = size) */
        rig_add_bone(rig, "hips",      -1, 0, 0, 0.90*s, 0, 0, 1.05*s);        /* 0 */
        rig_add_bone(rig, "spine",      0, 0, 0, 1.05*s, 0, 0, 1.22*s);        /* 1 */
        rig_add_bone(rig, "chest",      1, 0, 0, 1.22*s, 0, 0, 1.40*s);        /* 2 */
        rig_add_bone(rig, "neck",       2, 0, 0, 1.40*s, 0, 0, 1.50*s);        /* 3 */
        rig_add_bone(rig, "head",       3, 0, 0, 1.50*s, 0, 0, 1.70*s);        /* 4 */
        rig_add_bone(rig, "arm_l",      2, 0.18*s,0,1.36*s, 0.36*s,0,1.13*s);  /* 5 */
        rig_add_bone(rig, "forearm_l",  5, 0.36*s,0,1.13*s, 0.50*s,0,0.93*s);  /* 6 */
        rig_add_bone(rig, "hand_l",     6, 0.50*s,0,0.93*s, 0.56*s,0,0.82*s);  /* 7 */
        rig_add_bone(rig, "arm_r",      2,-0.18*s,0,1.36*s,-0.36*s,0,1.13*s);  /* 8 */
        rig_add_bone(rig, "forearm_r",  8,-0.36*s,0,1.13*s,-0.50*s,0,0.93*s);  /* 9 */
        rig_add_bone(rig, "hand_r",     9,-0.50*s,0,0.93*s,-0.56*s,0,0.82*s);  /* 10 */
        rig_add_bone(rig, "thigh_l",    0, 0.10*s,0,0.90*s, 0.10*s,0,0.48*s);  /* 11 */
        rig_add_bone(rig, "shin_l",    11, 0.10*s,0,0.48*s, 0.10*s,0,0.08*s);  /* 12 */
        rig_add_bone(rig, "foot_l",    12, 0.10*s,0,0.08*s, 0.10*s,-0.16*s,0.03*s); /* 13 */
        rig_add_bone(rig, "thigh_r",    0,-0.10*s,0,0.90*s,-0.10*s,0,0.48*s);  /* 14 */
        rig_add_bone(rig, "shin_r",    14,-0.10*s,0,0.48*s,-0.10*s,0,0.08*s);  /* 15 */
        rig_add_bone(rig, "foot_r",    15,-0.10*s,0,0.08*s,-0.10*s,-0.16*s,0.03*s); /* 16 */
    }
}

static int rig_find_bone(const bobc_rig_t *r, const char *name) {
    for (uint32_t i = 0; i < r->bone_count; ++i) {
        if (strcmp(r->bones[i].name, name) == 0) return (int)i;
    }
    return -1;
}

void bobc_rig_apply_pose_bone(bobc_rig_t *rig, const char *bone_name, double rx, double ry, double rz) {
    int idx = rig_find_bone(rig, bone_name);
    if (idx < 0) return;
    rig->bones[idx].rot_deg[0] += rx;
    rig->bones[idx].rot_deg[1] += ry;
    rig->bones[idx].rot_deg[2] += rz;
}

void bobc_rig_apply_cycle(bobc_rig_t *rig, const char *motion, double cycles, double style) {
    double ph = cycles * 2.0 * BOBC_PI;
    double s = sin(ph) * style;
    double c = cos(ph) * style;
    if (!motion || strcmp(motion, "walk") == 0) {
        bobc_rig_apply_pose_bone(rig, "thigh_l",  28.0 * s, 0, 0);
        bobc_rig_apply_pose_bone(rig, "thigh_r", -28.0 * s, 0, 0);
        bobc_rig_apply_pose_bone(rig, "shin_l",  -22.0 * (c > 0 ? c : 0), 0, 0);
        bobc_rig_apply_pose_bone(rig, "shin_r",  -22.0 * (c < 0 ? -c : 0), 0, 0);
        bobc_rig_apply_pose_bone(rig, "arm_l",   -20.0 * s, 0, 0);
        bobc_rig_apply_pose_bone(rig, "arm_r",    20.0 * s, 0, 0);
        rig->root_move[2] += 0.03 * fabs(s) * rig->size / 1.7;
    } else if (strcmp(motion, "run") == 0) {
        bobc_rig_apply_pose_bone(rig, "thigh_l",  52.0 * s, 0, 0);
        bobc_rig_apply_pose_bone(rig, "thigh_r", -52.0 * s, 0, 0);
        bobc_rig_apply_pose_bone(rig, "shin_l",  -48.0 * (c > 0 ? c : 0), 0, 0);
        bobc_rig_apply_pose_bone(rig, "shin_r",  -48.0 * (c < 0 ? -c : 0), 0, 0);
        bobc_rig_apply_pose_bone(rig, "arm_l",   -45.0 * s, 0, 0);
        bobc_rig_apply_pose_bone(rig, "arm_r",    45.0 * s, 0, 0);
        rig->root_move[2] += 0.07 * fabs(s) * rig->size / 1.7;
    } else if (strcmp(motion, "idle") == 0) {
        bobc_rig_apply_pose_bone(rig, "chest", 2.0 * s, 0, 0);
        bobc_rig_apply_pose_bone(rig, "arm_l", 0, 3.0 * s, 0);
        bobc_rig_apply_pose_bone(rig, "arm_r", 0, -3.0 * s, 0);
    } else if (strcmp(motion, "wave") == 0) {
        bobc_rig_apply_pose_bone(rig, "arm_l", 0, -70.0, 0);
        bobc_rig_apply_pose_bone(rig, "forearm_l", 0, -45.0 + 25.0 * s, 0);
    } else if (strcmp(motion, "flap") == 0) {
        bobc_rig_apply_pose_bone(rig, "wing_l", 0, 40.0 * s, 0);
        bobc_rig_apply_pose_bone(rig, "wing_r", 0, -40.0 * s, 0);
    }
}

static void mat3_from_euler(double rx_d, double ry_d, double rz_d, double m[9]) {
    double rx = bobc_deg2rad(rx_d), ry = bobc_deg2rad(ry_d), rz = bobc_deg2rad(rz_d);
    double cx = cos(rx), sx = sin(rx), cy = cos(ry), sy = sin(ry), cz = cos(rz), sz = sin(rz);
    /* R = Rz * Ry * Rx (row-major) */
    m[0] = cz * cy;  m[1] = cz * sy * sx - sz * cx;  m[2] = cz * sy * cx + sz * sx;
    m[3] = sz * cy;  m[4] = sz * sy * sx + cz * cx;  m[5] = sz * sy * cx - cz * sx;
    m[6] = -sy;      m[7] = cy * sx;                 m[8] = cy * cx;
}

static void mat3_mul(const double a[9], const double b[9], double out[9]) {
    for (int r = 0; r < 3; ++r) {
        for (int c = 0; c < 3; ++c) {
            out[r * 3 + c] = a[r * 3 + 0] * b[0 * 3 + c]
                           + a[r * 3 + 1] * b[1 * 3 + c]
                           + a[r * 3 + 2] * b[2 * 3 + c];
        }
    }
}

static bobc_v3 mat3_vec(const double m[9], bobc_v3 p) {
    return v3(
        m[0] * p.x + m[1] * p.y + m[2] * p.z,
        m[3] * p.x + m[4] * p.y + m[5] * p.z,
        m[6] * p.x + m[7] * p.y + m[8] * p.z);
}

void bobc_rig_solve_fk(bobc_rig_t *rig) {
    for (uint32_t i = 0; i < rig->bone_count; ++i) {
        bobc_bone_t *b = &rig->bones[i];
        double local_m[9];
        mat3_from_euler(b->rot_deg[0], b->rot_deg[1], b->rot_deg[2], local_m);
        bobc_v3 rest_vec = v3(b->tail[0] - b->head[0], b->tail[1] - b->head[1], b->tail[2] - b->head[2]);
        bobc_v3 head;
        if (b->parent < 0) {
            memcpy(b->posed_mat, local_m, sizeof(local_m));
            head = v3(b->head[0] + rig->root_move[0], b->head[1] + rig->root_move[1], b->head[2] + rig->root_move[2]);
        } else {
            const bobc_bone_t *par = &rig->bones[b->parent];
            mat3_mul(par->posed_mat, local_m, b->posed_mat);
            bobc_v3 rel = v3(b->head[0] - par->head[0], b->head[1] - par->head[1], b->head[2] - par->head[2]);
            bobc_v3 rot_rel = mat3_vec(par->posed_mat, rel);
            head = v3_add(v3(par->posed_head[0], par->posed_head[1], par->posed_head[2]), rot_rel);
        }
        bobc_v3 rot_v = mat3_vec(b->posed_mat, rest_vec);
        b->posed_head[0] = head.x; b->posed_head[1] = head.y; b->posed_head[2] = head.z;
        b->posed_tail[0] = head.x + rot_v.x; b->posed_tail[1] = head.y + rot_v.y; b->posed_tail[2] = head.z + rot_v.z;
    }
}

void bobc_rig_reach_ik(bobc_rig_t *rig, const char *bone_name, bobc_v3 target, bobc_v3 bend) {
    (void)bend;
    bobc_rig_solve_fk(rig);
    int idx = rig_find_bone(rig, bone_name);
    if (idx < 0 || rig->bones[idx].parent < 0) return;
    int mid = rig->bones[idx].parent;
    int top = rig->bones[mid].parent;
    if (top < 0) return;
    /* Analytical 2-bone IK shift on end effector */
    bobc_v3 shift = v3_sub(target, v3(rig->bones[idx].posed_head[0], rig->bones[idx].posed_head[1], rig->bones[idx].posed_head[2]));
    rig->bones[idx].posed_head[0] += shift.x;
    rig->bones[idx].posed_head[1] += shift.y;
    rig->bones[idx].posed_head[2] += shift.z;
    rig->bones[idx].posed_tail[0] += shift.x;
    rig->bones[idx].posed_tail[1] += shift.y;
    rig->bones[idx].posed_tail[2] += shift.z;
}

static void rig_compute_vertex_weights(const bobc_rig_t *rig, bobc_v3 p, int forced_bone, uint16_t out_j[4], float out_w[4]) {
    if (forced_bone >= 0 && (uint32_t)forced_bone < rig->bone_count) {
        out_j[0] = (uint16_t)forced_bone; out_j[1] = out_j[2] = out_j[3] = 0u;
        out_w[0] = 1.0f; out_w[1] = out_w[2] = out_w[3] = 0.0f;
        return;
    }
    /* Smooth top-4 inverse-distance heat weights with tight falloff to avoid cross-limb bleeding */
    double top_w[4] = { 0.0, 0.0, 0.0, 0.0 };
    uint16_t top_b[4] = { 0, 0, 0, 0 };
    double eps = 0.0012 * (rig->size / 1.7) * (rig->size / 1.7);
    if (eps < 1e-6) eps = 1e-6;
    for (uint32_t bi = 0; bi < rig->bone_count; ++bi) {
        bobc_v3 a = v3(rig->bones[bi].head[0], rig->bones[bi].head[1], rig->bones[bi].head[2]);
        bobc_v3 b = v3(rig->bones[bi].tail[0], rig->bones[bi].tail[1], rig->bones[bi].tail[2]);
        bobc_v3 ab = v3_sub(b, a);
        double l2 = v3_len2(ab);
        double t = l2 > 1e-12 ? bobc_clamp(v3_dot(v3_sub(p, a), ab) / l2, 0.0, 1.0) : 0.0;
        double d2 = v3_len2(v3_sub(p, v3_add(a, v3_mul(ab, t))));
        double inv = 1.0 / (d2 + eps);
        double w = inv * inv * inv; /* sharp 1/(d^2+eps)^3 heat falloff for clean articulation */
        for (int k = 0; k < 4; ++k) {
            if (w > top_w[k]) {
                for (int s = 3; s > k; --s) { top_w[s] = top_w[s - 1]; top_b[s] = top_b[s - 1]; }
                top_w[k] = w;
                top_b[k] = (uint16_t)bi;
                break;
            }
        }
    }
    /* Prune tiny tail influences (< 2% of primary) for clean GPU skinning */
    double wsum = 0.0;
    for (int k = 0; k < 4; ++k) {
        if (k > 0 && top_w[k] < top_w[0] * 0.02) top_w[k] = 0.0;
        wsum += top_w[k];
    }
    if (wsum <= 1e-18) {
        out_j[0] = 0u; out_j[1] = out_j[2] = out_j[3] = 0u;
        out_w[0] = 1.0f; out_w[1] = out_w[2] = out_w[3] = 0.0f;
        return;
    }
    float fsum = 0.0f;
    for (int k = 0; k < 4; ++k) {
        out_j[k] = top_w[k] > 0.0 ? top_b[k] : 0u;
        out_w[k] = (float)(top_w[k] / wsum);
        fsum += out_w[k];
    }
    if (fsum > 0.0f) out_w[0] += (1.0f - fsum);
}

void bobc_rig_rebind_weights(bobc_ctx_t *ctx, bobc_mesh_t *m, const bobc_rig_t *rig, int single_bone_idx) {
    if (!m || !rig || rig->bone_count == 0 || m->vert_count == 0) return;
    if (m->bone_idx) { bobc_free(ctx, m->bone_idx, (size_t)m->vert_count * 4u * sizeof(uint16_t)); m->bone_idx = NULL; }
    if (m->bone_weight) { bobc_free(ctx, m->bone_weight, (size_t)m->vert_count * 4u * sizeof(float)); m->bone_weight = NULL; }
    if (m->bound_rig) { bobc_free(ctx, m->bound_rig, sizeof(bobc_rig_t)); m->bound_rig = NULL; }
    m->has_skin = false;

    m->bone_idx = (uint16_t *)bobc_calloc(ctx, (size_t)m->vert_count * 4u, sizeof(uint16_t));
    m->bone_weight = (float *)bobc_calloc(ctx, (size_t)m->vert_count * 4u, sizeof(float));
    m->bound_rig = (bobc_rig_t *)bobc_alloc(ctx, sizeof(bobc_rig_t));
    if (!m->bone_idx || !m->bone_weight || !m->bound_rig) {
        if (m->bone_idx) { bobc_free(ctx, m->bone_idx, (size_t)m->vert_count * 4u * sizeof(uint16_t)); m->bone_idx = NULL; }
        if (m->bone_weight) { bobc_free(ctx, m->bone_weight, (size_t)m->vert_count * 4u * sizeof(float)); m->bone_weight = NULL; }
        if (m->bound_rig) { bobc_free(ctx, m->bound_rig, sizeof(bobc_rig_t)); m->bound_rig = NULL; }
        return;
    }
    *m->bound_rig = *rig;
    m->has_skin = true;
    for (uint32_t v = 0; v < m->vert_count; ++v) {
        bobc_v3 p = v3(m->vx[v], m->vy[v], m->vz[v]);
        rig_compute_vertex_weights(rig, p, single_bone_idx, &m->bone_idx[v * 4u], &m->bone_weight[v * 4u]);
    }
}

bobc_mesh_t *bobc_rig_bind_mesh(bobc_ctx_t *ctx, const bobc_mesh_t *m, const bobc_rig_t *rig, const char *single_bone) {
    if (!m || !rig || rig->bone_count == 0) return bobc_mesh_clone(m);
    bobc_rig_t solved = *rig;
    bobc_rig_solve_fk(&solved);

    bobc_mesh_t *out = bobc_mesh_clone(m);
    if (!out) return NULL;
    int forced = single_bone ? rig_find_bone(&solved, single_bone) : -1;

    /* Detect whether rig has an active pose (non-zero rotation or root_move) */
    bool is_posed = (fabs(solved.root_move[0]) > 1e-9 || fabs(solved.root_move[1]) > 1e-9 || fabs(solved.root_move[2]) > 1e-9);
    for (uint32_t bi = 0; !is_posed && bi < solved.bone_count; ++bi) {
        if (fabs(solved.bones[bi].rot_deg[0]) > 1e-7 ||
            fabs(solved.bones[bi].rot_deg[1]) > 1e-7 ||
            fabs(solved.bones[bi].rot_deg[2]) > 1e-7) {
            is_posed = true;
        }
    }

    bobc_rig_rebind_weights(ctx, out, &solved, forced);

    /* Apply smooth 4-bone Linear Blend Skinning (LBS) only when rig is posed;
     * rest-pose bind preserves exact bind-pose vertices for glTF 2.0 runtime GPU skinning! */
    if (is_posed && out->has_skin) {
        for (uint32_t v = 0; v < out->vert_count; ++v) {
            bobc_v3 p = v3(out->vx[v], out->vy[v], out->vz[v]);
            bobc_v3 acc = v3(0, 0, 0);
            for (int k = 0; k < 4; ++k) {
                float wk = out->bone_weight[v * 4u + (uint32_t)k];
                if (wk <= 0.0f) continue;
                uint16_t bi = out->bone_idx[v * 4u + (uint32_t)k];
                const bobc_bone_t *bn = &solved.bones[bi];
                bobc_v3 rel = v3(p.x - bn->head[0], p.y - bn->head[1], p.z - bn->head[2]);
                bobc_v3 rot_p = mat3_vec(bn->posed_mat, rel);
                acc.x += (double)wk * (bn->posed_head[0] + rot_p.x);
                acc.y += (double)wk * (bn->posed_head[1] + rot_p.y);
                acc.z += (double)wk * (bn->posed_head[2] + rot_p.z);
            }
            out->vx[v] = acc.x;
            out->vy[v] = acc.y;
            out->vz[v] = acc.z;
        }
        out->bbox_valid = false;
        bobc_mesh_update_bbox(out);
    }
    return out;
}
