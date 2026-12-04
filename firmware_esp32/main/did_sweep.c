#include "did_sweep.h"
#include "uds_client.h"
#include "isotp.h"
#include <string.h>
#include <stdio.h>
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

static const char *TAG = "SWEEP";

// ============================================================================
//  CONFIGURACAO
// ============================================================================
//  MODO da varredura:
//    0 = DIDs   - varre identificadores dentro de UMA ECU (SWEEP_ALVO abaixo)
//    1 = ENDERECOS - varre 0x00..0xFF procurando MODULOS no barramento
//
//  O modo 1 responde "quantas ECUs existem aqui?". Conhecemos 3 - DME 0x12,
//  ABS 0x29, painel 0x60 - mas o espaco nunca foi varrido inteiro. O
//  discover.c so cobre 0x00-0x3F e teria PERDIDO o painel.
//
//  Cada endereco leva ate 500 ms quando ninguem responde (timeout), entao a
//  varredura completa e ~2 min. Quem existe responde em ~30 ms.
#define SWEEP_MODO        1

//  Alvo (so no modo 0): 0 = DME (0x12), 1 = ABS (0x29), 2 = KOMBI (0x60)
#define SWEEP_ALVO        0

//  DID usado para bater na porta de cada endereco no modo 1.
//  0xF186 = ActiveDiagnosticSession: padronizado pela ISO 14229, toda ECU
//  UDS responde. Positiva OU negativa serve - o que importa e ter resposta.
#define SWEEP_PORTA_DID   0xF186

//  Faixas a varrer. A ordem e a de baixo para cima dentro de cada faixa.
//  As faixas foram escolhidas a partir do que JA se sabe responder nesta moto:
//    0x60xx-0x64xx  faixa de dados vivos da DME (0x62xx espelha 0x64xx)
//    0xD0xx-0xE2xx  faixa dos modulos de carroceria/ABS/painel
//    0xF1xx         identificacao padronizada (VIN, serial, versao) - ISO
//  Comece estreito. Para varrer TUDO, use uma unica faixa 0x0000-0xFFFF:
//  a 15 ms por DID sao ~16 minutos.
static const struct { uint16_t ini, fim; const char *nome; } g_faixas[] = {
    // Faixas DIRIGIDAS: todo byte alto onde o MotoScan tem algum DID, mais
    // um de margem para cada lado. 6144 DIDs, ~1 minuto.
    //
    // Por que nao varrer os 65536: no painel, os 26 achados cairam TODOS em
    // faixas ja suspeitas (D1, E0, E1, F1). As outras 60 mil tentativas nao
    // acharam nada. O espaco completo esta comentado no fim - vale rodar uma
    // vez, sem pressa, so para fechar a questao.
    { 0x3F00, 0x41FF, "3F-41  (status ECU)"            },
    { 0x6100, 0x67FF, "61-67  (dados vivos - o grosso)"},
    { 0xD000, 0xD2FF, "D0-D2"                          },
    { 0xDB00, 0xDDFF, "DB-DD"                          },
    { 0xDF00, 0xE3FF, "DF-E3  (carroceria/ABS/painel)" },
    { 0xF000, 0xF2FF, "F0-F2  (identificacao ISO)"     },

    // Espaco completo (~10 min). Descomente e comente as de cima.
    // { 0x0000, 0xFFFF, "espaco completo" },
};
#define N_FAIXAS (sizeof(g_faixas) / sizeof(g_faixas[0]))

#define PAUSA_MS           2     // respiro entre DIDs
#define MAX_TIMEOUTS_SEG  20     // timeouts seguidos = ECU dormiu, aborta
#define MAX_ACHADOS      512    // a DME pode ter centenas; 142 so na tabela
                                // do MotoScan. 64 estouraria facil.
#define GUARDA_BYTES        8   // primeiros bytes de cada achado, p/ analise
#define BUF_SZ           256

// ============================================================================

typedef struct {
    uint16_t did;
    uint8_t  bytes;
    uint8_t  nrc;                    // 0 = resposta positiva
    uint8_t  amostra[GUARDA_BYTES];  // primeiros bytes, para cruzar depois
    uint8_t  n_amostra;
} achado_t;

static achado_t g_achados[MAX_ACHADOS];
static int      g_n_achados = 0;

static void guarda(uint16_t did, uint8_t bytes, uint8_t nrc,
                   const uint8_t *payload, int n)
{
    if (g_n_achados >= MAX_ACHADOS) return;
    achado_t *a = &g_achados[g_n_achados++];
    a->did   = did;
    a->bytes = bytes;
    a->nrc   = nrc;
    a->n_amostra = 0;
    if (payload && n > 0) {
        int k = n < GUARDA_BYTES ? n : GUARDA_BYTES;
        memcpy(a->amostra, payload, k);
        a->n_amostra = (uint8_t)k;
    }
}

