/*
 * ESP32 + L298N + Encoders (Eletrogate - D0)
 * Wi-Fi AP com página de controle:
 * - Ajuste independente de PWM% (0..100) por roda
 * - Botões: Start (frente 2s), Ré (trás 2s), Stop
 * - Telemetria em tempo real (100 ms): pulses, giros, PPS, RPM
 * - Log CSV em SPIFFS a cada requisição de /telemetry:
 *     pwm_esq,pwm_dir,rpm_esq,rpm_dir,pulsos_esq,pulsos_dir
 * - Endpoints: /, /start, /reverse, /stop, /telemetry, /csv, /reset_csv
 */

#include <WiFi.h>
#include <WebServer.h>
#include <SPIFFS.h>

// ======= Pinos L298N =======
#define ENA 25
#define IN1 26
#define IN2 27
#define ENB 14
#define IN3 12
#define IN4 13

// ======= Encoders (D0 digital) =======
#define ENC_LEFT_PIN   34
#define ENC_RIGHT_PIN  35

// ======= Constantes do encoder/telemetria =======
const int    PPR = 20;                 // 20 furos (1 pulso por furo, borda RISING)
const uint32_t TELEMETRY_DT_MS = 100;  // 100 ms = 10 Hz (rápido e estável)

// ======= PWM (LEDC) =======
const int PWM_FREQ_HZ  = 20000;  // 20 kHz
const int PWM_RES_BITS = 8;      // duty 0..255
const int CH_A = 0;              // ENA
const int CH_B = 1;              // ENB

// ======= Wi-Fi AP =======
const char* AP_SSID = "Car-ESP32";
const char* AP_PASS = "12345678";

// ======= HTTP =======
WebServer server(80);

// ======= Estado =======
enum MoveState { IDLE = 0, FORWARD_2S, REVERSE_2S };
MoveState moveState = IDLE;
unsigned long actionStartMs = 0;
const unsigned long ACTION_DURATION_MS = 2000;

// PWM alvo (0..100)
volatile int pctLeft  = 50;
volatile int pctRight = 50;

// Contadores de pulsos (ISR)
volatile uint32_t pulsesLeft  = 0;
volatile uint32_t pulsesRight = 0;

// Amostras para RPM
uint32_t lastPulsesLeft  = 0;
uint32_t lastPulsesRight = 0;
unsigned long lastTelemMs = 0;

// Calculados (telemetria)
float ppsLeft=0,  ppsRight=0;       // pulses/s
float rpmLeft=0,  rpmRight=0;       // rpm
float revLeft=0,  revRight=0;       // giros acumulados

// ======= Helpers =======
int pctToDuty(int pct) {
  pct = constrain(pct, 0, 100);
  return map(pct, 0, 100, 0, 255);
}

void applyPWM(int pctL, int pctR) {
  ledcWrite(CH_A, pctToDuty(pctL));
  ledcWrite(CH_B, pctToDuty(pctR));
}

void setDirForward() {
  digitalWrite(IN1, LOW);  digitalWrite(IN2, HIGH);
  digitalWrite(IN3, LOW);  digitalWrite(IN4, HIGH);
}

void setDirReverse() {
  digitalWrite(IN1, HIGH); digitalWrite(IN2, LOW);
  digitalWrite(IN3, HIGH); digitalWrite(IN4, LOW);
}

void stopMotors() {
  ledcWrite(CH_A, 0);
  ledcWrite(CH_B, 0);
}

// ======= ISRs =======
void IRAM_ATTR encLeftISR()  { pulsesLeft++;  }
void IRAM_ATTR encRightISR() { pulsesRight++; }

