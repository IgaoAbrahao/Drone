// =====================================================================
// Rádio DIY — firmware v0.3 — Etapa 2: montar e enviar o quadro CRSF
//
// O que este código faz:
//   1. (igual à v0.2) Lê os 4 eixos dos joysticks e converte para 172..1811.
//   2. Monta o quadro CRSF de 26 bytes (16 canais) e o envia pela UART2
//      a cada 4 ms (250 quadros por segundo).
//   3. TESTE INTERNO: um jumper liga o pino TX ao pino RX do MESMO ESP32.
//      Ele lê de volta os bytes que acabou de enviar, confere o CRC e mostra
//      os canais no monitor. Assim vemos o quadro sem comprar nada.
//   4. No boot roda um AUTOTESTE: compara o quadro "tudo em 992" com o quadro
//      de referência que você calculou à mão, e o CRC de "123456789" com 0xBC.
//
// Ainda NÃO fala com o módulo ELRS (isso vem quando ele chegar).
//
// LIGAÇÃO DESTE TESTE (USB desconectado ao mexer na fiação):
//   um jumper entre D26 (TX) e D25 (RX) — são pinos vizinhos na fileira de cima.
// =====================================================================
#include <Arduino.h>
#include "crsf.h"

// ---------------------------------------------------------------------
// Joysticks (igual à v0.2)
// ---------------------------------------------------------------------
const int PIN_FONTE_JOYSTICKS = 27;   // GPIO27 = fonte de 3,3 V dos joysticks (só no teste)
const int NUM_EIXOS = 4;
const int PINOS[NUM_EIXOS]      = {34, 35, 32, 33};
const char* NOMES[NUM_EIXOS]    = {"J1x", "J1y", "J2x", "J2y"};
const bool INVERTIDO[NUM_EIXOS] = {false, true, false, true};

// Qual eixo vira qual função (Mode 2). 0=J1x, 1=J1y, 2=J2x, 3=J2y
const int EIXO_ROLL = 2, EIXO_PITCH = 3, EIXO_THROTTLE = 1, EIXO_YAW = 0;

const int AMOSTRAS = 16;
const int ADC_MAX = 4095;
const int CRSF_MIN = 172, CRSF_MID = 992, CRSF_MAX = 1811;
const int ZONA_MORTA = 40;
const int MARGEM_FIM = 100;
const int CENTRO_PADRAO = 1820;
int centro[NUM_EIXOS];

// ---------------------------------------------------------------------
// Serial do CRSF (UART2)
// Escolhemos pinos da fileira de CIMA do ESP32, que é a que dá para alcançar na
// protoboard. A UART do ESP32 aceita qualquer pino de saída (matriz de pinos).
// Evitamos D12 (afeta o boot) e D14 (emite um pulso ao ligar).
// ---------------------------------------------------------------------
const int PIN_CRSF_TX = 26;
const int PIN_CRSF_RX = 25;           // só usado no teste interno
const uint32_t BAUD_CRSF = 115200;    // primeiro teste; o módulo aceita 400000 depois
const uint32_t PERIODO_US = 4000;     // 4 ms entre quadros = 250 Hz

int lerEixo(int i) {
  uint32_t soma = 0;
  for (int k = 0; k < AMOSTRAS; k++) soma += analogRead(PINOS[i]);
  int v = soma / AMOSTRAS;
  return INVERTIDO[i] ? (ADC_MAX - v) : v;
}

void medirCentros() {
  for (int i = 0; i < NUM_EIXOS; i++) {
    uint32_t soma = 0;
    for (int k = 0; k < 64; k++) { soma += lerEixo(i); delay(3); }
    int c = soma / 64;
    int padrao = INVERTIDO[i] ? (ADC_MAX - CENTRO_PADRAO) : CENTRO_PADRAO;
    if (c < 1500 || c > 2600) c = padrao;
    centro[i] = c;
  }
}

int converter(int v, int c) {
  int d = v - c;
  if (abs(d) <= ZONA_MORTA) return CRSF_MID;
  float saida;
  if (d > 0) {
    float alcance = (ADC_MAX - MARGEM_FIM) - (c + ZONA_MORTA);
    saida = CRSF_MID + (float)(d - ZONA_MORTA) / alcance * (CRSF_MAX - CRSF_MID);
  } else {
    float alcance = (c - ZONA_MORTA) - MARGEM_FIM;
    saida = CRSF_MID - (float)(-d - ZONA_MORTA) / alcance * (CRSF_MID - CRSF_MIN);
  }
  return constrain((int)saida, CRSF_MIN, CRSF_MAX);
}

