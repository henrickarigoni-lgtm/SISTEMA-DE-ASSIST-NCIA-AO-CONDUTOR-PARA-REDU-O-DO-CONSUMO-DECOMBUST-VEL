
#pragma once

#include <stdint.h>
#include <stddef.h>
#include <stdbool.h>
#include "driver/twai.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"

// ============================================================================
//  Transceiver CAN em uso: TI SN65HVD230 (3V3)
// ============================================================================
//  Alimentacao:  3V3 do ESP32 (NAO 5V)
//  Niveis I/O:   3V3 nativos -> liga direto em TWAI_TX_GPIO / TWAI_RX_GPIO,
//                sem divisor resistivo no RX.
//  Pino RS (8):  GND = modo high-speed, necessario p/ 500 kbps.
//                Se houver EMI, RS -> GND por 10k..100k (slope control).
//                NUNCA deixar RS flutuando: o CI cai em standby e nao recebe.
//  Terminacao:   NAO montar 120 ohm no sniffer. O barramento da moto ja esta
//                terminado nas duas pontas; um terceiro resistor derruba o
//                nivel diferencial. 120 ohm SO em bancada isolada.
//
//  HISTORICO - transceiver anterior: NXP TJA1050 (5V) -- QUEIMADO em 15/09/2026.
//  O TJA1050 e 5V-only e entrega ~5V no pino RXD, acima do maximo absoluto do
//  GPIO do ESP32 (3.6V). Exigia divisor no RX e ainda assim deixava o ESP32
//  exposto. Nao reintroduzir sem level shifter.
//  Ver Relatorio_diario/Relatorio_013_2026-09-16_troca_transceiver.md
// ============================================================================

// O ESP32 classico tem UM controlador TWAI: um barramento por build.
// CAN_BARRAMENTO 0 = OBD (TX 25 / RX 27) | 1 = CAN high (TX 22 / RX 23, placa v3, 18/11/2026)
#define CAN_BARRAMENTO  0   // 01/12: 0 = OBD (UDS). 1 = CAN high.
#if CAN_BARRAMENTO == 0
#define TWAI_TX_GPIO          25
#define TWAI_RX_GPIO          27
#else
#define TWAI_TX_GPIO          22
#define TWAI_RX_GPIO          23
#endif
//#define TWAI_MODE_NO_ACK       0   // se definido, o sniffer nao responde com ACK (pode perder frames, mas nao interfere na rede)
#define TWAI_MAX_SUBSCRIBERS  4
#define TWAI_BUS_OBD          0
#define TWAI_BUS_HIGH         1

typedef struct {
    uint32_t timestamp_us;
    twai_message_t msg;
} can_frame_ts_t;

/**
 * Inicia driver TWAI + task de RX que faz fan-out p/ todos os assinantes.
 * normal_mode: true = pode TX (precisa p/ UDS); false = LISTEN_ONLY (sniffer puro).
 */
void twai_handler_start(bool normal_mode);

/** Habilita a captura experimental no CAN high entre TX e RX de cada RDBI DME. */
void twai_handler_enable_interleaved_capture(bool enabled, uint32_t high_window_ms);

/** Captura a janela configurada e retorna ao OBD antes de aguardar a resposta DME. */
uint32_t twai_handler_capture_high_window(void);

/**
 * Troca modo em runtime (para -> reconfigura -> reinicia).
 */
void twai_handler_set_mode(bool normal_mode);

/** Troca a velocidade do barramento em runtime (25/50/100/125/250/500/800/1000). */
void twai_handler_set_baud(int kbps);

/** Velocidade atualmente instalada, em kbps. */
int  twai_handler_get_kbps(void);

/**
 * Inscreve um novo consumidor no fluxo de frames CAN.
 * Cada consumidor recebe sua PROPRIA copia de cada frame (pub/sub).
 *
 * Chame antes do bus ficar muito ativo (idealmente logo apos twai_handler_start).
 *
 * depth: tamanho da fila do consumidor.
 *        - 256 para sniffer (GVRET, logger): tolera burst sem perder
 *        - 32-64 para ISO-TP: so precisa segurar multi-frame
 *
 * Retorna: QueueHandle_t pra ler com xQueueReceive(), ou NULL se atingiu o limite.
 */
QueueHandle_t twai_subscribe(size_t depth);

/**
 * Lista de IDs a REPASSAR aos assinantes. Filtro em software, aplicado na
 * rx_task ANTES de enfileirar - que e onde os quadros estavam se perdendo:
 * a fila do assinante carregava os 827 quadros/s do barramento inteiro e o
 * consumidor descartava a maioria depois, ja tendo custado espaco de fila.
 * Quando a fila enche, o produtor joga fora o quadro MAIS ANTIGO, calado.
 *
 * Medido no Log_026, sem filtro: 71% dos quadros perdidos (o contador de
 * vida BMW denunciou - andava de 3,4 em 3,4 em vez de 1 em 1).
 *
 * ids: vetor de identificadores de 11 bits. n: quantos. Maximo 32.
 * Passar NULL ou n=0 volta ao comportamento antigo (repassa tudo).
 * Pode ser chamado a qualquer momento; nao para o driver.
 */
void twai_handler_set_filter(const uint32_t *ids, size_t n);

/** Quantos quadros a rx_task descartou por fila cheia. DEVE ficar em zero. */
uint32_t twai_get_drop_count(void);

/** Quantos quadros o filtro rejeitou (nao e perda - e o filtro trabalhando). */
uint32_t twai_get_filtered_count(void);

/** Quantas vezes o controlador caiu em BUS-OFF e foi recuperado. */
uint32_t twai_get_busoff_count(void);

uint32_t twai_get_rx_count(void);
uint32_t twai_get_tx_count(void);
uint32_t twai_get_tx_fail_count(void);
void twai_inc_tx(void);
void twai_inc_tx_fail(void);
