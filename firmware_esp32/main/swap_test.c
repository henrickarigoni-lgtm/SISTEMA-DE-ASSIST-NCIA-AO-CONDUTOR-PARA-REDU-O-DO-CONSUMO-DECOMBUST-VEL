// Teste de troca de barramento CAN (OBD 25/27 <-> CAN high 22/23) com UM controlador TWAI.
// Metodo A: stop + uninstall + install + start (troca "oficial" do driver).
// Metodo B: driver rodando, so reencaminha os sinais TX/RX pela matriz de GPIO.
// Mede: tempo da troca e tempo ate o 1o quadro valido no barramento novo. Modo LISTEN_ONLY.
// Nao retorna. Ligar com ENABLE_SWAP_TEST 1 em main.c.
#include <stdio.h>
#include <stdlib.h>
#include "driver/twai.h"
#include "driver/gpio.h"
#include "esp_timer.h"
#include "esp_rom_gpio.h"
#include "soc/gpio_sig_map.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#define N_CICLOS 20
static const int PINOS[2][2] = { {25, 27}, {22, 23} };   // {TX, RX}: 0 = OBD, 1 = CAN high
static const char *NOME[2] = { "OBD ", "HIGH" };

static void instala(int b)
{
    twai_general_config_t g = TWAI_GENERAL_CONFIG_DEFAULT(PINOS[b][0], PINOS[b][1], TWAI_MODE_LISTEN_ONLY);
    g.rx_queue_len = 64;
    twai_timing_config_t t = TWAI_TIMING_CONFIG_500KBITS();
    twai_filter_config_t f = TWAI_FILTER_CONFIG_ACCEPT_ALL();
    twai_driver_install(&g, &t, &f);
    twai_start();
}

static int64_t primeiro_quadro(uint32_t *id)
{
    twai_message_t m;
    int64_t t0 = esp_timer_get_time();
    twai_clear_receive_queue();
    if (twai_receive(&m, pdMS_TO_TICKS(300)) != ESP_OK) return -1;
    *id = m.identifier;
    return esp_timer_get_time() - t0;
}

static int cmp(const void *a, const void *b) { int64_t x = *(int64_t *)a, y = *(int64_t *)b; return (x > y) - (x < y); }
static int64_t med(int64_t *v, int n) { qsort(v, n, sizeof *v, cmp); return v[n / 2]; }

static void rodada(char metodo)
{
    int64_t sw[2][N_CICLOS], fq[2][N_CICLOS];
    int ok[2] = {0, 0}, falha[2] = {0, 0};
    int b = 0;
    instala(0);
    vTaskDelay(pdMS_TO_TICKS(200));
    for (int c = 0; c < N_CICLOS * 2; c++) {
        b ^= 1;
        int64_t t0 = esp_timer_get_time();
        if (metodo == 'A') {
            twai_stop();
            twai_driver_uninstall();
            instala(b);
        } else {
            esp_rom_gpio_connect_in_signal(PINOS[b][1], TWAI_RX_IDX, false);
            esp_rom_gpio_connect_out_signal(PINOS[b][0], TWAI_TX_IDX, false, false);
            gpio_set_direction(PINOS[b ^ 1][0], GPIO_MODE_OUTPUT);
            gpio_set_level(PINOS[b ^ 1][0], 1);           // TX antigo em recessivo
        }
        int64_t t1 = esp_timer_get_time();
        uint32_t id = 0;
        int64_t q = primeiro_quadro(&id);
        if (q < 0) falha[b]++;
        else { sw[b][ok[b]] = t1 - t0; fq[b][ok[b]++] = q; }
        printf("SWAP,%c,%s,troca_us=%lld,1o_quadro_us=%lld,id=%03lX\n", metodo, NOME[b],
               t1 - t0, q, (unsigned long)id);
    }
    for (int k = 0; k < 2; k++)
        if (ok[k]) printf("RESUMO,%c,%s,troca_med_us=%lld,1o_quadro_med_us=%lld,ok=%d,sem_quadro=%d\n",
                          metodo, NOME[k], med(sw[k], ok[k]), med(fq[k], ok[k]), ok[k], falha[k]);
        else printf("RESUMO,%c,%s,nenhum quadro em %d trocas\n", metodo, NOME[k], falha[k]);
    twai_stop();
    twai_driver_uninstall();
}

void swap_test_run(void)
{
    vTaskDelay(pdMS_TO_TICKS(1000));
    for (;;) {
        rodada('A');
        rodada('B');
        vTaskDelay(pdMS_TO_TICKS(3000));
    }
}
