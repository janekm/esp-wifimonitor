#include "http_upload.h"
#include "config.h"
#include "time_sync.h"
#include "esp_http_client.h"
#include "esp_crt_bundle.h"
#include "esp_log.h"
#include "cJSON.h"
#include <string.h>

static const char *TAG = "http_upload";

#define HTTP_TIMEOUT_MS 15000
#define MAX_RESPONSE_SIZE 512

static char s_response_buffer[MAX_RESPONSE_SIZE];
static int s_response_len;

static esp_err_t http_event_handler(esp_http_client_event_t *evt)
{
    switch (evt->event_id) {
        case HTTP_EVENT_ON_DATA:
            if (!esp_http_client_is_chunked_response(evt->client)) {
                int copy_len = evt->data_len;
                if (s_response_len + copy_len < MAX_RESPONSE_SIZE - 1) {
                    memcpy(s_response_buffer + s_response_len, evt->data, copy_len);
                    s_response_len += copy_len;
                    s_response_buffer[s_response_len] = '\0';
                }
            }
            break;
        case HTTP_EVENT_ERROR:
            ESP_LOGD(TAG, "HTTP_EVENT_ERROR");
            break;
        case HTTP_EVENT_ON_CONNECTED:
            ESP_LOGD(TAG, "HTTP_EVENT_ON_CONNECTED");
            break;
        case HTTP_EVENT_ON_FINISH:
            ESP_LOGD(TAG, "HTTP_EVENT_ON_FINISH");
            break;
        default:
            break;
    }
    return ESP_OK;
}

esp_err_t http_upload_init(void)
{
    // Nothing to initialize - client is created per-request
    ESP_LOGI(TAG, "HTTP upload module initialized");
    return ESP_OK;
}

void http_upload_deinit(void)
{
    // Nothing to cleanup
}

