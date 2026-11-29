#include "radio_transport.h"
#include "protocol.h"
#include "sdkconfig.h"
#include "driver/uart.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include <string.h>

#ifndef STUB_MODE
#define STUB_MODE 1
#endif

static const char *TAG = "radio_link";
#if !STUB_MODE
static const uart_port_t RADIO_UART = UART_NUM_1;
#endif

esp_err_t radio_transport_init(void)
{
#if STUB_MODE
    ESP_LOGI(TAG, "STUB_MODE=1; radio UART is not initialized");
    return ESP_OK;
#else
    const uart_config_t config = {
        .baud_rate = 115200, .data_bits = UART_DATA_8_BITS, .parity = UART_PARITY_DISABLE,
        .stop_bits = UART_STOP_BITS_1, .flow_ctrl = UART_HW_FLOWCTRL_DISABLE,
        .source_clk = UART_SCLK_DEFAULT,
    };
    if (CONFIG_GHOSTNET_RADIO_TX_GPIO == CONFIG_GHOSTNET_RADIO_RX_GPIO) return ESP_ERR_INVALID_ARG;
    esp_err_t err = uart_param_config(RADIO_UART, &config);
    if (err != ESP_OK) return err;
    err = uart_set_pin(RADIO_UART, CONFIG_GHOSTNET_RADIO_TX_GPIO, CONFIG_GHOSTNET_RADIO_RX_GPIO,
                       UART_PIN_NO_CHANGE, UART_PIN_NO_CHANGE);
    if (err != ESP_OK) return err;
    ESP_LOGI(TAG, "STUB_MODE=0; UART1 TX=%d RX=%d 115200 8N1 (console separate)",
             CONFIG_GHOSTNET_RADIO_TX_GPIO, CONFIG_GHOSTNET_RADIO_RX_GPIO);
    return uart_driver_install(RADIO_UART, 8192, 0, 0, NULL, 0);
#endif
}

static esp_err_t accept_line(const char *line, const char *command, radio_reply_t *reply)
{
    protocol_record_t record;
    if (!protocol_parse_line(line, &record)) return ESP_ERR_INVALID_RESPONSE;
    if (reply->done || (reply->radio_error && record.kind != RECORD_DONE)) return ESP_ERR_INVALID_RESPONSE;
    if (record.kind == RECORD_AP) {
        if (strcmp(command, "SCANAP") || record.index != reply->ap_count) return ESP_ERR_INVALID_RESPONSE;
        ++reply->ap_count;
    } else if (record.kind == RECORD_STA) {
        if (strcmp(command, "SCANSTA")) return ESP_ERR_INVALID_RESPONSE;
        ++reply->station_count;
    } else if (record.kind == RECORD_ERROR) {
        reply->radio_error = true;
    } else if (record.kind == RECORD_DONE) reply->done = true;
    size_t length = strlen(line);
    if (reply->length + length + 2 > sizeof(reply->wire)) return ESP_ERR_NO_MEM;
    memcpy(reply->wire + reply->length, line, length);
    reply->length += length;
    reply->wire[reply->length++] = '\n';
    reply->wire[reply->length] = 0;
    return ESP_OK;
}

#if !STUB_MODE
static esp_err_t write_command(const char *command)
{
    size_t length = strlen(command);
    if (uart_write_bytes(RADIO_UART, command, length) != (int)length ||
        uart_write_bytes(RADIO_UART, "\n", 1) != 1) return ESP_FAIL;
    return ESP_OK;
}

