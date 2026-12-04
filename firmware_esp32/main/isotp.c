#include "isotp.h"
#include "twai_handler.h"
#include <string.h>
#include "esp_log.h"
#include "esp_timer.h"
#include "esp_rom_sys.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

static const char *TAG = "ISOTP";

static QueueHandle_t s_rx = NULL;   // assinatura no twai_handler
static QueueHandle_t s_def = NULL;  // quadros de links sem fila propria
#define ISOTP_MAX_FILAS 4
static struct { uint32_t id; QueueHandle_t q; } s_filas[ISOTP_MAX_FILAS];
static int s_nfilas = 0;
#define RXQ(l) ((l)->rxq ? (QueueHandle_t)(l)->rxq : s_def)

static void poe(QueueHandle_t q, const can_frame_ts_t *f)
{
    if (xQueueSend(q, f, 0) != pdTRUE) {   // cheia: descarta o mais antigo, nunca bloqueia
        can_frame_ts_t lixo; xQueueReceive(q, &lixo, 0); xQueueSend(q, f, 0);
    }
}

static void isotp_router(void *arg)
{
    can_frame_ts_t f;
    for (;;) {
        if (xQueueReceive(s_rx, &f, portMAX_DELAY) != pdTRUE) continue;
        QueueHandle_t q = s_def;
        for (int i = 0; i < s_nfilas; i++) if (s_filas[i].id == f.msg.identifier) { q = s_filas[i].q; break; }
        poe(q, &f);
    }
}

void isotp_link_own_queue(isotp_link_t *link)
{
    for (int i = 0; i < s_nfilas; i++) if (s_filas[i].id == link->resp_id) { link->rxq = s_filas[i].q; return; }
    if (s_nfilas >= ISOTP_MAX_FILAS) { ESP_LOGE(TAG, "sem fila livre para 0x%03lX", (unsigned long)link->resp_id); return; }
    QueueHandle_t q = xQueueCreate(32, sizeof(can_frame_ts_t));
    if (!q) return;
    s_filas[s_nfilas].id = link->resp_id; s_filas[s_nfilas].q = q; s_nfilas++;
    link->rxq = q;
}

// N_Cr: tempo maximo esperando UM consecutive frame. A ISO 15765-2 sugere
// 150 ms. Sem isso, o loop de CF herda o deadline global e pode ficar
// girando ate o timeout inteiro do request.
#define ISOTP_N_CR_MS   150

// ----------------------------------------------------------------------------
//  STmin: intervalo minimo que NOS exigimos da ECU entre Consecutive Frames,
//  anunciado no Flow Control. Era 0x08 (8 ms) so por copiar o OBDLink.
//
//  Isso nao e latencia do barramento - e espera que nos impomos. Medido no
//  Log_010: rtt = 24,1 ms + 8,25 ms por CF, e o 8,25 e exatamente este byte.
//  Numa resposta de 16 B (3 CF) sao 24 ms de espera criada por nos.
//
//  0x00 = "manda o mais rapido que voce puder". A 500 kbps um CF ocupa
//  ~0,2 ms de fio, entao o custo por CF deve cair de 8 ms para quase nada.
//
//  Se aparecer CF fora de ordem ou remontagem incompleta no log, a ECU nao
//  esta dando conta da rajada: suba para 0x01 (1 ms) antes de voltar aos 8.
// ----------------------------------------------------------------------------
#define ISOTP_STMIN     0x00

static inline uint32_t now_ms(void)
{
    return (uint32_t)(esp_timer_get_time() / 1000);
}

void isotp_init_subscribe(void)
{
    if (s_rx) return;
    s_rx = twai_subscribe(64);
    if (!s_rx) {
        ESP_LOGE(TAG, "twai_subscribe falhou");
        return;
    }
    s_def = xQueueCreate(64, sizeof(can_frame_ts_t));
    xTaskCreatePinnedToCore(isotp_router, "isotp_rt", 3072, NULL, 9, NULL, 1);
    ESP_LOGI(TAG, "ISO-TP inscrito (roteador por resp_id)");
}

#if 0
void isotp_init_subscribe_antigo(void)
{
    if (s_rx) return;
    s_rx = twai_subscribe(64);
    if (!s_rx) {
        ESP_LOGE(TAG, "twai_subscribe falhou");
    } else {
        ESP_LOGI(TAG, "ISO-TP inscrito (fila dedicada)");
    }
}
#endif

