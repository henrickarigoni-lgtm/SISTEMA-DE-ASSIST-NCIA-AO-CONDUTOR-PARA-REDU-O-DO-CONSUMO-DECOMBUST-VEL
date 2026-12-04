/* =====================================================================
 *  porta_test.c — diagnostico dos pinos usados pelo TWAI
 *  TCC BMW G 310 GS · ESP-IDF v6.0.1 · ESP32
 *
 *  POR QUE ESTE ARQUIVO EXISTE
 *  Depois que o ESP32 antigo queimou, o novo nao recebe nada (rx=0) com o
 *  barramento comprovadamente vivo no transceptor. A suspeita e que o RXD
 *  de 5 V do TJA1050 tenha danificado a entrada do GPIO27. Este teste
 *  separa "pino queimado" de "transceptor queimado" SEM depender da moto.
 *
 *  COMO USAR — dois estagios, nesta ordem
 *
 *  ESTAGIO 1: desconecte o transceptor dos pinos. Ligue um jumper curto
 *             ligando PINO_TX em PINO_RX, direto entre os dois pinos.
 *
 *  ESTAGIO 2: rode primeiro com PAR_ALTERNATIVO 1 (GPIO18/19, pinos que
 *             nunca viram 5 V). Se passar, o codigo e o controlador estao
 *             bons. Depois rode com PAR_ALTERNATIVO 0 (GPIO25/27).
 *
 *             passa em 18/19 e passa em 25/27  -> pinos sadios, culpa do
 *                                                 transceptor
 *             passa em 18/19 e FALHA em 25/27  -> GPIO25 ou GPIO27 morto
 *             falha nos dois                   -> jumper solto ou erro de
 *                                                 montagem, nao e a placa
 *
 *  O TWAI sobe em TWAI_MODE_NO_ACK (auto-teste): nao exige ACK de ninguem,
 *  entao nao precisa de outro no na rede. O quadro sai de verdade pelo pino
 *  de TX, percorre o jumper e volta pelo pino de RX — que e exatamente o
 *  caminho que se quer testar. A flag .self faz o controlador aceitar o
 *  proprio quadro de volta.
 * ===================================================================== */
#include <stdio.h>
#include <string.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "driver/gpio.h"
#include "driver/twai.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "esp_rom_sys.h"
#include "twai_handler.h"
#include "porta_test.h"

/* ---------------- configuracao ---------------- */
/* ORDEM CORRETA: 1 PRIMEIRO, depois 0.
   Comecar pelo par de producao (25/27) nao separa nada: se falhar, voce nao
   sabe se o pino morreu ou se o jumper esta solto. O par de controle
   (18/19) nunca viu 5 V - se ELE falhar, o problema e montagem, nao a placa.
   So depois que 18/19 passar e que a falha em 25/27 vira diagnostico.      */
#define PAR_ALTERNATIVO   1     /* 0 = testa 25/27 (os de producao)
                                   1 = testa 18/19 (par de controle)      */

#if PAR_ALTERNATIVO
  #define PINO_TX   GPIO_NUM_18
  #define PINO_RX   GPIO_NUM_19
#else
  #define PINO_TX   GPIO_NUM_25
  #define PINO_RX   GPIO_NUM_27
#endif

#define KBPS_TESTE    500       /* mesma velocidade do barramento da moto  */
#define PERIODO_MS    500       /* um quadro a cada meio segundo           */

static const char *TAG = "PORTA";

/* =====================================================================
 *  ESTAGIO 1 — integridade eletrica dos pinos, sem TWAI
 *  Um pino com a entrada danificada falha aqui: ou nao le o que ele mesmo
 *  escreveu, ou ignora o pull-up/pull-down interno.
 * ===================================================================== */
