/* =====================================================================
 *  max6675.c — termopar tipo K + MAX6675, leitura por SPI bit-bang
 *  ESP-IDF v6.x · ESP32 · TCC BMW G 310 GS · Anderson Rigoni
 *
 *  Por que o MAX6675 e nao o INA333 do termopar_filtro.c:
 *  e o mesmo CI do sistema do Lucas (mesma moto, mesma pastilha), entao
 *  as duas telemetrias medem a mesma grandeza com a mesma cadeia e os
 *  numeros sao comparaveis. O MAX6675 ja traz amplificador de precisao,
 *  ADC de 12 bits e compensacao de junta fria interna, o que dispensa
 *  o INA333, o TMP36 e a tabela ITS-90 em software.
 *
 *  Quadro de saida (16 bits, datasheet Maxim 19-2235 rev 2):
 *    D15      bit dummy, SEMPRE 0  -> se vier 1, a leitura e lixo
 *    D14..D3  temperatura, 12 bits, 0,25 C/LSB, 0 a +1023,75 C
 *    D2       1 = termopar ABERTO (entrada em circuito aberto)
 *    D1       ID do dispositivo, sempre 0
 *    D0       estado tri-state
 *
 *  Faixa: 0 a 1024 C. NEGATIVO NAO: o MAX6675 satura em 0 C. Para medir
 *  abaixo de zero seria o MAX31855. Para pastilha de freio nao importa.
 *
 *  Tempo de conversao: 0,17 a 0,22 s (tip. 0,17). Por isso o periodo de
 *  amostragem nao desce de 250 ms (~4 Hz) - ler mais rapido devolve a
 *  conversao anterior, nao uma medida nova. Isso TEM consequencia para o
 *  TCC: o resto da telemetria roda a 10 Hz e a temperatura entra no MPC
 *  a 4 Hz, com zero-order hold entre amostras. A constante termica da
 *  pastilha e de segundos, entao 4 Hz nao e limitante - mas o relatorio
 *  precisa dizer isso, nao fingir 10 Hz.
 *
 *  Ligacao (pinos escolhidos por estarem livres no firmware atual:
 *  TWAI usa 25/27, bico 34 + gerador 23, MAP 35/32, porta_test 18/19):
 *
 *      MAX6675            ESP32
 *      -------            -----
 *      VCC  ---------->   3V3     (o CI opera de 3,0 a 5,5 V; em 3V3 o
 *                                  SO ja sai em nivel 3,3 V e dispensa
 *                                  divisor. NAO alimente em 5 V ligado
 *                                  direto no GPIO - 5 V no pino e o que
 *                                  se suspeita ter matado o GPIO27.)
 *      GND  ---------->   GND
 *      SCK  ---------->   GPIO14
 *      CS   ---------->   GPIO13
 *      SO   ---------->   GPIO26
 *      T+/T- --------->   termopar tipo K (T+ = fio amarelo/NBS, cromel)
 *
 *  Polaridade invertida nao queima nada, mas a leitura cai e trava perto
 *  de 0 C com o ponto quente - se aquecer e o numero NAO subir, inverta.
 * ===================================================================== */
#include <stdio.h>
#include <string.h>
#include <stdbool.h>
#include <math.h>
#include <inttypes.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "driver/gpio.h"
#include "esp_rom_sys.h"
#include "esp_timer.h"
#include "esp_log.h"
#include "max6675.h"

/* ---------------- configuracao ---------------- */
#define PIN_SCK      GPIO_NUM_14
#define PIN_CS       GPIO_NUM_13
#define PIN_SO       GPIO_NUM_26

#define T_CLK_US     2         /* meio periodo do SCK. 2 us = 250 kHz,  */
                               /* muito abaixo do teto de 4,3 MHz do CI */
#define PERIODO_MS   250       /* ~4 Hz; ver nota sobre conversao acima  */
#define RES_C        0.25f     /* resolucao do ADC de 12 bits            */

#define T_MIN_C      0.0f      /* o CI nao mede negativo                 */
#define T_MAX_C      1023.75f
#define SLEW_MAX_C   50.0f     /* variacao plausivel entre amostras de   */
                               /* 250 ms numa pastilha de freio. Acima   */
                               /* disso e ruido/mau contato, nao fisica. */
#define EMA_ALPHA    0.35f     /* tau ~= 0,6 s na taxa de saida          */

#define TERMO_CSV    0         /* 0 = TEXTO LEGIVEL no terminal do monitor. <== agora
                                *     Linha tabulada com bruto, filtrada e os
                                *     flags, no estilo do map_channel.c.
                                * 1 = linha "$T,<us>,<bruto>,<filtrada>" para o
                                *     Log_data/capture_log.py gravar o CSV.
                                *     PENDENCIA: o script ainda nao reconhece
                                *     o prefixo $T - ligar isto antes disso so
                                *     deixa o terminal ilegivel sem gravar nada. */

