#pragma once

#include "esp_err.h"
#include <stdint.h>
#include <stdbool.h>

/**
 * Ping statistics structure
 */
typedef struct {
    uint32_t sent;          // Total pings sent
    uint32_t received;      // Successful responses
    uint32_t last_time_ms;  // Last ping round-trip time in ms
    uint32_t avg_time_ms;   // Average round-trip time in ms
    bool last_success;      // Whether last ping was successful
} ping_stats_t;

/**
 * Initialize the ping module
 * @param target_ip IP address to ping (e.g., "8.8.8.8" for Google DNS)
 * @return ESP_OK on success
 */
esp_err_t ping_init(const char *target_ip);

/**
 * Stop and cleanup ping module
 */
void ping_deinit(void);

/**
 * Get current ping statistics
 * @param stats Pointer to stats structure to fill
 */
void ping_get_stats(ping_stats_t *stats);

/**
 * Get success ratio as 0-255 value for graph display
 * Uses a rolling window of recent pings
 */
uint8_t ping_get_success_ratio_u8(void);

/**
 * Get latency as 0-255 value for graph display
 * Maps 0-500ms to 0-255 range
 */
uint8_t ping_get_latency_u8(void);
