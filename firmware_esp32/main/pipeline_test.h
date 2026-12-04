#pragma once

/**
 * pipeline_test - H1 do Relatorio_007, secao 2.3.
 *
 *   "A DME aceita DOIS requests em voo ao mesmo tempo?"
 *
 * Durante os 27-37 ms em que ela processa um pedido, o barramento fica
 * parado (ocupacao medida: 2,2%). Se der para mandar o segundo pedido
 * ANTES do primeiro responder, a vazao de dados dobra.
 *
 * A ISO 15765-2 diz que nao: uma conexao de transporte por par de
 * enderecos, um request pendente por vez. O esperado e NRC 0x21
 * (busyRepeatRequest), ou o segundo ser ignorado, ou o primeiro abortado.
 *
 * Testamos assim mesmo porque esta ECU ja violou a norma uma vez - com 7
 * DIDs num 0x22 ela deveria ter mandado NRC 0x13 e simplesmente leu o
 * primeiro descartando o resto em silencio.
 *
 * COMO FUNCIONA
 *   Nao usa o isotp.c. O isotp_send() faz xQueueReset() na fila de RX
 *   antes de transmitir, o que apagaria a resposta do primeiro pedido.
 *   Aqui os frames sao montados na mao e transmitidos direto pelo TWAI,
 *   e TUDO que chega em 0x612 e logado cru com o instante relativo.
 *   Frame cru e o dado certo para este teste: da para ver a ordem exata
 *   dos First Frames e dos Consecutive Frames de cada resposta.
 *
 *   O teste responde ao First Frame com Flow Control, senao a ECU trava
 *   esperando e o resultado seria inconclusivo.
 *
 * DESFECHOS POSSIVEIS
 *   as duas respostas voltam  -> pipeline existe. Muda o projeto.
 *   NRC 0x21                  -> ela sabe que esta ocupada e recusa.
 *   so a 1a volta             -> 2o descartado em silencio (padrao ja
 *                                visto no multi-DID).
 *   so a 2a volta             -> 1o abortado. Pior caso.
 *
 * PRE-REQUISITOS: DECOD_MODE 2, ignicao ligada, OBDLink desconectado.
 */
void pipeline_test_start(void);
