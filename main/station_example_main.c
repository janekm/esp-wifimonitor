/* WiFi station Example

   This example code is in the Public Domain (or CC0 licensed, at your option.)

   Unless required by applicable law or agreed to in writing, this
   software is distributed on an "AS IS" BASIS, WITHOUT WARRANTIES OR
   CONDITIONS OF ANY KIND, either express or implied.
*/
#include <string.h>
#include <stdio.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/event_groups.h"
#include "esp_system.h"
#include "esp_wifi.h"
#include "esp_event.h"
#include "esp_log.h"
#include "nvs_flash.h"

#include "lwip/err.h"
#include "lwip/sys.h"

#include "display.h"
#include "ping.h"
#include "config.h"
#include "stats_aggregator.h"
#include "upload_queue.h"
#include "http_upload.h"
#include "upload_task.h"
#include "time_sync.h"
#include "esp_heap_caps.h"

/* The examples use WiFi configuration that you can set via project configuration menu

   If you'd rather not, just change the below entries to strings with
   the config you want - ie #define EXAMPLE_WIFI_SSID "mywifissid"
*/
#define EXAMPLE_ESP_WIFI_SSID      CONFIG_ESP_WIFI_SSID
#define EXAMPLE_ESP_WIFI_PASS      CONFIG_ESP_WIFI_PASSWORD
#define EXAMPLE_ESP_MAXIMUM_RETRY  CONFIG_ESP_MAXIMUM_RETRY

#if CONFIG_ESP_WPA3_SAE_PWE_HUNT_AND_PECK
#define ESP_WIFI_SAE_MODE WPA3_SAE_PWE_HUNT_AND_PECK
#define EXAMPLE_H2E_IDENTIFIER ""
#elif CONFIG_ESP_WPA3_SAE_PWE_HASH_TO_ELEMENT
#define ESP_WIFI_SAE_MODE WPA3_SAE_PWE_HASH_TO_ELEMENT
#define EXAMPLE_H2E_IDENTIFIER CONFIG_ESP_WIFI_PW_ID
#elif CONFIG_ESP_WPA3_SAE_PWE_BOTH
#define ESP_WIFI_SAE_MODE WPA3_SAE_PWE_BOTH
#define EXAMPLE_H2E_IDENTIFIER CONFIG_ESP_WIFI_PW_ID
#endif
#if CONFIG_ESP_WIFI_AUTH_OPEN
#define ESP_WIFI_SCAN_AUTH_MODE_THRESHOLD WIFI_AUTH_OPEN
#elif CONFIG_ESP_WIFI_AUTH_WEP
#define ESP_WIFI_SCAN_AUTH_MODE_THRESHOLD WIFI_AUTH_WEP
#elif CONFIG_ESP_WIFI_AUTH_WPA_PSK
#define ESP_WIFI_SCAN_AUTH_MODE_THRESHOLD WIFI_AUTH_WPA_PSK
#elif CONFIG_ESP_WIFI_AUTH_WPA2_PSK
#define ESP_WIFI_SCAN_AUTH_MODE_THRESHOLD WIFI_AUTH_WPA2_PSK
#elif CONFIG_ESP_WIFI_AUTH_WPA_WPA2_PSK
#define ESP_WIFI_SCAN_AUTH_MODE_THRESHOLD WIFI_AUTH_WPA_WPA2_PSK
#elif CONFIG_ESP_WIFI_AUTH_WPA3_PSK
#define ESP_WIFI_SCAN_AUTH_MODE_THRESHOLD WIFI_AUTH_WPA3_PSK
#elif CONFIG_ESP_WIFI_AUTH_WPA2_WPA3_PSK
#define ESP_WIFI_SCAN_AUTH_MODE_THRESHOLD WIFI_AUTH_WPA2_WPA3_PSK
#elif CONFIG_ESP_WIFI_AUTH_WAPI_PSK
#define ESP_WIFI_SCAN_AUTH_MODE_THRESHOLD WIFI_AUTH_WAPI_PSK
#endif

/* FreeRTOS event group to signal when we are connected*/
static EventGroupHandle_t s_wifi_event_group;

