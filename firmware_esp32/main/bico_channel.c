/*
 * ============================================================================
 *  bico_channel.c - canal de medicao do bico injetor
 *  ESP-IDF v6.0.1 / ESP32 classico          Entrada: GPIO34 (ADC1_CH6)
 * ============================================================================
 *
 *  Cadeia analogica MONTADA AGORA (com o que ha em casa):
 *    ECU -> divisor 47k/1k0  (razao 48:1)  -> D1 1N4148 (so lado negativo)
 *        -> Sallen-Key no MCP6002 A: Ra=Rb=4k7, Ca=Cb=0,5nF
 *        -> R_iso 220R -> GPIO34
 *
 *  ATENCAO: com 4k7 e 0,5 nF o filtro fica em fc = 58 kHz - ele NAO e um
 *  anti-aliasing (so -5,3 dB em Nyquist). Isso NAO atrapalha o MODO 1, que e
 *  DC puro e nao usa o filtro. Para os modos 2 e 3 comprar C_a=10nF e
 *  C_b=4n7: com os mesmos 4k7 dao fc=4222 Hz, Q=0,720 e -43 dB em Nyquist.
 *  Ver circuito_bico_v3.svg e Relatorio_010.
 *
 *  NAO define app_main. E um modulo, como bus_scan.c e id_dump.c.
 *  main.c chama bico_channel_start().
 * ============================================================================
 */

#include "link_uart.h"
#include <stdio.h>
#include <string.h>
#include <math.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "esp_attr.h"
#include "esp_adc/adc_oneshot.h"
#include "esp_adc/adc_continuous.h"
#include "esp_adc/adc_cali.h"
#include "esp_adc/adc_cali_scheme.h"
#include "driver/ledc.h"
#include "bico_channel.h"

// ============================================================
//  CONFIG
// ============================================================

#define BICO_MODO   3   // 1 = VOLTIMETRO. Leitura lenta com media. E o modo do
                        //     roteiro de bancada: fonte conhecida na entrada,
                        //     confere o que o ESP32 le. COMECE POR ESTE.
                        //
                        // 2 = OSCILOSCOPIO. Dispara por limiar, guarda a janela
                        //     e mostra. Em modo texto desenha a forma de onda
                        //     em ASCII no proprio terminal.
                        //
                        // 3 = EVENTO. Uma linha por injecao: largura, periodo,
                        //     duty, pico, repouso, rpm.
                        //
                        // 4 = ANATOMIA. E o modo 3 levado a serio. Separa o que
                        //     o modo 3 juntava num numero so:
                        //       - t_subida (10%->90%) e t_descida (90%->10%),
                        //       - largura a 50% (a que vale como "duracao de
                        //         injecao") e largura a 90% (o plato),
                        //       - cadencia: media, desvio, min/max do PERIODO,
                        //         frequencia em Hz e rpm, por bloco de eventos,
                        //       - e, a cada bloco, despeja a FORMA DE ONDA de um
                        //         evento amostra a amostra (t, bruto, V).
                        //     Responde as tres perguntas de 16/09: quanto dos
                        //     3,72 ms e borda, com que frequencia ocorre, e qual
                        //     a tensao ao longo do pulso.

#define BICO_CSV    1   // 0 = TEXTO LEGIVEL no terminal do VS Code.  <== agora
                        //     Colunas alinhadas, cabecalho, unidades.
                        //     Para ler com os olhos no idf.py monitor.
                        //
                        // 1 = CSV com prefixo '$', para o capture_log.py
                        //     gravar em arquivo. Sem enfeite, uma linha por
                        //     amostra/evento. Trocar quando for capturar.

#define FS_HZ       100000   // 100 kS/s -> Nyquist 50 kHz. Com o Sallen-Key de
                             // 2a ordem em ~3 kHz da -41 dB em Nyquist.
                             // ESP32 aceita 20 kHz .. 2 MHz.

#define DECIM       5        // media de 5 amostras ao REGISTRAR (100k -> 20 kS/s).
                             // A deteccao de borda continua na taxa cheia.

#define JANELA_N    8192     // amostras por captura (modo 2) = 82 ms
#define PRE_TRIG    1024     // amostras guardadas ANTES do disparo (10 ms)

// ---- cadeia de medida: R1 e R2 MEDIDOS no multimetro, nao os nominais ----
//
// R2 = 1k0 -> razao 48:1. E o divisor PROVISORIO, e por sorte e tambem o que
// ha em casa. Ele poe 60 V em 1250 mV e aguenta ate 117 V dentro da faixa
// linear do ADC (150..2450 mV) - de proposito, porque o pico real do flyback
// ainda nao foi medido com instrumento que sirva (multimetro nao pega 300 us).
//
// DEPOIS de medir o pico no modo 2, fechar o valor definitivo por
//      R2 = R1 / (V_pico/2,3 - 1)      -> 60 V da 1k8 ; 90 V da 1k2
// e atualizar esta linha. Ver Relatorio_010, secao 7.
// 19/11/2026: calibrado por INJECAO em tres pontos, com multimetro.
//   entrada do divisor .... 4,912 V
//   no R1-R2 .............. 0,214 V   -> divisor = 22,95:1 (47k/2k2, confere)
//   GPIO34 ................ 0,300 V   -> o amp NAO e ganho 1, e 1,40
//   entrada em 0 V -> GPIO34 em 0 V   -> nao ha offset, e ganho mesmo
// Transferencia ponta a ponta: 4,912/0,300 = 16,373:1. Ela entra aqui dividida
// em duas partes: DIV_RATIO guarda o divisor fisico e CAL_GANHO corrige o amp
// (volts_para_ecu faz v * DIV_RATIO * CAL_GANHO + CAL_OFFSET).
// O R2 montado e 2k2 (ja foi 1k8). O Sallen-Key tinha dois 47k no lugar do
// 4k7; foram trocados em 19/11, mas o ganho de 1,40 indica que a rede de
// ganho do amp ainda nao e a do projeto - conferir quando sobrar bancada.
#define R1_MEDIDO   47000.0f
#define R2_MEDIDO   2200.0f
#define DIV_RATIO   ((R1_MEDIDO + R2_MEDIDO) / R2_MEDIDO)   // 22,364

// 16,373 (medido) / 22,364 (divisor) = 0,7321: corrige o ganho de 1,40 do amp.
#define CAL_GANHO   0.7321f  // correcao do ajuste linear de 3 pontos
#define CAL_OFFSET  0.000f   // volts: medido zero com a entrada em 0 V (19/11)

// ---- trigger: o bico e comandado por BAIXO LADO, o evento e borda de DESCIDA
// ATENCAO ao escolher este valor. Com o divisor de 48:1, os 14 V de repouso
// viram 292 mV no pino e o piso do ADC (contagem 0) ja fica em ~131 mV. Ou
// seja: TUDO abaixo de ~6,3 V na ECU esta esmagado na contagem zero e o ADC
// nao enxerga. Um limiar abaixo disso vira raw 0, e a comparacao "s < trig"
// nunca e verdadeira - o detector nao dispara nunca, com ou sem sinal.
// Foi exatamente o que aconteceu com TRIG_V_ECU = 6.30f.
//
// 9,80 V e o meio da faixa VISIVEL (6,3 a 14 V), nao o meio da excursao real.
// Funciona, mas o cancelamento de vies do Relatorio 012 depende do limiar
// estar em 50% da excursao VERDADEIRA - entao a largura aqui tem desvio
// residual. Para medida final: trocar R2 para 1k8 (razao 27,1:1), por
// R2_MEDIDO 1800.0f e voltar para TRIG 7.00 / HIST 1.40.
#define TRIG_V_ECU  7.00f    // limiar, em volts na ECU.
                             // Com a razao antiga (48:1 / 27:1) 7 V caia em
                             // ~146 mV, em cima do offset de 142 mV do ADC em
                             // raw 0 - por isso o aviso de "nao baixar para 7".
                             // Com 18,509:1 isso nao vale mais: 7 V = 378 mV,
                             // bem acima do piso, e o repouso de 14 V da
                             // 756 mV. 7 V e metade da excursao VERDADEIRA
                             // (0 a 14 V), que e o que o Relatorio 012 pede
                             // para o cancelamento de vies da largura.
#define HIST_V_ECU  1.40f     // histerese: sobe em 8,40 V (= 454 mV no pino).

// ----------------------------------------------------------------------------
//  AUTO-LIMIAR — mede a excursao real antes de comecar, em vez de supor.
//  Com ele ligado, TRIG_V_ECU e HIST_V_ECU acima sao ignorados.
// ----------------------------------------------------------------------------
// 19/11/2026 - DESLIGADO. O auto-limiar poe o limiar no meio de (min, max), e
// com o motor ligado o max e o PICO DE FLYBACK (34 V), nao o repouso (14 V).
// Resultado medido: limiares em 15,3 e 18,8 V, ACIMA do repouso. O detector
// passou a medir a duracao do flyback (0,59 ms), nao a largura da injecao.
// A excursao que interessa e 0 a 14 V, e o limiar correto e 7,00 V fixo.
// So religar se o sinal perder o flyback (medida direta no terminal do bico).
#define AUTO_LIMIAR    0     // 1 = descobre o limiar olhando o sinal
                             // 0 = usa TRIG_V_ECU / HIST_V_ECU fixos
#define AUTO_JANELA_S  2     // segundos de observacao antes de medir
#define AUTO_MIN_PP    40    // excursao minima (contagens) para confiar.
                             // Abaixo disso o limiar cai no ruido e o
                             // firmware avisa em vez de inventar evento.

#define CONFIRMA    3        // amostras CONSECUTIVAS necessarias para aceitar
                             // uma borda (3 x 10 us = 30 us).

