#include "twai_handler.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "esp_rom_gpio.h"
#include "soc/gpio_sig_map.h"
#include "driver/gpio.h"
#include "freertos/task.h"
#include "freertos/semphr.h"

// ADICIONE ESTA LINHA:
//#define TWAI_MAX_SUBSCRIBERS 5

static const char *TAG = "TWAI";

static bool s_normal_mode    = false;
static bool s_driver_running = false;
static uint8_t s_current_bus = CAN_BARRAMENTO;
static bool s_interleaved_capture = false;
static uint32_t s_high_window_ms = 18;

static const int s_bus_tx_gpio[2] = { 25, 22 };
static const int s_bus_rx_gpio[2] = { 27, 23 };

static bool twai_select_bus(uint8_t bus)
{
    if (bus > TWAI_BUS_HIGH || !s_driver_running) return false;
    if (bus == s_current_bus) return true;

    // Mesmo controlador TWAI: troca somente as rotas na matriz GPIO.
    esp_rom_gpio_connect_in_signal(s_bus_rx_gpio[bus], TWAI_RX_IDX, false);
    esp_rom_gpio_connect_out_signal(s_bus_tx_gpio[bus], TWAI_TX_IDX, false, false);
    gpio_set_direction(s_bus_tx_gpio[s_current_bus], GPIO_MODE_OUTPUT);
    gpio_set_level(s_bus_tx_gpio[s_current_bus], 1); // TX antigo em estado recessivo
    s_current_bus = bus;
    return true;
}

void twai_handler_enable_interleaved_capture(bool enabled, uint32_t high_window_ms)
{
    s_interleaved_capture = enabled;
    s_high_window_ms = high_window_ms ? high_window_ms : 18;
    if (enabled && !twai_select_bus(TWAI_BUS_OBD)) {
        ESP_LOGE(TAG, "captura intercalada: nao foi possivel selecionar OBD");
        s_interleaved_capture = false;
        return;
    }
    ESP_LOGW(TAG, "captura intercalada %s; janela CAN high=%lu ms",
             enabled ? "LIGADA" : "desligada", (unsigned long)s_high_window_ms);
}

uint32_t twai_handler_capture_high_window(void)
{
    if (!s_interleaved_capture) return 0;
    int64_t t0 = esp_timer_get_time();
    if (s_current_bus != TWAI_BUS_OBD || !twai_select_bus(TWAI_BUS_HIGH)) {
        ESP_LOGE(TAG, "captura intercalada: troca para CAN high falhou");
        return 0;
    }
    vTaskDelay(pdMS_TO_TICKS(s_high_window_ms));
    if (!twai_select_bus(TWAI_BUS_OBD)) {
        ESP_LOGE(TAG, "captura intercalada: retorno ao OBD falhou");
    }
    int64_t elapsed = esp_timer_get_time() - t0;
    return elapsed > UINT32_MAX ? UINT32_MAX : (uint32_t)elapsed;
}

// --- Estacionamento da task de RX -------------------------------------------
// Reinstalar o driver (troca de baud ou de modo) enquanto a twai_rx_task esta
// BLOQUEADA dentro de twai_receive() causa LoadProhibited: o uninstall libera
// as estruturas internas debaixo dela, e ela acorda referenciando memoria
// morta. Foi exatamente o que aconteceu na deteccao automatica de velocidade,
// que reinstala o driver seis vezes seguidas.
//
// Solucao: pedir para a task estacionar, esperar ela confirmar que saiu do
// twai_receive(), e so entao mexer no driver.
static volatile bool s_rx_pause_req = false;
static volatile bool s_rx_parked    = false;


// === Fan-out: lista de filas dos assinantes ===
static QueueHandle_t    s_subs[TWAI_MAX_SUBSCRIBERS] = {0};
static size_t           s_sub_count = 0;

// --- filtro de IDs em software (ver twai_handler.h) ------------------------
#define TWAI_FILTRO_MAX  32
static uint32_t          s_filtro[TWAI_FILTRO_MAX];
static volatile size_t   s_filtro_n = 0;      // 0 = repassa tudo
static volatile uint32_t s_drop_count = 0;
static volatile uint32_t s_filtered_count = 0;