/* Drain STOP through DONE after an error so a late completion cannot end the next scan. */
static esp_err_t synchronize(void)
{
    uart_flush_input(RADIO_UART);
    esp_err_t err = write_command("STOP");
    if (err != ESP_OK) return err;
    char line[PROTOCOL_LINE_CAPACITY];
    size_t used = 0;
    int64_t deadline = esp_timer_get_time() + 2000000;
    while (esp_timer_get_time() < deadline) {
        uint8_t c;
        if (uart_read_bytes(RADIO_UART, &c, 1, pdMS_TO_TICKS(20)) != 1) continue;
        if (c == '\n') {
            line[used] = 0;
            if (!strcmp(line, "DONE")) {
                /* An idle STOP racing a prior DONE can produce two completions. */
                uint8_t drain[128];
                int64_t drain_deadline = esp_timer_get_time() + 1000000;
                while (esp_timer_get_time() < drain_deadline &&
                       uart_read_bytes(RADIO_UART, drain, sizeof(drain), pdMS_TO_TICKS(100)) > 0) {}
                return ESP_OK;
            }
            used = 0;
        } else if (c != '\r' && used + 1 < sizeof(line)) line[used++] = (char)c;
    }
    return ESP_ERR_TIMEOUT;
}
#endif

esp_err_t radio_exchange(const char *command, atomic_bool *cancel, radio_reply_t *reply)
{
    memset(reply, 0, sizeof(*reply));
    ESP_LOGI(TAG, "command=%s", command);
    bool is_stop = !strcmp(command, "STOP");
#if STUB_MODE
    const char *p = protocol_stub_reply(command);
    while (*p) {
        if (!is_stop && atomic_load(cancel)) {
            strcpy(reply->wire, "DONE\n");
            reply->length = 5;
            reply->ap_count = reply->station_count = 0;
            reply->done = reply->cancelled = reply->stop_sent = true;
            return ESP_OK;
        }
        const char *newline = strchr(p, '\n');
        if (!newline || newline - p >= PROTOCOL_LINE_CAPACITY) return ESP_ERR_INVALID_RESPONSE;
        char line[PROTOCOL_LINE_CAPACITY];
        memcpy(line, p, (size_t)(newline - p));
        line[newline - p] = 0;
        esp_err_t err = accept_line(line, command, reply);
        if (err != ESP_OK) return err;
        p = newline + 1;
        if (!is_stop) vTaskDelay(pdMS_TO_TICKS(80));
    }
    return reply->done ? ESP_OK : ESP_ERR_INVALID_RESPONSE;
#else
    static bool synchronized;
    if (!synchronized) {
        esp_err_t sync_err = synchronize();
        if (sync_err != ESP_OK) return sync_err;
        synchronized = true;
    }
    esp_err_t err = write_command(command);
    if (err != ESP_OK) { synchronized = false; return err; }
    int64_t deadline = esp_timer_get_time() + 15000000;
    char line[PROTOCOL_LINE_CAPACITY];
    size_t used = 0;
    while (esp_timer_get_time() < deadline) {
        if (!is_stop && !reply->stop_sent && atomic_load(cancel)) {
            err = write_command("STOP");
            if (err != ESP_OK) break;
            reply->stop_sent = reply->cancelled = true;
            deadline = esp_timer_get_time() + 2000000;
        }
        uint8_t c;
        if (uart_read_bytes(RADIO_UART, &c, 1, pdMS_TO_TICKS(10)) != 1) continue;
        if (c == '\n') {
            line[used] = 0;
            used = 0;
            if (reply->cancelled) {
                if (strcmp(line, "DONE")) continue;
                strcpy(reply->wire, "DONE\n");
                reply->length = 5;
                reply->ap_count = reply->station_count = 0;
                reply->done = true;
                synchronized = false;
                return ESP_OK;
            }
            err = accept_line(line, command, reply);
            if (err != ESP_OK) { synchronized = false; return err; }
            if (reply->done) return ESP_OK;
        } else if (c != '\r') {
            if (!c || used + 1 >= sizeof(line)) { err = ESP_ERR_INVALID_RESPONSE; break; }
            line[used++] = (char)c;
        }
    }
    synchronized = false;
    return err == ESP_OK ? ESP_ERR_TIMEOUT : err;
#endif
}
