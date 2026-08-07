// =====================================================
// Gas Detector AI — ESP32 Simulator
// =====================================================
// Runs a fake ESP32 HTTP server on port 8080.
// Serves the same JSON endpoints as the real ESP32.
// Set ESP32_IP=127.0.0.1:8080 in .env.sim to use.
//
// Usage:  node simulate.js
// =====================================================

const http = require('http');
const PORT = 8080;

// ── Simulation State ──────────────────────────────
let fanAlarm       = false;  // driven by scenario alarm level
let fanManual      = false;  // set by user API call
let fanActive      = false;  // actual state = fanAlarm || fanManual
let scenarioIndex   = 0;
let stepInScenario  = 0;
let tick            = 0;

// ── Scenarios (name, steps, each step ~1s) ────────
// Each step defines target sensor values.
// The simulator lerps (smoothly transitions) to them.

const SCENARIOS = [
  {
    name: 'Clean Air (Idle)',
    durationTicks: 30,
    data: {
      al: 0,  // alarm level
      n: 0,   // nn_pred: CLEAN
      r: 0,   // rule_pred: CLEAN
      v: 0,   // voted_pred: CLEAN
      pc: 92, pl: 2, po: 2, pf: 4,   // probabilities
      l: 0,  c: 0,  s: 0,  m: 0,    // gas ppm
      a: 12,                          // AQI
      t: 28.4, h: 55.0, d: 100,      // temp, hum, damper
      fan: 0
    }
  },
  {
    name: 'Early LPG Detection',
    durationTicks: 20,
    data: {
      al: 1, n: 1, r: 1, v: 1,
      pc: 18, pl: 65, po: 8, pf: 9,
      l: 220, c: 0, s: 154, m: 121,
      a: 58,
      t: 29.1, h: 56.2, d: 94,
      fan: 0
    }
  },
  {
    name: 'High LPG Gas — Fan ON',
    durationTicks: 25,
    data: {
      al: 2, n: 1, r: 1, v: 1,
      pc: 4, pl: 85, po: 3, pf: 8,
      l: 1100, c: 0, s: 770, m: 605,
      a: 165,
      t: 29.8, h: 57.0, d: 86,
      fan: 1
    }
  },
  {
    name: '!! DANGER !! — LPG Critical',
    durationTicks: 20,
    data: {
      al: 3, n: 1, r: 1, v: 1,
      pc: 1, pl: 96, po: 1, pf: 2,
      l: 2400, c: 0, s: 1680, m: 1320,
      a: 310,
      t: 30.2, h: 58.1, d: 80,
      fan: 1
    }
  },
  {
    name: 'CO Detection — High Gas',
    durationTicks: 25,
    data: {
      al: 2, n: 2, r: 2, v: 2,
      pc: 5, pl: 3, po: 80, pf: 12,
      l: 0, c: 850, s: 420, m: 0,
      a: 188,
      t: 29.5, h: 56.8, d: 89,
      fan: 1
    }
  },
  {
    name: 'Methane Spike — High Gas',
    durationTicks: 25,
    data: {
      al: 2, n: 1, r: 1, v: 1,
      pc: 5, pl: 75, po: 5, pf: 15,
      l: 120, c: 0, s: 350, m: 1450,
      a: 172,
      t: 29.7, h: 56.0, d: 87,
      fan: 1
    }
  },
  {
    name: 'High Temp Spike (Ambient Heat — False Alarm)',
    durationTicks: 20,
    data: {
      al: 0, n: 4, r: 4, v: 4,
      pc: 12, pl: 4, po: 4, pf: 80,
      l: 0, c: 0, s: 0, m: 0,
      a: 24,
      t: 152.5, h: 32.0, d: 100,
      fan: 0
    }
  },
  {
    name: '!! DANGER !! — High Temp & Smoke (Possible Fire)',
    durationTicks: 25,
    data: {
      al: 3, n: 3, r: 3, v: 3,
      pc: 1, pl: 5, po: 10, pf: 2,
      l: 50, c: 450, s: 1250, m: 80,
      a: 295,
      t: 364.5, h: 24.0, d: 75,
      fan: 1
    }
  },
  {
    name: 'Humidity Spike — Filtered (False Alarm)',
    durationTicks: 20,
    data: {
      al: 0, n: 4, r: 4, v: 4,
      pc: 10, pl: 5, po: 5, pf: 80,
      l: 0, c: 0, s: 0, m: 0,
      a: 15,
      t: 30.0, h: 78.0, d: 12,
      fan: 0
    }
  },
  {
    name: 'Clearing — Returning to Clean',
    durationTicks: 20,
    data: {
      al: 0, n: 0, r: 0, v: 0,
      pc: 88, pl: 5, po: 3, pf: 4,
      l: 0, c: 0, s: 0, m: 0,
      a: 18,
      t: 28.8, h: 55.5, d: 100,
      fan: 0
    }
  }
];

// ── Current interpolated values ───────────────────
let current = { ...SCENARIOS[0].data };

// ── Lerp helper ───────────────────────────────────
function lerp(a, b, t) {
  return a + (b - a) * t;
}

function addNoise(val, magnitude) {
  return val + (Math.random() - 0.5) * 2 * magnitude;
}

