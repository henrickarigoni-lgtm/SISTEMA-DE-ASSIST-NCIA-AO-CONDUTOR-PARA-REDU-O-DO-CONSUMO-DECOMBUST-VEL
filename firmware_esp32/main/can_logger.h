#pragma once

/**
 * CAN logger - imprime cada frame recebido no terminal via ESP_LOG.
 * Usado quando ATIVA_SAVVY = 0 (modo "ver tudo no idf.py monitor").
 *
 * Formato: [ts_us] ID=0x123 DLC=8  AA BB CC DD EE FF 00 11
 *
 * Inscreve no twai_handler internamente (fila propria).
 */
void can_logger_start(void);