static void hex_curto(const uint8_t *b, int n, char *out, size_t cap)
{
    int p = 0;
    for (int i = 0; i < n && p < (int)cap - 4; i++)
        p += snprintf(&out[p], cap - p, "%02X ", b[i]);
    out[p] = 0;
}

// ----------------------------------------------------------------------------
//  MODO 1 - quem esta no barramento?
//
//  Bate em cada endereco de 0x00 a 0xFF com um 0x22 F186. Qualquer resposta,
//  positiva ou negativa, significa que tem um modulo vivo ali: uma ECU que
//  nao existe simplesmente nao responde nada e estoura o timeout.
// ----------------------------------------------------------------------------
static void sweep_enderecos(void)
{
    ESP_LOGW(TAG, "============================================================");
    ESP_LOGW(TAG, "  VARREDURA DE ENDERECOS - 0x00 a 0xFF (BMW extended 11-bit)");
    ESP_LOGW(TAG, "  request 0x6F1, resposta esperada em 0x600 + endereco");
    ESP_LOGW(TAG, "  batendo com 22 %04X (ActiveDiagnosticSession)", SWEEP_PORTA_DID);
    ESP_LOGW(TAG, "  ~500 ms por endereco vazio => uns 2 minutos no total");
    ESP_LOGW(TAG, "============================================================");

    uint8_t buf[BUF_SZ];
    int64_t t0 = esp_timer_get_time();
    int vivos = 0;

    for (uint32_t tgt = 0x00; tgt <= 0xFF; tgt++) {
        isotp_link_t link;
        isotp_init_target(&link, (uint8_t)tgt);
        link.use_padding = false;

        int64_t ta = esp_timer_get_time();
        int r = uds_read_did(&link, SWEEP_PORTA_DID, buf, sizeof(buf));
        int ms = (int)((esp_timer_get_time() - ta) / 1000);

        if (r >= 0) {
            char hex[64];
            hex_curto(buf, r > 16 ? 16 : r, hex, sizeof(hex));
            ESP_LOGW(TAG, "  >>> MODULO em 0x%02X (resp 0x%03X) : %d B : %s  [%d ms]",
                     (unsigned)tgt, (unsigned)(0x600 + tgt), r, hex, ms);
            vivos++;
        } else if (r != -1) {
            ESP_LOGW(TAG, "  >>> MODULO em 0x%02X (resp 0x%03X) : NRC 0x%02X  [%d ms]"
                          "  <- vivo, so nao tem esse DID",
                     (unsigned)tgt, (unsigned)(0x600 + tgt), (unsigned)(-r), ms);
            vivos++;
        }
        if ((tgt & 0x1F) == 0x1F) {
            ESP_LOGI(TAG, "  [0x%02X/0xFF] %d s  vivos=%d", (unsigned)tgt,
                     (int)((esp_timer_get_time() - t0) / 1000000), vivos);
        }
    }

    ESP_LOGW(TAG, "============================================================");
    ESP_LOGW(TAG, "  FIM - %d modulo(s) no barramento, em %d s",
             vivos, (int)((esp_timer_get_time() - t0) / 1000000));
    ESP_LOGW(TAG, "  Conhecidos: 0x12 DME, 0x29 ABS, 0x60 painel.");
    ESP_LOGW(TAG, "  Qualquer outro acima e modulo novo - vale varrer os DIDs dele.");
    ESP_LOGW(TAG, "============================================================");
}

