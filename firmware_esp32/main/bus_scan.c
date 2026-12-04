#include "bus_scan.h"
#include "twai_handler.h"
#include <string.h>
#include <stdio.h>
#include <stdbool.h>
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

static const char *TAG = "BUSSCAN";

// ============================================================================
//  CONFIGURACAO
// ============================================================================
//  0 = detecta a velocidade sozinho. Ou fixe 500, 250, 125, 100...
#define BUSSCAN_KBPS        0

//  Taxas testadas na deteccao, em ordem de probabilidade nesta moto.
static const int g_taxas[] = { 500, 125, 250, 100, 1000, 50 };
#define N_TAXAS  (sizeof(g_taxas) / sizeof(g_taxas[0]))

#define DETECT_MS         1200   // escuta por taxa durante a deteccao
#define DETECT_MIN_FRAMES    5   // minimo para considerar que ha trafego

//  SO OS IDs. Com 1, o censo nao imprime a tabela de bytes nem as linhas
//  $B - anuncia cada ID novo no instante em que ele aparece e, no fim, lista
//  os IDs encontrados. E o que se quer quando a pergunta e "QUEM esta
//  falando neste barramento", e nao "o que cada um carrega".
//  Tambem e o unico modo utilizavel quando um no esta retransmitindo sem
//  ACK: a tabela completa de um barramento a 3700 quadros/s nao ajuda em
//  nada, e a lista de IDs responde a pergunta em uma linha.
//  Com 0, volta o censo completo (tabela + $B para o capture_log.py).
#define BUSSCAN_SO_IDS       1

#define CENSO_SEG           30   // duracao do censo, em segundos
#define MAX_IDS            128   // IDs distintos rastreados
#define FILA               512   // fila de RX (barramento pode ser rapido)

// ============================================================================

typedef struct {
    uint32_t id;
    uint32_t n;                // frames vistos
    uint8_t  dlc;
    uint32_t t_ultimo_ms;
    uint32_t dt_min, dt_max;
    uint64_t dt_soma;
    uint32_t n_dt;
    uint8_t  primeiro[8];      // payload do 1o frame, referencia
    uint8_t  mudou[8];         // 1 = este byte ja mudou em relacao ao 1o
    uint8_t  vmin[8], vmax[8];
} id_stat_t;

static id_stat_t g_ids[MAX_IDS];
static int       g_n_ids = 0;
static uint32_t  g_perdidos = 0;

static id_stat_t *acha_ou_cria(uint32_t id)
{
    for (int i = 0; i < g_n_ids; i++) if (g_ids[i].id == id) return &g_ids[i];
    if (g_n_ids >= MAX_IDS) { g_perdidos++; return NULL; }
    id_stat_t *e = &g_ids[g_n_ids++];
    memset(e, 0, sizeof(*e));
    e->id = id;
    e->dt_min = 0xFFFFFFFF;
    return e;
}

static void conta(id_stat_t *e, const twai_message_t *m, uint32_t agora)
{
    int dlc = m->data_length_code; if (dlc > 8) dlc = 8;

    if (e->n == 0) {
        e->dlc = (uint8_t)dlc;
        memcpy(e->primeiro, m->data, dlc);
        memcpy(e->vmin,     m->data, dlc);
        memcpy(e->vmax,     m->data, dlc);
    } else {
        uint32_t dt = agora - e->t_ultimo_ms;
        if (dt < e->dt_min) e->dt_min = dt;
        if (dt > e->dt_max) e->dt_max = dt;
        e->dt_soma += dt;
        e->n_dt++;
        for (int i = 0; i < dlc; i++) {
            uint8_t v = m->data[i];
            if (v != e->primeiro[i]) e->mudou[i] = 1;
            if (v < e->vmin[i]) e->vmin[i] = v;
            if (v > e->vmax[i]) e->vmax[i] = v;
        }
    }
    e->n++;
    e->t_ultimo_ms = agora;
}

// ----------------------------------------------------------------------------
//  Deteccao de velocidade: instala cada taxa candidata em LISTEN_ONLY e
//  conta frames. A taxa certa e a unica que devolve trafego - nas outras o
//  controlador nao consegue nem sincronizar com os bits do barramento.
// ----------------------------------------------------------------------------
static int detecta_taxa(QueueHandle_t q)
{
    ESP_LOGW(TAG, "Detectando a velocidade do barramento...");
    int melhor = 0, melhor_n = 0;
    can_frame_ts_t f;

    for (size_t i = 0; i < N_TAXAS; i++) {
        twai_handler_set_baud(g_taxas[i]);
        vTaskDelay(pdMS_TO_TICKS(120));           // assenta
        while (xQueueReceive(q, &f, 0) == pdTRUE) { }   // drena

        int n = 0;
        int64_t fim = esp_timer_get_time() + (int64_t)DETECT_MS * 1000;
        while (esp_timer_get_time() < fim) {
            if (xQueueReceive(q, &f, pdMS_TO_TICKS(20)) == pdTRUE) n++;
        }
        ESP_LOGI(TAG, "   %4d kbps -> %d frames em %d ms", g_taxas[i], n, DETECT_MS);
        if (n > melhor_n) { melhor_n = n; melhor = g_taxas[i]; }
    }

    if (melhor_n < DETECT_MIN_FRAMES) return 0;
    ESP_LOGW(TAG, "==> %d kbps (%d frames na deteccao)", melhor, melhor_n);
    twai_handler_set_baud(melhor);
    return melhor;
}

