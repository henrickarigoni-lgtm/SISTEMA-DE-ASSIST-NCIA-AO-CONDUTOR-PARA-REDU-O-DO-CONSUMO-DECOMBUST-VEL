#pragma once
#include <stdint.h>
#include <stddef.h>

/*
 * IDs do SEGUNDO barramento CAN (nao-OBD) da G 310 GS que sao transmitidos
 * PELA DME.
 *
 * PROCEDENCIA: filtro por remocao de no, 03/09/2026.
 *   Log_018  com a DME     22 IDs, 827 quadros/s
 *   Log_022  sem a DME      6 IDs, 114 quadros/s
 *   Log_023  com a DME     22 IDs (controle apos remontar)
 * Os IDs abaixo sao os que SUMIRAM ao desconectar a DME. Com tec=0 e rec=0
 * nos tres logs, nenhum quadro foi corrompido - eles sumiram por ausencia do
 * transmissor, nao por erro de barramento. Ver Relatorio_007, secao 4.4.
 *
 * NAO estao aqui (sao do ABS ou do painel, e so poluem a captura):
 *   0x120  0x290  0x2A0  0x2A2  0x2B0  0x3FF
 */

// --- 100 Hz: as grandezas rapidas de motor ---------------------------------
//  0x10C  acelerador (b5) + derivado nao-linear (b7)
//  0x110  acelerador (b5)  <- fonte principal, 202 passos
//  0x190  acelerador grosso (campo de 12 bits em b3/b4), 26 passos
//  0x194  NAO ABERTO  <- candidato a rotacao/carga
//  0x293  NAO ABERTO  <- candidato a rotacao/carga
#define IDS_DME_100HZ   0x10C, 0x110, 0x190, 0x194, 0x293

// --- 10 Hz -----------------------------------------------------------------
//  0x130  circula TAMBEM no barramento OBD - regua comum para alinhar
//         capturas dos dois barramentos
#define IDS_DME_10HZ    0x130, 0x2AC, 0x2B2, 0x2B4, 0x2BC, 0x2BE, 0x2F8

// --- 1 Hz ------------------------------------------------------------------
//  0x380  carrega o VIN em ASCII ("Z910209")
#define IDS_DME_1HZ     0x380, 0x3F8, 0x3FA, 0x410

#define IDS_DME_TODOS   IDS_DME_100HZ, IDS_DME_10HZ, IDS_DME_1HZ

/*
 * Tres listas prontas para twai_handler_set_filter(), por patamar de taxa.
 * A escolha entre elas e FILTRO_NIVEL, em main.c.
 *
 * O ganho NAO e de banda - os quatro IDs de 1 Hz somam 4 quadros/s num
 * barramento de 827, meio por cento. O ganho e de RUIDO: menos linhas no
 * CSV, menos IDs na tela do SavvyCAN, e nenhuma chance de gastar tempo
 * analisando uma mensagem que a taxa ja provou nao ser variavel de
 * controle. Ver Relatorio_008, secao 2.
 */

// Os 16 da DME. Use para censo dirigido ou quando quiser o VIN.
// __attribute__((unused)): so UMA das tres listas e usada por build (o
// FILTRO_NIVEL escolhe). Sem isto o -Werror derruba a compilacao com
// -Wunused-const-variable nas outras duas.
__attribute__((unused)) static const uint32_t g_ids_dme[]      = { IDS_DME_TODOS };
#define N_IDS_DME       (sizeof(g_ids_dme) / sizeof(g_ids_dme[0]))

// Os 12 que podem carregar grandeza que muda em viagem (100 Hz + 10 Hz).
// Fora daqui ficam os de 1 Hz, que sao identidade e diagnostico: VIN,
// numero de peca, calibracao. Nao mudam dentro de uma volta no quarteirao.
__attribute__((unused)) static const uint32_t g_ids_dme_uteis[] = { IDS_DME_100HZ, IDS_DME_10HZ };
#define N_IDS_DME_UTEIS (sizeof(g_ids_dme_uteis) / sizeof(g_ids_dme_uteis[0]))

// So os cinco de 100 Hz. E o conjunto do MPC: acelerador (3 deles ja
// decodificados) e os dois candidatos a rotacao/carga.
__attribute__((unused)) static const uint32_t g_ids_dme_rapidos[] = { IDS_DME_100HZ };
#define N_IDS_DME_RAPIDOS (sizeof(g_ids_dme_rapidos) / sizeof(g_ids_dme_rapidos[0]))