void isotp_init_target(isotp_link_t *link, uint8_t target_addr)
{
    link->rxq         = NULL;
    link->mode        = ISOTP_MODE_BMW_EXT;
    link->req_id      = BMW_REQ_ID;
    link->resp_id     = BMW_RESP_ID_FROM(target_addr);
    link->target_addr = target_addr;
    link->source_addr = BMW_TESTER_ADDR;
    link->padding     = 0x00;
    link->use_padding = false;   // OBDLink manda DLC exato (5 no req, 4 no FC)
    ESP_LOGI(TAG, "Link BMW_EXT: req=0x%03X resp=0x%03X target=0x%02X",
             (unsigned)link->req_id, (unsigned)link->resp_id, link->target_addr);
}

void isotp_init_obd2_func(isotp_link_t *link)
{
    link->rxq         = NULL;
    link->mode        = ISOTP_MODE_OBDII;
    link->req_id      = OBD2_REQ_FUNC;       // 0x7DF
    link->resp_id     = OBD2_RESP_ENGINE;    // 0x7E8
    link->target_addr = 0;
    link->source_addr = 0;
    link->padding     = 0x00;                // OBD-II tipico
    link->use_padding = true;                // OBD-II real espera DLC=8
    ESP_LOGI(TAG, "Link OBD2 FUNC: req=0x%03X resp=0x%03X",
             (unsigned)link->req_id, (unsigned)link->resp_id);
}

void isotp_init_obd2_phys(isotp_link_t *link)
{
    link->rxq         = NULL;
    link->mode        = ISOTP_MODE_OBDII;
    link->req_id      = OBD2_REQ_PHYS_ENGINE;  // 0x7E0
    link->resp_id     = OBD2_RESP_ENGINE;      // 0x7E8
    link->target_addr = 0;
    link->source_addr = 0;
    link->padding     = 0x00;
    link->use_padding = true;
    ESP_LOGI(TAG, "Link OBD2 PHYS: req=0x%03X resp=0x%03X",
             (unsigned)link->req_id, (unsigned)link->resp_id);
}

static void fill_padding(twai_message_t *msg, uint8_t pad)
{
    for (int i = msg->data_length_code; i < 8; i++) msg->data[i] = pad;
    msg->data_length_code = 8;
}

// Aceita um frame vindo do peer? Em BMW_EXT o primeiro byte enderecacao
// o destinatario: a ECU responde endereçando o tester (0xF1).
// Mantido tolerante a target_addr por causa do fix anterior.
static inline bool addr_ok(const isotp_link_t *link, const twai_message_t *m)
{
    if (link->mode != ISOTP_MODE_BMW_EXT) return true;
    if (m->data_length_code < 1) return false;
    return (m->data[0] == link->source_addr) || (m->data[0] == link->target_addr);
}

static int can_tx(const isotp_link_t *link, const uint8_t *frame_bytes, uint8_t used_len)
{
    twai_message_t msg = {0};
    msg.identifier       = link->req_id;
    msg.extd             = (link->req_id > 0x7FF) ? 1 : 0;

    msg.data_length_code = used_len;
    memcpy(msg.data, frame_bytes, used_len);
    if (link->use_padding) fill_padding(&msg, link->padding);

    if (twai_transmit(&msg, pdMS_TO_TICKS(100)) != ESP_OK) {
        twai_inc_tx_fail();
        ESP_LOGW(TAG, "tx fail");
        return ISOTP_ERR_TX;
    }
    twai_inc_tx();
    return 0;
}

