#pragma once

#include "esp_err.h"
#include <stdbool.h>

/**
 * Start the upload task (background FreeRTOS task)
 * @return ESP_OK on success
 */
esp_err_t upload_task_start(void);

/**
 * Stop the upload task
 */
void upload_task_stop(void);

/**
 * Notify the upload task of WiFi connection state change
 * @param connected true if WiFi is connected with IP
 */
void upload_task_set_wifi_connected(bool connected);
