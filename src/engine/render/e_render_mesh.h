/*
 * e_render_mesh.h - what instances are made of: meshes, the box that stands
 * for a distant object, the posed parts of a character and impostor sprites.
 * The rules are described in e_rendering.h.
 *
 * A part of e_render_transform.c: static functions, included there only, after
 * e_render_emit.h.
 */
#ifndef E_RENDER_MESH_H
#define E_RENDER_MESH_H

#include "e_render_emit.h"
#include "e_anim.h"

#include <string.h>

/* A face normal (e_face.n, 127 = 1.0) as a 16.16 vector: 65536 / 127, rounded
 * down. */
#define R_NORMAL_SCALE 516

static E_INLINE e_vec3 r_normal(const int8_t n[3])
{
    return e_v3((e_fx)n[0] * R_NORMAL_SCALE, (e_fx)n[1] * R_NORMAL_SCALE,
                (e_fx)n[2] * R_NORMAL_SCALE);
}

/* ---- Meshes -------------------------------------------------------------- */

/* Mesh m at pos, turned by yaw, pitch and roll, or by the matrix *rot when it
 * is not NULL (a character's part). Every face gets the fog level of depth
 * zfog: one level per instance, so that the faces of a box do not show a
 * patchwork of levels (horizontal faces still get theirs per row). skirt: the
 * vertices at the bottom of the mesh are moved down by E_RENDER_SKIRT. */
static void r_mesh(e_render_frame *f, const e_mesh *m, e_vec3 pos, e_angle yaw, e_angle pitch,
                   e_angle roll, const e_mat3 *rot, e_fx zfog, int skirt)
{
    const e_game_data *d = f->data;
    int tilted = pitch != 0 || roll != 0 || rot != NULL;
    e_mat3 model = rot != NULL ? *rot
                   : tilted    ? e_mat3_yaw_pitch_roll(yaw, pitch, roll)
                               : e_mat3_rot_y(yaw);
    e_mat3 mv = e_mat3_mul(&f->view.rot, &model);
    e_vec3 t = e_view_from_world(&f->view, pos);
    /* The sine and cosine of the yaw of an upright mesh. */
    e_fx sy = model.m[0][2], cy = model.m[0][0];
    /* e_face.light is for an unrotated mesh, in the sun it was made for. */
    const int relight = yaw != 0 || d->relight;
    size_t mark = e_arena_mark(f->arena);
    r_pv *pv = E_ARENA_NEW(f->arena, r_pv, m->nverts);
    uint32_t i;

    if (pv == NULL) {
        f->submitted += m->nfaces;
        f->dropped += m->nfaces;
        return;
    }
    for (i = 0; i < m->nverts; i++) {
        const e_vtx16 *q = &m->verts[i];
        e_vec3 p = e_v3(E_VTX_TO_FX(q->x), E_VTX_TO_FX(q->y), E_VTX_TO_FX(q->z));
        if (skirt && q->y <= m->bbox_min.y) p.y -= E_RENDER_SKIRT;
        pv[i].p = e_vec3_add(e_mat3_mul_vec(&mv, p), t);
        pv[i].idx = R_IDX_UNSET;
    }
    f->transformed += m->nverts;

    for (i = 0; i < m->nfaces; i++) {
        const e_face *face = &m->faces[i];
        const e_material *mat = &d->materials[face->material];
        r_pv *a = &pv[face->v[0]], *b = &pv[face->v[1]], *c = &pv[face->v[2]];
        uint8_t light = face->light;   /* baked for yaw 0 */
        r_attr at;

        if (tilted) {
            /* Rotate the normal by the whole orientation and relight it. */
            e_vec3 n = e_mat3_mul_vec(&model, r_normal(face->n));
            light = e_render_light(d, n.x, n.y, n.z);
        } else if (relight) {
            /* Rotate the normal by Ry(yaw) and relight it. */
            e_vec3 n = r_normal(face->n);
            light = e_render_light(d, e_fxmul(cy, n.x) + e_fxmul(sy, n.z), n.y,
                                   e_fxmul(cy, n.z) - e_fxmul(sy, n.x));
        }
        if ((face->flags & E_FACE_HORIZONTAL) && !tilted) {
            r_floor_attr(f, &at, face->material, light,
                         pos.y + E_VTX_TO_FX(m->verts[face->v[0]].y), zfog);
        } else {
            at.mat = face->material;
            at.light = e_render_light_level(mat, light);
            at.fog = e_render_fog_level(f->r, mat, zfog);
            at.plane = E_RENDER_NO_PLANE;
            if (mat->texture != E_NO_TEXTURE && m->uvs != NULL) {
                at.kind = E_RENDER_TEX;
                at.uv = &m->uvs[3 * i];
            } else {
                at.kind = E_RENDER_FLAT;
                at.uv = NULL;
            }
        }
        at.cull = !(face->flags & E_FACE_DOUBLE_SIDED);
        r_emit(f, a, b, c, &at);
    }
    e_arena_reset_to(f->arena, mark);
}

