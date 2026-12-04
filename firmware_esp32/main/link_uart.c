#include "link_uart.h"
#include <stdio.h>
#include <string.h>
#include "driver/uart.h"
#include "driver/gpio.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/queue.h"
#include <stdlib.h>
#include "decod_logger.h"

static volatile bool s_ok = false;
static volatile uint32_t s_linhas = 0;
static QueueHandle_t s_sync_q;
static volatile uint32_t s_sync_seq = 0;

void link_printf(const char *fmt, ...)
{
    char buf[256];
    va_list ap;
    va_start(ap, fmt);
    int n = vsnprintf(buf, sizeof buf, fmt, ap);
    va_end(ap);
    if (n <= 0) return;
    if (n >= (int)sizeof buf) n = sizeof buf - 1;
    fwrite(buf, 1, n, stdout);
    if (s_ok) { uart_write_bytes(LINK_UART_NUM, buf, n); s_linhas++; }
}

static void IRAM_ATTR sync_isr(void *arg)
{
    int64_t t = esp_timer_get_time();
    BaseType_t w = pdFALSE;
    xQueueSendFromISR(s_sync_q, &t, &w);
    if (w) portYIELD_FROM_ISR();
}

static void sync_task(void *arg)
{
    int64_t t;
    for (;;) {
        if (xQueueReceive(s_sync_q, &t, portMAX_DELAY))
            link_printf("$Y,%lu,%lld\n", (unsigned long)++s_sync_seq, t);
    }
}

static void hb_task(void *arg)
{
    for (;;) {
        vTaskDelay(pdMS_TO_TICKS(1000));
        link_printf("$H,%lld\n", esp_timer_get_time());
    }
}

static void rx_task(void *arg)
{
    static char linha[1024];
    int n = 0;
    uint8_t c;
    for (;;) {
        if (uart_read_bytes(LINK_UART_NUM, &c, 1, portMAX_DELAY) != 1) continue;
        if (c == '\r') continue;
        if (c != '\n') { if (n < (int)sizeof linha - 1) linha[n++] = c; continue; }
        linha[n] = 0; n = 0;
        if (!strcmp(linha, "#PING"))
            link_printf("$OK,PING,%lld\n", esp_timer_get_time());
        else if (!strcmp(linha, "#STATUS"))
            link_printf("$OK,STATUS,%lld,linhas=%lu,sync=%lu\n", esp_timer_get_time(),
                        (unsigned long)s_linhas, (unsigned long)s_sync_seq);
        else if (!strncmp(linha, "#DID ", 5)) {
            char *fim; unsigned long did = strtoul(linha + 5, &fim, 16);
            int en = atoi(fim);
            int n = decod_set_did((uint16_t)did, en);
            if (n > 0) link_printf("$OK,DID,%04lX,%d,n=%d\n", did, en ? 1 : 0, n);
            else       link_printf("$ERR,DID,%04lX,nao_existe\n", did);
        }
        else if (!strncmp(linha, "#CFG ", 5)) {
            // JSON do app (tela CAN e OBD, via pi/ponte_esp32.py): liga so os "did" listados.
            decod_disable_all();
            int n = 0, nd = 0;
            for (char *p = strstr(linha, "\"did\""); p; p = strstr(p + 5, "\"did\"")) {
                char *q = strchr(p + 5, '"');
                if (!q) break;
                unsigned long did = strtoul(q + 1, NULL, 16);
                int k = decod_set_did((uint16_t)did, 1);
                if (k > 0) { n += k; nd++; }
            }
            char b[200]; decod_list_dids(b, sizeof b);
            link_printf("$OK,CFG,dids=%d,sinais=%d%s\n", nd, n, b);
        }
        else if (!strncmp(linha, "#PER ", 5)) {
            char *fim; unsigned long did = strtoul(linha + 5, &fim, 16);
            int per = atoi(fim), n = decod_set_periodo((uint16_t)did, per);
            if (n > 0) link_printf("$OK,PER,%04lX,%d,n=%d\n", did, per, n);
            else       link_printf("$ERR,PER,%04lX,nao_existe\n", did);
        }
        else if (!strcmp(linha, "#DIDS")) {
            char b[200]; decod_list_dids(b, sizeof b);
            link_printf("$OK,DIDS%s\n", b);
        }
        else if (linha[0] == '#')
            link_printf("$ERR,%s\n", linha);
    }
}

void link_uart_start(void)
{
    uart_config_t cfg = {
        .baud_rate = LINK_BAUD,
        .data_bits = UART_DATA_8_BITS,
        .parity = UART_PARITY_DISABLE,
        .stop_bits = UART_STOP_BITS_1,
        .flow_ctrl = UART_HW_FLOWCTRL_DISABLE,
        .source_clk = UART_SCLK_DEFAULT,
    };
    ESP_ERROR_CHECK(uart_driver_install(LINK_UART_NUM, 1024, 8192, 0, NULL, 0));
    ESP_ERROR_CHECK(uart_param_config(LINK_UART_NUM, &cfg));
    ESP_ERROR_CHECK(uart_set_pin(LINK_UART_NUM, LINK_TX_GPIO, LINK_RX_GPIO,
                                 UART_PIN_NO_CHANGE, UART_PIN_NO_CHANGE));
    s_ok = true;

    s_sync_q = xQueueCreate(8, sizeof(int64_t));
    gpio_config_t io = {
        .pin_bit_mask = 1ULL << LINK_SYNC_GPIO,
        .mode = GPIO_MODE_INPUT,
        .pull_down_en = GPIO_PULLDOWN_ENABLE,
        .intr_type = GPIO_INTR_POSEDGE,
    };
    gpio_config(&io);
    gpio_install_isr_service(0);  // pode ja estar instalado por outro modulo: erro ignorado
    gpio_isr_handler_add(LINK_SYNC_GPIO, sync_isr, NULL);

    xTaskCreatePinnedToCore(sync_task, "link_sync", 3072, NULL, 6, NULL, 0);
    xTaskCreatePinnedToCore(hb_task, "link_hb", 3072, NULL, 3, NULL, 0);
    xTaskCreatePinnedToCore(rx_task, "link_rx", 3072, NULL, 4, NULL, 0);
    link_printf("$H,%lld\n", esp_timer_get_time());
}
