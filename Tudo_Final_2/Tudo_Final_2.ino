#include <WiFi.h>
#include <WebServer.h>

// =====================================================================
// ======================= ACCESS POINT ================================
// =====================================================================
const char* AP_SSID = "Car_2WD";
const char* AP_PASS = "12345678";

WebServer server(80);

// =====================================================================
// ======================== ESTADOS DO CONTROLE ========================
// =====================================================================
bool controleHabilitado = false;
bool direcaoReversa = false;

// ======================= Página HTML =======================
const char INDEX_HTML[] PROGMEM = R"rawliteral(
<!DOCTYPE html>
<html>
<head>
<meta charset="utf-8">
<title>Car 2WD - Controle</title>
</head>
<body>

<h2>Robô 2WD - Controle de Velocidade</h2>

<button onclick="startControl('fwd')">INICIAR FRENTE</button>
<button onclick="startControl('rev')">INICIAR RÉ</button>
<button onclick="stopControl()">PARAR</button>
<button onclick="resetErr()">ZERAR ERROS</button>

<p id="status">Controle parado</p>

<h3>Referência</h3>
Ref (pulsos/ms): <input id="refP" type="number" step="0.001" value="0.100">
<button onclick="setRef()">Aplicar referência</button>
<p id="refStatus"></p>

<h3>Ganhos PI</h3>
<div>
  <h4>Roda Esquerda</h4>
  Kp_L: <input id="kpL" type="number" step="0.01" value="166.5">
  Ki_L: <input id="kiL" type="number" step="0.01" value="1388"><br>
</div>
<div>
  <h4>Roda Direita</h4>
  Kp_R: <input id="kpR" type="number" step="0.01" value="158.2">
  Ki_R: <input id="kiR" type="number" step="0.01" value="1500"><br>
</div>
<button onclick="setGains()">Aplicar ganhos</button>
<p id="gainsStatus"></p>

<h3>Velocidades / PWM</h3>
<canvas id="chart" width="1000" height="300" style="border:1px solid #000;"></canvas>

<h3>Erros integrais</h3>
<canvas id="chartErr" width="1000" height="300" style="border:1px solid #000;"></canvas>

<p id="values">Carregando...</p>

<script>
  const canvas = document.getElementById('chart');
  const ctx = canvas.getContext('2d');

  const canvasErr = document.getElementById('chartErr');
  const ctxErr = canvasErr.getContext('2d');

  const maxPoints = 200;
  const labels = [];
  const refData   = [];
  const yLData    = [];
  const pwmLData  = [];
  const yRData    = [];
  const pwmRData  = [];

  const errIntLData = [];
  const errIntRData = [];

  function startControl(dir) {
      fetch('/start?dir=' + dir);
      document.getElementById("status").innerText =
        (dir === 'rev') ? "Controle INICIADO (RÉ)" : "Controle INICIADO (FRENTE)";
  }

  function stopControl() {
      fetch('/stop');
      document.getElementById("status").innerText = "Controle PARADO";
  }

  function resetErr() {
      fetch('/reseterr');
      document.getElementById("status").innerText = "Erros integrais zerados!";
  }

  function setGains() {
      const kpL = document.getElementById('kpL').value;
      const kiL = document.getElementById('kiL').value;
      const kpR = document.getElementById('kpR').value;
      const kiR = document.getElementById('kiR').value;

      const url = `/setgains?KpL=${kpL}&KiL=${kiL}&KpR=${kpR}&KiR=${kiR}`;
      fetch(url).then(r => r.text()).then(t => {
        document.getElementById('gainsStatus').innerText = "Ganhos atualizados.";
      });
  }

  function setRef() {
      const refP = document.getElementById('refP').value;
      fetch('/setref?r=' + refP);
      document.getElementById("refStatus").innerText = "Referência aplicada!";
  }

  function addPoint(ref, yL, pwmL, yR, pwmR, errIntL, errIntR) {
    if (labels.length === 0) labels.push(0);
    else labels.push(labels[labels.length - 1] + 1);

    refData.push(ref);
    yLData.push(yL);
    pwmLData.push(pwmL);
    yRData.push(yR);
    pwmRData.push(pwmR);

    errIntLData.push(errIntL);
    errIntRData.push(errIntR);

    if (labels.length > maxPoints) {
      labels.shift();
      refData.shift(); yLData.shift(); pwmLData.shift(); yRData.shift(); pwmRData.shift();
      errIntLData.shift(); errIntRData.shift();
    }
  }

  function drawGenericChart(ctxLocal, canvasLocal, seriesList) {
    const labelsLen = labels.length;
    if (labelsLen < 2) {
      ctxLocal.clearRect(0, 0, canvasLocal.width, canvasLocal.height);
      return;
    }

    let all = [];
    for (let s of seriesList) {
      all = all.concat(s.data);
    }
    all = all.filter(v => !isNaN(v));
    if (all.length === 0) return;

    let minVal = Math.min.apply(null, all);
    let maxVal = Math.max.apply(null, all);
    if (maxVal === minVal) maxVal = minVal + 1.0;

    const margin = 30;
    const w = canvasLocal.width;
    const h = canvasLocal.height;
    const innerW = w - 2 * margin;
    const innerH = h - 2 * margin;

    ctxLocal.clearRect(0, 0, w, h);

    ctxLocal.strokeStyle = "black";
    ctxLocal.beginPath();
    ctxLocal.moveTo(margin, h - margin);
    ctxLocal.lineTo(w - margin, h - margin);
    ctxLocal.moveTo(margin, margin);
    ctxLocal.lineTo(margin, h - margin);
    ctxLocal.stroke();

    for (let s of seriesList) {
      const data = s.data;
      ctxLocal.beginPath();
      ctxLocal.strokeStyle = s.color;
      for (let i = 0; i < data.length; i++) {
        const x = margin + (i / (data.length - 1)) * innerW;
        const v = data[i];
        const y = h - margin - ((v - minVal) / (maxVal - minVal)) * innerH;
        if (i === 0) ctxLocal.moveTo(x, y);
        else ctxLocal.lineTo(x, y);
      }
      ctxLocal.stroke();
    }
  }

  function drawCharts() {
    // gráfico principal
    drawGenericChart(ctx, canvas, [
      { data: refData,  color: "red"    },
      { data: yLData,   color: "blue"   },
      { data: yRData,   color: "green"  },
      { data: pwmLData, color: "orange" },
      { data: pwmRData, color: "purple" }
    ]);

    // gráfico de erros integrais
    drawGenericChart(ctxErr, canvasErr, [
      { data: errIntLData, color: "brown"  },
      { data: errIntRData, color: "magenta"}
    ]);
  }

  async function updateData() {
    try {
      const res = await fetch('/data');
      const txt = await res.text();
      const p = txt.split(',');

      if (p.length < 7) return;

      const ref     = parseFloat(p[0]);
      const yL      = parseFloat(p[1]);
      const pwmL    = parseFloat(p[2]);
      const yR      = parseFloat(p[3]);
      const pwmR    = parseFloat(p[4]);
      const errIntL = parseFloat(p[5]);
      const errIntR = parseFloat(p[6]);

      addPoint(ref, yL, pwmL, yR, pwmR, errIntL, errIntR);
      drawCharts();

      document.getElementById('values').innerText =
        "ref="+ref.toFixed(3)+
        " | yL="+yL.toFixed(3)+
        " | yR="+yR.toFixed(3)+
        " | pwmL="+pwmL.toFixed(3)+
        " | pwmR="+pwmR.toFixed(3)+
        " | errIntL="+errIntL.toFixed(3)+
        " | errIntR="+errIntR.toFixed(3);
    } catch (e) {
      console.error(e);
    }
  }

  setInterval(updateData, 100);
