/**
 * @file obd_vag_ui_gen.c
 */

/*********************
 *      INCLUDES
 *********************/

#include "obd_vag_ui.h"

#if defined(LV_USE_XML) && LV_USE_XML
#endif /* LV_USE_XML */

/*********************
 *      DEFINES
 *********************/

/**********************
 *      TYPEDEFS
 **********************/

/**********************
 *  STATIC PROTOTYPES
 **********************/

static void check_font(lv_font_t ** font, const char * name);

/**********************
 *  STATIC VARIABLES
 **********************/

static uint32_t obd_vag_ui_target = OBD_VAG_UI_COMPILE_TARGET;

/*----------------
 * Translations
 *----------------*/

#ifndef LV_EDITOR_PREVIEW
    static const char * translation_languages[] = {"en", "de", NULL};
    static const char * translation_tags[] = {"dog", "cat", "house", NULL};
    static const char * translation_texts[] = {
        "This is a dog", "Das ist ein Hund", /* dog */
        "A curious little cat", "Eine neugierige kleine Katze", /* cat */
        "The house is cozy and warm", "Das Haus ist gemütlich und warm", /* house */
    };
#endif

/**********************
 *  GLOBAL VARIABLES
 **********************/

/*--------------------
 *  Permanent screens
 *-------------------*/

/*----------------
 * Fonts
 *----------------*/



/*----------------
 * Images
 *----------------*/



/*----------------
 * Global styles
 *----------------*/

/*----------------
 * Subjects
 *----------------*/

lv_subject_t * dashboard_count;
lv_subject_t * dashboard_voltage_visible;
lv_subject_t * dashboard_status_kind;
lv_subject_t * dashboard_brand;
lv_subject_t * dashboard_status;
lv_subject_t * dashboard_voltage;
lv_subject_t * dashboard_empty;
lv_subject_t * metric_1_title;
lv_subject_t * metric_1_value;
lv_subject_t * metric_1_secondary;
lv_subject_t * metric_2_title;
lv_subject_t * metric_2_value;
lv_subject_t * metric_2_secondary;
lv_subject_t * metric_3_title;
lv_subject_t * metric_3_value;
lv_subject_t * metric_3_secondary;
lv_subject_t * metric_4_title;
lv_subject_t * metric_4_value;
lv_subject_t * metric_4_secondary;

/**********************
 *      MACROS
 **********************/

/**********************
 *   GLOBAL FUNCTIONS
 **********************/

