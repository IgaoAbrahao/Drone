// =====================================================================
// Rádio DIY — firmware v0.2 — Etapa 1 (conclusão): sticks -> valores CRSF
//
// O que este código faz:
//   1. Lê os 4 eixos dos 2 joysticks KY-023 (ADC do ESP32, 0..4095).
//   2. Corrige o sentido dos eixos Y (nos seus joysticks, "cima" dava 0).
//   3. Mede o centro de cada eixo ao ligar (o ADC do ESP32 não é linear:
//      o meio físico lê ~1820, e não 2048).
//   4. Converte para a faixa CRSF: 172 (mín) / 992 (centro) / 1811 (máx),
//      com zona morta no centro.
//   5. Mostra na serial os 4 canais já no formato que o Betaflight espera.
//
// Ainda NÃO envia CRSF para o módulo (isso é a Etapa 2).
// =====================================================================
#include <Arduino.h>

// ---------------------------------------------------------------------
// Alimentação dos joysticks
// O pino 3V3 do ESP32 ficou inacessível na protoboard, então o GPIO27 em
// HIGH faz o papel de fonte de 3,3 V (consome ~1,3 mA, bem abaixo do limite
// de ~40 mA do pino). Solução SÓ para teste; no rádio final usa-se o 3V3.
// ---------------------------------------------------------------------
const int PIN_FONTE_JOYSTICKS = 27;

// ---------------------------------------------------------------------
// Eixos. Usamos GPIO32–39 porque são ADC1 (funciona com Wi-Fi/BT ligados;
// o ADC2 não funciona quando o Wi-Fi está ativo).
// ---------------------------------------------------------------------
const int NUM_EIXOS = 4;
const int PINOS[NUM_EIXOS]      = {34, 35, 32, 33};
const char* NOMES[NUM_EIXOS]    = {"J1x", "J1y", "J2x", "J2y"};

// Medido por você: nos eixos Y, cima = 0 e baixo = 4095. O padrão de rádio
// exige cima = valor ALTO, então esses dois são invertidos.
const bool INVERTIDO[NUM_EIXOS] = {false, true, false, true};

// ---------------------------------------------------------------------
// Qual eixo vai para qual função (Mode 2: stick esquerdo = throttle/yaw,
// direito = pitch/roll). Se o seu J1 for o stick DIREITO, ou se quiser
// Mode 1, é só trocar estes quatro números — o resto do código não muda.
// Índices: 0=J1x, 1=J1y, 2=J2x, 3=J2y
// ---------------------------------------------------------------------
const int EIXO_ROLL     = 2;   // J2x
const int EIXO_PITCH    = 3;   // J2y
const int EIXO_THROTTLE = 1;   // J1y
const int EIXO_YAW      = 0;   // J1x

// ---------------------------------------------------------------------
// Constantes de conversão
// ---------------------------------------------------------------------
const int AMOSTRAS    = 16;     // média de várias leituras: reduz o ruído do ADC
const int ADC_MAX     = 4095;   // 12 bits
const int CRSF_MIN    = 172;    // valores fixos do protocolo CRSF
const int CRSF_MID    = 992;
const int CRSF_MAX    = 1811;
const int ZONA_MORTA  = 40;     // ±40 contagens ao redor do centro viram "parado"
                                // (absorve ruído e folga do potenciômetro)
const int MARGEM_FIM  = 100;    // o ADC satura perto de 0 e 4095; tratamos esses
                                // 100 últimos como "fim de curso" para que o valor
                                // CRSF máximo seja realmente alcançável
const int CENTRO_PADRAO = 1820; // usado se a medição do centro parecer errada

int centro[NUM_EIXOS];          // centro medido de cada eixo (já após inversão)

// Lê um eixo (média de AMOSTRAS leituras) e já aplica a inversão.
// Invertemos o valor BRUTO (4095 - v) para que, a partir daqui, todo o resto
// do código trate "mais alto = cima/direita" sem casos especiais.
int lerEixo(int i) {
  uint32_t soma = 0;
  for (int k = 0; k < AMOSTRAS; k++) soma += analogRead(PINOS[i]);
  int v = soma / AMOSTRAS;
  return INVERTIDO[i] ? (ADC_MAX - v) : v;
}

