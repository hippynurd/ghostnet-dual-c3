#include <stdatomic.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "driver/usb_serial_jtag.h"
#include "driver/uart.h"
#include "driver/gpio.h"
#include "esp_event.h"
#include "esp_log.h"
#include "esp_netif.h"
#include "esp_wifi.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "nvs_flash.h"
#include "frame_pairs.h"
#include "command_input.h"

/* GPIO4/5 are unused, non-strapping pins; native USB stays on GPIO18/19. */
#define RADIO_UART UART_NUM_1
#define RADIO_TX_GPIO GPIO_NUM_4
#define RADIO_RX_GPIO GPIO_NUM_5
#define RADIO_BAUD 115200
typedef enum { TRANSPORT_USB, TRANSPORT_UART, TRANSPORT_COUNT } transport_t;
typedef struct { transport_t source; command_input_t parser; } input_t;
static input_t inputs[TRANSPORT_COUNT] = {
    [TRANSPORT_USB] = { .source = TRANSPORT_USB },
    [TRANSPORT_UART] = { .source = TRANSPORT_UART },
};
static bool uart_ready, active;
static transport_t active_source;

typedef enum { JOB_AP, JOB_STA, JOB_STOP } job_kind_t;
typedef struct { job_kind_t kind; unsigned generation; transport_t source; } job_t;
typedef struct {
    job_t job;
    esp_err_t error;
    uint16_t count;
    wifi_ap_record_t *aps;
    station_pair_t *stations;
} result_t;

static QueueHandle_t jobs, results;
static SemaphoreHandle_t scan_done;
static atomic_uint generation, scan_status;
static esp_err_t radio_error;
static result_t pending;
static uint16_t pending_index;
static bool have_pending;

#define MAX_STATION_PAIRS 256
#define STATION_SCAN_MS 6000
#define CHANNEL_DWELL_MS 120
static station_pair_t observed[MAX_STATION_PAIRS];
static uint16_t observed_count;
static bool accepting;
static portMUX_TYPE pair_lock = portMUX_INITIALIZER_UNLOCKED;

/* Only app_main writes protocol bytes. The radio task never prints. */
static void send_bytes(transport_t source, const void *data, size_t length)
{
    if (source == TRANSPORT_UART) {
        if (uart_ready) { uart_write_bytes(RADIO_UART, data, length); }
        return;
    }
    const uint8_t *p = data;
    TickType_t started = xTaskGetTickCount();
    while (length) {
        int n = usb_serial_jtag_write_bytes(p, length, pdMS_TO_TICKS(20));
        if (n > 0) { p += n; length -= n; }
        else { vTaskDelay(1); }
        /* An unplugged/non-reading USB host must not block the wired master. */
        if (xTaskGetTickCount() - started >= pdMS_TO_TICKS(100)) { return; }
    }
}

static void send_text(transport_t source, const char *text) { send_bytes(source, text, strlen(text)); }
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

/* Wi-Fi callback: no allocation, printing, USB access or frame retention. */
static void on_packet(void *buffer, wifi_promiscuous_pkt_type_t type)
{
    if (type != WIFI_PKT_DATA) { return; }
    const wifi_promiscuous_pkt_t *packet = buffer;
    if (packet->rx_ctrl.rx_state != 0 || packet->rx_ctrl.sig_len < 28) { return; }
    station_pair_t pair;
    if (!frame_station_pair(packet->payload, packet->rx_ctrl.sig_len - 4, &pair)) {
        return;
    }
    portENTER_CRITICAL(&pair_lock);
    if (accepting) {
        uint16_t i = 0;
        while (i < observed_count && memcmp(&observed[i], &pair, sizeof(pair))) { ++i; }
        if (i == observed_count && observed_count < MAX_STATION_PAIRS) {
            observed[observed_count++] = pair;
        }
    }
    portEXIT_CRITICAL(&pair_lock);
}

