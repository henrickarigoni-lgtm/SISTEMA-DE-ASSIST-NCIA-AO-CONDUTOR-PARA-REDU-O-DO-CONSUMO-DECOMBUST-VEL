#include "gvret_serial.h"
#include "twai_handler.h"
#include <string.h>
#include "driver/uart.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

static const char *TAG = "GVRET-SER";

/*
 * Protocolo GVRET sobre UART (SavvyCAN -> Serial Connection)
 * Frame CAN enviado: 0xF1 0x00 [4 ts LE] [4 ID LE] [1 len+ext] [1 bus] [data] 0x00
 */

#define UART_BUF_SIZE  2048

// Fila propria deste modulo (inscrita no twai_handler)
static QueueHandle_t s_rx = NULL;

static void send_can_frame(const can_frame_ts_t *f)
{
    // Tamanho maximo de um quadro GVRET:
    //   2 cabecalho + 4 timestamp + 4 id + 1 (len|bus) + 8 dados + 1 fim = 20
    // O buffer era de 16 bytes: estourava a pilha em todo quadro com DLC > 3,
    // e os ultimos bytes que iam para a UART eram lixo da pilha, nao dados.
    uint8_t buf[24];
    uint8_t *p = buf;

    *p++ = 0xF1;
    *p++ = 0x00;                       // 0x00 = BUILD_CAN_FRAME

    uint32_t ts = f->timestamp_us;
    *p++ = ts & 0xFF;         *p++ = (ts >> 8)  & 0xFF;
    *p++ = (ts >> 16) & 0xFF; *p++ = (ts >> 24) & 0xFF;

    // O SavvyCAN sinaliza ID estendido pelo BIT 31 do proprio ID - nao por
    // um flag no byte de comprimento.
    uint32_t id = f->msg.identifier;
    if (f->msg.extd) id |= 0x80000000UL;
    *p++ = id & 0xFF;         *p++ = (id >> 8)  & 0xFF;
    *p++ = (id >> 16) & 0xFF; *p++ = (id >> 24) & 0xFF;

    // Comprimento e barramento vao EMPACOTADOS no mesmo byte:
    //   nibble baixo = DLC, nibble alto = numero do barramento.
    // A versao anterior mandava dois bytes separados (len, depois bus=0).
    // O SavvyCAN lia o byte do bus como sendo o primeiro byte de dados e
    // deslocava a mensagem inteira em uma posicao - por isso o ID aparecia
    // certo e o payload nao fazia sentido.
    uint8_t dlc = f->msg.data_length_code;
    if (dlc > 8) dlc = 8;
    *p++ = (uint8_t)((dlc & 0x0F) | (0 << 4));   // barramento 0

    memcpy(p, f->msg.data, dlc);
    p += dlc;
    *p++ = 0;                          // byte de fecho, ignorado pelo SavvyCAN

    uart_write_bytes(GVRET_UART_NUM, (const char *)buf, p - buf);
}

// ----------------------------------------------------------------------------
//  Aperto de mao do SavvyCAN.
//
//  Ao conectar, o SavvyCAN dispara esta rajada:
//      E7 E7   F1 0C   F1 06   F1 07   F1 01   F1 09
//              ^^^^^   ^^^^^   ^^^^^
//  E7 E7 so pede modo binario (nao precisa de resposta), mas os tres do meio
//  precisam: sao eles que provam que do outro lado ha um GVRET. A versao
//  anterior respondia apenas 0x00, 0x01 e 0x09 e o SavvyCAN desistia com
//  "Failed to connect to GVRET at that com port" - sem dizer o que faltou.
// ----------------------------------------------------------------------------
static void resp(const uint8_t *b, int n)
{
    uart_write_bytes(GVRET_UART_NUM, (const char *)b, n);
}