// ----------------------------------------------------------------------------
//  MODO 4 - ANATOMIA DO EVENTO
// ----------------------------------------------------------------------------
//  Por que 10% / 50% / 90% e nao um limiar so:
//
//  O modo 3 cronometra entre duas passagens pelo MESMO limiar. Isso da a
//  largura "a 50%" (IEEE Std 181) e nada mais - e por construcao ela INCLUI
//  metade da subida e metade da descida. Se a borda for lenta, os 3,72 ms
//  medidos nao sao 3,72 ms de bico aberto.
//
//  Com tres niveis da para desmontar o numero:
//      t_subida  = 10% -> 90%     (quanto tempo a borda leva)
//      larg_90   = 90% -> 90%     (o PLATO: o trecho realmente comandado)
//      larg_50   = 50% -> 50%     (a largura convencional, comparavel ao CAN)
//      t_descida = 90% -> 10%     (a volta; num bico, e onde mora o flyback)
//  E vale sempre  larg_50 ~= larg_90 + (t_subida + t_descida)/2.
//  Se larg_50 e larg_90 derem quase iguais, a borda e rapida e o 3,72 ms do
//  modo 3 estava certo. Se derem muito diferentes, a borda esta comendo o
//  numero - e ai o que importa e larg_90.
// ----------------------------------------------------------------------------
#define ANAT_PRE        256   // amostras guardadas ANTES do disparo (2,56 ms).
                              // Servem para medir a linha de base do proprio
                              // evento, em vez de supor que ela e zero.
#define ANAT_N          2048  // janela total por evento (20,5 ms @ 100 kS/s).
                              // Tem de caber pulso + volta a base com folga.
#define ANAT_BLOCO      32    // eventos por bloco de estatistica.
#define ANAT_DUMP       0     // 1 = despeja a forma de onda de UM evento por
                              //     bloco (a resposta "tensao ao longo do
                              //     tempo"). 0 = so as estatisticas.
#define ANAT_DUMP_DECIM 2     // 1 linha a cada N amostras no despejo.
                              // 2 -> 20 us por linha, ~1000 linhas por evento.
#define ANAT_DUMP_MARGEM 64   // amostras impressas depois do fim do pulso.

// ----------------------------------------------------------------------------
//  ANAT_ONDA - forma de onda de TODOS os eventos, para montar V(t) fora do ESP32
// ----------------------------------------------------------------------------
//  Por que nao sai a onda continua, amostra a amostra:
//     100 kS/s em texto = 1,7 MB/s. O UART a 115200 entrega 11,5 kB/s.
//     Sao 148x. Nem em binario cabe (17x). Nao e limitacao de codigo, e do fio.
//
//  A saida: nao mandar o que nao tem informacao. 95,6% do ciclo o sinal esta
//  parado no repouso. Mandando so a JANELA em volta de cada evento, decimada,
//  cabe - e nao se perde nada, porque o que ficou de fora e sabidamente a linha
//  de base. Cada linha leva o tempo ABSOLUTO desde o boot, entao da para
//  remontar a linha do tempo inteira do lado do PC.
//
//     ANAT_ONDA_DECIM 5  -> 20 kS/s -> ~100 amostras por evento -> 23 kB/s
//  Isso exige o console em 921600 baud (fica em ~20% do canal). Em 115200
//  NAO cabe: use ANAT_ONDA_DECIM 10 (10 kS/s), que fica no limite.
//
//  Para subir o baud:  idf.py menuconfig
//     Component config > ESP System Settings > Channel for console output
//        > UART console baud rate = 921600
//     e depois  idf.py -p COM3 monitor -b 921600
//
//  Formato, uma linha por amostra:   $W,<evento>,<t_abs_us>,<raw>
//  t_abs_us = microssegundos desde a primeira amostra do ADC. E o mesmo relogio
//  que gera as amostras, entao nao ha deriva entre tempo e sinal.
// ----------------------------------------------------------------------------
//  QUANDO capturar: so na MUDANCA DE REGIME.
//  A forma da onda nao depende da largura. A borda de descida (~50 us) e o
//  flyback (~650 us) sao fixados pela indutancia do bico e pelo grampo interno
//  da ECU - nao mudam se o pulso for 3 ms ou 8 ms. O que estica e SO o plato.
//  Logo, uma onda de referencia por regime basta: com ela e a largura medida
//  de cada evento, qualquer evento se reconstroi fora do ESP32.
//  Marcha lenta da uma; abrir o acelerador da outra; e so.
#define ONDA_SO_MUDANCA  1    // 1 = captura so quando o regime muda
                              // 0 = captura TODOS os eventos (gasta o UART)
#define ONDA_BANDA_PCT   8    // "mesmo regime" = periodo E largura dentro
                              // de +-8% da referencia atual

#define ANAT_ONDA        1    // 1 = despeja a janela de TODOS os eventos
// LIMITE DE TAXA (20/09). Com ONDA_SO_MUDANCA 0 toda forma de onda era
// enviada. A 1 Mbaud (100 kB/s) isso satura acima de ~3200 rpm: o printf
// bloqueia, o buffer do ADC (41 ms) transborda, amostras somem da contagem
// e o PERIODO encurta - foi o rpm de 20000 no visor de 20/09. O grafico
// tambem "atrasa", porque a fila cresce sem parar.
// Com 4 ondas por segundo da para assistir e a banda fica limitada.
#define ONDA_MAX_HZ      4    // no maximo N formas de onda por segundo (0 = sem limite)

#define ANAT_ONDA_DECIM  10   // 19/11: era 5 (20 kS/s). A 1 Mbps o UART da
                              // ~100 kB/s e a onda de TODOS os eventos a 20 kS/s
                              // passa disso ja em marcha lenta - em aceleracao
                              // satura e perde $R junto. 10 = 10 kS/s: 300
                              // pontos no pulso de 3 ms, metade da banda.
                              // 10 = 10 kS/s (cabe em 115200, no limite)
// ----------------------------------------------------------------------------
//  POLARIDADE - fixa, nao adivinhada (corrigido em 18/09)
// ----------------------------------------------------------------------------
//  O sinal do bico tem TRES niveis, nao dois:
//        injecao ~0    repouso ~500    flyback ~2365   (contagens)
//  A deteccao automatica antiga punha o limiar no MEIO de (min,max) = 1182 e
//  perguntava "de que lado o sinal passa mais tempo?". Resposta: embaixo, em
//  99,6% do tempo - porque o repouso E a injecao estao os DOIS abaixo de 1182.
//  Ela concluia "o pulso sobe" e passava a cronometrar o FLYBACK como se fosse
//  a injecao: l_50 = 0,300 ms, t_desc = 17790 us, V_base = 3,85 V. Foi o que
//  aconteceu no log de 18/09 a partir do evento 101.
//
//  A fisica nao e ambigua: o bico e comandado por BAIXO LADO. Em repouso os
//  dois terminais estao em +12 V; a ECU aterra o pino 2 para injetar; no
//  desligamento a bobina devolve o flyback para cima. Logo o pulso SEMPRE
//  desce. Nao ha o que descobrir - so ha o que errar.
#define BICO_POLARIDADE  1    // 1 = pulso DESCE (bico low-side - use este)
                              // 2 = pulso SOBE
                              // 0 = automatico (pelo TEMPO de cada lado do
                              //     repouso, nao pelo meio de min/max)

#define ANAT_ONDA_PRE    120  // amostras antes do 50% de descida (1,2 ms)
#define ANAT_ONDA_POS    160  // amostras depois do 10% de volta  (1,6 ms)
                             //
                             // Sem isto, UMA amostra fora de lugar vira um
                             // evento inteiro. E elas acontecem: o SAR do ADC
                             // nao assenta em uma amostra quando a fonte tem
                             // alguns kohm e o sinal salta de uma vez, entao
                             // cada transicao produz um valor intermediario.
                             //
                             // 30 us e 100x menor que o pulso de 3 ms, e o
                             // atraso e o MESMO nas duas bordas - a largura
                             // medida nao muda, so fica imune ao glitch.

// ---- o filtro montado ja e anti-aliasing? ----
#define FILTRO_ANTIALIAS 0   // 0 = montagem atual (4k7 + 0,5nF, fc 58 kHz).
                             //     O firmware avisa no boot e segue rodando:
                             //     tempos continuam validos, espectro nao.
                             // 1 = depois de por C_a=10nF e C_b=4n7
                             //     (fc 4222 Hz, Q 0,720, -43 dB em Nyquist).

// ---- GERADOR DE SINAL DE TESTE (bancada, sem moto) ----
//
// Faz o proprio ESP32 produzir um pulso identico ao do bico: nivel ALTO em
// repouso, indo a ZERO por BICO_SIM_MS a cada periodo. Serve para validar
// TODA a cadeia de medida de tempo sem depender da moto nem dos capacitores.
//
// LIGACAO (loopback direto, sem circuito):
//        GPIO23 ---[ 4k7 ]--- GPIO34
//
// O 4k7 e so protecao; o sinal e digital 0/3,3 V. Com o circuito montado,
// ligue o GPIO23 na ENTRADA do divisor no lugar do fio da ECU.
//
// O modo 3 tem que devolver largura = BICO_SIM_MS. Se devolver, a medida de
// tempo esta correta e o que faltar depois e so o analogico.
#define BICO_SIMULA   0        // 1 = liga o gerador. 0 = sinal vem de fora.
#define BICO_SIM_GPIO 23       // pino gerador (livre: TWAI usa 25 e 27)
#define BICO_SIM_HZ   12       // 12 Hz -> periodo 83,33 ms (= 1440 rpm em 4T)
#define BICO_SIM_MS   3.0f     // largura do pulso simulado, em ms

// ---- desenho ASCII (modo 2 em texto) ----
#define PLOT_COLS   100
#define PLOT_ROWS   18

// ============================================================

static const char *TAG = "BICO";

#define ADC_UNIT_USADA   ADC_UNIT_1
#define ADC_CANAL        ADC_CHANNEL_6      // GPIO34
#define ADC_ATTEN_USADA  ADC_ATTEN_DB_12    // ~0..3,1 V
#define ADC_BITS         ADC_BITWIDTH_12

