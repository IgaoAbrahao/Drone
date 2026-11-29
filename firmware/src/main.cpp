// =====================================================================
// Rádio DIY — firmware v0.4 — chaves e botões nos canais 5 a 11
//
// O que este código faz:
//   1. (igual à v0.2) Lê os 4 eixos dos joysticks e converte para 172..1811.
//   2. NOVO: lê chaves e botões (canais 5 a 11) e os põe no quadro CRSF.
//      Enquanto não há chave de verdade, o "interruptor" é um jumper: encostar
//      a ponta do pino no GND = chave ligada / botão apertado.
//   3. (igual à v0.3) Monta o quadro CRSF de 26 bytes (16 canais) e o envia pela
//      UART2 a cada 4 ms (250 quadros por segundo).
//   4. (igual à v0.3) TESTE INTERNO: um jumper liga o TX ao RX do MESMO ESP32;
//      ele lê de volta o que enviou, confere o CRC e mostra os canais no monitor.
//   5. (igual à v0.3) AUTOTESTE no boot e checagem do jumper D26 -> D25.
//
// Ainda NÃO fala com o módulo ELRS (isso vem quando ele chegar).
//
// LIGAÇÃO DO TESTE DA SERIAL (USB desconectado ao mexer na fiação):
//   um jumper entre D26 (TX) e D25 (RX).
// LIGAÇÃO DO TESTE DAS CHAVES: ver a tabela "Chaves e botões" mais abaixo.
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

// ---------------------------------------------------------------------
// Chaves e botões (canais 5 a 11 da tabela de canais).
//
// Como cada um é lido: o pino fica em INPUT_PULLUP, ou seja, o ESP32 liga um
// resistor interno que mantém o pino em ALTO (3,3 V). Quando a chave fecha para o
// GND, o pino cai para BAIXO. Por isso "pino em BAIXO = chave ligada".
// Vantagem: não precisa de resistor externo, só a chave entre o pino e o GND.
//
// Por que estes pinos: são GPIO livres e seguros. Evitamos os que mexem no boot
// (D0, D2, D5, D12, D15), o D21 e o D22 (reservados para a tela I2C) e os
// GPIO34 a 39, que NÃO têm pull-up interno.
//
//   Função            Canal  Pino   Tipo              Valor enviado
//   Armar             5      GPIO4  chave 2 posições  solta=172, ligada=1811
//   Modo de voo       6      GPIO16 + GPIO17 chave 3 pos.  A=172, meio=992, B=1811
//   Bipe              7      GPIO18 botão             solto=172, apertado=1811
//   Tartaruga         8      GPIO19 chave 2 posições  solta=172, ligada=1811
//   (câmera inclin.)  9      —      não usado         992 (parado)
//   Gravar/parar      10     GPIO23 botão             solto=172, apertado=1811
//   GPS Rescue        11     GPIO13 chave 2 posições  solta=172, ligada=1811
//
// Nos testes, cada "chave" é um jumper entre o pino e o GND.
// ---------------------------------------------------------------------
const int PIN_ARMAR      = 14;
const int PIN_MODO_A     = 16;   // chave de 3 posições: lado A fecha este pino
const int PIN_MODO_B     = 17;   // lado B fecha este; no meio nenhum fecha
const int PIN_BIPE       = 18;
const int PIN_TARTARUGA  = 19;
const int PIN_GRAVAR     = 23;
const int PIN_GPS_RESCUE = 13;

const int NUM_ENTRADAS = 7;
const int PINOS_ENTRADA[NUM_ENTRADAS] = {PIN_ARMAR, PIN_MODO_A, PIN_MODO_B, PIN_BIPE,
                                         PIN_TARTARUGA, PIN_GRAVAR, PIN_GPS_RESCUE};
enum { E_ARMAR, E_MODO_A, E_MODO_B, E_BIPE, E_TARTARUGA, E_GRAVAR, E_GPS };

// Debounce: uma chave ou botão de verdade "treme" alguns milissegundos ao
// fechar (liga e desliga várias vezes antes de assentar). Sem filtro, um clique
// viraria vários cliques, e no botão de gravar isso ligaria e desligaria a câmera.
// Regra: só aceitamos uma mudança depois que a leitura ficou igual por 15 ms.
const uint32_t TEMPO_DEBOUNCE_MS = 15;