/* The event group allows multiple bits for each event, but we only care about two events:
 * - we are connected to the AP with an IP
 * - we failed to connect after the maximum amount of retries */
#define WIFI_CONNECTED_BIT BIT0
#define WIFI_FAIL_BIT      BIT1

static const char *TAG = "wifi station";

static int s_retry_num = 0;

// Callback when a 30-second stats period completes
static void on_period_complete(const period_stats_t *stats)
{
    ESP_LOGI(TAG, "Period: GW=%lu/%lu (%lums), INET=%lu/%lu (%lums)",
             (unsigned long)stats->gateway.successful_pings,
             (unsigned long)stats->gateway.total_pings,
             (unsigned long)stats->gateway.avg_latency_ms,
             (unsigned long)stats->internet.successful_pings,
             (unsigned long)stats->internet.total_pings,
             (unsigned long)stats->internet.avg_latency_ms);

    // Push to upload queue
    esp_err_t err = upload_queue_push(stats);
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "Failed to queue stats: %s", esp_err_to_name(err));
    }
}

static void event_handler(void* arg, esp_event_base_t event_base,
                                int32_t event_id, void* event_data)
{
    if (event_base == WIFI_EVENT && event_id == WIFI_EVENT_STA_START) {
        esp_wifi_connect();
    } else if (event_base == WIFI_EVENT && event_id == WIFI_EVENT_STA_DISCONNECTED) {
        // Notify upload task that WiFi is disconnected
        upload_task_set_wifi_connected(false);

        if (s_retry_num < EXAMPLE_ESP_MAXIMUM_RETRY) {
            esp_wifi_connect();
            s_retry_num++;
            ESP_LOGI(TAG, "retry to connect to the AP");
        } else {
            xEventGroupSetBits(s_wifi_event_group, WIFI_FAIL_BIT);
        }
        ESP_LOGI(TAG,"connect to the AP fail");
    } else if (event_base == IP_EVENT && event_id == IP_EVENT_STA_GOT_IP) {
        ip_event_got_ip_t* event = (ip_event_got_ip_t*) event_data;
        ESP_LOGI(TAG, "got ip:" IPSTR, IP2STR(&event->ip_info.ip));
        s_retry_num = 0;
        xEventGroupSetBits(s_wifi_event_group, WIFI_CONNECTED_BIT);

        // Notify upload task that WiFi is connected
        upload_task_set_wifi_connected(true);
    }
}

