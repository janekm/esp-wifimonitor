#include "ping.h"
#include "stats_aggregator.h"
#include "esp_log.h"
#include "ping/ping_sock.h"
#include "lwip/inet.h"
#include "lwip/netdb.h"
#include "lwip/ip_addr.h"
#include "esp_netif.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include <string.h>

static const char *TAG = "ping";

// Rolling window for success ratio calculation
#define PING_HISTORY_SIZE 20

static struct {
    esp_ping_handle_t handle;
    ping_stats_t stats;
    SemaphoreHandle_t mutex;
    uint8_t history[PING_HISTORY_SIZE];  // 1 = success, 0 = fail
    int history_index;
    int history_count;
} s_ping;

static void ping_on_success(esp_ping_handle_t hdl, void *args)
{
    uint32_t elapsed_time;
    esp_ping_get_profile(hdl, ESP_PING_PROF_TIMEGAP, &elapsed_time, sizeof(elapsed_time));

    ESP_LOGI(TAG, "Ping OK: %lu ms", (unsigned long)elapsed_time);

    if (xSemaphoreTake(s_ping.mutex, portMAX_DELAY) == pdTRUE) {
        s_ping.stats.received++;
        s_ping.stats.last_time_ms = elapsed_time;
        s_ping.stats.last_success = true;

        // Update rolling average
        if (s_ping.stats.avg_time_ms == 0) {
            s_ping.stats.avg_time_ms = elapsed_time;
        } else {
            s_ping.stats.avg_time_ms = (s_ping.stats.avg_time_ms * 7 + elapsed_time) / 8;
        }

        // Update history
        s_ping.history[s_ping.history_index] = 1;
        s_ping.history_index = (s_ping.history_index + 1) % PING_HISTORY_SIZE;
        if (s_ping.history_count < PING_HISTORY_SIZE) {
            s_ping.history_count++;
        }

        xSemaphoreGive(s_ping.mutex);
    }

    // Record for stats aggregation (30-second periods)
    stats_aggregator_record_ping(true, elapsed_time);
}

static void ping_on_timeout(esp_ping_handle_t hdl, void *args)
{
    ESP_LOGW(TAG, "Ping timeout");

    if (xSemaphoreTake(s_ping.mutex, portMAX_DELAY) == pdTRUE) {
        s_ping.stats.last_success = false;
        s_ping.stats.sent++;  // Count timeout as a sent ping

        // Update history
        s_ping.history[s_ping.history_index] = 0;
        s_ping.history_index = (s_ping.history_index + 1) % PING_HISTORY_SIZE;
        if (s_ping.history_count < PING_HISTORY_SIZE) {
            s_ping.history_count++;
        }

        xSemaphoreGive(s_ping.mutex);
    }

    // Record for stats aggregation (30-second periods)
    stats_aggregator_record_ping(false, 0);
}

static void ping_on_end(esp_ping_handle_t hdl, void *args)
{
    uint32_t transmitted, received;
    esp_ping_get_profile(hdl, ESP_PING_PROF_REQUEST, &transmitted, sizeof(transmitted));
    esp_ping_get_profile(hdl, ESP_PING_PROF_REPLY, &received, sizeof(received));

    if (xSemaphoreTake(s_ping.mutex, portMAX_DELAY) == pdTRUE) {
        s_ping.stats.sent = transmitted;
        xSemaphoreGive(s_ping.mutex);
    }

    ESP_LOGI(TAG, "Ping session end: %lu transmitted, %lu received",
             (unsigned long)transmitted, (unsigned long)received);
}

