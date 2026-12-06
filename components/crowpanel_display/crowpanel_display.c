#include "crowpanel_display.h"

#include <inttypes.h>
#include <stdbool.h>
#include <stdint.h>

#include "board_config.h"
#include "driver/gpio.h"
#include "driver/i2c_master.h"
#include "driver/spi_master.h"
#include "esp_lcd_io_i2c.h"
#include "esp_lcd_panel_io.h"
#include "esp_lcd_panel_ops.h"
#include "esp_lcd_panel_vendor.h"
#include "esp_lcd_touch.h"
#include "esp_lcd_touch_ft5x06.h"
#include "esp_log.h"
#include "esp_lvgl_port.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"

#define LCD_PIXEL_CLOCK_HZ (40 * 1000 * 1000)
#define LCD_BUFFER_ROWS 40U
#define TOUCH_GESTURE_MIN_DISTANCE_PX 20U
#define TOUCH_GESTURE_MIN_VELOCITY_PX 1U
#define FLUSH_DIAGNOSTIC_INTERVAL_MS 5000U

static const char *TAG = "crowpanel_display";
static bool s_initialized;
static i2c_master_bus_handle_t s_touch_bus;
static esp_lcd_panel_io_handle_t s_lcd_io;
static esp_lcd_panel_handle_t s_lcd_panel;
static esp_lcd_panel_io_handle_t s_touch_io;
static esp_lcd_touch_handle_t s_touch;
static lv_disp_t *s_lvgl_display;

typedef struct {
    uint32_t started;
    uint32_t submitted;
    uint32_t failed;
    uint32_t completed;
    uint32_t unexpected_ready;
    uint32_t overlap;
    esp_err_t last_error;
    bool pending;
    int64_t started_us;
    int64_t total_us;
    int64_t max_us;
    uint32_t waits;
    int64_t wait_max_us;
    uint32_t handlers;
    bool handler_active;
    int64_t handler_started_us;
    int64_t handler_max_us;
} flush_diagnostics_t;

static portMUX_TYPE s_flush_mux = portMUX_INITIALIZER_UNLOCKED;
static flush_diagnostics_t s_flush_diagnostics;
static StaticSemaphore_t s_flush_semaphore_storage;
static SemaphoreHandle_t s_flush_semaphore;

esp_err_t __real_esp_lcd_panel_draw_bitmap(esp_lcd_panel_handle_t panel, int x_start,
                                           int y_start, int x_end, int y_end,
                                           const void *color_data);
void __real_lv_display_flush_ready(lv_display_t *disp);
uint32_t __real_lv_timer_handler(void);

esp_err_t __wrap_esp_lcd_panel_draw_bitmap(esp_lcd_panel_handle_t panel, int x_start,
                                           int y_start, int x_end, int y_end,
                                           const void *color_data)
{
    const bool tracked = panel == s_lcd_panel && s_lvgl_display != NULL;
    if (tracked) {
        portENTER_CRITICAL(&s_flush_mux);
        if (s_flush_diagnostics.pending) {
            ++s_flush_diagnostics.overlap;
        }
        ++s_flush_diagnostics.started;
        s_flush_diagnostics.started_us = esp_timer_get_time();
        s_flush_diagnostics.pending = true;
        portEXIT_CRITICAL(&s_flush_mux);
    }

    esp_err_t err = __real_esp_lcd_panel_draw_bitmap(panel, x_start, y_start,
                                                     x_end, y_end, color_data);
    if (tracked) {
        portENTER_CRITICAL(&s_flush_mux);
        if (err == ESP_OK) {
            ++s_flush_diagnostics.submitted;
        } else {
            ++s_flush_diagnostics.failed;
            s_flush_diagnostics.last_error = err;
        }
        portEXIT_CRITICAL(&s_flush_mux);
    }
    return err;
}