void wifi_init_sta(void)
{
    s_wifi_event_group = xEventGroupCreate();

    ESP_ERROR_CHECK(esp_netif_init());

    ESP_ERROR_CHECK(esp_event_loop_create_default());
    esp_netif_create_default_wifi_sta();

    wifi_init_config_t cfg = WIFI_INIT_CONFIG_DEFAULT();
    ESP_ERROR_CHECK(esp_wifi_init(&cfg));

    esp_event_handler_instance_t instance_any_id;
    esp_event_handler_instance_t instance_got_ip;
    ESP_ERROR_CHECK(esp_event_handler_instance_register(WIFI_EVENT,
                                                        ESP_EVENT_ANY_ID,
                                                        &event_handler,
                                                        NULL,
                                                        &instance_any_id));
    ESP_ERROR_CHECK(esp_event_handler_instance_register(IP_EVENT,
                                                        IP_EVENT_STA_GOT_IP,
                                                        &event_handler,
                                                        NULL,
                                                        &instance_got_ip));

    wifi_config_t wifi_config = {
        .sta = {
            .ssid = EXAMPLE_ESP_WIFI_SSID,
            .password = EXAMPLE_ESP_WIFI_PASS,
            /* Authmode threshold resets to WPA2 as default if password matches WPA2 standards (password len => 8).
             * If you want to connect the device to deprecated WEP/WPA networks, Please set the threshold value
             * to WIFI_AUTH_WEP/WIFI_AUTH_WPA_PSK and set the password with length and format matching to
             * WIFI_AUTH_WEP/WIFI_AUTH_WPA_PSK standards.
             */
            .threshold.authmode = ESP_WIFI_SCAN_AUTH_MODE_THRESHOLD,
            .sae_pwe_h2e = ESP_WIFI_SAE_MODE,
            .sae_h2e_identifier = EXAMPLE_H2E_IDENTIFIER,
        },
    };
    ESP_ERROR_CHECK(esp_wifi_set_mode(WIFI_MODE_STA) );
    ESP_ERROR_CHECK(esp_wifi_set_config(WIFI_IF_STA, &wifi_config) );
    ESP_ERROR_CHECK(esp_wifi_start() );

    // Disable WiFi power save for more reliable ping responses
    ESP_ERROR_CHECK(esp_wifi_set_ps(WIFI_PS_NONE));
    ESP_LOGI(TAG, "WiFi power save disabled");

    ESP_LOGI(TAG, "wifi_init_sta finished.");

    /* Waiting until either the connection is established (WIFI_CONNECTED_BIT) or connection failed for the maximum
     * number of re-tries (WIFI_FAIL_BIT). The bits are set by event_handler() (see above) */
    EventBits_t bits = xEventGroupWaitBits(s_wifi_event_group,
            WIFI_CONNECTED_BIT | WIFI_FAIL_BIT,
            pdFALSE,
            pdFALSE,
            portMAX_DELAY);

    /* xEventGroupWaitBits() returns the bits before the call returned, hence we can test which event actually
     * happened. */
    if (bits & WIFI_CONNECTED_BIT) {
        ESP_LOGI(TAG, "connected to ap SSID:%s password:%s",
                 EXAMPLE_ESP_WIFI_SSID, EXAMPLE_ESP_WIFI_PASS);
    } else if (bits & WIFI_FAIL_BIT) {
        ESP_LOGI(TAG, "Failed to connect to SSID:%s, password:%s",
                 EXAMPLE_ESP_WIFI_SSID, EXAMPLE_ESP_WIFI_PASS);
    } else {
        ESP_LOGE(TAG, "UNEXPECTED EVENT");
    }
}

// Graph task data
static graph_t g_graph;

// Connectivity history for block display
// Values: 0 = no data (black), 1 = fail (red), 2 = success (green/yellow)
#define CONN_HISTORY_LEN 129  // One pixel per column, full display width
#define CONN_NO_DATA 0
#define CONN_FAIL    1
#define CONN_SUCCESS 2
static uint8_t gw_conn_history[CONN_HISTORY_LEN];
static uint8_t inet_conn_history[CONN_HISTORY_LEN];
static uint32_t last_gw_sent = 0;
static uint32_t last_inet_sent = 0;

// Draw connectivity row directly to framebuffer
static void draw_conn_row(int y, uint8_t *history, uint16_t ok_color, uint16_t bg_color)
{
    // Swap colors for SPI transfer (cast to avoid integer promotion warnings)
    uint16_t ok_swapped = (uint16_t)((ok_color >> 8) | (ok_color << 8));
    uint16_t red_swapped = (uint16_t)((COLOR_RED >> 8) | (COLOR_RED << 8));
    uint16_t bg_swapped = (uint16_t)((bg_color >> 8) | (bg_color << 8));

    uint16_t *fb = display_get_framebuffer();

    // Draw 3 rows of the connectivity block directly to framebuffer
    for (int row = 0; row < 3; row++) {
        int fb_y = y + row;
        if (fb_y < 0 || fb_y >= LCD_V_RES) continue;

        uint16_t *dst = &fb[fb_y * LCD_H_RES];  // Start at x=0, full width
        for (int i = 0; i < CONN_HISTORY_LEN; i++) {
            uint8_t val = history[i];
            if (val == CONN_SUCCESS) {
                dst[i] = ok_swapped;
            } else if (val == CONN_FAIL) {
                dst[i] = red_swapped;
            } else {
                dst[i] = bg_swapped;  // No data yet
            }
        }
    }
}

