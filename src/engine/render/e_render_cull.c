/*
 * e_render_cull.c - stage 1 of the frame pipeline (e_rendering.h): which chunks
 * and which instances are drawn, and at which level of detail.
 */
#include "e_render_internal.h"
#include "e_anim.h"

/* The PVS mask that keeps every chunk of the window. */
#define R_PVS_ALL 0xFFFFFFFFu

/* The PVS mask of the camera (e_assets.h), or R_PVS_ALL when the PVS does not
 * apply: disabled, camera outside the map or above E_PVS_EYE_MAX, no PVS. */
static uint32_t r_pvs_mask(const e_renderer *r, const e_world *w, e_vec3 p)
{
    const e_chunk *ch;
    int gx, gz, level, k;
    if (!r->use_pvs || p.y > E_PVS_EYE_MAX || p.x < 0 || p.z < 0 || p.x >= w->size_x ||
        p.z >= w->size_z)
        return R_PVS_ALL;
    gx = (int)(p.x >> E_CELL_SHIFT);
    gz = (int)(p.z >> E_CELL_SHIFT);
    ch = e_world_chunk_of_cell(w, gx, gz);
    level = p.y > E_PVS_EYE_LOW;
    k = (level * E_PVS_REGIONS_SIDE + (gz & (E_CHUNK_CELLS - 1)) / E_PVS_REGION_CELLS) *
            E_PVS_REGIONS_SIDE +
        (gx & (E_CHUNK_CELLS - 1)) / E_PVS_REGION_CELLS;
    if (ch->npvs != E_PVS_MASKS) return R_PVS_ALL;
    if (E_FAR_VIEW && w->far_view) return ch->pvs_far != NULL ? ch->pvs_far[k] : R_PVS_ALL;
    return ch->pvs != NULL ? ch->pvs[k] : R_PVS_ALL;
}

/* The frustum test and the LOD depth (e_assets.h) of an object with full mesh
 * m0: 0 when it is outside the frustum, else 1 and its depth in *depth, at
 * least zmin. `radius` is the culling radius. */
static int r_depth(const e_view *v, const e_mesh *m0, e_vec3 pos, e_angle yaw, e_angle pitch,
                   e_angle roll, e_fx radius, e_fx zmin, e_fx *depth)
{
    const e_vec3 *f = &v->fwd;
    e_vec3 ctr = e_v3(E_VTX_TO_FX(m0->center.x), E_VTX_TO_FX(m0->center.y),
                      E_VTX_TO_FX(m0->center.z));
    e_fx sy, cy, dist, fx, fz;

    if (pitch != 0 || roll != 0) {
        /* Tilted: the sphere's centre turns with the whole orientation, and the
         * LOD and fog depth is the sphere's nearest depth (conservative). */
        e_mat3 rot = e_mat3_yaw_pitch_roll(yaw, pitch, roll);
        ctr = e_vec3_add(pos, e_mat3_mul_vec(&rot, ctr));
        if (!e_view_sphere_visible(v, ctr, radius)) return 0;
        *depth = e_fxmax(e_vec3_dot(e_vec3_sub(ctr, v->pos), *f) - m0->radius, zmin);
        return 1;
    }
    sy = e_sin(yaw);
    cy = e_cos(yaw);
    ctr = e_v3(pos.x + e_fxmul(cy, ctr.x) + e_fxmul(sy, ctr.z), pos.y + ctr.y,
               pos.z + e_fxmul(cy, ctr.z) - e_fxmul(sy, ctr.x));
    if (!e_view_sphere_visible(v, ctr, radius)) return 0;
    /* The smallest view depth of the mesh's bounding box. The box corner
     * nearest along the view axis is found per axis: in mesh space the view
     * axis is (fx, fwd.y, fz). Since the instance is dropped only once this
     * depth reaches the last LOD distance (the draw distance, full fog), it
     * never pops out. */
    fx = e_fxmul(cy, f->x) - e_fxmul(sy, f->z);
    fz = e_fxmul(sy, f->x) + e_fxmul(cy, f->z);
    dist = e_vec3_dot(e_vec3_sub(pos, v->pos), *f) +
           e_fxmin(e_fxmul(E_VTX_TO_FX(m0->bbox_min.x), fx),
                   e_fxmul(E_VTX_TO_FX(m0->bbox_max.x), fx)) +
           e_fxmin(e_fxmul(E_VTX_TO_FX(m0->bbox_min.y), f->y),
                   e_fxmul(E_VTX_TO_FX(m0->bbox_max.y), f->y)) +
           e_fxmin(e_fxmul(E_VTX_TO_FX(m0->bbox_min.z), fz),
                   e_fxmul(E_VTX_TO_FX(m0->bbox_max.z), fz));
    *depth = e_fxmax(dist, zmin);
    return 1;
}

