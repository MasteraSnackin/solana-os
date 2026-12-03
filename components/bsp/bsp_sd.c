// Shared SPI bus + microSD.
//
// Four problems stopped the stock firmware from reading the card. The first
// three affect any card; the fourth is specific to the fitted one.
//
// 1. Bus ordering. A freshly powered SD card is in SD (native) mode, where it
//    ignores CS and decodes MOSI as its CMD line. LCD traffic before the card
//    has been switched to SPI mode is taken as SD commands. Fix: mount the
//    card before the display is started.
//
// 2. Lagging error flags. The fitted card reports a command's error bits in
//    the R1 of the *next* command. The SDIO probes sdmmc_card_init() sends
//    (CMD52, CMD5) are illegal for a memory card, so the following CMD0 or
//    CMD59 comes back flagged and init aborts. sd_do_transaction() answers
//    those probes itself, as a non-SDIO card would, without sending them.
//
// 3. Filesystem. The card was formatted FAT32 with 30,624 clusters. FAT32
//    needs at least 65,525, so FatFs rejects it (FR_NO_FILESYSTEM) even though
//    PCs accept it. bsp_sd_format() rewrites it as a spec-valid volume.
//
// 4. CS ignored. The fitted no-name card ("asdfg", 120 MB) keeps executing
//    commands from bus traffic while CS is high (a spec violation; the board
//    wiring checks out). LCD traffic then acts as random card commands and
//    wedges it within seconds, even when parked in idle with CRC checking on.
//    Such a card cannot share this bus with the display, so probe_ignores_cs()
//    detects it and the card is rejected rather than risking its data.

#include <string.h>
#include <stdio.h>
#include <inttypes.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/semphr.h"
#include "driver/gpio.h"
#include "driver/spi_master.h"
#include "driver/sdspi_host.h"
#include "esp_vfs_fat.h"
#include "sdmmc_cmd.h"
#include "sd_protocol_defs.h"
#include "esp_check.h"
#include "esp_log.h"
#include "bsp.h"
#include "bsp_bus.h"

static const char *TAG = "bsp_sd";

static SemaphoreHandle_t s_lock;        // recursive: format re-enters mount
static spi_device_handle_t s_raw;       // raw access with manual CS, for probing and parking
static sdmmc_card_t *s_card;
static bsp_sd_state_t s_state = BSP_SD_NOT_MOUNTED;
static esp_err_t s_last_err;
static uint64_t s_total_bytes, s_free_bytes;
static int s_freq_khz;

#define LOCK()   xSemaphoreTakeRecursive(s_lock, portMAX_DELAY)
#define UNLOCK() xSemaphoreGiveRecursive(s_lock)

// Level first, then the output, so the pin never glitches low.
static void drive_high(gpio_num_t pin)
{
    gpio_set_level(pin, 1);
    gpio_pullup_en(pin);
    gpio_output_enable(pin);
}

esp_err_t bsp_spi_bus_init(void)
{
    static bool s_done;
    if (s_done) {
        return ESP_OK;
    }
    // Deselect both devices before the first clock edge on the bus. A plain
    // output, not gpio_config(): since ESP-IDF master (2.2.0) gpio_config()
    // reserves an output pin, and esp_lcd and sdspi claim these CS pins later
    // (a "conflict" warning each time, and the reservation outlives us).
    drive_high(BOARD_LCD_CS);
    drive_high(BOARD_SD_CS);

    spi_bus_config_t bus = {
        .sclk_io_num = BOARD_SPI_SCK,
        .mosi_io_num = BOARD_SPI_MOSI,
        .miso_io_num = BOARD_SPI_MISO,
        .quadwp_io_num = -1,
        .quadhd_io_num = -1,
        // A whole screen in one transaction (2.3.0): ESP-IDF master's esp_lcd no
        // longer splits a big colour buffer into chunks, and a C app's ui_frame
        // (bsp_display_frame) sends up to the full screen at once. Only the DMA
        // descriptors grow with it (~1 KB of SRAM).
        .max_transfer_sz = BOARD_LCD_H_RES * BOARD_LCD_V_RES * sizeof(uint16_t),
    };
    ESP_RETURN_ON_ERROR(spi_bus_initialize(BOARD_SPI_HOST, &bus, SPI_DMA_CH_AUTO), TAG, "spi bus");
    gpio_set_pull_mode(BOARD_SPI_MISO, GPIO_PULLUP_ONLY);

    spi_device_interface_config_t raw_cfg = {
        .clock_speed_hz = 400 * 1000,
        .mode = 0,
        .spics_io_num = -1,
        .queue_size = 1,
    };
    ESP_RETURN_ON_ERROR(spi_bus_add_device(BOARD_SPI_HOST, &raw_cfg, &s_raw), TAG, "raw sd device");
    s_lock = xSemaphoreCreateRecursiveMutex();
    s_done = true;
    return ESP_OK;
}

