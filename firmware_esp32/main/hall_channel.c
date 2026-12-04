/* =====================================================================
 *  hall_channel.c — velocidade da roda por efeito Hall (A3144)
 *  ESP-IDF v6.x · ESP32 · TCC BMW G 310 GS · Anderson Rigoni
 *
 *  Arranjo copiado do sistema do Lucas Gabriel Bernardino: sensor Hall
 *  UNIPOLAR A3144 + 6 imas de neodimio equidistantes na roda. Unipolar
 *  comuta com a presenca de um unico polo, o que dispensa alternar norte
 *  e sul na montagem mecanica. Saida em coletor aberto: repouso em ALTO
 *  (pull-up), e vai a BAIXO quando o ima passa -> conta-se borda de
 *  DESCIDA.
 *
 *  DIFERENCAS DELIBERADAS em relacao ao A3144 do repo dele
 *  (rustfied/src/sensor.rs), todas por defeito observado no codigo:
 *
 *  1. Ele mede o intervalo em MILISSEGUNDOS inteiros
 *     (`elapse.as_millis()`). A 60 km/h o intervalo entre imas e 20 ms,
 *     entao 1 ms de quantizacao ja e 5% de erro na velocidade; a 120
 *     km/h, 10%. Aqui o intervalo e em MICROSSEGUNDOS
 *     (esp_timer_get_time()), e o erro de quantizacao vira ruido de
 *     fundo (<0,01%).
 *
 *  2. No Rust dele a velocidade NUNCA CAI A ZERO: `update()` so roda
 *     dentro da interrupcao, entao com a roda parada nao ha mais borda,
 *     o `elapse` congela no ultimo valor e `hall_speed` fica eternamente
 *     na velocidade de antes da parada - o que destroi exatamente o uso
 *     que ele declara para o sensor, detectar travamento de roda.
 *     E REGRESSAO, nao omissao de projeto: a versao Python dele tinha
 *         if elapse > 950:  # Considering it zero so we can measure
 *             km_per_hour = 0.0   #  when the wheel locks
 *     e a reescrita em Rust perdeu. Aqui existe HALL_TIMEOUT_MS (500 ms,
 *     metade do dele): sem borda nesse tempo, a saida e zero.
 *
 *  3. O campo `rot` dele (`60000.0 / elapse_ms`) esta 6x ALTO: uma volta
 *     sao 6 imas, logo a rotacao da roda e 60000/(6*dt_ms). O
 *     `hall_speed` dele divide por 6 corretamente, so o `rot` nao. Aqui
 *     a rotacao sai dividida por N_IMAS.
 *
 *  Se for comparar as duas aquisicoes no mesmo ensaio, lembrar que a
 *  serie `rot` do CSV dele precisa ser dividida por 6 antes.
 *
 *  LIGACAO
 *      A3144             ESP32
 *      -----             -----
 *      pino 1 (VCC) -->  5V      (o A3144 exige 4,5 a 24 V; NAO funciona
 *                                 em 3V3 - este e o unico componente da
 *                                 bancada que realmente precisa de 5 V)
 *      pino 2 (GND) -->  GND
 *      pino 3 (OUT) -->  GPIO22  + pull-up de 10k para 3V3
 *
 *  O pull-up vai para 3V3, NUNCA para 5 V: a saida e coletor aberto, ela
 *  nao gera tensao, so puxa para o terra - quem define o nivel alto e o
 *  pull-up. Com ele em 5 V o GPIO leva 5 V (ver Relatorio 013: e a
 *  suspeita do que danificou o GPIO27).
 *
 *  O pull-up INTERNO do ESP32 (~45k) funciona na bancada mas e fraco
 *  para fiacao longa com o motor ligado; na moto, 10k externo mais um
 *  capacitor de 100 nF do pino para o terra (corte em ~160 kHz, muito
 *  acima da borda util de 100 Hz). O codigo liga o interno de qualquer
 *  forma - em paralelo com o externo nao faz mal.
 *
 *  MONTAGEM: OS IMAS VAO NA COROA
 *
 *  A coroa e parafusada no cubo da roda traseira e gira 1:1 com ela, logo
 *  nada muda na conta: uma volta da coroa e uma volta da roda, e o raio
 *  que entra na velocidade e o do PNEU, nunca o da coroa. O raio de
 *  montagem dos imas nao aparece em nenhuma equacao de velocidade - so
 *  nos esforcos mecanicos e na largura do pulso.
 *
 *  Consequencias que SAO do raio de montagem (~105 mm, coroa de ~46T):
 *
 *   - Forca centrifuga: a 120 km/h a roda faz 992 rpm e o ima ve 115 g.
 *     Para um ima de 2 g sao 2,3 N. Na borda do pneu seria 3x isso, logo
 *     a coroa e a escolha certa - mas 2,3 N em superficie engraxada pede
 *     epoxi com desengraxe serio ou retencao mecanica. Ima solto a 120
 *     km/h entra na corrente.
 *
 *   - Largura do pulso: ima de 5 mm a 120 km/h passa em 0,46 ms; a 24
 *     km/h, 2,3 ms. Muito acima do tempo de resposta do A3144 e bem
 *     abaixo do DT_MIN_US de 4 ms, entao nem a borda se perde nem o
 *     anti-repique a corta.
 *
 *   - A coroa e de ACO: colado direto nela, o ima tem o fluxo em parte
 *     curto-circuitado pela propria peca e o campo que chega ao sensor
 *     cai. Medir o entreferro maximo que ainda comuta COM o ima ja
 *     montado na coroa, nunca com o ima solto na mao.
 *
 *   - Esticar a corrente MOVE O EIXO TRASEIRO, e com ele a coroa. Fixar
 *     o suporte do sensor em algo que ande com o eixo (o carrinho da
 *     pinca traseira serve); se ele ficar num ponto fixo do balanco,
 *     cada regulagem de corrente desalinha o sensor e "conferir o gap"
 *     passa a ser obrigatorio depois de cada ajuste.
 *
 *   - Limalha ferrosa do desgaste da corrente gruda no ima. Montar na
 *     face interna, longe da corrente, e limpar antes de cada ensaio.
 *
 *   - Se a coroa tiver 6 furos de parafuso, use-os para indexar os 6
 *     imas: o espacamento sai exato de graca. Com 5 furos, a indexacao e
 *     por angulo e o erro e inevitavel - e por isso que existe a
 *     estimativa por volta (ver o bloco do ring, abaixo).
 * ===================================================================== */
