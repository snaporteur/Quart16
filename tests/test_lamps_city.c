/*
 * test_lamps_city.c - the M6 props of data.c (task T15): the street lamps of
 * the 256 m city stand on the kerbs with their arm over the road, their light
 * is unlit, and the corpse, the weapons and the impact marker render next to
 * a lamp.
 *
 * The placement rules live in compiler/tests/gen_sample_assets.rs (which also
 * checks them on the generated map); this test checks the compiled data the
 * engine reads.
 *
 * Set E_TEST_PPM_DIR to a directory to save the props frame as a PPM image
 * (assets_props.ppm, assets_lamps.ppm):
 *     E_TEST_PPM_DIR=/tmp ./build/test_lamps_city
 */
#include "e_test.h"
#include "e_engine.h"
#include "e_math.h"
#include "e_rendering.h"

#include "../data.c"

#include <math.h>

E_TEST_GAME_STUBS()

#define FX(d) ((e_fx)floor((d) * 65536.0 + 0.5))
#define TO_D(x) ((double)(x) / 65536.0)

static e_color g_frame[E_SCREEN_W * E_SCREEN_H];

static void present_band(void *user, int y, int h, const e_color *pixels)
{
    int *bad = (int *)user;
    if (h != E_BAND_H) (*bad)++;
    else memcpy(g_frame + (size_t)y * E_SCREEN_W, pixels, sizeof(e_color) * E_SCREEN_W * (size_t)h);
}

static void write_ppm(const char *name)
{
    const char *dir = getenv("E_TEST_PPM_DIR");
    char path[1024];
    FILE *f;
    int i;
    if (dir == NULL) return;
    snprintf(path, sizeof(path), "%s/%s", dir, name);
    f = fopen(path, "wb");
    if (f == NULL) return;
    fprintf(f, "P6\n%d %d\n255\n", E_SCREEN_W, E_SCREEN_H);
    for (i = 0; i < E_SCREEN_W * E_SCREEN_H; i++) {
        unsigned char rgb[3];
        rgb[0] = E_COLOR_R8(g_frame[i]);
        rgb[1] = E_COLOR_G8(g_frame[i]);
        rgb[2] = E_COLOR_B8(g_frame[i]);
        fwrite(rgb, 1, 3, f);
    }
    fclose(f);
}

/* A street lamp of the map, in world coordinates. */
typedef struct lamp {
    e_fx x, y, z;
    e_angle yaw;
} lamp;

#define MAX_LAMPS 512
static lamp g_lamps[MAX_LAMPS];

/* Collects the street lamp instances of every chunk; returns their number. */
static int collect_lamps(void)
{
    const e_game_data *d = &g_game_data;
    int n = 0;
    unsigned c, i;
    for (c = 0; c < (unsigned)d->chunks_w * d->chunks_h; c++) {
        const e_chunk *ch = &d->chunks[c];
        e_fx ox = (e_fx)(c % d->chunks_w) * E_CHUNK_SIZE;
        e_fx oz = (e_fx)(c / d->chunks_w) * E_CHUNK_SIZE;
        for (i = 0; i < ch->ninstances; i++) {
            const e_instance *in = &ch->instances[i];
            if (in->prefab != DATA_PREFAB_STREETLAMP || n >= MAX_LAMPS) continue;
            g_lamps[n].x = ox + E_VTX_TO_FX(in->x);
            g_lamps[n].y = E_VTX_TO_FX(in->y);
            g_lamps[n].z = oz + E_VTX_TO_FX(in->z);
            g_lamps[n].yaw = in->yaw;
            n++;
        }
    }
    return n;
}

/* Every lamp stands on a sidewalk cell at its height, and the end of its arm
 * (1.3 m along the model's -Z, turned by the yaw like the renderer does) is
 * over a road cell. */
E_TEST(lamps_stand_on_kerbs_with_the_arm_over_the_road)
{
    e_engine *e = e_init(&g_game_data);
    const e_world *w;
    int n, i, bad = 0;
    E_REQUIRE(e != NULL);
    w = e_engine_world(e);
    n = collect_lamps();
    printf("  %d street lamps\n", n);
    E_CHECK(n > 100 && n < MAX_LAMPS);
    for (i = 0; i < n; i++) {
        const lamp *l = &g_lamps[i];
        const e_cell *at = e_world_cell_at_pos(w, l->x, l->z);
        e_fx tx = l->x - e_fxmul(e_sin(l->yaw), FX(1.3));
        e_fx tz = l->z - e_fxmul(e_cos(l->yaw), FX(1.3));
        const e_cell *tip = e_world_cell_at_pos(w, tx, tz);
        int ok = at->ground == DATA_GROUND_SIDEWALK && (at->flags & E_CELL_SOLID) == 0 &&
                 l->y == (e_fx)at->height * E_HEIGHT_STEP && tip->ground == DATA_GROUND_ROAD &&
                 tip->height == 0 && tip->flags == 0;
        if (!ok && bad++ < 5)
            fprintf(stderr, "    lamp at (%.2f, %.2f) yaw %u: cell ground %u, tip ground %u\n",
                    TO_D(l->x), TO_D(l->z), l->yaw, at->ground, tip->ground);
    }
    E_CHECK_EQ_INT(bad, 0);
}

/* The lamp head is unlit (OBJ `illum 0`), the pole is lit; the far mesh is
 * the authored one (16 triangles), not a bounding box. */
