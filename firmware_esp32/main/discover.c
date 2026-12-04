#include "discover.h"
#include "isotp.h"
#include "twai_handler.h"
#include <string.h>
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

static const char *TAG = "DISCOVER";

// =================================================================
//  Descobridor promiscuo: manda request e captura TUDO que aparece
//  em um range de IDs por um tempo determinado.
//
//  Nao filtra por response ID conhecido. Loga qualquer frame que
//  apareca em IDs candidatos de resposta UDS.
// =================================================================

typedef struct {
    uint32_t id;
    uint8_t  data[8];
    uint8_t  dlc;
    uint32_t delta_ms;   // ms apos o request
} captured_frame_t;

static QueueHandle_t s_disc_q = NULL;

static void hex_str(char *out, size_t outsz, const uint8_t *data, int len)
{
    int pos = 0;
    for (int i = 0; i < len && pos < (int)outsz - 4; i++) {
        pos += snprintf(&out[pos], outsz - pos, "%02X ", data[i]);
    }
}

// =================================================================
//  Drena qualquer frame em range [id_min, id_max] por window_ms.
//  Loga TODOS os IDs distintos que aparecem.
// =================================================================
static int listen_window(uint32_t id_min, uint32_t id_max, uint32_t window_ms, uint32_t request_ts_ms)
{
    can_frame_ts_t f;
    uint32_t deadline = esp_timer_get_time() / 1000 + window_ms;
    int responders = 0;

    // Tracking: ate 16 IDs distintos
    uint32_t seen_ids[16] = {0};
    int seen_count = 0;

    while ((esp_timer_get_time() / 1000) < deadline) {
        if (xQueueReceive(s_disc_q, &f, pdMS_TO_TICKS(20)) != pdTRUE) continue;
        if (f.msg.identifier < id_min || f.msg.identifier > id_max) continue;

        // Ja vimos esse ID?
        bool dup = false;
        for (int i = 0; i < seen_count; i++) {
            if (seen_ids[i] == f.msg.identifier) { dup = true; break; }
        }
        if (dup) continue;

        if (seen_count < 16) seen_ids[seen_count++] = f.msg.identifier;

        char hex[64];
        hex_str(hex, sizeof(hex), f.msg.data, f.msg.data_length_code);
        uint32_t delta = (f.timestamp_us / 1000) - request_ts_ms;
        ESP_LOGI(TAG, "  <- ID=0x%03X dlc=%d  %s  (+%ums)",
                 (unsigned)f.msg.identifier, f.msg.data_length_code, hex, (unsigned)delta);
        responders++;
    }
    return responders;
}

// =================================================================
//  Envia frame CAN puro (sem ISO-TP) e escuta tudo no range
// =================================================================
static int send_and_listen(uint32_t req_id, const uint8_t *data, uint8_t len,
                           uint32_t id_min, uint32_t id_max, uint32_t window_ms,
                           const char *label)
{
    twai_message_t msg = {0};
    msg.identifier = req_id;
    msg.data_length_code = 8;
    memcpy(msg.data, data, len);
    for (int i = len; i < 8; i++) msg.data[i] = 0xAA;

    // Limpa fila antes
    can_frame_ts_t junk;
    while (xQueueReceive(s_disc_q, &junk, 0) == pdTRUE) {}

    ESP_LOGI(TAG, "[%s] -> ID=0x%03X dlc=8  payload[%d]", label, (unsigned)req_id, len);
    uint32_t ts = esp_timer_get_time() / 1000;
    if (twai_transmit(&msg, pdMS_TO_TICKS(100)) != ESP_OK) {
        ESP_LOGW(TAG, "  tx fail");
        return -1;
    }

    int n = listen_window(id_min, id_max, window_ms, ts);
    if (n == 0) ESP_LOGW(TAG, "  (nenhuma resposta em 0x%03X..0x%03X em %ums)",
                        (unsigned)id_min, (unsigned)id_max, (unsigned)window_ms);
    else ESP_LOGI(TAG, "  ==> %d respondente(s) distinto(s)", n);
    return n;
}

