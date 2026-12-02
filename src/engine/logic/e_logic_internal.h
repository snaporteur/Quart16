/*
 * e_logic_internal.h - the state of the logic module, private to it.
 */
#ifndef E_LOGIC_INTERNAL_H
#define E_LOGIC_INTERNAL_H

#include "e_logic.h"

/* A message waiting. 24 bytes. */
typedef struct e_logic_item {
    e_fx     due;        /* seconds left; <= 0: deliver */
    int32_t  param;
    uint32_t seq;        /* order of arrival, breaks ties */
    uint16_t target;     /* entity or machine */
    uint16_t activator;  /* entity, or E_LOGIC_NONE */
    uint16_t caller;     /* entity, E_LOGIC_NONE, or E_LOGIC_OF_MACHINE | machine */
    uint8_t  input;      /* input, listen id or variable */
    uint8_t  kind;       /* E_ITEM_* */
} e_logic_item;

enum { E_ITEM_INPUT = 0, E_ITEM_LISTEN = 1, E_ITEM_VAR = 2 };

#define E_LOGIC_OF_MACHINE 0x8000u

/* A running machine. */
typedef struct e_gs_frame {
    uint16_t machine;
    uint16_t state;      /* absolute */
    uint16_t snap;       /* state of the snapshot, E_LOGIC_NONE: none */
    uint16_t pad;
    e_fx     time;       /* seconds in the state (saturates) */
} e_gs_frame;

typedef struct e_gs_stack {
    e_gs_frame frames[E_MAX_GS_DEPTH];
    uint16_t   depth;
    uint16_t   serial;   /* changes whenever a state is entered or left */
} e_gs_stack;

typedef struct e_logic {
    const e_logic_config *cfg;
    const e_logic_data *data;
    uint32_t seq;
    uint32_t dropped;
    uint16_t nqueue;
    uint8_t  ntouched;
    uint8_t  settle;     /* 1: the next touched zones are not triggered */
    uint8_t  act_in_vehicle;  /* e_logic_set_activator */
    uint8_t  pad;
    int16_t  act_vehicle;     /* spawner of the vehicle driven, -1: none */
    uint16_t touched[E_LOGIC_TOUCHED];
    uint32_t groups[(E_MAX_GROUPS + 31) / 32];
    uint32_t flags[(E_MAX_GS_FLAGS + 31) / 32];
    uint32_t results[(E_MAX_GS_RESULTS + 31) / 32];
    uint32_t once[(E_MAX_ONCE + 31) / 32];
    int32_t  values[E_MAX_ENT_VALUES];
    int32_t  vars[E_MAX_GS_VARS];
    int32_t  snap_vars[E_MAX_GS_VARS];
    e_gs_stack stacks[E_MAX_GS_STACKS];
    e_logic_item queue[E_LOGIC_QUEUE];
    uint8_t  state[E_MAX_ENTS];
} e_logic;

/* The slot of the engine that holds the module (e_engine.c). */
struct e_logic **e_engine_logic(e_engine *e);

static E_INLINE e_logic *e_logic__get(e_engine *e)
{
    return *e_engine_logic(e);
}

static E_INLINE int e_logic__bit(const uint32_t *bits, unsigned i)
{
    return (int)((bits[i >> 5] >> (i & 31u)) & 1u);
}

static E_INLINE void e_logic__set_bit(uint32_t *bits, unsigned i, int on)
{
    uint32_t m = (uint32_t)1 << (i & 31u);
    bits[i >> 5] = on ? bits[i >> 5] | m : bits[i >> 5] & ~m;
}

/* Adds a message to the queue. */
void e_logic__push(e_logic *l, int kind, unsigned target, unsigned input, int32_t param,
                   e_fx delay, unsigned activator, unsigned caller);

/* Tells the class of an entity (the core ones, then the sets). */
int e_logic__event(e_engine *e, int ent, int event, int32_t arg);

/* e_gamestate.c */
void e_gs__start(e_engine *e);                                /* the project's roots */
void e_gs__tick(e_engine *e, e_fx dt);                        /* E_GS_AFTER */
void e_gs__deliver(e_engine *e, const e_logic_item *it);      /* LISTEN and VAR */
int  e_gs__running(const e_logic *l, unsigned machine);       /* on any stack */

#endif /* E_LOGIC_INTERNAL_H */
