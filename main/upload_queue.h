#pragma once

#include "stats_aggregator.h"
#include "esp_err.h"
#include <stddef.h>

#define UPLOAD_QUEUE_MAX_ENTRIES 800  // ~6.6 hours of data at 30s intervals

/**
 * Queue entry with stats and retry metadata
 */
typedef struct {
    period_stats_t stats;
    uint8_t retry_count;
} queue_entry_t;

/**
 * Initialize the upload queue (in-memory ring buffer)
 * @return ESP_OK on success
 */
esp_err_t upload_queue_init(void);

/**
 * Deinitialize the upload queue
 */
void upload_queue_deinit(void);

/**
 * Add a new period's stats to the queue
 * @param stats Pointer to the stats to enqueue
 * @return ESP_OK on success, ESP_ERR_NO_MEM if queue is full (oldest dropped)
 */
esp_err_t upload_queue_push(const period_stats_t *stats);

/**
 * Get the oldest entry without removing it
 * @param entry Pointer to store the entry
 * @return ESP_OK on success, ESP_ERR_NOT_FOUND if queue is empty
 */
esp_err_t upload_queue_peek(queue_entry_t *entry);

/**
 * Remove the oldest entry (call after successful upload)
 * @return ESP_OK on success, ESP_ERR_NOT_FOUND if queue is empty
 */
esp_err_t upload_queue_pop(void);

/**
 * Increment retry count for the current head entry
 * @return ESP_OK on success
 */
esp_err_t upload_queue_mark_retry(void);

/**
 * Get the number of entries in the queue
 * @return Number of entries
 */
size_t upload_queue_count(void);

/**
 * Adjust all queued timestamps from uptime to real Unix time
 * Should be called once when SNTP synchronizes
 * @param boot_time_ms Unix timestamp (ms) when device booted
 * @return Number of entries adjusted
 */
size_t upload_queue_adjust_timestamps(int64_t boot_time_ms);
