/*
 * g_logic.c - the demo game's entity classes (g_logic.h).
 */
#include "game.h"
#include "e_play_classes.h"
#include "e_ui.h"
#include "data.h"

E_STATIC_ASSERT((int)DATA_ACTOR_TYPE_PLAYER == (int)G_POOL_PLAYER &&
                    (int)DATA_ACTOR_TYPE_PEDESTRIAN == (int)G_POOL_PEDESTRIAN &&
                    (int)DATA_ACTOR_TYPE_POLICE == (int)G_POOL_POLICE &&
                    (int)DATA_VEHICLE_TYPE_CAR == (int)G_POOL_CAR &&
                    (int)DATA_VEHICLE_TYPE_POLICE_CAR == (int)G_POOL_POLICE_CAR,
                classes_json_enums_match_g_defs);

static struct {
    e_vec3  place, snap;        /* where to put the player; the snapshot */
    e_angle place_yaw, snap_yaw;
    uint8_t place_set, snap_scene;
    int16_t cutscene;           /* asked for, or -1 */
    int16_t change;             /* point_changescene waiting to arrive, or -1 */
    int16_t text;               /* game_text entity on screen, or -1 */
} g_lg;

static const e_ent *g_lg_ent(e_engine *e, int ent)
{
    return &e_logic_get_data(e)->ents[ent];
}

static void g_lg_place(e_vec3 pos, e_angle yaw)
{
    g_lg.place = pos;
    g_lg.place_yaw = yaw;
    g_lg.place_set = 1;
}

/* Where the player stands, 1 m above the floor, in or out of a car. */
static e_vec3 g_lg_probe(e_engine *e)
{
    const e_actor *p = g_player();
    const e_body *b = &p->body;
    if (p->flags & E_ACTOR_IN_VEHICLE) b = &e_vehicle_get(e, p->vehicle)->body;
    return e_v3(b->x, b->y + E_FX(1), b->z);
}

/* ------------------------------------------------------------------------- */
/* Classes                                                                   */
/* ------------------------------------------------------------------------- */

static int g_lg_input(e_engine *e, int ent, const e_ent_msg *m)
{
    switch (g_lg_ent(e, ent)->cls) {
    case E_CLASS_PLAYER:
        if (m->input == DATA_IN_SELECT_WEAPON) {
            g_weapon_select(g_player_index(), (int)m->param);
            return 1;
        }
        if (m->input == DATA_IN_SET_WANTED) {
            g_police_set_wanted((int)m->param);
            return 1;
        }
        if (m->input == DATA_IN_SAVE_GAME || m->input == DATA_IN_LOAD_GAME) {
            g_save_ask(m->input == DATA_IN_LOAD_GAME);
            return 1;
        }
        if (m->input == DATA_IN_TOGGLE_FAR_VIEW) {
            (void)e_set_far_view(e, e_far_view(e) == 0);
            return 1;
        }
        if (m->input != DATA_IN_GIVE_AMMO) return 0;
        if (m->param > 0) {
            g_weapon_give(g_player_index(), 1,   /* the first weapon of the pool */
                          m->param > 999 ? 999 : (int)m->param);
        }
        return 1;
    case DATA_CLASS_POINT_CUTSCENE:
        if (m->input != DATA_IN_PLAY) return 0;
        g_lg.cutscene = (int16_t)e_logic_key(e, ent, DATA_KEY_POINT_CUTSCENE_CUTSCENE);
        return 1;
    case DATA_CLASS_POINT_CHANGESCENE:
        if (m->input != DATA_IN_CHANGE) return 0;
        g_lg.change = (int16_t)ent;
        g_get_state()->next_scene =
            (int16_t)e_logic_key(e, ent, DATA_KEY_POINT_CHANGESCENE_SCENE);
        g_get_state()->next_spawn =
            (int16_t)e_logic_key(e, ent, DATA_KEY_POINT_CHANGESCENE_SPAWN);
        return 1;
    case DATA_CLASS_GAME_TEXT:
        if (m->input == E_IN_SHOW) {
            *e_logic_value(e, ent) = e_logic_key(e, ent, DATA_KEY_GAME_TEXT_SECONDS);
            g_lg.text = (int16_t)ent;
        } else if (m->input == E_IN_HIDE) {
            if (g_lg.text == ent) g_lg.text = -1;
        } else {
            return 0;
        }
        return 1;
    default:
        return 0;
    }
}

