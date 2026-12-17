#include <stdio.h>
#include <string.h>

#include "lvgl.h"
#include "obd_vag_ui.h"

#define CHECK(condition) do { \
    if (!(condition)) { \
        fprintf(stderr, "FAIL line %d: %s\n", __LINE__, #condition); \
        return 1; \
    } \
} while (0)

int main(void)
{
    lv_init();
    CHECK(lv_display_create(320, 240) != NULL);
    obd_vag_ui_init("");
    lv_subject_set_int(dashboard_count, 0);
    lv_obj_t *screen = home_create();
    CHECK(screen != NULL);
    lv_screen_load(screen);
    lv_obj_t *grid = lv_obj_get_child(screen, 1);
    CHECK(grid != NULL);

    for (int count = 0; count <= 4; ++count) {
        lv_subject_set_int(dashboard_count, count);
        lv_obj_update_layout(screen);
        for (int i = 0; i < 4; ++i) {
            lv_obj_t *section = lv_obj_get_child(grid, i);
            CHECK(section != NULL);
            CHECK(lv_obj_has_flag(section, LV_OBJ_FLAG_HIDDEN) == (i >= count));
            if (i < count) {
                int width = (count == 1 || (count == 3 && i == 2)) ? 320 : 160;
                int height = count <= 2 ? 204 : 102;
                CHECK(lv_obj_get_width(section) == width);
                CHECK(lv_obj_get_height(section) == height);
            }
        }
    }

    lv_subject_set_string(metric_4_title, "DID value");
    lv_subject_set_string(metric_4_value, "307.0 s");
    lv_obj_t *section = lv_obj_get_child(grid, 3);
    CHECK(strcmp(lv_label_get_text(lv_obj_get_child(section, 0)),
                 "DID value") == 0);
    CHECK(strcmp(lv_label_get_text(lv_obj_get_child(section, 1)), "307.0 s") == 0);
    lv_subject_set_int(dashboard_count, 1);
    lv_subject_set_int(dashboard_count, 4);
    CHECK(strcmp(lv_label_get_text(lv_obj_get_child(section, 1)), "307.0 s") == 0);
    puts("Dashboard subject and layout tests passed");
    return 0;
}
