// Host around vendored OpenTyrian: soft-exit via longjmp, --no-sound argv.

#include <setjmp.h>
#include <stdio.h>
#include <string.h>

#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#include "spi_lcd.h"
#include "tyrian_host.h"

static const char *TAG = "tyrian";

static jmp_buf s_jmp;
static volatile bool s_in_engine;
static volatile bool s_alive;
static volatile bool s_quit_req;

extern int opentyrian_main(int argc, char *argv[]);

void tyrian_host_soft_exit(int code)
{
    ESP_LOGI(TAG, "soft exit code=%d", code);
    s_alive = false;
    if (s_in_engine) {
        longjmp(s_jmp, 1);
    }
    /* If somehow called outside the engine, park the task. */
    for (;;) {
        vTaskDelay(pdMS_TO_TICKS(1000));
    }
}

void tyrian_host_request_quit(void)
{
    s_quit_req = true;
}

bool tyrian_host_quit_requested(void)
{
    return s_quit_req;
}

bool tyrian_core_alive(void)
{
    return s_alive;
}

void tyrian_core_halt(void)
{
    s_alive = false;
    s_quit_req = false;
    spi_lcd_deinit();
}

bool tyrian_core_boot(void)
{
    tyrian_core_halt();
    s_quit_req = false;
    s_alive = false;

    static char arg0[] = "opentyrian";
    static char arg_nosound[] = "--no-sound";
    static char arg_noxmas[] = "--no-xmas";
    static char arg_data[] = "--data";
    static char arg_data_v[] = "/sdcard/tyrian";
    /* Must outlive the engine: param parser may keep pointers. */
    static char *argv[] = {
        arg0, arg_nosound, arg_noxmas, arg_data, arg_data_v,
    };
    int argc = (int)(sizeof(argv) / sizeof(argv[0]));

    s_in_engine = true;
    if (setjmp(s_jmp) != 0) {
        s_in_engine = false;
        s_alive = false;
        ESP_LOGI(TAG, "engine returned via soft exit");
        spi_lcd_deinit();
        return true; /* clean quit from title */
    }

    ESP_LOGI(TAG, "starting OpenTyrian (nosound, data=/sdcard/tyrian)");
    s_alive = true;
    (void)opentyrian_main(argc, argv);
    s_in_engine = false;
    s_alive = false;
    spi_lcd_deinit();
    return true;
}