struct Entrada {
  bool estavel;        // estado aceito (true = ligada/apertada)
  bool ultimaLeitura;  // última leitura crua
  uint32_t desde;      // desde quando a leitura crua está igual
};
Entrada entrada[NUM_ENTRADAS];

bool lerCru(int i) { return digitalRead(PINOS_ENTRADA[i]) == LOW; }   // LOW = fechada para o GND

// Atualiza o filtro de uma entrada e devolve o estado aceito.
bool lerEntrada(int i) {
  bool cru = lerCru(i);
  uint32_t agora = millis();
  if (cru != entrada[i].ultimaLeitura) {          // mudou: recomeça a contar
    entrada[i].ultimaLeitura = cru;
    entrada[i].desde = agora;
  } else if (agora - entrada[i].desde >= TEMPO_DEBOUNCE_MS) {
    entrada[i].estavel = cru;                     // ficou estável: aceita
  }
  return entrada[i].estavel;
}

// Chamado uma vez no setup: configura os pinos e já inicia cada entrada com a
// posição REAL da chave. Se começasse em "solta" por padrão, uma chave de armar
// que já estivesse ligada no boot passaria despercebida (ver o travamento abaixo).
void iniciarEntradas() {
  for (int i = 0; i < NUM_ENTRADAS; i++) pinMode(PINOS_ENTRADA[i], INPUT_PULLUP);
  delay(20);                                      // deixa os pull-ups assentarem
  for (int i = 0; i < NUM_ENTRADAS; i++) {
    bool cru = lerCru(i);
    entrada[i].estavel = cru;
    entrada[i].ultimaLeitura = cru;
    entrada[i].desde = millis();
  }
}

// Trava de segurança do ARMAR: se a chave de armar estiver LIGADA quando o rádio
// liga, o canal 5 fica em 172 (desarmado) até a chave ser desligada uma vez.
// Por que: sem isso, ligar o rádio com a chave esquecida em "armado" mandaria
// "armar" para o drone no primeiro quadro.
bool armarTravado = true;

// Preenche os canais 5 a 11 (índices 4 a 10 do vetor) a partir das entradas.
void lerChaves(uint16_t canais[CRSF_NUM_CANAIS]) {
  bool armar = lerEntrada(E_ARMAR);
  if (!armar) armarTravado = false;               // chave foi desligada: libera
  canais[4] = (armar && !armarTravado) ? CRSF_MAX : CRSF_MIN;   // canal 5: armar

  bool a = lerEntrada(E_MODO_A), b = lerEntrada(E_MODO_B);
  if (a && !b)      canais[5] = CRSF_MIN;         // canal 6: modo de voo, lado A
  else if (b && !a) canais[5] = CRSF_MAX;         //          lado B
  else              canais[5] = CRSF_MID;         //          meio (ou leitura impossível)

  canais[6]  = lerEntrada(E_BIPE)      ? CRSF_MAX : CRSF_MIN;   // canal 7: bipe
  canais[7]  = lerEntrada(E_TARTARUGA) ? CRSF_MAX : CRSF_MIN;   // canal 8: tartaruga
  canais[8]  = CRSF_MID;                                        // canal 9: não usado
  canais[9]  = lerEntrada(E_GRAVAR)    ? CRSF_MAX : CRSF_MIN;   // canal 10: gravar/parar
  canais[10] = lerEntrada(E_GPS)       ? CRSF_MAX : CRSF_MIN;   // canal 11: GPS Rescue
}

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
// CHECAGEM DO JUMPER (antes de ligar a UART).
// Por que existe: se não chega nenhum byte de volta, a dúvida é "o fio não
// conduz?" ou "o código está errado?". Aqui separamos as duas: usamos os pinos
// como simples entrada/saída (sem UART). Colocamos o D26 em alto e em baixo e
// vemos se o D25 acompanha. O pull-down interno no D25 faz com que, sem fio, ele
// leia sempre 0; então só passa se o fio realmente leva o sinal.
// ---------------------------------------------------------------------
bool jumperOk = false;