// =================================================================
//  TX
// =================================================================
int isotp_send(const isotp_link_t *link, const uint8_t *payload, size_t len)
{
    if (!s_rx) { ESP_LOGE(TAG, "modulo nao inscrito"); return ISOTP_ERR_PARAM; }
    if (len == 0 || len > ISOTP_MAX_PAYLOAD) return ISOTP_ERR_PARAM;

    // ---- CRITICO: limpa a fila antes de cada request novo ----
    // A fila e compartilhada com TODO o trafego do barramento e o isotp_recv()
    // aceita o primeiro frame que casar com resp_id, sem correlacionar com o
    // request. Sem esse reset, uma resposta que chegou DEPOIS do timeout fica
    // na fila e e consumida como resposta do PROXIMO DID - a leitura fica
    // deslocada de uma posicao e nunca mais se recupera.
    xQueueReset(RXQ(link));

    bool ext = (link->mode == ISOTP_MODE_BMW_EXT);
    uint8_t sf_max  = ext ? 6 : 7;
    uint8_t hdr_off = ext ? 1 : 0;          // posicao do PCI

    if (len <= sf_max) {
        uint8_t buf[8] = {0};
        if (ext) buf[0] = link->target_addr;
        buf[hdr_off]   = (uint8_t)(0x00 | (len & 0x0F));   // PCI SF
        memcpy(&buf[hdr_off + 1], payload, len);
        return can_tx(link, buf, hdr_off + 1 + len);
    }

    // First Frame
    uint8_t ff_data = ext ? 5 : 6;
    uint8_t buf[8] = {0};
    if (ext) buf[0] = link->target_addr;
    buf[hdr_off]     = 0x10 | ((len >> 8) & 0x0F);
    buf[hdr_off + 1] = (uint8_t)(len & 0xFF);
    memcpy(&buf[hdr_off + 2], payload, ff_data);
    if (can_tx(link, buf, 8) < 0) return ISOTP_ERR_TX;

    // Aguarda FC
    can_frame_ts_t fc;
    bool got_fc = false;
    uint32_t deadline = now_ms() + 200;
    while (now_ms() < deadline) {
        if (xQueueReceive(RXQ(link), &fc, pdMS_TO_TICKS(5)) != pdTRUE) continue;
        if (fc.msg.identifier != link->resp_id) continue;
        if (!addr_ok(link, &fc.msg)) continue;
        if (fc.msg.data_length_code < hdr_off + 3) continue;
        if ((fc.msg.data[hdr_off] & 0xF0) == 0x30) { got_fc = true; break; }
    }
    if (!got_fc) { ESP_LOGW(TAG, "no FC"); return ISOTP_ERR_NO_FC; }

    uint8_t bs    = fc.msg.data[hdr_off + 1];
    uint8_t stmin = fc.msg.data[hdr_off + 2];
    uint32_t st_us = (stmin <= 0x7F) ? stmin * 1000 :
                     (stmin >= 0xF1 && stmin <= 0xF9) ? (stmin - 0xF0) * 100 : 1000;
    if (bs != 0) {
        ESP_LOGW(TAG, "FC BS=%d (>0) - impl parcial", bs);
    }

    size_t  off     = ff_data;
    uint8_t seq     = 1;
    uint8_t cf_data = ext ? 6 : 7;
    while (off < len) {
        uint8_t cf[8] = {0};
        if (ext) cf[0] = link->target_addr;
        cf[hdr_off]   = 0x20 | (seq & 0x0F);
        size_t chunk  = (len - off) > cf_data ? cf_data : (len - off);
        memcpy(&cf[hdr_off + 1], &payload[off], chunk);
        if (can_tx(link, cf, hdr_off + 1 + chunk) < 0) return ISOTP_ERR_TX;
        off += chunk;
        seq++;
        if (st_us) esp_rom_delay_us(st_us);
    }
    return 0;
}

static int send_flow_control(const isotp_link_t *link)
{
    twai_message_t msg = {0};
    msg.identifier       = link->req_id;
    msg.extd             = (link->req_id > 0x7FF) ? 1 : 0;
    bool ext = (link->mode == ISOTP_MODE_BMW_EXT);
    uint8_t hdr_off = ext ? 1 : 0;
    if (ext) msg.data[0] = link->target_addr;
    msg.data[hdr_off]     = 0x30;   // FC, ContinueToSend
    msg.data[hdr_off + 1] = 0x00;   // BS = 0 (manda tudo de uma vez)
    msg.data[hdr_off + 2] = ISOTP_STMIN;   // ver ISOTP_STMIN no topo do arquivo
    msg.data_length_code  = hdr_off + 3;
    if (link->use_padding) fill_padding(&msg, link->padding);

    if (twai_transmit(&msg, pdMS_TO_TICKS(50)) != ESP_OK) {
        twai_inc_tx_fail();
        return ISOTP_ERR_TX;
    }
    twai_inc_tx();
    return 0;
}

