#pragma once

#include <stdint.h>
#include <stdbool.h>

/**
 * csv_out - saida CSV em tempo real pela UART, para captura no PC.
 *
 * NAO grava em cartao SD (esta placa nao tem um). O ESP32 imprime linhas
 * marcadas na mesma UART do idf.py monitor, e o script capture_log.py
 * (pasta Log_data) le a porta serial e escreve os arquivos .csv no PC.
 *
 * --- FORMATO DAS LINHAS ------------------------------------------------
 * Todas comecam com um marcador de 2 caracteres, para o script separar o
 * que e dado do que e log humano do ESP_LOG (que divide a mesma UART):
 *
 *   $H,...   cabecalho, emitido uma vez no boot (versao do formato)
 *   $S,<t_ms>,<ecu>,<did_hex>,<tabela>,<sinal>,<valor>
 *            um SINAL decodificado
 *   $F,<t_ms>,<can_id_hex>,<dlc>,<bytes_hex>
 *            um FRAME CAN cru (so com ENABLE_CSV_FRAMES=1)
 *   $T,<t_ms>,<ecu>,<did_hex>,<rtt_us>,<n_bytes>,<ok>
 *            TIMING de uma transacao UDS (round-trip do barramento)
 *
 * t_ms = milissegundos desde o boot do ESP32 (esp_timer), carimbado no
 * instante em que a RESPOSTA CHEGOU - nao no instante da impressao. Todos os
 * sinais de um mesmo DID compartilham o mesmo t_ms, porque vieram do mesmo
 * payload. (Ate 25/08 o carimbo era feito dentro do printf, o que espalhava
 * os sinais de uma mesma resposta por dezenas de ms.) O carimbo de data/hora
 * absoluto e adicionado pelo script no PC, que sabe a hora certa.
 *
 * --- CUIDADO COM A BANDA DA UART ---------------------------------------
 * UART em 921600 baud (~90 KB/s uteis) -- sdkconfig CONFIG_ESP_CONSOLE_UART_BAUDRATE.
 * Sinais decodificados: ~50 linhas/s x ~60 B = ~3 KB/s. Cabe folgado.
 * Frames crus: um barramento a 500 kbps pode passar de 2000 frames/s, o que
 * daria ~80 KB/s - cabe em 921600 com pouca margem. Por isso ENABLE_CSV_FRAMES
 * nasce 0 mesmo assim; ligue com cautela e monitore por buracos no CSV.
 * Rode capture_log.py com a mesma taxa (--baud 921600).
 */

/** Marca o inicio da captura e imprime o cabecalho de formato. */
void csv_out_start(void);

/** Emite uma linha de sinal decodificado. Chamada por decod_logger. */
void csv_out_signal(const char *ecu, uint16_t did, const char *tabela,
                    const char *sinal, double valor, bool inteiro, long long raw,
                    uint32_t t_ms);

/**
 * Emite uma linha de TIMING de uma transacao UDS.
 *   $T,<t_ms>,<ecu>,<did_hex>,<rtt_us>,<n_bytes>,<ok>
 * t_ms   = instante em que a resposta chegou (nao o da impressao)
 * rtt_us = microssegundos entre o envio do request e o retorno de uds_read_did
 * n_bytes= tamanho do payload de dados decodificado (0 em falha)
 * ok     = 1 resposta valida, 0 timeout/NRC
 * Esta e a medida da velocidade REAL do barramento, isolada do custo de printf.
 */
void csv_out_timing(const char *ecu, uint16_t did, uint32_t rtt_us,
                    int n_bytes, bool ok, uint32_t t_ms);

/** Milissegundos desde o boot (mesma base de tempo das linhas $S/$T). */
uint32_t csv_out_now_ms(void);

/** true se a saida CSV esta ativa (evita formatar string a toa). */
bool csv_out_ativo(void);

/** Task opcional de frames CAN crus (so com ENABLE_CSV_FRAMES=1). */
void csv_out_frames_start(void);