void twai_handler_set_filter(const uint32_t *ids, size_t n)
{
    if (!ids || n == 0) { s_filtro_n = 0; ESP_LOGW(TAG, "filtro DESLIGADO"); return; }
    if (n > TWAI_FILTRO_MAX) n = TWAI_FILTRO_MAX;
    for (size_t i = 0; i < n; i++) s_filtro[i] = ids[i];
    s_filtro_n = n;                            // publica so depois de copiar
    ESP_LOGW(TAG, "filtro LIGADO: %u IDs", (unsigned)n);
}

uint32_t twai_get_drop_count(void)     { return s_drop_count; }
uint32_t twai_get_filtered_count(void) { return s_filtered_count; }

static inline bool passa_filtro(uint32_t id)
{
    size_t n = s_filtro_n;
    if (n == 0) return true;
    for (size_t i = 0; i < n; i++) if (s_filtro[i] == id) return true;
    return false;
}
static SemaphoreHandle_t s_sub_mutex = NULL;

static uint32_t s_rx_count      = 0;
static uint32_t s_tx_count      = 0;
static uint32_t s_tx_fail_count = 0;

uint32_t twai_get_rx_count(void)      { return s_rx_count; }
uint32_t twai_get_tx_count(void)      { return s_tx_count; }
uint32_t twai_get_tx_fail_count(void) { return s_tx_fail_count; }
void twai_inc_tx(void)      { s_tx_count++; }
void twai_inc_tx_fail(void) { s_tx_fail_count++; }

QueueHandle_t twai_subscribe(size_t depth)
{
    if (!s_sub_mutex) s_sub_mutex = xSemaphoreCreateMutex();
    if (!s_sub_mutex) {
        ESP_LOGE(TAG, "mutex create falhou");
        return NULL;
    }

    QueueHandle_t q = NULL;
    xSemaphoreTake(s_sub_mutex, portMAX_DELAY);
    if (s_sub_count < TWAI_MAX_SUBSCRIBERS) {
        q = xQueueCreate(depth, sizeof(can_frame_ts_t));
        if (q) {
            s_subs[s_sub_count++] = q;
            ESP_LOGI(TAG, "subscriber #%u registrado (depth=%u)",
                     (unsigned)s_sub_count, (unsigned)depth);
        } else {
            ESP_LOGE(TAG, "xQueueCreate(%u) falhou", (unsigned)depth);
        }
    } else {
        ESP_LOGW(TAG, "subscribers cheios (max=%d)", TWAI_MAX_SUBSCRIBERS);
    }
    xSemaphoreGive(s_sub_mutex);
    return q;
}


// ============================================================================
//  Vigia de BUS-OFF
// ============================================================================
//  O CAN manda o no se desligar do barramento quando o contador de erro de
//  transmissao (TEC) passa de 255 - e a protecao que impede um no defeituoso
//  de derrubar a rede inteira. O controlador entra em TWAI_STATE_BUS_OFF e
//  NAO volta sozinho: todo twai_transmit() passa a falhar para sempre.
//
//  Foi exatamente isso que travou a captura Log_004 (24/08): durante a
//  partida do motor o TEC subiu (0 -> 30 -> estouro) e o driver caiu em
//  bus-off aos 60 s; dali em diante rx e tx congelaram e so tx_fail subia,
//  com centenas de "ISOTP: tx fail". O ESP32 seguia vivo, mas mudo.
//  Causa provavel do erro em si: ruido de ignicao / queda de tensao no
//  transceiver durante o arranque.
//
//  A recuperacao e a prevista na norma: pedir twai_initiate_recovery(), o
//  hardware espera 128 ocorrencias de 11 bits recessivos (barramento ocioso)
//  e vai para STOPPED; dai basta twai_start() de novo.
// ============================================================================

#define TWAI_WATCH_PERIOD_MS   500
#define TWAI_RECOVER_WAIT_MS   5000

static uint32_t s_busoff_count = 0;

uint32_t twai_get_busoff_count(void) { return s_busoff_count; }