static void graph_task(void *pvParameters)
{
    // Wait a bit for ping to start collecting data
    vTaskDelay(pdMS_TO_TICKS(2000));

    int heap_log_counter = 0;

    // Connectivity history starts as all zeros (CONN_NO_DATA) - static initialization

    while (1) {
        // Get ping statistics for both targets
        ping_stats_t gw_stats, inet_stats;
        ping_get_stats(PING_TARGET_GATEWAY, &gw_stats);
        ping_get_stats(PING_TARGET_INTERNET, &inet_stats);

        // Determine status background color based on connectivity
        // Dark green if both succeed, dark red if either fails
        uint16_t status_bg = (gw_stats.last_success && inet_stats.last_success)
                             ? COLOR_DARK_GREEN : COLOR_DARK_RED;

        // Update graph background to match status
        graph_set_bg_color(&g_graph, status_bg);

        // Get latency values for graph (inverted: low latency = high value)
        uint8_t gw_latency = ping_get_latency_u8(PING_TARGET_GATEWAY);
        uint8_t inet_latency = ping_get_latency_u8(PING_TARGET_INTERNET);

        // Push latency values to graph (this scrolls the graph left)
        graph_push_values(&g_graph, gw_latency, inet_latency);
        graph_draw(&g_graph);

        // Scroll connectivity history left (same rate as graph)
        memmove(gw_conn_history, gw_conn_history + 1, CONN_HISTORY_LEN - 1);
        memmove(inet_conn_history, inet_conn_history + 1, CONN_HISTORY_LEN - 1);

        // Set rightmost entry based on latest ping result
        // Update when new ping arrives, otherwise keep as no-data
        if (gw_stats.sent > last_gw_sent) {
            gw_conn_history[CONN_HISTORY_LEN - 1] = gw_stats.last_success ? CONN_SUCCESS : CONN_FAIL;
            last_gw_sent = gw_stats.sent;
        } else {
            gw_conn_history[CONN_HISTORY_LEN - 1] = CONN_NO_DATA;
        }

        if (inet_stats.sent > last_inet_sent) {
            inet_conn_history[CONN_HISTORY_LEN - 1] = inet_stats.last_success ? CONN_SUCCESS : CONN_FAIL;
            last_inet_sent = inet_stats.sent;
        } else {
            inet_conn_history[CONN_HISTORY_LEN - 1] = CONN_NO_DATA;
        }

        // Build header text first (before any drawing)
        char buf[20];
        if (gw_stats.last_success && inet_stats.last_success) {
            snprintf(buf, sizeof(buf), "GW:%3lu IN:%3lu",
                     (unsigned long)gw_stats.last_time_ms,
                     (unsigned long)inet_stats.last_time_ms);
        } else if (gw_stats.last_success) {
            snprintf(buf, sizeof(buf), "GW:%3lu IN: NA",
                     (unsigned long)gw_stats.last_time_ms);
        } else if (inet_stats.last_success) {
            snprintf(buf, sizeof(buf), "GW: NA IN:%3lu",
                     (unsigned long)inet_stats.last_time_ms);
        } else {
            snprintf(buf, sizeof(buf), "GW: NA IN: NA");
        }

        // Draw everything in one pass to minimize flicker:
        // 1. Header area (y=0-19)
        display_fill_rect(0, 0, 129, 4, status_bg);      // Top row above text
        display_draw_string(4, 4, buf, COLOR_WHITE, status_bg);
        display_fill_rect(0, 4, 4, 8, status_bg);        // Left of text
        display_fill_rect(108, 4, 21, 8, status_bg);     // Right of text
        display_fill_rect(0, 12, 129, 8, status_bg);     // Below text row

        // 2. Graph area (y=20-104) - graph_draw fills full width (0-128)

        // 3. Bottom area - fill gaps, then draw conn rows on top
        display_fill_rect(0, 105, 129, 5, status_bg);    // Gap above conn rows
        draw_conn_row(110, gw_conn_history, COLOR_GREEN, status_bg);
        display_fill_rect(0, 113, 129, 1, status_bg);    // Gap between rows
        draw_conn_row(114, inet_conn_history, COLOR_YELLOW, status_bg);
        display_fill_rect(0, 117, 129, 13, status_bg);   // Bottom gap (to y=130)

        // 4. Flush framebuffer to display in single DMA transfer
        display_flush();

        // Log heap status every 10 seconds (50 iterations at 200ms)
        if (++heap_log_counter >= 50) {
            heap_log_counter = 0;
            ESP_LOGI(TAG, "Heap: free=%lu, min=%lu, GW=%lu/%lu, INET=%lu/%lu",
                     (unsigned long)esp_get_free_heap_size(),
                     (unsigned long)esp_get_minimum_free_heap_size(),
                     (unsigned long)gw_stats.received,
                     (unsigned long)gw_stats.sent,
                     (unsigned long)inet_stats.received,
                     (unsigned long)inet_stats.sent);
        }

        vTaskDelay(pdMS_TO_TICKS(200));  // 5 FPS update rate
    }
}

