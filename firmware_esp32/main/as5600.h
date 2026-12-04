#pragma once
/* =====================================================================
 *  as5600.h — angulo de estercamento do guidao (encoder magnetico AS5600)
 *
 *  Mesmo sensor do sistema do Lucas Gabriel Bernardino (TCC 2026): AS5600
 *  em I2C 0x36, 12 bits, ima de neodimio diametralmente magnetizado abaixo
 *  do sensor, suporte fixo no guidao. La o host era uma Raspberry Pi 4 em
 *  Rust (leitura crua de 0x0C/0x0D * 360/4096); aqui e ESP-IDF puro.
 *
 *  Historico que justifica o teste de bancada: o encoder ANTERIOR do Lucas
 *  (WitMotion JY-ME01) morreu ao subir a taxa de aquisicao para 200 Hz, e
 *  foi dai que veio o AS5600. Antes de confiar no modulo, rodar
 *  as5600_test_run() e conferir MD/AGC/MAGNITUDE - um ima mal posicionado
 *  da angulo que "funciona" e so erra.
 *
 *  Faixa util medida por ele no guidao da G 310 GS: ~77 graus de batente a
 *  batente (202.5 -> 124.8 e 202.85 -> 126.03 na repeticao). O sensor le
 *  0..360; o guidao usa so esse pedaco.
 * ===================================================================== */
#include <stdbool.h>
#include <stdint.h>

/* Sobe (ou reaproveita) a I2C0 e confere se o AS5600 responde.
   false = nao respondeu em 0x36; as demais funcoes viram no-op em vez de
   travar. Idempotente. */
bool as5600_init(void);

/* Sobe a task do canal (amostragem periodica + filtro de media movel,
   como no firmware do Lucas). Chama as5600_init() por conta propria. */
void as5600_channel_start(void);

/* Teste de bancada. NAO retorna. Varre a I2C, imprime estado do ima
   (MD/ML/MH), AGC e MAGNITUDE, e depois um fluxo continuo de angulo com
   min/max e deteccao de salto - que e o criterio do Lucas para dizer que
   o sensor esta bom: girar de batente a batente e a leitura acompanhar
   sem descontinuidade nem salto abrupto. Chamar de app_main ANTES de
   qualquer outra coisa. */
void as5600_test_run(void);

/* ---------- leitura ---------- */

/* Angulo BRUTO do sensor, 0..360 graus (registradores 0x0C/0x0D).
   Retorna false se a leitura I2C falhou. */
bool as5600_read_deg(float *graus);

/* Ultimas estimativas do canal. Qualquer ponteiro pode ser NULL.
     graus      - bruto filtrado, 0..360
     delta      - relativo ao zero de software (as5600_zero()), SEM salto
                  em 0/360: desenrolado, e negativo para um lado.
                  E este que vale como angulo de estercamento.
     ok_ima     - MD=1 e ML=0 e MH=0 no registrador de status.
   Retorna false enquanto nao houver nenhuma amostra valida. */
bool as5600_get(float *graus, float *delta, bool *ok_ima);

/* Define a posicao ATUAL como zero do estercamento (guidao no centro).
   Zero de software - nao queima o ZPOS do sensor (ZMCO so permite 3
   gravacoes permanentes na vida do chip; nao vale gastar em ensaio). */
void as5600_zero(void);

/* Estado do ima lido agora. Qualquer ponteiro pode ser NULL.
     md/ml/mh   - detectado / fraco (longe) / forte (perto demais)
     agc        - 0..128 em 3V3 (0..255 em 5V); ideal perto do meio
     magnitude  - amplitude do campo lida pelo CORDIC
   false = leitura I2C falhou. */
bool as5600_status(bool *md, bool *ml, bool *mh, uint8_t *agc, uint16_t *magnitude);