static bool testa_pino(gpio_num_t pino)
{
    bool ok = true;

    /* --- a) escreve e le de volta --- */
    gpio_config_t io = {
        .pin_bit_mask = 1ULL << pino,
        .mode         = GPIO_MODE_INPUT_OUTPUT,   /* le o proprio nivel    */
        .pull_up_en   = GPIO_PULLUP_DISABLE,
        .pull_down_en = GPIO_PULLDOWN_DISABLE,
        .intr_type    = GPIO_INTR_DISABLE,
    };
    ESP_ERROR_CHECK(gpio_config(&io));

    for (int v = 0; v <= 1; v++) {
        gpio_set_level(pino, v);
        esp_rom_delay_us(200);
        int lido = gpio_get_level(pino);
        if (lido != v) {
            ESP_LOGE(TAG, "  GPIO%d: escrevi %d, li %d  -> SAIDA ou ENTRADA ruim",
                     pino, v, lido);
            ok = false;
        }
    }

    /* --- b) entrada com pull-up interno --- */
    io.mode         = GPIO_MODE_INPUT;
    io.pull_up_en   = GPIO_PULLUP_ENABLE;
    io.pull_down_en = GPIO_PULLDOWN_DISABLE;
    ESP_ERROR_CHECK(gpio_config(&io));
    vTaskDelay(pdMS_TO_TICKS(5));
    if (gpio_get_level(pino) != 1) {
        ESP_LOGE(TAG, "  GPIO%d: pull-up interno nao sobe -> entrada em curto "
                      "com GND, ou carga externa ainda ligada", pino);
        ok = false;
    }

    /* --- c) entrada com pull-down interno --- */
    io.pull_up_en   = GPIO_PULLUP_DISABLE;
    io.pull_down_en = GPIO_PULLDOWN_ENABLE;
    ESP_ERROR_CHECK(gpio_config(&io));
    vTaskDelay(pdMS_TO_TICKS(5));
    if (gpio_get_level(pino) != 0) {
        ESP_LOGE(TAG, "  GPIO%d: pull-down interno nao desce -> entrada em curto "
                      "com 3V3, ou carga externa ainda ligada", pino);
        ok = false;
    }

    /* devolve o pino ao estado neutro */
    io.pull_down_en = GPIO_PULLDOWN_DISABLE;
    gpio_config(&io);

    ESP_LOGI(TAG, "  GPIO%d: %s", pino, ok ? "OK" : "*** FALHOU ***");
    return ok;
}

/* =====================================================================
 *  ESTAGIO 2 — laco CAN de verdade pelo par de pinos
 * ===================================================================== */
static void loop_can(void)
{
    twai_general_config_t g = TWAI_GENERAL_CONFIG_DEFAULT(PINO_TX, PINO_RX,
                                                          TWAI_MODE_NO_ACK);
    g.tx_queue_len = 5;
    g.rx_queue_len = 10;

    twai_timing_config_t t = TWAI_TIMING_CONFIG_500KBITS();
    twai_filter_config_t f = TWAI_FILTER_CONFIG_ACCEPT_ALL();

    ESP_ERROR_CHECK(twai_driver_install(&g, &t, &f));
    ESP_ERROR_CHECK(twai_start());
    ESP_LOGI(TAG, "TWAI em AUTO-TESTE @ %d kbps  TX=GPIO%d  RX=GPIO%d",
             KBPS_TESTE, PINO_TX, PINO_RX);
    ESP_LOGW(TAG, "==> o jumper entre GPIO%d e GPIO%d precisa estar no lugar",
             PINO_TX, PINO_RX);

    uint32_t enviados = 0, recebidos = 0, perdidos = 0;
    uint8_t  seq = 0;

    while (1) {
        twai_message_t tx = {0};
        tx.identifier       = 0x123;
        tx.data_length_code = 8;
        tx.self             = 1;      /* aceita o proprio quadro de volta */
        for (int i = 0; i < 8; i++) tx.data[i] = seq + i;

        esp_err_t r = twai_transmit(&tx, pdMS_TO_TICKS(100));
        if (r != ESP_OK) {
            ESP_LOGE(TAG, "TX #%lu falhou (%s)", (unsigned long)enviados,
                     esp_err_to_name(r));
        } else {
            enviados++;
        }

        twai_message_t rx;
        if (twai_receive(&rx, pdMS_TO_TICKS(100)) == ESP_OK) {
            recebidos++;
            bool igual = (rx.identifier == tx.identifier) &&
                         (rx.data_length_code == 8) &&
                         (memcmp(rx.data, tx.data, 8) == 0);
            ESP_LOGI(TAG, "RX ID=0x%03lX DLC=%d  %02X %02X %02X %02X %02X %02X %02X %02X  %s",
                     (unsigned long)rx.identifier, rx.data_length_code,
                     rx.data[0], rx.data[1], rx.data[2], rx.data[3],
                     rx.data[4], rx.data[5], rx.data[6], rx.data[7],
                     igual ? "<- confere" : "<- DADOS DIFERENTES");
        } else {
            perdidos++;
            ESP_LOGE(TAG, "nada recebido (perdidos=%lu de %lu enviados)",
                     (unsigned long)perdidos, (unsigned long)enviados);
        }

        if ((enviados % 10) == 0 && enviados > 0) {
            twai_status_info_t st;
            twai_get_status_info(&st);
            ESP_LOGW(TAG, "parcial: enviados=%lu recebidos=%lu perdidos=%lu "
                          "| state=%d tec=%d rec=%d",
                     (unsigned long)enviados, (unsigned long)recebidos,
                     (unsigned long)perdidos, st.state,
                     st.tx_error_counter, st.rx_error_counter);
        }

        seq++;
        vTaskDelay(pdMS_TO_TICKS(PERIODO_MS));
    }
}