// ---------------------------------------------------------------------
// AUTOTESTE no boot.
// Por que existe: no teste interno, o mesmo código que MONTA o quadro também
// o CONFERE. Se o polinômio do CRC estivesse errado, os dois lados errariam
// igual e o teste passaria assim mesmo. Então comparamos com valores que NÃO
// vêm deste código: o quadro de referência (calculado à mão e conferido no
// crsf.py) e o valor padrão de verificação do CRC-8/DVB-S2 (0xBC).
// ---------------------------------------------------------------------
bool autoteste() {
  bool ok = true;

  // 1) CRC padrão de verificação
  uint8_t crc = crsf_crc8((const uint8_t*)"123456789", 9);
  if (crc != 0xBC) { Serial.printf("AUTOTESTE FALHOU: crc8=0x%02X (esperado 0xBC)\n", crc); ok = false; }

  // 2) Quadro de referência: 16 canais em 992 (endereço 0xEE; o CRC é o mesmo do 0xC8)
  static const uint8_t REFERENCIA[CRSF_TAM_QUADRO] = {
    0xEE, 0x18, 0x16, 0xE0, 0x03, 0x1F, 0xF8, 0xC0, 0x07, 0x3E, 0xF0, 0x81, 0x0F, 0x7C,
    0xE0, 0x03, 0x1F, 0xF8, 0xC0, 0x07, 0x3E, 0xF0, 0x81, 0x0F, 0x7C, 0xAD };
  uint16_t canais[CRSF_NUM_CANAIS];
  for (int i = 0; i < CRSF_NUM_CANAIS; i++) canais[i] = CRSF_MID;
  uint8_t quadro[CRSF_TAM_QUADRO];
  crsf_montar_quadro(canais, quadro);
  if (memcmp(quadro, REFERENCIA, CRSF_TAM_QUADRO) != 0) {
    Serial.println("AUTOTESTE FALHOU: quadro 'tudo 992' diferente da referência");
    ok = false;
  }
  if (ok) Serial.println("AUTOTESTE: ok (CRC e quadro de referência conferem)");
  return ok;
}

// ---------------------------------------------------------------------
// Leitura de volta (teste interno): remonta quadros a partir dos bytes que
// chegam no RX. O quadro começa com o byte de endereço; o 2º byte diz quantos
// bytes faltam. Quando o quadro está completo, o CRC decide se vale.
// ---------------------------------------------------------------------
uint32_t quadrosOk = 0, quadrosRuins = 0;
uint16_t ultimosCanais[CRSF_NUM_CANAIS];

void processarRecebidos() {
  static uint8_t buf[64];
  static int n = 0;
  while (Serial2.available()) {
    uint8_t b = Serial2.read();
    if (n == 0 && b != CRSF_ENDERECO_MODULO) continue;     // espera o início do quadro
    buf[n++] = b;
    if (n == 2 && (buf[1] < 2 || buf[1] > 62)) { n = 0; quadrosRuins++; continue; }  // tamanho absurdo
    if (n >= 2 && n == buf[1] + 2) {                        // quadro completo
      if (crsf_ler_quadro(buf, n, ultimosCanais)) quadrosOk++; else quadrosRuins++;
      n = 0;
    }
  }
}

void setup() {
  Serial.begin(115200);
  delay(300);
  Serial.println();
  autoteste();

  pinMode(PIN_FONTE_JOYSTICKS, OUTPUT);
  digitalWrite(PIN_FONTE_JOYSTICKS, HIGH);
  delay(300);
  analogReadResolution(12);
  analogSetAttenuation(ADC_11db);

  Serial.println("Solte os sticks: medindo o centro...");
  medirCentros();

  // begin(baud, formato, RX, TX). 8N1 = 8 bits, sem paridade, 1 stop bit (o CRSF usa isso).
  Serial2.begin(BAUD_CRSF, SERIAL_8N1, PIN_CRSF_RX, PIN_CRSF_TX);
  Serial.println("Enviando CRSF em D26. Jumper D26 -> D25 para o teste interno.");
  Serial.println("Linha: R P T Y (recebidos de volta) | ok/ruins | envios por segundo");
}

void loop() {
  static uint32_t proximoEnvio = micros();
  static uint32_t enviados = 0, enviadosJanela = 0, ultimaJanela = 0, ultimoPrint = 0;
  static uint16_t canais[CRSF_NUM_CANAIS] = {0};

  // Canais 5..16 ainda sem comando físico: ficam parados em 992 (centro).
  if (canais[0] == 0) for (int i = 0; i < CRSF_NUM_CANAIS; i++) canais[i] = CRSF_MID;

  // Lê os sticks e atualiza os 4 primeiros canais (ordem AETR: Roll, Pitch, Throttle, Yaw)
  int crsf[NUM_EIXOS];
  for (int i = 0; i < NUM_EIXOS; i++) crsf[i] = converter(lerEixo(i), centro[i]);
  canais[0] = crsf[EIXO_ROLL];
  canais[1] = crsf[EIXO_PITCH];
  canais[2] = crsf[EIXO_THROTTLE];
  canais[3] = crsf[EIXO_YAW];

  // Envio: só quando chegou a hora. Comparar "micros() - proximoEnvio" com sinal
  // evita erro quando o contador de microssegundos dá a volta.
  if ((int32_t)(micros() - proximoEnvio) >= 0) {
    proximoEnvio += PERIODO_US;       // soma o período fixo (e não "agora + período"): sem acumular atraso
    uint8_t quadro[CRSF_TAM_QUADRO];
    crsf_montar_quadro(canais, quadro);
    Serial2.write(quadro, CRSF_TAM_QUADRO);
    enviados++;
    enviadosJanela++;
  }

  processarRecebidos();

  // Monitor a cada 200 ms (imprimir a cada volta atrasaria o envio)
  uint32_t agora = millis();
  static float porSegundo = 0;                 // taxa real de envio, recalculada a cada 1 s
  if (agora - ultimaJanela >= 1000) {
    porSegundo = enviadosJanela * 1000.0f / (agora - ultimaJanela);
    enviadosJanela = 0;
    ultimaJanela = agora;
  }
  if (agora - ultimoPrint >= 200) {
    ultimoPrint = agora;
    Serial.printf("R=%4d P=%4d T=%4d Y=%4d | ok=%lu ruins=%lu | %.0f env/s\n",
                  ultimosCanais[0], ultimosCanais[1], ultimosCanais[2], ultimosCanais[3],
                  (unsigned long)quadrosOk, (unsigned long)quadrosRuins, porSegundo);
  }
}