// Mede o centro de cada eixo ao ligar, com os sticks SOLTOS.
// Por que medir em vez de fixar um número: cada potenciômetro tem seu centro
// (você viu 1838, 1827, 1808, 1820) e isso muda um pouco com a montagem.
void medirCentros() {
  for (int i = 0; i < NUM_EIXOS; i++) {
    uint32_t soma = 0;
    for (int k = 0; k < 64; k++) { soma += lerEixo(i); delay(3); }
    int c = soma / 64;

    // Proteção: se alguém estava segurando o stick ao ligar, o centro sai
    // absurdo. Nesse caso volta ao valor padrão (também invertido se for o caso).
    int padrao = INVERTIDO[i] ? (ADC_MAX - CENTRO_PADRAO) : CENTRO_PADRAO;
    if (c < 1500 || c > 2600) c = padrao;
    centro[i] = c;
  }
}

// Converte uma leitura (0..4095, já com sentido correto) para 172..1811.
//
// Por que DOIS trechos (acima e abaixo do centro) e não uma regra de três só:
// o centro está em ~1820, e não no meio de 0..4095 (2048). Os dois lados têm
// cursos diferentes (~1700 contagens para baixo, ~2100 para cima). Se usássemos
// uma conversão única, o stick chegaria ao máximo antes de chegar ao mínimo.
// Tratando cada lado separadamente, ambos vão de 992 até a ponta do CRSF.
int converter(int v, int c) {
  int d = v - c;                         // distância ao centro
  if (abs(d) <= ZONA_MORTA) return CRSF_MID;

  float saida;
  if (d > 0) {
    // trecho de cima/direita: de (c + zona morta) até (4095 - margem)
    float alcance = (ADC_MAX - MARGEM_FIM) - (c + ZONA_MORTA);
    saida = CRSF_MID + (float)(d - ZONA_MORTA) / alcance * (CRSF_MAX - CRSF_MID);
  } else {
    // trecho de baixo/esquerda: de (c - zona morta) até (0 + margem)
    float alcance = (c - ZONA_MORTA) - MARGEM_FIM;
    saida = CRSF_MID - (float)(-d - ZONA_MORTA) / alcance * (CRSF_MID - CRSF_MIN);
  }
  // constrain: garante que nunca passa de 172..1811 (o CRSF não aceita fora disso)
  return constrain((int)saida, CRSF_MIN, CRSF_MAX);
}

void setup() {
  Serial.begin(115200);

  pinMode(PIN_FONTE_JOYSTICKS, OUTPUT);
  digitalWrite(PIN_FONTE_JOYSTICKS, HIGH);  // liga a fonte ANTES de ler
  delay(300);                               // deixa a tensão estabilizar

  analogReadResolution(12);
  analogSetAttenuation(ADC_11db);           // faixa de leitura até ~3,3 V

  Serial.println();
  Serial.println("Solte os sticks: medindo o centro...");
  medirCentros();

  Serial.print("Centros: ");
  for (int i = 0; i < NUM_EIXOS; i++) Serial.printf("%s=%d ", NOMES[i], centro[i]);
  Serial.println();
  Serial.println("Canais CRSF (ordem AETR): Roll Pitch Throttle Yaw");
}

void loop() {
  static uint32_t ultimoPrint = 0;

  // Converte todos os eixos
  int crsf[NUM_EIXOS];
  for (int i = 0; i < NUM_EIXOS; i++) {
    crsf[i] = converter(lerEixo(i), centro[i]);
  }

  // Imprime a cada 100 ms (imprimir a cada volta travaria o loop)
  uint32_t agora = millis();
  if (agora - ultimoPrint >= 100) {
    ultimoPrint = agora;
    Serial.printf("R=%4d  P=%4d  T=%4d  Y=%4d\n",
                  crsf[EIXO_ROLL], crsf[EIXO_PITCH],
                  crsf[EIXO_THROTTLE], crsf[EIXO_YAW]);
  }
}