// ---------------------------------------------------------------------------
// Raw SPI-mode commands with manual CS (only used while sdspi is idle).

static uint8_t crc7(const uint8_t *d, int n)
{
    uint8_t crc = 0;
    for (int i = 0; i < n; i++) {
        uint8_t b = d[i];
        for (int j = 0; j < 8; j++) {
            crc <<= 1;
            if ((b ^ crc) & 0x80) {
                crc ^= 0x09;
            }
            b <<= 1;
        }
    }
    return (crc << 1) | 1;
}

static void raw_xfer(uint8_t *buf, int len)
{
    spi_transaction_t t = { .length = len * 8, .tx_buffer = buf, .rx_buffer = buf };
    spi_device_polling_transmit(s_raw, &t);
}

// Issue cmd; fill rx[0..] with the post-CRC wire bytes (NCR + response).
// Returns index of first R1-like byte in rx, or -1. *r1_out gets that byte.
static int raw_cmd_capture(uint8_t cmd, uint32_t arg, bool select,
                           uint8_t *rx, int rx_len, uint8_t *r1_out)
{
    uint8_t b[8 + 16];
    memset(b, 0xFF, sizeof(b));
    b[1] = 0x40 | cmd;
    b[2] = arg >> 24;
    b[3] = arg >> 16;
    b[4] = arg >> 8;
    b[5] = arg;
    b[6] = crc7(b + 1, 5);
    bsp_lcd_hold();
    if (select) {
        gpio_set_level(BOARD_SD_CS, 0);
    }
    raw_xfer(b, sizeof(b));
    gpio_set_level(BOARD_SD_CS, 1);
    uint8_t ff = 0xFF;
    raw_xfer(&ff, 1);
    bsp_lcd_release();
    // Wire after command token starts at b[7]
    int copy = rx_len < (int)sizeof(b) - 7 ? rx_len : (int)sizeof(b) - 7;
    if (rx && copy > 0) {
        memcpy(rx, b + 7, copy);
    }
    for (int i = 7; i < (int)sizeof(b); i++) {
        if (!(b[i] & 0x80)) {
            if (r1_out) {
                *r1_out = b[i];
            }
            return i - 7;
        }
    }
    if (r1_out) {
        *r1_out = 0xFF;
    }
    return -1;
}

// Returns R1, or 0xFF if the card did not answer.
static uint8_t raw_cmd(uint8_t cmd, uint32_t arg, bool select)
{
    uint8_t r1 = 0xFF;
    raw_cmd_capture(cmd, arg, select, NULL, 0, &r1);
    return r1;
}

static void log_hex_prefix(const char *tag, const uint8_t *p, int n)
{
    // Compact one-line dump for serial diagnosis (max 12 bytes).
    char line[64];
    int off = 0;
    int lim = n > 12 ? 12 : n;
    for (int i = 0; i < lim && off < (int)sizeof(line) - 4; i++) {
        off += snprintf(line + off, sizeof(line) - off, "%02x", p[i]);
    }
    ESP_LOGI(TAG, "%s: %s%s", tag, line, n > 12 ? "…" : "");
}

// sdspi leaves CS as an undriven input when its device is removed.
static void drive_cs_high(void)
{
    drive_high(BOARD_SD_CS);
}

// Leave CS driven high and the card in idle state after it is released.
static void park_card(void)
{
    drive_cs_high();
    raw_cmd(MMC_GO_IDLE_STATE, 0, true);
}

