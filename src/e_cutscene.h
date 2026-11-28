/*
 * e_cutscene.h - the cutscene player (docs/formats.md sections 6 and 8.4): the
 * clock with its waits, the camera and actor tracks, the events and the
 * subtitles of one e_cutscene (e_assets.h).
 *
 * Internal to the engine: the engine owns one e_cutplayer, and the game uses it
 * through the e_cutscene_* functions of e_engine.h, which document the
 * behaviour. Nothing here allocates or reads anything but the cutscene.
 */
#ifndef E_CUTSCENE_H
#define E_CUTSCENE_H

#include "e_types.h"
#include "e_config.h"
#include "e_assets.h"
#include "e_camera.h"
#include "e_rendering.h"

/* The animation clock of one actor: it runs while the cutscene waits for the
 * player. 8 bytes. */
typedef struct e_cut_clock {
    e_fx     time;      /* seconds into the current animation */
    uint16_t run;       /* 1 + the first key of the current run of keys with
                           that animation; 0: not started */
    uint16_t pad;
} e_cut_clock;

typedef struct e_cutplayer {
    const e_cutscene *cut;  /* playing or last played, NULL: none */
    e_fx     time;          /* seconds from the start, waits not counted */
    uint16_t ev_next;       /* first event not yet taken by the game */
    uint16_t ev_ready;      /* events before this one have happened */
    uint16_t sub_wait;      /* no waiting subtitle before this one is left */
    uint8_t  running;
    uint8_t  waiting;       /* stopped at the subtitle sub_wait */
    e_cut_clock clocks[E_CUTSCENE_MAX_ACTORS];
} e_cutplayer;

/* Forgets the cutscene (no player pose, no pending event). */
void e_cut_reset(e_cutplayer *p);

/* Starts `cut` at time 0. Returns 0 and changes nothing when it cannot (see
 * e_cutscene_play_data). `data` is the current scene. */
int e_cut_play(e_cutplayer *p, const e_cutscene *cut, const e_game_data *data);

/* Advances by dt seconds; returns 1 while the cutscene goes on. */
int e_cut_step(e_cutplayer *p, e_fx dt);

/* Resumes after a waiting subtitle (nothing otherwise). */
void e_cut_advance(e_cutplayer *p);

/* Ends the cutscene: every remaining event happens. */
void e_cut_skip(e_cutplayer *p);

/* The next event that happened and was not taken yet, or -1. */
int e_cut_take_event(e_cutplayer *p);

/* Places the camera on the camera track (untouched without camera keys). */
void e_cut_camera_apply(const e_cutplayer *p, e_camera *cam);

/* The pose of the `player` actor now (after the end: at the end). Returns 0
 * without a cutscene or without that actor. */
int e_cut_player(const e_cutplayer *p, e_vec3 *pos, e_angle *yaw);

/* Queues the actors and the subtitle of the running cutscene for the next
 * frame. */
void e_cut_draw(const e_cutplayer *p, e_renderer *r);

#endif /* E_CUTSCENE_H */
