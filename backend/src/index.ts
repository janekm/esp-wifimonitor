import { Hono } from 'hono';
import { cors } from 'hono/cors';
import { authMiddleware, Env } from './middleware/auth';
import stats from './routes/stats';

const app = new Hono<{ Bindings: Env }>();

// Enable CORS for all routes
app.use('*', cors());

// Health check (no auth required)
app.get('/health', (c) => {
  return c.json({ status: 'ok', timestamp: Date.now() });
});

// API routes (auth required)
app.use('/api/*', authMiddleware);
app.route('/api/v1/stats', stats);

// Root route
app.get('/', (c) => {
  return c.json({
    name: 'WiFi Monitor Backend',
    version: '1.0.0',
    endpoints: {
      health: '/health',
      stats: '/api/v1/stats'
    }
  });
});

// 404 handler
app.notFound((c) => {
  return c.json({ error: 'Not found' }, 404);
});

// Error handler
app.onError((err, c) => {
  console.error('Unhandled error:', err);
  return c.json({ error: 'Internal server error' }, 500);
});

export default app;