// Send CMD0 with CS *high*. A compliant card ignores it and answers the
// following CMD58 exactly as before (R1 = 0x00). Any change - idle, or with
// this card's lagging error flags, ILLEGAL_COMMAND - means it decodes traffic
// addressed to other devices on the bus.
static bool probe_ignores_cs(void)
{
    drive_cs_high();
    uint8_t r1_before = raw_cmd(SD_READ_OCR, 0, true);
    raw_cmd(MMC_GO_IDLE_STATE, 0, false);
    uint8_t r1_after = raw_cmd(SD_READ_OCR, 0, true);
    ESP_LOGI(TAG, "CS compliance probe: R1 %02x -> %02x", r1_before, r1_after);
    return r1_before == 0x00 && r1_after != 0x00;
}

// ---------------------------------------------------------------------------

// Clear a wedged SPI transfer / sticky R1 (ERASE_RST → ESP_ERR_INVALID_STATE on
// this badge's lagging-flag cards) so the next command can succeed.
static void clear_card_error_state(int slot)
{
    sdmmc_command_t stop = { .opcode = MMC_STOP_TRANSMISSION, .flags = SCF_CMD_AC | SCF_RSP_R1B, .timeout_ms = 100 };
    sdmmc_command_t status = { .opcode = MMC_SEND_STATUS, .flags = SCF_CMD_AC | SCF_RSP_R1, .timeout_ms = 100 };
    sdmmc_command_t idle = { .opcode = MMC_GO_IDLE_STATE, .flags = SCF_CMD_AC | SCF_RSP_R1, .timeout_ms = 1000 };
    sdspi_host_do_transaction(slot, &stop);
    sdspi_host_do_transaction(slot, &status);
    sdspi_host_do_transaction(slot, &idle);
}

static esp_err_t sd_command(int slot, sdmmc_command_t *cmd)
{
    if (cmd->opcode == SD_IO_RW_DIRECT || cmd->opcode == SD_IO_SEND_OP_COND) {
        return ESP_ERR_NOT_SUPPORTED;   // "illegal command": not an SDIO card
    }
    esp_err_t err = sdspi_host_do_transaction(slot, cmd);
    // A card left mid-transfer answers CMD0 with stream data. End the transfer
    // (CMD12) and clear its status (CMD13) before trying again.
    // Also retry on ESP_ERR_INVALID_STATE: the fitted cards report lagging R1
    // bits (ERASE_RST maps to INVALID_STATE in SDSPI) after illegal/bus noise.
    for (int i = 0; i < 3 && (cmd->flags & SCF_RSP_R1) &&
         (err == ESP_ERR_INVALID_STATE ||
          (cmd->opcode == MMC_GO_IDLE_STATE && err != ESP_OK)); i++) {
        clear_card_error_state(slot);
        err = sdspi_host_do_transaction(slot, cmd);
    }
    // Sticky ERASE_RST (R1=0x02/0x03 observed on pre-mount CMD0): SDSPI maps
    // those bits to ESP_ERR_INVALID_STATE before accepting IDLE. Spec treats
    // Erase Reset as informational. Keep real write-protect INVALID_STATE.
    if (err == ESP_ERR_INVALID_STATE) {
        const bool is_write = (SCF_CMD(cmd->flags) == SCF_CMD_ADTC);
        if (!is_write) {
            ESP_LOGD(TAG, "cmd %u: clearing ESP_ERR_INVALID_STATE (sticky ERASE_RST)", cmd->opcode);
            cmd->error = ESP_OK;
            err = ESP_OK;
        }
    }
    // Last resort: CRC checking of data is optional in SPI mode.
    if (cmd->opcode == SD_CRC_ON_OFF && (err == ESP_ERR_NOT_SUPPORTED || cmd->error == ESP_ERR_NOT_SUPPORTED)) {
        ESP_LOGW(TAG, "card rejected CMD59 (CRC on); continuing without data CRC");
        cmd->error = ESP_OK;
        return ESP_OK;
    }
    return err;
}

