#include "upload_queue.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include <string.h>

static const char *TAG = "upload_queue";

// Optimized in-memory entry (25 bytes vs 49 bytes original)
// Stores ~6.8 hours of data at 30s intervals with 20KB buffer
typedef struct __attribute__((packed)) {
    int64_t timestamp;          // 8 bytes - Unix timestamp (ms)
    // Gateway stats (8 bytes)
    uint8_t gw_total;           // Max 30 pings per 30s period
    uint8_t gw_success;
    uint16_t gw_min_ms;
    uint16_t gw_max_ms;
    uint16_t gw_avg_ms;
    // Internet stats (8 bytes)
    uint8_t inet_total;
    uint8_t inet_success;
    uint16_t inet_min_ms;
    uint16_t inet_max_ms;
    uint16_t inet_avg_ms;
    // Metadata (1 byte)
    uint8_t retry_count;
} mem_entry_t;

// Static buffer - 20KB allows ~819 entries (~6.8 hours at 30s intervals)
#define MEM_QUEUE_SIZE 800
static mem_entry_t s_buffer[MEM_QUEUE_SIZE];

static struct {
    uint32_t head;          // Index of oldest entry
    uint32_t tail;          // Index for next write
    uint32_t count;         // Number of entries
    SemaphoreHandle_t mutex;
    bool initialized;
} s_queue;

esp_err_t upload_queue_init(void)
{
    if (s_queue.initialized) {
        return ESP_ERR_INVALID_STATE;
    }

    s_queue.mutex = xSemaphoreCreateMutex();
    if (!s_queue.mutex) {
        ESP_LOGE(TAG, "Failed to create mutex");
        return ESP_ERR_NO_MEM;
    }

    // Initialize empty queue
    s_queue.head = 0;
    s_queue.tail = 0;
    s_queue.count = 0;
    s_queue.initialized = true;

    ESP_LOGI(TAG, "In-memory upload queue initialized (capacity: %d entries, %lu bytes)",
             MEM_QUEUE_SIZE, (unsigned long)(MEM_QUEUE_SIZE * sizeof(mem_entry_t)));

    return ESP_OK;
}

void upload_queue_deinit(void)
{
    if (!s_queue.initialized) return;

    if (s_queue.mutex) {
        vSemaphoreDelete(s_queue.mutex);
        s_queue.mutex = NULL;
    }

    s_queue.initialized = false;
}

esp_err_t upload_queue_push(const period_stats_t *stats)
{
    if (!s_queue.initialized || !stats) return ESP_ERR_INVALID_STATE;

    if (xSemaphoreTake(s_queue.mutex, portMAX_DELAY) != pdTRUE) {
        return ESP_ERR_TIMEOUT;
    }

    // If queue is full, drop oldest entry
    if (s_queue.count >= MEM_QUEUE_SIZE) {
        ESP_LOGW(TAG, "Queue full, dropping oldest entry");
        s_queue.head = (s_queue.head + 1) % MEM_QUEUE_SIZE;
        s_queue.count--;
    }

    // Pack stats into optimized entry
    mem_entry_t *entry = &s_buffer[s_queue.tail];
    entry->timestamp = stats->timestamp;

    // Gateway - clamp to uint8/uint16 ranges
    entry->gw_total = (stats->gateway.total_pings > 255) ? 255 : stats->gateway.total_pings;
    entry->gw_success = (stats->gateway.successful_pings > 255) ? 255 : stats->gateway.successful_pings;
    entry->gw_min_ms = (stats->gateway.min_latency_ms > 65535) ? 65535 : stats->gateway.min_latency_ms;
    entry->gw_max_ms = (stats->gateway.max_latency_ms > 65535) ? 65535 : stats->gateway.max_latency_ms;
    entry->gw_avg_ms = (stats->gateway.avg_latency_ms > 65535) ? 65535 : stats->gateway.avg_latency_ms;

    // Internet
    entry->inet_total = (stats->internet.total_pings > 255) ? 255 : stats->internet.total_pings;
    entry->inet_success = (stats->internet.successful_pings > 255) ? 255 : stats->internet.successful_pings;
    entry->inet_min_ms = (stats->internet.min_latency_ms > 65535) ? 65535 : stats->internet.min_latency_ms;
    entry->inet_max_ms = (stats->internet.max_latency_ms > 65535) ? 65535 : stats->internet.max_latency_ms;
    entry->inet_avg_ms = (stats->internet.avg_latency_ms > 65535) ? 65535 : stats->internet.avg_latency_ms;

    entry->retry_count = 0;

    s_queue.tail = (s_queue.tail + 1) % MEM_QUEUE_SIZE;
    s_queue.count++;

    ESP_LOGD(TAG, "Pushed entry, queue count: %lu", (unsigned long)s_queue.count);

    xSemaphoreGive(s_queue.mutex);
    return ESP_OK;
}