/* ---- Boxes --------------------------------------------------------------- */

/* Faces of a box, counter-clockwise from outside, over the corners
 * 0 (x0,y0,z0) 1 (x1,y0,z0) 2 (x1,y0,z1) 3 (x0,y0,z1) and 4..7 the same at y1.
 * No bottom. */
static const uint8_t r_box_faces[10][3] = {
    { 7, 6, 5 }, { 7, 5, 4 },   /* top, +Y */
    { 2, 1, 5 }, { 2, 5, 6 },   /* +X */
    { 0, 3, 7 }, { 0, 7, 4 },   /* -X */
    { 3, 2, 6 }, { 3, 6, 7 },   /* +Z */
    { 1, 0, 4 }, { 1, 4, 5 },   /* -Z */
};
/* The normal of each pair of faces. */
static const int8_t r_box_normals[5][3] = {
    { 0, 127, 0 }, { 127, 0, 0 }, { -127, 0, 0 }, { 0, 0, 127 }, { 0, 0, -127 },
};

/* The box that stands for mesh m at a distance: its extents in material mat,
 * drawn as a mesh built on the stack. */
static void r_box(e_render_frame *f, const e_mesh *m, uint8_t mat, e_vec3 pos, e_angle yaw,
                  e_angle pitch, e_angle roll, e_fx zfog, int skirt)
{
    e_vtx16 vt[8];
    e_face fc[10];
    e_mesh box;
    int k;
    for (k = 0; k < 8; k++) {
        vt[k].x = (k == 1 || k == 2 || k == 5 || k == 6) ? m->bbox_max.x : m->bbox_min.x;
        vt[k].y = k >= 4 ? m->bbox_max.y : m->bbox_min.y;
        vt[k].z = (k == 2 || k == 3 || k == 6 || k == 7) ? m->bbox_max.z : m->bbox_min.z;
    }
    for (k = 0; k < 10; k++) {
        const int8_t *n = r_box_normals[k >> 1];
        e_vec3 nf = r_normal(n);
        fc[k].v[0] = r_box_faces[k][0];
        fc[k].v[1] = r_box_faces[k][1];
        fc[k].v[2] = r_box_faces[k][2];
        fc[k].material = mat;
        fc[k].n[0] = n[0];
        fc[k].n[1] = n[1];
        fc[k].n[2] = n[2];
        fc[k].light = e_render_light(f->data, nf.x, nf.y, nf.z);
        fc[k].flags = k < 2 ? E_FACE_HORIZONTAL : 0;
    }
    memset(&box, 0, sizeof(box));
    box.verts = vt;
    box.faces = fc;
    box.nverts = 8;
    box.nfaces = 10;
    box.bbox_min = m->bbox_min;   /* for the skirt */
    r_mesh(f, &box, pos, yaw, pitch, roll, NULL, zfog, skirt);
}

