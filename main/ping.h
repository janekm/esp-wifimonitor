#pragma once

#include "esp_err.h"
#include <stdint.h>
#include <stdbool.h>

// Ping target identifiers
typedef enum {
    PING_TARGET_GATEWAY = 0,
    PING_TARGET_INTERNET = 1,
    PING_TARGET_COUNT
} ping_target_t;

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
 * Initialize ping for both gateway and internet targets
 * Gateway IP is auto-detected from DHCP
 * @param internet_ip IP address for internet check (e.g., "8.8.8.8")
 * @return ESP_OK on success
 */
esp_err_t ping_init_dual(const char *internet_ip);

/**
 * Stop and cleanup ping module
 */
void ping_deinit(void);

/**
 * Get current ping statistics for a target
 * @param target Which target to get stats for
 * @param stats Pointer to stats structure to fill
 */
void ping_get_stats(ping_target_t target, ping_stats_t *stats);

/**
 * Get success ratio as 0-255 value for graph display
 * Uses a rolling window of recent pings
 * @param target Which target to get ratio for
 */
uint8_t ping_get_success_ratio_u8(ping_target_t target);

/**
 * Get latency as 0-255 value for graph display
 * Maps 0-500ms to 0-255 range (inverted: low latency = high value)
 * @param target Which target to get latency for
 */
uint8_t ping_get_latency_u8(ping_target_t target);

/**
 * Get the gateway IP address string (after init)
 */
const char* ping_get_gateway_ip(void);

/**
 * Get target name string
 */
const char* ping_get_target_name(ping_target_t target);