static int g_lg_event(e_engine *e, int ent, int event, int32_t arg)
{
    const e_ent *t = g_lg_ent(e, ent);
    (void)arg;
    switch (t->cls) {
    case DATA_CLASS_TRIGGER_CHANGESCENE: {
        int use = e_logic_key(e, ent, DATA_KEY_TRIGGER_CHANGESCENE_USE) != 0;
        if (event != (use ? E_ENT_EV_USE : E_ENT_EV_TOUCH)) return 0;
        g_lg.change = -1;
        g_get_state()->next_scene =
            (int16_t)e_logic_key(e, ent, DATA_KEY_TRIGGER_CHANGESCENE_SCENE);
        g_get_state()->next_spawn =
            (int16_t)e_logic_key(e, ent, DATA_KEY_TRIGGER_CHANGESCENE_SPAWN);
        return 1;
    }
    case DATA_CLASS_TRIGGER_TELEPORT:
        if (event == E_ENT_EV_TOUCH) {
            const e_ent *to =
                g_lg_ent(e, (int)e_logic_key(e, ent, DATA_KEY_TRIGGER_TELEPORT_TARGET));
            if (to->scene == t->scene) {
                g_lg_place(e_v3(to->pos[0], to->pos[1], to->pos[2]), to->yaw);
            }
        }
        return 1;
    case DATA_CLASS_GAME_TEXT:
        if (event == E_ENT_EV_LEAVE && g_lg.text == ent) g_lg.text = -1;
        return 1;
    default:
        return 0;
    }
}

static void g_lg_frame(e_engine *e, e_fx dt)
{
    if (g_lg.text >= 0) {
        int32_t *left = e_logic_value(e, g_lg.text);
        *left -= dt;
        if (*left <= 0) g_lg.text = -1;
    }
}

/* Where the player was, for the snapshots. */
static void g_lg_on_state(e_engine *e, int event, int stack, int machine, int arg)
{
    (void)stack;
    (void)machine;
    if (event == E_GS_EV_SNAPSHOT) {
        const e_actor *p = g_player();
        g_lg.snap = g_lg_probe(e);
        g_lg.snap_yaw = p->heading;
        g_lg.snap_scene = (uint8_t)e_engine_world(e)->data->scene;
    } else if (event == E_GS_EV_RESTORE) {
        e_actor_revive(e, g_player_index());
        if (arg && g_lg.snap_scene == e_engine_world(e)->data->scene) {
            g_lg_place(g_lg.snap, g_lg.snap_yaw);
        }
    }
}

static const e_class_set g_lg_classes = { NULL, g_lg_input, g_lg_event, g_lg_frame };
static const e_class_set *const g_lg_sets[] = { &e_play_classes, &e_ui_classes, &g_lg_classes };
static const e_logic_config g_lg_config = { g_lg_sets, 3, g_lg_on_state };

/* ------------------------------------------------------------------------- */
/* Frame                                                                     */
/* ------------------------------------------------------------------------- */

void g_logic_init(e_engine *e)
{
    g_lg.place_set = 0;
    g_lg.snap_scene = 0;
    g_lg.cutscene = -1;
    g_lg.change = -1;
    g_lg.text = -1;
    (void)e_logic_init(e, &g_lg_config);
}

void g_logic_snapshot(e_fx pos[3], e_angle *yaw, int *scene)
{
    pos[0] = g_lg.snap.x;
    pos[1] = g_lg.snap.y;
    pos[2] = g_lg.snap.z;
    *yaw = g_lg.snap_yaw;
    *scene = g_lg.snap_scene;
}

void g_logic_loaded(const e_fx snap[3], e_angle snap_yaw, int snap_scene)
{
    g_lg.snap = e_v3(snap[0], snap[1], snap[2]);
    g_lg.snap_yaw = snap_yaw;
    g_lg.snap_scene = (uint8_t)snap_scene;
    g_lg.place_set = 0;
    g_lg.cutscene = -1;
    g_lg.change = -1;
    g_lg.text = -1;
}