static esp_err_t sd_do_transaction(int slot, sdmmc_command_t *cmd)
{
    bsp_lcd_hold();                     // never mid-flush: see bsp_bus.h
    esp_err_t err = sd_command(slot, cmd);
    // CMD8 checks response[0]&0xff == 0xaa after OK. Observed garbled echo
    // 0x55 (bit-slip) while the card still answers CMD0. Prefer the SDHC path:
    // rewrite echo to 0xaa so ACMD41 runs with HCS. (Non-SDHC path also OCR-
    // timed-out on this badge — HCS matches the prior working APPSD card.)
    if (err == ESP_OK && cmd->opcode == SD_SEND_IF_COND) {
        uint8_t echo = (uint8_t)(cmd->response[0] & 0xff);
        if (echo != 0xaa) {
            ESP_LOGW(TAG, "CMD8 R7=0x%08" PRIx32 " (echo 0x%02x); forcing SDHC echo",
                     cmd->response[0], echo);
            cmd->response[0] = (cmd->response[0] & ~0xffu) | 0xaau;
        }
    }
    bsp_lcd_release();
    return err;
}

// ---------------------------------------------------------------------------

// Soft power-cycle surrogate: CS high, many clocks, pause, then SPI-mode entry.
// No SD VDD GPIO on BP26 — this is the closest software wake after a reseat.
static void bitbang_wake_and_probe(void)
{
    drive_cs_high();
    bsp_lcd_hold();
    uint8_t ff[16];
    memset(ff, 0xFF, sizeof(ff));
    for (int i = 0; i < 32; i++) {  // ~4k clocks with CS high
        raw_xfer(ff, sizeof(ff));
    }
    bsp_lcd_release();
    vTaskDelay(pdMS_TO_TICKS(50));

    uint8_t r1 = 0xFF;
    for (int i = 0; i < 16; i++) {
        r1 = raw_cmd(MMC_GO_IDLE_STATE, 0, true);
        if (r1 == 0x01 || r1 == 0x03) {
            break;
        }
        vTaskDelay(pdMS_TO_TICKS(5));
    }
    ESP_LOGI(TAG, "pre-mount CMD0 R1=%02x%s", r1,
             (r1 & SD_SPI_R1_ERASE_RST) ? " (ERASE_RST sticky)" : "");

    // Raw CMD8 / CMD58 / CMD55+ACMD41 — dump wire bytes (bypasses SDSPI align).
    uint8_t rx[16];
    uint8_t r1b = 0xFF;
    memset(rx, 0xFF, sizeof(rx));
    int idx = raw_cmd_capture(SD_SEND_IF_COND, 0x1AA, true, rx, sizeof(rx), &r1b);
    ESP_LOGI(TAG, "raw CMD8 R1=%02x idx=%d", r1b, idx);
    log_hex_prefix("raw CMD8 rx", rx, sizeof(rx));

    memset(rx, 0xFF, sizeof(rx));
    idx = raw_cmd_capture(SD_READ_OCR, 0, true, rx, sizeof(rx), &r1b);
    ESP_LOGI(TAG, "raw CMD58 R1=%02x idx=%d", r1b, idx);
    log_hex_prefix("raw CMD58 rx", rx, sizeof(rx));

    r1b = raw_cmd(MMC_APP_CMD, 0, true);
    ESP_LOGI(TAG, "raw CMD55 R1=%02x", r1b);
    // HCS (bit 30) set — match SDHC probe path used when CMD8 succeeds.
    memset(rx, 0xFF, sizeof(rx));
    idx = raw_cmd_capture(SD_APP_OP_COND, (1u << 30) | 0x00FF8000u, true, rx, sizeof(rx), &r1b);
    ESP_LOGI(TAG, "raw ACMD41 R1=%02x idx=%d", r1b, idx);
    log_hex_prefix("raw ACMD41 rx", rx, sizeof(rx));
}

// Leave CS as a plain high output that sdspi can reconfigure without a stale
// "GPIO conflict" reservation from gpio_output_enable.
static void release_cs_for_sdspi(void)
{
    gpio_reset_pin(BOARD_SD_CS);
    gpio_set_direction(BOARD_SD_CS, GPIO_MODE_OUTPUT);
    gpio_set_level(BOARD_SD_CS, 1);
}

// SD spec: ≥74 clocks with CS high before the first CMD0 after power-up, then
// CMD0 with CS low to enter SPI mode. Also clears sticky/lagging R1 flags that
// otherwise make sdmmc_card_init return ESP_ERR_INVALID_STATE on this badge.
static void prepare_card_for_mount(void)
{
    bitbang_wake_and_probe();
    release_cs_for_sdspi();
}

static void update_usage_locked(void)
{
    s_total_bytes = s_free_bytes = 0;
    if (s_card && s_state == BSP_SD_MOUNTED) {
        esp_vfs_fat_info(BSP_SD_MOUNT, &s_total_bytes, &s_free_bytes);
    }
}

