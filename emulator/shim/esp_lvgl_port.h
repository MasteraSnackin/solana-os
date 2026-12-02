#pragma once

// esp_lvgl_port for the emulator: LVGL runs on the scheduler loop instead of
// its own task, and skips a frame while a firmware task holds the lock, just
// as the port's LVGL task would wait for it.

#include <stdbool.h>
#include <stdint.h>
#include "esp_err.h"
#include "lvgl.h"


typedef enum {
    LVGL_PORT_EVENT_DISPLAY = 0x01,
    LVGL_PORT_EVENT_TOUCH = 0x02,
    LVGL_PORT_EVENT_ENCODER = 0x04,
    LVGL_PORT_EVENT_USER = 0x80,
} lvgl_port_event_type_t;

bool lvgl_port_lock(uint32_t timeout_ms);
void lvgl_port_unlock(void);

// No separate LVGL task in the emulator; the host pumps lv_timer_handler.
static inline esp_err_t lvgl_port_task_wake(lvgl_port_event_type_t event, void *param)
{
    (void)event;
    (void)param;
    return ESP_OK;
}
