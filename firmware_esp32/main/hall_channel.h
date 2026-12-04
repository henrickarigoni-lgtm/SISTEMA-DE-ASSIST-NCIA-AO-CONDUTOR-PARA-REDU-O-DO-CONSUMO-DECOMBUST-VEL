#pragma once
/* =====================================================================
 *  hall_channel.h — velocidade da roda por sensor de efeito Hall (A3144)
 *  Mesmo arranjo do TCC do Lucas: A3144 unipolar + 6 imas de neodimio
 *  equidistantes na roda. Aqui para ESP32 / ESP-IDF.
 * ===================================================================== */
#include <stdbool.h>

/* Sobe a ISR e a task de calculo. Chamar de app_main. */
void hall_channel_start(void);

/* Teste de bancada. NAO retorna: imprime cada borda detectada com o
   intervalo, para contar imas por volta girando a roda na mao e para
   medir o ruido antes de confiar na velocidade. */
void hall_test_run(void);

/* Ultimas estimativas. Qualquer ponteiro pode ser NULL.
     kmh       - INSTANTANEA (mediana de 3 intervalos): rapida, e a que
                 serve para detectar travamento de roda.
     rpm_roda  - rotacao da RODA (ja dividida pelo numero de imas).
     kmh_volta - media de UMA VOLTA completa: imune ao erro de
                 espacamento dos imas na coroa, mas com a latencia de uma
                 volta. E a que serve para velocidade de regime e para
                 calibrar o raio contra a velocidade da DME no CAN.
                 Vale 0 enquanto nao houver uma volta inteira de dados.
   Retorna false se ainda nao houve borda nenhuma. */
bool hall_get(float *kmh, float *rpm_roda, float *kmh_volta);
