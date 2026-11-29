// =====================================================================
// Rádio DIY — firmware v0.1
// Etapa 1: ler os 4 eixos dos 2 joysticks e mostrar na serial.
// Ainda SEM calibração e SEM CRSF: o objetivo é só descobrir os números
// reais (centro, mínimo e máximo de cada eixo) para escrever a conversão.
// =====================================================================
#include <Arduino.h>

// ---------------------------------------------------------------------
// Fonte dos joysticks
// ---------------------------------------------------------------------
// Por quê: o pino 3V3 do ESP32 fica na fileira de baixo, coberta pelo corpo
// da placa na protoboard, então não dá para ligar um fio nele. Os 2 joysticks
// juntos puxam só ~1,3 mA (muito abaixo dos 40 mA que um GPIO aguenta), então
// um pino de saída em nível alto funciona como fonte de 3,3 V.
// GAMBIARRA SÓ PARA O TESTE: no rádio final o 3V3 fica acessível.
const int PIN_FONTE_JOYSTICKS = 27;

// ---------------------------------------------------------------------
// Eixos
// ---------------------------------------------------------------------
// Por quê estes pinos: GPIO32 a 39 pertencem ao ADC1, que continua
// funcionando com Wi-Fi/Bluetooth ligados. O ADC2 (outros GPIOs) não.
const int NUM_EIXOS = 4;
const int PINOS[NUM_EIXOS]         = {34, 35, 32, 33};
const char* NOMES[NUM_EIXOS]       = {"J1x", "J1y", "J2x", "J2y"};

// Mínimo e máximo vistos até agora em cada eixo (para achar os extremos
// movendo o manche até o fim).
int minimo[NUM_EIXOS];
int maximo[NUM_EIXOS];

// Média de várias leituras: o ADC do ESP32 é ruidoso, e a média esconde
// esse ruído sem atrasar demais (16 leituras levam poucos microssegundos).
const int AMOSTRAS = 16;

int lerEixo(int pino) {
  uint32_t soma = 0;
  for (int i = 0; i < AMOSTRAS; i++) {
    soma += analogRead(pino);
  }
  return soma / AMOSTRAS;
}

void setup() {
  Serial.begin(115200);

  // Liga a fonte dos joysticks ANTES de ler qualquer eixo.
  pinMode(PIN_FONTE_JOYSTICKS, OUTPUT);
  digitalWrite(PIN_FONTE_JOYSTICKS, HIGH);

  // 12 bits: valores de 0 a 4095.
  analogReadResolution(12);
  // Atenuação de 11 dB: faixa de entrada até ~3,3 V (o padrão só chega a ~1,1 V).
  analogSetAttenuation(ADC_11db);

  // Começa com mínimo "alto" e máximo "baixo" para que a primeira leitura
  // já atualize os dois.
  for (int i = 0; i < NUM_EIXOS; i++) {
    minimo[i] = 4095;
    maximo[i] = 0;
  }

  delay(300);  // dá tempo da fonte e dos joysticks estabilizarem
  Serial.println();
  Serial.println("Ordem dos valores: J1x J1y J2x J2y");
}

void loop() {
  static uint32_t ultimoPrint = 0;
  static uint32_t ultimoResumo = 0;

  int valor[NUM_EIXOS];
  for (int i = 0; i < NUM_EIXOS; i++) {
    valor[i] = lerEixo(PINOS[i]);
    if (valor[i] < minimo[i]) minimo[i] = valor[i];
    if (valor[i] > maximo[i]) maximo[i] = valor[i];
  }

  uint32_t agora = millis();

  // Linha curta a cada 100 ms: cabe no terminal sem quebrar.
  if (agora - ultimoPrint >= 100) {
    ultimoPrint = agora;
    Serial.printf("%4d %4d %4d %4d\n", valor[0], valor[1], valor[2], valor[3]);
  }

  // Resumo de mínimos e máximos a cada 3 s, em linhas separadas.
  if (agora - ultimoResumo >= 3000) {
    ultimoResumo = agora;
    Serial.print("MIN: ");
    for (int i = 0; i < NUM_EIXOS; i++) Serial.printf("%s=%d ", NOMES[i], minimo[i]);
    Serial.println();
    Serial.print("MAX: ");
    for (int i = 0; i < NUM_EIXOS; i++) Serial.printf("%s=%d ", NOMES[i], maximo[i]);
    Serial.println();
  }
}