static adc_cali_handle_t s_cali = NULL;
static bool              s_cali_ok = false;

// ---------------------------------------------------------------------------
//  Calibracao. A referencia do ADC do ESP32 NAO e o rail de 3,3 V: e um bandgap
//  interno que varia de 1000 a 1200 mV entre chips. Multiplicado por 27, isso
//  daria ate 6 V de erro. O eFuse guarda o Vref real deste chip.
// ---------------------------------------------------------------------------
static void cali_init(void)
{
    adc_cali_line_fitting_config_t cfg = {
        .unit_id = ADC_UNIT_USADA, .atten = ADC_ATTEN_USADA, .bitwidth = ADC_BITS,
    };
    if (adc_cali_create_scheme_line_fitting(&cfg, &s_cali) == ESP_OK) {
        s_cali_ok = true;
        ESP_LOGI(TAG, "calibracao de fabrica: OK (line fitting)");
    } else {
        ESP_LOGW(TAG, "calibracao de fabrica INDISPONIVEL - usando 3,3/4095 nominal.");
        ESP_LOGW(TAG, "  a medida absoluta pode errar ate 10%%. Calibre por 3 pontos.");
    }
}

static inline float raw_para_volts(int raw)
{
    if (s_cali_ok) {
        int mv = 0;
        if (adc_cali_raw_to_voltage(s_cali, raw, &mv) == ESP_OK) return mv / 1000.0f;
    }
    return raw * 3.3f / 4095.0f;
}
static inline float volts_para_ecu(float v) { return v * DIV_RATIO * CAL_GANHO + CAL_OFFSET; }

// limiar em volts -> contagem bruta (busca binaria: a curva nao e linear)
static int ecu_para_raw(float v_ecu)
{
    float alvo = (v_ecu - CAL_OFFSET) / (DIV_RATIO * CAL_GANHO);
    int lo = 0, hi = 4095;
    while (lo < hi) { int m = (lo + hi) / 2;
                      if (raw_para_volts(m) < alvo) lo = m + 1; else hi = m; }
    return lo;
}

// ---------------------------------------------------------------------------
//  Gerador de teste, por hardware (LEDC). Nao ocupa CPU e nao tem jitter de
//  software - se fosse uma task com vTaskDelay, o tick de 10 ms do FreeRTOS
//  ja seria 3x maior que o pulso que queremos gerar.
// ---------------------------------------------------------------------------
#if BICO_SIMULA
static void simulador_init(void)
{
    const float per_ms = 1000.0f / BICO_SIM_HZ;
    // O bico e ativo em BAIXO: fica ALTO em repouso e vai a zero no pulso.
    const float frac_alto = 1.0f - (BICO_SIM_MS / per_ms);
    const uint32_t duty = (uint32_t)(frac_alto * ((1 << 14) - 1) + 0.5f);

    ledc_timer_config_t t = {
        .speed_mode      = LEDC_LOW_SPEED_MODE,
        .duty_resolution = LEDC_TIMER_14_BIT,
        .timer_num       = LEDC_TIMER_3,
        .freq_hz         = BICO_SIM_HZ,
        .clk_cfg         = LEDC_AUTO_CLK,
    };
    ESP_ERROR_CHECK(ledc_timer_config(&t));
    ledc_channel_config_t c = {
        .gpio_num   = BICO_SIM_GPIO,
        .speed_mode = LEDC_LOW_SPEED_MODE,
        .channel    = LEDC_CHANNEL_7,
        .timer_sel  = LEDC_TIMER_3,
        .duty       = duty,
        .hpoint     = 0,
    };
    ESP_ERROR_CHECK(ledc_channel_config(&c));

    ESP_LOGW(TAG, "=============================================================");
    ESP_LOGW(TAG, "GERADOR DE TESTE LIGADO no GPIO%d", BICO_SIM_GPIO);
    ESP_LOGW(TAG, "  ligue:  GPIO%d ---[ 4k7 ]--- GPIO34", BICO_SIM_GPIO);
    ESP_LOGW(TAG, "  pulso  = %.3f ms   periodo = %.2f ms   duty = %.2f %%",
             BICO_SIM_MS, per_ms, BICO_SIM_MS / per_ms * 100.0f);
    ESP_LOGW(TAG, "  o modo 3 TEM QUE devolver largura = %.3f ms e rpm = %.0f",
             BICO_SIM_MS, 120000.0f / per_ms);
    ESP_LOGW(TAG, "  NAO use com a moto ligada: por BICO_SIMULA em 0 antes.");
    ESP_LOGW(TAG, "=============================================================");
}
#endif

// ===========================================================================
//  MODO 1 - VOLTIMETRO
// ===========================================================================
static void modo_voltimetro(void)
{
    adc_oneshot_unit_handle_t h;
    adc_oneshot_unit_init_cfg_t ucfg = { .unit_id = ADC_UNIT_USADA };
    ESP_ERROR_CHECK(adc_oneshot_new_unit(&ucfg, &h));
    adc_oneshot_chan_cfg_t ccfg = { .atten = ADC_ATTEN_USADA, .bitwidth = ADC_BITS };
    ESP_ERROR_CHECK(adc_oneshot_config_channel(h, ADC_CANAL, &ccfg));

    ESP_LOGI(TAG, "MODO 1: VOLTIMETRO - media de 256 amostras, 5 leituras/s");
    ESP_LOGI(TAG, "DIV_RATIO = %.3f  (R1=%.0f  R2=%.0f)", DIV_RATIO, R1_MEDIDO, R2_MEDIDO);
    ESP_LOGI(TAG, "esperado: 9 V -> ~233 bruto | 14 V -> ~362 | 16 V -> ~414");

#if !BICO_CSV
    printf("\n");
    printf("   bruto    V_pino      V_ECU    faixa\n");
    printf("  ------   -------   --------   -------\n");
#endif

    while (1) {
        int32_t acc = 0, mn = 4095, mx = 0;
        for (int i = 0; i < 256; i++) {
            int r = 0; adc_oneshot_read(h, ADC_CANAL, &r);
            acc += r; if (r < mn) mn = r; if (r > mx) mx = r;
        }
        int   media = acc / 256;
        float vp    = raw_para_volts(media);
        float vecu  = volts_para_ecu(vp);
#if BICO_CSV
        printf("$V,%d,%.4f,%.2f,%d\n", media, vp, vecu, (int)(mx - mn));
#else
        const char *faixa = (vp < 0.150f) ? "BAIXA" : (vp > 2.450f ? "ALTA!" : "ok");
        printf("  %6d   %6.4f V   %7.2f V   %-5s  (ruido pp: %d)\n",
               media, vp, vecu, faixa, (int)(mx - mn));
#endif
        vTaskDelay(pdMS_TO_TICKS(200));
    }
}

// ===========================================================================
//  MODOS 2 e 3 - amostragem continua por DMA
// ===========================================================================
#if BICO_MODO == 2 || BICO_MODO == 3 || BICO_MODO == 4

#define FRAME_BYTES  1024
static adc_continuous_handle_t s_adc = NULL;
static uint8_t   s_frame[FRAME_BYTES];
static uint32_t  s_fb = 0, s_fp = 0;      // bytes validos / posicao de leitura
static bool      s_t0_pend = true;
static int64_t   s_t0_us = 0;

// Transbordo do pool do driver de ADC (21/09). E o UNICO sinal confiavel de
// perda de amostra: o driver chama isto quando o DMA nao tem onde escrever
// porque a tarefa atrasou a leitura. O teste antigo (periodo por amostras x
// esp_timer, tolerancia de 2%) dava falso positivo em ~57% dos eventos: o
// esp_timer e lido quando o FRAME e processado, e um frame tem 512 amostras
// (5,12 ms), com ate 8 frames na fila. Em marcha lenta 2% sao 1,4 ms, bem
// menos que esse jitter. Prova com o log de 21/09: somando os periodos, o
// tempo contado em amostras e o do relogio batem em 0,02% ao longo de 142 s.
static volatile uint32_t s_ovf = 0;
static bool IRAM_ATTR adc_ovf_cb(adc_continuous_handle_t h,
                                 const adc_continuous_evt_data_t *e, void *u)
{
    (void)h; (void)e; (void)u;
    s_ovf++;
    return false;
}

static void continuo_init(void)
{
    adc_continuous_handle_cfg_t hcfg = {
        .max_store_buf_size = FRAME_BYTES * 8, .conv_frame_size = FRAME_BYTES,
    };
    ESP_ERROR_CHECK(adc_continuous_new_handle(&hcfg, &s_adc));
    adc_digi_pattern_config_t pat = {
        .atten = ADC_ATTEN_USADA, .channel = ADC_CANAL,
        .unit = ADC_UNIT_USADA, .bit_width = ADC_BITS,
    };
    adc_continuous_config_t ccfg = {
        .pattern_num = 1, .adc_pattern = &pat, .sample_freq_hz = FS_HZ,
        .conv_mode = ADC_CONV_SINGLE_UNIT_1, .format = ADC_DIGI_OUTPUT_FORMAT_TYPE1,
    };
    ESP_ERROR_CHECK(adc_continuous_config(s_adc, &ccfg));
    adc_continuous_evt_cbs_t cbs = { .on_pool_ovf = adc_ovf_cb };
    ESP_ERROR_CHECK(adc_continuous_register_event_callbacks(s_adc, &cbs, NULL));
    ESP_ERROR_CHECK(adc_continuous_start(s_adc));
    ESP_LOGI(TAG, "ADC continuo: GPIO34 @ %d S/s (%.1f us por amostra)",
             FS_HZ, 1e6f / FS_HZ);
}

