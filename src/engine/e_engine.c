/*
 * e_engine.c - engine entry points and the engine state.
 *
 * Everything lives in the engine heap (e_memory.h):
 *   - e_init starts the heap, allocates the engine state and the renderer's
 *     band buffers from the persistent arena, sets up the world and the
 *     default camera, calls g_init, then seals the heap: the rest of it
 *     becomes the frame arena;
 *   - e_render empties the frame arena and runs the pipeline of
 *     e_rendering.h, which takes all its per-frame memory from it.
 * e_init can be called again (tests do): it restarts the heap, so every
 * pointer of the previous engine becomes invalid.
 */
#include "e_engine.h"
#include "e_memory.h"
#include "e_rendering.h"
#include "e_cutscene.h"
#include "e_play_internal.h"
#include "e_logic_internal.h"
#include "e_ui_internal.h"

#include <string.h>

/* Internal engine state. */
struct e_engine {
    const e_game_data *data;
    e_stats    stats;
    e_input    input;       /* input of the last e_update */
    e_camera   camera;
    e_world    world;
    e_renderer renderer;
    e_cutplayer cutscene;
    e_play     play;        /* the gameplay modules the game started */
    struct e_logic *logic;  /* the logic module, NULL: not started */
    struct e_ui *ui;        /* the panels (e_ui.c), NULL: not started */
};

/* Default camera: behind the spawn point, see e_engine_camera. */
#define E_DEFAULT_CAM_TARGET_Y E_FX(1)
#define E_DEFAULT_CAM_DISTANCE E_FX(6)
#define E_DEFAULT_CAM_HEIGHT   E_FX(2)

static void e_engine_heap_stats(e_engine *e)
{
    e_mem_stats ms;
    e_mem_get_stats(&ms);
    e->stats.heap_capacity = (uint32_t)ms.heap_size;
    e->stats.heap_persistent_used = (uint32_t)ms.persistent_used;
    e->stats.heap_persistent_peak = (uint32_t)ms.persistent_used; /* bump only */
    e->stats.heap_frame_used = (uint32_t)ms.frame_used;
    e->stats.heap_frame_peak = (uint32_t)ms.frame_high;
}

/* ------------------------------------------------------------------------- */
/* Lifecycle                                                                 */
/* ------------------------------------------------------------------------- */

e_engine *e_init(const e_game_data *data)
{
    e_engine *e;
    e_vec3 spawn;

    if (data == NULL || data->version != E_ASSETS_VERSION) {
        return NULL;
    }

    e_mem_init();
    e = E_ARENA_NEW(e_mem_persistent(), e_engine, 1);
    if (e == NULL) {
        return NULL;
    }
    memset(e, 0, sizeof(*e));
    e->data = data;
    if (!e_renderer_init(&e->renderer, data, e_mem_persistent())) {
        return NULL;
    }
    e_world_init(&e->world, data);
    e->world.far_view = E_FAR_VIEW == 2;

    spawn = e_v3(data->spawn_pos[0], data->spawn_pos[1] + E_DEFAULT_CAM_TARGET_Y,
                 data->spawn_pos[2]);
    e_camera_follow(&e->camera, spawn, data->spawn_yaw, E_DEFAULT_CAM_DISTANCE,
                    E_DEFAULT_CAM_HEIGHT);
    e_world_update_active(&e->world, e->camera.pos.x, e->camera.pos.z);

    g_init(e);
    e_mem_seal();
    e_engine_heap_stats(e);
    return e;
}

int e_set_scene(e_engine *e, const e_game_data *scene)
{
    const e_game_data *d;
    const uint8_t *ents;
    uint8_t far_view;
    E_ASSERT(e != NULL);
    d = e->data;
    if (scene == NULL || scene->version != E_ASSETS_VERSION || scene->materials != d->materials ||
        scene->textures != d->textures || scene->meshes != d->meshes ||
        scene->prefabs != d->prefabs || scene->nprefabs != d->nprefabs) {
        return 0;
    }
    e->data = scene;
    e_cut_reset(&e->cutscene);
    e_renderer_set_data(&e->renderer, scene);
    ents = e->world.ents;
    far_view = e->world.far_view;
    e_world_init(&e->world, scene);
    e->world.ents = ents;
    e->world.far_view = far_view;
    e_world_update_active(&e->world, scene->spawn_pos[0], scene->spawn_pos[2]);
    return 1;
}

int e_set_far_view(e_engine *e, int on)
{
    E_ASSERT(e != NULL);
    if (!E_FAR_VIEW) return 0;
    e->world.far_view = on != 0;
    e_world_update_active(&e->world, e->camera.pos.x, e->camera.pos.z);
    return 1;
}

int e_far_view(const e_engine *e)
{
    E_ASSERT(e != NULL);
    return E_FAR_VIEW ? e->world.far_view : -1;
}

void e_update(e_engine *e, const e_input *in, e_fx dt)
{
    uint32_t t0;

    E_ASSERT(e != NULL && in != NULL);
    t0 = e_platform_time_us();

    e->input = *in;
    g_update(e, in, dt);

    e->stats.stage_us[E_STAGE_UPDATE] = e_platform_time_us() - t0;
}

void e_render(e_engine *e, e_present_fn present, void *user)
{
    e_render_to(e, NULL, present, user);
}