void app_main(void)
{
    //Initialize NVS
    esp_err_t ret = nvs_flash_init();
    if (ret == ESP_ERR_NVS_NO_FREE_PAGES || ret == ESP_ERR_NVS_NEW_VERSION_FOUND) {
      ESP_ERROR_CHECK(nvs_flash_erase());
      ret = nvs_flash_init();
    }
    ESP_ERROR_CHECK(ret);

    // Initialize configuration (device ID, API key, backend URL)
    ESP_ERROR_CHECK(config_init());
    ESP_LOGI(TAG, "Device ID: %s", config_get_device_id());

    // Initialize upload queue (NVS-backed)
    ESP_ERROR_CHECK(upload_queue_init());
    ESP_LOGI(TAG, "Upload queue initialized, %d entries pending", (int)upload_queue_count());

    // Initialize HTTP upload module
    ESP_ERROR_CHECK(http_upload_init());

    // Initialize stats aggregator (30-second periods)
    ESP_ERROR_CHECK(stats_aggregator_init(on_period_complete));

    // Initialize display
    ESP_ERROR_CHECK(display_init());
    display_fill(COLOR_BLACK);

    // Initialize graph (full width, height adjusted to leave room for connectivity blocks at y=110, y=114)
    graph_init(&g_graph, 0, 20, 129, 85, COLOR_GREEN, COLOR_YELLOW, COLOR_BLACK, 0x2104);

    // Draw initial title (will be overwritten with stats)
    display_draw_string(4, 4, "Connecting...", COLOR_CYAN, COLOR_BLACK);
    display_flush();

    ESP_LOGI(TAG, "Display initialized");

    // Connect to WiFi first
    ESP_LOGI(TAG, "ESP_WIFI_MODE_STA");
    wifi_init_sta();

    // Initialize SNTP time synchronization
    ESP_ERROR_CHECK(time_sync_init());

    // Wait for time synchronization (up to 10 seconds)
    // This ensures we have accurate timestamps before starting uploads
    if (time_sync_wait(10000)) {
        // Adjust any queued timestamps from uptime to real Unix time
        int64_t boot_time = time_sync_get_boot_time_ms();
        if (boot_time > 0) {
            size_t adjusted = upload_queue_adjust_timestamps(boot_time);
            if (adjusted > 0) {
                ESP_LOGI(TAG, "Adjusted %d queued entries to real timestamps", (int)adjusted);
            }
        }
    } else {
        ESP_LOGW(TAG, "Time sync timeout - uploads will use relative timestamps");
    }

    // Start upload task (will wait for WiFi connection)
    ESP_ERROR_CHECK(upload_task_start());

    // Wait for network stack to stabilize
    ESP_LOGI(TAG, "Waiting for network to stabilize...");
    vTaskDelay(pdMS_TO_TICKS(1000));

    // Start dual-target ping after WiFi is connected
    // Gateway is auto-detected, 8.8.8.8 (Google DNS) for internet connectivity
    ESP_LOGI(TAG, "Starting dual-target ping (gateway + 8.8.8.8)");
    ESP_ERROR_CHECK(ping_init_dual("8.8.8.8"));

    // Start graph update task (6KB stack for graph operations)
    xTaskCreate(graph_task, "graph_task", 6144, NULL, 5, NULL);
}
