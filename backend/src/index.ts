import { Hono } from 'hono';
import { cors } from 'hono/cors';
import { authMiddleware, Env } from './middleware/auth';
import stats from './routes/stats';
import dashboardHtml from './dashboard.html';

const app = new Hono<{ Bindings: Env }>();

// Enable CORS for all routes
app.use('*', cors());

// Health check (no auth required)
app.get('/health', (c) => {
  return c.json({ status: 'ok', timestamp: Date.now() });
});

// Dashboard (no auth required - auth is done client-side)
app.get('/dashboard', (c) => {
  return c.html(dashboardHtml);
});

// Redirect root to dashboard
app.get('/', (c) => {
  return c.redirect('/dashboard');
});

// API routes (auth required)
app.use('/api/*', authMiddleware);
app.route('/api/v1/stats', stats);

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