// One mount attempt at a fixed post-init SPI clock. Probing is always 400 kHz.
static esp_err_t mount_at_freq_locked(bool format_if_unusable, int freq_khz)
{
    prepare_card_for_mount();

    sdmmc_host_t host = SDSPI_HOST_DEFAULT();
    host.slot = BOARD_SPI_HOST;
    host.do_transaction = sd_do_transaction;
    host.max_freq_khz = freq_khz;
    // Bit-slip / sticky-flag cards often fail data CRC during init; SPI mode
    // allows ignoring data CRC (command CRC still applies).
    host.flags |= SDMMC_HOST_FLAG_SPI_IGNORE_DATA_CRC;

    sdspi_device_config_t slot = SDSPI_DEVICE_CONFIG_DEFAULT();
    slot.host_id = BOARD_SPI_HOST;
    slot.gpio_cs = BOARD_SD_CS;

    esp_vfs_fat_sdmmc_mount_config_t cfg = {
        .format_if_mount_failed = format_if_unusable,
        .max_files = 5,
        .allocation_unit_size = 4096,
    };
    s_freq_khz = 0;
    esp_err_t err = esp_vfs_fat_sdspi_mount(BSP_SD_MOUNT, &host, &slot, &cfg, &s_card);
    // The card is initialised after both a clean mount and a FAT failure.
    if ((err == ESP_OK || err == ESP_FAIL) && probe_ignores_cs()) {
        ESP_LOGE(TAG, "card executes commands while deselected; it cannot share the bus with the LCD");
        if (err == ESP_OK) {
            esp_vfs_fat_sdcard_unmount(BSP_SD_MOUNT, s_card);
        }
        err = ESP_ERR_NOT_SUPPORTED;
        s_state = BSP_SD_INCOMPATIBLE;
    } else {
        switch (err) {
        case ESP_OK:
            s_state = BSP_SD_MOUNTED;
            break;
        case ESP_FAIL:          // card initialised, f_mount() failed
            s_state = BSP_SD_BAD_FS;
            break;
        case ESP_ERR_TIMEOUT:   // no answer to CMD0
            s_state = BSP_SD_NO_CARD;
            break;
        default:
            s_state = BSP_SD_ERROR;
            break;
        }
    }
    s_last_err = err;
    if (err != ESP_OK) {
        s_card = NULL;
        park_card();
        ESP_LOGW(TAG, "mount at %d kHz failed: %s -> %s", freq_khz, esp_err_to_name(err),
                 bsp_sd_state_str(s_state));
    } else {
        // Card reports the negotiated SPI clock after set_card_clk.
        if (s_card->real_freq_khz > 0) {
            s_freq_khz = s_card->real_freq_khz;
        } else if (s_card->max_freq_khz > 0) {
            s_freq_khz = s_card->max_freq_khz;
        } else {
            s_freq_khz = freq_khz;
        }
        update_usage_locked();
        ESP_LOGI(TAG, "mounted %s at %d kHz (requested %d)", s_card->cid.name, s_freq_khz, freq_khz);
    }
    return err;
}

static esp_err_t mount_locked(bool format_if_unusable)
{
    if (s_card) {
        return ESP_OK;
    }
#if defined(CONFIG_SOLANA_OS_SD_SPI_SAFE_CLOCK) && CONFIG_SOLANA_OS_SD_SPI_SAFE_CLOCK
    const int preferred = BOARD_SD_SPI_FALLBACK_FREQ_KHZ;
#else
    const int preferred = BOARD_SD_SPI_FREQ_KHZ;
#endif
    const int fallback = BOARD_SD_SPI_FALLBACK_FREQ_KHZ;

    esp_err_t err = mount_at_freq_locked(format_if_unusable, preferred);
    // Soft remount: ESP_ERR_INVALID_STATE is often sticky R1 / race on this bus,
    // not a missing card. Park, wait, and retry once at the same clock before
    // changing frequency.
    if (err == ESP_ERR_INVALID_STATE) {
        ESP_LOGW(TAG, "retrying mount after ESP_ERR_INVALID_STATE at %d kHz", preferred);
        park_card();
        vTaskDelay(pdMS_TO_TICKS(50));
        err = mount_at_freq_locked(format_if_unusable, preferred);
    }
    // Retry at 20 MHz when a faster clock looks like the culprit. Skip empty
    // slots and cards rejected for CS non-compliance — those are not clock bugs.
    if (err != ESP_OK && preferred > fallback &&
        s_state != BSP_SD_NO_CARD && s_state != BSP_SD_INCOMPATIBLE) {
        ESP_LOGW(TAG, "falling back to %d kHz after %s at %d kHz", fallback,
                 esp_err_to_name(err), preferred);
        park_card();
        vTaskDelay(pdMS_TO_TICKS(20));
        err = mount_at_freq_locked(format_if_unusable, fallback);
        if (err == ESP_ERR_INVALID_STATE) {
            ESP_LOGW(TAG, "retrying mount after ESP_ERR_INVALID_STATE at %d kHz", fallback);
            park_card();
            vTaskDelay(pdMS_TO_TICKS(50));
            err = mount_at_freq_locked(format_if_unusable, fallback);
        }
    }
    return err;
}

