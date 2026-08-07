// =====================================================
// ESP32 NEURAL GAS DETECTOR v4 + WEB DASHBOARD
// =====================================================
// To simulate in Wokwi, keep this line:
#define WOKWI_SIMULATION 1
// To flash to real ESP32, comment the line above and
// fill in your WiFi credentials below:
const char* WIFI_SSID = "YOUR_WIFI_NAME";
const char* WIFI_PASS = "YOUR_WIFI_PASSWORD";
// =====================================================

#include <Wire.h>
#include <Adafruit_GFX.h>
#include <math.h>

// --- HARDWARE PINS (same for both real and simulation) ---
#define MQ2_PIN      34
#define MQ7_PIN      35
#define RED_LED       4
#define YELLOW_LED   17
#define GREEN_LED    16
#define BUZZER_PIN   18
#define FAN_PIN      19
#define CALIB_BUTTON 27
#define SCREEN_WIDTH 128
#define SCREEN_HEIGHT 64

// =====================================================
// SIMULATION BLOCK - Only compiled when WOKWI_SIMULATION is defined
// =====================================================
#ifdef WOKWI_SIMULATION

#include <Adafruit_SSD1306.h>
#define OLED_WHITE SSD1306_WHITE
Adafruit_SSD1306 oled(SCREEN_WIDTH, SCREEN_HEIGHT, &Wire, -1);

// Pot pins for BME680 mock (wired in diagram.json)
#define POT_TEMP_PIN 32
#define POT_HUM_PIN  33
#define POT_GAS_PIN  25

struct MockBME {
  float temperature   = 25.0;
  float humidity      = 50.0;
  float gas_resistance = 50000.0;
  bool begin(uint8_t) { return true; }
  void setTemperatureOversampling(uint8_t) {}
  void setHumidityOversampling(uint8_t) {}
  void setPressureOversampling(uint8_t) {}
  void setIIRFilterSize(uint8_t) {}
  void setGasHeater(uint16_t, uint16_t) {}
  bool performReading() {
    temperature    = 10.0f + (analogRead(POT_TEMP_PIN) / 4095.0f) * 50.0f;
    humidity       = 10.0f + (analogRead(POT_HUM_PIN)  / 4095.0f) * 90.0f;
    gas_resistance = 5000.0f + (analogRead(POT_GAS_PIN) / 4095.0f) * 95000.0f;
    return true;
  }
} bme;

#else
// =====================================================
// REAL HARDWARE BLOCK
// =====================================================
#include <WiFi.h>
#include <WebServer.h>
#include <Adafruit_Sensor.h>
#include <Adafruit_BME680.h>
#include <Adafruit_SH110X.h>
#define OLED_WHITE SH110X_WHITE
Adafruit_SH1106G oled(SCREEN_WIDTH, SCREEN_HEIGHT, &Wire, -1);
Adafruit_BME680 bme;
WebServer server(80);
#endif
// =====================================================

// ============ NEURAL NETWORK v4 (12->10->5) ============
#define NN_IN  12
#define NN_HID 10
#define NN_OUT  5
#define OUT_CLEAN 0
#define OUT_LPG   1
#define OUT_CO    2
#define OUT_SMOKE 3
#define OUT_FALSE 4