static result_t scan_sta(job_t job)
{
    result_t result = { .job = job };
    wifi_country_t country;
    result.error = esp_wifi_get_country(&country);
    if (result.error != ESP_OK) { return result; }
    uint8_t first = country.schan, last = country.schan + country.nchan - 1;
    if (first < 1 || last > 14 || last < first) { result.error = ESP_FAIL; return result; }
    const wifi_promiscuous_filter_t filter = { .filter_mask = WIFI_PROMIS_FILTER_MASK_DATA };
    result.error = esp_wifi_set_promiscuous_filter(&filter);
    if (result.error != ESP_OK) { return result; }
    result.error = esp_wifi_set_promiscuous_rx_cb(on_packet);
    if (result.error != ESP_OK) { return result; }
    result.error = esp_wifi_set_channel(first, WIFI_SECOND_CHAN_NONE);
    if (result.error != ESP_OK) { return result; }
    portENTER_CRITICAL(&pair_lock);
    observed_count = 0;
    accepting = true;
    portEXIT_CRITICAL(&pair_lock);
    result.error = esp_wifi_set_promiscuous(true);
    TickType_t started = xTaskGetTickCount(), hopped = started;
    uint8_t channel = first;
    while (result.error == ESP_OK && !cancelled(job) &&
           xTaskGetTickCount() - started < pdMS_TO_TICKS(STATION_SCAN_MS)) {
        TickType_t now = xTaskGetTickCount();
        if (now - hopped >= pdMS_TO_TICKS(CHANNEL_DWELL_MS)) {
            channel = channel == last ? first : channel + 1;
            result.error = esp_wifi_set_channel(channel, WIFI_SECOND_CHAN_NONE);
            hopped = now;
        }
        vTaskDelay(pdMS_TO_TICKS(10));
    }
    portENTER_CRITICAL(&pair_lock);
    accepting = false;
    result.count = observed_count;
    portEXIT_CRITICAL(&pair_lock);
    esp_err_t stopped = esp_wifi_set_promiscuous(false);
    if (result.error == ESP_OK) { result.error = stopped; }
    if (cancelled(job) || result.error != ESP_OK) { result.count = 0; return result; }
    if (result.count) {
        result.stations = malloc(result.count * sizeof(*result.stations));
        if (!result.stations) { result.error = ESP_ERR_NO_MEM; }
        else { memcpy(result.stations, observed, result.count * sizeof(*result.stations)); }
    }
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
        if (radio_error == ESP_OK && job.kind == JOB_STA) { result = scan_sta(job); }
        if (job.kind == JOB_STOP) { result.error = ESP_OK; }
        xQueueSend(results, &result, portMAX_DELAY);
    }
}

static void discard_pending(void)
{
    if (have_pending) {
        free(pending.aps); free(pending.stations); have_pending = false;
    }
}

static void command(void *context, const char *line)
{
    const input_t *input = context;
    transport_t source = input->source;
    job_kind_t kind;
    if (!strcmp(line, "SCANAP")) { kind = JOB_AP; }
    else if (!strcmp(line, "SCANSTA")) { kind = JOB_STA; }
    else if (!strcmp(line, "STOP")) { kind = JOB_STOP; }
    else {
        send_text(source, "ERR "); send_text(source, line); send_text(source, "\nDONE\n");
        return;
    }
    discard_pending();
    job_t job = { .kind = kind, .generation = atomic_fetch_add(&generation, 1) + 1,
                  .source = source };
    /* One shared radio. A different requester must close the old response too. */
    if (active && active_source != source) { send_text(active_source, "DONE\n"); }
    active = true;
    active_source = source;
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
        if (cancelled(incoming.job)) { free(incoming.aps); free(incoming.stations); continue; }
        discard_pending();
        pending = incoming; pending_index = 0; have_pending = true;
    }
    if (!have_pending || inputs[pending.job.source].parser.streaming) { return; }
    transport_t source = pending.job.source;
    if (pending.error != ESP_OK) {
        send_text(source, pending.job.kind == JOB_STA ? "ERR SCANSTA\nDONE\n" : "ERR SCANAP\nDONE\n");
        active = false;
        discard_pending();
        return;
    }
    if (pending_index < pending.count) {
        if (pending.job.kind == JOB_STA) {
            const station_pair_t *p = &pending.stations[pending_index++];
            char line[48];
            int n = snprintf(line, sizeof(line),
                "STA %02X:%02X:%02X:%02X:%02X:%02X %02X:%02X:%02X:%02X:%02X:%02X\n",
                p->station[0], p->station[1], p->station[2],
                p->station[3], p->station[4], p->station[5],
                p->bssid[0], p->bssid[1], p->bssid[2],
                p->bssid[3], p->bssid[4], p->bssid[5]);
            send_bytes(source, line, n);
            return;
        }
        const wifi_ap_record_t *ap = &pending.aps[pending_index];
        char ssid[129], line[224];
        ssid_text(ap->ssid, ssid);
        int n = snprintf(line, sizeof(line),
            "AP %u %02X:%02X:%02X:%02X:%02X:%02X %d %u %s\n",
            pending_index, ap->bssid[0], ap->bssid[1], ap->bssid[2],
            ap->bssid[3], ap->bssid[4], ap->bssid[5], ap->rssi, ap->primary, ssid);
        send_bytes(source, line, n);
        ++pending_index;
    } else {
        send_text(source, "DONE\n");
        active = false;
        discard_pending();
    }
}