#include <stdio.h>
#include <string.h>
#include <math.h>
#include <stdbool.h>
#include <inttypes.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "driver/gpio.h"
#include "esp_attr.h"
#include "esp_timer.h"
#include "esp_log.h"
#include "hall_channel.h"

/* ---------------- geometria ---------------- */
#define HALL_GPIO        GPIO_NUM_22   /* livre: 25/27 TWAI, 23+34 bico,   */
                                       /* 35/32 MAP, 14/13/26 MAX6675,     */
                                       /* 18/19 porta_test                 */
#define N_IMAS           6             /* imas equidistantes na roda       */

/* Raio da roda em metros. 0,3209 = 150/70 R17 traseiro SEM CARGA
 * (aro 17" = 215,9 mm + flanco 150*0,70 = 105 mm).
 *
 * ATENCAO: o raio DE ROLAMENTO e ~3% menor que esse, por causa da
 * deformacao sob carga, e isso entra como erro SISTEMATICO de 3% na
 * velocidade - sempre para cima. O jeito certo de resolver nao e
 * estimar: marque o pneu e o chao, empurre a moto com o piloto em cima
 * por exatamente 5 voltas, meca a distancia e divida. Depois ajuste
 * este numero contra a velocidade da DME pelo CAN, que voce ja tem.
 *
 * EM QUAL RODA: o TCC do Lucas nao diz - a legenda da Figura 20 e so
 * "na roda da motocicleta". Aponta para a traseira o wheel_radius de
 * 32,0 cm do codigo dele (traseiro 150/70 R17 = 32,09 cm; dianteiro
 * 110/80 R19 = 32,93 cm) e o resto da instrumentacao dele ser toda
 * traseira. Confirmar com ele; se for dianteira, usar 0.3293f. */
