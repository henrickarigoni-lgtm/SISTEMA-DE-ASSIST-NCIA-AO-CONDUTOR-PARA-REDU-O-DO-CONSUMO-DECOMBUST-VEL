/*
 * ============================================================================
 *  BANCADA - canal do bico injetor          ESP-IDF v6.0.1 / ESP32 classico
 * ============================================================================
 *
 *  Entrada: GPIO34 = ADC1_CH6 (entrada-so, sem pull interno)
 *  Cadeia:  ECU -> divisor 47k/1k8 -> clamps (zener 3V3 + 1N4148)
 *                -> Sallen-Key 2a ordem no MCP6002 A (Ra 2k4, Rb 4k7,
 *                   Ca 10nF, Cb 4n7; fc 5,3 kHz, Q 0,73)
 *                -> R_iso 220R -> [C_iso 1nF] -> GPIO34
 *  Ver circuito_bico_v2.svg e Relatorio_010.
 *
 *  Esta build NAO toca no barramento CAN. Todas as chamadas do sniffer estao
 *  comentadas e marcadas com  // [CAN]  - basta descomentar quando for
 *  integrar. Nada aqui conflita com o TWAI (GPIO 25/27) nem com a UART0.
 *
 *  Para compilar: substitua main.c por este arquivo (guarde o original) e
 *  acrescente "esp_adc" ao REQUIRES em main/CMakeLists.txt:
 *
 *      REQUIRES driver esp_driver_twai esp_driver_uart esp_driver_gpio
 *               esp_timer esp_rom esp_adc
 *
 *  ATENCAO: esta build usa printf de texto na UART0. Ela e incompativel com
 *  ATIVA_SAVVY=1 (fluxo binario GVRET). Nao misture.
 * ============================================================================
 */

#include <stdio.h>
#include <string.h>
#include <inttypes.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "driver/uart.h"
#include "esp_rom_serial_output.h"

#include "esp_adc/adc_oneshot.h"
#include "esp_adc/adc_continuous.h"
#include "esp_adc/adc_cali.h"
#include "esp_adc/adc_cali_scheme.h"

// [CAN] #include "twai_handler.h"
// [CAN] #include "ids_dme.h"
// [CAN] #include "csv_out.h"
// [CAN] #include "decod_logger.h"

// ============================================================
//  CONFIG DA BANCADA - edite e reflashe
// ============================================================

#define MODO_BANCADA   1   // 1 = VOLTIMETRO. Leitura lenta com media, imprime
                           //     contagem bruta + tensao no no + tensao na ECU.
                           //     E o modo dos passos 4 a 11 do roteiro de
                           //     validacao: fonte conhecida na entrada, confere
                           //     o que o ESP32 le. Use este PRIMEIRO.
                           //
                           // 2 = OSCILOSCOPIO. Amostragem continua por DMA a
                           //     FS_HZ, dispara por limiar, guarda a janela e
                           //     despeja CSV. Modo para capturar o pulso de
                           //     injecao na moto.
                           //
                           // 3 = EVENTO. Amostra continuo mas NAO despeja a
                           //     forma de onda: calcula largura, periodo, pico
                           //     e nivel de repouso de cada injecao e imprime
                           //     UMA linha por evento. E o unico modo que cabe
                           //     junto com a captura CAN (ver 3.3 do Rel_009).

#define CONSOLE_BAUD   1000000   // mesmo valor do resto do projeto
                                 // idf.py -p COM3 monitor -b 1000000

#define FS_HZ          100000    // taxa de amostragem, modos 2 e 3.
                                 // ESP32 classico aceita 20 kHz .. 2 MHz.
                                 //
                                 // 100 kS/s -> Nyquist em 50 kHz. Com o filtro
                                 // Sallen-Key de 2a ordem em 5 kHz, isso da uma
                                 // decada de distancia = -40 dB em Nyquist, que
                                 // e o criterio de anti-aliasing.
                                 // Ver Relatorio_010, secao 3.
                                 //
                                 // NAO baixe para 40 kS/s: com o filtro de 2a
                                 // ordem em 5 kHz sobrariam so -26 dB, e o ruido
                                 // acima de Nyquist rebate para dentro da banda
                                 // util de forma irreversivel.

#define DECIM          5         // decimacao por media na hora de gravar.
                                 // 100 kS/s / 5 = 20 kS/s no CSV, que ja
                                 // satisfaz Nyquist com folga (sinal util
                                 // termina em 5 kHz) e corta o arquivo em 5x.
                                 // A DETECCAO DE BORDA continua na taxa cheia
                                 // (10 us de resolucao), so o registro e
                                 // decimado. Ponha 1 para gravar tudo.