static void twai_watchdog_task(void *arg)
{
    twai_status_info_t st;

    while (1) {
        vTaskDelay(pdMS_TO_TICKS(TWAI_WATCH_PERIOD_MS));
        if (!s_driver_running || s_rx_pause_req) continue;
        if (twai_get_status_info(&st) != ESP_OK) continue;
        {   // 01/12/2026: diagnostico a cada ~5 s (sem sinal = tudo zero; sinal errado = rec/bus_err subindo)
            static int k = 0;
            if (++k * TWAI_WATCH_PERIOD_MS >= 5000) {
                k = 0;
                printf("$D,twai,estado=%d,rec=%lu,tec=%lu,bus_err=%lu,rx_perdidos=%lu,arb=%lu,fila_rx=%lu\n",
                       (int)st.state, (unsigned long)st.rx_error_counter, (unsigned long)st.tx_error_counter,
                       (unsigned long)st.bus_error_count, (unsigned long)st.rx_missed_count,
                       (unsigned long)st.arb_lost_count, (unsigned long)st.msgs_to_rx);
            }
        }

        if (st.state != TWAI_STATE_BUS_OFF) continue;

        s_busoff_count++;
        ESP_LOGE(TAG, "BUS-OFF #%lu (tec=%d rec=%d) - iniciando recuperacao",
                 (unsigned long)s_busoff_count, st.tx_error_counter, st.rx_error_counter);

        if (twai_initiate_recovery() != ESP_OK) {
            ESP_LOGE(TAG, "twai_initiate_recovery() falhou");
            continue;
        }

        // Espera o hardware terminar a recuperacao (vai para STOPPED)
        uint32_t esperou = 0;
        while (esperou < TWAI_RECOVER_WAIT_MS) {
            vTaskDelay(pdMS_TO_TICKS(100));
            esperou += 100;
            if (twai_get_status_info(&st) != ESP_OK) continue;
            if (st.state == TWAI_STATE_STOPPED) break;
        }

        if (st.state != TWAI_STATE_STOPPED) {
            ESP_LOGE(TAG, "recuperacao nao concluiu em %d ms (state=%d) - "
                          "barramento sem trafego? tentando de novo no proximo ciclo",
                     TWAI_RECOVER_WAIT_MS, st.state);
            continue;
        }

        if (twai_start() != ESP_OK) {
            ESP_LOGE(TAG, "twai_start() apos recuperacao falhou");
            continue;
        }
        ESP_LOGW(TAG, "BUS-OFF recuperado em %lu ms - barramento de volta",
                 (unsigned long)esperou);
    }
}

static void rx_estaciona(void)
{
    s_rx_pause_req = true;
    // O twai_receive() tem timeout de 1000 ms, entao no pior caso ela leva
    // isso para notar o pedido. 2 s de margem.
    for (int i = 0; i < 200 && !s_rx_parked; i++) vTaskDelay(pdMS_TO_TICKS(10));
    if (!s_rx_parked) ESP_LOGW(TAG, "rx_task nao estacionou - seguindo assim mesmo");
}

static void rx_libera(void)
{
    s_rx_pause_req = false;
}

static void twai_rx_task(void *arg)
{
    twai_message_t   msg;
    can_frame_ts_t   framed;
    can_frame_ts_t   drop;

    while (1) {
        // Enquanto o driver esta sendo reinstalado, nao toca nele.
        if (s_rx_pause_req || !s_driver_running) {
            s_rx_parked = true;
            vTaskDelay(pdMS_TO_TICKS(10));
            continue;
        }
        s_rx_parked = false;

        if (twai_receive(&msg, pdMS_TO_TICKS(1000)) != ESP_OK) continue;
        s_rx_count++;

        // Filtra ANTES de carimbar e enfileirar. Um quadro rejeitado aqui
        // nao ocupa fila, nao acorda consumidor e nao empurra outro para fora.
        if (!passa_filtro(msg.identifier)) { s_filtered_count++; continue; }

        framed.timestamp_us = (uint32_t)esp_timer_get_time();
        framed.msg          = msg;

        // Publica para TODOS os assinantes — cada um recebe sua copia
        for (size_t i = 0; i < s_sub_count; i++) {
            if (xQueueSend(s_subs[i], &framed, 0) == pdTRUE) continue;
            // Assinante lento: descarta o mais antigo p/ nao bloquear o produtor.
            // Agora isso e CONTADO - antes acontecia em silencio, e foi assim
            // que 71% do Log_026 evaporou sem ninguem perceber.
            s_drop_count++;
            xQueueReceive(s_subs[i], &drop, 0);
            xQueueSend(s_subs[i], &framed, 0);
        }
    }
}