// Proxima amostra, em ordem, sem perder nenhuma. O frame PERSISTE entre
// chamadas - ler um frame novo a cada amostra descartaria 511 de cada 512.
static uint16_t proxima_amostra(void)
{
    for (;;) {
        while (s_fp + SOC_ADC_DIGI_RESULT_BYTES <= s_fb) {
            adc_digi_output_data_t *p = (adc_digi_output_data_t *)&s_frame[s_fp];
            s_fp += SOC_ADC_DIGI_RESULT_BYTES;
            if (p->type1.channel != ADC_CANAL) continue;
            return p->type1.data;
        }
        uint32_t lidos = 0;
        if (adc_continuous_read(s_adc, s_frame, FRAME_BYTES, &lidos,
                                pdMS_TO_TICKS(200)) != ESP_OK) lidos = 0;
        if (s_t0_pend && lidos) { s_t0_us = esp_timer_get_time(); s_t0_pend = false; }
        s_fb = lidos; s_fp = 0;
    }
}
#endif

// ---------------------------------------------------------------------------
//  MODO 2 - OSCILOSCOPIO
// ---------------------------------------------------------------------------
#if BICO_MODO == 2
static uint16_t s_janela[JANELA_N];
static uint16_t s_ring[PRE_TRIG];

#if !BICO_CSV
// Desenha a forma de onda em ASCII. Cada coluna e o MAXIMO do seu intervalo -
// com media, um pico de 300 us em 82 ms sumiria.
static void plot_ascii(void)
{
    static uint16_t col[PLOT_COLS];
    int passo = JANELA_N / PLOT_COLS;
    uint16_t mn = 4095, mx = 0;
    for (int c = 0; c < PLOT_COLS; c++) {
        uint16_t m = 0, lo = 4095;
        for (int k = 0; k < passo; k++) {
            uint16_t v = s_janela[c * passo + k];
            if (v > m) m = v;
            if (v < lo) lo = v;
        }
        col[c] = m;
        if (m > mx) mx = m;
        if (lo < mn) mn = lo;
    }
    if (mx == mn) mx = mn + 1;

    printf("\n  V_ECU\n");
    for (int r = 0; r < PLOT_ROWS; r++) {
        int nivel = mx - (mx - mn) * r / (PLOT_ROWS - 1);
        printf("  %6.1f |", volts_para_ecu(raw_para_volts(nivel)));
        for (int c = 0; c < PLOT_COLS; c++) {
            int prox = mx - (mx - mn) * (r + 1) / (PLOT_ROWS - 1);
            putchar((col[c] >= prox && col[c] <= nivel) ? '*' :
                    (col[c] > nivel ? ' ' : ' '));
        }
        putchar('\n');
    }
    printf("         +");
    for (int c = 0; c < PLOT_COLS; c++) putchar('-');
    printf("\n         %-50.1f%50.1f\n",
           -PRE_TRIG * 1000.0f / FS_HZ, (JANELA_N - PRE_TRIG) * 1000.0f / FS_HZ);
    printf("         tempo [ms]   (0 = disparo)\n");
}
#endif

static void modo_osciloscopio(void)
{
    continuo_init();
    const int trig = ecu_para_raw(TRIG_V_ECU);
    const int hist = ecu_para_raw(TRIG_V_ECU + HIST_V_ECU);
    ESP_LOGI(TAG, "MODO 2: OSCILOSCOPIO - trigger %.1f V (bruto %d), borda de descida",
             TRIG_V_ECU, trig);
    ESP_LOGI(TAG, "janela %d amostras = %.1f ms, pre-trigger %.1f ms",
             JANELA_N, JANELA_N * 1000.0f / FS_HZ, PRE_TRIG * 1000.0f / FS_HZ);

    while (1) {
        size_t idx = 0; bool armado = false;
        while (1) {
            uint16_t s = proxima_amostra();
            s_ring[idx % PRE_TRIG] = s; idx++;
            if (idx < PRE_TRIG) continue;
            if (!armado) { if (s > hist) armado = true; continue; }
            if (s < trig) break;
        }
        for (int k = 0; k < PRE_TRIG; k++) s_janela[k] = s_ring[(idx + k) % PRE_TRIG];
        for (int k = PRE_TRIG; k < JANELA_N; k++) s_janela[k] = proxima_amostra();

        // metricas da janela
        uint16_t mx = 0; uint32_t soma = 0;
        for (int i = 0; i < JANELA_N; i++) { if (s_janela[i] > mx) mx = s_janela[i]; soma += s_janela[i]; }

#if BICO_CSV
        printf("$W,inicio,t0_us=%lld,fs=%d,decim=%d,n=%d,div=%.4f\n",
               (long long)s_t0_us, FS_HZ, DECIM, JANELA_N / DECIM, DIV_RATIO);
        printf("t_us,bruto,v_pino,v_ecu\n");
        for (int i = 0; i + DECIM <= JANELA_N; i += DECIM) {
            uint32_t a = 0;
            for (int k = 0; k < DECIM; k++) a += s_janela[i + k];
            int m = a / DECIM; float v = raw_para_volts(m);
            printf("%.1f,%d,%.4f,%.2f\n",
                   (i - PRE_TRIG) * (1e6f / FS_HZ), m, v, volts_para_ecu(v));
        }
        printf("$W,fim\n");
#else
        printf("\n===== captura em t0 = %lld us =====\n", (long long)s_t0_us);
        plot_ascii();
        printf("  pico  = %6.2f V   (bruto %d)\n", volts_para_ecu(raw_para_volts(mx)), mx);
        printf("  medio = %6.2f V\n", volts_para_ecu(raw_para_volts(soma / JANELA_N)));
        printf("  janela: %d amostras a %d S/s = %.1f ms\n\n",
               JANELA_N, FS_HZ, JANELA_N * 1000.0f / FS_HZ);
#endif
        vTaskDelay(pdMS_TO_TICKS(3000));
    }
}
#endif