static const char *TAG = "max6675";

/* ---------------- estado ---------------- */
static volatile float g_ultima_c   = 0.0f;
static volatile bool  g_tem_valida = false;

typedef struct {
    uint16_t bruto;
    float    temp_c;
    bool     ok;
    bool     aberto;     /* D2: termopar em circuito aberto */
    bool     dummy_ruim; /* D15 != 0: quadro invalido       */
} leitura_t;

/* ---------------- camada fisica ---------------- */
static void pinos_init(void)
{
    gpio_config_t saidas = {
        .pin_bit_mask = (1ULL << PIN_SCK) | (1ULL << PIN_CS),
        .mode         = GPIO_MODE_OUTPUT,
        .pull_up_en   = GPIO_PULLUP_DISABLE,
        .pull_down_en = GPIO_PULLDOWN_DISABLE,
        .intr_type    = GPIO_INTR_DISABLE,
    };
    gpio_config(&saidas);

    gpio_config_t entrada = {
        .pin_bit_mask = (1ULL << PIN_SO),
        .mode         = GPIO_MODE_INPUT,
        .pull_up_en   = GPIO_PULLUP_DISABLE,   /* sem pull: queremos ver  */
        .pull_down_en = GPIO_PULLDOWN_DISABLE, /* o pino mudo como mudo   */
        .intr_type    = GPIO_INTR_DISABLE,
    };
    gpio_config(&entrada);

    gpio_set_level(PIN_CS,  1);   /* CS alto = sensor convertendo */
    gpio_set_level(PIN_SCK, 0);
}

/* Le os 16 bits crus. O dado sai no SO na borda de DESCIDA do SCK, e o
   D15 ja esta presente assim que CS desce - por isso o laco baixa o
   clock, amostra, e so depois sobe. */
static uint16_t le_bruto(void)
{
    uint16_t v = 0;

    gpio_set_level(PIN_CS, 0);
    esp_rom_delay_us(T_CLK_US);   /* tCSS do datasheet e 100 ns; folga */

    for (int i = 0; i < 16; i++) {
        gpio_set_level(PIN_SCK, 0);
        esp_rom_delay_us(T_CLK_US);
        v = (uint16_t)((v << 1) | (gpio_get_level(PIN_SO) & 1));
        gpio_set_level(PIN_SCK, 1);
        esp_rom_delay_us(T_CLK_US);
    }

    gpio_set_level(PIN_SCK, 0);
    gpio_set_level(PIN_CS,  1);   /* subir CS reinicia a conversao */
    return v;
}

static leitura_t le_uma(void)
{
    leitura_t r = {0};
    r.bruto      = le_bruto();
    r.dummy_ruim = (r.bruto & 0x8000) != 0;
    r.aberto     = (r.bruto & 0x0004) != 0;
    r.temp_c     = (float)((r.bruto >> 3) & 0x0FFF) * RES_C;
    r.ok         = !r.dummy_ruim && !r.aberto &&
                   r.temp_c >= T_MIN_C && r.temp_c <= T_MAX_C;
    return r;
}

/* Diagnostico para os dois casos que mais aparecem na bancada e que o
   bit de "aberto" NAO pega, porque nem chega a haver comunicacao. */
static const char *diagnostico(uint16_t bruto)
{
    if (bruto == 0xFFFF)
        return "SO preso em 1: CI sem alimentacao, SO desligado ou CS nao desceu";
    if (bruto == 0x0000)
        return "SO preso em 0: GND/SO trocados, SCK sem contato ou CI morto";
    if (bruto & 0x8000)
        return "bit dummy D15=1: fora de sincronia (SCK ruim) ou nao e um MAX6675";
    if (bruto & 0x0004)
        return "D2=1: termopar ABERTO - T+/T- soltos, fio rompido ou mau contato";
    return "quadro plausivel";
}

/* ---------------- mediana de 3 ---------------- */
static float mediana3(float a, float b, float c)
{
    if ((a <= b && b <= c) || (c <= b && b <= a)) return b;
    if ((b <= a && a <= c) || (c <= a && a <= b)) return a;
    return c;
}