/* ---------------- ponto de entrada ---------------- */
void porta_test_run(void)
{
    ESP_LOGW(TAG, "============================================================");
    ESP_LOGW(TAG, "  TESTE DE PORTAS — par %s: TX=GPIO%d  RX=GPIO%d",
             PAR_ALTERNATIVO ? "ALTERNATIVO (controle)" : "DE PRODUCAO",
             PINO_TX, PINO_RX);
    ESP_LOGW(TAG, "  Transceptor DESCONECTADO, jumper entre os dois pinos.");
    ESP_LOGW(TAG, "============================================================");

    /* Estagio 0 — varredura: o problema e destes dois pinos ou da placa toda?
     * Usa as APIs diretas (gpio_pullup_dis/gpio_pulldown_en) em vez do
     * gpio_config, para descartar tambem um erro de configuracao. */
    {
        static const gpio_num_t lista[] = {
            GPIO_NUM_4, GPIO_NUM_5, GPIO_NUM_13, GPIO_NUM_14, GPIO_NUM_18,
            GPIO_NUM_19, GPIO_NUM_21, GPIO_NUM_22, GPIO_NUM_25, GPIO_NUM_26,
            GPIO_NUM_27, GPIO_NUM_32, GPIO_NUM_33,
        };
        int n_ok = 0, n = sizeof(lista) / sizeof(lista[0]);
        ESP_LOGW(TAG, "Estagio 0 — varredura de pinos (NADA ligado na placa)");
        for (int i = 0; i < n; i++) {
            gpio_num_t g = lista[i];
            gpio_reset_pin(g);
            gpio_set_direction(g, GPIO_MODE_INPUT);
            gpio_pulldown_dis(g); gpio_pullup_en(g);
            vTaskDelay(pdMS_TO_TICKS(20));
            int pu = gpio_get_level(g);
            gpio_pullup_dis(g); gpio_pulldown_en(g);
            vTaskDelay(pdMS_TO_TICKS(20));
            int pd = gpio_get_level(g);
            gpio_pulldown_dis(g);
            bool ok = (pu == 1 && pd == 0);
            if (ok) n_ok++;
            ESP_LOGI(TAG, "  GPIO%-2d  pull-up le %d  pull-down le %d  %s",
                     g, pu, pd, ok ? "ok" : "<-- preso em alto");
        }
        ESP_LOGW(TAG, "Estagio 0: %d de %d pinos livres", n_ok, n);
        if (n_ok == 0)
            ESP_LOGE(TAG, "NENHUM pino desce: placa alimentada por fora, "
                          "espetada na protoboard, ou 3V3 sujo - nao e dano de pino");
    }

    ESP_LOGW(TAG, "Estagio 1 em 15 s — TIRE o jumper e deixe GPIO%d/GPIO%d SOLTOS",
             PINO_TX, PINO_RX);
    vTaskDelay(pdMS_TO_TICKS(15000));
    ESP_LOGI(TAG, "Estagio 1 — integridade eletrica");
    bool a = testa_pino(PINO_TX);
    bool b = testa_pino(PINO_RX);

    if (!a || !b) {
        ESP_LOGE(TAG, "Estagio 1 FALHOU. Se nao ha nada ligado nos pinos, o dano");
        ESP_LOGE(TAG, "e no proprio ESP32 e o Estagio 2 nao vai passar.");
    } else {
        ESP_LOGI(TAG, "Estagio 1 OK nos dois pinos.");
    }

    ESP_LOGW(TAG, "Estagio 2 em 15 s — RECOLOQUE o jumper GPIO%d <-> GPIO%d",
             PINO_TX, PINO_RX);
    vTaskDelay(pdMS_TO_TICKS(15000));

    /* Estagio 1.5 — o jumper conduz? Teste digital puro, sem TWAI.
     * Separa "jumper/montagem" de "controlador CAN" antes do laco. */
    gpio_reset_pin(PINO_TX); gpio_reset_pin(PINO_RX);
    gpio_set_direction(PINO_TX, GPIO_MODE_OUTPUT);
    gpio_set_direction(PINO_RX, GPIO_MODE_INPUT);
    gpio_set_pull_mode(PINO_RX, GPIO_FLOATING);
    int l0, l1;
    gpio_set_level(PINO_TX, 0); esp_rom_delay_us(200); l0 = gpio_get_level(PINO_RX);
    gpio_set_level(PINO_TX, 1); esp_rom_delay_us(200); l1 = gpio_get_level(PINO_RX);
    ESP_LOGW(TAG, "Jumper: TX=0 -> RX le %d | TX=1 -> RX le %d  => %s",
             l0, l1, (l0 == 0 && l1 == 1) ? "CONDUZ" : "*** NAO CONDUZ (jumper/pino errado) ***");
    gpio_reset_pin(PINO_TX); gpio_reset_pin(PINO_RX);

    loop_can();      /* nao retorna */
}