void g_logic_on_event(e_engine *e, const e_play_event *ev)
{
    if (ev->kind == E_PLAY_PICKUP_TAKEN) {
        e_logic_send(e, 0, E_IN_HEAL, e_logic_key(e, ev->value, DATA_KEY_ITEM_PICKUP_HEALTH), 0);
    }
}

void g_logic_start(e_engine *e)
{
    e_logic_start(e);
}

void g_logic_update(e_engine *e, e_fx dt)
{
    e_vec3 p = g_lg_probe(e);
    e_play_set_activator(e);
    e_logic_update(e, dt, &p);
    if (g_lg.place_set) {
        g_lg.place_set = 0;
        g_place(e, g_lg.place.x, g_lg.place.z, g_lg.place_yaw);
    }
    if (g_lg.cutscene >= 0) {
        int id = g_lg.cutscene;
        g_lg.cutscene = -1;
        (void)g_cutscene_play(e, id);
    }
}

void g_logic_arrived(e_engine *e)
{
    int ent = g_lg.change;
    g_lg.change = -1;
    if (ent < 0) return;
    e_logic_fire(e, ent, DATA_OUT_ON_ARRIVE, 0, -1);
    g_logic_update(e, 0);
}

int g_logic_use(e_engine *e, const e_actor *player)
{
    return e_logic_use(e, e_v3(player->body.x, player->body.y + E_FX(1), player->body.z));
}

/* Fires `output` of the entities of class `cls` whose first key is `key`: the
 * live ones, or with `anywhere` those of the other scenes too (a cutscene can be
 * asked for from another one, and ends where it plays). */
static void g_lg_fire_all(e_engine *e, int cls, int32_t key, int output, int anywhere)
{
    const e_logic_data *d = e_logic_get_data(e);
    int i;
    for (i = 1; d != NULL && i < d->nents; i++) {
        int ok = anywhere ? !(e_logic_state(e, i) & E_ENTS_DISABLED) : e_logic_live(e, i);
        if (d->ents[i].cls == cls && ok && e_logic_key(e, i, 0) == key) {
            e_logic_fire(e, i, output, 0, 0);
        }
    }
}

void g_logic_cutscene_event(e_engine *e, int event)
{
    g_lg_fire_all(e, DATA_CLASS_CUTSCENE_EVENT, event, DATA_OUT_ON_EVENT, 0);
}

void g_logic_cutscene_end(e_engine *e, int cutscene)
{
    g_lg_fire_all(e, DATA_CLASS_POINT_CUTSCENE, cutscene, DATA_OUT_ON_END, 1);
}

/* ------------------------------------------------------------------------- */
/* On screen                                                                 */
/* ------------------------------------------------------------------------- */

int g_logic_objective(e_engine *e, int *metres)
{
    const e_game_data *d = e_engine_world(e)->data;
    int32_t text, ent;
    int s;
    *metres = -1;
    for (s = 0; s < E_MAX_GS_STACKS; s++) {
        if (!e_logic_state_data(e, s, DATA_STATE_OBJECTIVE, &text)) continue;
        if (e_logic_state_data(e, s, DATA_STATE_MARKER, &ent)) {
            const e_ent *t = g_lg_ent(e, (int)ent);
            if (t->scene == d->scene) {
                e_vec3 p = g_lg_probe(e);
                int dx = e_fxabs(t->pos[0] - p.x) / E_FX_ONE;
                int dz = e_fxabs(t->pos[2] - p.z) / E_FX_ONE;
                /* Within 12 % of the distance: enough for a figure on screen. */
                *metres = dx > dz ? dx + dz * 3 / 8 : dz + dx * 3 / 8;
            }
        }
        return (int)text;
    }
    return -1;
}

int g_logic_message(e_engine *e)
{
    return g_lg.text < 0 ? -1 : (int)e_logic_key(e, g_lg.text, DATA_KEY_GAME_TEXT_TEXT);
}