#define R_RODA_M         0.3209f

/* ---------------- tempo ---------------- */
/* Rejeita borda mais proxima que isso da anterior. 4 ms por ima
 * corresponde a ~300 km/h: nenhum sinal real cabe ai, entao o que for
 * rejeitado e repique de borda ou ruido de vibracao. Conta-se quantas
 * foram rejeitadas - se o numero crescer junto com a velocidade, o
 * problema e blindagem/pull-up, nao o sensor. */
#define DT_MIN_US        4000

/* Sem borda por este tempo, a velocidade e ZERO.
 *
 * E o compromisso central deste canal, e precisa ir para o texto do
 * TCC: 500 ms e tambem (a) a LATENCIA para detectar roda travada e
 * (b) o PISO de velocidade mensuravel. Com 6 imas e esta roda, 500 ms
 * entre imas equivale a 2,4 km/h - abaixo disso o canal le zero mesmo
 * com a roda girando. Aumentar o timeout baixa o piso e atrasa a
 * deteccao de travamento; diminuir faz o contrario. Mais imas melhoram
 * os dois ao mesmo tempo, e sao a solucao de verdade se 2,4 km/h
 * incomodar. */
#define HALL_TIMEOUT_MS  500

#define PERIODO_MS       100   /* 10 Hz de saida, igual ao resto da telemetria */

#define HALL_CSV         0     /* 0 = TEXTO LEGIVEL no terminal.  <== agora
                                * 1 = "$H,<us>,<kmh>,<rpm_roda>,<dt_us>" para
                                *     o capture_log.py. Mesma pendencia do $T:
                                *     o script ainda nao conhece o prefixo. */

/* Velocidade plausivel maxima; acima disso a amostra e descartada. */
#define KMH_MAX          200.0f

static const char *TAG = "hall";

/* ---------------- estado compartilhado com a ISR ---------------- */
/* Guarda os N_IMAS ultimos intervalos, para as DUAS estimativas:
 *
 *  - INSTANTANEA: mediana dos 3 ultimos intervalos. Rapida, para pegar
 *    transitorio - travamento de roda e um evento curto, e suavizar
 *    esconde justamente o que se quer medir.
 *
 *  - POR VOLTA: soma dos N_IMAS ultimos intervalos = tempo de UMA volta
 *    completa, e a distancia e a circunferencia inteira. Isso cancela
 *    EXATAMENTE o erro de espacamento dos imas, qualquer que ele seja:
 *    a soma dos arcos e a circunferencia, nao importa como os imas estao
 *    distribuidos. Custa a latencia de uma volta (60 ms a 120 km/h,
 *    300 ms a 24 km/h).
 *
 * Isso existe porque os imas estao colados na COROA e foram indexados a
 * mao: espacamento desigual e quase garantido, e ele produz ondulacao
 * periodica na velocidade instantanea, a 6 por volta. A mediana NAO
 * resolve isso - ela enviesa para o intervalo do meio. A media por volta
 * resolve.
 *
 * Use a instantanea para detectar travamento e a por volta para
 * velocidade de regime e para calibrar R_RODA_M contra o CAN. */
static volatile uint32_t g_dt_us[N_IMAS];
static volatile uint8_t  g_idx;
static volatile int64_t  g_ultima_borda_us;
static volatile uint32_t g_n_bordas;
static volatile uint32_t g_n_rejeitadas;

static portMUX_TYPE g_mux = portMUX_INITIALIZER_UNLOCKED;

/* saida */
static volatile float g_kmh, g_rpm, g_kmh_volta;
static volatile bool  g_tem_valida;

