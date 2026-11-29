/*
 * e_render_transform.c - stage 2 of the frame pipeline (e_rendering.h): the
 * visible chunks and instances become screen vertices and triangles.
 *
 * Everything that runs per vertex and per triangle is in this one translation
 * unit, so that the compiler can inline across it. It is written in three
 * parts, included here and nowhere else:
 *   e_render_emit.h   a triangle: near clipping, projection, culling, guard
 *                     band, limits; the horizontal planes
 *   e_render_grid.h   the surfaces of the cell grid
 *   e_render_mesh.h   meshes, boxes, characters and sprites
 */
#include "e_render_emit.h"
#include "e_render_grid.h"
#include "e_render_mesh.h"

void e_render_transform(e_render_frame *f)
{
    uint32_t i, n = e_world_active_count(f->w);

    for (i = 0; i < n; i++) {
        int cx = 0, cz = 0;   /* set by e_world_active_chunk (GCC cannot see it) */
        if (!f->chunk_visible[i]) continue;
        (void)e_world_active_chunk(f->w, i, &cx, &cz);
        r_grid_chunk(f, cx, cz);
    }
    for (i = 0; i < f->ninst; i++) {
        const e_render_inst *ri = &f->inst[i];
        switch (ri->kind) {
        case E_RENDER_INST_SPRITE:
            r_sprite(f, ri);
            break;
        case E_RENDER_INST_PARTS:
            r_parts(f, ri);
            break;
        case E_RENDER_INST_BOX:
            r_box(f, ri->u.mesh, ri->mat, ri->pos, ri->yaw, ri->pitch, ri->roll, ri->zfog,
                  ri->skirt);
            break;
        default:
            r_mesh(f, ri->u.mesh, ri->pos, ri->yaw, ri->pitch, ri->roll, NULL, ri->zfog,
                   ri->skirt);
            break;
        }
    }
}
