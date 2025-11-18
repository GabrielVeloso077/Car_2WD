// Controle do motor direito (L298N) + contagem de pulsos do encoder
// Medição em pulsos/ms

// ==== Encoder ====
const int pinoEncoder = 34;  // sinal do encoder

// ==== Motor (L298N) ====
const int ENB = 25;  // pino PWM do motor direito
const int IN3 = 26;  // direção A
const int IN4 = 27;  // direção B
int pwmMotor = 200;  // valor PWM (0–255)

volatile unsigned long contadorPulsos = 0;
const int PINO_ENCODER = 34;

const unsigned long STEP_MS = 10;  // passo de atualização (mais pontos)
const int BUCKETS = 15;            // 10 * 10 ms = 100 ms de janela
unsigned int ring[BUCKETS] = { 0 };
int idx = 0;

unsigned long t_last = 0;

void IRAM_ATTR contarPulso() {
  contadorPulsos++;
}

void setup() {
  Serial.begin(115200);
  pinMode(PINO_ENCODER, INPUT_PULLUP);
  attachInterrupt(digitalPinToInterrupt(PINO_ENCODER), contarPulso, RISING);
  Serial.println("Encoder com janela deslizante: 100 ms (update 10 ms)");
  t_last = millis();

  // Motor
  pinMode(ENB, OUTPUT);
  pinMode(IN3, OUTPUT);
  pinMode(IN4, OUTPUT);

  // Sentido horário
  digitalWrite(IN3, HIGH);
  digitalWrite(IN4, LOW);

  // Define PWM
  analogWrite(ENB, pwmMotor);

  Serial.println("Motor direito ligado. Contando pulsos...");
}

void loop() {
  unsigned long agora = millis();
  if (agora - t_last >= STEP_MS) {
    unsigned long dt = agora - t_last;  // ~10 ms
    t_last = agora;

    // Captura pulsos do sub-intervalo
    noInterrupts();
    unsigned long p = contadorPulsos;
    contadorPulsos = 0;
    interrupts();

    // Atualiza ring buffer
    ring[idx] = (unsigned int)p;
    idx = (idx + 1) % BUCKETS;

    // Soma última janela (BUCKETS * STEP_MS = 100 ms)
    unsigned long soma = 0;
    for (int i = 0; i < BUCKETS; i++) soma += ring[i];

    float janela_ms = (float)BUCKETS * (float)STEP_MS;  // 100 ms
    float pulsos_por_ms = (janela_ms > 0) ? ((float)soma / janela_ms) : 0.0f;
    if (pulsos_por_ms != 0.00) {
      Serial.print(agora);
      Serial.print(",");
      Serial.print("0.200");
      Serial.print(",");
      Serial.println(pulsos_por_ms, 5);
    }
  }
}