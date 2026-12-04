#pragma once

/**
 * multi_did_test - responde UMA pergunta:
 *
 *   "A DME desta G310 aceita varios DIDs num unico request 0x22?"
 *
 * Se aceitar, N DIDs custam UM round-trip (~35 ms) em vez de N x 35 ms, e o
 * ciclo de aquisicao inteiro cai de 380 ms para algo perto de 50 ms.
 *
 * O teste escala a lista (1, 2, 3, 5, 7 DIDs), mede o round-trip de cada
 * tamanho, imprime a resposta crua em hex e procura o eco de cada DID pedido.
 * No fim compara o custo do request combinado com a soma dos requests
 * individuais medidos na mesma sessao - que e a unica comparacao honesta,
 * porque o tempo da ECU varia com o estado dela.
 *
 * Roda uma vez e para. Nao emite linhas de CSV: a saida e o log do console.
 *
 * PRE-REQUISITOS
 *   - DECOD_MODE 2 em main.c (precisa de TX no barramento)
 *   - OBDLink DESCONECTADO (dois testers UDS colidem)
 *   - ignicao LIGADA (com a moto dormindo a DME nao responde e da bus-off)
 *
 * Use `idf.py -p COM3 monitor -b 1000000` e leia a tabela final.
 */
void multi_did_test_start(void);
