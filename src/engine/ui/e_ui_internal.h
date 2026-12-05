/*
 * e_ui_internal.h - the state of the user interface, private to the engine (and to
 * its tests).
 */
#ifndef E_UI_INTERNAL_H
#define E_UI_INTERNAL_H

#include "e_ui.h"

/* The state of the module. */
typedef struct e_ui {
    const e_ui_data *d;
    int32_t  values[E_UI_MAX_VALUES];
    uint32_t swallow;                  /* buttons ignored until released */
    uint32_t overlays;                 /* the overlays shown, one bit each */
    int16_t  texts[E_UI_MAX_PANELS];   /* the text each panel was last shown with
                                          (e_text), -1: none */
    uint8_t  menus[E_UI_MAX_MENUS];    /* the menus shown, the last on top */
    uint8_t  focus[E_UI_MAX_MENUS];    /* widget, or E_UI_NONE */
    uint8_t  nmenus;
} e_ui;

/* The pointer to the module, NULL in it when it is not started (e_engine.c). */
e_ui **e_engine_ui(e_engine *e);

#endif /* E_UI_INTERNAL_H */
