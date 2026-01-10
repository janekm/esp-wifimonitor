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

#define PING_HISTORY_SIZE 20

// Per-target ping data
typedef struct {
    esp_ping_handle_t handle;
    ping_stats_t stats;
    SemaphoreHandle_t mutex;
    uint8_t history[PING_HISTORY_SIZE];
    int history_index;
    int history_count;
    uint32_t latency_sum;
    ping_target_t target_id;
} ping_instance_t;

static struct {
    ping_instance_t targets[PING_TARGET_COUNT];
    char gateway_ip_str[16];
    bool initialized;
} s_ping;

static const char* TARGET_NAMES[] = {"gateway", "internet"};

static void ping_on_success(esp_ping_handle_t hdl, void *args)
{
    ping_instance_t *inst = (ping_instance_t *)args;
    uint32_t elapsed_time;
    esp_ping_get_profile(hdl, ESP_PING_PROF_TIMEGAP, &elapsed_time, sizeof(elapsed_time));

    if (xSemaphoreTake(inst->mutex, pdMS_TO_TICKS(500)) == pdTRUE) {
        inst->stats.sent++;
        inst->stats.received++;
        inst->stats.last_time_ms = elapsed_time;
        inst->stats.last_success = true;

        // Update rolling average
        if (inst->stats.avg_time_ms == 0) {
            inst->stats.avg_time_ms = elapsed_time;
        } else {
            inst->stats.avg_time_ms = (inst->stats.avg_time_ms * 7 + elapsed_time) / 8;
        }

        // Update history
        inst->history[inst->history_index] = 1;
        inst->history_index = (inst->history_index + 1) % PING_HISTORY_SIZE;
        if (inst->history_count < PING_HISTORY_SIZE) {
            inst->history_count++;
        }

        xSemaphoreGive(inst->mutex);
    }

    // Record for stats aggregation
    stats_aggregator_record_ping(inst->target_id, true, elapsed_time);
}

static void ping_on_timeout(esp_ping_handle_t hdl, void *args)
{
    ping_instance_t *inst = (ping_instance_t *)args;

    if (xSemaphoreTake(inst->mutex, pdMS_TO_TICKS(500)) == pdTRUE) {
        inst->stats.last_success = false;
        inst->stats.sent++;

        // Update history
        inst->history[inst->history_index] = 0;
        inst->history_index = (inst->history_index + 1) % PING_HISTORY_SIZE;
        if (inst->history_count < PING_HISTORY_SIZE) {
            inst->history_count++;
        }

        xSemaphoreGive(inst->mutex);
    }

    // Record for stats aggregation
    stats_aggregator_record_ping(inst->target_id, false, 0);
}

static void ping_on_end(esp_ping_handle_t hdl, void *args)
{
    ping_instance_t *inst = (ping_instance_t *)args;
    uint32_t transmitted, received;
    esp_ping_get_profile(hdl, ESP_PING_PROF_REQUEST, &transmitted, sizeof(transmitted));
    esp_ping_get_profile(hdl, ESP_PING_PROF_REPLY, &received, sizeof(received));

    if (xSemaphoreTake(inst->mutex, pdMS_TO_TICKS(500)) == pdTRUE) {
        inst->stats.sent = transmitted;
        xSemaphoreGive(inst->mutex);
    }

    ESP_LOGI(TAG, "[%s] Ping session end: %lu transmitted, %lu received",
             TARGET_NAMES[inst->target_id],
             (unsigned long)transmitted, (unsigned long)received);
}

static esp_err_t init_ping_target(ping_instance_t *inst, const char *ip_str, ping_target_t target_id)
{
    memset(inst, 0, sizeof(ping_instance_t));
    inst->target_id = target_id;

    inst->mutex = xSemaphoreCreateMutex();
    if (!inst->mutex) {
        ESP_LOGE(TAG, "Failed to create mutex for %s", TARGET_NAMES[target_id]);
        return ESP_ERR_NO_MEM;
    }

    // Resolve IP address
    ip_addr_t target_addr;
    memset(&target_addr, 0, sizeof(target_addr));

    struct addrinfo hint = { .ai_family = AF_INET };
    struct addrinfo *res = NULL;

    if (getaddrinfo(ip_str, NULL, &hint, &res) != 0 || res == NULL) {
        ESP_LOGE(TAG, "Failed to resolve %s", ip_str);
        vSemaphoreDelete(inst->mutex);
        return ESP_FAIL;
    }

    struct in_addr addr4 = ((struct sockaddr_in *)(res->ai_addr))->sin_addr;
    inet_addr_to_ip4addr(ip_2_ip4(&target_addr), &addr4);
    IP_SET_TYPE_VAL(target_addr, IPADDR_TYPE_V4);
    freeaddrinfo(res);

    ESP_LOGI(TAG, "Initializing ping to %s (%s)", TARGET_NAMES[target_id], ip_str);

    // Configure ping session
    esp_ping_config_t ping_config = ESP_PING_DEFAULT_CONFIG();
    ping_config.target_addr = target_addr;
    ping_config.count = 0;  // Infinite pings
    ping_config.interval_ms = 1000;
    ping_config.timeout_ms = 1000;
    ping_config.task_stack_size = 4096 + 1024;
    ping_config.task_prio = 2;
    ping_config.interface = 0;

    esp_ping_callbacks_t cbs = {
        .on_ping_success = ping_on_success,
        .on_ping_timeout = ping_on_timeout,
        .on_ping_end = ping_on_end,
        .cb_args = inst
    };

    esp_err_t ret = esp_ping_new_session(&ping_config, &cbs, &inst->handle);
    if (ret != ESP_OK) {
        ESP_LOGE(TAG, "Failed to create ping session for %s: %s",
                 TARGET_NAMES[target_id], esp_err_to_name(ret));
        vSemaphoreDelete(inst->mutex);
        return ret;
    }

    ret = esp_ping_start(inst->handle);
    if (ret != ESP_OK) {
        ESP_LOGE(TAG, "Failed to start ping for %s: %s",
                 TARGET_NAMES[target_id], esp_err_to_name(ret));
        esp_ping_delete_session(inst->handle);
        vSemaphoreDelete(inst->mutex);
        return ret;
    }

    ESP_LOGI(TAG, "Ping started for %s -> %s", TARGET_NAMES[target_id], ip_str);
    return ESP_OK;
}