/* =====================================================================
 *  Atividade eletrica no pino de RX — diagnostico sem TWAI
 * ===================================================================== */
void rx_pino_atividade(void)
{
    const gpio_num_t pino = (gpio_num_t)TWAI_RX_GPIO;

    gpio_reset_pin(pino);
    gpio_set_direction(pino, GPIO_MODE_INPUT);
    gpio_set_pull_mode(pino, GPIO_FLOATING);

    uint32_t transicoes = 0, altas = 0, amostras = 0;
    int anterior = gpio_get_level(pino);
    int64_t fim = esp_timer_get_time() + 1000000;   /* 1 s */

    while (esp_timer_get_time() < fim) {
        int v = gpio_get_level(pino);
        if (v != anterior) { transicoes++; anterior = v; }
        if (v) altas++;
        amostras++;
    }

    float pct = amostras ? (100.0f * altas / amostras) : 0.0f;
    ESP_LOGW(TAG, "ATIVIDADE no GPIO%d (RX): %lu transicoes em 1 s, "
                  "%.1f%% do tempo em nivel alto (%lu amostras)",
             pino, (unsigned long)transicoes, pct, (unsigned long)amostras);

    if (transicoes == 0) {
        ESP_LOGE(TAG, "  PINO MUDO: o transceiver nao entrega sinal. Nivel fixo em %d.",
                 anterior);
        ESP_LOGE(TAG, "  Nao adianta mexer em taxa nem em filtro - e hardware.");
    } else if (transicoes < 100) {
        ESP_LOGE(TAG, "  Quase nada: ruido ou trafego muito esparso.");
    } else {
        ESP_LOGW(TAG, "  SINAL CHEGA no pino. Se rx=0 mesmo assim, a suspeita "
                      "passa a ser a TAXA do barramento.");
    }
}

/* =====================================================================
 *  Teste cruzado: 25<->19 e 27<->18
 *  Cada par e testado nos DOIS sentidos. Assim se sabe se o pino falha
 *  como saida, como entrada, ou nos dois.
 * ===================================================================== */
static bool par_sentido(gpio_num_t saida, gpio_num_t entrada)
{
    gpio_reset_pin(saida);
    gpio_reset_pin(entrada);
    gpio_set_direction(saida,  GPIO_MODE_OUTPUT);
    gpio_set_direction(entrada, GPIO_MODE_INPUT);
    gpio_set_pull_mode(entrada, GPIO_FLOATING);

    int erros = 0, lido0 = -1, lido1 = -1;
    for (int r = 0; r < 20; r++) {                 /* repete p/ pegar mau contato */
        gpio_set_level(saida, 0); esp_rom_delay_us(500);
        lido0 = gpio_get_level(entrada);
        gpio_set_level(saida, 1); esp_rom_delay_us(500);
        lido1 = gpio_get_level(entrada);
        if (lido0 != 0 || lido1 != 1) erros++;
    }
    ESP_LOGI(TAG, "  GPIO%-2d -> GPIO%-2d :  0->%d  1->%d   %s",
             saida, entrada, lido0, lido1,
             erros == 0 ? "OK" : (erros == 20 ? "*** SEM LIGACAO ***"
                                              : "*** INTERMITENTE ***"));
    return erros == 0;
}

void teste_cruzado(void)
{
    ESP_LOGW(TAG, "============================================================");
    ESP_LOGW(TAG, "  TESTE CRUZADO — jumpers: GPIO25<->GPIO19 e GPIO27<->GPIO18");
    ESP_LOGW(TAG, "  Transceptor DESCONECTADO. So os dois jumpers e o USB.");
    ESP_LOGW(TAG, "============================================================");

    while (1) {
        int ok = 0;
        ESP_LOGW(TAG, "-- par TX: GPIO25 <-> GPIO19 --");
        ok += par_sentido(GPIO_NUM_25, GPIO_NUM_19);   /* 25 como saida (uso real) */
        ok += par_sentido(GPIO_NUM_19, GPIO_NUM_25);   /* 25 como entrada          */
        ESP_LOGW(TAG, "-- par RX: GPIO27 <-> GPIO18 --");
        ok += par_sentido(GPIO_NUM_18, GPIO_NUM_27);   /* 27 como entrada (uso real) */
        ok += par_sentido(GPIO_NUM_27, GPIO_NUM_18);   /* 27 como saida            */

        ESP_LOGW(TAG, "==> %d de 4 sentidos OK%s", ok,
                 ok == 4 ? " - os dois pinos estao bons nos dois sentidos" : "");
        vTaskDelay(pdMS_TO_TICKS(2000));
    }
}