// =================================================================
//  RX
// =================================================================
int isotp_recv(const isotp_link_t *link, uint8_t *out, size_t max_len, uint32_t timeout_ms)
{
    if (!s_rx) return ISOTP_ERR_PARAM;

    bool ext = (link->mode == ISOTP_MODE_BMW_EXT);
    uint8_t hdr_off     = ext ? 1 : 0;
    uint8_t sf_data_off = hdr_off + 1;       // onde comecam os dados no SF
    uint8_t ff_data_off = hdr_off + 2;       // onde comecam os dados no FF
    uint8_t cf_data_off = hdr_off + 1;       // onde comecam os dados no CF
    uint8_t ff_data_len = ext ? 5 : 6;
    uint8_t cf_data_len = ext ? 6 : 7;

    uint32_t deadline = now_ms() + timeout_ms;
    can_frame_ts_t f;

    while (now_ms() < deadline) {
        // 5 ms em vez de 20: o FC precisa sair rapido. Na captura do OBDLink
        // o FC sai 208 us depois do FF, e a ECU manda o primeiro CF 1,5 ms
        // depois. Bloquear 20 ms aqui e pedir pra estourar N_Bs.
        if (xQueueReceive(RXQ(link), &f, pdMS_TO_TICKS(5)) != pdTRUE) continue;
        if (f.msg.identifier != link->resp_id) continue;
        if (!addr_ok(link, &f.msg)) continue;
        if (f.msg.data_length_code < hdr_off + 1) continue;

        uint8_t pci = f.msg.data[hdr_off] & 0xF0;

        // ---- Single Frame ----
        if (pci == 0x00) {
            uint8_t len = f.msg.data[hdr_off] & 0x0F;
            if (len > max_len) len = max_len;
            if (sf_data_off + len > 8) return ISOTP_ERR_BAD_PCI;
            memcpy(out, &f.msg.data[sf_data_off], len);
            return len;
        }

        // ---- First Frame ----
        if (pci == 0x10) {
            if (f.msg.data_length_code < 8) return ISOTP_ERR_BAD_PCI;

            // total_real = o que a ECU vai mandar. total_keep = o que cabe
            // em 'out'. Guardar os dois importa: se truncarmos sem drenar
            // os CFs restantes, eles ficam na fila e envenenam o proximo
            // request. (O xQueueReset no isotp_send tambem cobre isso, mas
            // aqui e mais barato e mais correto.)
            uint16_t total_real = ((f.msg.data[hdr_off] & 0x0F) << 8) | f.msg.data[hdr_off + 1];
            if (total_real < ff_data_len) return ISOTP_ERR_BAD_PCI;

            size_t total_keep = (total_real > max_len) ? max_len : total_real;
            size_t first      = (ff_data_len > total_keep) ? total_keep : ff_data_len;

            memcpy(out, &f.msg.data[ff_data_off], first);
            size_t kept = first;
            size_t seen = ff_data_len;   // quanto a ECU ja mandou

            if (send_flow_control(link) < 0) return ISOTP_ERR_TX;

            uint8_t expected_seq = 1;
            uint32_t cf_deadline = now_ms() + ISOTP_N_CR_MS;

            while (seen < total_real) {
                if (now_ms() >= cf_deadline || now_ms() >= deadline) {
                    ESP_LOGW(TAG, "CF timeout: %u/%u B",
                             (unsigned)seen, (unsigned)total_real);
                    return kept > 0 ? (int)kept : ISOTP_ERR_TIMEOUT;
                }
                if (xQueueReceive(RXQ(link), &f, pdMS_TO_TICKS(5)) != pdTRUE) continue;
                if (f.msg.identifier != link->resp_id) continue;
                if (!addr_ok(link, &f.msg)) continue;
                if (f.msg.data_length_code < hdr_off + 1) continue;
                if ((f.msg.data[hdr_off] & 0xF0) != 0x20) continue;

                uint8_t seq = f.msg.data[hdr_off] & 0x0F;
                if (seq != (expected_seq & 0x0F)) {
                    ESP_LOGW(TAG, "CF seq mismatch: got %d exp %d",
                             seq, expected_seq & 0x0F);
                }

                size_t avail = (total_real - seen) > cf_data_len
                             ? cf_data_len : (total_real - seen);

                if (kept < total_keep) {
                    size_t chunk = (total_keep - kept) > avail ? avail : (total_keep - kept);
                    memcpy(&out[kept], &f.msg.data[cf_data_off], chunk);
                    kept += chunk;
                }
                seen += avail;
                expected_seq++;
                cf_deadline = now_ms() + ISOTP_N_CR_MS;   // cada CF reseta N_Cr
            }
            return (int)kept;
        }

        // FC ou PCI desconhecido no meio do caminho: ignora e continua
        // esperando ate o deadline.
    }
    return ISOTP_ERR_TIMEOUT;
}