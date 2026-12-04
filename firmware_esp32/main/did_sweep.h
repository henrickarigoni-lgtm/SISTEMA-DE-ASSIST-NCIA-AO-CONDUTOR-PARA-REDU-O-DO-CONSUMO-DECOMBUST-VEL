#pragma once
#include <stdint.h>

/**
 * did_sweep - varredura de forca bruta do espaco de DIDs de uma ECU.
 *
 * Em vez de adivinhar quais DIDs existem a partir de nomes de tabela do CSV
 * (que e o que o decod_logger faz, com uma heuristica textual), aqui a
 * pergunta e feita ao proprio modulo: manda 0x22 para cada identificador da
 * faixa e anota quem responde.
 *
 * O que torna isso pratico e a velocidade da NEGATIVA: um DID inexistente
 * volta NRC 0x31 (requestOutOfRange) em ~13 ms, nao gasta o timeout de
 * 500 ms. Uma faixa de 4096 DIDs sai em pouco mais de 1 minuto.
 *
 * Classificacao de cada resposta:
 *   positiva      -> ACHOU. Loga DID, tamanho e o payload em hex.
 *   NRC 0x31      -> nao existe. Silencioso (e a maioria esmagadora).
 *   NRC 0x33/0x7F -> EXISTE mas exige seguranca ou outra sessao. Loga.
 *   outro NRC     -> loga, e informacao.
 *   timeout       -> ECU muda. Muitos seguidos = ela dormiu, aborta.
 *
 * So le (0x22). Nunca escreve. Seguro de rodar com a moto na bancada.
 *
 * Configure o alvo e a faixa nos #defines do topo de did_sweep.c.
 */
void did_sweep_start(void);