E_TEST(lamp_light_is_unlit)
{
    const e_game_data *d = &g_game_data;
    const e_prefab *pf = &d->prefabs[DATA_PREFAB_STREETLAMP];
    const e_mesh *m = pf->mesh[E_LOD_FULL];
    int unlit = 0, lit = 0, i;
    for (i = 0; i < m->nfaces; i++) {
        if (d->materials[m->faces[i].material].flags & E_MAT_UNLIT) unlit++;
        else lit++;
    }
    E_CHECK_EQ_INT(unlit, 10);
    E_CHECK_EQ_INT(lit, 22);
    E_REQUIRE(pf->mesh[E_LOD_BOX] != NULL);
    E_CHECK_EQ_INT(pf->mesh[E_LOD_BOX]->nfaces, 16);
    E_CHECK_EQ_INT(pf->lod_dist[E_LOD_BOX], E_DRAW_DISTANCE);
}

/* A renderer of our own on the engine's world, in a static arena. */
static uint8_t g_mem[E_HEAP_SIZE];
static e_arena g_persist, g_frame_arena;
static e_renderer g_r;

static const e_stats *render(e_engine *e, const e_camera *cam)
{
    static e_stats st;
    int bad = 0;
    e_arena_reset(&g_frame_arena);
    memset(&st, 0, sizeof(st));
    e_renderer_frame(&g_r, cam, e_engine_world(e), &g_frame_arena, NULL, present_band, &bad,
                     &st);
    E_CHECK_EQ_INT(bad, 0);
    return &st;
}

/* The lamp nearest to the spawn whose arm points north (yaw 0). */
static const lamp *lamp_near_spawn(int n)
{
    const lamp *best = NULL;
    double bd = 1e30;
    int i;
    for (i = 0; i < n; i++) {
        double dx = TO_D(g_lamps[i].x) - 131.0, dz = TO_D(g_lamps[i].z) - 108.0;
        if (g_lamps[i].yaw == 0 && dx * dx + dz * dz < bd) {
            bd = dx * dx + dz * dz;
            best = &g_lamps[i];
        }
    }
    return best;
}

/* The corpse, the pistol, the rifle and the impact next to the player, on the
 * sidewalk by a lamp, seen from the road; then the street with its lamps. */
E_TEST(props_render_next_to_a_lamp)
{
    e_engine *e = e_init(&g_game_data);
    e_camera cam;
    const lamp *l;
    const e_stats *st;
    e_fx y;
    E_REQUIRE(e != NULL);
    e_arena_init(&g_persist, g_mem, E_HEAP_SIZE / 3);
    e_arena_init(&g_frame_arena, g_mem + E_HEAP_SIZE / 3, E_HEAP_SIZE - E_HEAP_SIZE / 3);
    E_REQUIRE(e_renderer_init(&g_r, &g_game_data, &g_persist));
    l = lamp_near_spawn(collect_lamps());
    E_REQUIRE(l != NULL);
    y = l->y;

    /* Player standing, a corpse at its feet (head towards the west), a pistol
     * and a rifle at hand height (barrels west, so their length shows), an
     * impact on the pole. Offsets in metres from the lamp, east and south. */
    E_CHECK(e_renderer_submit(&g_r, DATA_PREFAB_PLAYER,
                              e_v3(l->x + FX(2.5), y, l->z + FX(1.0)), 0));
    E_CHECK(e_renderer_submit(&g_r, DATA_PREFAB_CORPSE,
                              e_v3(l->x + FX(1.8), y, l->z + FX(2.6)), 0x4000));
    E_CHECK(e_renderer_submit(&g_r, DATA_PREFAB_PISTOL,
                              e_v3(l->x + FX(0.9), y + FX(1.0), l->z + FX(0.2)), 0x4000));
    E_CHECK(e_renderer_submit(&g_r, DATA_PREFAB_RIFLE,
                              e_v3(l->x + FX(2.0), y + FX(1.0), l->z + FX(0.2)), 0x4000));
    E_CHECK(e_renderer_submit(&g_r, DATA_PREFAB_IMPACT,
                              e_v3(l->x, y + FX(1.6), l->z - FX(0.12)), 0));
    memset(&cam, 0, sizeof(cam));
    cam.pos = e_v3(l->x + FX(1.0), y + FX(2.2), l->z - FX(3.5));
    cam.yaw = 0x8000; /* looking south */
    cam.pitch = (e_angle)(int16_t)-3600; /* about 20 degrees down */
    st = render(e, &cam);
    write_ppm("assets_props.ppm");
    printf("  props view: tris %u, instances %u\n", st->tris_drawn, st->instances_drawn);
    E_CHECK_EQ_INT(st->tris_dropped, 0);
    E_CHECK(st->instances_drawn >= 6); /* the 5 props and the lamp, at least */

    /* Along the road to the east, at eye height: the lamps of both sides. */
    cam.pos = e_v3(l->x - FX(9.0), FX(1.8), l->z - FX(5.0));
    cam.yaw = 0xC000; /* looking east */
    cam.pitch = 0;
    st = render(e, &cam);
    write_ppm("assets_lamps.ppm");
    printf("  street view: tris %u, instances %u\n", st->tris_drawn, st->instances_drawn);
    E_CHECK_EQ_INT(st->tris_dropped, 0);
}