static void IRAM_ATTR hall_isr(void *arg)
{
    (void)arg;
    int64_t agora = esp_timer_get_time();
    int64_t dt    = agora - g_ultima_borda_us;

    if (g_ultima_borda_us != 0 && dt < DT_MIN_US) {
        g_n_rejeitadas++;
        return;
    }

    if (g_ultima_borda_us != 0 && dt < 0x7FFFFFFF) {
        g_dt_us[g_idx] = (uint32_t)dt;
        g_idx = (uint8_t)((g_idx + 1) % N_IMAS);
    }
    g_ultima_borda_us = agora;
    g_n_bordas++;
}

/* ---------------- calculo ---------------- */
static uint32_t mediana3(uint32_t a, uint32_t b, uint32_t c)
{
    if ((a <= b && b <= c) || (c <= b && b <= a)) return b;
    if ((b <= a && a <= c) || (c <= a && a <= b)) return a;
    return c;
}

/* dt entre imas (us) -> km/h e rpm da roda. Supoe imas equidistantes -
   e por isso que esta estimativa carrega o erro de espacamento. */
static void dt_para_vel(uint32_t dt_us, float *kmh, float *rpm)
{
    const float circ_m = 2.0f * (float)M_PI * R_RODA_M;
    const float arco_m = circ_m / (float)N_IMAS;   /* distancia por ima */
    float dt_s = (float)dt_us * 1e-6f;

    *kmh = (arco_m / dt_s) * 3.6f;
    /* rotacao da RODA: uma volta = N_IMAS intervalos. (O repo do Lucas
       esquece este /N_IMAS no campo `rot`.) */
    *rpm = 60.0f / (dt_s * (float)N_IMAS);
}

/* soma dos N_IMAS intervalos (us) = uma volta -> km/h.
   Imune ao espacamento dos imas: a soma dos arcos e a circunferencia. */
static float volta_para_kmh(uint32_t soma_us)
{
    const float circ_m = 2.0f * (float)M_PI * R_RODA_M;
    return (circ_m / ((float)soma_us * 1e-6f)) * 3.6f;
}

static void pino_init(void)
{
    gpio_config_t cfg = {
        .pin_bit_mask = (1ULL << HALL_GPIO),
        .mode         = GPIO_MODE_INPUT,
        .pull_up_en   = GPIO_PULLUP_ENABLE,    /* coletor aberto precisa */
        .pull_down_en = GPIO_PULLDOWN_DISABLE,
        .intr_type    = GPIO_INTR_NEGEDGE,     /* ima presente = nivel BAIXO */
    };
    ESP_ERROR_CHECK(gpio_config(&cfg));

    /* ESP_OK ou ESP_ERR_INVALID_STATE (outro modulo ja instalou) */
    esp_err_t r = gpio_install_isr_service(0);
    if (r != ESP_OK && r != ESP_ERR_INVALID_STATE) ESP_ERROR_CHECK(r);

    ESP_ERROR_CHECK(gpio_isr_handler_add(HALL_GPIO, hall_isr, NULL));
}

