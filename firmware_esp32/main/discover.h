#pragma once

/**
 * Inicia task de descoberta promiscua de ECUs no bus.
 *
 * Estrategia: manda requests UDS conhecidos e escuta TUDO que aparecer
 * em ranges candidatos de response IDs, sem filtrar por endereco esperado.
 *
 * Cobre:
 *   - OBD-II broadcast 0x7DF (Mode 01, 03, 09)
 *   - OBD-II physical 0x7E0..0x7E7
 *   - BMW Extended 0x6F1 com target byte 0x00..0x7F
 *
 * Resultado via ESP_LOG: cada respondente aparece como "<- ID=0x..."
 */
void discover_start(void);