// ---------------------------------------------------------------------------
//  MODO 3 - EVENTO (uma linha por injecao)
// ---------------------------------------------------------------------------
#if BICO_MODO == 3
static void modo_evento(void)
{
    continuo_init();
    const float dt_us = 1e6f / FS_HZ;
    int trig, hist;

    ESP_LOGI(TAG, "MODO 3: EVENTO - uma linha por injecao");

#if AUTO_LIMIAR
    // ----------------------------------------------------------------------
    //  Limiar medido, nao suposto.
    //  Fixar o limiar em volts da ECU ja falhou duas vezes: com o divisor de
    //  48:1 e o offset do ADC, 6,30 V virou contagem 0 e o detector nunca
    //  disparou. E qualquer valor fixo erra de novo se a atenuacao mudar -
    //  divisor diferente, contato ruim, outro exemplar de ESP32.
    //  Aqui o firmware OLHA o sinal primeiro, descobre a excursao real e poe
    //  os dois limiares simetricos em torno de 50% dela, que e a condicao do
    //  Relatorio 012 para o vies de largura se cancelar.
    // ----------------------------------------------------------------------
    {
        int obs_min = 4095, obs_max = 0;
        uint32_t alvo = (uint32_t)FS_HZ * AUTO_JANELA_S;
        ESP_LOGI(TAG, "auto-limiar: observando o sinal por %d s...", AUTO_JANELA_S);
        for (uint32_t k = 0; k < alvo; k++) {
            uint16_t s = proxima_amostra();
            if (s < obs_min) obs_min = s;
            if (s > obs_max) obs_max = s;
        }
        int pp = obs_max - obs_min;
        trig = obs_min + (pp * 45) / 100;    // desce em 45%
        hist = obs_min + (pp * 55) / 100;    // sobe  em 55%
        ESP_LOGI(TAG, "auto-limiar: min=%d max=%d pp=%d contagens", obs_min, obs_max, pp);
        ESP_LOGI(TAG, "  na ECU: %.2f V a %.2f V  (excursao %.2f V)",
                 volts_para_ecu(raw_para_volts(obs_min)),
                 volts_para_ecu(raw_para_volts(obs_max)),
                 volts_para_ecu(raw_para_volts(obs_max)) -
                 volts_para_ecu(raw_para_volts(obs_min)));
        if (pp < AUTO_MIN_PP) {
            ESP_LOGE(TAG, "  EXCURSAO PEQUENA DEMAIS (%d < %d contagens).", pp, AUTO_MIN_PP);
            ESP_LOGE(TAG, "  O limiar vai cair dentro do ruido e os eventos serao falsos.");
            ESP_LOGE(TAG, "  Confira a ligacao no terminal do bico antes de acreditar.");
            if (hist <= trig) hist = trig + 1;   // evita limiares colados
        }
    }
#else
    trig = ecu_para_raw(TRIG_V_ECU);
    hist = ecu_para_raw(TRIG_V_ECU + HIST_V_ECU);
#endif

    ESP_LOGI(TAG, "limiares em contagem: desce abaixo de %d, sobe acima de %d", trig, hist);
    ESP_LOGI(TAG, "confirmacao de borda: %d amostras (%.0f us)",
             CONFIRMA, CONFIRMA * 1e6f / FS_HZ);
#if BICO_CSV
    printf("$H,n,t_us,t_baixo_ms,t_alto_ms,periodo_ms,duty_baixo_pct,vmax_v,vmin_v,rpm_est\n");
#else
    printf("\n     n   t_baixo    t_alto   periodo   duty_b     Vmax     Vmin      rpm\n");
    printf("  ----   -------   -------   -------   ------   ------   ------   ------\n");
#endif

    // Medicao AGNOSTICA DE POLARIDADE. A versao anterior supunha que o pulso
    // era o trecho ABAIXO do limiar (repouso em 14 V, injecao em 0 V). Quando
    // o sinal chega invertido - linha de base em zero com espigas positivas -
    // aquela versao media os INTERVALOS entre espigas e chamava de "largura",
    // e o duty dava 97%. Agora os dois trechos sao cronometrados e impressos
    // lado a lado: t_baixo e t_alto. Qual dos dois e a injecao, quem decide e
    // quem le - e a soma dos dois e sempre o periodo.
    bool     baixo = false;        // estado atual
    bool     tem_baixo = false;    // ja fechou um trecho baixo?
    uint32_t n = 0, ev = 0;
    uint32_t t_tran = 0;           // amostra da ultima transicao confirmada
    uint32_t dur_baixo = 0;
    int      c_lo = 0, c_hi = 0;
    int      pico_a = 0, vale_a = 4095;   // extremos do trecho ALTO
    int      pico_b = 0, vale_b = 4095;   // extremos do trecho BAIXO

    // --- monitor de tensao -------------------------------------------------
    // Sai uma linha por segundo INDEPENDENTE de haver evento. Serve para
    // responder a pergunta que o log de evento nao responde: "chega sinal no
    // pino?". Mostra onde o sinal esta e onde os limiares estao, lado a lado.
    uint32_t mon_n = 0;
    uint64_t mon_soma = 0;
    int      mon_min = 4095, mon_max = 0;
    bool     sinal_ok = false;   // ha excursao suficiente para detectar?

    while (1) {
        uint16_t s = proxima_amostra();
        n++;

        mon_soma += s;
        if (s < mon_min) mon_min = s;
        if (s > mon_max) mon_max = s;
        if (++mon_n >= (uint32_t)FS_HZ) {          // 1 s de amostras
            float med   = (float)mon_soma / (float)mon_n;
            float v_pin = raw_para_volts((int)(med + 0.5f));
            float v_ecu = volts_para_ecu(v_pin);
#if BICO_CSV
            printf("$M,%.1f,%.4f,%.2f,%d,%d,%d,%lu\n",
                   med, v_pin, v_ecu, mon_min, mon_max, mon_max - mon_min,
                   (unsigned long)ev);
#else
            printf("  [mon] raw med=%6.1f  min=%4d  max=%4d  pp=%4d  |  "
                   "pino=%.4f V  ECU=%6.2f V  |  trig=%d hist=%d  |  eventos=%lu\n",
                   med, mon_min, mon_max, mon_max - mon_min,
                   v_pin, v_ecu, trig, hist, (unsigned long)ev);
#endif
            // 19/11/2026 - BUG CORRIGIDO: sinal_ok so era posto em true dentro
            // do #if AUTO_LIMIAR. Com AUTO_LIMIAR 0 ele ficava false para
            // sempre e o laco fazia continue em toda amostra: ZERO eventos,
            // com sinal perfeito no pino. Era essa a causa das duas falhas
            // anteriores do limiar fixo, nao o valor do limiar.
            // A verificacao "ha excursao?" vale para os dois modos; so o
            // calculo do limiar e que depende do AUTO_LIMIAR.
            int pp_win = mon_max - mon_min;
            sinal_ok = (pp_win >= AUTO_MIN_PP);
#if AUTO_LIMIAR
            // LIMIAR ADAPTATIVO: ver o comentario no MODO 4.
            if (sinal_ok) {
                trig = mon_min + (pp_win * 45) / 100;
                hist = mon_min + (pp_win * 55) / 100;
                if (hist <= trig) hist = trig + 1;
            }
#endif
            mon_n = 0; mon_soma = 0; mon_min = 4095; mon_max = 0;
        }

        if (!sinal_ok) { c_lo = 0; c_hi = 0; continue; }

        if (!baixo) {
            // ---- estado ALTO: acumula extremos e espera a descida ----
            if (s > pico_a) pico_a = s;
            if (s < vale_a) vale_a = s;
            if (s < trig) {
                if (++c_lo >= CONFIRMA) {
                    uint32_t fim = n - (CONFIRMA - 1);   // recua p/ a 1a da borda
                    uint32_t dur_alto = (t_tran && fim > t_tran) ? fim - t_tran : 0;

                    if (tem_baixo && dur_alto) {         // ciclo completo
                        float tb  = dur_baixo * dt_us / 1000.0f;
                        float ta  = dur_alto  * dt_us / 1000.0f;
                        float per = tb + ta;
                        float rpm = per > 0 ? 120000.0f / per : 0.0f;  // 4T
                        int   vmx = pico_a > pico_b ? pico_a : pico_b;
                        int   vmn = vale_a < vale_b ? vale_a : vale_b;
                        float vmax = volts_para_ecu(raw_para_volts(vmx));
                        float vmin = volts_para_ecu(raw_para_volts(vmn));
                        ev++;
#if BICO_CSV
                        link_printf("$I,%lu,%lld,%.3f,%.3f,%.3f,%.1f,%.2f,%.2f,%.0f\n",
                               (unsigned long)ev,
                               (long long)(s_t0_us + (int64_t)(fim * dt_us)),
                               tb, ta, per, per > 0 ? tb / per * 100.0f : 0.0f,
                               vmax, vmin, rpm);
#else
                        printf("  %4lu  %7.3f   %7.3f   %7.3f   %5.1f%%  %6.2f   %6.2f   %6.0f\n",
                               (unsigned long)ev, tb, ta, per,
                               per > 0 ? tb / per * 100.0f : 0.0f, vmax, vmin, rpm);
#endif
                    }
                    t_tran = fim;
                    baixo = true; c_lo = 0; c_hi = 0;
                    pico_b = 0; vale_b = 4095;
                }
            } else c_lo = 0;
        } else {
            // ---- estado BAIXO: acumula extremos e espera a subida ----
            if (s > pico_b) pico_b = s;
            if (s < vale_b) vale_b = s;
            if (s > hist) {
                if (++c_hi >= CONFIRMA) {
                    uint32_t fim = n - (CONFIRMA - 1);   // mesmo recuo: vies cancela
                    dur_baixo = (t_tran && fim > t_tran) ? fim - t_tran : 0;
                    t_tran = fim;
                    baixo = false; c_hi = 0; c_lo = 0;
                    tem_baixo = (dur_baixo > 0);
                    pico_a = 0; vale_a = 4095;
                }
            } else c_hi = 0;
        }
    }
}
#endif


// ---------------------------------------------------------------------------
//  MODO 4 - ANATOMIA DO EVENTO
//  Tres perguntas, tres saidas:
//    (a) quanto dos 3,72 ms e borda?      -> colunas t_sub / t_desc / l90 / l50
//    (b) com que frequencia os eventos     -> bloco [cadencia] a cada 32 eventos
//        ocorrem, e com que regularidade?
//    (c) quais as tensoes ao longo do      -> bloco [forma de onda], amostra a
//        tempo?                               amostra, em V no pino e na ECU
// ---------------------------------------------------------------------------
#if BICO_MODO == 4

static uint16_t s_anat[ANAT_N];
static uint16_t s_pre[ANAT_PRE];

// media/desvio/min/max de um vetor pequeno. Desvio AMOSTRAL (n-1): sao 32
// medidas de uma populacao maior, nao a populacao inteira.
static void estat(const float *v, int n, float *med, float *sig,
                  float *mn, float *mx)
{
    double soma = 0.0;
    *mn = v[0]; *mx = v[0];
    for (int i = 0; i < n; i++) {
        soma += v[i];
        if (v[i] < *mn) *mn = v[i];
        if (v[i] > *mx) *mx = v[i];
    }
    *med = (float)(soma / n);
    if (n < 2) { *sig = 0.0f; return; }
    double acc = 0.0;
    for (int i = 0; i < n; i++) { double d = v[i] - *med; acc += d * d; }
    *sig = (float)sqrt(acc / (n - 1));
}

// ---------------------------------------------------------------------------
//  Niveis do sinal por HISTOGRAMA, nao por min/max.
//  min/max sao dois pontos e qualquer espicula os define. A moda e onde o
//  sinal realmente mora: com ciclo util de 4%, o pico do histograma E o
//  repouso, por construcao. O fundo e o topo saem de percentis, que ignoram
//  a amostra solitaria mas nao ignoram um patamar de 3 ms.
//     bin = raw >> 3  ->  512 bins de 8 contagens (2 KB)
// ---------------------------------------------------------------------------
#define HB 512
static uint32_t s_hist[HB];

static void hist_zera(void) { for (int i = 0; i < HB; i++) s_hist[i] = 0; }
static inline void hist_soma(uint16_t raw) { s_hist[raw >> 3]++; }

static void hist_niveis(int *repouso, int *fundo, int *topo)
{
    uint32_t total = 0, pico = 0; int imoda = 0;
    for (int i = 0; i < HB; i++) {
        total += s_hist[i];
        if (s_hist[i] > pico) { pico = s_hist[i]; imoda = i; }
    }
    *repouso = imoda * 8 + 4;
    // Corte BAIXO de proposito para os extremos. O flyback decai depressa e
    // visita cada nivel por poucas amostras: um percentil generoso o apagaria
    // (foi o que aconteceu no primeiro teste - topo saiu 508 em vez de 2365).
    // 3 contagens ja descartam a espicula isolada e preservam o transitorio.
    uint32_t corte = 3; (void)total;
    int lo = imoda, hi = imoda;
    for (int i = 0; i < HB; i++)      if (s_hist[i] >= corte) { lo = i; break; }
    for (int i = HB - 1; i >= 0; i--) if (s_hist[i] >= corte) { hi = i; break; }
    *fundo = lo * 8 + 4;
    *topo  = hi * 8 + 4;
}

