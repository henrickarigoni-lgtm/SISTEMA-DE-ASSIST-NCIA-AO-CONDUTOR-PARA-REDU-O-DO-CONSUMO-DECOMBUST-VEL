#pragma once

/*
 * Canal de medicao do bico injetor - GPIO34 / ADC1_CH6.
 *
 * Modulo no mesmo padrao dos outros consumidores do projeto (bus_scan.c,
 * id_dump.c): expoe um _start() que sobe a propria task. NAO tem app_main -
 * era isso que colidia com o main.c e dava "multiple definition of app_main".
 *
 * Uso em main.c:
 *      #include "bico_channel.h"
 *      bico_channel_start();
 *
 * Configuracao (modo de operacao, formato de saida, valores dos resistores)
 * fica no topo de bico_channel.c.
 */

/** Sobe a task de aquisicao do bico. Chamar uma vez, no app_main. */
void bico_channel_start(void);
