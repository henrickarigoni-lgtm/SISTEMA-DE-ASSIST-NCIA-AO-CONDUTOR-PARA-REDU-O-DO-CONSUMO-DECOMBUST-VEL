#include "did_probe.h"
#include "uds_client.h"
#include "isotp.h"
#include "twai_handler.h"
#include <inttypes.h>
#include <string.h>
#include <stdio.h>
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

static const char *TAG = "PROBE";

// ============================================================================
//  DIDs de telemetria - G310 GS, ME17.2.4 (BMS-ME)
//
//  Lista alinhada com (a) o RE do APK do MotoScan e (b) o que o OBDLink LX
//  efetivamente pede no barramento, capturado com o ESP em sniffer passivo
//  em paralelo.
//
//  --- Por que a lista anterior foi descartada -------------------------------
//  A lista antiga (0x1000, 0x1001, 0x3350, 0x37FE, 0x3F06, 0x3F19, 0x4AB4)
//  foi montada em cima de um erro de leitura. O read_one() imprimia o -1
//  interno do uds_read_did() como se fosse "NRC 0x01". NRC 0x01 NAO EXISTE:
//  a ISO 14229 reserva 0x01-0x0F. Aquilo era timeout puro - a ECU nunca
//  respondeu nada. Nao reintroduza esses DIDs sem antes ver a resposta no fio.
//
//  --- Referencia on-the-wire (OBDLink LX) -----------------------------------
//    0x6F1 DLC=5  12 03 22 64 00           <- request, SEM padding
//    0x612 DLC=8  F1 10 17 62 64 00 02 91  <- FF, 0x17 = 23 B
//    0x6F1 DLC=4  12 30 00 08              <- FC, BS=0, STmin=8ms
//    0x612 DLC=8  F1 21 09 64 03 FC 08 A9  <- CFs
//    0x612 DLC=8  F1 22 FC 7C 13 86 02 F8
//    0x612 DLC=8  F1 23 05 C8 00 28 00 00
//
//  Poll continuo a ~130 ms, na sessao DEFAULT, SEM session control previo.
//  Nenhum 0x10 03 aparece na captura inteira.
// ============================================================================

typedef struct {
    uint16_t    did;
    const char *name;
} did_entry_t;

// DIDs estaticos (lidos 1x no boot). Todos confirmados respondendo.
static const did_entry_t did_static[] = {
    { 0xF190, "VIN"                       },
    { 0xF18C, "ECU SerialNumber"          },
    { 0xF18B, "ECU ManufacturingDate"     },
    { 0xF186, "ActiveDiagnosticSession"   },
    { 0xF150, "MotoScan SGBD selector"    },
    { 0xF100, "Vehicle speed (legacy)"    },
    { 0xF101, "SWE blocks list"           },
    { 0xF103, "SWE variant"               },
};

// DIDs periodicos. Escala do MotoScan: valor = bruto * Factor1 / Factor2 + Offset
static const did_entry_t did_periodic[] = {
    { 0x6400, "Bloco de temperaturas (23 B)" },
    { 0x6403, "RPM (fator 1/4)"              },
    { 0x6404, "Tensao de bateria"            },
    { 0x6412, "Angulo de inclinacao"         },
};

#define N_STATIC    (sizeof(did_static)   / sizeof(did_static[0]))
#define N_PERIODIC  (sizeof(did_periodic) / sizeof(did_periodic[0]))

// ---- Cadencia --------------------------------------------------------------
// 30 ms entre DIDs, sem pausa extra no fim do ciclo => ~120 ms/ciclo,
// ou ~8 Hz por DID. Perto do que o OBDLink faz e utilizavel pro MPC.
#define DID_GAP_MS             30

// ---- Verbosidade -----------------------------------------------------------
// Logar hex de todo DID a 8 Hz satura a UART a 115200 e derruba o IDLE task
// (foi exatamente isso que disparou o task_wdt no can_logger). Entao: hex
// completo so nos primeiros ciclos, depois so o resumo periodico.
#define VERBOSE_CYCLES         5
#define STATS_EVERY_N_CYCLES   100

// ----------------------------------------------------------------------------
//  Util
// ----------------------------------------------------------------------------

static void hex_log(const char *prefix, const uint8_t *data, int len)
{
    char hex[200] = {0};
    int pos = 0;
    for (int i = 0; i < len && pos < (int)sizeof(hex) - 4; i++)
        pos += snprintf(&hex[pos], sizeof(hex) - pos, "%02X ", data[i]);
    ESP_LOGI(TAG, "%s[%d B] %s", prefix, len, hex);
}

static void ascii_log(const char *prefix, const uint8_t *data, int len)
{
    char buf[80] = {0};
    int n = (len < (int)sizeof(buf) - 1) ? len : (int)sizeof(buf) - 1;
    int ok = 1;
    for (int i = 0; i < n; i++) {
        uint8_t b = data[i];
        if (b >= 0x20 && b < 0x7F) buf[i] = (char)b;
        else { ok = 0; break; }
    }
    if (ok && n > 0) {
        buf[n] = 0;
        ESP_LOGI(TAG, "%s\"%s\"", prefix, buf);
    }
}