float W1[NN_HID][NN_IN] = {
  { 3.5, 2.5, 1.0, 0.0, 0.0, 0.0, 0.0,-1.5,-1.5, 0.0,-4.0,-3.0},
  { 0.0, 0.0, 0.2, 1.5, 1.2, 0.0, 0.0, 0.3, 0.0, 0.0, 0.0, 0.0},
  { 0.0, 0.0, 0.0, 0.0, 0.5, 0.0, 0.0, 5.0, 0.0, 0.0, 5.0, 4.0},
  { 0.0, 0.0,-0.5, 0.0, 0.0, 2.0, 2.0, 0.0, 3.5, 1.5, 0.0, 0.0},
  {-0.5,-0.5, 4.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0,-1.0, 0.0,-4.0},
  { 2.5, 1.5, 0.8, 0.0, 0.0,-2.5,-2.5, 0.0,-2.0,-2.0,-1.5,-1.0},
  { 3.5,-2.0, 0.5, 0.0, 0.0, 0.0, 0.0, 0.0,-3.0, 0.0,-3.0,-2.0},
  {-2.0, 3.5, 0.5, 0.0, 0.0, 0.0, 0.0, 0.0,-3.0, 0.0,-3.0,-2.0},
  { 0.0, 0.0, 0.0, 0.0, 0.3, 0.0, 0.0, 3.0, 0.0, 0.0, 4.0, 5.0},
  {-1.0,-1.0,-0.5, 0.0, 0.0,-1.0,-1.0,-1.0,-2.0,-2.0,-2.0,-2.0}
};
float b1[NN_HID] = {-0.5,-0.5,-1.5,-2.0,-1.5,-0.5,-0.5,-0.5,-1.0, 3.0};
float W2[NN_OUT][NN_HID] = {
  {-2.5, 0.3,-0.3,-0.3,-0.5,-2.0,-1.0,-1.0,-0.5, 2.5},
  { 1.5, 0.0,-2.0,-1.0, 0.0, 2.0, 2.5,-0.5,-2.0, 0.5},
  { 1.0, 0.0,-2.0,-1.0, 0.3, 1.0,-0.5, 2.5,-2.0, 0.5},
  { 0.8, 0.0,-0.5,-0.5, 3.0, 1.0, 0.5, 0.0,-1.0, 0.3},
  {-0.5, 0.0, 4.0, 3.5, 0.0,-1.0,-0.5,-0.5, 3.0,-2.0}
};
float b2[NN_OUT] = {2.5,-2.5,-3.0,-3.0,-1.0};

// ============ GLOBALS ============
float mq2_Ro=1.0, mq7_Ro=1.0;
float bme_gas_baseline=1.0, bme_hum_baseline=50.0;
float mq2_Rs_f=1.0, mq7_Rs_f=1.0;
float prev_r2=1.0, prev_r7=1.0, prev_hum=50.0;
float volatility=0.0, hum_damper=1.0;
float mq2_meas_noise=0.5, mq7_meas_noise=0.5;
int currentAlarmLevel=0, pendingAlarmLevel=0;
unsigned long alarmDebounceTimer=0;
#define VOTE_SIZE 20
int voteBuffer[VOTE_SIZE];
int voteIdx=0; bool voteFull=false;
bool csvMode=false;
unsigned long btnStart=0; bool btnPressed=false;
float nn_out[NN_OUT];
int nn_pred=OUT_CLEAN, voted_pred=OUT_CLEAN, rule_pred=OUT_CLEAN;
bool apMode = false;
bool fanAlarm  = false;
bool fanManual = false;
bool fanActive = false;
int g_lpg=0, g_co=0, g_smoke=0, g_methane=0, g_aqi=10;
float g_temp=25.0, g_hum=50.0;

// ============ CORE MATH ============
float getRs(int adc) {
  if (adc<=0)    return 999999.0f;
  if (adc>=4095) return 0.0001f;
  return (4095.0f - (float)adc) / (float)adc;
}
float getCompFactor(float t, float h) {
  return constrain(-0.015f*t - 0.005f*h + 1.625f, 0.5f, 1.5f);
}
void nn_forward(float* inp, float* out) {
  float hid[NN_HID];
  for (int i=0;i<NN_HID;i++) {
    float s=b1[i]; for (int j=0;j<NN_IN;j++) s+=W1[i][j]*inp[j];
    hid[i]=s>0?s:0;
  }
  float mx=-999.0f;
  for (int i=0;i<NN_OUT;i++) {
    float s=b2[i]; for (int j=0;j<NN_HID;j++) s+=W2[i][j]*hid[j];
    out[i]=s; if(s>mx) mx=s;
  }
  float es=0;
  for (int i=0;i<NN_OUT;i++){out[i]=expf(out[i]-mx);es+=out[i];}
  for (int i=0;i<NN_OUT;i++) out[i]/=es;
}
int nn_classify(float* out){int b=0;for(int i=1;i<NN_OUT;i++)if(out[i]>out[b])b=i;return b;}

int rule_classify(float hd,float sync,float dh_n,float m2g,float m7g,float corr,float vol){
  if(hd>0.3)return OUT_FALSE; if(dh_n>0.25)return OUT_FALSE;
  if(corr>0.4)return OUT_FALSE; if(sync>0.6&&vol>0.2)return OUT_FALSE;
  if(m2g>0.25&&m7g<0.08)return OUT_LPG; if(m7g>0.25&&m2g<0.08)return OUT_CO;
  if(m2g>0.15||m7g>0.15)return OUT_SMOKE; return OUT_CLEAN;
}
int ensemble_fuse(int nn,int rule){
  if(nn==OUT_FALSE||rule==OUT_FALSE)return OUT_FALSE;
  if(nn>=OUT_LPG&&nn<=OUT_SMOKE&&rule>=OUT_LPG&&rule<=OUT_SMOKE)return nn;
  return OUT_CLEAN;
}
int getMajorityVote(){
  int counts[NN_OUT]={0}; int n=voteFull?VOTE_SIZE:voteIdx;
  if(n==0)return OUT_CLEAN;
  for(int i=0;i<n;i++)counts[voteBuffer[i]]++;
  int best=0; for(int i=1;i<NN_OUT;i++)if(counts[i]>counts[best])best=i;
  return best;
}