#define JANELA_N       8192      // amostras por captura (modo 2) = 82 ms @100kS/s
#define PRE_TRIG       1024      // amostras guardadas ANTES do disparo (10 ms)

// ---- calibracao da cadeia ---------------------------------------------------
// R1 e R2 MEDIDOS no multimetro, nao os nominais.
//
// R2 = 1,8k (era 2,4k): o pico de flyback de 60 V tem de cair em ~2,2 V, dentro
// da faixa LINEAR do ADC (150..2450 mV), e nao em 2,9 V, que fica na regiao
// saturada onde a calibracao de fabrica nao vale. Ver Relatorio_010, secao 2.2.
//
// ANTES DE FECHAR ESTE VALOR: monte com R2 = 1,0k (razao 48:1, aguenta 100 V),
// meca o pico real no modo 2 e so entao escolha o R2 definitivo por
// R2 = R1 / (V_pico/2,3 - 1). Ver Relatorio_010, secao 7.
#define R1_MEDIDO      47000.0f
#define R2_MEDIDO      1800.0f
#define DIV_RATIO      ((R1_MEDIDO + R2_MEDIDO) / R2_MEDIDO)   // 27,111

// Correcao residual do conjunto, obtida do ajuste linear dos tres pontos de
// calibracao (4,5 / 9 / 30 V). Deixe 1,0 e 0,0 na primeira rodada, colete os
// pontos no MODO_BANCADA 1 e ajuste depois.
#define CAL_GANHO      1.000f
#define CAL_OFFSET_V   0.000f    // volts, referido a ECU

// ---- trigger (modos 2 e 3) --------------------------------------------------
// O bico e comandado por BAIXO LADO: em repouso o pino esta em ~14 V e o
// acionamento leva a ~0 V. Portanto o evento e uma BORDA DE DESCIDA.
#define TRIG_V_ECU     7.0f      // limiar em volts na ECU (meio caminho)
#define HIST_V_ECU     1.5f      // histerese, evita disparo duplo no ruido

// ============================================================

static const char *TAG = "BANCADA";

#define ADC_UNIT_USADA   ADC_UNIT_1
#define ADC_CANAL        ADC_CHANNEL_6      // GPIO34
#define ADC_ATTEN_USADA  ADC_ATTEN_DB_12    // ~0..3,1 V (era DB_11, renomeado no IDF 5+)
#define ADC_BITS         ADC_BITWIDTH_12

static adc_cali_handle_t s_cali = NULL;
static bool              s_cali_ok = false;

// ---------------------------------------------------------------------------
//  Calibracao de fabrica
//
//  A referencia do ADC do ESP32 NAO e o rail de 3,3 V - e um bandgap interno
//  que varia de 1000 a 1200 mV entre chips. Fazer "bruto * 3,3 / 4095" e
//  multiplicar por 20,58 propaga ate 10% de erro, ou seja 6 V na leitura da
//  ECU. O eFuse do chip guarda o Vref real; o driver de calibracao usa ele.
//  O ESP32 classico so tem o esquema LINE_FITTING.
// ---------------------------------------------------------------------------
static void cali_init(void)
{
    adc_cali_line_fitting_config_t cfg = {
        .unit_id  = ADC_UNIT_USADA,
        .atten    = ADC_ATTEN_USADA,
        .bitwidth = ADC_BITS,
    };
    if (adc_cali_create_scheme_line_fitting(&cfg, &s_cali) == ESP_OK) {
        s_cali_ok = true;
        ESP_LOGI(TAG, "calibracao de fabrica: OK (line fitting)");
    } else {
        ESP_LOGW(TAG, "calibracao de fabrica INDISPONIVEL - caindo no nominal "
                      "3,3/4095. A medida absoluta pode errar ate 10%%.");
    }
}

// contagem bruta -> volts no pino do ADC
static inline float raw_para_volts(int raw)
{
    if (s_cali_ok) {
        int mv = 0;
        if (adc_cali_raw_to_voltage(s_cali, raw, &mv) == ESP_OK) return mv / 1000.0f;
    }
    return raw * 3.3f / 4095.0f;
}

// volts no pino -> volts no pino da ECU
static inline float volts_para_ecu(float v)
{
    return v * DIV_RATIO * CAL_GANHO + CAL_OFFSET_V;
}

