#pragma once
/* Diagnostico dos pinos do TWAI. Nao retorna: roda em laco infinito.
   Chamar de app_main ANTES de twai_handler_start(). */
void porta_test_run(void);

/**
 * Mede a atividade ELETRICA no pino de RX do TWAI, sem instalar o driver.
 * Amostra o pino por ~1 s e conta transicoes. Responde a pergunta que o
 * contador rx= nao responde: chega sinal no pino, ou o pino esta mudo?
 *   nenhuma transicao, nivel 1  -> transceiver nao entrega nada
 *   nenhuma transicao, nivel 0  -> RXD preso em baixo (ligacao ou chip)
 *   muitas transicoes           -> sinal chega; o problema e taxa/driver
 */
void rx_pino_atividade(void);

/**
 * Teste cruzado com dois jumpers:
 *     GPIO25 (TWAI TX) <---> GPIO19
 *     GPIO27 (TWAI RX) <---> GPIO18
 * Testa cada pino nos dois sentidos (como saida e como entrada), usando o
 * par 18/19 como referencia. Nao usa o TWAI. Nao retorna: fica em laco
 * repetindo a medida a cada 2 s.
 */
void teste_cruzado(void);
