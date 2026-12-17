SET(SOURCES components/ui_comp_image5.c
    components/ui_comp.c
    screens/ui_Screen1.c
    ui.c
    components/ui_comp_hook.c
    ui_helpers.c
    fonts/ui_font_Font1.c)

add_library(ui ${SOURCES})