// =================================================================
//  Task principal
// =================================================================
static void discover_task(void *arg)
{
    vTaskDelay(pdMS_TO_TICKS(3000));

    s_disc_q = twai_subscribe(128);
    if (!s_disc_q) {
        ESP_LOGE(TAG, "twai_subscribe falhou");
        vTaskDelete(NULL);
        return;
    }

    ESP_LOGI(TAG, "=========================================================");
    ESP_LOGI(TAG, "  DESCOBRIDOR PROMISCUO - escuta TUDO que responder");
    ESP_LOGI(TAG, "=========================================================");

    // ---------- TESTE 1: OBD-II broadcast funcional ----------
    ESP_LOGI(TAG, "");
    ESP_LOGI(TAG, "### TESTE 1: OBD-II 0x7DF Mode 01 PID 00 (broadcast funcional)");
    ESP_LOGI(TAG, "    Captura range 0x7E0..0x7EF por 800ms");
    // Mode 01 PID 00: SF len=2, payload = 01 00
    uint8_t req_01_00[8] = { 0x02, 0x01, 0x00, 0, 0, 0, 0, 0 };
    send_and_listen(0x7DF, req_01_00, 8, 0x7E0, 0x7EF, 800, "OBD2-Mode01-PID00");

    vTaskDelay(pdMS_TO_TICKS(500));

    // ---------- TESTE 2: OBD-II Mode 09 PID 02 (VIN) ----------
    ESP_LOGI(TAG, "");
    ESP_LOGI(TAG, "### TESTE 2: OBD-II 0x7DF Mode 09 PID 02 (VIN broadcast)");
    uint8_t req_09_02[8] = { 0x02, 0x09, 0x02, 0, 0, 0, 0, 0 };
    send_and_listen(0x7DF, req_09_02, 8, 0x7E0, 0x7EF, 800, "OBD2-VIN");

    vTaskDelay(pdMS_TO_TICKS(500));

    // ---------- TESTE 3: OBD-II Mode 03 (DTCs ativos) ----------
    ESP_LOGI(TAG, "");
    ESP_LOGI(TAG, "### TESTE 3: OBD-II 0x7DF Mode 03 (DTCs ativos broadcast)");
    uint8_t req_03[8] = { 0x01, 0x03, 0, 0, 0, 0, 0, 0 };
    send_and_listen(0x7DF, req_03, 8, 0x7E0, 0x7EF, 800, "OBD2-DTC");

    vTaskDelay(pdMS_TO_TICKS(500));

    // ---------- TESTE 4: OBD-II Physical em CADA endereco 0x7E0..0x7E7 ----------
    ESP_LOGI(TAG, "");
    ESP_LOGI(TAG, "### TESTE 4: OBD-II Physical varrendo 0x7E0..0x7E7");
    for (uint32_t req = 0x7E0; req <= 0x7E7; req++) {
        uint8_t req_phys[8] = { 0x02, 0x01, 0x00, 0, 0, 0, 0, 0 };
        char label[32];
        snprintf(label, sizeof(label), "PHYS-0x%03X", (unsigned)req);
        send_and_listen(req, req_phys, 8, 0x7E0, 0x7EF, 300, label);
        vTaskDelay(pdMS_TO_TICKS(100));
    }

    vTaskDelay(pdMS_TO_TICKS(500));

    // ---------- TESTE 5: BMW Extended varrendo target byte 0x00..0x3F ----------
    ESP_LOGI(TAG, "");
    ESP_LOGI(TAG, "### TESTE 5: BMW 0x6F1 varrendo target byte 0x00..0x3F");
    ESP_LOGI(TAG, "    (TesterPresent SF=2 bytes, payload [target][02][3E][00][pad])");
    for (uint8_t tgt = 0x00; tgt <= 0x3F; tgt++) {
        // Frame: [target_addr][SF len=2][3E 00][padding]
        uint8_t req[8] = { tgt, 0x02, 0x3E, 0x00, 0xCC, 0xCC, 0xCC, 0xCC };
        char label[32];
        snprintf(label, sizeof(label), "BMW-tgt-0x%02X", tgt);
        // Resposta esperada em 0x600+target, mas escuta todo o range
        send_and_listen(0x6F1, req, 8, 0x600, 0x6EF, 200, label);
        vTaskDelay(pdMS_TO_TICKS(50));
    }

    vTaskDelay(pdMS_TO_TICKS(500));

    // ---------- TESTE 6: BMW Extended varrendo 0x40..0x7F ----------
    ESP_LOGI(TAG, "");
    ESP_LOGI(TAG, "### TESTE 6: BMW 0x6F1 varrendo target byte 0x40..0x7F");
    for (uint8_t tgt = 0x40; tgt <= 0x7F; tgt++) {
        uint8_t req[8] = { tgt, 0x02, 0x3E, 0x00, 0xCC, 0xCC, 0xCC, 0xCC };
        char label[32];
        snprintf(label, sizeof(label), "BMW-tgt-0x%02X", tgt);
        send_and_listen(0x6F1, req, 8, 0x600, 0x6EF, 200, label);
        vTaskDelay(pdMS_TO_TICKS(50));
    }

    ESP_LOGI(TAG, "");
    ESP_LOGI(TAG, "=========================================================");
    ESP_LOGI(TAG, "  FIM DA DESCOBERTA. Procure linhas '<- ID=0x...' acima.");
    ESP_LOGI(TAG, "  Qualquer ID que apareceu eh um respondente real.");
    ESP_LOGI(TAG, "=========================================================");

    while (1) vTaskDelay(pdMS_TO_TICKS(60000));
}

void discover_start(void)
{
    xTaskCreate(discover_task, "discover", 4096, NULL, 6, NULL);
}
