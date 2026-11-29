#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "sdkconfig.h"
#include "esp_event.h"
#include "esp_http_server.h"
#include "esp_http_client.h"
#include "esp_log.h"
#include "esp_netif.h"
#include "esp_timer.h"
#include "esp_wifi.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "nvs_flash.h"
#include "radio_transport.h"

#ifndef STUB_MODE
#define STUB_MODE 1
#endif

static const char *TAG = "ghostnet";
extern const char index_html_start[] asm("_binary_index_html_start");
extern const char index_html_end[] asm("_binary_index_html_end");
typedef struct { const char *command; httpd_req_t *request; } job_t;
static QueueHandle_t jobs;
static SemaphoreHandle_t state_lock;
static bool busy;
static httpd_req_t *pending_stop;
static atomic_bool cancel_requested;
static radio_reply_t reply, stop_reply;
static httpd_handle_t server;
static char ap_bssid[18];

static esp_err_t text_response(httpd_req_t *req, const char *text, size_t length)
{
    httpd_resp_set_type(req, "text/plain; charset=utf-8");
    httpd_resp_set_hdr(req, "Cache-Control", "no-store");
    httpd_resp_set_hdr(req, "Connection", "close");
    return httpd_resp_send(req, text, length);
}

static void finish_request(httpd_req_t *request, const radio_reply_t *response, esp_err_t error)
{
    if (error != ESP_OK) {
        httpd_resp_set_status(request, "502 Bad Gateway");
        char text[100];
        int length = snprintf(text, sizeof(text), "Radio link failed: %s\n", esp_err_to_name(error));
        text_response(request, text, (size_t)length);
    } else text_response(request, response->wire, response->length);
    httpd_req_async_handler_complete(request);
}

static void radio_worker(void *arg)
{
    job_t job;
    for (;;) {
        if (xQueueReceive(jobs, &job, portMAX_DELAY) != pdTRUE) continue;
        esp_err_t error = radio_exchange(job.command, &cancel_requested, &reply);
        ESP_LOGI(TAG, "%s parsed: AP=%u STA=%u DONE=%d cancelled=%d error=%s",
                 job.command, reply.ap_count, reply.station_count, reply.done, reply.cancelled,
                 esp_err_to_name(error));
        finish_request(job.request, &reply, error);

        xSemaphoreTake(state_lock, portMAX_DELAY);
        httpd_req_t *stop = pending_stop;
        if (!stop) {
            busy = false;
            atomic_store(&cancel_requested, false);
            xSemaphoreGive(state_lock);
            continue;
        }
        xSemaphoreGive(state_lock);
        esp_err_t stop_error = error;
        if (error == ESP_OK && reply.stop_sent) {
            memset(&stop_reply, 0, sizeof(stop_reply));
            strcpy(stop_reply.wire, "DONE\n"); stop_reply.length = 5; stop_reply.done = true;
        } else stop_error = radio_exchange("STOP", &cancel_requested, &stop_reply);
        finish_request(stop, &stop_reply, stop_error);
        xSemaphoreTake(state_lock, portMAX_DELAY);
        pending_stop = NULL;
        busy = false;
        atomic_store(&cancel_requested, false);
        xSemaphoreGive(state_lock);
    }
}

static esp_err_t command_handler(httpd_req_t *req)
{
    const char *command = req->user_ctx;
    /* Commands have no body; consuming it is unnecessary and rejects ambiguous requests. */
    if (req->content_len) return httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "Send an empty command request");
    bool stop = !strcmp(command, "STOP");
    xSemaphoreTake(state_lock, portMAX_DELAY);
    if (busy && (!stop || pending_stop)) {
        xSemaphoreGive(state_lock);
        httpd_resp_set_status(req, "409 Conflict");
        return text_response(req, "A command is already running\n", 29);
    }
    httpd_req_t *async = NULL;
    esp_err_t err = httpd_req_async_handler_begin(req, &async);
    if (err != ESP_OK) { xSemaphoreGive(state_lock); return err; }
    if (busy) {
        pending_stop = async;
        atomic_store(&cancel_requested, true);
    } else {
        busy = true;
        atomic_store(&cancel_requested, false);
        job_t job = { .command = command, .request = async };
        if (xQueueSend(jobs, &job, 0) != pdTRUE) {
            busy = false;
            httpd_resp_send_err(async, HTTPD_500_INTERNAL_SERVER_ERROR, "Command queue full");
            httpd_req_async_handler_complete(async);
        }
    }
    xSemaphoreGive(state_lock);
    return ESP_OK;
}

