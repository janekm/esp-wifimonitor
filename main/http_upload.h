#pragma once

#include "stats_aggregator.h"
#include "esp_err.h"

/**
 * Result codes for upload operations
 */
typedef enum {
    UPLOAD_OK = 0,           // Success
    UPLOAD_ERR_NETWORK,      // Connection failed
    UPLOAD_ERR_AUTH,         // 401/403 - bad API key
    UPLOAD_ERR_SERVER,       // 5xx - server error (retry)
    UPLOAD_ERR_CLIENT,       // 4xx - client error (no retry)
    UPLOAD_ERR_TIMEOUT,      // Request timed out
    UPLOAD_ERR_PARSE,        // Response parse error
    UPLOAD_ERR_NO_CONFIG,    // Missing API key or URL
} upload_result_t;

/**
 * Initialize the HTTP upload module
 * @return ESP_OK on success
 */
esp_err_t http_upload_init(void);

/**
 * Deinitialize the HTTP upload module
 */
void http_upload_deinit(void);

/**
 * Upload a single period's stats to the backend
 * @param stats Pointer to the stats to upload
 * @return Upload result code
 */
upload_result_t http_upload_stats(const period_stats_t *stats);

/**
 * Get a human-readable string for an upload result
 */
const char* http_upload_result_str(upload_result_t result);