void __wrap_lv_display_flush_ready(lv_display_t *disp)
{
    if (disp == s_lvgl_display && disp != NULL) {
        portENTER_CRITICAL_SAFE(&s_flush_mux);
        __real_lv_display_flush_ready(disp);
        ++s_flush_diagnostics.completed;
        if (s_flush_diagnostics.pending) {
            const int64_t duration_us = esp_timer_get_time() - s_flush_diagnostics.started_us;
            s_flush_diagnostics.total_us += duration_us;
            if (duration_us > s_flush_diagnostics.max_us) {
                s_flush_diagnostics.max_us = duration_us;
            }
            s_flush_diagnostics.pending = false;
        } else {
            ++s_flush_diagnostics.unexpected_ready;
        }
        portEXIT_CRITICAL_SAFE(&s_flush_mux);
        if (xPortInIsrContext()) {
            BaseType_t woken = pdFALSE;
            (void)xSemaphoreGiveFromISR(s_flush_semaphore, &woken);
            if (woken == pdTRUE) {
                portYIELD_FROM_ISR();
            }
        } else {
            (void)xSemaphoreGive(s_flush_semaphore);
        }
    } else {
        __real_lv_display_flush_ready(disp);
    }
}

static void flush_wait_cb(lv_display_t *disp)
{
    (void)disp;
    const int64_t started_us = esp_timer_get_time();
    portENTER_CRITICAL(&s_flush_mux);
    ++s_flush_diagnostics.waits;
    portEXIT_CRITICAL(&s_flush_mux);

    for (;;) {
        portENTER_CRITICAL(&s_flush_mux);
        const bool pending = s_flush_diagnostics.pending;
        portEXIT_CRITICAL(&s_flush_mux);
        if (!pending) {
            break;
        }
        /* A signal can belong to an earlier completed flush; recheck pending. */
        (void)xSemaphoreTake(s_flush_semaphore, portMAX_DELAY);
    }

    const int64_t duration_us = esp_timer_get_time() - started_us;
    portENTER_CRITICAL(&s_flush_mux);
    if (duration_us > s_flush_diagnostics.wait_max_us) {
        s_flush_diagnostics.wait_max_us = duration_us;
    }
    portEXIT_CRITICAL(&s_flush_mux);
}

uint32_t __wrap_lv_timer_handler(void)
{
    portENTER_CRITICAL(&s_flush_mux);
    s_flush_diagnostics.handler_active = true;
    s_flush_diagnostics.handler_started_us = esp_timer_get_time();
    portEXIT_CRITICAL(&s_flush_mux);

    uint32_t next_ms = __real_lv_timer_handler();

    const int64_t now_us = esp_timer_get_time();
    portENTER_CRITICAL(&s_flush_mux);
    const int64_t duration_us = now_us - s_flush_diagnostics.handler_started_us;
    if (duration_us > s_flush_diagnostics.handler_max_us) {
        s_flush_diagnostics.handler_max_us = duration_us;
    }
    ++s_flush_diagnostics.handlers;
    s_flush_diagnostics.handler_active = false;
    portEXIT_CRITICAL(&s_flush_mux);
    return next_ms;
}

static void flush_diagnostics_task(void *arg)
{
    (void)arg;
    for (;;) {
        vTaskDelay(pdMS_TO_TICKS(FLUSH_DIAGNOSTIC_INTERVAL_MS));
        portENTER_CRITICAL(&s_flush_mux);
        const flush_diagnostics_t stats = s_flush_diagnostics;
        portEXIT_CRITICAL(&s_flush_mux);

        const uint32_t timed = stats.completed - stats.unexpected_ready;
        const int64_t now_us = esp_timer_get_time();
        const int64_t pending_us = stats.pending ? now_us - stats.started_us : 0;
        const int64_t handler_us = stats.handler_active ? now_us - stats.handler_started_us : 0;
        ESP_LOGI(TAG, "[LCD_FLUSH] started=%" PRIu32 " submitted=%" PRIu32
                 " failed=%" PRIu32 " last_err=0x%x ready=%" PRIu32
                 " pending=%u pending_ms=%" PRId64 " avg_us=%" PRId64
                 " max_us=%" PRId64 " unexpected=%" PRIu32 " overlap=%" PRIu32
                 " waits=%" PRIu32 " wait_max_us=%" PRId64
                 " handlers=%" PRIu32 " handler_ms=%" PRId64 " handler_max_ms=%" PRId64,
                 stats.started, stats.submitted, stats.failed, (unsigned int)stats.last_error,
                 stats.completed, stats.pending ? 1U : 0U, pending_us / 1000,
                 timed ? stats.total_us / timed : 0, stats.max_us,
                 stats.unexpected_ready, stats.overlap, stats.waits, stats.wait_max_us,
                 stats.handlers, handler_us / 1000, stats.handler_max_us / 1000);
    }
}

