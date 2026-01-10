#include "time_sync.h"
#include "esp_sntp.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include <time.h>
#include <sys/time.h>

static const char *TAG = "time_sync";

// Boot time in milliseconds since epoch (set when SNTP first syncs)
static int64_t s_boot_time_ms = 0;
static bool s_time_synced = false;

// Get uptime in milliseconds
static int64_t get_uptime_ms(void)
{
    return esp_timer_get_time() / 1000;
}

// SNTP sync notification callback
static void time_sync_notification_cb(struct timeval *tv)
{
    if (!s_time_synced) {
        // Calculate boot time: current real time minus uptime
        int64_t now_ms = (int64_t)tv->tv_sec * 1000 + tv->tv_usec / 1000;
        int64_t uptime_ms = get_uptime_ms();
        s_boot_time_ms = now_ms - uptime_ms;
        s_time_synced = true;

        ESP_LOGI(TAG, "Time synchronized! Boot time: %lld ms", s_boot_time_ms);

        struct tm timeinfo;
        localtime_r(&tv->tv_sec, &timeinfo);
        char strftime_buf[64];
        strftime(strftime_buf, sizeof(strftime_buf), "%Y-%m-%d %H:%M:%S", &timeinfo);
        ESP_LOGI(TAG, "Current time: %s", strftime_buf);
    }
}

esp_err_t time_sync_init(void)
{
    ESP_LOGI(TAG, "Initializing SNTP...");

    // Set timezone to UTC (can be changed if needed)
    setenv("TZ", "UTC0", 1);
    tzset();

    // Configure SNTP
    esp_sntp_setoperatingmode(SNTP_OPMODE_POLL);
    esp_sntp_setservername(0, "pool.ntp.org");
    esp_sntp_setservername(1, "time.google.com");
    esp_sntp_set_time_sync_notification_cb(time_sync_notification_cb);
    esp_sntp_set_sync_mode(SNTP_SYNC_MODE_IMMED);

    esp_sntp_init();

    ESP_LOGI(TAG, "SNTP initialized, waiting for time sync...");
    return ESP_OK;
}

bool time_sync_is_valid(void)
{
    return s_time_synced;
}

bool time_sync_wait(uint32_t timeout_ms)
{
    uint32_t elapsed = 0;
    const uint32_t poll_interval = 100;

    while (!s_time_synced && elapsed < timeout_ms) {
        vTaskDelay(pdMS_TO_TICKS(poll_interval));
        elapsed += poll_interval;
    }

    if (s_time_synced) {
        ESP_LOGI(TAG, "Time synced after %lu ms", (unsigned long)elapsed);
    } else {
        ESP_LOGW(TAG, "Time sync timeout after %lu ms", (unsigned long)timeout_ms);
    }

    return s_time_synced;
}

int64_t time_sync_get_time_ms(void)
{
    if (s_time_synced) {
        struct timeval tv;
        gettimeofday(&tv, NULL);
        return (int64_t)tv.tv_sec * 1000 + tv.tv_usec / 1000;
    } else {
        // Return uptime if not synced
        return get_uptime_ms();
    }
}

int64_t time_sync_get_boot_time_ms(void)
{
    return s_boot_time_ms;
}

int64_t time_sync_uptime_to_real(int64_t uptime_ms)
{
    if (s_time_synced && s_boot_time_ms > 0) {
        return s_boot_time_ms + uptime_ms;
    }
    return uptime_ms;  // Return as-is if not synced
}
