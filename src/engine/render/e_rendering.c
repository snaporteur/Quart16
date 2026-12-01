/*
 * e_rendering.c - the renderer object: its constants, the queue of dynamic
 * objects, and one frame as a sequence of stages. The pipeline is described in
 * e_rendering.h.
 */
#include "e_render_internal.h"

#include <string.h>

/* ------------------------------------------------------------------------- */
/* Init and submission                                                       */
/* ------------------------------------------------------------------------- */

int e_renderer_init(e_renderer *r, const e_game_data *data, e_arena *persistent)
{
    memset(r, 0, sizeof(*r));
    r->use_pvs = 1;
    r->band_color = E_ARENA_NEW(persistent, e_color, E_SCREEN_W * E_BAND_H);
    r->band_depth = E_ARENA_NEW(persistent, uint16_t, E_SCREEN_W * E_BAND_H);
    if (r->band_color == NULL || r->band_depth == NULL) return 0;
    e_renderer_set_data(r, data);
    return 1;
}

/* Fog level L at depth Z is round(L_max * (Z - start) / (end - start)): level k
 * starts at start + (k - 1/2) / L_max * (end - start). start and end come from
 * the game data (the scene's fog); fog_end == 0 (hand-built data) means the
 * E_FOG_START / E_DRAW_DISTANCE defaults. With the fog off (start == end ==
 * E_DRAW_DISTANCE) every level starts at the far plane, so nothing on screen is
 * fogged. The far view multiplies both by E_FAR_SCALE. */
static void r_fog_setup(e_renderer *r, const e_game_data *data)
{
    e_fx fs = E_FOG_START, fe = E_DRAW_DISTANCE;
    int k;
    if (data->fog_end > 0) {
        fs = data->fog_start;
        fe = data->fog_end;
    }
    E_ASSERT(fs >= 0 && fs <= fe && fe <= E_DRAW_DISTANCE);
    if (E_FAR_VIEW && r->far_view) {
        fs *= E_FAR_SCALE;
        fe *= E_FAR_SCALE;
    }
    r->fog_z[0] = 0;
    for (k = 1; k < E_FOG_LEVELS; k++) {
        r->fog_z[k] = fs + (e_fx)(((int64_t)(fe - fs) * (2 * k - 1)) /
                                  (2 * (E_FOG_LEVELS - 1)));
    }
}

void e_renderer_set_data(e_renderer *r, const e_game_data *data)
{
    r->data = data;
    r->ndynamic = 0;
    e_overlay_clear(&r->overlay);

    r_fog_setup(r, data);
    r->light_top = e_render_light(data, 0, E_FX_ONE, 0);
    r->light_side[0] = e_render_light(data, E_FX_ONE, 0, 0);
    r->light_side[1] = e_render_light(data, -E_FX_ONE, 0, 0);
    r->light_side[2] = e_render_light(data, 0, 0, E_FX_ONE);
    r->light_side[3] = e_render_light(data, 0, 0, -E_FX_ONE);
}

static int r_submit(e_renderer *r, uint16_t prefab, e_vec3 pos, e_angle yaw, e_angle pitch,
                    e_angle roll, int anim, e_fx time)
{
    e_dynamic *d;
    if (prefab >= r->data->nprefabs || r->ndynamic >= E_MAX_DYNAMIC) {
        r->dynamic_dropped++;
        return 0;
    }
    d = &r->dynamic[r->ndynamic++];
    d->pos = pos;
    d->time = time;
    d->prefab = prefab;
    d->yaw = yaw;
    d->pitch = pitch;
    d->roll = roll;
    d->anim = (int16_t)(anim < 0 || anim > 255 ? -1 : anim);
    return 1;
}

int e_renderer_submit(e_renderer *r, uint16_t prefab, e_vec3 pos, e_angle yaw)
{
    return r_submit(r, prefab, pos, yaw, 0, 0, -1, 0);
}

int e_renderer_submit_anim(e_renderer *r, uint16_t prefab, e_vec3 pos, e_angle yaw, int anim,
                           e_fx time)
{
    return r_submit(r, prefab, pos, yaw, 0, 0, anim, time);
}

int e_renderer_submit_rot(e_renderer *r, uint16_t prefab, e_vec3 pos, e_angle yaw, e_angle pitch,
                          e_angle roll)
{
    return r_submit(r, prefab, pos, yaw, pitch, roll, -1, 0);
}

/* ------------------------------------------------------------------------- */
/* The frame                                                                 */
/* ------------------------------------------------------------------------- */

/* Starts the frame: the view, and the buffers of the transform stage. */
static void r_frame_begin(e_render_frame *f, e_renderer *r, const e_camera *cam, e_world *w,
                          e_arena *arena)
{
    memset(f, 0, sizeof(*f));
    f->r = r;
    f->data = r->data;
    f->w = w;
    f->arena = arena;
    e_view_setup(&f->view, cam);
    e_view_set_far(&f->view, e_world_draw_distance(w));
    if (E_FAR_VIEW && r->far_view != w->far_view) {
        r->far_view = w->far_view;
        r_fog_setup(r, r->data);
    }

    f->inst = E_ARENA_NEW(arena, e_render_inst, E_MAX_INSTANCES_VISIBLE);
    f->verts = E_ARENA_NEW(arena, e_rvert, E_MAX_VERTS);
    f->tris = E_ARENA_NEW(arena, e_render_tri, E_MAX_TRIS);
    f->planes = E_ARENA_NEW(arena, e_render_plane, E_RENDER_MAX_PLANES);
    if (f->inst && f->verts && f->tris && f->planes) {
        f->icap = E_MAX_INSTANCES_VISIBLE;
        f->vcap = E_MAX_VERTS;
        f->tcap = E_MAX_TRIS;
        f->pcap = E_RENDER_MAX_PLANES;
    }
}

void e_renderer_frame(e_renderer *r, const e_camera *cam, e_world *w, e_arena *frame,
                      e_target_fn target, e_present_fn present, void *user, e_stats *st)
{
    e_render_frame f;
    e_render_bins bins;
    uint32_t t0, t1, t2, raster_us, present_us;

    t0 = e_platform_time_us();
    r_frame_begin(&f, r, cam, w, frame);
    if (!r->no_world) e_render_cull(&f);
    t1 = e_platform_time_us();
    if (!r->no_world) e_render_transform(&f);
    e_render_bin(&f, &bins);
    t2 = e_platform_time_us();
    e_render_draw_bands(&f, &bins, target, present, user, &raster_us, &present_us);

    st->stage_us[E_STAGE_CULL] = t1 - t0;
    st->stage_us[E_STAGE_TRANSFORM] = t2 - t1;
    st->stage_us[E_STAGE_RASTER] = raster_us;
    st->stage_us[E_STAGE_PRESENT] = present_us;
    st->tris_submitted = f.submitted;
    st->tris_drawn = f.ntris;
    st->tris_dropped = f.dropped;
    st->verts_transformed = f.transformed;
    st->instances_drawn = f.ninst;
    st->chunks_drawn = f.chunks;
    st->verts_drawn = f.nverts;
    st->bin_entries = f.nbin;
    r->ndynamic = 0;
    r->no_world = 0;
    e_overlay_clear(&r->overlay);
}
