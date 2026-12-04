#include "csv_out.h"
#include "link_uart.h"
#include "twai_handler.h"
#include <stdio.h>
#include <string.h>
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

static const char *TAG = "CSVOUT";

// Versao do formato. Se mudar a ordem/numero de colunas, incremente - o
// script no PC checa isso e avisa em vez de gravar um CSV torto.
#define CSV_FORMAT_VERSION  2

#define CSV_FRAME_QUEUE_DEPTH 256

static bool s_ativo = false;

bool csv_out_ativo(void) { return s_ativo; }

static inline uint32_t csv_now_ms(void)
{
    return (uint32_t)(esp_timer_get_time() / 1000);
}

uint32_t csv_out_now_ms(void) { return csv_now_ms(); }

void csv_out_start(void)
{
    s_ativo = true;
    // Cabecalho: o script usa para validar o formato antes de gravar.
    printf("$H,v%d,t_ms,ecu,did,tabela,sinal,valor\n", CSV_FORMAT_VERSION);
    printf("$H,v%d,TIMING,t_ms,ecu,did,rtt_us,n_bytes,ok\n", CSV_FORMAT_VERSION);
    fflush(stdout);
    ESP_LOGI(TAG, "saida CSV ATIVA - capture com Log_data/capture_log.py");
}

// ----------------------------------------------------------------------------
//  Uma linha por sinal decodificado (formato longo).
//
//  Formato longo (e nao uma coluna por sinal) de proposito: cada DID chega em
//  um instante diferente, entao nao existe "linha completa" no barramento.
//  O script no PC reamostra para o formato largo (uma coluna por sinal) na
//  hora de montar o dataset do MPC.
// ----------------------------------------------------------------------------
void csv_out_signal(const char *ecu, uint16_t did, const char *tabela,
                    const char *sinal, double valor, bool inteiro, long long raw,
                    uint32_t t_ms)
{
    if (!s_ativo) return;

    // Campos de texto vem da tabela estatica (sem virgula), mas a checagem
    // fica aqui para o CSV nunca quebrar caso a tabela mude.
    if (inteiro) {
        link_printf("$S,%lu,%s,%04X,%s,%s,%lld\n",
               (unsigned long)t_ms, ecu, did, tabela, sinal, raw);
    } else {
        link_printf("$S,%lu,%s,%04X,%s,%s,%.4f\n",
               (unsigned long)t_ms, ecu, did, tabela, sinal, valor);
    }
}

// ----------------------------------------------------------------------------
//  Timing de transacao UDS - a medida da velocidade do barramento.
//
//  Sai SEMPRE que o modo ativo fecha (ou perde) uma transacao, inclusive nas
//  falhas: um timeout de 500 ms num DID mudo tambem e informacao de timing.
//  Como e uma linha por DID (e nao uma por sinal), o custo de UART dela e
//  desprezivel perto do bloco de $S que vem logo atras.
// ----------------------------------------------------------------------------
void csv_out_timing(const char *ecu, uint16_t did, uint32_t rtt_us,
                    int n_bytes, bool ok, uint32_t t_ms)
{
    if (!s_ativo) return;
    printf("$T,%lu,%s,%04X,%lu,%d,%d\n",
           (unsigned long)t_ms, ecu, did, (unsigned long)rtt_us, n_bytes, ok ? 1 : 0);
}

// ----------------------------------------------------------------------------
//  Frames CAN crus - opcional, ver aviso de banda em csv_out.h
// ----------------------------------------------------------------------------
static void csv_frames_task(void *arg)
{
    QueueHandle_t q = twai_subscribe(CSV_FRAME_QUEUE_DEPTH);
    if (!q) {
        ESP_LOGE(TAG, "twai_subscribe falhou - captura de frames crus abortada");
        vTaskDelete(NULL);
        return;
    }

    printf("$H,v%d,FRAMES,t_ms,can_id,dlc,bytes\n", CSV_FORMAT_VERSION);
    fflush(stdout);

    can_frame_ts_t f;
    char hex[24];
    uint32_t perdidos = 0, ultimo_aviso = 0;

    while (1) {
        if (xQueueReceive(q, &f, pdMS_TO_TICKS(200)) != pdTRUE) continue;

        int dlc = f.msg.data_length_code;
        if (dlc > 8) dlc = 8;
        int pos = 0;
        for (int i = 0; i < dlc; i++) {
            pos += snprintf(&hex[pos], sizeof(hex) - pos, "%02X", f.msg.data[i]);
        }
        hex[pos] = 0;

        link_printf("$F,%lu,%03lX,%d,%s\n",
               (unsigned long)(f.timestamp_us / 1000),
               (unsigned long)f.msg.identifier, dlc, hex);

        // A fila enchendo significa que a UART nao da conta do barramento.
        // Melhor avisar alto do que gravar um CSV com buracos invisiveis.
        UBaseType_t na_fila = uxQueueMessagesWaiting(q);
        if (na_fila > CSV_FRAME_QUEUE_DEPTH * 3 / 4) {
            perdidos++;
            uint32_t agora = csv_now_ms();
            if (agora - ultimo_aviso > 2000) {
                ESP_LOGW(TAG, "fila de frames em %u/%d - a UART nao esta dando conta. "
                              "Suba o baud ou desligue ENABLE_CSV_FRAMES (%lu avisos)",
                         (unsigned)na_fila, CSV_FRAME_QUEUE_DEPTH,
                         (unsigned long)perdidos);
                ultimo_aviso = agora;
            }
        }
    }
}

void csv_out_frames_start(void)
{
    xTaskCreate(csv_frames_task, "csv_frames", 4096, NULL, 5, NULL);
}