// ============ FORWARD DECLARATIONS ============
void runCalibration();
void updateDisplay(int l,int s,int c,int a,float t,float h,int lvl);
void updateAlerts(int level);

// ============ REAL HARDWARE ONLY: WEB DASHBOARD ============
#ifndef WOKWI_SIMULATION
const char DASHBOARD_HTML[] PROGMEM = R"rawliteral(
<!DOCTYPE html><html><head><meta charset="utf-8">
<meta name="viewport" content="width=device-width,initial-scale=1">
<title>Gas Detector AI</title>
<style>
*{margin:0;padding:0;box-sizing:border-box}
body{background:#0a0a0f;color:#e0e0e0;font-family:'Segoe UI',system-ui,sans-serif;min-height:100vh;padding:16px}
.hdr{text-align:center;padding:12px 0;margin-bottom:16px}
.hdr h1{font-size:1.4em;background:linear-gradient(135deg,#00d4ff,#7b2ff7);-webkit-background-clip:text;-webkit-text-fill-color:transparent;letter-spacing:1px}
.hdr p{font-size:.75em;color:#666;margin-top:4px}
.grid{display:grid;grid-template-columns:repeat(auto-fit,minmax(140px,1fr));gap:12px;max-width:700px;margin:0 auto}
.card{background:rgba(255,255,255,.04);backdrop-filter:blur(10px);border:1px solid rgba(255,255,255,.08);border-radius:16px;padding:16px;text-align:center;transition:border-color .3s}
.card:hover{border-color:rgba(255,255,255,.2)}
.card .lbl{font-size:.65em;text-transform:uppercase;letter-spacing:2px;color:#888;margin-bottom:6px}
.card .val{font-size:2em;font-weight:700;line-height:1.1}
.card .unit{font-size:.55em;color:#666;margin-top:2px}
.st{grid-column:1/-1;padding:20px;text-align:center}
.st .val{font-size:1.8em;letter-spacing:2px}
.g0{color:#00e676}.g1{color:#ffea00}.g2{color:#ff6d00}.g3{color:#ff1744}
.f{color:#7c4dff}
.bar-wrap{grid-column:1/-1;background:rgba(255,255,255,.03);border-radius:12px;padding:12px 16px;border:1px solid rgba(255,255,255,.06)}
.bar-row{display:flex;align-items:center;margin:4px 0;font-size:.7em}
.bar-row .bl{width:25px;color:#888}
.bar-row .bt{flex:1;height:8px;background:rgba(255,255,255,.06);border-radius:4px;margin:0 8px;overflow:hidden}
.bar-row .bf{height:100%;border-radius:4px;transition:width .5s}
.bar-row .bv{width:35px;text-align:right;color:#aaa;font-size:.9em}
.nn-grid{grid-column:1/-1;display:grid;grid-template-columns:repeat(2,1fr);gap:8px;font-size:.75em}
.nn-item{background:rgba(255,255,255,.03);border-radius:8px;padding:8px 12px;display:flex;justify-content:space-between}
.nn-item span:last-child{font-weight:700}
.ft{text-align:center;padding:8px;font-size:.6em;color:#444;margin-top:12px}
</style></head><body>
<div class="hdr"><h1>&#x1F6E1; GAS DETECTOR AI</h1><p>ESP32 Neural Network v4 &bull; Ensemble AI</p></div>
<div class="grid">
<div class="card st" id="status-card"><div class="lbl">AI STATUS</div><div class="val g0" id="status">INITIALIZING...</div></div>
<div class="card"><div class="lbl">AQI</div><div class="val" id="aqi">--</div><div class="unit">Air Quality Index</div></div>
<div class="card"><div class="lbl">Temperature</div><div class="val" id="temp">--</div><div class="unit">&deg;C</div></div>
<div class="card"><div class="lbl">Humidity</div><div class="val" id="hum">--</div><div class="unit">%RH</div></div>
<div class="card"><div class="lbl">Damper</div><div class="val" id="damp">--</div><div class="unit">% Trust</div></div>
<div class="bar-wrap"><div style="font-size:.7em;color:#888;margin-bottom:6px">GAS LEVELS</div>
<div class="bar-row"><span class="bl">LPG</span><div class="bt"><div class="bf" id="lpg-bar" style="width:0%;background:#ff6d00"></div></div><span class="bv" id="lpg-val">0</span></div>
<div class="bar-row"><span class="bl">CO</span><div class="bt"><div class="bf" id="co-bar" style="width:0%;background:#f44336"></div></div><span class="bv" id="co-val">0</span></div>
<div class="bar-row"><span class="bl">Smk</span><div class="bt"><div class="bf" id="smk-bar" style="width:0%;background:#ff9800"></div></div><span class="bv" id="smk-val">0</span></div>
<div class="bar-row"><span class="bl">CH4</span><div class="bt"><div class="bf" id="ch4-bar" style="width:0%;background:#4caf50"></div></div><span class="bv" id="ch4-val">0</span></div>
</div>
<div class="nn-grid">
<div class="nn-item"><span>NN Model</span><span id="nn-pred">--</span></div>
<div class="nn-item"><span>Expert Rules</span><span id="rule-pred">--</span></div>
<div class="nn-item"><span>P(Clean)</span><span id="p-clean">--%</span></div>
<div class="nn-item"><span>P(False)</span><span id="p-false">--%</span></div>
<div class="nn-item"><span>P(LPG)</span><span id="p-lpg">--%</span></div>
<div class="nn-item"><span>P(CO)</span><span id="p-co">--%</span></div>
</div>
</div>
<div class="ft">Auto-refreshes every second &bull; Connected via WiFi</div>
<script>
const L=["CLEAN","LPG","CO","SMOKE","FILTERED"];
function u(){fetch("/data").then(r=>r.json()).then(d=>{
let s=document.getElementById("status");
s.textContent=d.v==4?"FILTERED":d.al==0?"AIR CLEAN":d.al==1?"WARNING":d.al==2?"HIGH GAS":"!! DANGER !!";
s.className="val "+(d.v==4?"f":["g0","g1","g2","g3"][d.al]);
document.getElementById("aqi").textContent=d.a;
document.getElementById("aqi").className="val "+(d.a<50?"g0":d.a<100?"g1":d.a<200?"g2":"g3");
document.getElementById("temp").textContent=d.t.toFixed(1);
document.getElementById("hum").textContent=d.h.toFixed(0);
document.getElementById("damp").textContent=d.d;
document.getElementById("lpg-val").textContent=d.l;
document.getElementById("co-val").textContent=d.c;
document.getElementById("smk-val").textContent=d.s;
document.getElementById("ch4-val").textContent=d.m;
document.getElementById("lpg-bar").style.width=Math.min(d.l/20,100)+"%";
document.getElementById("co-bar").style.width=Math.min(d.c/20,100)+"%";
document.getElementById("smk-bar").style.width=Math.min(d.s/20,100)+"%";
document.getElementById("ch4-bar").style.width=Math.min(d.m/20,100)+"%";
document.getElementById("nn-pred").textContent=L[d.n];
document.getElementById("rule-pred").textContent=L[d.r];
document.getElementById("p-clean").textContent=d.pc+"%";
document.getElementById("p-false").textContent=d.pf+"%";
document.getElementById("p-lpg").textContent=d.pl+"%";
document.getElementById("p-co").textContent=d.po+"%";
}).catch(()=>{})}
setInterval(u,1000);u();
</script></body></html>
)rawliteral";

void addCORSHeaders() {
  server.sendHeader("Access-Control-Allow-Origin", "*");
  server.sendHeader("Access-Control-Allow-Methods", "GET, POST, OPTIONS");
  server.sendHeader("Access-Control-Allow-Headers", "Content-Type");
}
void handleOptions() { addCORSHeaders(); server.send(204); }
void handleRoot()    { addCORSHeaders(); server.send_P(200, "text/html", DASHBOARD_HTML); }
void handleData() {
  addCORSHeaders();
  String j = "{\"l\":"+String(g_lpg)+",\"c\":"+String(g_co)+",\"s\":"+String(g_smoke)+
    ",\"m\":"+String(g_methane)+",\"a\":"+String(g_aqi)+",\"t\":"+String(g_temp,1)+
    ",\"h\":"+String(g_hum,1)+",\"d\":"+String((int)(hum_damper*100))+
    ",\"al\":"+String(currentAlarmLevel)+",\"n\":"+String(nn_pred)+
    ",\"r\":"+String(rule_pred)+",\"v\":"+String(voted_pred)+
    ",\"pc\":"+String((int)(nn_out[OUT_CLEAN]*100))+
    ",\"pl\":"+String((int)(nn_out[OUT_LPG]*100))+
    ",\"po\":"+String((int)(nn_out[OUT_CO]*100))+
    ",\"pf\":"+String((int)(nn_out[OUT_FALSE]*100))+
    ",\"fan\":"+String(fanActive?1:0)+
    ",\"fanAlarm\":"+String(fanAlarm?1:0)+
    ",\"fanManual\":"+String(fanManual?1:0)+"}";
  server.send(200, "application/json", j);
}
void handleFanControl() {
  addCORSHeaders();
  if(server.hasArg("state")){
    fanManual = (server.arg("state").toInt() == 1);
    fanActive = fanAlarm || fanManual;
    digitalWrite(FAN_PIN, fanActive ? HIGH : LOW);
  }
  server.send(200, "application/json",
    String("{\"fan\":") + String(fanActive?1:0) +
    ",\"fanAlarm\":"+String(fanAlarm?1:0)+
    ",\"fanManual\":"+String(fanManual?1:0)+"}");
}
#endif // !WOKWI_SIMULATION

// ============ SETUP ============
void setup() {
  Serial.begin(115200);
  delay(500);

  pinMode(RED_LED,    OUTPUT); pinMode(YELLOW_LED, OUTPUT);
  pinMode(GREEN_LED,  OUTPUT); pinMode(BUZZER_PIN,  OUTPUT);
  pinMode(FAN_PIN,    OUTPUT); pinMode(CALIB_BUTTON, INPUT_PULLUP);

  // Safe default state at boot
  digitalWrite(GREEN_LED,  LOW);
  digitalWrite(YELLOW_LED, LOW);
  digitalWrite(RED_LED,    LOW);
  digitalWrite(BUZZER_PIN, HIGH); // HIGH = off (active low)
  digitalWrite(FAN_PIN,    LOW);

  for(int i=0;i<VOTE_SIZE;i++) voteBuffer[i]=OUT_CLEAN;

#ifdef WOKWI_SIMULATION
  // --- SIMULATION SETUP ---
  Wire.begin(21, 22);
  delay(100);

  bool oledOk = oled.begin(SSD1306_SWITCHCAPVCC, 0x3C);
  if(oledOk) {
    oled.clearDisplay();
    oled.setTextColor(OLED_WHITE);
    oled.setTextSize(1);
    oled.setCursor(0, 0);
    oled.println(F("GAS DETECTOR AI v4"));
    oled.println(F("  Wokwi Simulation"));
    oled.println(F(""));
    oled.println(F("Calibrating..."));
    oled.println(F("Please wait 6s"));
    oled.display();
  } else {
    Serial.println(F("OLED INIT FAILED"));
  }

  bme.begin(0x77);
  runCalibration();
  Serial.println(F("=== Simulation Ready! Adjust pots to test. ==="));

#else
  // --- REAL HARDWARE SETUP ---
  if(!oled.begin(0x3C, true)) {
    Serial.println(F("OLED Fail!"));
  } else {
    oled.clearDisplay(); oled.setTextColor(OLED_WHITE);
    oled.setTextSize(1); oled.setCursor(0,10);
    oled.println(F("NEURAL NET v4"));
    oled.println(F("+ Web Dashboard"));
    oled.println(F("Connecting WiFi...")); oled.display();
  }

  if(!bme.begin(0x77)) { Serial.println(F("BME680 Fail!")); }
  else {
    bme.setTemperatureOversampling(BME680_OS_8X);
    bme.setHumidityOversampling(BME680_OS_2X);
    bme.setPressureOversampling(BME680_OS_4X);
    bme.setIIRFilterSize(BME680_FILTER_SIZE_3);
    bme.setGasHeater(320, 150);
  }

  WiFi.mode(WIFI_STA);
  WiFi.begin(WIFI_SSID, WIFI_PASS);
  Serial.print(F("Connecting to WiFi"));
  int attempts = 0;
  while (WiFi.status() != WL_CONNECTED && attempts < 20) {
    delay(500); Serial.print("."); attempts++;
  }

  if (WiFi.status() == WL_CONNECTED) {
    Serial.println(); Serial.print(F("Connected! IP: "));
    Serial.println(WiFi.localIP()); apMode = false;
  } else {
    Serial.println(F("\nWiFi failed. Starting AP..."));
    WiFi.mode(WIFI_AP);
    WiFi.softAP("GasDetector", "12345678");
    Serial.print(F("AP IP: ")); Serial.println(WiFi.softAPIP());
    apMode = true;
  }

  server.on("/",          handleRoot);
  server.on("/data",      handleData);
  server.on("/api/data",  handleData);
  server.on("/api/fan",   handleFanControl);
  server.onNotFound([](){
    if(server.method()==HTTP_OPTIONS) handleOptions();
    else server.send(404, "text/plain", "Not found");
  });
  server.begin();
  Serial.println(F("Web server started!"));

  oled.clearDisplay(); oled.setCursor(0,0);
  oled.println(apMode ? F("AP: GasDetector") : F("WiFi Connected!"));
  oled.print(F("IP: "));
  oled.println(apMode ? WiFi.softAPIP() : WiFi.localIP());
  oled.println(F("Open in browser")); oled.display();
  delay(3000);

  runCalibration();
  Serial.println(F("=== ESP32 Neural Gas Detector v4 ==="));
#endif
}

// ============ MAIN LOOP ============
void loop() {
#ifndef WOKWI_SIMULATION
  server.handleClient();
#endif

  // Calibration button handling
  if(digitalRead(CALIB_BUTTON)==LOW){
    if(!btnPressed){btnStart=millis();btnPressed=true;}
    if(millis()-btnStart>2000&&btnPressed){
      csvMode=!csvMode; btnPressed=false;
      delay(500);
    }
  } else {
    if(btnPressed && millis()-btnStart<2000) runCalibration();
    btnPressed=false;
  }

  if(!bme.performReading()) return;
  float t=bme.temperature, h=bme.humidity;
  g_temp=t; g_hum=h;
  bme_hum_baseline=0.998f*bme_hum_baseline+0.002f*h;

  float hum_offset=h-bme_hum_baseline;
  float bme_hum_comp=1.0f+0.008f*hum_offset;
  float bme_gas_compensated=bme.gas_resistance*bme_hum_comp;
  float bme_rat=bme_gas_baseline/bme_gas_compensated;

  float hum_spike=max(0.0f,hum_offset);
  float hum_deviation=constrain(hum_spike/10.0f,0.0f,1.0f);
  hum_damper=constrain(1.0f-(hum_spike/5.0f),0.0f,1.0f);
  float bme_hum_corr=constrain(hum_deviation*2.0f,0.0f,1.0f);

  float r2_raw=getRs(analogRead(MQ2_PIN)), r7_raw=getRs(analogRead(MQ7_PIN));
  float innov2=fabsf(r2_raw-mq2_Rs_f), innov7=fabsf(r7_raw-mq7_Rs_f);
  mq2_meas_noise=0.9f*mq2_meas_noise+0.1f*innov2;
  mq7_meas_noise=0.9f*mq7_meas_noise+0.1f*innov7;
  float a2=constrain(0.12f/(1.0f+mq2_meas_noise*3.0f),0.02f,0.12f);
  float a7=constrain(0.12f/(1.0f+mq7_meas_noise*3.0f),0.02f,0.12f);
  mq2_Rs_f=a2*r2_raw+(1.0f-a2)*mq2_Rs_f;
  mq7_Rs_f=a7*r7_raw+(1.0f-a7)*mq7_Rs_f;

  float cf=getCompFactor(t,h);
  float ratio2=(mq2_Rs_f/cf)/mq2_Ro, ratio7=(mq7_Rs_f/cf)/mq7_Ro;
  float d2=prev_r2-ratio2, d7=prev_r7-ratio7, dh=h-prev_hum;
  prev_r2=ratio2; prev_r7=ratio7; prev_hum=h;

  float mq2_dev=constrain(1.0f-ratio2,-0.5f,1.0f)*hum_damper;
  float mq7_dev=constrain(1.0f-ratio7,-0.5f,1.0f)*hum_damper;
  float sync_f=0.0f;
  if(d2>0.005f&&d7>0.005f){float mn=min(d2,d7),mx2=max(d2,d7);if(mx2>0.001f)sync_f=mn/mx2;}
  float dev=fabsf(ratio2-1.0f)+fabsf(d2*5.0f);
  volatility=0.85f*volatility+0.15f*dev;

  float inp[NN_IN]={mq2_dev,mq7_dev,constrain(bme_rat-1.0f,-0.5f,4.0f),
    constrain((t-10.0f)/40.0f,0.0f,1.0f),constrain(h/100.0f,0.0f,1.0f),
    constrain(d2*10.0f,-1.0f,1.0f),constrain(d7*10.0f,-1.0f,1.0f),
    constrain(dh/5.0f,-1.0f,1.0f),constrain(sync_f,0.0f,1.0f),
    constrain(volatility,0.0f,1.0f),hum_deviation,bme_hum_corr};

  nn_forward(inp,nn_out); nn_pred=nn_classify(nn_out);
  float dh_n=constrain(dh/5.0f,-1.0f,1.0f);
  rule_pred=rule_classify(hum_deviation,sync_f,dh_n,mq2_dev,mq7_dev,bme_hum_corr,volatility);
  int fused=ensemble_fuse(nn_pred,rule_pred);

  voteBuffer[voteIdx]=fused; voteIdx=(voteIdx+1)%VOTE_SIZE;
  if(voteIdx==0) voteFull=true;
  voted_pred=getMajorityVote();

  if(voted_pred==OUT_CLEAN&&nn_out[OUT_CLEAN]>0.85f&&nn_out[OUT_CLEAN]<0.95f) b2[OUT_CLEAN]+=0.001f;
  if(hum_spike>8.0f) voted_pred=OUT_FALSE;

  int lpg=0,co=0;
  if(voted_pred==OUT_LPG||voted_pred==OUT_SMOKE){if(ratio2<0.75f)lpg=(int)((0.75f-ratio2)*5000.0f);}
  if(voted_pred==OUT_CO ||voted_pred==OUT_SMOKE){if(ratio7<0.75f)co=(int)((0.75f-ratio7)*5000.0f);}
  if(voted_pred==OUT_CLEAN&&nn_out[OUT_CLEAN]<0.55f){
    if(ratio2<0.55f)lpg=(int)((0.55f-ratio2)*2000.0f);
    if(ratio7<0.55f)co=(int)((0.55f-ratio7)*2000.0f);
  }
  lpg=constrain(lpg,0,9999); co=constrain(co,0,9999);
  int smoke=(int)(lpg*0.7f), methane=(int)(lpg*0.55f);
  g_lpg=lpg; g_co=co; g_smoke=smoke; g_methane=methane;

  if(bme_gas_compensated>bme_gas_baseline)
    bme_gas_baseline=(0.995f*bme_gas_baseline)+(0.005f*bme_gas_compensated);
  float cur_rat=bme_gas_baseline/bme_gas_compensated;
  int aqi=(int)(powf(cur_rat,2.0f)*25.0f)+(lpg/20)+(co/15);
  aqi=constrain(aqi,10,500); g_aqi=aqi;

  int calcLvl=0;
  if(voted_pred!=OUT_FALSE&&voted_pred!=OUT_CLEAN){
    float gc=constrain(1.0f-nn_out[OUT_CLEAN]-nn_out[OUT_FALSE],0.0f,1.0f);
    if(gc>0.7f&&(lpg>1000||co>800||aqi>250))  calcLvl=3;
    else if(gc>0.5f&&(lpg>400||co>300||aqi>100)) calcLvl=2;
    else if(gc>0.3f&&(lpg>100||co>80 ||aqi>45))  calcLvl=1;
  }

  if(calcLvl!=pendingAlarmLevel){pendingAlarmLevel=calcLvl;alarmDebounceTimer=millis();}
  if(millis()-alarmDebounceTimer>3000) currentAlarmLevel=pendingAlarmLevel;
  if(calcLvl<currentAlarmLevel&&nn_out[OUT_CLEAN]>0.6f) currentAlarmLevel=calcLvl;

  updateAlerts(currentAlarmLevel);
  updateDisplay(lpg,smoke,co,aqi,t,h,currentAlarmLevel);

  delay(300);
}

// ============ CALIBRATION ============
void runCalibration(){
  oled.clearDisplay(); oled.setCursor(0,5);
  oled.println(F("CALIBRATING v4"));
  oled.println(F("Keep air clean..."));
  oled.display();

  float s2=0,s7=0,bg=0,hs=0,ts=0;
  for(int i=0;i<40;i++){
    bme.performReading();
    s2+=getRs(analogRead(MQ2_PIN)); s7+=getRs(analogRead(MQ7_PIN));
    bg+=bme.gas_resistance; hs+=bme.humidity; ts+=bme.temperature;
    oled.fillRect(0,50,i*3,5,OLED_WHITE); oled.display();
    delay(150);
  }
  float ta=ts/40.0f, ha=hs/40.0f, cf=getCompFactor(ta,ha);
  mq2_Ro=(s2/40.0f)/cf; mq7_Ro=(s7/40.0f)/cf;
  mq2_Rs_f=mq2_Ro*cf;   mq7_Rs_f=mq7_Ro*cf;
  bme_gas_baseline=(bg/40.0f)*0.90f; bme_hum_baseline=ha;
  prev_r2=1.0f; prev_r7=1.0f; prev_hum=ha;
  volatility=0; mq2_meas_noise=0.5f; mq7_meas_noise=0.5f;
  for(int i=0;i<VOTE_SIZE;i++) voteBuffer[i]=OUT_CLEAN;
  voteIdx=0; voteFull=false;
  float ti[NN_IN]={0,0,0,(ta-10.0f)/40.0f,ha/100.0f,0,0,0,0,0,0,0};
  float to[NN_OUT];
  for(int iter=0;iter<5;iter++){nn_forward(ti,to);if(to[OUT_CLEAN]<0.85f)b2[OUT_CLEAN]+=0.5f;else break;}
  Serial.println(F("--- Calibration Complete ---"));
}

// ============ ALERTS ============
void updateAlerts(int level){
  fanAlarm  = (level >= 2);
  fanActive = fanAlarm || fanManual;
  digitalWrite(FAN_PIN, fanActive ? HIGH : LOW);

  if(level==0){
    digitalWrite(GREEN_LED, HIGH); digitalWrite(YELLOW_LED, LOW);
    digitalWrite(RED_LED,   LOW);  digitalWrite(BUZZER_PIN, HIGH);
  } else if(level==1){
    digitalWrite(GREEN_LED, LOW);  digitalWrite(YELLOW_LED, HIGH);
    digitalWrite(RED_LED,   LOW);  digitalWrite(BUZZER_PIN, HIGH);
  } else if(level==2){
    digitalWrite(GREEN_LED, LOW);  digitalWrite(YELLOW_LED, LOW);
    digitalWrite(RED_LED,   HIGH); digitalWrite(BUZZER_PIN, LOW);
  } else {
    digitalWrite(GREEN_LED, LOW);  digitalWrite(YELLOW_LED, LOW);
    bool bk=(millis()/200)%2;
    digitalWrite(RED_LED, bk);     digitalWrite(BUZZER_PIN, bk?LOW:HIGH);
  }
}

// ============ DISPLAY ============
void updateDisplay(int l,int s,int c,int a,float t,float h,int lvl){
  oled.clearDisplay(); oled.setCursor(0,0);
  const char* lbl[]={"CLEAN","LPG","CO","SMOKE","FLTR"};

  if(voted_pred==OUT_FALSE){
    oled.print(F("AI:FILTERED "));
    oled.print((int)(nn_out[OUT_FALSE]*100)); oled.print(F("%"));
  } else if(lvl==0){
    oled.print(F("AI:CLEAN "));
    oled.print((int)(nn_out[OUT_CLEAN]*100)); oled.print(F("%"));
  } else if(lvl==1) oled.print(F("AI: WARNING"));
  else if(lvl==2)   oled.print(F("AI: HIGH GAS"));
  else              oled.print(F("AI: !!DANGER!!"));

  oled.drawFastHLine(0,10,128,OLED_WHITE);
  oled.setCursor(0,14);
  oled.print(F("AQI:")); oled.print(a);
  oled.print(F(" LPG:")); oled.println(l);
  oled.print(F("Smk:")); oled.print(s);
  oled.print(F(" CO:")); oled.println(c);
  oled.setCursor(0,34);
  oled.print(F("NN:")); oled.print(lbl[nn_pred]);
  oled.print(F(" R:")); oled.println(lbl[rule_pred]);
  oled.print(F(" C:")); oled.print((int)(nn_out[0]*100));
  oled.print(F(" L:")); oled.print((int)(nn_out[1]*100));
  oled.print(F(" F:")); oled.println((int)(nn_out[4]*100));
  oled.drawFastHLine(0,52,128,OLED_WHITE);
  oled.setCursor(0,56);
  oled.print(t,1); oled.print(F("C "));
  oled.print((int)h); oled.print(F("%"));
  oled.display();
}
