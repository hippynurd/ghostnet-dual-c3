#include <stdatomic.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "driver/usb_serial_jtag.h"
#include "esp_event.h"
#include "esp_log.h"
#include "esp_netif.h"
#include "esp_wifi.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "nvs_flash.h"

typedef enum { JOB_AP, JOB_STOP } job_kind_t;
typedef struct { job_kind_t kind; unsigned generation; } job_t;
typedef struct {
    job_t job;
    esp_err_t error;
    uint16_t count;
    wifi_ap_record_t *aps;
} result_t;

static QueueHandle_t jobs, results;
static SemaphoreHandle_t scan_done;
static atomic_uint generation, scan_status;
static esp_err_t radio_error;
static result_t pending;
static uint16_t pending_index;
static bool have_pending, input_streaming;

/* Only app_main writes protocol bytes. The radio task never prints. */
static void send_bytes(const void *data, size_t length)
{
    const uint8_t *p = data;
    while (length) {
        int n = usb_serial_jtag_write_bytes(p, length, pdMS_TO_TICKS(20));
        if (n > 0) { p += n; length -= n; }
        else { vTaskDelay(1); }
    }
}

static void send_text(const char *text) { send_bytes(text, strlen(text)); }
static bool cancelled(job_t job) { return atomic_load(&generation) != job.generation; }

static void on_scan_done(void *arg, esp_event_base_t base, int32_t id, void *data)
{
    const wifi_event_sta_scan_done_t *event = data;
    atomic_store(&scan_status, event->status);
    xSemaphoreGive(scan_done);
}

static result_t scan_ap(job_t job)
{
    result_t result = { .job = job };
    const wifi_scan_config_t config = {
        .show_hidden = true,
        .scan_type = WIFI_SCAN_TYPE_ACTIVE,
        .scan_time.active = { .min = 80, .max = 180 },
    };
    while (xSemaphoreTake(scan_done, 0) == pdTRUE) {}
    result.error = esp_wifi_scan_start(&config, false);
    if (result.error != ESP_OK) { return result; }
    TickType_t started = xTaskGetTickCount();
    while (xSemaphoreTake(scan_done, pdMS_TO_TICKS(10)) != pdTRUE) {
        if (cancelled(job) || xTaskGetTickCount() - started > pdMS_TO_TICKS(10000)) {
            esp_wifi_scan_stop();
            /* Consume the cancellation event before another scan can start. */
            xSemaphoreTake(scan_done, portMAX_DELAY);
            esp_wifi_clear_ap_list();
            result.error = ESP_ERR_TIMEOUT;
            return result;
        }
    }
    if (cancelled(job)) {
        esp_wifi_clear_ap_list();
        return result;
    }
    if (atomic_load(&scan_status) != 0) {
        esp_wifi_clear_ap_list();
        result.error = ESP_FAIL;
        return result;
    }
    result.error = esp_wifi_scan_get_ap_num(&result.count);
    if (result.error == ESP_OK && result.count) {
        result.aps = calloc(result.count, sizeof(*result.aps));
        if (!result.aps) { result.error = ESP_ERR_NO_MEM; }
        else { result.error = esp_wifi_scan_get_ap_records(&result.count, result.aps); }
    }
    esp_wifi_clear_ap_list();
    return result;
}

static void radio_task(void *arg)
{
    job_t job;
    for (;;) {
        if (xQueueReceive(jobs, &job, portMAX_DELAY) != pdTRUE) { continue; }
        if (cancelled(job)) { continue; }
        result_t result = { .job = job, .error = radio_error };
        if (radio_error == ESP_OK && job.kind == JOB_AP) { result = scan_ap(job); }
        if (job.kind == JOB_STOP) { result.error = ESP_OK; }
        xQueueSend(results, &result, portMAX_DELAY);
    }
}

static void discard_pending(void)
{
    if (have_pending) { free(pending.aps); have_pending = false; }
}

static void command(const char *line)
{
    job_kind_t kind;
    if (!strcmp(line, "SCANAP")) { kind = JOB_AP; }
    else if (!strcmp(line, "STOP")) { kind = JOB_STOP; }
    else {
        send_text("ERR "); send_text(line); send_text("\nDONE\n");
        return;
    }
    discard_pending();
    job_t job = { .kind = kind, .generation = atomic_fetch_add(&generation, 1) + 1 };
    xQueueOverwrite(jobs, &job);
}