static void handle_command(const uint8_t *data, int len)
{
    if (len < 2 || data[0] != 0xF1) return;

    switch (data[1]) {

    case 0x01: {   // TIME_SYNC -> F1 01 + timestamp us (4 bytes LE)
        uint32_t ts = (uint32_t)esp_timer_get_time();
        uint8_t r[6] = { 0xF1, 0x01,
                         (uint8_t)(ts), (uint8_t)(ts >> 8),
                         (uint8_t)(ts >> 16), (uint8_t)(ts >> 24) };
        resp(r, sizeof(r));
        break;
    }

    case 0x06: {   // GET_CANBUS_PARAMS -> F1 06 + 10 bytes
        // byte 0: nibble baixo = habilitado, nibble alto = listen-only
        // bytes 1-4: baud do bus 0 (LE).  bytes 5-9: idem para o bus 1.
        // Declaramos o bus 0 habilitado em listen-only, na taxa real do
        // barramento, e o bus 1 desabilitado - esta placa so tem um.
        uint32_t baud = (uint32_t)twai_handler_get_kbps() * 1000u;
        uint8_t r[12] = { 0xF1, 0x06,
                          0x11,                                   // hab + listen-only
                          (uint8_t)(baud), (uint8_t)(baud >> 8),
                          (uint8_t)(baud >> 16), (uint8_t)(baud >> 24),
                          0x00,                                   // bus 1 desabilitado
                          0x00, 0x00, 0x00, 0x00 };
        resp(r, sizeof(r));
        break;
    }

    case 0x07: {   // GET_DEVICE_INFO -> F1 07 + 6 bytes
        // build (2, LE), versao da eeprom, tipo de saida de arquivo,
        // auto-start de log, modo single-wire.
        uint8_t r[8] = { 0xF1, 0x07,
                         0x0A, 0x01,   // build 266
                         0x20,         // eeprom
                         0x00,         // file output
                         0x00,         // auto log
                         0x00 };       // single wire
        resp(r, sizeof(r));
        break;
    }

    case 0x09: {   // KEEPALIVE -> F1 09 DE AD
        uint8_t r[4] = { 0xF1, 0x09, 0xDE, 0xAD };
        resp(r, sizeof(r));
        break;
    }

    case 0x0C: {   // GET_NUMBUSES -> F1 0C + quantidade
        uint8_t r[3] = { 0xF1, 0x0C, 0x01 };
        resp(r, sizeof(r));
        break;
    }

    case 0x05:     // SETUP_CANBUS - aceitamos e ignoramos: a taxa e fixada
    case 0x0A:     // SET_SYSTEM_TYPE
    case 0x0B:     // ECHO_CAN_FRAME
    case 0x0E:     // SET_EXT_BUSES
    default:
        break;
    }
}

static void gvret_tx_task(void *arg)
{
    can_frame_ts_t f;
    while (1) {
        if (xQueueReceive(s_rx, &f, portMAX_DELAY) == pdTRUE) {
            send_can_frame(&f);
        }
    }
}

static void gvret_rx_task(void *arg)
{
    uint8_t buf[128];
    while (1) {
        int n = uart_read_bytes(GVRET_UART_NUM, buf, sizeof(buf), pdMS_TO_TICKS(100));
        if (n > 0) {
            int i = 0;
            while (i < n) {
                if (buf[i] != 0xF1) { i++; continue; }
                handle_command(&buf[i], n - i);
                i += 2;
            }
        }
    }
}

void gvret_serial_start(void)
{
    // Inscreve no fluxo de frames CAN (fila depth=256 p/ aguentar burst)
    s_rx = twai_subscribe(256);
    if (!s_rx) {
        ESP_LOGE(TAG, "twai_subscribe falhou - GVRET nao vai funcionar");
        return;
    }

    uart_config_t cfg = {
        .baud_rate  = GVRET_UART_BAUD,
        .data_bits  = UART_DATA_8_BITS,
        .parity     = UART_PARITY_DISABLE,
        .stop_bits  = UART_STOP_BITS_1,
        .flow_ctrl  = UART_HW_FLOWCTRL_DISABLE,
        .source_clk = UART_SCLK_APB,
    };
    uart_driver_install(GVRET_UART_NUM, UART_BUF_SIZE * 2, UART_BUF_SIZE * 2, 0, NULL, 0);
    uart_param_config(GVRET_UART_NUM, &cfg);

    xTaskCreate(gvret_tx_task, "gvret_tx", 4096, NULL, 8, NULL);
    xTaskCreate(gvret_rx_task, "gvret_rx", 4096, NULL, 5, NULL);

    ESP_LOGI(TAG, "GVRET serial @ %d bps", GVRET_UART_BAUD);
}