esp_err_t upload_queue_peek(queue_entry_t *out)
{
    if (!s_queue.initialized || !out) return ESP_ERR_INVALID_STATE;

    if (xSemaphoreTake(s_queue.mutex, portMAX_DELAY) != pdTRUE) {
        return ESP_ERR_TIMEOUT;
    }

    if (s_queue.count == 0) {
        xSemaphoreGive(s_queue.mutex);
        return ESP_ERR_NOT_FOUND;
    }

    // Unpack from optimized entry
    mem_entry_t *entry = &s_buffer[s_queue.head];

    out->stats.timestamp = entry->timestamp;
    out->stats.gateway.total_pings = entry->gw_total;
    out->stats.gateway.successful_pings = entry->gw_success;
    out->stats.gateway.min_latency_ms = entry->gw_min_ms;
    out->stats.gateway.max_latency_ms = entry->gw_max_ms;
    out->stats.gateway.avg_latency_ms = entry->gw_avg_ms;
    out->stats.internet.total_pings = entry->inet_total;
    out->stats.internet.successful_pings = entry->inet_success;
    out->stats.internet.min_latency_ms = entry->inet_min_ms;
    out->stats.internet.max_latency_ms = entry->inet_max_ms;
    out->stats.internet.avg_latency_ms = entry->inet_avg_ms;
    out->retry_count = entry->retry_count;

    xSemaphoreGive(s_queue.mutex);
    return ESP_OK;
}

esp_err_t upload_queue_pop(void)
{
    if (!s_queue.initialized) return ESP_ERR_INVALID_STATE;

    if (xSemaphoreTake(s_queue.mutex, portMAX_DELAY) != pdTRUE) {
        return ESP_ERR_TIMEOUT;
    }

    if (s_queue.count == 0) {
        xSemaphoreGive(s_queue.mutex);
        return ESP_ERR_NOT_FOUND;
    }

    // Just advance the head pointer
    s_queue.head = (s_queue.head + 1) % MEM_QUEUE_SIZE;
    s_queue.count--;

    ESP_LOGD(TAG, "Popped entry, queue count: %lu", (unsigned long)s_queue.count);

    xSemaphoreGive(s_queue.mutex);
    return ESP_OK;
}

esp_err_t upload_queue_mark_retry(void)
{
    if (!s_queue.initialized) return ESP_ERR_INVALID_STATE;

    if (xSemaphoreTake(s_queue.mutex, portMAX_DELAY) != pdTRUE) {
        return ESP_ERR_TIMEOUT;
    }

    if (s_queue.count == 0) {
        xSemaphoreGive(s_queue.mutex);
        return ESP_ERR_NOT_FOUND;
    }

    s_buffer[s_queue.head].retry_count++;

    xSemaphoreGive(s_queue.mutex);
    return ESP_OK;
}

size_t upload_queue_count(void)
{
    if (!s_queue.initialized) return 0;

    size_t count;
    if (xSemaphoreTake(s_queue.mutex, portMAX_DELAY) == pdTRUE) {
        count = s_queue.count;
        xSemaphoreGive(s_queue.mutex);
    } else {
        count = 0;
    }
    return count;
}

size_t upload_queue_adjust_timestamps(int64_t boot_time_ms)
{
    if (!s_queue.initialized) return 0;

    if (xSemaphoreTake(s_queue.mutex, portMAX_DELAY) != pdTRUE) {
        return 0;
    }

    size_t adjusted = 0;

    // Iterate through all entries in the ring buffer
    uint32_t idx = s_queue.head;
    for (uint32_t i = 0; i < s_queue.count; i++) {
        mem_entry_t *entry = &s_buffer[idx];

        // Only adjust if timestamp looks like uptime (< 1 year in ms)
        // Real Unix timestamps would be > 1.7 trillion (year 2024+)
        if (entry->timestamp < 31536000000LL) {  // < 1 year in ms
            entry->timestamp = boot_time_ms + entry->timestamp;
            adjusted++;
        }

        idx = (idx + 1) % MEM_QUEUE_SIZE;
    }

    ESP_LOGI(TAG, "Adjusted %lu timestamps with boot_time=%lld",
             (unsigned long)adjusted, boot_time_ms);

    xSemaphoreGive(s_queue.mutex);
    return adjusted;
}