</script>
</body>
</html>
)rawliteral";


// ======================= LOGICA DE CONTROLE =======================

// Ganhos motor ESQUERDO (iniciais, podem ser alterados via HTML)
float Kp_left = 166.5;
float Ki_left = 1388.0;

// Ganhos motor DIREITO (iniciais, podem ser alterados via HTML)
float Kp_right = 158.2;
float Ki_right = 1500.0;

// Referência em pulsos/ms (ajustada via /setref)
float ref = 0.1;

float erro_int_left  = 0.0;
float erro_int_right = 0.0;

#define ENA 25
#define IN1 26
#define IN2 27
#define ENB 14
#define IN3 12
#define IN4 13

#define ENC_LEFT_PIN  34
#define ENC_RIGHT_PIN 35

volatile unsigned long contadorPulsosLeft  = 0;
volatile unsigned long contadorPulsosRight = 0;

const unsigned long STEP_MS = 10;
const int BUCKETS = 15;

unsigned int ringLeft[BUCKETS]  = { 0 };
unsigned int ringRight[BUCKETS] = { 0 };

int idxB = 0;
unsigned long t_last = 0;

float g_ref, g_yL, g_pwmL, g_yR, g_pwmR;
float g_errIntL, g_errIntR;

// ======================= INTERRUPÇÕES =======================

void IRAM_ATTR contarPulsoLeft()  { contadorPulsosLeft++; }
void IRAM_ATTR contarPulsoRight() { contadorPulsosRight++; }

// ======================= HANDLERS =======================

void handleRoot() {
  server.send_P(200, "text/html", INDEX_HTML);
}

// aplica referência em pulsos/ms (sem conversão)
void handleSetRef() {
  if (server.hasArg("r")) {
    ref = server.arg("r").toFloat();
    Serial.print("Nova ref (pulsos/ms) = ");
    Serial.println(ref, 6);
  }
  server.send(200, "text/plain", "OK");
}

void handleStart() {
  String dir = "fwd";
  if (server.hasArg("dir")) {
    dir = server.arg("dir");
  }

  direcaoReversa = (dir == "rev");

  if (direcaoReversa) {
    // ré
    digitalWrite(IN1, LOW);
    digitalWrite(IN2, HIGH);
    digitalWrite(IN3, LOW);
    digitalWrite(IN4, HIGH);
  } else {
    // frente
    digitalWrite(IN1, HIGH);
    digitalWrite(IN2, LOW);
    digitalWrite(IN3, HIGH);
    digitalWrite(IN4, LOW);
  }

  // zera integradores ao iniciar
  erro_int_left  = 0.0;
  erro_int_right = 0.0;

  controleHabilitado = true;
  server.send(200, "text/plain", "OK");
}

