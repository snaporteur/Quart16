/*
 * e_anim.h - limbed characters and sprite impostors: sampling an animation,
 * posing the parts down the skeleton, and picking the sprite of an impostor.
 *
 * Pure functions of the game data (e_assets.h), called by the renderer for the
 * objects it draws (e_rendering.c). No state, no allocation. The game only uses
 * e_character_anim, declared in e_engine.h.
 */
#ifndef E_ANIM_H
#define E_ANIM_H

#include "e_types.h"
#include "e_config.h"
#include "e_assets.h"
#include "e_math.h"

/*
 * The pose of character `ch` (at most E_CHARACTER_MAX_PARTS parts) standing at
 * `pos` and facing `yaw`, in animation `anim` at `time` seconds (negative: 0;
 * a looping animation wraps, another holds its last pose; an invalid `anim`
 * gives the rest pose). Writes, for each of its ch->nparts parts, the world
 * rotation of its mesh in rot[] and the world position of its joint (the
 * mesh's origin) in joint[].
 */
void e_anim_pose(const e_character *ch, int anim, e_fx time, e_vec3 pos, e_angle yaw,
                 e_mat3 *rot, e_vec3 *joint);

/*
 * The atlas cell of the sprite of impostor `im` that shows an object at `pos`
 * facing `yaw` as seen from `eye`: the stored direction nearest to the viewing
 * one, and the frame of animation `anim` at `time` (the last one at or before
 * that time, else the animation's first frame, else frame 0: also without a
 * character `ch`, or with an invalid `anim`). *mirror is set when the sprite
 * must be flipped (E_IMPOSTOR_MIRROR).
 */
uint16_t e_anim_sprite_cell(const e_impostor *im, const e_character *ch, int anim, e_fx time,
                            e_vec3 pos, e_angle yaw, e_vec3 eye, int *mirror);

#endif /* E_ANIM_H */
