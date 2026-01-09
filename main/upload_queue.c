#include "upload_queue.h"
#include "nvs_flash.h"
#include "nvs.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include <string.h>
#include <stdio.h>

static const char *TAG = "upload_queue";

#define NVS_NAMESPACE "upload_q"
#define KEY_HEAD "head"
#define KEY_TAIL "tail"
#define KEY_COUNT "count"

// NVS entry format (packed for efficiency)
typedef struct __attribute__((packed)) {
    int64_t timestamp;
    uint32_t total_pings;
    uint32_t successful_pings;
    uint32_t min_latency_ms;
    uint32_t max_latency_ms;
    uint32_t avg_latency_ms;
    uint8_t retry_count;
} nvs_entry_t;

static struct {
    uint32_t head;          // Index of oldest entry
    uint32_t tail;          // Index for next write
    uint32_t count;         // Number of entries
    SemaphoreHandle_t mutex;
    bool initialized;
} s_queue;

static void make_entry_key(uint32_t index, char *key, size_t key_size)
{
    snprintf(key, key_size, "e_%05lu", (unsigned long)(index % UPLOAD_QUEUE_MAX_ENTRIES));
}

static esp_err_t load_queue_state(void)
{
    nvs_handle_t handle;
    esp_err_t err = nvs_open(NVS_NAMESPACE, NVS_READONLY, &handle);
    if (err == ESP_ERR_NVS_NOT_FOUND) {
        // First time - initialize empty queue
        s_queue.head = 0;
        s_queue.tail = 0;
        s_queue.count = 0;
        return ESP_OK;
    }
    if (err != ESP_OK) return err;

    nvs_get_u32(handle, KEY_HEAD, &s_queue.head);
    nvs_get_u32(handle, KEY_TAIL, &s_queue.tail);
    nvs_get_u32(handle, KEY_COUNT, &s_queue.count);

    nvs_close(handle);

    ESP_LOGI(TAG, "Loaded queue state: head=%lu, tail=%lu, count=%lu",
             (unsigned long)s_queue.head, (unsigned long)s_queue.tail,
             (unsigned long)s_queue.count);

    return ESP_OK;
}

static esp_err_t save_queue_state(void)
{
    nvs_handle_t handle;
    esp_err_t err = nvs_open(NVS_NAMESPACE, NVS_READWRITE, &handle);
    if (err != ESP_OK) return err;

    nvs_set_u32(handle, KEY_HEAD, s_queue.head);
    nvs_set_u32(handle, KEY_TAIL, s_queue.tail);
    nvs_set_u32(handle, KEY_COUNT, s_queue.count);
    nvs_commit(handle);

    nvs_close(handle);
    return ESP_OK;
}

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

    esp_err_t err = load_queue_state();
    if (err != ESP_OK) {
        vSemaphoreDelete(s_queue.mutex);
        return err;
    }

    s_queue.initialized = true;
    ESP_LOGI(TAG, "Upload queue initialized with %lu entries", (unsigned long)s_queue.count);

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
    if (s_queue.count >= UPLOAD_QUEUE_MAX_ENTRIES) {
        ESP_LOGW(TAG, "Queue full, dropping oldest entry");
        s_queue.head = (s_queue.head + 1) % UPLOAD_QUEUE_MAX_ENTRIES;
        s_queue.count--;
    }

    // Prepare NVS entry
    nvs_entry_t entry = {
        .timestamp = stats->timestamp,
        .total_pings = stats->total_pings,
        .successful_pings = stats->successful_pings,
        .min_latency_ms = stats->min_latency_ms,
        .max_latency_ms = stats->max_latency_ms,
        .avg_latency_ms = stats->avg_latency_ms,
        .retry_count = 0
    };

    // Write to NVS
    char key[16];
    make_entry_key(s_queue.tail, key, sizeof(key));

    nvs_handle_t handle;
    esp_err_t err = nvs_open(NVS_NAMESPACE, NVS_READWRITE, &handle);
    if (err != ESP_OK) {
        xSemaphoreGive(s_queue.mutex);
        return err;
    }

    err = nvs_set_blob(handle, key, &entry, sizeof(entry));
    if (err == ESP_OK) {
        s_queue.tail = (s_queue.tail + 1) % UPLOAD_QUEUE_MAX_ENTRIES;
        s_queue.count++;
        save_queue_state();
        nvs_commit(handle);
    }

    nvs_close(handle);

    ESP_LOGD(TAG, "Pushed entry, queue count: %lu", (unsigned long)s_queue.count);

    xSemaphoreGive(s_queue.mutex);
    return err;
}

esp_err_t upload_queue_peek(queue_entry_t *entry)
{
    if (!s_queue.initialized || !entry) return ESP_ERR_INVALID_STATE;

    if (xSemaphoreTake(s_queue.mutex, portMAX_DELAY) != pdTRUE) {
        return ESP_ERR_TIMEOUT;
    }

    if (s_queue.count == 0) {
        xSemaphoreGive(s_queue.mutex);
        return ESP_ERR_NOT_FOUND;
    }

    char key[16];
    make_entry_key(s_queue.head, key, sizeof(key));

    nvs_handle_t handle;
    esp_err_t err = nvs_open(NVS_NAMESPACE, NVS_READONLY, &handle);
    if (err != ESP_OK) {
        xSemaphoreGive(s_queue.mutex);
        return err;
    }

    nvs_entry_t nvs_entry;
    size_t len = sizeof(nvs_entry);
    err = nvs_get_blob(handle, key, &nvs_entry, &len);
    nvs_close(handle);

    if (err == ESP_OK) {
        entry->stats.timestamp = nvs_entry.timestamp;
        entry->stats.total_pings = nvs_entry.total_pings;
        entry->stats.successful_pings = nvs_entry.successful_pings;
        entry->stats.min_latency_ms = nvs_entry.min_latency_ms;
        entry->stats.max_latency_ms = nvs_entry.max_latency_ms;
        entry->stats.avg_latency_ms = nvs_entry.avg_latency_ms;
        entry->retry_count = nvs_entry.retry_count;
    }

    xSemaphoreGive(s_queue.mutex);
    return err;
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

    // Erase the entry from NVS
    char key[16];
    make_entry_key(s_queue.head, key, sizeof(key));

    nvs_handle_t handle;
    esp_err_t err = nvs_open(NVS_NAMESPACE, NVS_READWRITE, &handle);
    if (err == ESP_OK) {
        nvs_erase_key(handle, key);  // Ignore error if key doesn't exist
        nvs_commit(handle);
        nvs_close(handle);
    }

    // Update queue state
    s_queue.head = (s_queue.head + 1) % UPLOAD_QUEUE_MAX_ENTRIES;
    s_queue.count--;
    save_queue_state();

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

    char key[16];
    make_entry_key(s_queue.head, key, sizeof(key));

    nvs_handle_t handle;
    esp_err_t err = nvs_open(NVS_NAMESPACE, NVS_READWRITE, &handle);
    if (err != ESP_OK) {
        xSemaphoreGive(s_queue.mutex);
        return err;
    }

    nvs_entry_t nvs_entry;
    size_t len = sizeof(nvs_entry);
    err = nvs_get_blob(handle, key, &nvs_entry, &len);
    if (err == ESP_OK) {
        nvs_entry.retry_count++;
        err = nvs_set_blob(handle, key, &nvs_entry, sizeof(nvs_entry));
        if (err == ESP_OK) {
            nvs_commit(handle);
        }
    }

    nvs_close(handle);
    xSemaphoreGive(s_queue.mutex);
    return err;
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
