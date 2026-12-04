#pragma once

/**
 * id_dump - despejo da SERIE TEMPORAL de alguns CAN IDs escolhidos.
 *
 * Complemento do bus_scan. O censo diz QUAIS bytes variam e em que faixa,
 * mas guarda so minimo e maximo - e com isso nao da para separar as duas
 * coisas que mais confundem nesta engenharia reversa:
 *
 *   sinal fisico  ->  varia SUAVE, acompanha o que voce faz com a mao
 *   checksum      ->  varre 0-255 tambem, mas PULA sem correlacao nenhuma
 *                     entre amostras vizinhas
 *
 * Min/max sao identicos nos dois casos. Só a forma da serie separa.
 *
 * Por isso este modulo grava frame a frame, com carimbo de tempo, apenas
 * dos IDs listados em g_ids_alvo. Poucos IDs cabem folgado na UART: tres
 * mensagens de 100 Hz sao ~150 linhas/s, contra os 827 frames/s do
 * barramento inteiro que estourariam o link.
 *
 * SAIDA
 *   $C,<t_ms>,<can_id>,<b0>,<b1>,...,<b7>     um frame por linha, decimal
 *
 *   Decimal e nao hex de proposito: o CSV cai direto em planilha ou pandas
 *   e ja plota, sem conversao.
 *
 * COMO USAR
 *   1. Ponha em g_ids_alvo os IDs suspeitos (ver censo do bus_scan).
 *   2. Rode a captura e faca o movimento controlado - por exemplo, girar o
 *      acelerador devagar ate o fim e devagar de volta, TRES vezes.
 *      Repetir importa: um sinal de verdade repete o mesmo desenho.
 *   3. Plote cada byte contra o tempo. O acelerador desenha a rampa; o
 *      checksum vira chuvisco.
 *
 * SEMPRE LISTEN_ONLY. Nao transmite nada.
 */
void id_dump_start(void);