// caminho inverso, para converter o limiar em contagem bruta uma unica vez
static int ecu_para_raw(float v_ecu)
{
    float v_pino = (v_ecu - CAL_OFFSET_V) / (DIV_RATIO * CAL_GANHO);
    // busca binaria sobre a curva de calibracao (ela nao e linear)
    int lo = 0, hi = 4095;
    while (lo < hi) {
        int mid = (lo + hi) / 2;
        if (raw_para_volts(mid) < v_pino) lo = mid + 1; else hi = mid;
    }
    return lo;
}

// ===========================================================================
//  MODO 1 - VOLTIMETRO (oneshot)
// ===========================================================================
static void modo_voltimetro(void)
{
    adc_oneshot_unit_handle_t h;
    adc_oneshot_unit_init_cfg_t ucfg = { .unit_id = ADC_UNIT_USADA };
    ESP_ERROR_CHECK(adc_oneshot_new_unit(&ucfg, &h));

    adc_oneshot_chan_cfg_t ccfg = { .atten = ADC_ATTEN_USADA, .bitwidth = ADC_BITS };
    ESP_ERROR_CHECK(adc_oneshot_config_channel(h, ADC_CANAL, &ccfg));

    ESP_LOGI(TAG, "MODO VOLTIMETRO - GPIO34, media de 256 amostras, 5 Hz");
    ESP_LOGI(TAG, "DIV_RATIO = %.3f (R1=%.0f R2=%.0f)", DIV_RATIO, R1_MEDIDO, R2_MEDIDO);
    printf("\n  bruto   V_pino    V_ECU\n");
    printf(  "  -----   ------   ------\n");

    while (1) {
        int32_t acc = 0;
        for (int i = 0; i < 256; i++) {
            int raw = 0;
            adc_oneshot_read(h, ADC_CANAL, &raw);
            acc += raw;
        }
        int   media  = acc / 256;
        float v_pino = raw_para_volts(media);
        float v_ecu  = volts_para_ecu(v_pino);
        printf("  %5d   %6.4f   %6.2f\n", media, v_pino, v_ecu);
        vTaskDelay(pdMS_TO_TICKS(200));
    }
}

// ===========================================================================
//  MODOS 2 e 3 - amostragem continua por DMA
// ===========================================================================
#if MODO_BANCADA == 2 || MODO_BANCADA == 3

// No ESP32 classico o DMA entrega adc_digi_output_data_t no formato TYPE1:
// 12 bits de dado + 4 bits de canal, 2 bytes por conversao. O tamanho do
// frame precisa ser multiplo de SOC_ADC_DIGI_DATA_BYTES_PER_CONV.
#define FRAME_BYTES   1024
#define POOL_BYTES    (FRAME_BYTES * 8)

static adc_continuous_handle_t s_adc = NULL;
static uint8_t  s_frame[FRAME_BYTES];
static uint16_t s_janela[JANELA_N];

static void continuo_init(void)
{
    adc_continuous_handle_cfg_t hcfg = {
        .max_store_buf_size = POOL_BYTES,
        .conv_frame_size    = FRAME_BYTES,
    };
    ESP_ERROR_CHECK(adc_continuous_new_handle(&hcfg, &s_adc));

    adc_digi_pattern_config_t pat = {
        .atten     = ADC_ATTEN_USADA,
        .channel   = ADC_CANAL,
        .unit      = ADC_UNIT_USADA,
        .bit_width = ADC_BITS,
    };
    adc_continuous_config_t ccfg = {
        .pattern_num    = 1,
        .adc_pattern    = &pat,
        .sample_freq_hz = FS_HZ,
        .conv_mode      = ADC_CONV_SINGLE_UNIT_1,
        .format         = ADC_DIGI_OUTPUT_FORMAT_TYPE1,
    };
    ESP_ERROR_CHECK(adc_continuous_config(s_adc, &ccfg));
    ESP_ERROR_CHECK(adc_continuous_start(s_adc));
    ESP_LOGI(TAG, "ADC continuo: GPIO34 @ %d S/s (%.1f us por amostra)",
             FS_HZ, 1e6f / FS_HZ);
}

// ---------------------------------------------------------------------------
//  Leitor de amostras — buffer persistente
//
//  ATENCAO: a versao anterior desta funcao tinha um BUG que destruia a base de
//  tempo. Ela chamava adc_continuous_read() a cada pedido, enchia o frame com
//  512 amostras e copiava so as n pedidas, DESCARTANDO o resto. Como os modos
//  2 e 3 pedem uma amostra por vez, o efeito era jogar fora 511 de cada 512
//  amostras - uma decimacao involuntaria de 512x. A largura de pulso medida
//  sairia ~512x errada e nada no log denunciaria.
//
//  A correcao e obvia depois de vista: o frame tem de PERSISTIR entre chamadas,
//  com um indice apontando para a proxima amostra ainda nao consumida. So se le
//  um frame novo quando o anterior acabou.
// ---------------------------------------------------------------------------
static uint32_t s_frame_bytes = 0;   // bytes validos no frame atual
static uint32_t s_frame_pos   = 0;   // proximo byte a consumir
static bool     s_t0_pend     = true;
static int64_t  s_t0_us       = 0;