void obd_vag_ui_init_gen(const char * asset_path)
{
    /* When running from the editor the theme set from the XML should overwrite this */
#if !defined(LV_EDITOR_PREVIEW)
#if LV_USE_THEME_SIMPLE
    lv_display_t * disp = lv_display_get_default();
    lv_theme_t * th = lv_theme_simple_init(disp);
    lv_display_set_theme(disp, th);
#else
    LV_LOG_WARN("Simple theme is selected in project.xml but LV_USE_THEME_SIMPLE is disabled");
#endif
#endif /*LV_EDITOR_PREVIEW*/


    /*----------------
     * Fonts
     *----------------*/



    /*----------------
     * Images
     *----------------*/



    /*----------------
     * Global styles
     *----------------*/

    /*----------------
     * Subjects
     *----------------*/
    dashboard_count = lv_subject_create(LV_SUBJECT_TYPE_INT);
    lv_subject_set_int(dashboard_count, 4);
    dashboard_voltage_visible = lv_subject_create(LV_SUBJECT_TYPE_INT);
    lv_subject_set_int(dashboard_voltage_visible, 1);
    dashboard_status_kind = lv_subject_create(LV_SUBJECT_TYPE_INT);
    lv_subject_set_int(dashboard_status_kind, 1);
    static char dashboard_brand_buf[UI_SUBJECT_STRING_LENGTH];
    static char dashboard_brand_prev_buf[UI_SUBJECT_STRING_LENGTH];
    dashboard_brand = lv_subject_create(LV_SUBJECT_TYPE_STRING);
    lv_subject_set_string_buffer_static(dashboard_brand, dashboard_brand_buf, dashboard_brand_prev_buf, UI_SUBJECT_STRING_LENGTH);
    lv_subject_set_string(dashboard_brand, "VW");
    static char dashboard_status_buf[UI_SUBJECT_STRING_LENGTH];
    static char dashboard_status_prev_buf[UI_SUBJECT_STRING_LENGTH];
    dashboard_status = lv_subject_create(LV_SUBJECT_TYPE_STRING);
    lv_subject_set_string_buffer_static(dashboard_status, dashboard_status_buf, dashboard_status_prev_buf, UI_SUBJECT_STRING_LENGTH);
    lv_subject_set_string(dashboard_status, "CONNECTED");
    static char dashboard_voltage_buf[UI_SUBJECT_STRING_LENGTH];
    static char dashboard_voltage_prev_buf[UI_SUBJECT_STRING_LENGTH];
    dashboard_voltage = lv_subject_create(LV_SUBJECT_TYPE_STRING);
    lv_subject_set_string_buffer_static(dashboard_voltage, dashboard_voltage_buf, dashboard_voltage_prev_buf, UI_SUBJECT_STRING_LENGTH);
    lv_subject_set_string(dashboard_voltage, "14.12 V");
    static char dashboard_empty_buf[UI_SUBJECT_STRING_LENGTH];
    static char dashboard_empty_prev_buf[UI_SUBJECT_STRING_LENGTH];
    dashboard_empty = lv_subject_create(LV_SUBJECT_TYPE_STRING);
    lv_subject_set_string_buffer_static(dashboard_empty, dashboard_empty_buf, dashboard_empty_prev_buf, UI_SUBJECT_STRING_LENGTH);
    lv_subject_set_string(dashboard_empty, "WAITING FOR ECU DATA");
    static char metric_1_title_buf[UI_SUBJECT_STRING_LENGTH];
    static char metric_1_title_prev_buf[UI_SUBJECT_STRING_LENGTH];
    metric_1_title = lv_subject_create(LV_SUBJECT_TYPE_STRING);
    lv_subject_set_string_buffer_static(metric_1_title, metric_1_title_buf, metric_1_title_prev_buf, UI_SUBJECT_STRING_LENGTH);
    lv_subject_set_string(metric_1_title, "Engine speed");
    static char metric_1_value_buf[UI_SUBJECT_STRING_LENGTH];
    static char metric_1_value_prev_buf[UI_SUBJECT_STRING_LENGTH];
    metric_1_value = lv_subject_create(LV_SUBJECT_TYPE_STRING);
    lv_subject_set_string_buffer_static(metric_1_value, metric_1_value_buf, metric_1_value_prev_buf, UI_SUBJECT_STRING_LENGTH);
    lv_subject_set_string(metric_1_value, "1503 rpm");
    static char metric_1_secondary_buf[UI_SUBJECT_STRING_LENGTH];
    static char metric_1_secondary_prev_buf[UI_SUBJECT_STRING_LENGTH];
    metric_1_secondary = lv_subject_create(LV_SUBJECT_TYPE_STRING);
    lv_subject_set_string_buffer_static(metric_1_secondary, metric_1_secondary_buf, metric_1_secondary_prev_buf, UI_SUBJECT_STRING_LENGTH);
    lv_subject_set_string(metric_1_secondary, "");
    static char metric_2_title_buf[UI_SUBJECT_STRING_LENGTH];
    static char metric_2_title_prev_buf[UI_SUBJECT_STRING_LENGTH];
    metric_2_title = lv_subject_create(LV_SUBJECT_TYPE_STRING);
    lv_subject_set_string_buffer_static(metric_2_title, metric_2_title_buf, metric_2_title_prev_buf, UI_SUBJECT_STRING_LENGTH);
    lv_subject_set_string(metric_2_title, "Vehicle speed");
    static char metric_2_value_buf[UI_SUBJECT_STRING_LENGTH];
    static char metric_2_value_prev_buf[UI_SUBJECT_STRING_LENGTH];
    metric_2_value = lv_subject_create(LV_SUBJECT_TYPE_STRING);
    lv_subject_set_string_buffer_static(metric_2_value, metric_2_value_buf, metric_2_value_prev_buf, UI_SUBJECT_STRING_LENGTH);
    lv_subject_set_string(metric_2_value, "14 km/h");
    static char metric_2_secondary_buf[UI_SUBJECT_STRING_LENGTH];
    static char metric_2_secondary_prev_buf[UI_SUBJECT_STRING_LENGTH];
    metric_2_secondary = lv_subject_create(LV_SUBJECT_TYPE_STRING);
    lv_subject_set_string_buffer_static(metric_2_secondary, metric_2_secondary_buf, metric_2_secondary_prev_buf, UI_SUBJECT_STRING_LENGTH);
    lv_subject_set_string(metric_2_secondary, "");
    static char metric_3_title_buf[UI_SUBJECT_STRING_LENGTH];
    static char metric_3_title_prev_buf[UI_SUBJECT_STRING_LENGTH];
    metric_3_title = lv_subject_create(LV_SUBJECT_TYPE_STRING);
    lv_subject_set_string_buffer_static(metric_3_title, metric_3_title_buf, metric_3_title_prev_buf, UI_SUBJECT_STRING_LENGTH);
    lv_subject_set_string(metric_3_title, "Coolant temperature");
    static char metric_3_value_buf[UI_SUBJECT_STRING_LENGTH];
    static char metric_3_value_prev_buf[UI_SUBJECT_STRING_LENGTH];
    metric_3_value = lv_subject_create(LV_SUBJECT_TYPE_STRING);
    lv_subject_set_string_buffer_static(metric_3_value, metric_3_value_buf, metric_3_value_prev_buf, UI_SUBJECT_STRING_LENGTH);
    lv_subject_set_string(metric_3_value, "89 C");
    static char metric_3_secondary_buf[UI_SUBJECT_STRING_LENGTH];
    static char metric_3_secondary_prev_buf[UI_SUBJECT_STRING_LENGTH];
    metric_3_secondary = lv_subject_create(LV_SUBJECT_TYPE_STRING);
    lv_subject_set_string_buffer_static(metric_3_secondary, metric_3_secondary_buf, metric_3_secondary_prev_buf, UI_SUBJECT_STRING_LENGTH);
    lv_subject_set_string(metric_3_secondary, "");
    static char metric_4_title_buf[UI_SUBJECT_STRING_LENGTH];
    static char metric_4_title_prev_buf[UI_SUBJECT_STRING_LENGTH];
    metric_4_title = lv_subject_create(LV_SUBJECT_TYPE_STRING);
    lv_subject_set_string_buffer_static(metric_4_title, metric_4_title_buf, metric_4_title_prev_buf, UI_SUBJECT_STRING_LENGTH);
    lv_subject_set_string(metric_4_title, "Intake pressure");
    static char metric_4_value_buf[UI_SUBJECT_STRING_LENGTH];
    static char metric_4_value_prev_buf[UI_SUBJECT_STRING_LENGTH];
    metric_4_value = lv_subject_create(LV_SUBJECT_TYPE_STRING);
    lv_subject_set_string_buffer_static(metric_4_value, metric_4_value_buf, metric_4_value_prev_buf, UI_SUBJECT_STRING_LENGTH);
    lv_subject_set_string(metric_4_value, "52 kPa");
    static char metric_4_secondary_buf[UI_SUBJECT_STRING_LENGTH];
    static char metric_4_secondary_prev_buf[UI_SUBJECT_STRING_LENGTH];
    metric_4_secondary = lv_subject_create(LV_SUBJECT_TYPE_STRING);
    lv_subject_set_string_buffer_static(metric_4_secondary, metric_4_secondary_buf, metric_4_secondary_prev_buf, UI_SUBJECT_STRING_LENGTH);
    lv_subject_set_string(metric_4_secondary, "");

    /*----------------
     * Translations
     *----------------*/

    #ifndef LV_EDITOR_PREVIEW
        lv_translation_add_static(translation_languages, translation_tags, translation_texts);
        lv_translation_set_language(translation_languages[0]);
    #endif

#if defined(LV_USE_XML) && LV_USE_XML
    /* Register widgets */


    /* Register fonts */

    /* Register subjects */
    lv_xml_register_subject(NULL, "dashboard_count", dashboard_count);
    lv_xml_register_subject(NULL, "dashboard_voltage_visible", dashboard_voltage_visible);
    lv_xml_register_subject(NULL, "dashboard_status_kind", dashboard_status_kind);
    lv_xml_register_subject(NULL, "dashboard_brand", dashboard_brand);
    lv_xml_register_subject(NULL, "dashboard_status", dashboard_status);
    lv_xml_register_subject(NULL, "dashboard_voltage", dashboard_voltage);
    lv_xml_register_subject(NULL, "dashboard_empty", dashboard_empty);
    lv_xml_register_subject(NULL, "metric_1_title", metric_1_title);
    lv_xml_register_subject(NULL, "metric_1_value", metric_1_value);
    lv_xml_register_subject(NULL, "metric_1_secondary", metric_1_secondary);
    lv_xml_register_subject(NULL, "metric_2_title", metric_2_title);
    lv_xml_register_subject(NULL, "metric_2_value", metric_2_value);
    lv_xml_register_subject(NULL, "metric_2_secondary", metric_2_secondary);
    lv_xml_register_subject(NULL, "metric_3_title", metric_3_title);
    lv_xml_register_subject(NULL, "metric_3_value", metric_3_value);
    lv_xml_register_subject(NULL, "metric_3_secondary", metric_3_secondary);
    lv_xml_register_subject(NULL, "metric_4_title", metric_4_title);
    lv_xml_register_subject(NULL, "metric_4_value", metric_4_value);
    lv_xml_register_subject(NULL, "metric_4_secondary", metric_4_secondary);

    /* Register callbacks */

    /* Register easing callbacks */
#endif

    /* Register all the global assets so that they won't be created again when globals.xml is parsed.
     * While running in the editor skip this step to update the preview when the XML changes */
#if defined(LV_USE_XML) && LV_USE_XML && !defined(LV_EDITOR_PREVIEW)
    /* Register images */
#endif

#if !defined(LV_USE_XML) || LV_USE_XML == 0
    /*--------------------
     *  Permanent screens
     *-------------------*/
    /* If XML is enabled it's assumed that the permanent screens are created
     * manually from XML using lv_xml_create() */
#endif
}

void obd_vag_ui_set_target(uint32_t target)
{
    obd_vag_ui_target = target;
}

uint32_t obd_vag_ui_get_target(void)
{
    return obd_vag_ui_target;
}

bool obd_vag_ui_check_target(uint32_t target)
{
    return (obd_vag_ui_target & target) ? true : false;
}

/* Callbacks */

/**********************
 *   STATIC FUNCTIONS
 **********************/

static void check_font(lv_font_t ** font, const char * name)
{
    if (!(*font)) {
        *font = (lv_font_t *)LV_FONT_DEFAULT;
        LV_LOG_WARN("font `%s` was not set. Using `LV_FONT_DEFAULT` instead", name);
    }
}