// Velocidade atual do barramento. O barramento OBD desta moto e 500 kbps,
// mas um barramento interno pode ser outro (125 kbps e comum em rede de
// carroceria). Escutar na taxa errada nao devolve NENHUM frame - parece fio
// solto. Por isso a taxa virou parametro.
static int s_kbps = 500;

int twai_handler_get_kbps(void) { return s_kbps; }

static void install_driver(bool normal)
{
    twai_mode_t mode = normal ? TWAI_MODE_NORMAL : TWAI_MODE_LISTEN_ONLY;
    twai_general_config_t g = TWAI_GENERAL_CONFIG_DEFAULT(TWAI_TX_GPIO, TWAI_RX_GPIO, mode);
    g.rx_queue_len = 64;
    g.tx_queue_len = 16;
    twai_timing_config_t t;
    switch (s_kbps) {
    case 1000: { twai_timing_config_t x = TWAI_TIMING_CONFIG_1MBITS();   t = x; break; }
    case 800:  { twai_timing_config_t x = TWAI_TIMING_CONFIG_800KBITS(); t = x; break; }
    case 250:  { twai_timing_config_t x = TWAI_TIMING_CONFIG_250KBITS(); t = x; break; }
    case 125:  { twai_timing_config_t x = TWAI_TIMING_CONFIG_125KBITS(); t = x; break; }
    case 100:  { twai_timing_config_t x = TWAI_TIMING_CONFIG_100KBITS(); t = x; break; }
    case 50:   { twai_timing_config_t x = TWAI_TIMING_CONFIG_50KBITS();  t = x; break; }
    case 25:   { twai_timing_config_t x = TWAI_TIMING_CONFIG_25KBITS();  t = x; break; }
    default:   { twai_timing_config_t x = TWAI_TIMING_CONFIG_500KBITS(); t = x; s_kbps = 500; break; }
    }
    twai_filter_config_t f = TWAI_FILTER_CONFIG_ACCEPT_ALL();
    ESP_ERROR_CHECK(twai_driver_install(&g, &t, &f));
    ESP_ERROR_CHECK(twai_start());
    s_normal_mode    = normal;
    s_driver_running = true;
    ESP_LOGI(TAG, "TWAI iniciado modo=%s @ %d kbps",
             normal ? "NORMAL" : "LISTEN_ONLY", s_kbps);
}

void twai_handler_start(bool normal_mode)
{
    if (!s_sub_mutex) s_sub_mutex = xSemaphoreCreateMutex();
    install_driver(normal_mode);
    xTaskCreatePinnedToCore(twai_rx_task, "twai_rx", 4096, NULL, 10, NULL, 1);
    xTaskCreate(twai_watchdog_task, "twai_watch", 3072, NULL, 9, NULL);
}

// Troca a velocidade em runtime. Usado pela deteccao automatica do
// bus_scan: reinstala o driver em cada taxa candidata e conta frames.
// As filas dos assinantes sobrevivem - so o driver e reinstalado.
void twai_handler_set_baud(int kbps)
{
    if (kbps == s_kbps && s_driver_running) return;
    bool normal = s_normal_mode;
    rx_estaciona();
    if (s_driver_running) {
        s_driver_running = false;
        twai_stop();
        twai_driver_uninstall();
    }
    s_kbps = kbps;
    install_driver(normal);
    rx_libera();
}

void twai_handler_set_mode(bool normal_mode)
{
    if (s_normal_mode == normal_mode && s_driver_running) return;
    rx_estaciona();
    if (s_driver_running) {
        s_driver_running = false;
        twai_stop();
        twai_driver_uninstall();
    }
    install_driver(normal_mode);
    rx_libera();
}
