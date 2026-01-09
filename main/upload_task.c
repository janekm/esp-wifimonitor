#include "upload_task.h"
#include "upload_queue.h"
#include "http_upload.h"
#include "config.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include <string.h>

static const char *TAG = "upload_task";

// Retry configuration
#define MAX_RETRIES 5
#define INITIAL_BACKOFF_MS 5000      // 5 seconds
#define MAX_BACKOFF_MS 300000        // 5 minutes
#define BACKOFF_MULTIPLIER 2

// Task configuration
#define UPLOAD_TASK_STACK_SIZE 8192
#define UPLOAD_TASK_PRIORITY 4
#define UPLOAD_CHECK_INTERVAL_MS 5000
#define WIFI_CHECK_INTERVAL_MS 1000

static TaskHandle_t s_upload_task = NULL;
static volatile bool s_wifi_connected = false;
static volatile bool s_task_running = false;

static uint32_t calculate_backoff_ms(uint8_t retry_count)
{
    uint32_t backoff = INITIAL_BACKOFF_MS;
    for (int i = 0; i < retry_count && i < MAX_RETRIES; i++) {
        backoff *= BACKOFF_MULTIPLIER;
        if (backoff > MAX_BACKOFF_MS) {
            backoff = MAX_BACKOFF_MS;
            break;
        }
    }
    return backoff;
}

static void upload_task_func(void *arg)
{
    ESP_LOGI(TAG, "Upload task started");

    TickType_t last_attempt = 0;
    uint32_t current_backoff = 0;

    while (s_task_running) {
        // Wait for WiFi connection
        while (s_task_running && !s_wifi_connected) {
            vTaskDelay(pdMS_TO_TICKS(WIFI_CHECK_INTERVAL_MS));
        }

        if (!s_task_running) break;

        // Check if we should attempt upload (respect backoff)
        TickType_t now = xTaskGetTickCount();
        if (current_backoff > 0) {
            TickType_t elapsed = (now - last_attempt) * portTICK_PERIOD_MS;
            if (elapsed < current_backoff) {
                vTaskDelay(pdMS_TO_TICKS(1000));
                continue;
            }
        }

        // Check queue
        queue_entry_t entry;
        if (upload_queue_peek(&entry) != ESP_OK) {
            // Queue empty, wait before checking again
            vTaskDelay(pdMS_TO_TICKS(UPLOAD_CHECK_INTERVAL_MS));
            continue;
        }

        // Check if entry has exceeded max retries
        if (entry.retry_count >= MAX_RETRIES) {
            ESP_LOGW(TAG, "Entry exceeded max retries, dropping");
            upload_queue_pop();
            current_backoff = 0;
            continue;
        }

        size_t queue_depth = upload_queue_count();
        ESP_LOGI(TAG, "Uploading stats (retry %d), queue depth: %d",
                 entry.retry_count, (int)queue_depth);

        // Attempt upload
        upload_result_t result = http_upload_stats(&entry.stats);
        last_attempt = xTaskGetTickCount();

        switch (result) {
            case UPLOAD_OK:
                ESP_LOGI(TAG, "Upload successful");
                upload_queue_pop();
                current_backoff = 0;
                // Immediately try next entry if available
                break;

            case UPLOAD_ERR_AUTH:
                ESP_LOGE(TAG, "Authentication failed - check API key configuration");
                // Don't retry auth errors frequently
                current_backoff = 60000;  // 1 minute
                upload_queue_mark_retry();
                break;

            case UPLOAD_ERR_NO_CONFIG:
                ESP_LOGE(TAG, "Backend not configured - waiting for configuration");
                current_backoff = 60000;  // 1 minute
                break;

            case UPLOAD_ERR_SERVER:
            case UPLOAD_ERR_NETWORK:
            case UPLOAD_ERR_TIMEOUT:
                upload_queue_mark_retry();
                current_backoff = calculate_backoff_ms(entry.retry_count + 1);
                ESP_LOGW(TAG, "Upload failed (%s), backoff %lu ms",
                         http_upload_result_str(result),
                         (unsigned long)current_backoff);
                break;

            case UPLOAD_ERR_CLIENT:
                ESP_LOGE(TAG, "Client error - dropping entry");
                upload_queue_pop();  // Don't retry client errors
                current_backoff = 0;
                break;

            default:
                upload_queue_mark_retry();
                current_backoff = calculate_backoff_ms(entry.retry_count + 1);
                ESP_LOGW(TAG, "Unknown error, backoff %lu ms",
                         (unsigned long)current_backoff);
                break;
        }

        // Small delay to prevent tight loop
        vTaskDelay(pdMS_TO_TICKS(100));
    }

    ESP_LOGI(TAG, "Upload task stopped");
    s_upload_task = NULL;
    vTaskDelete(NULL);
}

esp_err_t upload_task_start(void)
{
    if (s_upload_task != NULL) {
        ESP_LOGW(TAG, "Upload task already running");
        return ESP_ERR_INVALID_STATE;
    }

    s_task_running = true;

    BaseType_t ret = xTaskCreate(
        upload_task_func,
        "upload_task",
        UPLOAD_TASK_STACK_SIZE,
        NULL,
        UPLOAD_TASK_PRIORITY,
        &s_upload_task
    );

    if (ret != pdPASS) {
        ESP_LOGE(TAG, "Failed to create upload task");
        s_task_running = false;
        return ESP_FAIL;
    }

    ESP_LOGI(TAG, "Upload task created");
    return ESP_OK;
}

void upload_task_stop(void)
{
    if (!s_task_running) return;

    s_task_running = false;

    // Wait for task to exit (with timeout)
    for (int i = 0; i < 50 && s_upload_task != NULL; i++) {
        vTaskDelay(pdMS_TO_TICKS(100));
    }

    if (s_upload_task != NULL) {
        ESP_LOGW(TAG, "Upload task did not exit gracefully");
    }
}

void upload_task_set_wifi_connected(bool connected)
{
    s_wifi_connected = connected;
    ESP_LOGI(TAG, "WiFi %s", connected ? "connected" : "disconnected");
}
