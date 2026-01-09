#include "config.h"
#include "nvs_flash.h"
#include "nvs.h"
#include "esp_mac.h"
#include "esp_random.h"
#include "esp_log.h"
#include <string.h>
#include <stdio.h>

static const char *TAG = "config";

#define NVS_NAMESPACE "wifimon_cfg"
#define KEY_DEVICE_ID "device_id"
#define KEY_API_KEY "api_key"
#define KEY_BACKEND_URL "backend_url"

// Default backend URL (placeholder - configure via menuconfig)
#ifdef CONFIG_WIFIMONITOR_BACKEND_URL
#define DEFAULT_BACKEND_URL CONFIG_WIFIMONITOR_BACKEND_URL
#else
#define DEFAULT_BACKEND_URL "https://wifimonitor.example.workers.dev/api/v1/stats"
#endif

#ifdef CONFIG_WIFIMONITOR_API_KEY
#define DEFAULT_API_KEY CONFIG_WIFIMONITOR_API_KEY
#else
#define DEFAULT_API_KEY ""
#endif

static char s_device_id[33];     // 32 hex chars + null
static char s_api_key[128];      // API key
static char s_backend_url[256];  // Backend URL

static void generate_device_id(void)
{
    uint8_t mac[6];
    esp_efuse_mac_get_default(mac);

    // Create ID from MAC + random suffix for uniqueness
    uint32_t random_suffix = esp_random();
    snprintf(s_device_id, sizeof(s_device_id),
             "%02x%02x%02x%02x%02x%02x%08lx",
             mac[0], mac[1], mac[2], mac[3], mac[4], mac[5],
             (unsigned long)random_suffix);

    ESP_LOGI(TAG, "Generated device ID: %s", s_device_id);
}

esp_err_t config_init(void)
{
    nvs_handle_t handle;
    esp_err_t err;
    size_t len;

    err = nvs_open(NVS_NAMESPACE, NVS_READWRITE, &handle);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "Failed to open NVS namespace: %s", esp_err_to_name(err));
        return err;
    }

    // Load or generate device ID
    len = sizeof(s_device_id);
    err = nvs_get_str(handle, KEY_DEVICE_ID, s_device_id, &len);
    if (err == ESP_ERR_NVS_NOT_FOUND) {
        generate_device_id();
        err = nvs_set_str(handle, KEY_DEVICE_ID, s_device_id);
        if (err == ESP_OK) {
            nvs_commit(handle);
        }
    } else if (err != ESP_OK) {
        ESP_LOGE(TAG, "Failed to read device ID: %s", esp_err_to_name(err));
    }

    // Load API key (use default from Kconfig if not in NVS)
    len = sizeof(s_api_key);
    err = nvs_get_str(handle, KEY_API_KEY, s_api_key, &len);
    if (err == ESP_ERR_NVS_NOT_FOUND) {
        strncpy(s_api_key, DEFAULT_API_KEY, sizeof(s_api_key) - 1);
        s_api_key[sizeof(s_api_key) - 1] = '\0';
    } else if (err != ESP_OK) {
        s_api_key[0] = '\0';
    }

    // Load backend URL (use default from Kconfig if not in NVS)
    len = sizeof(s_backend_url);
    err = nvs_get_str(handle, KEY_BACKEND_URL, s_backend_url, &len);
    if (err == ESP_ERR_NVS_NOT_FOUND) {
        strncpy(s_backend_url, DEFAULT_BACKEND_URL, sizeof(s_backend_url) - 1);
        s_backend_url[sizeof(s_backend_url) - 1] = '\0';
    } else if (err != ESP_OK) {
        strncpy(s_backend_url, DEFAULT_BACKEND_URL, sizeof(s_backend_url) - 1);
        s_backend_url[sizeof(s_backend_url) - 1] = '\0';
    }

    nvs_close(handle);

    ESP_LOGI(TAG, "Config initialized - Device: %s", s_device_id);
    ESP_LOGI(TAG, "Backend URL: %s", s_backend_url);
    ESP_LOGI(TAG, "API Key: %s", s_api_key[0] ? "(set)" : "(not set)");

    return ESP_OK;
}

const char* config_get_device_id(void)
{
    return s_device_id;
}

const char* config_get_api_key(void)
{
    return s_api_key;
}

const char* config_get_backend_url(void)
{
    return s_backend_url;
}

esp_err_t config_set_api_key(const char *key)
{
    nvs_handle_t handle;
    esp_err_t err;

    err = nvs_open(NVS_NAMESPACE, NVS_READWRITE, &handle);
    if (err != ESP_OK) return err;

    strncpy(s_api_key, key, sizeof(s_api_key) - 1);
    s_api_key[sizeof(s_api_key) - 1] = '\0';

    err = nvs_set_str(handle, KEY_API_KEY, s_api_key);
    if (err == ESP_OK) {
        nvs_commit(handle);
    }

    nvs_close(handle);
    return err;
}

esp_err_t config_set_backend_url(const char *url)
{
    nvs_handle_t handle;
    esp_err_t err;

    err = nvs_open(NVS_NAMESPACE, NVS_READWRITE, &handle);
    if (err != ESP_OK) return err;

    strncpy(s_backend_url, url, sizeof(s_backend_url) - 1);
    s_backend_url[sizeof(s_backend_url) - 1] = '\0';

    err = nvs_set_str(handle, KEY_BACKEND_URL, s_backend_url);
    if (err == ESP_OK) {
        nvs_commit(handle);
    }

    nvs_close(handle);
    return err;
}
