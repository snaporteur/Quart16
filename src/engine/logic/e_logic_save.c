/*
 * e_logic_save.c - the logic's part of a saved game (e_logic_save_part,
 * e_save.h): the block of e_logic without its pointers, the zones and the
 * activator. Its size depends on the data only (counts of entities, values and
 * variables), the queue being written whole.
 */
#include "e_logic_internal.h"
#include "e_save.h"

#include <string.h>

/* What goes, in this order: seq, nqueue and a pad, then the arrays. */
#define LS_HEAD 8u

static uint32_t ls_size_of(const e_logic *l)
{
    const e_logic_data *d = l->data;
    return LS_HEAD + (uint32_t)(sizeof(l->groups) + sizeof(l->flags) + sizeof(l->results) +
                                sizeof(l->once) + sizeof(l->stacks) + sizeof(l->queue)) +
           4u * ((uint32_t)d->nslots + 2u * (uint32_t)d->nvars) + (uint32_t)d->nents;
}

static uint32_t ls_size(e_engine *e)
{
    const e_logic *l = e_logic__get(e);
    return l == NULL ? 0 : ls_size_of(l);
}

/* Copies n bytes to or from the blob, moving its cursor. */
static void ls_out(uint8_t **at, const void *src, size_t n)
{
    memcpy(*at, src, n);
    *at += n;
}

static void ls_in(const uint8_t **at, void *dst, size_t n)
{
    memcpy(dst, *at, n);
    *at += n;
}

static void ls_write(e_engine *e, uint8_t *out)
{
    const e_logic *l = e_logic__get(e);
    const e_logic_data *d;
    uint16_t head[2];
    if (l == NULL) return;
    d = l->data;
    head[0] = l->nqueue;
    head[1] = 0;
    ls_out(&out, &l->seq, 4);
    ls_out(&out, head, 4);
    ls_out(&out, l->groups, sizeof(l->groups));
    ls_out(&out, l->flags, sizeof(l->flags));
    ls_out(&out, l->results, sizeof(l->results));
    ls_out(&out, l->once, sizeof(l->once));
    ls_out(&out, l->stacks, sizeof(l->stacks));
    ls_out(&out, l->queue, sizeof(l->queue));
    ls_out(&out, l->values, 4u * d->nslots);
    ls_out(&out, l->vars, 4u * d->nvars);
    ls_out(&out, l->snap_vars, 4u * d->nvars);
    ls_out(&out, l->state, d->nents);
}

/* Whether the stacks and the queue of a blob (at `q`: the stacks, then the
 * queue) name what the data has. */
static int ls_valid(const e_logic_data *d, uint16_t nqueue, const uint8_t *q)
{
    e_gs_stack stacks[E_MAX_GS_STACKS];
    e_logic_item it;
    int s, k;
    if (nqueue > E_LOGIC_QUEUE) return 0;
    memcpy(stacks, q, sizeof(stacks));
    q += sizeof(stacks);
    for (s = 0; s < E_MAX_GS_STACKS; s++) {
        if (stacks[s].depth > E_MAX_GS_DEPTH) return 0;
        for (k = 0; k < stacks[s].depth; k++) {
            if (stacks[s].frames[k].machine >= d->nmachines) return 0;
        }
    }
    for (k = 0; k < nqueue; k++) {
        unsigned target;
        memcpy(&it, q + (size_t)k * sizeof(it), sizeof(it));
        target = it.target & ~E_LOGIC_OF_MACHINE;
        if (it.kind > E_ITEM_VAR) return 0;
        if (it.kind == E_ITEM_INPUT ? it.target >= d->nents : target >= d->nmachines) return 0;
        if (it.activator != E_LOGIC_NONE && it.activator >= d->nents) return 0;
    }
    return 1;
}

static int ls_read(e_engine *e, const uint8_t *in, uint32_t len, int apply)
{
    e_logic *l = e_logic__get(e);
    const e_logic_data *d;
    const uint8_t *at = in;
    uint32_t seq;
    uint16_t head[2];
    if (l == NULL) return len == 0;
    d = l->data;
    if (len != ls_size_of(l)) return 0;
    ls_in(&at, &seq, 4);
    ls_in(&at, head, 4);
    if (!apply) {
        return ls_valid(d, head[0], at + sizeof(l->groups) + sizeof(l->flags) +
                                        sizeof(l->results) + sizeof(l->once));
    }
    l->seq = seq;
    l->nqueue = head[0];
    ls_in(&at, l->groups, sizeof(l->groups));
    ls_in(&at, l->flags, sizeof(l->flags));
    ls_in(&at, l->results, sizeof(l->results));
    ls_in(&at, l->once, sizeof(l->once));
    ls_in(&at, l->stacks, sizeof(l->stacks));
    ls_in(&at, l->queue, sizeof(l->queue));
    ls_in(&at, l->values, 4u * d->nslots);
    ls_in(&at, l->vars, 4u * d->nvars);
    ls_in(&at, l->snap_vars, 4u * d->nvars);
    ls_in(&at, l->state, d->nents);
    /* Where the player stands is not saved: it touches nothing until it moves. */
    {
        int k;
        for (k = 0; k < d->nents; k++) l->state[k] = (uint8_t)(l->state[k] & ~E_ENTS_TOUCHED);
    }
    l->ntouched = 0;
    l->settle = 1;
    l->act_in_vehicle = 0;
    l->act_vehicle = -1;
    return 1;
}

const e_save_part e_logic_save_part = {
    E_SAVE_TAG('L', 'O', 'G', 'C'), ls_size, ls_write, ls_read
};
