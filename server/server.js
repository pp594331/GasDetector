// =====================================================
// Gas Detector AI - Node.js Express Backend
// =====================================================
require('dotenv').config();

const express    = require('express');
const session    = require('express-session');
const bodyParser = require('body-parser');
const fetch      = require('node-fetch');
const path       = require('path');

const app  = express();
const PORT = process.env.PORT || 3000;

// ──────────────────────────────────────────────────
// Configuration
// ──────────────────────────────────────────────────
const ESP32_IP        = process.env.ESP32_IP || '192.168.1.100';
const ADMIN_USERNAME  = process.env.ADMIN_USERNAME || 'admin';
const ADMIN_PASSWORD  = process.env.ADMIN_PASSWORD || 'password123';
const SESSION_SECRET  = process.env.SESSION_SECRET || 'change-me-in-production';

// ──────────────────────────────────────────────────
// Middleware
// ──────────────────────────────────────────────────
app.use(bodyParser.json());
app.use(bodyParser.urlencoded({ extended: true }));

app.use(session({
  secret: SESSION_SECRET,
  resave: false,
  saveUninitialized: false,
  cookie: {
    maxAge: 1000 * 60 * 60 * 24, // 24 hours
    httpOnly: true,
    sameSite: 'lax'
  }
}));

// Serve static files from /public directory
app.use('/static', express.static(path.join(__dirname, 'public')));

// ──────────────────────────────────────────────────
// Auth Middleware
// ──────────────────────────────────────────────────
function requireAuth(req, res, next) {
  if (req.session && req.session.authenticated) {
    return next();
  }
  // API requests get 401, browser requests get redirect
  if (req.path.startsWith('/api/')) {
    return res.status(401).json({ error: 'Unauthorized', redirect: '/login' });
  }
  return res.redirect('/login');
}

// ──────────────────────────────────────────────────
// Helper: fetch from ESP32 with timeout
// ──────────────────────────────────────────────────
async function fetchESP32(endpoint, options = {}) {
  const url = `http://${ESP32_IP}${endpoint}`;
  const controller = new AbortController();
  const timeout = setTimeout(() => controller.abort(), 4000); // 4 second timeout
  try {
    const res = await fetch(url, { ...options, signal: controller.signal });
    clearTimeout(timeout);
    return res;
  } catch (err) {
    clearTimeout(timeout);
    throw err;
  }
}

// ──────────────────────────────────────────────────
// Auth Routes
// ──────────────────────────────────────────────────

// GET /login → serve login page
app.get('/login', (req, res) => {
  if (req.session && req.session.authenticated) {
    return res.redirect('/dashboard');
  }
  res.sendFile(path.join(__dirname, 'public', 'login.html'));
});

// POST /api/auth/login → handle login form
app.post('/api/auth/login', (req, res) => {
  const { username, password } = req.body;
  if (username === ADMIN_USERNAME && password === ADMIN_PASSWORD) {
    req.session.authenticated = true;
    req.session.username = username;
    return res.json({ success: true, redirect: '/dashboard' });
  }
  return res.status(401).json({ success: false, error: 'Invalid username or password.' });
});

// POST /api/auth/logout
app.post('/api/auth/logout', (req, res) => {
  req.session.destroy((err) => {
    if (err) console.error('Session destroy error:', err);
    res.json({ success: true, redirect: '/login' });
  });
});

// GET /api/auth/status → check if user is logged in
app.get('/api/auth/status', (req, res) => {
  res.json({
    authenticated: !!(req.session && req.session.authenticated),
    username: req.session?.username || null
  });
});

// ──────────────────────────────────────────────────
// Dashboard Route (protected)
// ──────────────────────────────────────────────────
app.get('/', (req, res) => res.redirect('/dashboard'));

app.get('/dashboard', requireAuth, (req, res) => {
  res.sendFile(path.join(__dirname, 'public', 'dashboard.html'));
});

// ──────────────────────────────────────────────────
// Telemetry API (protected) - proxies ESP32 data
// ──────────────────────────────────────────────────
app.get('/api/telemetry', requireAuth, async (req, res) => {
  try {
    const esp32Res = await fetchESP32('/api/data');
    const data     = await esp32Res.json();

    // Augment with server-side metadata
    data.timestamp  = new Date().toISOString();
    data.esp32_ip   = ESP32_IP;
    data.server_ver = '1.0.0';

    res.json(data);
  } catch (err) {
    const isTimeout = err.name === 'AbortError';
    res.status(503).json({
      error: isTimeout ? 'ESP32 connection timed out' : 'ESP32 unreachable',
      esp32_ip: ESP32_IP,
      offline: true
    });
  }
});

// ──────────────────────────────────────────────────
// Fan Control API (protected) - forwards to ESP32
// ──────────────────────────────────────────────────
app.post('/api/fan', requireAuth, async (req, res) => {
  const state = req.body.state; // 1 = ON, 0 = OFF
  if (state === undefined || (state !== 0 && state !== 1)) {
    return res.status(400).json({ error: 'state must be 0 or 1' });
  }
  try {
    const esp32Res = await fetchESP32(`/api/fan?state=${state}`);
    const data     = await esp32Res.json();
    res.json({ success: true, fan: data.fan });
  } catch (err) {
    res.status(503).json({ error: 'ESP32 unreachable' });
  }
});

// ──────────────────────────────────────────────────
// ESP32 Config (allows updating ESP32 IP from UI)
// ──────────────────────────────────────────────────
let runtimeESP32IP = ESP32_IP;

app.get('/api/config', requireAuth, (req, res) => {
  res.json({ esp32_ip: runtimeESP32IP });
});

app.post('/api/config', requireAuth, (req, res) => {
  const { esp32_ip } = req.body;
  if (esp32_ip && /^[\d.]+$/.test(esp32_ip)) {
    runtimeESP32IP = esp32_ip;
    res.json({ success: true, esp32_ip: runtimeESP32IP });
  } else {
    res.status(400).json({ error: 'Invalid IP address' });
  }
});

// ──────────────────────────────────────────────────
// Start Server
// ──────────────────────────────────────────────────
app.listen(PORT, () => {
  console.log(`\n🛡️  Gas Detector AI — Backend Server`);
  console.log(`   ➜ Local:    http://localhost:${PORT}`);
  console.log(`   ➜ Login:    http://localhost:${PORT}/login`);
  console.log(`   ➜ ESP32 IP: ${ESP32_IP}`);
  console.log(`   ➜ Change ESP32 IP in: server/.env\n`);
});
