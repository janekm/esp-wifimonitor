-- WiFi Monitor Statistics Database Schema

-- Stats table: stores 30-second period statistics per target
-- target can be 'gateway' (router) or 'internet' (external)
CREATE TABLE IF NOT EXISTS stats (
    id INTEGER PRIMARY KEY AUTOINCREMENT,
    device_id TEXT NOT NULL,
    target TEXT NOT NULL DEFAULT 'internet',
    timestamp INTEGER NOT NULL,
    period_seconds INTEGER NOT NULL DEFAULT 30,
    total_pings INTEGER NOT NULL,
    successful_pings INTEGER NOT NULL,
    success_rate REAL NOT NULL,
    min_latency_ms INTEGER,
    max_latency_ms INTEGER,
    avg_latency_ms INTEGER,
    created_at TEXT DEFAULT CURRENT_TIMESTAMP
);

-- Index for efficient querying by device, target and time
CREATE INDEX IF NOT EXISTS idx_stats_device_target_time ON stats(device_id, target, timestamp DESC);

-- Index for querying recent stats
CREATE INDEX IF NOT EXISTS idx_stats_timestamp ON stats(timestamp DESC);

-- Devices table: tracks known devices
CREATE TABLE IF NOT EXISTS devices (
    id INTEGER PRIMARY KEY AUTOINCREMENT,
    device_id TEXT UNIQUE NOT NULL,
    first_seen TEXT DEFAULT CURRENT_TIMESTAMP,
    last_seen TEXT DEFAULT CURRENT_TIMESTAMP,
    total_uploads INTEGER DEFAULT 0
);

-- Index for device lookup
CREATE INDEX IF NOT EXISTS idx_devices_device_id ON devices(device_id);