static esp_err_t index_handler(httpd_req_t *req)
{
    httpd_resp_set_type(req, "text/html; charset=utf-8");
    httpd_resp_set_hdr(req, "Cache-Control", "no-store");
    httpd_resp_set_hdr(req, "Content-Security-Policy", "default-src 'self'; script-src 'self' 'unsafe-inline'; style-src 'self' 'unsafe-inline'; connect-src 'self'");
    return httpd_resp_send(req, index_html_start, index_html_end - index_html_start - 1);
}

static esp_err_t status_handler(httpd_req_t *req)
{
    xSemaphoreTake(state_lock, portMAX_DELAY);
    bool running = busy;
    xSemaphoreGive(state_lock);
    char body[220];
    int length = snprintf(body, sizeof(body), "{\"name\":\"GhostNet\",\"stub_mode\":%s,\"busy\":%s,\"ap_bssid\":\"%s\",\"uptime_ms\":%lld}",
                          STUB_MODE ? "true" : "false", running ? "true" : "false",
                          ap_bssid,
                          (long long)(esp_timer_get_time() / 1000));
    httpd_resp_set_type(req, "application/json");
    httpd_resp_set_hdr(req, "Cache-Control", "no-store");
    return httpd_resp_send(req, body, length);
}

static void wifi_event(void *arg, esp_event_base_t base, int32_t id, void *data)
{
    if (id == WIFI_EVENT_AP_START) ESP_LOGI(TAG, "AP GhostNet started (open); http://192.168.4.1");
    else if (id == WIFI_EVENT_AP_STACONNECTED) ESP_LOGI(TAG, "A client joined GhostNet");
    else if (id == WIFI_EVENT_AP_STADISCONNECTED) ESP_LOGI(TAG, "A client left GhostNet");
}

static void start_ap(void)
{
    esp_err_t err = nvs_flash_init();
    if (err == ESP_ERR_NVS_NO_FREE_PAGES || err == ESP_ERR_NVS_NEW_VERSION_FOUND) {
        ESP_ERROR_CHECK(nvs_flash_erase()); err = nvs_flash_init();
    }
    ESP_ERROR_CHECK(err);
    ESP_ERROR_CHECK(esp_netif_init());
    ESP_ERROR_CHECK(esp_event_loop_create_default());
    esp_netif_t *ap = esp_netif_create_default_wifi_ap();
    if (!ap) abort();
    ESP_ERROR_CHECK(esp_netif_dhcps_stop(ap));
    esp_netif_ip_info_t info;
    IP4_ADDR(&info.ip, 192, 168, 4, 1);
    IP4_ADDR(&info.gw, 192, 168, 4, 1);
    IP4_ADDR(&info.netmask, 255, 255, 255, 0);
    ESP_ERROR_CHECK(esp_netif_set_ip_info(ap, &info));
    ESP_ERROR_CHECK(esp_netif_dhcps_start(ap));
    ESP_ERROR_CHECK(esp_event_handler_register(WIFI_EVENT, ESP_EVENT_ANY_ID, wifi_event, NULL));
    wifi_init_config_t config = WIFI_INIT_CONFIG_DEFAULT();
    config.nvs_enable = false;
    ESP_ERROR_CHECK(esp_wifi_init(&config));
    ESP_ERROR_CHECK(esp_wifi_set_storage(WIFI_STORAGE_RAM));
    wifi_config_t wifi = { .ap = { .ssid = "GhostNet", .ssid_len = 8, .channel = 6,
        .ssid_hidden = 0, .beacon_interval = 100,
        .authmode = WIFI_AUTH_OPEN, .max_connection = 4, .pmf_cfg = { .required = false } } };
    ESP_ERROR_CHECK(esp_wifi_set_mode(WIFI_MODE_AP));
    ESP_ERROR_CHECK(esp_wifi_set_config(WIFI_IF_AP, &wifi));
    ESP_ERROR_CHECK(esp_wifi_start());
    /* Avoid the highest-power operating point on this bench Super Mini. */
    ESP_ERROR_CHECK(esp_wifi_set_max_tx_power(60)); /* 0.25 dBm units: 15 dBm. */
    int8_t tx_power;
    ESP_ERROR_CHECK(esp_wifi_get_max_tx_power(&tx_power));
    ESP_LOGI(TAG, "SoftAP visible, beacon=100 TU, max TX power=%d quarter-dBm", tx_power);
    uint8_t mac[6];
    ESP_ERROR_CHECK(esp_wifi_get_mac(WIFI_IF_AP, mac));
    snprintf(ap_bssid, sizeof(ap_bssid), "%02X:%02X:%02X:%02X:%02X:%02X",
             mac[0], mac[1], mac[2], mac[3], mac[4], mac[5]);
    ESP_LOGI(TAG, "GhostNet BSSID=%s", ap_bssid);
}