// Traduz o codigo de retorno em texto honesto.
// Convencao: -1..-15 = erro interno do stack; -0x10..-0xFF = NRC real da ECU.
static const char *err_str(int r, char *buf, size_t buflen)
{
    switch (r) {
        case ISOTP_ERR_TIMEOUT:  return "TIMEOUT (ECU nao respondeu)";
        case ISOTP_ERR_BAD_PCI:  return "PCI invalido";
        case ISOTP_ERR_BAD_ADDR: return "endereco invalido";
        case ISOTP_ERR_NO_FC:    return "sem FlowControl";
        case ISOTP_ERR_TX:       return "falha de TX";
        case ISOTP_ERR_PARAM:    return "parametro invalido";
        default: break;
    }
    if (r <= -0x10 && r >= -0xFF) {
        snprintf(buf, buflen, "NRC 0x%02X", (unsigned)(-r));
        return buf;
    }
    snprintf(buf, buflen, "erro interno %d", r);
    return buf;
}

// ----------------------------------------------------------------------------
//  Leitura de 1 DID com log + stats
// ----------------------------------------------------------------------------

static int read_one(isotp_link_t *link, uint16_t did, const char *name,
                    uint32_t *hits, uint32_t *misses, bool verbose)
{
    uint8_t buf[128];
    int r = uds_read_did(link, did, buf, sizeof(buf));

    if (r <= 0) {
        if (misses) (*misses)++;
        if (verbose) {
            char tmp[32];
            ESP_LOGW(TAG, "  DID 0x%04X (%s) => %s",
                     did, name ? name : "?", err_str(r, tmp, sizeof(tmp)));
        }
        return r;
    }

    if (hits) (*hits)++;
    if (verbose) {
        ESP_LOGI(TAG, "  DID 0x%04X (%s) => %d B", did, name ? name : "?", r);
        hex_log  ("        hex: ",   buf, r);
        ascii_log("        ascii: ", buf, r);
    }
    return r;
}

// ----------------------------------------------------------------------------
//  Task principal
// ----------------------------------------------------------------------------

static void probe_task(void *arg)
{
    vTaskDelay(pdMS_TO_TICKS(3000));

    isotp_link_t link;
    isotp_init_dme(&link);

    // Sem padding: DLC = comprimento real (5 no request, 4 no FC),
    // igual ao OBDLink. O campo .padding fica irrelevante com isso.
    link.use_padding = false;

    ESP_LOGI(TAG, "============================================================");
    ESP_LOGI(TAG, "  PROBE - DIDs 0x64xx (G310 GS, ME17.2.4)");
    ESP_LOGI(TAG, "  Sessao DEFAULT, sem padding, FC STmin=8ms");
    ESP_LOGI(TAG, "============================================================");

    // NOTA: nao ha open_session() aqui de proposito.
    // O OBDLink le 0x6400 sem abrir sessao estendida e sem tester present.
    // Se algum DID novo devolver NRC 0x7F (serviceNotSupportedInActiveSession)
    // ou 0x31 (requestOutOfRange), ai sim vale reintroduzir 0x10 03 - mas
    // CHECANDO o retorno, nao logando sucesso incondicionalmente como antes.

    // -------- DIDs estaticos (boot-time) --------
    ESP_LOGI(TAG, "");
    ESP_LOGI(TAG, ">>> DIDs estaticos (boot-time) <<<");
    uint32_t static_hits = 0, static_misses = 0;
    for (size_t i = 0; i < N_STATIC; i++) {
        read_one(&link, did_static[i].did, did_static[i].name,
                 &static_hits, &static_misses, true);
        vTaskDelay(pdMS_TO_TICKS(40));
    }
    ESP_LOGI(TAG, ">>> Estaticos: %lu OK / %lu fail (de %lu)",
             (unsigned long)static_hits, (unsigned long)static_misses,
             (unsigned long)N_STATIC);

    // -------- Loop periodico de telemetria --------
    ESP_LOGI(TAG, "");
    ESP_LOGI(TAG, ">>> Loop de telemetria - hex completo nos %d primeiros ciclos <<<",
             VERBOSE_CYCLES);
    ESP_LOGI(TAG, "");

    uint32_t per_did_hits  [N_PERIODIC] = {0};
    uint32_t per_did_misses[N_PERIODIC] = {0};
    uint32_t ciclo = 0;

    while (1) {
        bool verbose = (ciclo < VERBOSE_CYCLES);

        if (verbose) ESP_LOGI(TAG, "--- Ciclo %lu ---", (unsigned long)ciclo);

        for (size_t i = 0; i < N_PERIODIC; i++) {
            read_one(&link, did_periodic[i].did, did_periodic[i].name,
                     &per_did_hits[i], &per_did_misses[i], verbose);
            vTaskDelay(pdMS_TO_TICKS(DID_GAP_MS));
        }

        ciclo++;

        if (ciclo % STATS_EVERY_N_CYCLES == 0) {
            ESP_LOGI(TAG, "");
            ESP_LOGI(TAG, "=== Stats apos %lu ciclos ===", (unsigned long)ciclo);
            for (size_t i = 0; i < N_PERIODIC; i++) {
                uint32_t tot = per_did_hits[i] + per_did_misses[i];
                uint32_t pct = tot ? (per_did_hits[i] * 100) / tot : 0;
                ESP_LOGI(TAG, "  0x%04X %-30s %3lu%%  (%lu/%lu)",
                         did_periodic[i].did,
                         did_periodic[i].name,
                         (unsigned long)pct,
                         (unsigned long)per_did_hits[i],
                         (unsigned long)tot);
            }
            ESP_LOGI(TAG, "");
        }

        // Sem tester present: nao ha sessao estendida pra manter viva.
        // Sem delay extra aqui - o DID_GAP_MS ja define a cadencia.
    }
}

void did_probe_start(void)
{
    xTaskCreate(probe_task, "uds_probe", 6144, NULL, 6, NULL);
}