void handleStop() {
  controleHabilitado = false;
  analogWrite(ENA, 0);
  analogWrite(ENB, 0);
  server.send(200, "text/plain", "OK");
}

void handleSetGains() {
  if (server.hasArg("KpL")) Kp_left  = server.arg("KpL").toFloat();
  if (server.hasArg("KiL")) Ki_left  = server.arg("KiL").toFloat();
  if (server.hasArg("KpR")) Kp_right = server.arg("KpR").toFloat();
  if (server.hasArg("KiR")) Ki_right = server.arg("KiR").toFloat();
  server.send(200, "text/plain", "OK");
}

void handleResetErr() {
  erro_int_left  = 0.0;
  erro_int_right = 0.0;
  server.send(200, "text/plain", "OK");
}

void handleData() {
  char buff[128];
  // ref, yL, pwmL_norm, yR, pwmR_norm, errIntL, errIntR
  snprintf(buff, sizeof(buff), "%.5f,%.5f,%.3f,%.5f,%.3f,%.5f,%.5f",
           g_ref, g_yL, g_pwmL, g_yR, g_pwmR, g_errIntL, g_errIntR);
  server.send(200, "text/plain", buff);
}

// ======================= SETUP =======================

void setup() {
  Serial.begin(115200);

  // AP MODE
  WiFi.mode(WIFI_AP);
  WiFi.softAP(AP_SSID, AP_PASS);

  Serial.print("AP iniciado. Conecte-se em: ");
  Serial.println(WiFi.softAPIP());

  // Encoders
  pinMode(ENC_LEFT_PIN, INPUT_PULLUP);
  pinMode(ENC_RIGHT_PIN, INPUT_PULLUP);

  attachInterrupt(digitalPinToInterrupt(ENC_LEFT_PIN), contarPulsoLeft, RISING);
  attachInterrupt(digitalPinToInterrupt(ENC_RIGHT_PIN), contarPulsoRight, RISING);

  // Motores
  pinMode(ENA, OUTPUT);
  pinMode(IN1, OUTPUT);
  pinMode(IN2, OUTPUT);
  pinMode(ENB, OUTPUT);
  pinMode(IN3, OUTPUT);
  pinMode(IN4, OUTPUT);

  // Direção padrão: frente
  digitalWrite(IN1, HIGH);
  digitalWrite(IN2, LOW);
  digitalWrite(IN3, HIGH);
  digitalWrite(IN4, LOW);

  // WebServer
  server.on("/",        handleRoot);
  server.on("/start",   handleStart);
  server.on("/stop",    handleStop);
  server.on("/setgains",handleSetGains);
  server.on("/data",    handleData);
  server.on("/reseterr",handleResetErr);
  server.on("/setref",  handleSetRef);

  server.begin();
  Serial.println("Servidor iniciado.");

  t_last = millis();
}

// ======================= LOOP =======================

void loop() {
  server.handleClient();

  unsigned long agora = millis();

  if (agora - t_last >= STEP_MS) {
    unsigned long dt = agora - t_last;
    t_last = agora;

    // captura pulsos
    noInterrupts();
    unsigned long pL = contadorPulsosLeft;
    unsigned long pR = contadorPulsosRight;
    contadorPulsosLeft  = 0;
    contadorPulsosRight = 0;
    interrupts();

    ringLeft[idxB]  = pL;
    ringRight[idxB] = pR;
    idxB = (idxB + 1) % BUCKETS;

    unsigned long somaL = 0, somaR = 0;
    for (int i = 0; i < BUCKETS; i++) {
      somaL += ringLeft[i];
      somaR += ringRight[i];
    }

    float janela = BUCKETS * STEP_MS;  // em ms
    float yL = somaL / janela;         // pulsos/ms
    float yR = somaR / janela;

    float pwmL = 0, pwmR = 0;

    if (controleHabilitado) {
      float eL = ref - yL;
      float eR = ref - yR;

      erro_int_left  += eL * (dt / 1000.0);
      erro_int_right += eR * (dt / 1000.0);

      pwmL = Kp_left  * eL + Ki_left  * erro_int_left;
      pwmR = Kp_right * eR + Ki_right * erro_int_right;

      if (pwmL > 255) pwmL = 255;
      if (pwmL < 0)   pwmL = 0;
      if (pwmR > 255) pwmR = 255;
      if (pwmR < 0)   pwmR = 0;

      analogWrite(ENA, pwmL);
      analogWrite(ENB, pwmR);
    }

    g_ref     = ref;
    g_yL      = yL;
    g_yR      = yR;
    g_pwmL    = pwmL / 255.0;
    g_pwmR    = pwmR / 255.0;
    g_errIntL = erro_int_left;
    g_errIntR = erro_int_right;
  }
}