/* ---- Characters ---------------------------------------------------------- */

/* A character at the full level: its parts posed (e_anim.h) and drawn one by
 * one, with the character's fog level. */
static E_INLINE void r_parts(e_render_frame *f, const e_render_inst *ri)
{
    const e_character *ch = ri->u.character;
    e_mat3 rot[E_CHARACTER_MAX_PARTS];
    e_vec3 joint[E_CHARACTER_MAX_PARTS];
    int i;
    e_anim_pose(ch, ri->aux, ri->time, ri->pos, ri->yaw, rot, joint);
    for (i = 0; i < ch->nparts; i++)
        r_mesh(f, ch->parts[i].mesh, joint[i], 0, 0, 0, &rot[i], ri->zfog, 0);
}

/* ---- Sprites ------------------------------------------------------------- */

/* An impostor sprite: an upright quad through the object's origin, facing the
 * camera (its right is the camera's right, horizontal since the camera has no
 * roll), textured with the sprite's atlas cell (half a texel inside it, so
 * that no neighbour bleeds in), with one fog level at its centre's depth. */
static void r_sprite(e_render_frame *f, const e_render_inst *ri)
{
    const e_impostor *im = ri->u.sprite;
    const e_material *m = &f->data->materials[im->material];
    e_vec3 right = e_v3(f->view.rot.m[0][0], 0, f->view.rot.m[0][2]);
    e_fx hw = im->width >> 1;
    e_vec3 b = e_v3(ri->pos.x, ri->pos.y + im->bottom, ri->pos.z);  /* bottom centre */
    e_vec3 ctr = e_v3(b.x, b.y + (im->height >> 1), b.z);
    e_vec3 side = e_vec3_scale(right, hw);
    r_pv p[4];
    e_uv uv[2][3];
    r_attr at;
    int16_t u0, u1, v0, v1;
    int col = ri->aux % im->cols, row = ri->aux / im->cols;
    const int16_t half = 1 << (E_UV_SHIFT - 1);

    u0 = (int16_t)(((col * im->sprite_w) << E_UV_SHIFT) + half);
    u1 = (int16_t)((((col + 1) * im->sprite_w) << E_UV_SHIFT) - half);
    v0 = (int16_t)(((row * im->sprite_h) << E_UV_SHIFT) + half);
    v1 = (int16_t)((((row + 1) * im->sprite_h) << E_UV_SHIFT) - half);
    if (ri->mirror) {
        int16_t t = u0;
        u0 = u1;
        u1 = t;
    }
    r_pv_world(f, &p[0], b.x - side.x, b.y, b.z - side.z);
    r_pv_world(f, &p[1], b.x + side.x, b.y, b.z + side.z);
    r_pv_world(f, &p[2], b.x + side.x, b.y + im->height, b.z + side.z);
    r_pv_world(f, &p[3], b.x - side.x, b.y + im->height, b.z - side.z);
    uv[0][0].u = u0; uv[0][0].v = v1;
    uv[0][1].u = u1; uv[0][1].v = v1;
    uv[0][2].u = u1; uv[0][2].v = v0;
    uv[1][0].u = u0; uv[1][0].v = v1;
    uv[1][1].u = u1; uv[1][1].v = v0;
    uv[1][2].u = u0; uv[1][2].v = v0;
    at.kind = m->texture != E_NO_TEXTURE ? E_RENDER_TEX : E_RENDER_FLAT;
    at.mat = im->material;
    at.light = e_render_light_level(m, 255);
    at.fog = e_render_fog_level(f->r, m,
                                e_vec3_dot(e_vec3_sub(ctr, f->view.pos), f->view.fwd));
    at.plane = E_RENDER_NO_PLANE;
    at.cull = 0;
    at.uv = uv[0];
    r_emit(f, &p[0], &p[1], &p[2], &at);
    at.uv = uv[1];
    r_emit(f, &p[0], &p[2], &p[3], &at);
}

#endif /* E_RENDER_MESH_H */
