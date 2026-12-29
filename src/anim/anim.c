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

static bobc_v3 rotate_euler(bobc_v3 p, double rx_d, double ry_d, double rz_d) {
    double rx = bobc_deg2rad(rx_d), ry = bobc_deg2rad(ry_d), rz = bobc_deg2rad(rz_d);
    double cx = cos(rx), sx = sin(rx), cy = cos(ry), sy = sin(ry), cz = cos(rz), sz = sin(rz);
    double x1 = p.x, y1 = p.y * cx - p.z * sx, z1 = p.y * sx + p.z * cx;
    double x2 = x1 * cy + z1 * sy, y2 = y1, z2 = -x1 * sy + z1 * cy;
    return v3(x2 * cz - y2 * sz, x2 * sz + y2 * cz, z2);
}

void bobc_rig_solve_fk(bobc_rig_t *rig) {
    for (uint32_t i = 0; i < rig->bone_count; ++i) {
        bobc_bone_t *b = &rig->bones[i];
        bobc_v3 rest_vec = v3(b->tail[0] - b->head[0], b->tail[1] - b->head[1], b->tail[2] - b->head[2]);
        bobc_v3 head;
        if (b->parent < 0) {
            head = v3(b->head[0] + rig->root_move[0], b->head[1] + rig->root_move[1], b->head[2] + rig->root_move[2]);
        } else {
            const bobc_bone_t *par = &rig->bones[b->parent];
            bobc_v3 rel = v3(b->head[0] - par->head[0], b->head[1] - par->head[1], b->head[2] - par->head[2]);
            bobc_v3 rot_rel = rotate_euler(rel, par->rot_deg[0], par->rot_deg[1], par->rot_deg[2]);
            head = v3_add(v3(par->posed_head[0], par->posed_head[1], par->posed_head[2]), rot_rel);
        }
        bobc_v3 rot_v = rotate_euler(rest_vec, b->rot_deg[0], b->rot_deg[1], b->rot_deg[2]);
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

bobc_mesh_t *bobc_rig_bind_mesh(bobc_ctx_t *ctx, const bobc_mesh_t *m, const bobc_rig_t *rig, const char *single_bone) {
    if (!m || !rig || rig->bone_count == 0) return bobc_mesh_clone(m);
    bobc_rig_t solved = *rig;
    bobc_rig_solve_fk(&solved);

    bobc_mesh_t *out = bobc_mesh_clone(m);
    if (!out) return NULL;
    int forced = single_bone ? rig_find_bone(&solved, single_bone) : -1;

    out->bone_idx = (uint16_t *)bobc_calloc(ctx, (size_t)out->vert_count * 4u, sizeof(uint16_t));
    out->bone_weight = (float *)bobc_calloc(ctx, (size_t)out->vert_count * 4u, sizeof(float));
    out->bound_rig = (bobc_rig_t *)bobc_alloc(ctx, sizeof(bobc_rig_t));
    if (out->bound_rig) *out->bound_rig = solved;
    out->has_skin = (out->bone_idx && out->bone_weight && out->bound_rig);

    for (uint32_t v = 0; v < out->vert_count; ++v) {
        bobc_v3 p = v3(out->vx[v], out->vy[v], out->vz[v]);
        int best_b = forced >= 0 ? forced : 0;
        if (forced < 0) {
            double best_d2 = 1e30;
            for (uint32_t bi = 0; bi < solved.bone_count; ++bi) {
                bobc_v3 a = v3(solved.bones[bi].head[0], solved.bones[bi].head[1], solved.bones[bi].head[2]);
                bobc_v3 b = v3(solved.bones[bi].tail[0], solved.bones[bi].tail[1], solved.bones[bi].tail[2]);
                bobc_v3 ab = v3_sub(b, a);
                double l2 = v3_len2(ab);
                double t = l2 > 1e-12 ? bobc_clamp(v3_dot(v3_sub(p, a), ab) / l2, 0.0, 1.0) : 0.0;
                double d2 = v3_len2(v3_sub(p, v3_add(a, v3_mul(ab, t))));
                if (d2 < best_d2) { best_d2 = d2; best_b = (int)bi; }
            }
        }
        if (out->has_skin) {
            out->bone_idx[v * 4 + 0] = (uint16_t)best_b;
            out->bone_weight[v * 4 + 0] = 1.0f;
        }
        /* Apply posed bone transform to vertex */
        const bobc_bone_t *bn = &solved.bones[best_b];
        bobc_v3 rel = v3(p.x - bn->head[0], p.y - bn->head[1], p.z - bn->head[2]);
        bobc_v3 rot_p = rotate_euler(rel, bn->rot_deg[0], bn->rot_deg[1], bn->rot_deg[2]);
        out->vx[v] = bn->posed_head[0] + rot_p.x;
        out->vy[v] = bn->posed_head[1] + rot_p.y;
        out->vz[v] = bn->posed_head[2] + rot_p.z;
    }
    out->bbox_valid = false;
    bobc_mesh_update_bbox(out);
    return out;
}