static void input_output(void *context, const void *data, size_t length)
{
    const input_t *input = context;
    send_bytes(input->source, data, length);
}

/* Exercise the real UART peripheral internally before mapping TX to a pad.
 * No jumper is needed, and no test bytes are put on the master's wire. */
static esp_err_t init_uart(void)
{
    const uart_config_t config = {
        .baud_rate = RADIO_BAUD, .data_bits = UART_DATA_8_BITS,
        .parity = UART_PARITY_DISABLE, .stop_bits = UART_STOP_BITS_1,
        .flow_ctrl = UART_HW_FLOWCTRL_DISABLE, .source_clk = UART_SCLK_DEFAULT,
    };
    esp_err_t err = gpio_reset_pin(RADIO_TX_GPIO);
    if (err != ESP_OK) { return err; }
    if ((err = gpio_reset_pin(RADIO_RX_GPIO)) != ESP_OK) { return err; }
    if ((err = uart_param_config(RADIO_UART, &config)) != ESP_OK) { return err; }
    if ((err = uart_driver_install(RADIO_UART, 2048, 2048, 0, NULL, 0)) != ESP_OK) { return err; }
    if ((err = uart_set_loop_back(RADIO_UART, true)) != ESP_OK) { return err; }
    const uint8_t pattern[] = { 0x00, 0x55, 0xaa, 0xff, 'U', 'A', 'R', 'T', '1', '\r', '\n' };
    uint8_t received[sizeof(pattern)];
    size_t used = 0;
    if (uart_write_bytes(RADIO_UART, pattern, sizeof(pattern)) != sizeof(pattern)) { err = ESP_FAIL; }
    if (err == ESP_OK) { err = uart_wait_tx_done(RADIO_UART, pdMS_TO_TICKS(200)); }
    TickType_t started = xTaskGetTickCount();
    while (err == ESP_OK && used < sizeof(received) &&
           xTaskGetTickCount() - started < pdMS_TO_TICKS(250)) {
        int count = uart_read_bytes(RADIO_UART, received + used, sizeof(received) - used,
                                   pdMS_TO_TICKS(20));
        if (count > 0) { used += (size_t)count; }
    }
    if (err == ESP_OK && (used != sizeof(pattern) || memcmp(pattern, received, sizeof(pattern)))) {
        err = ESP_ERR_INVALID_RESPONSE;
    }
    esp_err_t disabled = uart_set_loop_back(RADIO_UART, false);
    if (err != ESP_OK) { return err; }
    if (disabled != ESP_OK) { return disabled; }
    if ((err = uart_flush_input(RADIO_UART)) != ESP_OK) { return err; }
    if ((err = uart_set_pin(RADIO_UART, RADIO_TX_GPIO, RADIO_RX_GPIO,
                            UART_PIN_NO_CHANGE, UART_PIN_NO_CHANGE)) != ESP_OK) { return err; }
    return gpio_set_pull_mode(RADIO_RX_GPIO, GPIO_PULLUP_ONLY);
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
    esp_err_t uart_error = init_uart();
    uart_ready = uart_error == ESP_OK;
    /* USB-only boot diagnostics, before command service; UART stays protocol-only. */
    char boot[160];
    snprintf(boot, sizeof(boot), "UART1 %s TX=%d RX=%d baud=%d 8N1; internal loopback %s (%s)\n",
             uart_ready ? "ready" : "unavailable", RADIO_TX_GPIO, RADIO_RX_GPIO, RADIO_BAUD,
             uart_ready ? "PASS" : "FAIL", esp_err_to_name(uart_error));
    send_text(TRANSPORT_USB, boot);
    jobs = xQueueCreate(1, sizeof(job_t));
    results = xQueueCreate(4, sizeof(result_t));
    scan_done = xSemaphoreCreateBinary();
    if (!jobs || !results || !scan_done) { abort(); }
    radio_error = init_radio();
    if (xTaskCreate(radio_task, "radio", 4096, NULL, 5, NULL) != pdPASS) { abort(); }
    for (;;) {
        uint8_t bytes[64];
        for (transport_t source = TRANSPORT_USB; source < TRANSPORT_COUNT; ++source) {
            if (source == TRANSPORT_UART && !uart_ready) { continue; }
            int n = source == TRANSPORT_USB
                ? usb_serial_jtag_read_bytes(bytes, sizeof(bytes), 0)
                : uart_read_bytes(RADIO_UART, bytes, sizeof(bytes), 0);
            for (int i = 0; i < n; ++i) {
                command_input_byte(&inputs[source].parser, bytes[i], &inputs[source], command, input_output);
            }
        }
        emit_result();
        vTaskDelay(1);
    }
}