bool testarJumper() {
  pinMode(PIN_CRSF_RX, INPUT_PULLDOWN);
  pinMode(PIN_CRSF_TX, OUTPUT);
  digitalWrite(PIN_CRSF_TX, HIGH);
  delay(5);
  bool alto = digitalRead(PIN_CRSF_RX);   // com o fio: 1
  digitalWrite(PIN_CRSF_TX, LOW);
  delay(5);
  bool baixo = digitalRead(PIN_CRSF_RX);  // com o fio: 0
  return alto && !baixo;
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

  // Checa o jumper ANTES de entregar os pinos para a UART
  jumperOk = testarJumper();
  Serial.println(jumperOk ? "JUMPER D26->D25: OK (o fio conduz)"
                          : "JUMPER D26->D25: SEM CONTATO (o D25 nao acompanha o D26)");

  // begin(baud, formato, RX, TX). 8N1 = 8 bits, sem paridade, 1 stop bit (o CRSF usa isso).
  Serial2.begin(BAUD_CRSF, SERIAL_8N1, PIN_CRSF_RX, PIN_CRSF_TX);
  // Chaves e botões: pinos em INPUT_PULLUP, já lendo a posição real de cada um
  iniciarEntradas();
  if (entrada[E_ARMAR].estavel) {
    Serial.println("ATENCAO: chave de ARMAR ligada no boot. Canal 5 travado em 172 ate desligar a chave.");
  }

  Serial.println("Enviando CRSF em D26. Jumper D26 -> D25 para o teste interno.");
  Serial.println("Linha: R P T Y (recebidos de volta) | ok/ruins | envios por segundo");
  Serial.println("Quando uma chave/botao mudar, uma linha CHn mostra o valor que VOLTOU pelo laco.");
}

// Nomes dos canais 5 a 11, para as mensagens de mudança (índice 0 = canal 5).
const char* NOMES_CANAIS_CHAVES[7] = {"CH5  armar     ", "CH6  modo voo  ", "CH7  bipe      ",
                                      "CH8  tartaruga ", "CH9  (livre)  ", "CH10 gravar    ",
                                      "CH11 GPS rescue"};

// Imprime uma linha sempre que um canal de chave/botão MUDA no quadro recebido de
// volta pelo laço. Lê-se do quadro que voltou (e não da variável local) de
// propósito: assim o valor mostrado passou pela UART, pelo CRC e pelo desempacotamento.
// É chamado a cada volta do laço (e não a cada 200 ms) para não perder um aperto
// de botão rápido.
void mostrarMudancasDeChaves() {
  static uint16_t anterior[7] = {0, 0, 0, 0, 0, 0, 0};
  static bool primeira = true;
  for (int i = 0; i < 7; i++) {
    uint16_t v = ultimosCanais[4 + i];
    if (v == 0) continue;                         // ainda não chegou nenhum quadro
    if (!primeira && v != anterior[i]) {
      Serial.printf("%s: %4u -> %4u\n", NOMES_CANAIS_CHAVES[i], (unsigned)anterior[i], (unsigned)v);
    }
    anterior[i] = v;
  }
  if (ultimosCanais[4] != 0) primeira = false;
}

void loop() {
  static uint32_t proximoEnvio = micros();
  static uint32_t enviados = 0, enviadosJanela = 0, ultimaJanela = 0, ultimoPrint = 0;
  static uint16_t canais[CRSF_NUM_CANAIS] = {0};

  // Canais 12..16 ainda sem comando físico: ficam parados em 992 (centro).
  // (Os canais 5..11 são preenchidos por lerChaves() mais abaixo.)
  if (canais[0] == 0) for (int i = 0; i < CRSF_NUM_CANAIS; i++) canais[i] = CRSF_MID;

  // Lê os sticks e atualiza os 4 primeiros canais (ordem AETR: Roll, Pitch, Throttle, Yaw)
  int crsf[NUM_EIXOS];
  for (int i = 0; i < NUM_EIXOS; i++) crsf[i] = converter(lerEixo(i), centro[i]);
  canais[0] = crsf[EIXO_ROLL];
  canais[1] = crsf[EIXO_PITCH];
  canais[2] = crsf[EIXO_THROTTLE];
  canais[3] = crsf[EIXO_YAW];

  // Chaves e botões (canais 5 a 11), já com debounce
  lerChaves(canais);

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
  mostrarMudancasDeChaves();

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
    Serial.printf("R=%4d P=%4d T=%4d Y=%4d | ok=%lu ruins=%lu | %.0f env/s | jumper %s\n",
                  ultimosCanais[0], ultimosCanais[1], ultimosCanais[2], ultimosCanais[3],
                  (unsigned long)quadrosOk, (unsigned long)quadrosRuins, porSegundo,
                  jumperOk ? "ok" : "SEM CONTATO");
  }
}