static void hall_task(void *arg)
{
    (void)arg;
    uint32_t n = 0, n_implausivel = 0;

    ESP_LOGI(TAG, "canal Hall: A3144 em GPIO%d, %d imas, raio %.4f m "
                  "(circunf %.3f m, %.4f m por ima)",
             HALL_GPIO, N_IMAS, R_RODA_M,
             2.0f * (float)M_PI * R_RODA_M,
             2.0f * (float)M_PI * R_RODA_M / (float)N_IMAS);
    ESP_LOGI(TAG, "timeout %d ms -> piso de %.2f km/h e latencia de %d ms "
                  "para acusar roda parada",
             HALL_TIMEOUT_MS,
             (2.0f * (float)M_PI * R_RODA_M / (float)N_IMAS)
                 / (HALL_TIMEOUT_MS * 1e-3f) * 3.6f,
             HALL_TIMEOUT_MS);

#if !HALL_CSV
    printf("\nH |   km/h     km/h     dif    rpm_roda     dt    bordas rejeit implaus\n");
    printf("H |  (inst)  (volta)  (i-v)                 (ms)\n");
#endif

    for (;;) {
        uint32_t dts[N_IMAS], bordas, rejeit;
        uint8_t  idx;
        int64_t  ult;

        portENTER_CRITICAL(&g_mux);
        for (int i = 0; i < N_IMAS; i++) dts[i] = g_dt_us[i];
        idx = g_idx;
        ult = g_ultima_borda_us;
        bordas = g_n_bordas;
        rejeit = g_n_rejeitadas;
        portEXIT_CRITICAL(&g_mux);

        /* idx aponta para a PROXIMA escrita, logo os mais recentes sao
           idx-1, idx-2, idx-3 (modulo N_IMAS). */
        uint32_t d0 = dts[(idx + N_IMAS - 1) % N_IMAS];
        uint32_t d1 = dts[(idx + N_IMAS - 2) % N_IMAS];
        uint32_t d2 = dts[(idx + N_IMAS - 3) % N_IMAS];

        uint32_t soma = 0;
        bool volta_cheia = true;
        for (int i = 0; i < N_IMAS; i++) {
            if (!dts[i]) { volta_cheia = false; break; }
            soma += dts[i];
        }

        n++;
        float kmh = 0.0f, rpm = 0.0f, kmh_volta = 0.0f;
        uint32_t dt = 0;
        bool parada = false;

        int64_t idade_us = esp_timer_get_time() - ult;

        if (ult == 0) {
            /* nenhuma borda desde o boot: nao da para afirmar nada */
            kmh = 0.0f; rpm = 0.0f; parada = true;
        } else if (idade_us > (int64_t)HALL_TIMEOUT_MS * 1000) {
            /* roda parada ou travada - o ponto 2 da lista no topo */
            kmh = 0.0f; rpm = 0.0f; parada = true;
            g_tem_valida = true;
        } else if (d0 && d1 && d2) {
            dt = mediana3(d0, d1, d2);
            dt_para_vel(dt, &kmh, &rpm);
            if (volta_cheia) kmh_volta = volta_para_kmh(soma);

            if (kmh > KMH_MAX) {
                /* Descarta a amostra inteira em vez de publicar um valor
                   meio velho e meio novo: um dt absurdo nao diz nada nem
                   sobre a velocidade nem sobre a rotacao. */
                n_implausivel++;
                ESP_LOGW(TAG, "%.1f km/h implausivel (dt=%" PRIu32 " us) descartado",
                         kmh, dt);
                vTaskDelay(pdMS_TO_TICKS(PERIODO_MS));
                continue;
            } else {
                g_tem_valida = true;
            }
        } else {
            /* 1 ou 2 bordas so: ainda nao ha mediana. Espera. */
            vTaskDelay(pdMS_TO_TICKS(PERIODO_MS));
            continue;
        }

        g_kmh       = kmh;
        g_rpm       = rpm;
        g_kmh_volta = kmh_volta;

#if HALL_CSV
        printf("$H,%lld,%.2f,%.2f,%.2f,%" PRIu32 "\n",
               (long long)esp_timer_get_time(), kmh, kmh_volta, rpm, dt);
#else
        printf("H | %7.2f  %7.2f  %+6.2f   %7.1f  %7.2f  %6" PRIu32 " %6" PRIu32 " %6" PRIu32 "%s\n",
               kmh, kmh_volta, (kmh_volta > 0.0f) ? (kmh - kmh_volta) : 0.0f,
               rpm, dt * 1e-3f, bordas, rejeit, n_implausivel,
               parada ? "   <-- PARADA/TRAVADA" : "");
#endif

        vTaskDelay(pdMS_TO_TICKS(PERIODO_MS));
    }
}

void hall_channel_start(void)
{
    pino_init();
    xTaskCreatePinnedToCore(hall_task, "hall", 4096, NULL, 4, NULL, 0);
}

/* kmh = instantanea (rapida, para transitorio/travamento)
   kmh_volta = media de uma volta (imune ao espacamento dos imas); vale 0
   enquanto nao houver uma volta completa de intervalos. */
bool hall_get(float *kmh, float *rpm_roda, float *kmh_volta)
{
    if (!g_tem_valida) return false;
    if (kmh)       *kmh       = g_kmh;
    if (rpm_roda)  *rpm_roda  = g_rpm;
    if (kmh_volta) *kmh_volta = g_kmh_volta;
    return true;
}