// ----------------------------------------------------------------------------
static void bus_scan_task(void *arg)
{
    (void)arg;
    vTaskDelay(pdMS_TO_TICKS(1500));

    QueueHandle_t q = twai_subscribe(FILA);
    if (!q) { ESP_LOGE(TAG, "twai_subscribe falhou"); vTaskDelete(NULL); return; }

    ESP_LOGW(TAG, "============================================================");
    ESP_LOGW(TAG, "  CENSO DE BARRAMENTO CAN  (passivo, LISTEN_ONLY)");
    ESP_LOGW(TAG, "============================================================");

#if BUSSCAN_KBPS
    twai_handler_set_baud(BUSSCAN_KBPS);
    int kbps = BUSSCAN_KBPS;
    ESP_LOGW(TAG, "Velocidade fixada em %d kbps", kbps);
#else
    // Insiste ate achar trafego, em vez de desistir na primeira varredura.
    // Motivo pratico: a deteccao leva ~8 s e quem esta na garagem costuma
    // ligar a ignicao DEPOIS de disparar a captura - a versao que abortava
    // gastava a rodada a toa e o log terminava com 4 KB.
    int kbps = 0;
    for (int tentativa = 1; !kbps; tentativa++) {
        kbps = detecta_taxa(q);
        if (kbps) break;
        ESP_LOGE(TAG, "Nenhuma taxa deu trafego (tentativa %d). Verifique:", tentativa);
        ESP_LOGE(TAG, "  - IGNICAO LIGADA (a mais comum: o barramento dorme)");
        ESP_LOGE(TAG, "  - CAN_H e CAN_L nao invertidos");
        ESP_LOGE(TAG, "  - GND do transceiver comum com o do veiculo");
        ESP_LOGE(TAG, "  - terminacao: 60 ohm entre CAN_H e CAN_L = ok;");
        ESP_LOGE(TAG, "    120 = falta um terminador; aberto = fio partido");
        ESP_LOGW(TAG, "Vou tentar de novo em 3 s. Pode ligar a chave agora.");
        vTaskDelay(pdMS_TO_TICKS(3000));
    }
#endif

    can_frame_ts_t f;
    while (xQueueReceive(q, &f, 0) == pdTRUE) { }

    ESP_LOGW(TAG, "Escutando por %d s...", CENSO_SEG);
    int64_t t0 = esp_timer_get_time();
    int64_t fim = t0 + (int64_t)CENSO_SEG * 1000000;
    uint32_t total = 0;
    int prox_aviso = 5;

    while (esp_timer_get_time() < fim) {
        if (xQueueReceive(q, &f, pdMS_TO_TICKS(50)) != pdTRUE) continue;
        uint32_t agora = (uint32_t)(f.timestamp_us / 1000);
        int n_antes = g_n_ids;
        id_stat_t *e = acha_ou_cria(f.msg.identifier);
        if (e) conta(e, &f.msg, agora);
        total++;
#if BUSSCAN_SO_IDS
        // Anuncia no instante em que o ID aparece pela primeira vez. Num
        // barramento saudavel isso sai em rajada nos primeiros segundos e
        // depois silencia; se so um ID aparecer, da para saber na hora, sem
        // esperar os 30 s.
        if (g_n_ids > n_antes) {
            ESP_LOGW(TAG, "   ID novo: 0x%03lX  (t=%.1fs)",
                     (unsigned long)f.msg.identifier,
                     (float)(esp_timer_get_time() - t0) / 1000000.0f);
        }
#else
        (void)n_antes;
#endif

        int s = (int)((esp_timer_get_time() - t0) / 1000000);
        if (s >= prox_aviso) {
            ESP_LOGI(TAG, "   %2d s | %u frames | %d IDs distintos",
                     s, (unsigned)total, g_n_ids);
            prox_aviso += 5;
        }
    }

    float dur = (float)(esp_timer_get_time() - t0) / 1000000.0f;

    ESP_LOGW(TAG, "============================================================");
    ESP_LOGW(TAG, "  RESULTADO - %d kbps, %.1f s", kbps, dur);
    ESP_LOGW(TAG, "  %u frames, %.0f frames/s, %d IDs distintos",
             (unsigned)total, total / dur, g_n_ids);
    if (g_perdidos) ESP_LOGE(TAG, "  !! %u frames de IDs alem de %d - aumente MAX_IDS",
                             (unsigned)g_perdidos, MAX_IDS);

    // Carga do barramento: ~110 bits por frame padrao (com stuffing e IFS)
    float carga = (total / dur) * 110.0f / (kbps * 1000.0f) * 100.0f;
    ESP_LOGW(TAG, "  carga estimada do barramento: %.1f%%", carga);

#if BUSSCAN_SO_IDS
    // ---- saida enxuta: so os IDs ----
    ESP_LOGW(TAG, "  ----------------------------------------------------------");
    ESP_LOGW(TAG, "  IDs ENCONTRADOS: %d", g_n_ids);
    {
        char linha[96]; int p = 0; linha[0] = 0;
        for (int i = 0; i < g_n_ids; i++) {
            p += snprintf(&linha[p], sizeof(linha) - p, "0x%03lX ",
                          (unsigned long)g_ids[i].id);
            if ((i % 8) == 7 || i == g_n_ids - 1) {
                ESP_LOGW(TAG, "    %s", linha);
                p = 0; linha[0] = 0;
            }
        }
    }
    // Uma linha por ID, parseavel. Formato proprio ($I) para nao se
    // confundir com o censo completo ($B) no capture_log.py.
    printf("$I;HEADER;id;n;hz\n");
    for (int i = 0; i < g_n_ids; i++) {
        printf("$I;%03lX;%lu;%.2f\n",
               (unsigned long)g_ids[i].id,
               (unsigned long)g_ids[i].n,
               g_ids[i].n / dur);
    }
    fflush(stdout);
#else
    ESP_LOGW(TAG, "  ----------------------------------------------------------");
    ESP_LOGW(TAG, "  %-6s %6s %7s %6s %5s  %-8s %s",
             "ID", "n", "Hz", "T_med", "DLC", "bytes", "que mudam");
    for (int i = 0; i < g_n_ids; i++) {
        id_stat_t *e = &g_ids[i];
        float hz = e->n / dur;
        uint32_t med = e->n_dt ? (uint32_t)(e->dt_soma / e->n_dt) : 0;
        char mask[10]; int p = 0;
        for (int b = 0; b < e->dlc; b++) mask[p++] = e->mudou[b] ? 'X' : '.';
        mask[p] = 0;
        ESP_LOGW(TAG, "  0x%03lX %6lu %7.1f %5lums %5d  %-8s",
                 (unsigned long)e->id, (unsigned long)e->n, hz,
                 (unsigned long)med, e->dlc, mask);
    }

    // Linhas parseaveis para analise no PC.
    //   $B;id;n;hz;dt_min;dt_med;dt_max;dlc;mascara;vmin...;vmax...
    ESP_LOGW(TAG, "  ----------------------------------------------------------");
    ESP_LOGW(TAG, "  (linhas $B abaixo: censo em formato parseavel)");
    printf("$B;HEADER;id;n;hz;dt_min;dt_med;dt_max;dlc;mudam;vmin;vmax\n");
    for (int i = 0; i < g_n_ids; i++) {
        id_stat_t *e = &g_ids[i];
        uint32_t med = e->n_dt ? (uint32_t)(e->dt_soma / e->n_dt) : 0;
        printf("$B;%03lX;%lu;%.2f;%lu;%lu;%lu;%d;",
               (unsigned long)e->id, (unsigned long)e->n, e->n / dur,
               (unsigned long)(e->dt_min == 0xFFFFFFFF ? 0 : e->dt_min),
               (unsigned long)med, (unsigned long)e->dt_max, e->dlc);
        for (int b = 0; b < e->dlc; b++) putchar(e->mudou[b] ? 'X' : '.');
        putchar(';');
        for (int b = 0; b < e->dlc; b++) printf("%02X", e->vmin[b]);
        putchar(';');
        for (int b = 0; b < e->dlc; b++) printf("%02X", e->vmax[b]);
        putchar('\n');
    }
    fflush(stdout);

#endif
    ESP_LOGW(TAG, "============================================================");
#if BUSSCAN_SO_IDS
    ESP_LOGW(TAG, "  Modo SO IDs. Para ver quais bytes variam em cada um,");
    ESP_LOGW(TAG, "  ponha BUSSCAN_SO_IDS 0 no topo de bus_scan.c.");
    if (g_n_ids == 1) {
        ESP_LOGE(TAG, "  ATENCAO: UM unico ID. Se a taxa estiver muito acima");
        ESP_LOGE(TAG, "  de 100 Hz, isso e retransmissao por falta de ACK: ha");
        ESP_LOGE(TAG, "  um no falando sozinho, sem ninguem para reconhecer.");
        ESP_LOGE(TAG, "  Confira se o RESTO da rede esta conectado.");
    }
#else
    ESP_LOGW(TAG, "  Coluna 'que mudam': X = byte variou, . = constante.");
    ESP_LOGW(TAG, "  Os X sao os candidatos a sinal vivo. Os pontos sao");
    ESP_LOGW(TAG, "  contador fixo, checksum estatico ou padding.");
    ESP_LOGW(TAG, "  Proximo passo: escolher os IDs com X e despejar so eles.");
#endif

    vTaskDelete(NULL);
}

void bus_scan_start(void)
{
    xTaskCreate(bus_scan_task, "bus_scan", 8192, NULL, 6, NULL);
}