esp_err_t ping_init_dual(const char *internet_ip)
{
    if (s_ping.initialized) {
        ESP_LOGW(TAG, "Already initialized");
        return ESP_ERR_INVALID_STATE;
    }

    // Get gateway IP from default station interface
    esp_netif_t *netif = esp_netif_get_handle_from_ifkey("WIFI_STA_DEF");
    if (!netif) {
        ESP_LOGE(TAG, "Failed to get WiFi STA interface");
        return ESP_FAIL;
    }

    esp_netif_ip_info_t ip_info;
    esp_err_t err = esp_netif_get_ip_info(netif, &ip_info);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "Failed to get IP info: %s", esp_err_to_name(err));
        return err;
    }

    // Convert gateway IP to string
    snprintf(s_ping.gateway_ip_str, sizeof(s_ping.gateway_ip_str),
             IPSTR, IP2STR(&ip_info.gw));
    ESP_LOGI(TAG, "Gateway IP: %s", s_ping.gateway_ip_str);

    // Initialize gateway ping
    err = init_ping_target(&s_ping.targets[PING_TARGET_GATEWAY],
                           s_ping.gateway_ip_str, PING_TARGET_GATEWAY);
    if (err != ESP_OK) {
        return err;
    }

    // Stagger the ping starts by 500ms so they don't fire simultaneously
    vTaskDelay(pdMS_TO_TICKS(500));

    // Initialize internet ping
    err = init_ping_target(&s_ping.targets[PING_TARGET_INTERNET],
                           internet_ip, PING_TARGET_INTERNET);
    if (err != ESP_OK) {
        // Cleanup gateway ping
        esp_ping_stop(s_ping.targets[PING_TARGET_GATEWAY].handle);
        esp_ping_delete_session(s_ping.targets[PING_TARGET_GATEWAY].handle);
        vSemaphoreDelete(s_ping.targets[PING_TARGET_GATEWAY].mutex);
        return err;
    }

    s_ping.initialized = true;
    return ESP_OK;
}

void ping_deinit(void)
{
    if (!s_ping.initialized) return;

    for (int i = 0; i < PING_TARGET_COUNT; i++) {
        ping_instance_t *inst = &s_ping.targets[i];
        if (inst->handle) {
            esp_ping_stop(inst->handle);
            esp_ping_delete_session(inst->handle);
            inst->handle = NULL;
        }
        if (inst->mutex) {
            vSemaphoreDelete(inst->mutex);
            inst->mutex = NULL;
        }
    }

    s_ping.initialized = false;
}

void ping_get_stats(ping_target_t target, ping_stats_t *stats)
{
    if (target >= PING_TARGET_COUNT) return;

    ping_instance_t *inst = &s_ping.targets[target];
    if (xSemaphoreTake(inst->mutex, pdMS_TO_TICKS(100)) == pdTRUE) {
        *stats = inst->stats;
        xSemaphoreGive(inst->mutex);
    }
}

uint8_t ping_get_success_ratio_u8(ping_target_t target)
{
    if (target >= PING_TARGET_COUNT) return 0;

    uint8_t ratio = 0;
    ping_instance_t *inst = &s_ping.targets[target];

    if (xSemaphoreTake(inst->mutex, pdMS_TO_TICKS(100)) == pdTRUE) {
        if (inst->history_count > 0) {
            int successes = 0;
            for (int i = 0; i < inst->history_count; i++) {
                successes += inst->history[i];
            }
            ratio = (uint8_t)((successes * 255) / inst->history_count);
        }
        xSemaphoreGive(inst->mutex);
    }

    return ratio;
}

uint8_t ping_get_latency_u8(ping_target_t target)
{
    if (target >= PING_TARGET_COUNT) return 0;

    uint8_t latency = 0;
    ping_instance_t *inst = &s_ping.targets[target];

    if (xSemaphoreTake(inst->mutex, pdMS_TO_TICKS(100)) == pdTRUE) {
        // Return 0 if last ping failed (no data to show)
        if (inst->stats.last_success) {
            uint32_t ms = inst->stats.last_time_ms;  // Use last actual latency, not average
            // Scale 0-100ms to 255-1 (0 reserved for "no data")
            if (ms > 100) ms = 100;
            // Invert: 0ms -> 255, 100ms -> 1
            latency = 255 - (uint8_t)((ms * 254) / 100);
            if (latency == 0) latency = 1;  // Ensure non-zero for valid data
        }
        // else latency stays 0 (no data / timeout)
        xSemaphoreGive(inst->mutex);
    }

    return latency;
}

const char* ping_get_gateway_ip(void)
{
    return s_ping.gateway_ip_str;
}

const char* ping_get_target_name(ping_target_t target)
{
    if (target >= PING_TARGET_COUNT) return "unknown";
    return TARGET_NAMES[target];
}
