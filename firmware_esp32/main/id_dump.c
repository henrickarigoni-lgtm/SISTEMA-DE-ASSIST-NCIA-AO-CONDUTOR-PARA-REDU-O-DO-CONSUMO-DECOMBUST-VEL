#include "id_dump.h"
#include "twai_handler.h"
#include <stdio.h>
#include <stdbool.h>
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

static const char *TAG = "IDDUMP";

// ============================================================================
//  CONFIGURACAO
// ============================================================================
//  IDs a despejar. Os tres abaixo sao os que reagiram ao acelerador no
//  Log_023 - bytes que estavam parados passaram a varrer quase 0-255:
//     0x110 b5   constante -> 33-235
//     0x10C b5   12-13     -> 63-254      b7  constante -> 0-253
//     0x190 b3   197-213   -> 5-245
//  Todos de 100 Hz e todos da DME (confirmado pela remocao da ECU).
static const uint32_t g_ids_alvo[] = { 0x110, 0x10C, 0x190 };
#define N_ALVO  (sizeof(g_ids_alvo) / sizeof(g_ids_alvo[0]))

#define DUMP_SEG      60    // duracao do despejo, em segundos
#define DUMP_KBPS    500    // 0 = mantem a taxa atual
#define FILA         256

// ============================================================================

static bool alvo(uint32_t id)
{
    for (size_t i = 0; i < N_ALVO; i++) if (g_ids_alvo[i] == id) return true;
    return false;
}

static void id_dump_task(void *arg)
{
    (void)arg;
    vTaskDelay(pdMS_TO_TICKS(1500));

    QueueHandle_t q = twai_subscribe(FILA);
    if (!q) { ESP_LOGE(TAG, "twai_subscribe falhou"); vTaskDelete(NULL); return; }

#if DUMP_KBPS
    twai_handler_set_baud(DUMP_KBPS);
#endif

    ESP_LOGW(TAG, "============================================================");
    ESP_LOGW(TAG, "  DESPEJO DE SERIE TEMPORAL - %d ID(s), %d s, %d kbps",
             (int)N_ALVO, DUMP_SEG, twai_handler_get_kbps());
    for (size_t i = 0; i < N_ALVO; i++)
        ESP_LOGW(TAG, "     0x%03lX", (unsigned long)g_ids_alvo[i]);
    ESP_LOGW(TAG, "============================================================");

    // ESPERA HAVER TRAFEGO antes de abrir a janela de 60 s.
    //
    // Sem isto o despejo contava os 60 s no vazio: na captura Log_024 o
    // barramento estava mudo (rx=0 do inicio ao fim, provavelmente ignicao
    // desligada) e a rodada inteira se perdeu com o acelerador sendo girado
    // para ninguem. O bus_scan ja tinha essa espera; o id_dump nao.
    can_frame_ts_t f;
    ESP_LOGW(TAG, "Aguardando trafego no barramento...");
    int avisos = 0;
    while (1) {
        if (xQueueReceive(q, &f, pdMS_TO_TICKS(500)) == pdTRUE) break;
        if (++avisos % 6 == 0) {   // a cada ~3 s
            ESP_LOGE(TAG, "Barramento MUDO ha %d s. Ligue a IGNICAO.", avisos / 2);
            ESP_LOGE(TAG, "  (se ja estiver ligada: confira CAN_H/CAN_L, GND comum,");
            ESP_LOGE(TAG, "   e 60 ohm entre CAN_H e CAN_L)");
        }
    }
    ESP_LOGW(TAG, ">>> Trafego detectado. A JANELA COMECA AGORA.");
    ESP_LOGW(TAG, ">>> Gire o acelerador devagar ate o fim e devagar de volta,");
    ESP_LOGW(TAG, ">>> TRES vezes, com pausa entre elas. %d s.", DUMP_SEG);
    ESP_LOGW(TAG, "============================================================");

    printf("$C,HEADER,t_ms,can_id,b0,b1,b2,b3,b4,b5,b6,b7\n");
    fflush(stdout);

    while (xQueueReceive(q, &f, 0) == pdTRUE) { }

    int64_t t0 = esp_timer_get_time();
    int64_t fim = t0 + (int64_t)DUMP_SEG * 1000000;
    uint32_t n = 0;
    int prox = 10;

    while (esp_timer_get_time() < fim) {
        if (xQueueReceive(q, &f, pdMS_TO_TICKS(50)) != pdTRUE) continue;
        if (f.msg.extd || f.msg.rtr)     continue;
        if (!alvo(f.msg.identifier))     continue;

        int dlc = f.msg.data_length_code; if (dlc > 8) dlc = 8;
        // t relativo ao inicio do despejo, para o eixo comecar em zero
        uint32_t t = (uint32_t)((f.timestamp_us - t0) / 1000);
        printf("$C,%lu,%03lX", (unsigned long)t, (unsigned long)f.msg.identifier);
        for (int i = 0; i < 8; i++)
            printf(",%d", i < dlc ? f.msg.data[i] : 0);
        putchar('\n');
        n++;

        int s = (int)((esp_timer_get_time() - t0) / 1000000);
        if (s >= prox) {
            ESP_LOGI(TAG, "   %2d s | %lu frames", s, (unsigned long)n);
            prox += 10;
        }
    }
    fflush(stdout);

    float dur = (float)(esp_timer_get_time() - t0) / 1000000.0f;
    ESP_LOGW(TAG, "============================================================");
    ESP_LOGW(TAG, "  FIM - %lu frames em %.1f s (%.0f/s)",
             (unsigned long)n, dur, n / dur);
    if (n == 0) {
        ESP_LOGE(TAG, "  NENHUM frame dos IDs alvo! Havia trafego no barramento,");
        ESP_LOGE(TAG, "  mas nao destes IDs. Confira g_ids_alvo em id_dump.c ou");
        ESP_LOGE(TAG, "  rode o bus_scan antes para ver o que esta circulando.");
    }
    ESP_LOGW(TAG, "  Arquivo: Log_NNN_..._bytes.csv");
    ESP_LOGW(TAG, "  Plote cada byte contra t_ms. Rampa = sinal. Chuvisco = checksum.");

    vTaskDelete(NULL);
}

void id_dump_start(void)
{
    xTaskCreate(id_dump_task, "id_dump", 6144, NULL, 6, NULL);
}