/* ---------------- task de aquisicao ---------------- */
static void max6675_task(void *arg)
{
    (void)arg;
    float  ema      = 0.0f;
    bool   ema_init = false;
    float  anterior = 0.0f;
    uint32_t n = 0, n_erro = 0, n_slew = 0;

    ESP_LOGI(TAG, "canal do termopar: MAX6675 em SCK=%d CS=%d SO=%d, %d ms/amostra",
             PIN_SCK, PIN_CS, PIN_SO, PERIODO_MS);

#if !TERMO_CSV
    printf("\nT |   bruto    filtrada   erros   saltos\n");
    printf("T |    (C)       (C)      (n/N)     (n)\n");
#endif

    for (;;) {
        /* Tres leituras seguidas custam ~0,2 ms cada (o CI entrega o
           resultado ja convertido; nao ha nova conversao nesse intervalo),
           entao a mediana aqui mata bit trocado por ruido de SPI, nao
           ruido termico. O ruido termico fica para a EMA. */
        leitura_t a = le_uma();
        leitura_t b = le_uma();
        leitura_t c = le_uma();
        n++;

        if (!a.ok || !b.ok || !c.ok) {
            n_erro++;
            const leitura_t *ruim = !a.ok ? &a : (!b.ok ? &b : &c);
            /* Em modo CSV o ESP_LOGW tambem vai para a UART0 e entra no meio
               das linhas "$T" que o script esta lendo. O capture_log.py
               descarta linha sem prefixo, entao isto nao corrompe o CSV -
               mas inunda o terminal quando o termopar esta solto. */
            ESP_LOGW(TAG, "leitura invalida 0x%04X: %s  (%" PRIu32 "/%" PRIu32 " erros)",
                     ruim->bruto, diagnostico(ruim->bruto), n_erro, n);
            vTaskDelay(pdMS_TO_TICKS(PERIODO_MS));
            continue;
        }

        float t = mediana3(a.temp_c, b.temp_c, c.temp_c);

        if (ema_init && fabsf(t - anterior) > SLEW_MAX_C) {
            n_slew++;
            ESP_LOGW(TAG, "salto de %.2f C em %d ms descartado (%.2f -> %.2f)",
                     t - anterior, PERIODO_MS, anterior, t);
            vTaskDelay(pdMS_TO_TICKS(PERIODO_MS));
            continue;
        }
        anterior = t;

        if (!ema_init) { ema = t; ema_init = true; }
        else           { ema = EMA_ALPHA * t + (1.0f - EMA_ALPHA) * ema; }

        g_ultima_c   = ema;
        g_tem_valida = true;

#if TERMO_CSV
        printf("$T,%lld,%.2f,%.2f\n", (long long)esp_timer_get_time(), t, ema);
#else
        printf("T | %7.2f   %7.2f   %" PRIu32 "/%-5" PRIu32 "  %" PRIu32 "\n",
               t, ema, n_erro, n, n_slew);
#endif

        vTaskDelay(pdMS_TO_TICKS(PERIODO_MS));
    }
}

void max6675_start(void)
{
    pinos_init();
    xTaskCreatePinnedToCore(max6675_task, "max6675", 4096, NULL, 4, NULL, 0);
}

bool max6675_get(float *temp_c)
{
    if (!g_tem_valida) return false;
    if (temp_c) *temp_c = g_ultima_c;
    return true;
}

/* =====================================================================
 *  TESTE DE BANCADA — nao retorna
 *
 *  Roteiro de validacao, na ordem:
 *   1. Sem termopar ligado: deve acusar D2=1 (aberto) em toda leitura.
 *      Se em vez disso vier 0xFFFF, o problema e alimentacao/fiacao, nao
 *      o termopar.
 *   2. Termopar ligado, ambiente: deve dar a temperatura da sala, +-2 C
 *      contra um termometro qualquer. Erro de 1 LSB = 0,25 C.
 *   3. Dedo na ponta do termopar: sobe para ~30 C em poucos segundos.
 *      Se nao subir, polaridade invertida (troque T+ com T-).
 *   4. Agua fervendo: ~98 C em Joinville (altitude ~5 m, ou seja, 100 C
 *      menos a correcao da pressao do dia). Esse e o ponto de calibracao
 *      alto que da para fazer sem forno.
 *   5. Gelo picado com agua: 0 C. Cuidado: o CI satura em 0 C, entao esse
 *      ponto confirma o zero mas nao detecta offset negativo.
 * ===================================================================== */
void max6675_test_run(void)
{
    pinos_init();

    ESP_LOGW(TAG, "=== TESTE DE BANCADA DO MAX6675 ===");
    ESP_LOGW(TAG, "ligacao: VCC->3V3  GND->GND  SCK->GPIO%d  CS->GPIO%d  SO->GPIO%d",
             PIN_SCK, PIN_CS, PIN_SO);
    ESP_LOGW(TAG, "uma leitura por segundo, com o quadro cru em hex e em bits");

    uint32_t n = 0, n_ok = 0;

    for (;;) {
        leitura_t r = le_uma();
        n++;
        if (r.ok) n_ok++;

        char bits[17];
        for (int i = 0; i < 16; i++)
            bits[i] = (r.bruto & (0x8000 >> i)) ? '1' : '0';
        bits[16] = '\0';

        printf("[%4" PRIu32 "] 0x%04X  %s  D15=%d D2=%d  T=%7.2f C  %s  (ok %" PRIu32 "/%" PRIu32 ")\n",
               n, r.bruto, bits, r.dummy_ruim ? 1 : 0, r.aberto ? 1 : 0,
               r.temp_c, diagnostico(r.bruto), n_ok, n);

        vTaskDelay(pdMS_TO_TICKS(1000));
    }
}