/* Culls an object and picks its level of detail: appends it to the instance
 * list unless it is out of view or beyond its last LOD distance. anim, time:
 * its animation (anim < 0: none); skirt: a static instance; zmin: a lower bound
 * of the depth of any on-screen point of its chunk (0 for a dynamic object). */
static void r_cull_instance(e_render_frame *f, uint16_t prefab, e_vec3 pos, e_angle yaw,
                            e_angle pitch, e_angle roll, int anim, e_fx time, int skirt,
                            e_fx zmin)
{
    const e_prefab *pf;
    const e_mesh *m0;
    e_fx dist, radius, last, end;
    int tilted = pitch != 0 || roll != 0;
    e_render_inst *ri;

    if (prefab >= f->data->nprefabs) return;
    pf = &f->data->prefabs[prefab];
    m0 = pf->mesh[E_LOD_FULL];
    if (m0 == NULL) return;
    /* Posed limbs and sprites reach past the sphere of the mesh at rest. */
    radius = m0->radius;
    if (anim >= 0 || pf->impostor != NULL) radius += radius >> 1;
    if (!r_depth(&f->view, m0, pos, yaw, pitch, roll, radius, zmin, &dist)) return;

    if (f->ninst >= f->icap) {
        f->dropped++;
        return;
    }
    ri = &f->inst[f->ninst];
    ri->pos = pos;
    ri->zfog = dist;
    ri->time = time;
    ri->yaw = yaw;
    ri->pitch = pitch;
    ri->roll = roll;
    ri->aux = 0;
    ri->kind = E_RENDER_INST_MESH;
    ri->mat = pf->impostor_material;
    ri->mirror = 0;
    ri->skirt = (uint8_t)skirt;
    ri->u.mesh = m0;
    /* In the far view the level that reaches the last distance goes on up to
     * `end`. */
    last = pf->lod_dist[E_LOD_IMPOSTOR];
    end = E_FAR_VIEW && f->w->far_view ? last * E_FAR_SCALE : last;
#define R_LOD_END(l) (pf->lod_dist[l] == last ? end : pf->lod_dist[l])
    if (dist < R_LOD_END(E_LOD_FULL)) {
        const e_character *ch = pf->character;
        if (ch != NULL && anim >= 0 && anim < ch->nanims && !tilted &&
            ch->nparts <= E_CHARACTER_MAX_PARTS) {
            ri->kind = E_RENDER_INST_PARTS;
            ri->u.character = ch;
            ri->aux = (uint16_t)anim;
        }
    } else if (pf->mesh[E_LOD_BOX] != NULL && dist < R_LOD_END(E_LOD_BOX)) {
        ri->u.mesh = pf->mesh[E_LOD_BOX];
    } else if (dist < end) {
        if (pf->impostor != NULL && !tilted) {
            int mirror;
            ri->kind = E_RENDER_INST_SPRITE;
            ri->aux = e_anim_sprite_cell(pf->impostor, pf->character, anim, time, pos, yaw,
                                         f->view.pos, &mirror);
            ri->mirror = (uint8_t)mirror;
            ri->u.sprite = pf->impostor;
        } else {
            ri->kind = E_RENDER_INST_BOX;
        }
    } else {
        return;
    }
    f->ninst++;
#undef R_LOD_END
}

