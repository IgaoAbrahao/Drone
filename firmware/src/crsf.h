// =====================================================================
// crsf.h — funções puras do protocolo CRSF (sem hardware).
//
// Por que um arquivo separado: aqui só entram contas com bytes (CRC, empacotar
// bits, montar e ler o quadro). Não depende do ESP32, então dá para testar no
// computador, e na etapa 2 o mesmo código é reaproveitado para falar com o
// módulo ELRS TX.
//
// Quadro de canais RC (tipo 0x16), 26 bytes no total:
//   [0]      endereço   (0xEE = rádio -> módulo TX;  0xC8 = receptor -> FC)
//   [1]      tamanho    (24 = tipo + 22 bytes de carga + CRC)
//   [2]      tipo       (0x16 = canais RC)
//   [3..24]  carga      (16 canais x 11 bits = 176 bits = 22 bytes)
//   [25]     CRC8       (calculado sobre o tipo + a carga, bytes [2..24])
// =====================================================================
#pragma once
#include <stdint.h>
#include <stddef.h>

const uint8_t  CRSF_ENDERECO_MODULO = 0xEE;  // destino: módulo transmissor (rádio -> módulo)
const uint8_t  CRSF_TIPO_CANAIS     = 0x16;
const int      CRSF_NUM_CANAIS      = 16;
const int      CRSF_TAM_CARGA       = 22;    // 16 x 11 bits / 8
const int      CRSF_TAM_QUADRO      = 26;    // endereço + tamanho + tipo + carga + CRC

// ---------------------------------------------------------------------
// CRC-8 DVB-S2: polinômio 0xD5, valor inicial 0, sem reflexão, sem XOR final.
// É o que o CRSF usa. Teste de referência: crc8("123456789") == 0xBC.
// O CRC existe para o receptor descartar quadros corrompidos pelo ruído.
// ---------------------------------------------------------------------
inline uint8_t crsf_crc8(const uint8_t* dados, size_t n) {
  uint8_t crc = 0;
  for (size_t i = 0; i < n; i++) {
    crc ^= dados[i];
    for (int b = 0; b < 8; b++) {
      crc = (crc & 0x80) ? (uint8_t)((crc << 1) ^ 0xD5) : (uint8_t)(crc << 1);
    }
  }
  return crc;
}

// ---------------------------------------------------------------------
// Empacota 16 canais de 11 bits em 22 bytes.
// Ideia da "fila de bits": cada canal entra na fila pela esquerda (bits mais
// baixos primeiro, o que o CRSF chama de little-endian) e, sempre que a fila
// tem 8 bits ou mais, sai um byte completo. 16 x 11 = 176 bits = 22 bytes
// exatos, então a fila termina vazia.
// ---------------------------------------------------------------------
inline void crsf_empacotar(const uint16_t canais[CRSF_NUM_CANAIS], uint8_t carga[CRSF_TAM_CARGA]) {
  uint32_t fila = 0;
  int bits = 0, k = 0;
  for (int i = 0; i < CRSF_NUM_CANAIS; i++) {
    fila |= (uint32_t)(canais[i] & 0x7FF) << bits;   // 0x7FF = 11 bits: descarta qualquer excesso
    bits += 11;
    while (bits >= 8) {                              // tem um byte inteiro: despacha
      carga[k++] = fila & 0xFF;
      fila >>= 8;
      bits -= 8;
    }
  }
}

// Faz o caminho inverso: lê 22 bytes e devolve os 16 canais.
inline void crsf_desempacotar(const uint8_t carga[CRSF_TAM_CARGA], uint16_t canais[CRSF_NUM_CANAIS]) {
  uint32_t fila = 0;
  int bits = 0, idx = 0;
  for (int i = 0; i < CRSF_TAM_CARGA; i++) {
    fila |= (uint32_t)carga[i] << bits;
    bits += 8;
    while (bits >= 11) {                             // tem um canal inteiro: tira da fila
      canais[idx++] = fila & 0x7FF;
      fila >>= 11;
      bits -= 11;
    }
  }
}

// Monta o quadro completo de 26 bytes a partir dos 16 canais.
inline void crsf_montar_quadro(const uint16_t canais[CRSF_NUM_CANAIS], uint8_t quadro[CRSF_TAM_QUADRO]) {
  quadro[0] = CRSF_ENDERECO_MODULO;
  quadro[1] = CRSF_TAM_CARGA + 2;          // tamanho = tipo (1) + carga (22) + CRC (1) = 24
  quadro[2] = CRSF_TIPO_CANAIS;
  crsf_empacotar(canais, &quadro[3]);
  quadro[25] = crsf_crc8(&quadro[2], 1 + CRSF_TAM_CARGA);   // CRC cobre tipo + carga
}

// Confere um quadro recebido (CRC, tipo e tamanho) e, se estiver certo,
// devolve os canais. Retorna true se o quadro é válido.
// A ORDEM importa: primeiro o tamanho, depois o CRC, depois o resto.
inline bool crsf_ler_quadro(const uint8_t* q, int n, uint16_t canais[CRSF_NUM_CANAIS]) {
  if (n != CRSF_TAM_QUADRO) return false;
  if (q[1] != CRSF_TAM_CARGA + 2) return false;
  if (q[2] != CRSF_TIPO_CANAIS) return false;
  if (crsf_crc8(&q[2], 1 + CRSF_TAM_CARGA) != q[25]) return false;
  crsf_desempacotar(&q[3], canais);
  return true;
}