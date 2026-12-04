#include "can_logger.h"
#include "twai_handler.h"
#include <inttypes.h>
#include <stdio.h>
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

static const char *TAG = "CAN";

static void logger_task(void *arg)
{
    QueueHandle_t q = (QueueHandle_t)arg;
    can_frame_ts_t f;
    char hex[64];

    while (1) {
        if (xQueueReceive(q, &f, portMAX_DELAY) != pdTRUE) continue;

        int pos = 0;
        int dlc = f.msg.data_length_code;
        if (dlc > 8) dlc = 8;
        for (int i = 0; i < dlc; i++) {
            pos += snprintf(&hex[pos], sizeof(hex) - pos, "%02X ", f.msg.data[i]);
        }

        // Formato: [timestamp_us] ID=0xNNN DLC=N  AA BB CC ...
        ESP_LOGI(TAG, "[%" PRIu32 " us] ID=0x%03" PRIX32 " %s DLC=%d  %s",
                 f.timestamp_us,
                 f.msg.identifier,
                 f.msg.extd ? "(ext)" : "     ",
                 f.msg.data_length_code,
                 hex);
    }
}

void can_logger_start(void)
{
    QueueHandle_t q = twai_subscribe(256);
    if (!q) {
        ESP_LOGE(TAG, "twai_subscribe falhou - logger nao vai funcionar");
        return;
    }
    xTaskCreate(logger_task, "can_log", 4096, q, 5, NULL);
    ESP_LOGI(TAG, "CAN logger ativo - frames sairao neste terminal");
}