// Devolve a proxima amostra de 12 bits, em ordem, sem perder nenhuma.
// Bloqueia ate ter dado. Carimba o instante do primeiro frame com o MESMO
// relogio que o twai_handler usa (esp_timer_get_time) - e isso que permite
// cruzar o pulso de injecao com rotacao e acelerador vindos do CAN.
static uint16_t proxima_amostra(void)
{
    for (;;) {
        while (s_frame_pos + SOC_ADC_DIGI_RESULT_BYTES <= s_frame_bytes) {
            adc_digi_output_data_t *p =
                (adc_digi_output_data_t *)&s_frame[s_frame_pos];
            s_frame_pos += SOC_ADC_DIGI_RESULT_BYTES;
            if (p->type1.channel != ADC_CANAL) continue;   // sanidade
            return p->type1.data;
        }
        // frame esgotado: busca o proximo
        uint32_t lidos = 0;
        if (adc_continuous_read(s_adc, s_frame, FRAME_BYTES, &lidos,
                                pdMS_TO_TICKS(200)) != ESP_OK) {
            lidos = 0;   // timeout: tenta de novo
        }
        if (s_t0_pend && lidos) { s_t0_us = esp_timer_get_time(); s_t0_pend = false; }
        s_frame_bytes = lidos;
        s_frame_pos   = 0;
    }
}

// Preenche dst com n amostras consecutivas.
static void ler_amostras(uint16_t *dst, size_t n)
{
    for (size_t i = 0; i < n; i++) dst[i] = proxima_amostra();
}
#endif  // MODO 2 ou 3

// ---------------------------------------------------------------------------
//  MODO 2 - OSCILOSCOPIO
// ---------------------------------------------------------------------------
#if MODO_BANCADA == 2
static void modo_osciloscopio(void)
{
    continuo_init();

    const int trig_raw = ecu_para_raw(TRIG_V_ECU);
    const int hist_raw = ecu_para_raw(TRIG_V_ECU + HIST_V_ECU);
    ESP_LOGI(TAG, "MODO OSCILOSCOPIO - trigger em %.1f V (bruto %d), borda de descida",
             TRIG_V_ECU, trig_raw);
    ESP_LOGI(TAG, "janela %d amostras (%.1f ms), pre-trigger %d",
             JANELA_N, JANELA_N * 1000.0f / FS_HZ, PRE_TRIG);

    static uint16_t ring[PRE_TRIG];
    while (1) {
        size_t  idx = 0;
        bool    armado = false;

        // enche o pre-trigger e procura a borda
        while (1) {
            uint16_t s = proxima_amostra();
            ring[idx % PRE_TRIG] = s;
            idx++;
            if (idx < PRE_TRIG) continue;
            if (!armado) { if (s > hist_raw) armado = true; continue; }
            if (s < trig_raw) break;          // disparou
        }

        // desenrola o ring e completa a janela
        for (int k = 0; k < PRE_TRIG; k++)
            s_janela[k] = ring[(idx + k) % PRE_TRIG];
        ler_amostras(s_janela + PRE_TRIG, JANELA_N - PRE_TRIG);

        // Despeja. A decimacao aqui e por MEDIA de DECIM amostras vizinhas -
        // nao por descarte. Descartar 4 de cada 5 nao filtraria nada e o alias
        // voltaria; a media e um filtro passa-baixas (media movel) aplicado
        // ANTES de reduzir a taxa, que e a ordem correta.
        const float dt_us = 1e6f / FS_HZ * DECIM;
        printf("$W,inicio,t0_us=%lld,fs=%d,decim=%d,n=%d,div=%.4f\n",
               (long long)s_t0_us, FS_HZ, DECIM, JANELA_N / DECIM, DIV_RATIO);
        printf("t_us,bruto,v_pino,v_ecu\n");
        for (int i = 0; i + DECIM <= JANELA_N; i += DECIM) {
            uint32_t acc = 0;
            for (int k = 0; k < DECIM; k++) acc += s_janela[i + k];
            int   media = acc / DECIM;
            float v     = raw_para_volts(media);
            printf("%.1f,%d,%.4f,%.2f\n",
                   (i - PRE_TRIG) * (1e6f / FS_HZ), media, v, volts_para_ecu(v));
        }
        (void)dt_us;
        printf("$W,fim\n");
        vTaskDelay(pdMS_TO_TICKS(2000));      // respira entre capturas
    }
}
#endif