// ======= HTML (UI) com gráfico (canvas) e polling 100 ms =======
const char* INDEX_HTML = R"HTML(
<!doctype html>
<html lang="pt-br">
<head>
<meta charset="utf-8">
<title>Car ESP32 + Encoders</title>
<meta name="viewport" content="width=device-width, initial-scale=1">
<style>
:root { font-family: system-ui, Arial, sans-serif; }
body { margin: 24px; }
.card { max-width: 880px; margin: auto; padding: 16px 20px; border: 1px solid #ddd; border-radius: 16px; box-shadow: 0 4px 14px rgba(0,0,0,.06); }
h1 { font-size: 1.25rem; margin: 0 0 8px; }
.row { display: grid; grid-template-columns: 1fr 1fr; gap: 12px; margin-top: 12px; }
.field { display: flex; flex-direction: column; gap: 6px; }
input[type=number], input[type=range] { width: 100%; }
.btns { display: grid; grid-template-columns: repeat(4,1fr); gap: 12px; margin-top: 16px; }
button { padding: 12px 10px; border-radius: 12px; border: 1px solid #ccc; background: #f7f7f7; font-weight: 600; cursor: pointer; }
button:active { transform: translateY(1px); }
.grid3 { display:grid; grid-template-columns: repeat(3,1fr); gap:12px; margin-top:14px;}
.tile { padding:10px 12px; border:1px dashed #cfd3d7; border-radius:12px; background:#fafafa;}
.kv { font-size:.92rem; line-height:1.4; }
.kv b { font-variant-numeric: tabular-nums; }
.badge { display:inline-block; padding:2px 8px; border-radius:999px; background:#eef; color:#223; font-size:.8rem; font-weight:600; margin-left:6px; }
.muted { color:#666; font-size:.9rem; margin-top:10px; }
canvas { width:100%; height:280px; border:1px solid #ddd; border-radius:12px; background:#fff; }
.toolbar { display:flex; gap:12px; align-items:center; margin-top:12px;}
a.btnlink { display:inline-block; padding:10px 12px; border-radius:12px; border:1px solid #ccc; text-decoration:none; color:#111; background:#f7f7f7; font-weight:600; }
</style>
</head>
<body>
<div class="card">
  <h1>Car ESP32 <span class="badge">AP</span> <span class="badge">Encoders</span></h1>
  <p class="muted">Ajuste o “RPM” (PWM%) e acione Start/Ré (2s). Telemetria e gráfico em tempo real, log CSV automático.</p>

  <div class="row">
    <div class="field">
      <label for="leftPct">Roda Esquerda (0–100%)</label>
      <input id="leftPct" type="range" min="0" max="100" value="50" oninput="leftNum.value=this.value">
      <input id="leftNum" type="number" min="0" max="100" value="50" oninput="leftPct.value=this.value">
    </div>
    <div class="field">
      <label for="rightPct">Roda Direita (0–100%)</label>
      <input id="rightPct" type="range" min="0" max="100" value="50" oninput="rightNum.value=this.value">
      <input id="rightNum" type="number" min="0" max="100" value="50" oninput="rightPct.value=this.value">
    </div>
  </div>

  <div class="btns">
    <button onclick="send('start')">Start (2s)</button>
    <button onclick="send('reverse')">Ré (2s)</button>
    <button onclick="send('stop')">Stop</button>
    <a class="btnlink" href="/csv">Baixar CSV</a>
  </div>

  <div class="toolbar">
    <a class="btnlink" href="/reset_csv" onclick="return confirm('Zerar log.csv?')">Zerar CSV</a>
    <span id="status" class="muted"></span>
  </div>

  <div class="grid3">
    <div class="tile kv">
      <div><b>Esq Pulses:</b> <span id="lp">0</span></div>
      <div><b>Esq Giros:</b> <span id="lr">0.00</span></div>
      <div><b>Esq PPS:</b> <span id="lps">0.0</span></div>
      <div><b>Esq RPM:</b> <span id="lrpm">0.0</span></div>
    </div>
    <div class="tile kv">
      <div><b>Dir Pulses:</b> <span id="rp">0</span></div>
      <div><b>Dir Giros:</b> <span id="rr">0.00</span></div>
      <div><b>Dir PPS:</b> <span id="rps">0.0</span></div>
      <div><b>Dir RPM:</b> <span id="rrpm">0.0</span></div>
    </div>
    <div class="tile kv">
      <div><b>PWM% Esq:</b> <span id="lpct">50</span></div>
      <div><b>PWM% Dir:</b> <span id="rpct">50</span></div>
      <div><b>Estado:</b> <span id="state">IDLE</span></div>
    </div>
  </div>

  <h3 style="margin-top:18px;">Gráfico de RPM (Esq x Dir)</h3>
  <canvas id="chart" width="800" height="280"></canvas>
</div>

<script>
function clamp(x){ if(isNaN(x)) return 0; return Math.max(0, Math.min(100, x)); }
async function send(cmd){
  const l = clamp(parseInt(document.getElementById('leftPct').value));
  const r = clamp(parseInt(document.getElementById('rightPct').value));
  let url = '';
  if (cmd === 'start')   url = `/start?left=${l}&right=${r}`;
  if (cmd === 'reverse') url = `/reverse?left=${l}&right=${r}`;
  if (cmd === 'stop')    url = `/stop`;
  try {
    const res = await fetch(url);
    const txt = await res.text();
    document.getElementById('status').textContent = txt;
  } catch(e){
    document.getElementById('status').textContent = 'Erro ao enviar comando.';
  }
}

// ===== Gráfico simples sem libs externas =====
const MAX_POINTS = 300; // ~30s com dt=100ms
let dataL = [], dataR = [];
let t = 0;

const canvas = document.getElementById('chart');
const ctx = canvas.getContext('2d');

function drawChart(){
  const w = canvas.width, h = canvas.height;
  ctx.clearRect(0,0,w,h);

  // eixos
  ctx.strokeStyle = "#ccc";
  ctx.beginPath();
  ctx.moveTo(40,10); ctx.lineTo(40,h-30); ctx.lineTo(w-10,h-30);
  ctx.stroke();

  // prepara escala
  const n = Math.max(dataL.length, dataR.length);
  const maxVal = Math.max(10, ...dataL, ...dataR); // evita 0
  const yMax = Math.ceil(maxVal / 10) * 10;

  // grid horizontal
  ctx.strokeStyle = "#eee";
  for (let i=0; i<=5; i++){
    const gy = 10 + (h-40) * (i/5);
    ctx.beginPath(); ctx.moveTo(40, gy); ctx.lineTo(w-10, gy); ctx.stroke();
  }

  // labels
  ctx.fillStyle = "#444";
  ctx.font = "12px system-ui";
  ctx.fillText(`RPM (0..${yMax})`, 44, 20);

  // função p/ mapear ponto
  const xStep = (w-50) / Math.max(1, MAX_POINTS-1);
  function toXY(idx, val){
    const x = 40 + idx * xStep;
    const y = 10 + (h-40) * (1 - (val / yMax));
    return [x,y];
  }

  // série esquerda (azul padrão do canvas)
  ctx.beginPath();
  for (let i=0;i<dataL.length;i++){
    const [x,y] = toXY(i, dataL[i]);
    if (i===0) ctx.moveTo(x,y); else ctx.lineTo(x,y);
  }
  ctx.strokeStyle = "#1f77b4";
  ctx.stroke();

  // série direita (laranja)
  ctx.beginPath();
  for (let i=0;i<dataR.length;i++){
    const [x,y] = toXY(i, dataR[i]);
    if (i===0) ctx.moveTo(x,y); else ctx.lineTo(x,y);
  }
  ctx.strokeStyle = "#ff7f0e";
  ctx.stroke();

  // legenda
  ctx.fillStyle = "#1f77b4"; ctx.fillRect(w-180, 12, 12, 12);
  ctx.fillStyle = "#111"; ctx.fillText("RPM Esq", w-160, 22);
  ctx.fillStyle = "#ff7f0e"; ctx.fillRect(w-100, 12, 12, 12);
  ctx.fillStyle = "#111"; ctx.fillText("RPM Dir", w-80, 22);
}

// polling 100 ms
async function poll(){
  try {
    const res = await fetch('/telemetry');
    const j = await res.json();

    // atualiza cards
    document.getElementById('lp').textContent   = j.left.pulses;
    document.getElementById('lr').textContent   = j.left.rev.toFixed(2);
    document.getElementById('lps').textContent  = j.left.pps.toFixed(1);
    document.getElementById('lrpm').textContent = j.left.rpm.toFixed(1);

    document.getElementById('rp').textContent   = j.right.pulses;
    document.getElementById('rr').textContent   = j.right.rev.toFixed(2);
    document.getElementById('rps').textContent  = j.right.pps.toFixed(1);
    document.getElementById('rrpm').textContent = j.right.rpm.toFixed(1);

    document.getElementById('lpct').textContent = j.pctL;
    document.getElementById('rpct').textContent = j.pctR;
    document.getElementById('state').textContent = j.state;

    // adiciona pontos ao gráfico
    dataL.push(j.left.rpm); dataR.push(j.right.rpm);
    if (dataL.length > MAX_POINTS) dataL.shift();
    if (dataR.length > MAX_POINTS) dataR.shift();
    drawChart();

  } catch(e){}
  setTimeout(poll, 100);
}
drawChart();
poll();
</script>
</body>
</html>
)HTML";

// ======= Handlers =======
void handleRoot() {
  server.send(200, "text/html", INDEX_HTML);
}

void handleStart() {
  int l = server.hasArg("left")  ? server.arg("left").toInt()  : pctLeft;
  int r = server.hasArg("right") ? server.arg("right").toInt() : pctRight;
  pctLeft  = constrain(l, 0, 100);
  pctRight = constrain(r, 0, 100);

  setDirForward();
  applyPWM(pctLeft, pctRight);

  moveState = FORWARD_2S;
  actionStartMs = millis();
  server.send(200, "text/plain", "Frente 2s…");
}

void handleReverse() {
  int l = server.hasArg("left")  ? server.arg("left").toInt()  : pctLeft;
  int r = server.hasArg("right") ? server.arg("right").toInt() : pctRight;
  pctLeft  = constrain(l, 0, 100);
  pctRight = constrain(r, 0, 100);

  setDirReverse();
  applyPWM(pctLeft, pctRight);

  moveState = REVERSE_2S;
  actionStartMs = millis();
  server.send(200, "text/plain", "Ré 2s…");
}

void handleStop() {
  moveState = IDLE;
  stopMotors();
  server.send(200, "text/plain", "Parado.");
}

// Telemetria + logging CSV
void handleTelemetry() {
  // calcula pps/rpm a cada TELEMETRY_DT_MS
  unsigned long now = millis();
  if (now - lastTelemMs >= TELEMETRY_DT_MS) {
    float dt = (now - lastTelemMs) / 1000.0f;
    if (dt <= 0) dt = TELEMETRY_DT_MS / 1000.0f;
    lastTelemMs = now;

    uint32_t curL = pulsesLeft;
    uint32_t curR = pulsesRight;

    uint32_t dL = curL - lastPulsesLeft;
    uint32_t dR = curR - lastPulsesRight;

    lastPulsesLeft  = curL;
    lastPulsesRight = curR;

    ppsLeft  = dL / dt;                   // pulses/s
    ppsRight = dR / dt;

    rpmLeft  = (ppsLeft  * 60.0f) / PPR;  // rpm
    rpmRight = (ppsRight * 60.0f) / PPR;

    revLeft  = curL / (float)PPR;
    revRight = curR / (float)PPR;

    // ---- Append CSV (pwm_esq,pwm_dir,rpm_esq,rpm_dir,pulsos_esq,pulsos_dir)
    File f = SPIFFS.open("/log.csv", FILE_APPEND);
    if (f) {
      // use ponto como separador decimal e dots para floats
      f.printf("%d,%d,%.3f,%.3f,%u,%u\n",
               pctLeft, pctRight, rpmLeft, rpmRight, curL, curR);
      f.close();
    }
  }

  // estado textual
  const char* st = (moveState == FORWARD_2S) ? "FORWARD"
                   : (moveState == REVERSE_2S) ? "REVERSE" : "IDLE";

  // JSON simples
  String json = "{";
  json += "\"left\":{\"pulses\":" + String(pulsesLeft) +
          ",\"rev\":" + String(revLeft, 4) +
          ",\"pps\":" + String(ppsLeft, 2) +
          ",\"rpm\":" + String(rpmLeft, 2) + "},";
  json += "\"right\":{\"pulses\":" + String(pulsesRight) +
          ",\"rev\":" + String(revRight, 4) +
          ",\"pps\":" + String(ppsRight, 2) +
          ",\"rpm\":" + String(rpmRight, 2) + "},";
  json += "\"pctL\":" + String(pctLeft) + ",";
  json += "\"pctR\":" + String(pctRight) + ",";
  json += "\"state\":\"" + String(st) + "\"}";
  server.send(200, "application/json", json);
}

void handleCSV() {
  File f = SPIFFS.open("/log.csv", FILE_READ);
  if (!f) {
    // se não existir, cria com cabeçalho e retorna vazio
    File g = SPIFFS.open("/log.csv", FILE_WRITE);
    if (g) {
      g.println("pwm_esq,pwm_dir,rpm_esq,rpm_dir,pulsos_esq,pulsos_dir");
      g.close();
    }
    f = SPIFFS.open("/log.csv", FILE_READ);
    if (!f) { server.send(500, "text/plain", "Erro ao abrir CSV."); return; }
  }
  // dica pro browser baixar
  server.sendHeader("Content-Disposition", "attachment; filename=log.csv");
  server.streamFile(f, "text/csv");
  f.close();
}

void handleResetCSV() {
  SPIFFS.remove("/log.csv");
  // re-cria com cabeçalho
  File f = SPIFFS.open("/log.csv", FILE_WRITE);
  if (f) {
    f.println("pwm_esq,pwm_dir,rpm_esq,rpm_dir,pulsos_esq,pulsos_dir");
    f.close();
  }
  server.send(200, "text/plain", "log.csv resetado.");
}

void handleNotFound() { server.send(404, "text/plain", "Not found"); }

// ======= Setup =======
void setup() {
  // Serial opcional
  // Serial.begin(115200);

  // SPIFFS
  if (!SPIFFS.begin(true)) {
    // Serial.println("SPIFFS init falhou");
  } else {
    // cria header se não existir
    if (!SPIFFS.exists("/log.csv")) {
      File f = SPIFFS.open("/log.csv", FILE_WRITE);
      if (f) {
        f.println("pwm_esq,pwm_dir,rpm_esq,rpm_dir,pulsos_esq,pulsos_dir");
        f.close();
      }
    }
  }

  // Direções
  pinMode(IN1, OUTPUT); pinMode(IN2, OUTPUT);
  pinMode(IN3, OUTPUT); pinMode(IN4, OUTPUT);

  // PWM (LEDC)
  ledcSetup(CH_A, PWM_FREQ_HZ, PWM_RES_BITS);
  ledcSetup(CH_B, PWM_FREQ_HZ, PWM_RES_BITS);
  ledcAttachPin(ENA, CH_A);
  ledcAttachPin(ENB, CH_B);
  stopMotors();

  // Encoders
  pinMode(ENC_LEFT_PIN,  INPUT);
  pinMode(ENC_RIGHT_PIN, INPUT);
  attachInterrupt(digitalPinToInterrupt(ENC_LEFT_PIN),  encLeftISR,  RISING);
  attachInterrupt(digitalPinToInterrupt(ENC_RIGHT_PIN), encRightISR, RISING);

  // Wi-Fi AP
  WiFi.mode(WIFI_AP);
  WiFi.softAP(AP_SSID, AP_PASS);
  delay(100);

  // HTTP
  server.on("/",           HTTP_GET, handleRoot);
  server.on("/start",      HTTP_GET, handleStart);
  server.on("/reverse",    HTTP_GET, handleReverse);
  server.on("/stop",       HTTP_GET, handleStop);
  server.on("/telemetry",  HTTP_GET, handleTelemetry);
  server.on("/csv",        HTTP_GET, handleCSV);
  server.on("/reset_csv",  HTTP_GET, handleResetCSV);
  server.onNotFound(handleNotFound);
  server.begin();

  lastTelemMs = millis();
  lastPulsesLeft = pulsesLeft;
  lastPulsesRight = pulsesRight;
}

// ======= Loop =======
void loop() {
  server.handleClient();

  // Máquina de estados para ações de 2s
  if (moveState == FORWARD_2S || moveState == REVERSE_2S) {
    if (millis() - actionStartMs >= ACTION_DURATION_MS) {
      moveState = IDLE;
      stopMotors();
    }
  }
}
