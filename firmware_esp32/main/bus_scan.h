#pragma once

/**
 * bus_scan - censo de um barramento CAN de BROADCAST.
 *
 * Ferramenta para o SEGUNDO barramento da moto (o interno, nao o OBD).
 *
 * DIFERENCA CONCEITUAL: no barramento OBD nao existe trafego espontaneo -
 * a DME so fala quando perguntada, e a unidade de informacao e o DID de
 * UDS. Num barramento interno e o contrario: cada ECU TRANSMITE sozinha,
 * periodicamente, e a unidade de informacao e o CAN ID. Nao ha o que
 * perguntar, so o que escutar. Por isso este modulo e puramente passivo.
 *
 * O QUE ELE FAZ
 *
 *   1. DETECTA A VELOCIDADE. Um barramento interno pode nao ser 500 kbps
 *      (125 kbps e comum em rede de carroceria). Escutar na taxa errada
 *      devolve ZERO frames e parece fio solto. O scan testa as taxas
 *      candidatas e fica na que der trafego.
 *
 *   2. MONTA O CENSO. Para cada CAN ID visto, acumula:
 *        - quantos frames, e a taxa em Hz
 *        - periodo minimo, mediano e maximo entre frames
 *        - DLC
 *        - quais BYTES mudaram, e o min/max de cada um
 *
 *      A mascara de bytes que mudam e o dado mais valioso: um byte que
 *      nunca muda e contador fixo, checksum estatico ou padding; um byte
 *      que varia e sinal vivo, candidato a correlacao com rotacao,
 *      velocidade, acelerador.
 *
 * POR QUE CENSO E NAO DESPEJO CRU
 *   Um barramento de powertrain cheio passa de 1000 a 3000 frames/s. Em
 *   CSV isso da ~120 KB/s e a UART a 1 Mbaud entrega ~100 KB/s - o log
 *   sairia com buracos invisiveis. O censo cabe em poucos KB e diz QUAIS
 *   IDs valem a pena despejar depois.
 *
 * SAIDA
 *   Tabela no console e linhas "$B;..." parseaveis, que o capture_log.py
 *   guarda no _console.txt para analise posterior.
 *
 * SEMPRE LISTEN_ONLY. Nao transmite nada, nem ACK. Seguro em barramento
 * desconhecido - nao interfere na moto rodando.
 */
void bus_scan_start(void);