/* Preserve spaces. Escape bytes which could break the one-line wire format. */
static void ssid_text(const uint8_t *ssid, char out[129])
{
    char *p = out;
    for (size_t i = 0; i < 32 && ssid[i]; ++i) {
        uint8_t c = ssid[i];
        if (c == '\\') { *p++ = '\\'; *p++ = '\\'; }
        else if (c >= 32 && c <= 126) { *p++ = c; }
        else { p += sprintf(p, "\\x%02X", c); }
    }
    *p = 0;
}

static void emit_result(void)
{
    result_t incoming;
    while (xQueueReceive(results, &incoming, 0) == pdTRUE) {
        if (cancelled(incoming.job)) { free(incoming.aps); continue; }
        discard_pending();
        pending = incoming; pending_index = 0; have_pending = true;
    }
    if (!have_pending || input_streaming) { return; }
    if (pending.error != ESP_OK) {
        send_text("ERR SCANAP\nDONE\n");
        discard_pending();
        return;
    }
    if (pending_index < pending.count) {
        const wifi_ap_record_t *ap = &pending.aps[pending_index];
        char ssid[129], line[224];
        ssid_text(ap->ssid, ssid);
        int n = snprintf(line, sizeof(line),
            "AP %u %02X:%02X:%02X:%02X:%02X:%02X %d %u %s\n",
            pending_index, ap->bssid[0], ap->bssid[1], ap->bssid[2],
            ap->bssid[3], ap->bssid[4], ap->bssid[5], ap->rssi, ap->primary, ssid);
        send_bytes(line, n);
        ++pending_index;
    } else {
        send_text("DONE\n");
        discard_pending();
    }
}

static char input_line[128];
static size_t input_used;

static void append_input(uint8_t c)
{
    if (!input_streaming && (input_used == sizeof(input_line) - 1 || c == 0)) {
        send_text("ERR "); send_bytes(input_line, input_used); input_streaming = true;
    }
    if (input_streaming) { send_bytes(&c, 1); }
    else { input_line[input_used++] = c; }
}

/* Oversized unknown lines are echoed incrementally, without truncation. */
static void input_byte(uint8_t c)
{
    static bool held_cr;
    if (c == '\n') {
        if (input_streaming) { send_text("\nDONE\n"); }
        else { input_line[input_used] = 0; command(input_line); }
        input_used = 0; input_streaming = false; held_cr = false;
        return;
    }
    if (held_cr) { append_input('\r'); held_cr = false; }
    if (c == '\r') { held_cr = true; return; }
    append_input(c);
}

static esp_err_t init_radio(void)
{
    esp_err_t err;
    if ((err = nvs_flash_init()) != ESP_OK) { return err; }
    if ((err = esp_netif_init()) != ESP_OK) { return err; }
    if ((err = esp_event_loop_create_default()) != ESP_OK) { return err; }
    if ((err = esp_event_handler_register(WIFI_EVENT, WIFI_EVENT_SCAN_DONE,
                                         on_scan_done, NULL)) != ESP_OK) { return err; }
    wifi_init_config_t config = WIFI_INIT_CONFIG_DEFAULT();
    config.nvs_enable = false;
    if ((err = esp_wifi_init(&config)) != ESP_OK) { return err; }
    if ((err = esp_wifi_set_storage(WIFI_STORAGE_RAM)) != ESP_OK) { return err; }
    if ((err = esp_wifi_set_mode(WIFI_MODE_STA)) != ESP_OK) { return err; }
    if ((err = esp_wifi_start()) != ESP_OK) { return err; }
    return esp_wifi_set_ps(WIFI_PS_NONE);
}

void app_main(void)
{
    esp_log_level_set("*", ESP_LOG_NONE);
    usb_serial_jtag_driver_config_t usb = { .rx_buffer_size = 2048, .tx_buffer_size = 4096 };
    if (usb_serial_jtag_driver_install(&usb) != ESP_OK) { abort(); }
    jobs = xQueueCreate(1, sizeof(job_t));
    results = xQueueCreate(4, sizeof(result_t));
    scan_done = xSemaphoreCreateBinary();
    if (!jobs || !results || !scan_done) { abort(); }
    radio_error = init_radio();
    if (xTaskCreate(radio_task, "radio", 4096, NULL, 5, NULL) != pdPASS) { abort(); }
    for (;;) {
        uint8_t bytes[64];
        int n = usb_serial_jtag_read_bytes(bytes, sizeof(bytes), pdMS_TO_TICKS(10));
        for (int i = 0; i < n; ++i) { input_byte(bytes[i]); }
        emit_result();
    }
}
