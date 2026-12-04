#pragma once
#include <stdint.h>

/**
 * Inicia task de probing UDS.
 * Tenta entrar em sessão extended e varre lista de DIDs candidatos.
 * Resultados via ESP_LOG (capturável pelo monitor serial).
 */
void did_probe_start(void);

/**
 * Varre range de DIDs (ex: 0xF100..0xF1FF).
 * Loga apenas DIDs que respondem positivo.
 */
void did_probe_range(uint16_t start, uint16_t end);
