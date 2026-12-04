#include "pipeline_test.h"
#include "isotp.h"
#include "twai_handler.h"
#include <string.h>
#include <stdio.h>
#include <stdbool.h>
#include <inttypes.h>
#include "driver/twai.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

static const char *TAG = "PIPE";

#define DID_A            0x6403   // rotacao  - resposta de 19 B (FF + 3 CF)
#define DID_B            0x6413   // marcha   - resposta de 14 B (FF + 2 CF)
#define ALVO             BMW_DME_ADDR
#define RESP_ID          BMW_RESP_ID_FROM(BMW_DME_ADDR)

#define JANELA_MS        400      // quanto tempo escutar depois do 1o request
#define REPETICOES       5
#define FILA             128

// Defasagens testadas, em ms, entre o request A e o request B.
// O 0 e o controle: os dois praticamente juntos.
// O -1 e o outro controle: serial puro (espera A responder antes de B).
static const int g_defasagens[] = { -1, 0, 5, 10, 15, 20 };
#define N_DEF (sizeof(g_defasagens) / sizeof(g_defasagens[0]))

// ----------------------------------------------------------------------------
//  Monta e envia "22 <DID>" em BMW extended 11-bit, Single Frame.
//    byte 0 = endereco do alvo
//    byte 1 = PCI: 0x03 = single frame, 3 bytes de dados
//    bytes 2..4 = 22 DIDh DIDl
// ----------------------------------------------------------------------------
static int manda_request(uint16_t did)
{
    twai_message_t m = {0};
    m.identifier = BMW_REQ_ID;
    m.data_length_code = 5;
    m.data[0] = ALVO;
    m.data[1] = 0x03;
    m.data[2] = 0x22;
    m.data[3] = (uint8_t)(did >> 8);
    m.data[4] = (uint8_t)(did & 0xFF);
    if (twai_transmit(&m, pdMS_TO_TICKS(50)) != ESP_OK) {
        twai_inc_tx_fail();
        return -1;
    }
    twai_inc_tx();
    return 0;
}

// Flow Control: sem isso a ECU para no First Frame e o teste nao conclui nada.
static void manda_fc(void)
{
    twai_message_t m = {0};
    m.identifier = BMW_REQ_ID;
    m.data_length_code = 4;
    m.data[0] = ALVO;
    m.data[1] = 0x30;   // ContinueToSend
    m.data[2] = 0x00;   // BS = 0, manda tudo
    m.data[3] = 0x00;   // STmin = 0
    if (twai_transmit(&m, pdMS_TO_TICKS(50)) == ESP_OK) twai_inc_tx();
    else twai_inc_tx_fail();
}

// ----------------------------------------------------------------------------
//  Uma rodada: manda A, espera 'defasagem' ms, manda B, e loga tudo que
//  chegar em RESP_ID durante a janela.
//
//  defasagem < 0 significa serial: espera a resposta de A fechar antes de
//  mandar B. E o controle - o comportamento de hoje.
// ----------------------------------------------------------------------------
static void rodada(QueueHandle_t q, int defasagem, int *n_a, int *n_b, int *n_nrc)
{
    can_frame_ts_t f;
    while (xQueueReceive(q, &f, 0) == pdTRUE) { }   // drena

    int64_t t0 = esp_timer_get_time();
    bool b_enviado = false;

    manda_request(DID_A);
    if (defasagem == 0) {
        manda_request(DID_B);
        b_enviado = true;
    }

    *n_a = *n_b = *n_nrc = 0;
    int64_t fim = t0 + (int64_t)JANELA_MS * 1000;

    while (esp_timer_get_time() < fim) {
        // manda B na hora certa, se ainda nao mandou
        if (!b_enviado && defasagem > 0 &&
            (esp_timer_get_time() - t0) >= (int64_t)defasagem * 1000) {
            manda_request(DID_B);
            b_enviado = true;
            ESP_LOGI(TAG, "   [%5lld us] --> request B (0x%04X)",
                     esp_timer_get_time() - t0, DID_B);
        }

        if (xQueueReceive(q, &f, pdMS_TO_TICKS(2)) != pdTRUE) continue;
        if (f.msg.identifier != RESP_ID) continue;
        if (f.msg.data_length_code < 2)  continue;
        if (f.msg.data[0] != BMW_TESTER_ADDR) continue;

        int64_t dt = (int64_t)f.timestamp_us - t0;
        char hex[32]; int p = 0;
        for (int i = 0; i < f.msg.data_length_code; i++)
            p += snprintf(&hex[p], sizeof(hex) - p, "%02X ", f.msg.data[i]);

        uint8_t pci = f.msg.data[1] & 0xF0;
        const char *tipo = (pci == 0x00) ? "SF" : (pci == 0x10) ? "FF"
                         : (pci == 0x20) ? "CF" : (pci == 0x30) ? "FCr" : "??";
        ESP_LOGI(TAG, "   [%5lld us] <-- %s  %s", dt, tipo, hex);

        // Responde o First Frame para a ECU nao travar
        if (pci == 0x10) manda_fc();

        // Identifica de quem e a resposta pelo eco do DID.
        // SF: F1 0L 62 DIDh DIDl ...     FF: F1 1H LL 62 DIDh DIDl ...
        const uint8_t *e = NULL;
        if (pci == 0x00 && f.msg.data_length_code >= 5) e = &f.msg.data[2];
        if (pci == 0x10 && f.msg.data_length_code >= 6) e = &f.msg.data[3];
        if (e) {
            if (e[0] == 0x62) {
                uint16_t did = ((uint16_t)e[1] << 8) | e[2];
                if      (did == DID_A) { (*n_a)++; ESP_LOGW(TAG, "        ^ resposta de A (0x%04X)", did); }
                else if (did == DID_B) { (*n_b)++; ESP_LOGW(TAG, "        ^ resposta de B (0x%04X)", did); }
                else                     ESP_LOGW(TAG, "        ^ DID inesperado 0x%04X", did);
            } else if (e[0] == 0x7F) {
                (*n_nrc)++;
                uint8_t nrc = (f.msg.data_length_code >= 5) ? f.msg.data[4] : 0;
                const char *txt = (nrc == 0x21) ? "busyRepeatRequest - A ECU RECUSOU O 2o PEDIDO"
                                : (nrc == 0x78) ? "responsePending"
                                                : "";
                ESP_LOGW(TAG, "        ^ NRC 0x%02X  %s", nrc, txt);
            }
        }

        // No modo serial, so manda B depois que A terminou de chegar
        if (defasagem < 0 && !b_enviado && *n_a > 0) {
            // espera os CFs de A escoarem
            vTaskDelay(pdMS_TO_TICKS(15));
            manda_request(DID_B);
            b_enviado = true;
            ESP_LOGI(TAG, "   [%5lld us] --> request B (serial)",
                     esp_timer_get_time() - t0);
        }
    }
}

