#include "stats_aggregator.h"
#include "esp_timer.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "freertos/queue.h"
#include <string.h>
#include <time.h>
#include <sys/time.h>

static const char *TAG = "stats_agg";

#define PERIOD_DURATION_MS (30 * 1000)  // 30 seconds
#define CALLBACK_TASK_STACK_SIZE 4096
#define CALLBACK_TASK_PRIORITY 3

static struct {
    period_stats_t current;
    uint32_t latency_sum;           // Running sum for average calculation
    SemaphoreHandle_t mutex;
    esp_timer_handle_t timer;
    period_complete_cb_t callback;
    QueueHandle_t callback_queue;   // Queue to defer callback to task
    TaskHandle_t callback_task;
    bool initialized;
} s_agg;

static int64_t get_current_time_ms(void)
{
    struct timeval tv;
    gettimeofday(&tv, NULL);
    return (int64_t)tv.tv_sec * 1000 + tv.tv_usec / 1000;
}

static void reset_current_period(void)
{
    memset(&s_agg.current, 0, sizeof(period_stats_t));
    s_agg.current.timestamp = get_current_time_ms();
    s_agg.current.min_latency_ms = UINT32_MAX;
    s_agg.latency_sum = 0;
}

// Task that processes callbacks (runs NVS operations in safe context)
static void callback_task_func(void *arg)
{
    period_stats_t stats;

    while (1) {
        if (xQueueReceive(s_agg.callback_queue, &stats, portMAX_DELAY) == pdTRUE) {
            if (s_agg.callback) {
                ESP_LOGI(TAG, "Processing period: %lu/%lu pings, avg %lu ms",
                         (unsigned long)stats.successful_pings,
                         (unsigned long)stats.total_pings,
                         (unsigned long)stats.avg_latency_ms);
                s_agg.callback(&stats);
            }
        }
    }
}

static void period_timer_callback(void *arg)
{
    if (xSemaphoreTake(s_agg.mutex, pdMS_TO_TICKS(100)) != pdTRUE) {
        ESP_LOGW(TAG, "Could not acquire mutex for period callback");
        return;
    }

    // Finalize average latency
    if (s_agg.current.successful_pings > 0) {
        s_agg.current.avg_latency_ms = s_agg.latency_sum / s_agg.current.successful_pings;
    } else {
        s_agg.current.min_latency_ms = 0;  // Reset from UINT32_MAX
    }

    // Queue stats for callback task if we have data
    if (s_agg.current.total_pings > 0 && s_agg.callback_queue) {
        // Send copy to queue (non-blocking, drop if queue full)
        if (xQueueSend(s_agg.callback_queue, &s_agg.current, 0) != pdTRUE) {
            ESP_LOGW(TAG, "Callback queue full, dropping period stats");
        }
    }

    // Reset for next period
    reset_current_period();

    xSemaphoreGive(s_agg.mutex);
}

esp_err_t stats_aggregator_init(period_complete_cb_t callback)
{
    if (s_agg.initialized) {
        ESP_LOGW(TAG, "Already initialized");
        return ESP_ERR_INVALID_STATE;
    }

    s_agg.callback = callback;

    // Create mutex
    s_agg.mutex = xSemaphoreCreateMutex();
    if (!s_agg.mutex) {
        ESP_LOGE(TAG, "Failed to create mutex");
        return ESP_ERR_NO_MEM;
    }

    // Create callback queue (holds up to 5 periods worth of stats)
    s_agg.callback_queue = xQueueCreate(5, sizeof(period_stats_t));
    if (!s_agg.callback_queue) {
        ESP_LOGE(TAG, "Failed to create callback queue");
        vSemaphoreDelete(s_agg.mutex);
        return ESP_ERR_NO_MEM;
    }

    // Create callback task to handle NVS operations safely
    BaseType_t ret = xTaskCreate(
        callback_task_func,
        "stats_cb",
        CALLBACK_TASK_STACK_SIZE,
        NULL,
        CALLBACK_TASK_PRIORITY,
        &s_agg.callback_task
    );
    if (ret != pdPASS) {
        ESP_LOGE(TAG, "Failed to create callback task");
        vQueueDelete(s_agg.callback_queue);
        vSemaphoreDelete(s_agg.mutex);
        return ESP_ERR_NO_MEM;
    }

    // Initialize current period
    reset_current_period();

    // Create periodic timer
    esp_timer_create_args_t timer_args = {
        .callback = period_timer_callback,
        .arg = NULL,
        .dispatch_method = ESP_TIMER_TASK,
        .name = "stats_period"
    };

    esp_err_t err = esp_timer_create(&timer_args, &s_agg.timer);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "Failed to create timer: %s", esp_err_to_name(err));
        vTaskDelete(s_agg.callback_task);
        vQueueDelete(s_agg.callback_queue);
        vSemaphoreDelete(s_agg.mutex);
        return err;
    }

    // Start periodic timer
    err = esp_timer_start_periodic(s_agg.timer, PERIOD_DURATION_MS * 1000);  // Convert to microseconds
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "Failed to start timer: %s", esp_err_to_name(err));
        esp_timer_delete(s_agg.timer);
        vTaskDelete(s_agg.callback_task);
        vQueueDelete(s_agg.callback_queue);
        vSemaphoreDelete(s_agg.mutex);
        return err;
    }

    s_agg.initialized = true;
    ESP_LOGI(TAG, "Stats aggregator initialized (period: %d ms)", PERIOD_DURATION_MS);

    return ESP_OK;
}

void stats_aggregator_deinit(void)
{
    if (!s_agg.initialized) return;

    if (s_agg.timer) {
        esp_timer_stop(s_agg.timer);
        esp_timer_delete(s_agg.timer);
        s_agg.timer = NULL;
    }

    if (s_agg.callback_task) {
        vTaskDelete(s_agg.callback_task);
        s_agg.callback_task = NULL;
    }

    if (s_agg.callback_queue) {
        vQueueDelete(s_agg.callback_queue);
        s_agg.callback_queue = NULL;
    }

    if (s_agg.mutex) {
        vSemaphoreDelete(s_agg.mutex);
        s_agg.mutex = NULL;
    }

    s_agg.initialized = false;
    ESP_LOGI(TAG, "Stats aggregator deinitialized");
}

void stats_aggregator_record_ping(bool success, uint32_t latency_ms)
{
    if (!s_agg.initialized) return;

    if (xSemaphoreTake(s_agg.mutex, pdMS_TO_TICKS(100)) != pdTRUE) {
        ESP_LOGW(TAG, "Could not acquire mutex for recording ping");
        return;
    }

    s_agg.current.total_pings++;

    if (success) {
        s_agg.current.successful_pings++;
        s_agg.latency_sum += latency_ms;

        if (latency_ms < s_agg.current.min_latency_ms) {
            s_agg.current.min_latency_ms = latency_ms;
        }
        if (latency_ms > s_agg.current.max_latency_ms) {
            s_agg.current.max_latency_ms = latency_ms;
        }
    }

    xSemaphoreGive(s_agg.mutex);
}