/* On-device loopback checks exercise the same real HTTP handlers when no PC joins. */
static void http_selftest(void *arg)
{
    vTaskDelay(pdMS_TO_TICKS(1500));
    const char *paths[] = { "/api/status", "/", "/api/scan/ap", "/api/scan/sta", "/api/stop" };
    for (size_t i = 0; i < sizeof(paths) / sizeof(paths[0]); ++i) {
        char url[96];
        snprintf(url, sizeof(url), "http://192.168.4.1%s", paths[i]);
        esp_http_client_config_t config = { .url = url, .timeout_ms = 4000 };
        esp_http_client_handle_t client = esp_http_client_init(&config);
        if (!client) { ESP_LOGE(TAG, "SELFTEST client allocation failed"); continue; }
        if (i >= 2) esp_http_client_set_method(client, HTTP_METHOD_POST);
        esp_err_t err = esp_http_client_open(client, 0);
        int status = 0;
        if (err == ESP_OK) {
            esp_http_client_fetch_headers(client);
            status = esp_http_client_get_status_code(client);
            char chunk[384];
            int count;
            size_t bytes = 0;
            while ((count = esp_http_client_read(client, chunk, sizeof(chunk) - 1)) > 0) {
                bytes += (size_t)count;
                if (i >= 2) { chunk[count] = 0; ESP_LOGI(TAG, "SELFTEST %s wire: %s", paths[i], chunk); }
            }
            ESP_LOGI(TAG, "SELFTEST HTTP %s status=%d bytes=%u", paths[i], status, (unsigned)bytes);
        } else ESP_LOGE(TAG, "SELFTEST %s failed: %s", paths[i], esp_err_to_name(err));
        esp_http_client_cleanup(client);
    }
    vTaskDelete(NULL);
}

void app_main(void)
{
    ESP_LOGI(TAG, "GhostNet master starting; STUB_MODE=%d; target=ESP32-C3", STUB_MODE);
    state_lock = xSemaphoreCreateMutex();
    jobs = xQueueCreate(1, sizeof(job_t));
    if (!state_lock || !jobs) abort();
    ESP_ERROR_CHECK(radio_transport_init());
    if (xTaskCreate(radio_worker, "radio_worker", 6144, NULL, 5, NULL) != pdPASS) abort();
    start_ap();
    httpd_config_t config = HTTPD_DEFAULT_CONFIG();
    config.stack_size = 6144;
    config.max_open_sockets = 5;
    config.lru_purge_enable = true;
    ESP_ERROR_CHECK(httpd_start(&server, &config));
    const httpd_uri_t routes[] = {
        { .uri = "/", .method = HTTP_GET, .handler = index_handler },
        { .uri = "/api/status", .method = HTTP_GET, .handler = status_handler },
        { .uri = "/api/scan/ap", .method = HTTP_POST, .handler = command_handler, .user_ctx = "SCANAP" },
        { .uri = "/api/scan/sta", .method = HTTP_POST, .handler = command_handler, .user_ctx = "SCANSTA" },
        { .uri = "/api/stop", .method = HTTP_POST, .handler = command_handler, .user_ctx = "STOP" },
    };
    for (size_t i = 0; i < sizeof(routes) / sizeof(routes[0]); ++i)
        ESP_ERROR_CHECK(httpd_register_uri_handler(server, &routes[i]));
    ESP_LOGI(TAG, "HTTP server listening on port 80; STUB_MODE=%d", STUB_MODE);
#if STUB_MODE
    if (xTaskCreate(http_selftest, "http_selftest", 6144, NULL, 3, NULL) != pdPASS) abort();
#endif
}
