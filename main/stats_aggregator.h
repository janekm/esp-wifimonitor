#pragma once

#include <stdint.h>
#include <stdbool.h>
#include "esp_err.h"

/**
 * Statistics for a single 30-second period
 */
typedef struct {
    int64_t timestamp;          // Unix timestamp (ms) of period start
    uint32_t total_pings;       // Number of pings sent in this period
    uint32_t successful_pings;  // Number of successful responses
    uint32_t min_latency_ms;    // Minimum RTT in period
    uint32_t max_latency_ms;    // Maximum RTT in period
    uint32_t avg_latency_ms;    // Average RTT (calculated at period end)
} period_stats_t;

/**
 * Callback invoked when a 30-second period completes
 */
typedef void (*period_complete_cb_t)(const period_stats_t *stats);

/**
 * Initialize the stats aggregator
 * @param callback Function to call when each 30s period completes
 * @return ESP_OK on success
 */
esp_err_t stats_aggregator_init(period_complete_cb_t callback);

/**
 * Stop and cleanup the stats aggregator
 */
void stats_aggregator_deinit(void);

/**
 * Record a single ping result (called from ping callbacks)
 * @param success Whether the ping succeeded
 * @param latency_ms Round-trip time in ms (only used if success=true)
 */
void stats_aggregator_record_ping(bool success, uint32_t latency_ms);