upload_result_t http_upload_stats(const period_stats_t *stats)
{
    const char *api_key = config_get_api_key();
    const char *backend_url = config_get_backend_url();
    const char *device_id = config_get_device_id();

    // Check configuration
    if (!api_key || api_key[0] == '\0') {
        ESP_LOGE(TAG, "API key not configured");
        return UPLOAD_ERR_NO_CONFIG;
    }
    if (!backend_url || backend_url[0] == '\0') {
        ESP_LOGE(TAG, "Backend URL not configured");
        return UPLOAD_ERR_NO_CONFIG;
    }

    // Build JSON payload
    cJSON *root = cJSON_CreateObject();
    if (!root) {
        ESP_LOGE(TAG, "Failed to create JSON object");
        return UPLOAD_ERR_PARSE;
    }

    // Convert timestamp from uptime to real Unix time if possible
    int64_t timestamp = stats->timestamp;
    if (timestamp < 31536000000LL) {  // Looks like uptime (< 1 year in ms)
        timestamp = time_sync_uptime_to_real(timestamp);
    }
    cJSON_AddNumberToObject(root, "timestamp", (double)timestamp);
    cJSON_AddNumberToObject(root, "period_seconds", 30);

    // Gateway stats
    cJSON *gateway = cJSON_CreateObject();
    if (gateway) {
        cJSON_AddNumberToObject(gateway, "total_pings", stats->gateway.total_pings);
        cJSON_AddNumberToObject(gateway, "successful_pings", stats->gateway.successful_pings);
        double gw_rate = stats->gateway.total_pings > 0
            ? (double)stats->gateway.successful_pings / stats->gateway.total_pings
            : 0.0;
        cJSON_AddNumberToObject(gateway, "success_rate", gw_rate);
        cJSON *gw_latency = cJSON_CreateObject();
        if (gw_latency) {
            cJSON_AddNumberToObject(gw_latency, "min_ms", stats->gateway.min_latency_ms);
            cJSON_AddNumberToObject(gw_latency, "max_ms", stats->gateway.max_latency_ms);
            cJSON_AddNumberToObject(gw_latency, "avg_ms", stats->gateway.avg_latency_ms);
            cJSON_AddItemToObject(gateway, "latency", gw_latency);
        }
        cJSON_AddItemToObject(root, "gateway", gateway);
    }

    // Internet stats
    cJSON *internet = cJSON_CreateObject();
    if (internet) {
        cJSON_AddNumberToObject(internet, "total_pings", stats->internet.total_pings);
        cJSON_AddNumberToObject(internet, "successful_pings", stats->internet.successful_pings);
        double inet_rate = stats->internet.total_pings > 0
            ? (double)stats->internet.successful_pings / stats->internet.total_pings
            : 0.0;
        cJSON_AddNumberToObject(internet, "success_rate", inet_rate);
        cJSON *inet_latency = cJSON_CreateObject();
        if (inet_latency) {
            cJSON_AddNumberToObject(inet_latency, "min_ms", stats->internet.min_latency_ms);
            cJSON_AddNumberToObject(inet_latency, "max_ms", stats->internet.max_latency_ms);
            cJSON_AddNumberToObject(inet_latency, "avg_ms", stats->internet.avg_latency_ms);
            cJSON_AddItemToObject(internet, "latency", inet_latency);
        }
        cJSON_AddItemToObject(root, "internet", internet);
    }

    char *json_str = cJSON_PrintUnformatted(root);
    cJSON_Delete(root);

    if (!json_str) {
        ESP_LOGE(TAG, "Failed to serialize JSON");
        return UPLOAD_ERR_PARSE;
    }

    ESP_LOGD(TAG, "Uploading: %s", json_str);

    // Configure HTTP client
    esp_http_client_config_t config = {
        .url = backend_url,
        .method = HTTP_METHOD_POST,
        .timeout_ms = HTTP_TIMEOUT_MS,
        .event_handler = http_event_handler,
        .crt_bundle_attach = esp_crt_bundle_attach,
    };

    esp_http_client_handle_t client = esp_http_client_init(&config);
    if (!client) {
        ESP_LOGE(TAG, "Failed to initialize HTTP client");
        free(json_str);
        return UPLOAD_ERR_NETWORK;
    }

    // Set headers
    esp_http_client_set_header(client, "Content-Type", "application/json");
    esp_http_client_set_header(client, "X-API-Key", api_key);
    esp_http_client_set_header(client, "X-Device-ID", device_id);

    // Set POST data
    esp_http_client_set_post_field(client, json_str, strlen(json_str));

    // Reset response buffer
    s_response_len = 0;
    s_response_buffer[0] = '\0';

    // Perform request
    esp_err_t err = esp_http_client_perform(client);

    upload_result_t result = UPLOAD_OK;

    if (err != ESP_OK) {
        ESP_LOGE(TAG, "HTTP request failed: %s", esp_err_to_name(err));
        result = UPLOAD_ERR_NETWORK;
    } else {
        int status = esp_http_client_get_status_code(client);
        int content_len = esp_http_client_get_content_length(client);

        ESP_LOGI(TAG, "HTTP Status = %d, content_length = %d", status, content_len);

        if (s_response_len > 0) {
            ESP_LOGD(TAG, "Response: %s", s_response_buffer);
        }

        if (status == 200 || status == 201) {
            result = UPLOAD_OK;
            ESP_LOGI(TAG, "Upload successful");
        } else if (status == 401 || status == 403) {
            ESP_LOGE(TAG, "Authentication failed (status %d)", status);
            result = UPLOAD_ERR_AUTH;
        } else if (status >= 500) {
            ESP_LOGW(TAG, "Server error (status %d)", status);
            result = UPLOAD_ERR_SERVER;
        } else if (status >= 400) {
            ESP_LOGE(TAG, "Client error (status %d)", status);
            result = UPLOAD_ERR_CLIENT;
        } else if (status == 0) {
            ESP_LOGW(TAG, "Connection timeout or no response");
            result = UPLOAD_ERR_TIMEOUT;
        }
    }

    esp_http_client_cleanup(client);
    free(json_str);

    return result;
}

const char* http_upload_result_str(upload_result_t result)
{
    switch (result) {
        case UPLOAD_OK:           return "OK";
        case UPLOAD_ERR_NETWORK:  return "Network error";
        case UPLOAD_ERR_AUTH:     return "Authentication failed";
        case UPLOAD_ERR_SERVER:   return "Server error";
        case UPLOAD_ERR_CLIENT:   return "Client error";
        case UPLOAD_ERR_TIMEOUT:  return "Timeout";
        case UPLOAD_ERR_PARSE:    return "Parse error";
        case UPLOAD_ERR_NO_CONFIG: return "Not configured";
        default:                  return "Unknown";
    }
}
