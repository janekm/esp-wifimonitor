import { Context, Next } from 'hono';

export interface Env {
  DB: D1Database;
  API_KEYS: string; // Comma-separated list of valid API keys
}

export async function authMiddleware(c: Context<{ Bindings: Env }>, next: Next) {
  const apiKey = c.req.header('X-API-Key');

  if (!apiKey) {
    return c.json({ error: 'Missing API key' }, 401);
  }

  // Get valid API keys from environment (comma-separated)
  const validKeys = c.env.API_KEYS?.split(',').map(k => k.trim()) || [];

  if (validKeys.length === 0) {
    console.error('No API keys configured');
    return c.json({ error: 'Server configuration error' }, 500);
  }

  if (!validKeys.includes(apiKey)) {
    return c.json({ error: 'Invalid API key' }, 401);
  }

  await next();
}
