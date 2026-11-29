/*
 * e_vehicle_internal.h - the parts of the vehicle step, private to e_vehicle.c
 * and to the tests that measure their cost.
 */
#ifndef E_VEHICLE_INTERNAL_H
#define E_VEHICLE_INTERNAL_H

#include "e_play_internal.h"

/* The pose of a vehicle before the motion of a step. */
typedef struct e_veh_pose {
    e_fx    x, z;
    e_angle heading;
} e_veh_pose;

/*
 * Running over: actor `i`, alive and on foot, is inside vehicle v after its
 * motion. Returns 1 when the front or the back hit it (it then took damage, or
 * died), 0 otherwise. `before` is the pose before the motion.
 */
int e_veh__crush(e_engine *e, const e_vehicle *v, const e_veh_pose *before, int i,
                 const e_actor *a);

/* The living actors on foot inside vehicle v after its motion: run over when hit
 * hard enough, else pushed out of it. */
void e_veh__push_actors(e_engine *e, const e_vehicle *v, const e_veh_pose *before);

#endif /* E_VEHICLE_INTERNAL_H */