/* =====================================================================
 *  TESTE DE BANCADA — nao retorna
 *
 *  Roteiro:
 *   1. Sem ima perto: o nivel do pino tem que ficar em 1 e a contagem de
 *      bordas parada. Se contar borda sozinho, falta pull-up ou ha ruido.
 *   2. Passe um ima pelo sensor devagar: UMA borda por passagem. Duas ou
 *      tres por passagem = repique; aumente DT_MIN_US ou pareie o
 *      capacitor de 100 nF.
 *   3. Confirme a POLARIDADE do ima: o A3144 e unipolar e so comuta com
 *      um dos polos. Se nao comutar, vire o ima. Monte todos os 6 com a
 *      MESMA face para fora - um invertido significa uma borda faltando
 *      por volta, e a velocidade sai 6/5 do valor real nos trechos em
 *      que ele passa.
 *   4. Gire a roda uma volta completa na mao, devagar: a contagem tem que
 *      subir exatamente 6. Se subir 5 ou 7, o problema e montagem
 *      (espacamento ou ima invertido), nao software.
 *   5. Meca a DISTANCIA de uma volta empurrando a moto, e corrija
 *      R_RODA_M. Nao confie no raio nominal do pneu.
 * ===================================================================== */
void hall_test_run(void)
{
    pino_init();

    ESP_LOGW(TAG, "=== TESTE DE BANCADA DO CANAL HALL (A3144) ===");
    ESP_LOGW(TAG, "ligacao: VCC->5V  GND->GND  OUT->GPIO%d + pull-up 10k p/ 3V3",
             HALL_GPIO);
    ESP_LOGW(TAG, "repouso = nivel 1; ima presente = nivel 0; conta borda de descida");
    ESP_LOGW(TAG, "gire a roda UMA volta devagar: a contagem deve subir %d", N_IMAS);

    uint32_t ultimo_n = 0;

    for (;;) {
        uint32_t dts[N_IMAS], bordas, rejeit;
        uint8_t idx;
        portENTER_CRITICAL(&g_mux);
        for (int i = 0; i < N_IMAS; i++) dts[i] = g_dt_us[i];
        idx = g_idx;
        bordas = g_n_bordas; rejeit = g_n_rejeitadas;
        portEXIT_CRITICAL(&g_mux);

        uint32_t soma = 0; bool cheia = true;
        for (int i = 0; i < N_IMAS; i++) {
            if (!dts[i]) { cheia = false; break; }
            soma += dts[i];
        }

        printf("nivel=%d  bordas=%-6" PRIu32 " (+%-3" PRIu32 ")  rejeit=%-5" PRIu32 "\n",
               gpio_get_level(HALL_GPIO), bordas, bordas - ultimo_n, rejeit);

        /* Os N_IMAS intervalos da ultima volta, em ordem cronologica. E
           com esta linha que se mede o ESPACAMENTO dos imas: a regime
           constante os N numeros deviam ser iguais. O desvio entre eles e
           o erro de indexacao na coroa, e ele aparece em graus. */
        printf("   vao: ");
        for (int i = 0; i < N_IMAS; i++) {
            uint32_t d = dts[(idx + i) % N_IMAS];
            printf("%7.2f ", d * 1e-3f);
        }
        printf("ms");
        if (cheia) {
            printf("   -> volta %7.2f ms = %6.2f km/h\n",
                   soma * 1e-3f, volta_para_kmh(soma));
            printf("   graus por vao: ");
            for (int i = 0; i < N_IMAS; i++) {
                uint32_t d = dts[(idx + i) % N_IMAS];
                printf("%5.1f ", 360.0f * (float)d / (float)soma);
            }
            printf("(ideal %.1f cada)\n", 360.0f / (float)N_IMAS);
        } else {
            printf("   (volta incompleta)\n");
        }

        ultimo_n = bordas;
        vTaskDelay(pdMS_TO_TICKS(1000));
    }
}