esp_err_t ping_init(const char *target_ip)
{
    ESP_LOGI(TAG, "Initializing ping to %s", target_ip);

    memset(&s_ping, 0, sizeof(s_ping));
    s_ping.mutex = xSemaphoreCreateMutex();
    if (!s_ping.mutex) {
        ESP_LOGE(TAG, "Failed to create mutex");
        return ESP_ERR_NO_MEM;
    }

    // Convert IP string to address
    ip_addr_t target_addr;
    memset(&target_addr, 0, sizeof(target_addr));

    struct addrinfo hint = { .ai_family = AF_INET };
    struct addrinfo *res = NULL;

    if (getaddrinfo(target_ip, NULL, &hint, &res) != 0 || res == NULL) {
        ESP_LOGE(TAG, "Failed to resolve %s", target_ip);
        vSemaphoreDelete(s_ping.mutex);
        return ESP_FAIL;
    }

    struct in_addr addr4 = ((struct sockaddr_in *)(res->ai_addr))->sin_addr;
    inet_addr_to_ip4addr(ip_2_ip4(&target_addr), &addr4);
    IP_SET_TYPE_VAL(target_addr, IPADDR_TYPE_V4);
    freeaddrinfo(res);

    ESP_LOGI(TAG, "Target IP parsed successfully");

    // Configure ping session
    esp_ping_config_t ping_config = ESP_PING_DEFAULT_CONFIG();
    ping_config.target_addr = target_addr;
    ping_config.count = 0;  // Infinite pings
    ping_config.interval_ms = 1000;  // 1 second interval
    ping_config.timeout_ms = 1000;   // 1 second timeout
    ping_config.task_stack_size = 4096;
    ping_config.interface = 0;  // Use default interface (STA)

    // Set callbacks
    esp_ping_callbacks_t cbs = {
        .on_ping_success = ping_on_success,
        .on_ping_timeout = ping_on_timeout,
        .on_ping_end = ping_on_end,
        .cb_args = NULL
    };

    esp_err_t ret = esp_ping_new_session(&ping_config, &cbs, &s_ping.handle);
    if (ret != ESP_OK) {
        ESP_LOGE(TAG, "Failed to create ping session: %s", esp_err_to_name(ret));
        vSemaphoreDelete(s_ping.mutex);
        return ret;
    }

    ret = esp_ping_start(s_ping.handle);
    if (ret != ESP_OK) {
        ESP_LOGE(TAG, "Failed to start ping: %s", esp_err_to_name(ret));
        esp_ping_delete_session(s_ping.handle);
        vSemaphoreDelete(s_ping.mutex);
        return ret;
    }

    ESP_LOGI(TAG, "Ping started successfully");
    return ESP_OK;
}

void ping_deinit(void)
{
    if (s_ping.handle) {
        esp_ping_stop(s_ping.handle);
        esp_ping_delete_session(s_ping.handle);
        s_ping.handle = NULL;
    }
    if (s_ping.mutex) {
        vSemaphoreDelete(s_ping.mutex);
        s_ping.mutex = NULL;
    }
}

void ping_get_stats(ping_stats_t *stats)
{
    if (xSemaphoreTake(s_ping.mutex, portMAX_DELAY) == pdTRUE) {
        *stats = s_ping.stats;
        xSemaphoreGive(s_ping.mutex);
    }
}

uint8_t ping_get_success_ratio_u8(void)
{
    uint8_t ratio = 0;

    if (xSemaphoreTake(s_ping.mutex, portMAX_DELAY) == pdTRUE) {
        if (s_ping.history_count > 0) {
            int successes = 0;
            for (int i = 0; i < s_ping.history_count; i++) {
                successes += s_ping.history[i];
            }
            ratio = (uint8_t)((successes * 255) / s_ping.history_count);
        }
        xSemaphoreGive(s_ping.mutex);
    }

    return ratio;
}

uint8_t ping_get_latency_u8(void)
{
    uint8_t latency = 0;

    if (xSemaphoreTake(s_ping.mutex, portMAX_DELAY) == pdTRUE) {
        // Map 0-500ms to 0-255 (inverted so low latency = high value)
        uint32_t ms = s_ping.stats.avg_time_ms;
        if (ms > 500) ms = 500;

        // Invert: 0ms -> 255, 500ms -> 0
        latency = 255 - (uint8_t)((ms * 255) / 500);
        xSemaphoreGive(s_ping.mutex);
    }

    return latency;
}