// ---------------------------------------------------------------------------
//  MODO 3 - EVENTO (reducao a bordo, uma linha por injecao)
//
//  Este e o modo que sobrevive junto com a captura CAN. Em marcha lenta sao
//  ~12 injecoes/s, ~3 KB/s de UART - contra os ~400 KB/s que a forma de onda
//  crua exigiria. Ver Relatorio_009, secao 3.3.
// ---------------------------------------------------------------------------
#if MODO_BANCADA == 3
static void modo_evento(void)
{
    continuo_init();

    const int trig_raw = ecu_para_raw(TRIG_V_ECU);
    const int hist_raw = ecu_para_raw(TRIG_V_ECU + HIST_V_ECU);
    const float dt_us  = 1e6f / FS_HZ;

    ESP_LOGI(TAG, "MODO EVENTO - uma linha por injecao");
    printf("$H,n,t_us,largura_ms,periodo_ms,duty_pct,pico_v,repouso_v,rpm_est\n");

    bool     dentro = false;       // dentro do pulso (bico acionado)
    uint32_t n_amostra = 0, ini = 0, ult_ini = 0;
    uint32_t evento = 0;
    int      pico = 0;
    float    repouso = 0.0f;

    while (1) {
        uint16_t s = proxima_amostra();
        n_amostra++;

        if (!dentro) {
            if (s > pico) pico = s;                       // pico do flyback
            repouso = 0.98f * repouso + 0.02f * s;        // media movel do repouso
            if (s < trig_raw) {                           // borda de descida
                dentro = true;
                ini = n_amostra;
            }
        } else {
            if (s > hist_raw) {                           // borda de subida
                dentro = false;
                uint32_t largura = n_amostra - ini;
                uint32_t periodo = ult_ini ? (ini - ult_ini) : 0;
                ult_ini = ini;
                pico = 0;                                 // rearma para o proximo

                float larg_ms = largura * dt_us / 1000.0f;
                float per_ms  = periodo * dt_us / 1000.0f;
                // 4 tempos: uma injecao a cada 2 voltas do virabrequim
                float rpm = per_ms > 0 ? (120000.0f / per_ms) : 0.0f;

                printf("$I,%lu,%lld,%.3f,%.2f,%.1f,%.1f,%.2f,%.0f\n",
                       (unsigned long)(++evento),
                       (long long)(s_t0_us + (int64_t)(ini * dt_us)),
                       larg_ms, per_ms,
                       per_ms > 0 ? larg_ms / per_ms * 100.0f : 0.0f,
                       volts_para_ecu(raw_para_volts(pico)),
                       volts_para_ecu(raw_para_volts((int)repouso)),
                       rpm);
            }
        }
    }
}
#endif

// ===========================================================================
void app_main(void)
{
    esp_rom_output_tx_wait_idle(CONFIG_ESP_CONSOLE_UART_NUM);
    uart_set_baudrate(CONFIG_ESP_CONSOLE_UART_NUM, CONSOLE_BAUD);

    ESP_LOGI(TAG, "=== BANCADA canal do bico === (console @ %d baud)", CONSOLE_BAUD);
    ESP_LOGI(TAG, "GPIO34 / ADC1_CH6, atenuacao 12 dB (~0..3,1 V)");

    cali_init();

    // ------------------------------------------------------------------
    // [CAN] Barramento desligado nesta build. Para integrar, descomente e
    // [CAN] mova a aquisicao do bico para uma task no CORE 0 (a rx_task do
    // [CAN] TWAI esta fixada no core 1). Ver Relatorio_009, secoes 3.3-3.5.
    // ------------------------------------------------------------------
    // [CAN] twai_handler_start(false);                          // LISTEN_ONLY
    // [CAN] twai_handler_set_filter(g_ids_dme_uteis, N_IDS_DME_UTEIS);
    // [CAN] csv_out_start();
    // [CAN] decod_logger_start_passive();
    //
    // [CAN] xTaskCreatePinnedToCore(task_bico, "bico", 4096, NULL, 5, NULL, 0);

#if   MODO_BANCADA == 1
    modo_voltimetro();
#elif MODO_BANCADA == 2
    modo_osciloscopio();
#elif MODO_BANCADA == 3
    modo_evento();
#else
  #error "MODO_BANCADA deve ser 1 (voltimetro), 2 (osciloscopio) ou 3 (evento)."
#endif
}