static void sweep_task(void *arg)
{
    (void)arg;
    vTaskDelay(pdMS_TO_TICKS(3000));

#if SWEEP_MODO == 1
    sweep_enderecos();
    vTaskDelete(NULL);
    return;
#endif

    isotp_link_t link;
    const char *nome_alvo;
#if   SWEEP_ALVO == 1
    isotp_init_abs(&link);   nome_alvo = "ABS (0x29 -> 0x629)";
#elif SWEEP_ALVO == 2
    isotp_init_kombi(&link); nome_alvo = "KOMBI (0x60 -> 0x660)";
#else
    isotp_init_dme(&link);   nome_alvo = "DME (0x12 -> 0x612)";
#endif
    link.use_padding = false;

    uint32_t total = 0;
    for (size_t f = 0; f < N_FAIXAS; f++)
        total += (uint32_t)(g_faixas[f].fim - g_faixas[f].ini + 1);

    ESP_LOGW(TAG, "============================================================");
    ESP_LOGW(TAG, "  VARREDURA DE DIDs - alvo %s", nome_alvo);
    ESP_LOGW(TAG, "  %u identificadores em %d faixa(s)", (unsigned)total, (int)N_FAIXAS);
    ESP_LOGW(TAG, "  So leitura (0x22). Nada e escrito na ECU.");
    ESP_LOGW(TAG, "============================================================");

    uint8_t buf[BUF_SZ];
    char    hex[64];
    int64_t t_ini = esp_timer_get_time();
    uint32_t testados = 0, positivos = 0, nrc31 = 0, outros = 0, timeouts = 0;
    int seg_timeout = 0;
    bool abortou = false;

    for (size_t f = 0; f < N_FAIXAS && !abortou; f++) {
        ESP_LOGW(TAG, "-- faixa 0x%04X-0x%04X  %s",
                 g_faixas[f].ini, g_faixas[f].fim, g_faixas[f].nome);

        for (uint32_t d = g_faixas[f].ini; d <= g_faixas[f].fim; d++) {
            uint16_t did = (uint16_t)d;
            int r = uds_read_did(&link, did, buf, sizeof(buf));
            testados++;

            if (r >= 0) {          // r == 0 e resposta POSITIVA sem bytes de
                                   // dado (so o eco do DID). Antes caia no
                                   // else e era logado como "NRC 0x00", que
                                   // nem existe na ISO 14229.
                positivos++;
                seg_timeout = 0;
                hex_curto(buf, r > 16 ? 16 : r, hex, sizeof(hex));
                ESP_LOGW(TAG, "  >>> ACHOU 0x%04X : %d bytes : %s%s",
                         did, r, hex, r > 16 ? "..." : "");
                guarda(did, (uint8_t)(r > 255 ? 255 : r), 0, buf, r);
            } else if (r == -0x31) {
                nrc31++;                       // nao existe - o caso comum
                seg_timeout = 0;
            } else if (r == -1) {
                timeouts++;
                if (++seg_timeout >= MAX_TIMEOUTS_SEG) {
                    ESP_LOGE(TAG, "  %d timeouts seguidos em 0x%04X - a ECU parou "
                                  "de responder. Abortando.", seg_timeout, did);
                    abortou = true;
                    break;
                }
            } else {
                outros++;
                seg_timeout = 0;
                uint8_t nrc = (uint8_t)(-r);
                const char *txt = (nrc == 0x33) ? " (securityAccessDenied - EXISTE!)"
                                : (nrc == 0x7F) ? " (nao nesta sessao - EXISTE!)"
                                : (nrc == 0x22) ? " (conditionsNotCorrect)"
                                                : "";
                ESP_LOGW(TAG, "  ... 0x%04X NRC 0x%02X%s", did, nrc, txt);
                guarda(did, 0, nrc, NULL, 0);
            }

            if ((testados & 0xFF) == 0) {
                int s = (int)((esp_timer_get_time() - t_ini) / 1000000);
                ESP_LOGI(TAG, "  [%u/%u] %02d:%02d  achados=%d",
                         (unsigned)testados, (unsigned)total, s / 60, s % 60,
                         g_n_achados);
            }
            if (PAUSA_MS) vTaskDelay(pdMS_TO_TICKS(PAUSA_MS));
        }
    }

    int seg = (int)((esp_timer_get_time() - t_ini) / 1000000);
    ESP_LOGW(TAG, "============================================================");
    ESP_LOGW(TAG, "  FIM - %s em %02d:%02d", abortou ? "ABORTADO" : "completo",
             seg / 60, seg % 60);
    ESP_LOGW(TAG, "  testados %u | positivos %u | inexistentes %u | outros NRC %u | timeouts %u",
             (unsigned)testados, (unsigned)positivos, (unsigned)nrc31,
             (unsigned)outros, (unsigned)timeouts);
    if (testados) {
        ESP_LOGW(TAG, "  media %d ms por DID", (seg * 1000) / (int)testados);
    }
    ESP_LOGW(TAG, "  ---- DIDs encontrados em %s ----", nome_alvo);
    if (g_n_achados == 0) {
        ESP_LOGW(TAG, "  nenhum");
    }
    // Formato parseavel: uma linha por achado, comecando com $D. O
    // capture_log.py grava tudo isto no _console.txt, entao da para cruzar
    // depois com a tabela do MotoScan sem transcrever nada na mao.
    //    $D;<did>;<bytes>;<nrc>;<primeiros bytes em hex>
    ESP_LOGW(TAG, "  (linhas $D abaixo: did;bytes;nrc;amostra)");
    for (int i = 0; i < g_n_achados; i++) {
        const achado_t *a = &g_achados[i];
        char am[3 * GUARDA_BYTES + 1];
        hex_curto(a->amostra, a->n_amostra, am, sizeof(am));
        printf("$D;%04X;%u;%02X;%s\n", a->did, a->bytes, a->nrc, am);
    }
    fflush(stdout);
    if (g_n_achados >= MAX_ACHADOS) {
        ESP_LOGE(TAG, "  (lista cheia em %d - aumente MAX_ACHADOS)", MAX_ACHADOS);
    }
    ESP_LOGW(TAG, "============================================================");

    vTaskDelete(NULL);
}

void did_sweep_start(void)
{
    xTaskCreate(sweep_task, "did_sweep", 6144, NULL, 6, NULL);
}