static void pipeline_task(void *arg)
{
    (void)arg;
    vTaskDelay(pdMS_TO_TICKS(3000));

    QueueHandle_t q = twai_subscribe(FILA);
    if (!q) {
        ESP_LOGE(TAG, "twai_subscribe falhou");
        vTaskDelete(NULL);
        return;
    }

    ESP_LOGW(TAG, "============================================================");
    ESP_LOGW(TAG, "  H1: a DME aceita DOIS requests em voo ao mesmo tempo?");
    ESP_LOGW(TAG, "  A = 0x%04X (rotacao)   B = 0x%04X (marcha)", DID_A, DID_B);
    ESP_LOGW(TAG, "  request em 0x%03X, resposta esperada em 0x%03X",
             BMW_REQ_ID, RESP_ID);
    ESP_LOGW(TAG, "============================================================");

    int res_a[N_DEF], res_b[N_DEF], res_n[N_DEF];

    for (size_t i = 0; i < N_DEF; i++) {
        int d = g_defasagens[i];
        int sa = 0, sb = 0, sn = 0;

        ESP_LOGW(TAG, "------------------------------------------------------------");
        if (d < 0)       ESP_LOGW(TAG, "  CONTROLE SERIAL: B so depois de A responder");
        else if (d == 0) ESP_LOGW(TAG, "  DEFASAGEM 0 ms: A e B praticamente juntos");
        else             ESP_LOGW(TAG, "  DEFASAGEM %d ms", d);

        for (int r = 0; r < REPETICOES; r++) {
            int a, b, n;
            rodada(q, d, &a, &b, &n);
            sa += a; sb += b; sn += n;
            vTaskDelay(pdMS_TO_TICKS(100));
        }
        res_a[i] = sa; res_b[i] = sb; res_n[i] = sn;
        ESP_LOGW(TAG, "  => em %d rodadas: A respondeu %d, B respondeu %d, NRC %d",
                 REPETICOES, sa, sb, sn);
    }

    ESP_LOGW(TAG, "============================================================");
    ESP_LOGW(TAG, "  RESULTADO  (%d rodadas por caso)", REPETICOES);
    ESP_LOGW(TAG, "  %-18s %5s %5s %5s  %s", "caso", "A", "B", "NRC", "veredito");
    for (size_t i = 0; i < N_DEF; i++) {
        char nome[24];
        if (g_defasagens[i] < 0)       snprintf(nome, sizeof(nome), "serial (controle)");
        else                            snprintf(nome, sizeof(nome), "defasagem %d ms", g_defasagens[i]);
        const char *v;
        if (res_a[i] >= REPETICOES && res_b[i] >= REPETICOES) v = "AS DUAS -> PIPELINE FUNCIONA";
        else if (res_n[i] > 0)                                 v = "recusou (ver NRC no log)";
        else if (res_a[i] > 0 && res_b[i] == 0)                v = "so A - B descartado";
        else if (res_b[i] > 0 && res_a[i] == 0)                v = "so B - A abortado";
        else                                                    v = "inconclusivo";
        ESP_LOGW(TAG, "  %-18s %5d %5d %5d  %s", nome, res_a[i], res_b[i], res_n[i], v);
    }
    ESP_LOGW(TAG, "============================================================");
    ESP_LOGW(TAG, "  Compare com a linha 'serial': ela e o comportamento de hoje.");
    ESP_LOGW(TAG, "  Reflashe com ENABLE_PIPE_TEST 0 para voltar.");

    vTaskDelete(NULL);
}

void pipeline_test_start(void)
{
    xTaskCreate(pipeline_task, "pipe_test", 6144, NULL, 6, NULL);
}