void e_render_to(e_engine *e, e_target_fn target, e_present_fn present, void *user)
{
    uint32_t k, total = 0;

    E_ASSERT(e != NULL && present != NULL);
    e_mem_frame_reset();
    e_renderer_frame(&e->renderer, &e->camera, &e->world, e_mem_frame(), target, present,
                     user, &e->stats);
    for (k = 0; k < E_STAGE_COUNT; k++) total += e->stats.stage_us[k];
    e->stats.frame_us = total;
    e->stats.frame++;
    e_engine_heap_stats(e);
}

const e_stats *e_get_stats(const e_engine *e)
{
    E_ASSERT(e != NULL);
    return &e->stats;
}

/* ------------------------------------------------------------------------- */
/* Camera, world and drawing                                                 */
/* ------------------------------------------------------------------------- */

e_camera *e_engine_camera(e_engine *e)
{
    E_ASSERT(e != NULL);
    return &e->camera;
}

e_world *e_engine_world(e_engine *e)
{
    E_ASSERT(e != NULL);
    return &e->world;
}

e_play *e_engine_play(e_engine *e)
{
    E_ASSERT(e != NULL);
    return &e->play;
}

struct e_logic **e_engine_logic(e_engine *e)
{
    E_ASSERT(e != NULL);
    return &e->logic;
}

struct e_ui **e_engine_ui(e_engine *e)
{
    E_ASSERT(e != NULL);
    return &e->ui;
}

int e_cutscene_play(e_engine *e, int id)
{
    E_ASSERT(e != NULL);
    if (id < 0 || id >= e->data->ncutscenes) return 0;
    return e_cutscene_play_data(e, &e->data->cutscenes[id]);
}

int e_cutscene_play_data(e_engine *e, const e_cutscene *cut)
{
    E_ASSERT(e != NULL);
    if (!e_cut_play(&e->cutscene, cut, e->data)) return 0;
    e_cut_camera_apply(&e->cutscene, &e->camera);
    return 1;
}

int e_cutscene_step(e_engine *e, const e_input *in, e_fx dt)
{
    E_ASSERT(e != NULL);
    if (!e->cutscene.running) return 0;
    if (in != NULL && (in->pressed & E_CUTSCENE_BTN_SKIP)) {
        e_cut_skip(&e->cutscene);
    } else if (in != NULL && (in->pressed & E_CUTSCENE_BTN_NEXT)) {
        e_cut_advance(&e->cutscene);
    }
    (void)e_cut_step(&e->cutscene, dt);
    e_cut_camera_apply(&e->cutscene, &e->camera);
    e_cut_draw(&e->cutscene, &e->renderer);
    return e->cutscene.running;
}

void e_cutscene_advance(e_engine *e)
{
    E_ASSERT(e != NULL);
    e_cut_advance(&e->cutscene);
}

void e_cutscene_skip(e_engine *e)
{
    E_ASSERT(e != NULL);
    e_cut_skip(&e->cutscene);
}

int e_cutscene_running(const e_engine *e)
{
    E_ASSERT(e != NULL);
    return e->cutscene.running;
}

int e_cutscene_waiting(const e_engine *e)
{
    E_ASSERT(e != NULL);
    return e->cutscene.waiting;
}

int e_cutscene_event(e_engine *e)
{
    E_ASSERT(e != NULL);
    return e_cut_take_event(&e->cutscene);
}

int e_cutscene_player(const e_engine *e, e_vec3 *pos, e_angle *yaw)
{
    E_ASSERT(e != NULL);
    return e_cut_player(&e->cutscene, pos, yaw);
}

void e_draw_text(e_engine *e, int x, int y, const char *text, e_color color)
{
    E_ASSERT(e != NULL);
    e_overlay_text(&e->renderer.overlay, e->data->font, x, y, text, color);
}

void e_draw_rect(e_engine *e, int x, int y, int w, int h, e_color color)
{
    E_ASSERT(e != NULL);
    e_overlay_rect(&e->renderer.overlay, x, y, w, h, color);
}

void e_draw_dim(e_engine *e, int x, int y, int w, int h)
{
    E_ASSERT(e != NULL);
    e_overlay_dim(&e->renderer.overlay, x, y, w, h);
}

void e_draw_image(e_engine *e, int x, int y, int image)
{
    E_ASSERT(e != NULL);
    if (e->data->ui == NULL || image < 0 || image >= e->data->ui->nimages) return;
    e_overlay_image(&e->renderer.overlay, x, y, image);
}

void e_draw_no_world(e_engine *e, e_color color)
{
    E_ASSERT(e != NULL);
    e->renderer.no_world = 1;
    e->renderer.no_world_color = color;
}

void e_draw_prefab(e_engine *e, uint16_t prefab, e_vec3 pos, e_angle yaw)
{
    E_ASSERT(e != NULL);
    (void)e_renderer_submit(&e->renderer, prefab, pos, yaw);
}

void e_draw_prefab_anim(e_engine *e, uint16_t prefab, e_vec3 pos, e_angle yaw, int anim,
                        e_fx time)
{
    E_ASSERT(e != NULL);
    (void)e_renderer_submit_anim(&e->renderer, prefab, pos, yaw, anim, time);
}

void e_draw_prefab_rot(e_engine *e, uint16_t prefab, e_vec3 pos, e_angle yaw, e_angle pitch,
                       e_angle roll)
{
    E_ASSERT(e != NULL);
    (void)e_renderer_submit_rot(&e->renderer, prefab, pos, yaw, pitch, roll);
}
