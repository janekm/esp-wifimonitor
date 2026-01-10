#pragma once

#include "esp_err.h"
#include <stdbool.h>
#include <stdint.h>

/**
 * Initialize SNTP time synchronization
 * Should be called after WiFi is connected
 * @return ESP_OK on success
 */
esp_err_t time_sync_init(void);

/**
 * Check if time has been synchronized via SNTP
 * @return true if time is valid
 */
bool time_sync_is_valid(void);

/**
 * Wait for time synchronization with timeout
 * @param timeout_ms Maximum time to wait in milliseconds
 * @return true if time synced within timeout
 */
bool time_sync_wait(uint32_t timeout_ms);

/**
 * Get current time in milliseconds since Unix epoch
 * If time is not synced, returns uptime in milliseconds
 * @return Timestamp in milliseconds
 */
int64_t time_sync_get_time_ms(void);

/**
 * Get the boot timestamp (Unix time when device booted)
 * Only valid after time_sync_is_valid() returns true
 * @return Boot time in milliseconds since epoch, or 0 if not synced
 */
int64_t time_sync_get_boot_time_ms(void);

/**
 * Convert an uptime-based timestamp to real Unix timestamp
 * @param uptime_ms Timestamp in milliseconds since boot
 * @return Unix timestamp in milliseconds, or original if not synced
 */
int64_t time_sync_uptime_to_real(int64_t uptime_ms);