// ── Simulation Tick (runs every 1 second) ─────────
function simulationTick() {
  tick++;

  const scenario = SCENARIOS[scenarioIndex];
  const target   = scenario.data;
  const alpha    = 0.18; // interpolation speed — lower = slower transitions

  // Smoothly interpolate numeric fields toward target
  const numericFields = ['l','c','s','m','a','t','h','d','pc','pl','po','pf'];
  numericFields.forEach(k => {
    current[k] = lerp(current[k], target[k], alpha);
  });

  // Integer fields snap at 20% through the scenario for quick responsiveness
  const pct = stepInScenario / scenario.durationTicks;
  if (pct > 0.2) {
    current.al = target.al;
    current.n  = target.n;
    current.r  = target.r;
    current.v  = target.v;
  }

  // Fan alarm is based on current.al (what the dashboard actually shows)
  // This keeps fan state always consistent with the displayed alarm level
  fanAlarm  = (current.al >= 2);
  fanActive = fanAlarm || fanManual;
  current.fan       = fanActive  ? 1 : 0;
  current.fanAlarm  = fanAlarm   ? 1 : 0;
  current.fanManual = fanManual  ? 1 : 0;

  // Add subtle sensor noise for realism
  current.t = addNoise(current.t, 0.05);
  current.h = addNoise(current.h, 0.2);
  if (current.l > 10) current.l = Math.max(0, addNoise(current.l, current.l * 0.02));
  if (current.c > 10) current.c = Math.max(0, addNoise(current.c, current.c * 0.02));
  if (current.s > 10) current.s = Math.max(0, addNoise(current.s, current.s * 0.02));
  if (current.m > 10) current.m = Math.max(0, addNoise(current.m, current.m * 0.02));

  stepInScenario++;

  // Advance to next scenario
  if (stepInScenario >= scenario.durationTicks) {
    stepInScenario = 0;
    scenarioIndex  = (scenarioIndex + 1) % SCENARIOS.length;
    const next = SCENARIOS[scenarioIndex];
    console.log(`\n[SIM] ▶ Scenario: "${next.name}"`);
  }
}

// ── Build JSON payload (matches real ESP32 format) ─
function buildPayload() {
  return JSON.stringify({
    l:   Math.round(current.l),
    c:   Math.round(current.c),
    s:   Math.round(current.s),
    m:   Math.round(current.m),
    a:   Math.round(current.a),
    t:   parseFloat(current.t.toFixed(1)),
    h:   parseFloat(current.h.toFixed(1)),
    d:   Math.round(current.d),
    al:  current.al,
    n:   current.n,
    r:   current.r,
    v:   current.v,
    pc:  Math.round(current.pc),
    pl:  Math.round(current.pl),
    po:  Math.round(current.po),
    pf:  Math.round(current.pf),
    fan:       current.fan,
    fanAlarm:  current.fanAlarm  || 0,
    fanManual: current.fanManual || 0
  });
}

// ── HTTP Server ───────────────────────────────────
const server = http.createServer((req, res) => {
  // CORS headers so backend can reach us
  res.setHeader('Access-Control-Allow-Origin', '*');
  res.setHeader('Access-Control-Allow-Methods', 'GET, POST, OPTIONS');
  res.setHeader('Access-Control-Allow-Headers', 'Content-Type');

  if (req.method === 'OPTIONS') {
    res.writeHead(204); res.end(); return;
  }

  const url = req.url.split('?')[0];

  // ── GET /data or /api/data ── telemetry
  if (req.method === 'GET' && (url === '/data' || url === '/api/data')) {
    const payload = buildPayload();
    res.writeHead(200, { 'Content-Type': 'application/json' });
    res.end(payload);
    return;
  }

  // ── GET or POST /api/fan ── fan MANUAL control only
  // fanAlarm (alarm-driven) is NEVER overridden here.
  if (url === '/api/fan') {
    const qp    = new URLSearchParams(req.url.split('?')[1] || '');
    const state = qp.get('state');
    if (state === '1') { fanManual = true;  console.log('[SIM] 🌀 Fan MANUAL ON via API'); }
    if (state === '0') { fanManual = false; console.log('[SIM] 💤 Fan MANUAL OFF via API'); }
    fanActive = fanAlarm || fanManual;

    res.writeHead(200, { 'Content-Type': 'application/json' });
    res.end(JSON.stringify({
      fan:       fanActive ? 1 : 0,
      fanAlarm:  fanAlarm  ? 1 : 0,
      fanManual: fanManual ? 1 : 0
    }));
    return;
  }

  // ── Root ── simple health check
  if (url === '/') {
    res.writeHead(200, { 'Content-Type': 'text/plain' });
    res.end('ESP32 Simulator running');
    return;
  }

  res.writeHead(404); res.end('Not found');
});

// ── Start ─────────────────────────────────────────
setInterval(simulationTick, 1000);

server.listen(PORT, () => {
  const scenario = SCENARIOS[scenarioIndex];
  console.log('\n🔬  ESP32 Gas Detector Simulator');
  console.log(`   ➜ Mock ESP32 running at: http://127.0.0.1:${PORT}`);
  console.log(`   ➜ Endpoints: GET /api/data  |  POST /api/fan?state=0|1`);
  console.log(`\n   Set in server/.env.sim:  ESP32_IP=127.0.0.1:${PORT}`);
  console.log(`\n[SIM] ▶ Starting scenario: "${scenario.name}"`);
  console.log('─────────────────────────────────────────');
  console.log('Scenarios will cycle automatically every ~20-30 seconds:\n');
  SCENARIOS.forEach((s, i) => console.log(`  ${i + 1}. ${s.name}`));
  console.log('─────────────────────────────────────────\n');
});