esp_err_t bsp_sd_mount(void)
{
    ESP_RETURN_ON_ERROR(bsp_spi_bus_init(), TAG, "bus");
    // Keep sdspi's per-command chatter out of the console.
    esp_log_level_set("sdspi_transaction", ESP_LOG_WARN);
    LOCK();
    esp_err_t err = mount_locked(false);
    UNLOCK();
    return err;
}

esp_err_t bsp_sd_unmount(void)
{
    LOCK();
    esp_err_t err = ESP_OK;
    if (s_card) {
        err = esp_vfs_fat_sdcard_unmount(BSP_SD_MOUNT, s_card);
        s_card = NULL;
        park_card();
    }
    s_state = BSP_SD_NOT_MOUNTED;
    s_freq_khz = 0;
    UNLOCK();
    return err;
}

esp_err_t bsp_sd_format(void)
{
    LOCK();
    esp_err_t err;
    if (s_card) {
        ESP_LOGW(TAG, "formatting mounted card");
        err = esp_vfs_fat_sdcard_format(BSP_SD_MOUNT, s_card);
        update_usage_locked();
    } else {
        // Mounting with format_if_mount_failed repartitions and formats a card
        // whose volume FatFs cannot use.
        ESP_LOGW(TAG, "formatting unusable card");
        err = mount_locked(true);
    }
    UNLOCK();
    return err;
}

void bsp_sd_refresh_usage(void)
{
    LOCK();
    update_usage_locked();
    UNLOCK();
}

void bsp_sd_get_info(bsp_sd_info_t *out)
{
    memset(out, 0, sizeof(*out));
    if (!s_lock) {
        out->state = BSP_SD_NOT_MOUNTED;
        return;
    }
    LOCK();
    out->state = s_state;
    out->last_err = s_last_err;
    out->freq_khz = s_freq_khz;
    if (s_card) {
        strlcpy(out->name, s_card->cid.name, sizeof(out->name));
        out->type = (s_card->ocr & SD_OCR_SDHC_CAP) ? "SDHC/SDXC" : "SDSC";
        out->card_mb = (uint32_t)(((uint64_t)s_card->csd.capacity * s_card->csd.sector_size) >> 20);
        out->total_bytes = s_total_bytes;
        out->free_bytes = s_free_bytes;
        if (out->freq_khz <= 0 && s_card->max_freq_khz > 0) {
            out->freq_khz = s_card->max_freq_khz;
        }
    }
    UNLOCK();
}

void bsp_sd_print_card(void)
{
    LOCK();
    if (s_card) {
        sdmmc_card_print_info(stdout, s_card);
    } else {
        printf("SD: %s (last error %s)\n", bsp_sd_state_str(s_state), esp_err_to_name(s_last_err));
    }
    UNLOCK();
}

const char *bsp_sd_state_str(bsp_sd_state_t s)
{
    switch (s) {
    case BSP_SD_MOUNTED:     return "mounted";
    case BSP_SD_NO_CARD:     return "no card";
    case BSP_SD_BAD_FS:      return "unsupported format";
    case BSP_SD_ERROR:       return "card error";
    case BSP_SD_INCOMPATIBLE: return "incompatible card";
    default:                 return "not mounted";
    }
}