static void modo_anatomia(void)
{
    continuo_init();
    const float dt_us = 1e6f / FS_HZ;

    ESP_LOGI(TAG, "MODO 4: ANATOMIA - borda, cadencia e forma de onda");
#if ANAT_ONDA
    ESP_LOGW(TAG, "ANAT_ONDA LIGADO: sai $W,<ev>,<t_abs_us>,<raw> de TODOS os eventos");
    ESP_LOGW(TAG, "  decimacao %d -> %d S/s efetivos -> ~%.0f bytes/s a 13,75 Hz",
             ANAT_ONDA_DECIM, FS_HZ / ANAT_ONDA_DECIM,
             (ANAT_ONDA_PRE + ANAT_ONDA_POS + 400.0) / ANAT_ONDA_DECIM * 17.0 * 13.75);
    ESP_LOGW(TAG, "  o UART a 115200 entrega 11520 B/s. Se passar disso, SUBA O BAUD");
    ESP_LOGW(TAG, "  para 921600 (menuconfig) ou use ANAT_ONDA_DECIM 10.");
#endif

    // ---- 1. calibracao: niveis por histograma, polaridade por configuracao --
    int nv_repouso = 0, nv_fundo = 0, nv_topo = 0;
    bool pulso_sobe;
    {
        ESP_LOGI(TAG, "medindo os niveis do sinal por %d s...", AUTO_JANELA_S);
        hist_zera();
        uint32_t alvo = (uint32_t)FS_HZ * AUTO_JANELA_S;
        for (uint32_t k = 0; k < alvo; k++) hist_soma(proxima_amostra());
        hist_niveis(&nv_repouso, &nv_fundo, &nv_topo);

#if   BICO_POLARIDADE == 1
        pulso_sobe = false;
#elif BICO_POLARIDADE == 2
        pulso_sobe = true;
#else
        // automatico HONESTO: compara o TEMPO gasto de cada lado do REPOUSO
        // (nao do meio de min/max). A injecao dura ~4% do ciclo; o flyback
        // ~0,4%. O lado do pulso e o que acumula mais tempo.
        {
            uint32_t t_abaixo = 0, t_acima = 0;
            int marg = (nv_topo - nv_fundo) / 20; if (marg < 8) marg = 8;
            for (int i = 0; i < HB; i++) {
                int v = i * 8 + 4;
                if (v < nv_repouso - marg) t_abaixo += s_hist[i];
                if (v > nv_repouso + marg) t_acima  += s_hist[i];
            }
            pulso_sobe = (t_acima > t_abaixo);
            ESP_LOGI(TAG, "  tempo abaixo do repouso %lu | acima %lu",
                     (unsigned long)t_abaixo, (unsigned long)t_acima);
        }
#endif
        ESP_LOGI(TAG, "niveis (contagem): fundo=%d  repouso=%d  topo=%d",
                 nv_fundo, nv_repouso, nv_topo);
        ESP_LOGI(TAG, "  na ECU: fundo %.2f V | repouso %.2f V | topo %.2f V",
                 volts_para_ecu(raw_para_volts(nv_fundo)),
                 volts_para_ecu(raw_para_volts(nv_repouso)),
                 volts_para_ecu(raw_para_volts(nv_topo)));
        ESP_LOGI(TAG, "  pulso %s (BICO_POLARIDADE %d)",
                 pulso_sobe ? "SOBE" : "DESCE", BICO_POLARIDADE);
        if (abs(nv_repouso - nv_fundo) < AUTO_MIN_PP &&
            abs(nv_topo - nv_repouso) < AUTO_MIN_PP) {
            ESP_LOGE(TAG, "  SINAL PARADO: nao ha excursao em nenhum lado.");
            ESP_LOGE(TAG, "  Confira a ligacao antes de acreditar no que vier.");
        }
    }

    // Limiares entre o REPOUSO e o lado do pulso - o outro lado (o flyback)
    // fica de fora por construcao e nao dispara nada.
    float amp_obs, nv_lo, nv_hi;
    bool  sinal_ok;
    #define RECALC_LIMIARES()                                                  \
        do {                                                                   \
            amp_obs = pulso_sobe ? (float)(nv_topo - nv_repouso)               \
                                 : (float)(nv_repouso - nv_fundo);             \
            if (pulso_sobe) { nv_lo = nv_repouso + 0.40f * amp_obs;            \
                              nv_hi = nv_repouso + 0.60f * amp_obs; }          \
            else            { nv_hi = nv_repouso - 0.40f * amp_obs;            \
                              nv_lo = nv_repouso - 0.60f * amp_obs; }          \
            sinal_ok = (amp_obs >= AUTO_MIN_PP);                               \
        } while (0)
    RECALC_LIMIARES();
    ESP_LOGI(TAG, "limiares: dispara em %.0f, rearma em %.0f (excursao %.0f)",
             pulso_sobe ? nv_hi : nv_lo, pulso_sobe ? nv_lo : nv_hi, amp_obs);

    printf("\n     n    t_sub    l_90     l_50    t_desc   periodo   V_base   V_fundo"
           "   V_plato    V_fly\n");
    printf("            (us)    (ms)     (ms)     (us)      (ms)      (V)       (V)"
           "       (V)       (V)\n");
    printf("  ----   ------  -------  -------   ------   -------   ------    ------"
           "    ------   ------\n");

    static float v_l50[ANAT_BLOCO], v_per[ANAT_BLOCO];
    static float v_sub[ANAT_BLOCO], v_des[ANAT_BLOCO], v_l90[ANAT_BLOCO];
    static float v_vfly[ANAT_BLOCO];
    int    nb = 0;                 // eventos acumulados no bloco
    uint32_t ev = 0, blocos = 0;
    uint32_t n = 0;                // contador global de amostras
    uint32_t idx = 0;              // posicao no anel de pre-trigger
    uint32_t g_ant = 0;            // amostra global do 50% de subida anterior
    int64_t  t_ant = 0;            // relogio no evento anterior
    uint32_t n_perdidos = 0;       // eventos com perda de amostra detectada
    uint32_t ovf_ant = 0;          // s_ovf no evento anterior
    int64_t  t_ult_onda = 0;       // ultima forma de onda enviada
    (void)t_ult_onda;
    bool   tem_ant = false;
    bool   armado = false;         // ja voltou ao repouso? (evita redisparo)
    int    c = 0;
    uint32_t mon_n = 0; uint64_t mon_soma = 0;
    float    ref_per = 0.0f, ref_l50 = 0.0f;   // regime da ultima onda capturada
    (void)ref_per; (void)ref_l50;

    while (1) {
        uint16_t s = proxima_amostra();
        n++;
        s_pre[idx % ANAT_PRE] = s; idx++;

        // ---- monitor + limiares ADAPTATIVOS, uma vez por segundo -----------
        // Os niveis vem do HISTOGRAMA do ultimo segundo, nao de min/max: a
        // moda e o repouso, e os limiares ficam entre o repouso e o lado do
        // pulso. Assim o flyback nunca entra na conta do gatilho.
        hist_soma(s);
        mon_soma += s;
        if (++mon_n >= (uint32_t)FS_HZ) {
            int r2, f2, t2;
            hist_niveis(&r2, &f2, &t2);
            float med = (float)mon_soma / (float)mon_n;
            float exc = pulso_sobe ? (float)(t2 - r2) : (float)(r2 - f2);
            if (exc >= AUTO_MIN_PP) {
                nv_repouso = r2; nv_fundo = f2; nv_topo = t2;
                RECALC_LIMIARES();
            } else {
                sinal_ok = false;      // pausa: o limiar cairia dentro do ruido
            }
            printf("  [mon] med=%6.1f | fundo=%4d repouso=%4d topo=%4d | "
                   "repouso=%6.2f V | dispara=%.0f rearma=%.0f %s | eventos=%lu\n",
                   med, f2, r2, t2,
                   volts_para_ecu(raw_para_volts(r2)),
                   pulso_sobe ? nv_hi : nv_lo, pulso_sobe ? nv_lo : nv_hi,
                   sinal_ok ? "[ON]" : "[pausado]", (unsigned long)ev);
            mon_n = 0; mon_soma = 0; hist_zera();
        }

        if (idx < ANAT_PRE) continue;
        if (!sinal_ok) { c = 0; armado = false; continue; }

        // rearma quando o sinal volta para o lado do repouso
        if (!armado) {
            if (pulso_sobe ? (s < nv_lo) : (s > nv_hi)) armado = true;
            continue;
        }
        // disparo: CONFIRMA amostras consecutivas do lado do PULSO
        if (pulso_sobe ? (s > nv_hi) : (s < nv_lo)) { c++; } else { c = 0; continue; }
        if (c < CONFIRMA) continue;
        c = 0; armado = false;
        // Relogio lido AQUI, no disparo - nao depois da captura. A captura
        // tem duracao variavel (parada antecipada), e ler o relogio no fim
        // faria o instante de referencia andar junto com a largura do pulso:
        // uma mudanca de regime viraria "perda de amostra" que nao houve.
        int64_t t_trig = esp_timer_get_time();

        // ---- 2. captura: pre-trigger do anel + resto em tempo real --------
        for (int k = 0; k < ANAT_PRE; k++) s_anat[k] = s_pre[(idx + k) % ANAT_PRE];
        // As amostras da janela tambem alimentam o histograma e o monitor.
        // Sem isto o flyback NUNCA e contabilizado - ele acontece inteiro
        // dentro da janela capturada -, e a partir do 2o segundo o 'topo'
        // do histograma caia para o nivel de repouso.
        // PARADA ANTECIPADA (20/09). A janela era sempre de ANAT_N = 2048
        // amostras = 20,48 ms. Em marcha lenta (periodo 72 ms) sobra espaco;
        // acima de  120000 / 20,48 = 5859 rpm  o periodo fica MENOR que a
        // janela e a captura passa a engolir o evento seguinte - justo na
        // faixa de alto giro que o TCC precisa medir. Agora a captura para
        // assim que o pulso volta ao repouso e a cauda foi gravada com folga.
        int n_capt;
        {
            int cc = 0, pos_fim = -1, k;
            for (k = ANAT_PRE; k < ANAT_N; k++) {
                uint16_t sa = proxima_amostra();
                s_anat[k] = sa; n++;
                hist_soma(sa); mon_soma += sa; mon_n++;
                if (pos_fim < 0) {
                    bool rep = pulso_sobe ? (sa < nv_lo) : (sa > nv_hi);
                    if (rep) { if (++cc >= CONFIRMA) pos_fim = k; } else cc = 0;
                } else if (k >= pos_fim + ANAT_ONDA_POS + ANAT_DUMP_MARGEM) {
                    k++; break;
                }
            }
            n_capt = k;
        }
        uint32_t g_disp = n - (n_capt - ANAT_PRE);   // amostra global do disparo

        // ---- 3. analise da janela, ja em memoria --------------------------
        // Linha de base: media do pre-trigger, MENOS as ultimas amostras, que
        // ja pertencem a borda. Medir a base no proprio evento evita herdar o
        // erro de um valor global quando a bateria/alternador variam.
        int nbase = ANAT_PRE - 4 * CONFIRMA;
        if (nbase < 8) nbase = 8;
        double acc = 0.0;
        for (int k = 0; k < nbase; k++) acc += s_anat[k];
        float base = (float)(acc / nbase);

        // Fim PRELIMINAR do pulso: primeira volta confirmada ao lado do
        // repouso. Serve para limitar a busca do pico. Sem isso, o flyback
        // - que no G310 bate no grampo interno da ECU, ~55 V, MUITO acima do
        // repouso - entraria na conta do pico e bagunçaria os niveis 10/50/90.
        int fim_prelim = n_capt;
        { int cc = 0;
          for (int k = ANAT_PRE; k < n_capt; k++) {
              bool repouso = pulso_sobe ? (s_anat[k] < nv_lo) : (s_anat[k] > nv_hi);
              if (repouso) { if (++cc >= CONFIRMA) { fim_prelim = k; break; } }
              else cc = 0;
          } }

        // Pico: extremo no sentido do pulso, SO dentro do pulso.
        int pico = pulso_sobe ? 0 : 4095;
        for (int k = ANAT_PRE - CONFIRMA; k < fim_prelim; k++) {
            if (pulso_sobe ? (s_anat[k] > pico) : (s_anat[k] < pico)) pico = s_anat[k];
        }
        float amp = pico - base;                     // com sinal
        if (fabsf(amp) < AUTO_MIN_PP) continue;      // ruido, nao evento

        float L10 = base + 0.10f * amp;
        float L50 = base + 0.50f * amp;
        float L90 = base + 0.90f * amp;

        int busca = ANAT_PRE - 4 * CONFIRMA; if (busca < 0) busca = 0;

        // --------------------------------------------------------------
        //  ANCORAGEM NOS 50% (correcao de 18/09).
        //  A versao anterior procurava os seis cruzamentos em cadeia, cada
        //  um a partir do anterior, aceitando UMA amostra. Uma unica
        //  amostra de ruido logo apos o inicio do pulso era lida como
        //  "voltou aos 90%", e a linha saia com l_90 = 0,010 ms e
        //  t_desc = 3190 us - por isso o log de 18/09 alternava linhas
        //  boas e linhas absurdas no MESMO regime de motor.
        //  Agora os dois 50% sao achados com CONFIRMA amostras seguidas
        //  (a borda de 50% e a de maior inclinacao, logo a mais imune a
        //  ruido) e os 10%/90% sao procurados A PARTIR deles, para fora.
        //  Uma amostra isolada nao move mais nada.
        // --------------------------------------------------------------
        #define ATINGIU(v, nivel) (pulso_sobe ? ((v) >= (nivel)) : ((v) <= (nivel)))

        int i50r = -1, i50f = -1;
        { int cc = 0;
          for (int k = busca; k < n_capt; k++) {
              if (ATINGIU(s_anat[k], L50)) { if (++cc >= CONFIRMA) { i50r = k - (CONFIRMA - 1); break; } }
              else cc = 0;
          } }
        if (i50r < 0) continue;
        { int cc = 0;
          for (int k = i50r + CONFIRMA; k < n_capt; k++) {
              if (!ATINGIU(s_anat[k], L50)) { if (++cc >= CONFIRMA) { i50f = k - (CONFIRMA - 1); break; } }
              else cc = 0;
          } }

        int i10r = i50r, i90r = i50r, i90f = i50f, i10f = i50f;
        if (i50f > 0) {
            while (i10r > 0 && ATINGIU(s_anat[i10r - 1], L10)) i10r--;
            while (i90r < i50f && !ATINGIU(s_anat[i90r], L90)) i90r++;
            while (i90f > i50r && !ATINGIU(s_anat[i90f], L90)) i90f--;
            while (i10f < n_capt - 1 && ATINGIU(s_anat[i10f], L10)) i10f++;
        }

        if (i50f < 0) {
            // O pulso nao terminou dentro da janela. Dizer isso e melhor do que
            // imprimir uma largura truncada que parece medida.
            printf("  %4lu   (pulso mais longo que a janela de %.1f ms - "
                   "aumente ANAT_N)\n", (unsigned long)ev + 1,
                   n_capt * dt_us / 1000.0f);
            continue;
        }

        float t_sub = (i90r - i10r) * dt_us;
        float t_des = (i10f - i90f) * dt_us;
        float l90   = (i90f - i90r) * dt_us / 1000.0f;
        float l50   = (i50f - i50r) * dt_us / 1000.0f;

        // plato: media do trecho entre 90% e 90%, que e o valor de tensao que
        // realmente representa "bico comandado"
        double accp = 0.0; int np = 0;
        for (int k = i90r; k <= i90f; k++) { accp += s_anat[k]; np++; }
        float v_plato = np ? volts_para_ecu(raw_para_volts((int)(accp / np + 0.5))) : 0.0f;
        float v_base  = volts_para_ecu(raw_para_volts((int)(base + 0.5f)));
        float v_fundo = volts_para_ecu(raw_para_volts(pico));   // fundo do pulso

        // PICO DO FLYBACK (novo em 18/09). Antes nao havia coluna nenhuma com
        // este valor: 'pico' e o extremo NO SENTIDO DO PULSO (o fundo), e a
        // busca dele e limitada ao pulso justamente para o flyback nao entrar.
        // O flyback esta do lado OPOSTO e DEPOIS do pulso - precisa da sua
        // propria varredura. E o valor que mostra o grampo interno da ECU.
        int fly = pulso_sobe ? 4095 : 0;
        for (int k = i50f; k < n_capt; k++) {
            if (pulso_sobe ? (s_anat[k] < fly) : (s_anat[k] > fly)) fly = s_anat[k];
        }
        float v_fly = volts_para_ecu(raw_para_volts(fly));

        // Periodo medido de DUAS formas independentes:
        //   (a) contagem de amostras - precisa (10 us), mas MENTE se o driver
        //       do ADC perder amostras (buffer cheio porque o UART travou);
        //   (b) esp_timer - imune a perda de amostra, com jitter de us.
        // Em regime normal as duas concordam em menos de 0,1%. Quando
        // discordam, houve perda: o evento e marcado com '!' e vale o relogio.
        // Sem isto a perda de amostra vira rpm impossivel sem nenhum aviso.
        uint32_t g50   = g_disp + (i50r - ANAT_PRE);
        int64_t  t_ev  = t_trig + (int64_t)((i50r - ANAT_PRE) * dt_us);
        float per = 0.0f, per_rel = 0.0f;
        bool  perdeu = false;
        if (tem_ant && g50 > g_ant)  per     = (g50 - g_ant) * dt_us / 1000.0f;
        if (tem_ant && t_ev > t_ant) per_rel = (float)(t_ev - t_ant) / 1000.0f;
        // perda = o driver transbordou desde o evento anterior (ver adc_ovf_cb).
        // So entao a contagem de amostras deixa de valer e usa-se o relogio.
        uint32_t ovf_agora = s_ovf;
        if (tem_ant && ovf_agora != ovf_ant) {
            perdeu = true;
            if (per_rel > 0.0f) per = per_rel;   // o relogio nao perde amostra
            n_perdidos++;
        }
        ovf_ant = ovf_agora;
        g_ant = g50; t_ant = t_ev; tem_ant = true;

        ev++;

#if ANAT_ONDA
        // ---- forma de onda, so na mudanca de regime -------------------------
        // Sai ANTES da linha de resumo de proposito: se o buffer do ADC
        // transbordar durante a impressao, transborda depois de a janela ja
        // ter sido copiada da memoria - os dados impressos continuam integros.
        bool captura = true;
#if ONDA_SO_MUDANCA
        if (per > 0.0f) {
            if (ref_per <= 0.0f) {
                captura = true;                      // primeira do ensaio
            } else {
                float d_per = fabsf(per - ref_per) / ref_per * 100.0f;
                float d_l50 = fabsf(l50 - ref_l50) / ref_l50 * 100.0f;
                captura = (d_per > ONDA_BANDA_PCT) || (d_l50 > ONDA_BANDA_PCT);
            }
        } else {
            captura = (ref_per <= 0.0f);
        }
        if (captura && per > 0.0f) { ref_per = per; ref_l50 = l50; }
#endif
#if ONDA_MAX_HZ > 0
        // Trava de banda: no maximo ONDA_MAX_HZ ondas por segundo, aconteca o
        // que acontecer. E o que impede o UART de saturar em alto giro.
        if (captura) {
            if (t_ev - t_ult_onda < 1000000 / ONDA_MAX_HZ) captura = false;
            else t_ult_onda = t_ev;
        }
#endif
        if (captura) {
            // cabecalho do regime: identifica a que ponto de operacao a onda
            // seguinte pertence, para o PC nao precisar adivinhar.
            printf("$R,%lu,%.0f,%.4f,%.4f,%.2f,%.2f\n", (unsigned long)ev,
                   per > 0 ? 120000.0f / per : 0.0f, l50, per, v_base, v_fly);
            int ini = i50r - ANAT_ONDA_PRE; if (ini < 0) ini = 0;
            int fim = i10f + ANAT_ONDA_POS; if (fim > n_capt) fim = n_capt;
            int64_t t_janela = s_t0_us + (int64_t)((double)g_disp * dt_us);
            // Decimacao com MEDIA de ANAT_ONDA_DECIM amostras (corrigido 21/09).
            // Antes pegava 1 amostra a cada N: sem filtro, tudo entre 10 e
            // 50 kHz dobrava para dentro de 0-10 kHz. A media de N amostras e
            // um passa-baixas FIR (boxcar) com nulos em k*fs/N = 20, 40 kHz,
            // -3,8 dB em 10 kHz e -12 dB em 30 kHz. Tempo = CENTRO do bloco.
            // t_sub/l_50/periodo continuam medidos a 100 kS/s, sem mudanca.
            for (int k = ini; k + ANAT_ONDA_DECIM <= fim; k += ANAT_ONDA_DECIM) {
                int32_t a = 0;
                for (int j = 0; j < ANAT_ONDA_DECIM; j++) a += s_anat[k + j];
                int m = (a + ANAT_ONDA_DECIM / 2) / ANAT_ONDA_DECIM;
                double kc = k + (ANAT_ONDA_DECIM - 1) / 2.0;
                printf("$W,%lu,%lld,%d\n", (unsigned long)ev,
                       (long long)(t_janela + (int64_t)((kc - ANAT_PRE) * dt_us)),
                       m);
            }
        }
#endif

        printf("  %4lu   %6.1f  %7.3f  %7.3f   %6.1f   %7.3f   %6.2f    %6.2f    %6.2f   %6.2f%s\n",
               (unsigned long)ev, t_sub, l90, l50, t_des, per,
               v_base, v_fundo, v_plato, v_fly, perdeu ? "  !perda" : "");

        if (per > 0.0f) {
            v_l50[nb] = l50; v_per[nb] = per; v_sub[nb] = t_sub;
            v_des[nb] = t_des; v_l90[nb] = l90; v_vfly[nb] = v_fly; nb++;
        }

        // ---- 4. estatistica de cadencia, por bloco ------------------------
        if (nb >= ANAT_BLOCO) {
            float m, sg, mn, mx;
            blocos++;
            printf("\n  ---- [cadencia] bloco %lu, %d eventos "
                   "--------------------------------\n",
                   (unsigned long)blocos, nb);
            estat(v_per, nb, &m, &sg, &mn, &mx);
            float perm = m;
            printf("   periodo  : media %8.3f ms   sigma %6.1f us   min %7.3f   max %7.3f\n",
                   m, sg * 1000.0f, mn, mx);
            printf("   frequencia: %7.2f Hz   -> %.0f rpm (4 tempos, 1 injecao / 2 voltas)\n",
                   m > 0 ? 1000.0f / m : 0.0f, m > 0 ? 120000.0f / m : 0.0f);
            printf("   jitter    : %.2f%% do periodo\n", m > 0 ? 100.0f * sg / m : 0.0f);
            estat(v_l50, nb, &m, &sg, &mn, &mx);
            float l50m = m;
            printf("   larg 50%%  : media %8.3f ms   sigma %6.1f us   min %7.3f   max %7.3f\n",
                   m, sg * 1000.0f, mn, mx);
            printf("               incerteza da media = %.2f us  (sigma/raiz(n))\n",
                   sg * 1000.0f / sqrtf((float)nb));
            estat(v_l90, nb, &m, &sg, &mn, &mx);
            printf("   larg 90%%  : media %8.3f ms   sigma %6.1f us   (plato)\n",
                   m, sg * 1000.0f);
            estat(v_sub, nb, &m, &sg, &mn, &mx);
            float subm = m;
            printf("   t_subida  : media %8.1f us   sigma %6.1f us\n", m, sg);
            estat(v_des, nb, &m, &sg, &mn, &mx);
            float desm = m;
            printf("   t_descida : media %8.1f us   sigma %6.1f us\n", m, sg);
            printf("   bordas    : (subida+descida)/2 = %.1f us = %.2f%% da largura a 50%%\n",
                   (subm + desm) / 2.0f,
                   l50m > 0 ? 100.0f * (subm + desm) / 2.0f / (l50m * 1000.0f) : 0.0f);
            printf("   -> abaixo de ~2%% a borda e desprezivel e a largura a 50%% E a\n");
            printf("      duracao de injecao. Acima disso, use a largura a 90%%.\n");
            estat(v_vfly, nb, &m, &sg, &mn, &mx);
            printf("   pico flyback: media %7.2f V   sigma %.2f V   min %.2f   max %.2f\n",
                   m, sg, mn, mx);
            printf("   -> platô estavel = grampo interno da ECU, nao saturacao do ADC\n");
            if (n_perdidos) {
                printf("   PERDA DE AMOSTRA em %lu eventos deste bloco.\n",
                       (unsigned long)n_perdidos);
                printf("   -> o UART nao esta dando conta. Baixe ONDA_MAX_HZ,\n");
                printf("      aumente ANAT_ONDA_DECIM ou desligue ANAT_ONDA.\n");
                n_perdidos = 0;
            }
            printf("   ciclo util: %.2f%%  (largura 50%% / periodo)\n\n",
                   perm > 0 ? 100.0f * l50m / perm : 0.0f);
            nb = 0;

#if ANAT_DUMP
            // ---- 5. forma de onda: a tensao ao longo do tempo -------------
            // Um evento por bloco. t = 0 e o cruzamento de 50% na SUBIDA, para
            // que a coluna de tempo seja lida direto como "us depois do inicio
            // da injecao". Valores negativos sao o pre-trigger.
            printf("  ---- [forma de onda] evento %lu, 1 linha a cada %d amostras "
                   "(%.0f us)\n", (unsigned long)ev, ANAT_DUMP_DECIM,
                   ANAT_DUMP_DECIM * dt_us);
            printf("  base=%.2f V  pico=%.2f V  |  niveis: 10%%=%.2f V  50%%=%.2f V"
                   "  90%%=%.2f V\n",
                   v_base, v_pico,
                   volts_para_ecu(raw_para_volts((int)L10)),
                   volts_para_ecu(raw_para_volts((int)L50)),
                   volts_para_ecu(raw_para_volts((int)L90)));
            printf("       t_us    bruto    V_pino     V_ECU   marca\n");
            int fim_dump = i10f + ANAT_DUMP_MARGEM;
            if (fim_dump > n_capt) fim_dump = n_capt;
            for (int k = busca; k < fim_dump; k += ANAT_DUMP_DECIM) {
                float vp = raw_para_volts(s_anat[k]);
                const char *marca = "";
                if (k >= i10r && k < i10r + ANAT_DUMP_DECIM) marca = "<- 10% subida";
                else if (k >= i50r && k < i50r + ANAT_DUMP_DECIM) marca = "<- 50% subida";
                else if (k >= i90r && k < i90r + ANAT_DUMP_DECIM) marca = "<- 90% subida";
                else if (k >= i90f && k < i90f + ANAT_DUMP_DECIM) marca = "<- 90% descida";
                else if (k >= i50f && k < i50f + ANAT_DUMP_DECIM) marca = "<- 50% descida";
                else if (k >= i10f && k < i10f + ANAT_DUMP_DECIM) marca = "<- 10% descida";
                printf("  %9.1f   %6d   %7.4f   %7.2f   %s\n",
                       (k - i50r) * dt_us, s_anat[k], vp, volts_para_ecu(vp), marca);
            }
            printf("  ---- fim da forma de onda ----\n\n");
            // O despejo acima leva segundos no UART e o buffer do ADC (41 ms)
            // transborda. As amostras seguintes NAO sao continuas com as
            // anteriores, entao o proximo periodo seria uma mentira: descarta.
            tem_ant = false;
            printf("     n    t_sub    l_90     l_50    t_desc   periodo   V_base"
                   "   V_fundo   V_plato    V_fly\n");
#endif
        }
    }
}
#endif

