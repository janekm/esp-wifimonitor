import { Hono } from 'hono';
import { Env } from '../middleware/auth';

const stats = new Hono<{ Bindings: Env }>();

// Helper function to insert stats for a target
async function insertTargetStats(
  db: D1Database,
  deviceId: string,
  target: string,
  timestamp: number,
  periodSeconds: number,
  targetStats: { total_pings: number; successful_pings: number; success_rate: number; latency?: { min_ms?: number; max_ms?: number; avg_ms?: number } }
) {
  const { total_pings, successful_pings, success_rate, latency } = targetStats;
  const minLatency = latency?.min_ms ?? null;
  const maxLatency = latency?.max_ms ?? null;
  const avgLatency = latency?.avg_ms ?? null;

  await db.prepare(`
    INSERT INTO stats (device_id, target, timestamp, period_seconds, total_pings,
                       successful_pings, success_rate, min_latency_ms,
                       max_latency_ms, avg_latency_ms)
    VALUES (?, ?, ?, ?, ?, ?, ?, ?, ?, ?)
  `).bind(
    deviceId, target, timestamp, periodSeconds, total_pings,
    successful_pings, success_rate, minLatency, maxLatency, avgLatency
  ).run();
}

// POST /api/v1/stats - Upload stats from device
stats.post('/', async (c) => {
  const deviceId = c.req.header('X-Device-ID');

  if (!deviceId) {
    return c.json({ error: 'Missing device ID' }, 400);
  }

  let body;
  try {
    body = await c.req.json();
  } catch {
    return c.json({ error: 'Invalid JSON body' }, 400);
  }

  const { timestamp, period_seconds, gateway, internet, total_pings, successful_pings, success_rate, latency } = body;

  if (typeof timestamp !== 'number') {
    return c.json({ error: 'Missing or invalid timestamp' }, 400);
  }

  const periodSeconds = period_seconds || 30;

  try {
    // Check if this is the new dual-target format or legacy single-target format
    if (gateway && internet) {
      // New dual-target format
      await insertTargetStats(c.env.DB, deviceId, 'gateway', timestamp, periodSeconds, gateway);
      await insertTargetStats(c.env.DB, deviceId, 'internet', timestamp, periodSeconds, internet);
    } else if (typeof total_pings === 'number' && typeof successful_pings === 'number') {
      // Legacy single-target format (backwards compatibility)
      const successRate = success_rate ?? (total_pings > 0 ? successful_pings / total_pings : 0);
      await insertTargetStats(c.env.DB, deviceId, 'internet', timestamp, periodSeconds, {
        total_pings,
        successful_pings,
        success_rate: successRate,
        latency
      });
    } else {
      return c.json({ error: 'Missing required stats data (gateway/internet or total_pings/successful_pings)' }, 400);
    }

    // Update or insert device record
    await c.env.DB.prepare(`
      INSERT INTO devices (device_id, last_seen, total_uploads)
      VALUES (?, CURRENT_TIMESTAMP, 1)
      ON CONFLICT(device_id) DO UPDATE SET
        last_seen = CURRENT_TIMESTAMP,
        total_uploads = total_uploads + 1
    `).bind(deviceId).run();

    return c.json({
      success: true,
      message: 'Stats recorded',
      device_id: deviceId,
      timestamp: timestamp
    });
  } catch (err) {
    console.error('Database error:', err);
    return c.json({ error: 'Failed to store stats' }, 500);
  }
});

// GET /api/v1/stats - Get stats for a device
stats.get('/', async (c) => {
  const deviceId = c.req.query('device_id');
  const target = c.req.query('target'); // 'gateway', 'internet', or omit for both
  const limit = Math.min(parseInt(c.req.query('limit') || '100'), 1000);
  const since = c.req.query('since'); // Unix timestamp in ms

  try {
    let query = `
      SELECT device_id, target, timestamp, period_seconds, total_pings,
             successful_pings, success_rate, min_latency_ms,
             max_latency_ms, avg_latency_ms, created_at
      FROM stats
    `;
    const params: (string | number)[] = [];
    const conditions: string[] = [];

    if (deviceId) {
      conditions.push('device_id = ?');
      params.push(deviceId);
    }

    if (target) {
      conditions.push('target = ?');
      params.push(target);
    }

    if (since) {
      conditions.push('timestamp >= ?');
      params.push(parseInt(since));
    }

    if (conditions.length > 0) {
      query += ' WHERE ' + conditions.join(' AND ');
    }

    query += ' ORDER BY created_at DESC, target LIMIT ?';
    params.push(limit);

    const result = await c.env.DB.prepare(query).bind(...params).all();

    return c.json({
      success: true,
      count: result.results.length,
      stats: result.results
    });
  } catch (err) {
    console.error('Database error:', err);
    return c.json({ error: 'Failed to fetch stats' }, 500);
  }
});

// GET /api/v1/stats/summary - Get aggregated summary
stats.get('/summary', async (c) => {
  const deviceId = c.req.query('device_id');
  const target = c.req.query('target'); // 'gateway', 'internet', or omit for per-target breakdown
  const hours = Math.min(parseInt(c.req.query('hours') || '24'), 168); // Max 7 days
  const sinceTimestamp = Date.now() - (hours * 60 * 60 * 1000);

  try {
    let query = `
      SELECT
        device_id,
        target,
        COUNT(*) as period_count,
        SUM(total_pings) as total_pings,
        SUM(successful_pings) as successful_pings,
        AVG(success_rate) as avg_success_rate,
        MIN(min_latency_ms) as min_latency_ms,
        MAX(max_latency_ms) as max_latency_ms,
        AVG(avg_latency_ms) as avg_latency_ms,
        MIN(timestamp) as first_timestamp,
        MAX(timestamp) as last_timestamp
      FROM stats
      WHERE timestamp >= ?
    `;
    const params: (string | number)[] = [sinceTimestamp];

    if (deviceId) {
      query += ' AND device_id = ?';
      params.push(deviceId);
    }

    if (target) {
      query += ' AND target = ?';
      params.push(target);
    }

    query += ' GROUP BY device_id, target';

    const result = await c.env.DB.prepare(query).bind(...params).all();

    return c.json({
      success: true,
      hours: hours,
      since_timestamp: sinceTimestamp,
      summaries: result.results
    });
  } catch (err) {
    console.error('Database error:', err);
    return c.json({ error: 'Failed to generate summary' }, 500);
  }
});

export default stats;
