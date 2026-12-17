/**
 * @file obd_vag_ui.h
 */

#ifndef LVGL_PRO_OBD_VAG_UI_H
#define LVGL_PRO_OBD_VAG_UI_H

#ifdef __cplusplus
extern "C" {
#endif

/*********************
 *      DEFINES
 *********************/

/* Target(s) select at startup: one or more OBD_VAG_UI_TARGET_* values OR-ed together. */
#ifndef OBD_VAG_UI_COMPILE_TARGET
#define OBD_VAG_UI_COMPILE_TARGET OBD_VAG_UI_TARGET_ALL
#endif

/*********************
 *      INCLUDES
 *********************/

#include "obd_vag_ui_gen.h"

/**********************
 *      TYPEDEFS
 **********************/

/**********************
 * GLOBAL VARIABLES
 **********************/

/**********************
 * GLOBAL PROTOTYPES
 **********************/

/**
 * Initialize the component library
 */
void obd_vag_ui_init(const char * asset_path);

/**********************
 *      MACROS
 **********************/

#ifdef __cplusplus
} /*extern "C"*/
#endif

#endif /*LVGL_PRO_OBD_VAG_UI_H*/