// ===========================================================================
static void bico_task(void *arg)
{
    (void)arg;
    ESP_LOGI(TAG, "canal do bico: GPIO34 / ADC1_CH6, atenuacao 12 dB");
    ESP_LOGI(TAG, "saida: %s", BICO_CSV ? "CSV ($ para capture_log.py)"
                                        : "TEXTO (leitura no terminal)");
    cali_init();
#if BICO_SIMULA
    simulador_init();
#endif

#if !FILTRO_ANTIALIAS && (BICO_MODO == 2 || BICO_MODO == 3 || BICO_MODO == 4)
    ESP_LOGW(TAG, "-------------------------------------------------------------");
    ESP_LOGW(TAG, "FILTRO INCOMPLETO. Os resistores do Sallen-Key foram MEDIDOS");
    ESP_LOGW(TAG, "  em 16/09/2026: sao 470 ohm, NAO 4k7. (4k7 = amarelo-violeta-");
    ESP_LOGW(TAG, "  VERMELHO; 470 = amarelo-violeta-MARROM. Uma faixa de diferenca.)");
    ESP_LOGW(TAG, "  Com 470 ohm + 10n/4n7:  fc = 28 kHz, Q = 0,63, -10 dB em 50 kHz.");
    ESP_LOGW(TAG, "  Com 470 ohm + 0,5n/0,5n: fc = 386 kHz - nao filtra nada.");
    ESP_LOGW(TAG, "  O criterio de projeto era -40 dB em Nyquist. Nao e atendido.");
    ESP_LOGW(TAG, "  VALIDO nesta montagem : largura, periodo, duty, rpm.");
    ESP_LOGW(TAG, "  NAO VALIDO            : FFT, espectro, forma fina da borda.");
    ESP_LOGW(TAG, "  Corrigir: R_a = R_b = 4k7 REAIS, C_a = 10nF, C_b = 4n7.");
    ESP_LOGW(TAG, "  Isso devolve fc = 4493 Hz, Q = 0,726, -41,9 dB. Entao");
    ESP_LOGW(TAG, "  ponha FILTRO_ANTIALIAS 1 para este aviso sumir.");
    ESP_LOGW(TAG, "-------------------------------------------------------------");
#endif

#if   BICO_MODO == 1
    modo_voltimetro();
#elif BICO_MODO == 2
    modo_osciloscopio();
#elif BICO_MODO == 3
    modo_evento();
#elif BICO_MODO == 4
    modo_anatomia();
#else
  #error "BICO_MODO deve ser 1, 2 (osciloscopio), 3 (evento) ou 4 (anatomia)."
#endif
}

void bico_channel_start(void)
{
    // Core 0: a rx_task do TWAI esta fixada no core 1.
    xTaskCreatePinnedToCore(bico_task, "bico", 4096, NULL, 5, NULL, 0);
}
