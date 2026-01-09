#pragma once

#include "esp_err.h"

/**
 * Initialize the configuration module
 * Loads or generates device ID, loads API key and backend URL from NVS
 */
esp_err_t config_init(void);

/**
 * Get the device's unique ID (generated from MAC address on first boot)
 * @return Pointer to static buffer containing 32-char hex device ID
 */
const char* config_get_device_id(void);

/**
 * Get the API key for backend authentication
 * @return Pointer to static buffer containing API key (may be empty)
 */
const char* config_get_api_key(void);

/**
 * Get the backend URL for stats upload
 * @return Pointer to static buffer containing URL
 */
const char* config_get_backend_url(void);

/**
 * Set the API key (stored in NVS)
 */
esp_err_t config_set_api_key(const char *key);

/**
 * Set the backend URL (stored in NVS)
 */
esp_err_t config_set_backend_url(const char *url);