esp_err_t crowpanel_display_init(void)
{
    if (s_initialized) {
        return ESP_OK;
    }

    gpio_config_t backlight_config = {
        .pin_bit_mask = 1ULL << BOARD_CROWPANEL_LCD_BL_GPIO,
        .mode = GPIO_MODE_OUTPUT,
        .pull_up_en = GPIO_PULLUP_DISABLE,
        .pull_down_en = GPIO_PULLDOWN_DISABLE,
        .intr_type = GPIO_INTR_DISABLE,
    };
    esp_err_t err = gpio_config(&backlight_config);
    if (err != ESP_OK) {
        return err;
    }
    err = gpio_set_level(BOARD_CROWPANEL_LCD_BL_GPIO, 0);
    if (err != ESP_OK) {
        return err;
    }

    spi_bus_config_t spi_config = {
        .sclk_io_num = BOARD_CROWPANEL_LCD_SCLK_GPIO,
        .mosi_io_num = BOARD_CROWPANEL_LCD_MOSI_GPIO,
        .miso_io_num = GPIO_NUM_NC,
        .quadwp_io_num = GPIO_NUM_NC,
        .quadhd_io_num = GPIO_NUM_NC,
        .max_transfer_sz = BOARD_CROWPANEL_LCD_WIDTH * LCD_BUFFER_ROWS * sizeof(uint16_t),
    };
    err = spi_bus_initialize(BOARD_CROWPANEL_LCD_SPI_HOST, &spi_config, SPI_DMA_CH_AUTO);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "LCD SPI initialization failed: %s", esp_err_to_name(err));
        return err;
    }

    esp_lcd_panel_io_spi_config_t lcd_io_config = {
        .dc_gpio_num = BOARD_CROWPANEL_LCD_DC_GPIO,
        .cs_gpio_num = BOARD_CROWPANEL_LCD_CS_GPIO,
        .pclk_hz = LCD_PIXEL_CLOCK_HZ,
        .lcd_cmd_bits = 8,
        .lcd_param_bits = 8,
        .spi_mode = 0,
        .trans_queue_depth = 10,
    };
    err = esp_lcd_new_panel_io_spi((esp_lcd_spi_bus_handle_t)BOARD_CROWPANEL_LCD_SPI_HOST,
                                   &lcd_io_config, &s_lcd_io);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "LCD panel IO initialization failed: %s", esp_err_to_name(err));
        return err;
    }

    esp_lcd_panel_dev_config_t panel_config = {
        .reset_gpio_num = -1,
        .color_space = ESP_LCD_COLOR_SPACE_RGB,
        .bits_per_pixel = 16,
    };
    err = esp_lcd_new_panel_st7789(s_lcd_io, &panel_config, &s_lcd_panel);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "ST7789 initialization failed: %s", esp_err_to_name(err));
        return err;
    }
    err = esp_lcd_panel_reset(s_lcd_panel);
    if (err != ESP_OK) {
        return err;
    }
    err = esp_lcd_panel_init(s_lcd_panel);
    if (err != ESP_OK) {
        return err;
    }
    err = esp_lcd_panel_set_gap(s_lcd_panel, 0, 0);
    if (err != ESP_OK) {
        return err;
    }
    err = esp_lcd_panel_invert_color(s_lcd_panel, true);
    if (err != ESP_OK) {
        return err;
    }
    err = esp_lcd_panel_disp_on_off(s_lcd_panel, true);
    if (err != ESP_OK) {
        return err;
    }

    const i2c_master_bus_config_t touch_bus_config = {
        .i2c_port = -1,
        .sda_io_num = BOARD_CROWPANEL_TOUCH_SDA_GPIO,
        .scl_io_num = BOARD_CROWPANEL_TOUCH_SCL_GPIO,
        .clk_source = I2C_CLK_SRC_DEFAULT,
        .glitch_ignore_cnt = 7,
        .flags.enable_internal_pullup = true,
    };
    err = i2c_new_master_bus(&touch_bus_config, &s_touch_bus);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "Touch I2C initialization failed: %s", esp_err_to_name(err));
        return err;
    }

    const esp_lcd_panel_io_i2c_config_t touch_io_config =
        ESP_LCD_TOUCH_IO_I2C_FT5x06_CONFIG();
    err = esp_lcd_new_panel_io_i2c(s_touch_bus, &touch_io_config, &s_touch_io);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "FT6336U panel IO initialization failed: %s", esp_err_to_name(err));
        return err;
    }

    const esp_lcd_touch_config_t touch_config = {
        .x_max = BOARD_CROWPANEL_LCD_HEIGHT,
        .y_max = BOARD_CROWPANEL_LCD_WIDTH,
        .rst_gpio_num = BOARD_CROWPANEL_TOUCH_RST_GPIO,
        .int_gpio_num = BOARD_CROWPANEL_TOUCH_INT_GPIO,
        .levels = {
            .reset = 0,
            .interrupt = 0,
        },
        .flags = {
            .swap_xy = 1,
            .mirror_x = 0,
            .mirror_y = 1,
        },
    };
    err = esp_lcd_touch_new_i2c_ft5x06(s_touch_io, &touch_config, &s_touch);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "FT6336U initialization failed: %s", esp_err_to_name(err));
        return err;
    }

    const lvgl_port_cfg_t lvgl_config = ESP_LVGL_PORT_INIT_CONFIG();
    err = lvgl_port_init(&lvgl_config);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "LVGL port initialization failed: %s", esp_err_to_name(err));
        return err;
    }
    s_flush_semaphore = xSemaphoreCreateBinaryStatic(&s_flush_semaphore_storage);
    if (s_flush_semaphore == NULL) {
        ESP_LOGE(TAG, "Could not create LCD flush semaphore");
        return ESP_ERR_NO_MEM;
    }

    const lvgl_port_display_cfg_t display_config = {
        .io_handle = s_lcd_io,
        .panel_handle = s_lcd_panel,
        .buffer_size = BOARD_CROWPANEL_LCD_WIDTH * LCD_BUFFER_ROWS,
        .double_buffer = false,
        .hres = BOARD_CROWPANEL_LCD_WIDTH,
        .vres = BOARD_CROWPANEL_LCD_HEIGHT,
        .monochrome = false,
        .color_format = LV_COLOR_FORMAT_RGB565,
        .rotation = {
            .swap_xy = true,
            .mirror_x = false,
            .mirror_y = true,
        },
        .flags = {
            .buff_dma = true,
            .swap_bytes = true,
        },
    };
    if (!lvgl_port_lock(0)) {
        ESP_LOGE(TAG, "Could not acquire LVGL lock to register display");
        return ESP_FAIL;
    }
    s_lvgl_display = lvgl_port_add_disp(&display_config);
    if (s_lvgl_display != NULL) {
        lv_display_set_flush_wait_cb(s_lvgl_display, flush_wait_cb);
    }
    lvgl_port_unlock();
    if (s_lvgl_display == NULL) {
        ESP_LOGE(TAG, "LVGL display registration failed");
        return ESP_FAIL;
    }
    const lvgl_port_touch_cfg_t lvgl_touch_config = {
        .disp = s_lvgl_display,
        .handle = s_touch,
    };
    lv_indev_t *lvgl_touch = lvgl_port_add_touch(&lvgl_touch_config);
    if (lvgl_touch == NULL) {
        ESP_LOGE(TAG, "LVGL touch registration failed");
        return ESP_FAIL;
    }
    if (!lvgl_port_lock(0)) {
        ESP_LOGE(TAG, "Could not acquire LVGL lock to configure touch gestures");
        return ESP_FAIL;
    }
    lv_indev_set_gesture_min_distance(lvgl_touch, TOUCH_GESTURE_MIN_DISTANCE_PX);
    lv_indev_set_gesture_min_velocity(lvgl_touch, TOUCH_GESTURE_MIN_VELOCITY_PX);
    lvgl_port_unlock();

    err = gpio_set_level(BOARD_CROWPANEL_LCD_BL_GPIO, 1);
    if (err != ESP_OK) {
        return err;
    }
    if (xTaskCreatePinnedToCore(flush_diagnostics_task, "lcd_flush_diag", 3072,
                                NULL, 2, NULL, 0) != pdPASS) {
        ESP_LOGW(TAG, "LCD flush diagnostics task could not be created; periodic reporting disabled");
    }
    s_initialized = true;
    ESP_LOGI(TAG, "CrowPanel DIS01728A ready: ST7789 320x240, FT6336U at 0x%02X",
             BOARD_CROWPANEL_TOUCH_I2C_ADDR);
    return ESP_OK;
}