/* The instances placed in chunk ch, whose corner is at (ox, oz). */
static void r_cull_chunk_instances(e_render_frame *f, const e_chunk *ch, e_fx ox, e_fx oz)
{
    /* Every on-screen point of the chunk is at least this deep. Once the chunk
     * leaves the window (32 m, far view 64 m) it is past 26 m (52 m): full fog. */
    e_fx zmin = e_render_min_depth(&f->view, ox, ox + E_CHUNK_SIZE, oz, oz + E_CHUNK_SIZE);
    uint32_t k;
    for (k = 0; k < ch->ninstances; k++) {
        const e_instance *in = &ch->instances[k];
        e_vec3 pos;
        if (e_world_ent_has(f->w, in->entity, E_ENTS_ABSENT | E_ENTS_KILLED | E_ENTS_HIDDEN)) {
            continue;
        }
        pos = e_v3(ox + E_VTX_TO_FX(in->x), E_VTX_TO_FX(in->y), oz + E_VTX_TO_FX(in->z));
        if (f->w->nmoves != 0 && in->entity != 0) {
            const e_ent_move *m = e_world_move_of(f->w, in->entity);
            if (m != NULL) {
                /* It may stand in another chunk. */
                r_cull_instance(f, in->prefab, e_vec3_add(pos, m->d),
                                (e_angle)(in->yaw + m->yaw), in->pitch, in->roll, -1, 0, 0, 0);
                continue;
            }
        }
        r_cull_instance(f, in->prefab, pos, in->yaw, in->pitch, in->roll, -1, 0, 1, zmin);
    }
}

void e_render_cull(e_render_frame *f)
{
    e_renderer *r = f->r;
    e_world *w = f->w;
    const e_vec3 eye = f->view.pos;
    uint32_t i, n, mask = r_pvs_mask(r, w, eye);
    int side = e_world_window_side(w);
    int ccx = (int)(eye.x >> E_CHUNK_SHIFT), ccz = (int)(eye.z >> E_CHUNK_SHIFT);

    r->pvs_culled = 0;
    e_world_update_active(w, eye.x, eye.z);
    n = e_world_active_count(w);
    for (i = 0; i < n; i++) {
        int cx, cz;
        const e_chunk *ch = e_world_active_chunk(w, i, &cx, &cz);
        e_fx ox = (e_fx)cx << E_CHUNK_SHIFT, oz = (e_fx)cz << E_CHUNK_SHIFT;
        /* The chunk's bit in a PVS mask: its place in the window. */
        int bit = (cz - ccz + side / 2) * side + (cx - ccx + side / 2);
        f->chunk_visible[i] = (uint8_t)e_view_box_visible(
            &f->view,
            e_v3(ox + E_VTX_TO_FX(ch->bbox_min.x), E_VTX_TO_FX(ch->bbox_min.y),
                 oz + E_VTX_TO_FX(ch->bbox_min.z)),
            e_v3(ox + E_VTX_TO_FX(ch->bbox_max.x), E_VTX_TO_FX(ch->bbox_max.y),
                 oz + E_VTX_TO_FX(ch->bbox_max.z)));
        if (!f->chunk_visible[i]) continue;
        /* The mask (when there is one) covers exactly the window centred on
         * the camera's chunk, which is the active set inside the map. */
        if (mask != R_PVS_ALL && !((mask >> bit) & 1u)) {
            f->chunk_visible[i] = 0;
            r->pvs_culled++;
            continue;
        }
        f->chunks++;
        r_cull_chunk_instances(f, ch, ox, oz);
    }
    for (i = 0; i < r->ndynamic; i++) {
        const e_dynamic *dy = &r->dynamic[i];
        r_cull_instance(f, dy->prefab, dy->pos, dy->yaw, dy->pitch, dy->roll, dy->anim,
                        dy->time, 0, 0);
    }
}
