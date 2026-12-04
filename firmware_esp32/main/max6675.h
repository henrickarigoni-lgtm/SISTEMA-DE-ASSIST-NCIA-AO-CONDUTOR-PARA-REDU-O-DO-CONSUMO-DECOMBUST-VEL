#pragma once
/* =====================================================================
 *  max6675.h — canal de temperatura: termopar tipo K + MAX6675 (SPI)
 *  Mesmo sensor usado no TCC do Lucas Gabriel Bernardino (RPi 4, Rust).
 *  Aqui para ESP32 / ESP-IDF, no padrao dos outros canais do projeto:
 *  modulo sem app_main, iniciado por max6675_start() a partir do main.c.
 * ===================================================================== */
#include <stdbool.h>

/* Sobe a task de leitura. Chamar de app_main. */
void max6675_start(void);

/* Teste de bancada. NAO retorna: fica em laco imprimindo cada leitura
   crua (hex + bits) junto da temperatura, para validar fiacao e sensor
   antes de integrar. Chamar de app_main ANTES de qualquer outra coisa. */
void max6675_test_run(void);

/* Ultima leitura valida. Retorna false se ainda nao houve nenhuma. */
bool max6675_get(float *temp_c);
