#include "uds_client.h"
#include <string.h>
#include "esp_log.h"
#include "twai_handler.h"

static uint32_t s_capture_overhead_us;

uint32_t uds_take_capture_overhead_us(void)
{
    uint32_t elapsed = s_capture_overhead_us;
    s_capture_overhead_us = 0;
    return elapsed;
}

static const char *TAG = "UDS";

// NRC 0x78 = requestCorrectlyReceived-ResponsePending
// ECU diz "tô processando, continua esperando". Cliente deve continuar
// lendo até a resposta final (positiva ou outro NRC). ISO 14229-1 manda
// continuar até P2_star_client. A ECU pode mandar varios 0x78 seguidos,
// cada um reseta o timer.
#define UDS_NRC_RESPONSE_PENDING   0x78

// Cap de tentativas pra evitar loop infinito se a ECU travar mandando 0x78.
// ISO sugere 16 mas damos uma margem.
#define UDS_PENDING_MAX_RETRIES    20

// Timeout entre 0x78s. A G310/ME17 usa P2*=500ms (visto na flash).
// 600ms da uma folguinha.
#define UDS_PENDING_TIMEOUT_MS     600

// Timeout default da primeira resposta.
#define UDS_DEFAULT_TIMEOUT_MS     500

/**
 * Le uma resposta UDS lidando com NRC 0x78 (response pending).
 * Loopa em isotp_recv enquanto a ECU mandar 0x7F <SID> 0x78.
 * Retorna o tamanho da resposta final em 'out', ou <0 em erro.
 */
static int uds_recv_with_pending(const isotp_link_t *link,
                                 uint8_t expected_sid,
                                 uint8_t *out, size_t max_len)
{
    int n = isotp_recv(link, out, max_len, UDS_DEFAULT_TIMEOUT_MS);
    if (n < 0) return n;

    int retries = 0;
    while (n >= 3 &&
           out[0] == UDS_NEG_RESP &&
           out[1] == expected_sid &&
           out[2] == UDS_NRC_RESPONSE_PENDING)
    {
        if (++retries > UDS_PENDING_MAX_RETRIES) {
            ESP_LOGW(TAG, "SID 0x%02X: 0x78 excedeu %d tentativas, desistindo",
                     expected_sid, UDS_PENDING_MAX_RETRIES);
            return -UDS_NRC_RESPONSE_PENDING;
        }
        ESP_LOGD(TAG, "SID 0x%02X: pending (0x78), tentativa %d", expected_sid, retries);
        n = isotp_recv(link, out, max_len, UDS_PENDING_TIMEOUT_MS);
        if (n < 0) return n;
    }
    return n;
}

int uds_session_control(const isotp_link_t *link, uds_session_t session)
{
    uint8_t req[2] = { UDS_SID_DIAGNOSTIC_SESSION, (uint8_t)session };
    if (isotp_send(link, req, 2) < 0) return -1;

    uint8_t resp[16];
    int n = uds_recv_with_pending(link, UDS_SID_DIAGNOSTIC_SESSION,
                                   resp, sizeof(resp));
    if (n < 0) return n;
    if (n < 2) return -1;

    if (resp[0] == UDS_NEG_RESP) {
        ESP_LOGW(TAG, "session NRC=0x%02X", resp[2]);
        return -resp[2];
    }
    if (resp[0] != (UDS_SID_DIAGNOSTIC_SESSION + UDS_POS_RESP_OFFSET)) return -1;
    return 0;
}

int uds_read_did(const isotp_link_t *link, uint16_t did, uint8_t *out, size_t max_len)
{
    s_capture_overhead_us = 0;
    uint8_t req[3] = { UDS_SID_READ_DID, (uint8_t)(did >> 8), (uint8_t)(did & 0xFF) };
    if (isotp_send(link, req, 3) < 0) return -1;

    // Aproveita a janela depois do TX para amostrar broadcasts CAN high;
    // retorna ao OBD antes de iniciar a espera pela resposta ISO-TP.
    if (link->mode == ISOTP_MODE_BMW_EXT && link->target_addr == BMW_DME_ADDR) {
        s_capture_overhead_us = twai_handler_capture_high_window();
    }

    uint8_t resp[ISOTP_MAX_PAYLOAD];
    int n = uds_recv_with_pending(link, UDS_SID_READ_DID, resp, sizeof(resp));
    if (n < 0) return n;
    if (n < 3) return -1;

    if (resp[0] == UDS_NEG_RESP) {
        // resp[1] = SID echo, resp[2] = NRC
        return -resp[2];
    }
    if (resp[0] != (UDS_SID_READ_DID + UDS_POS_RESP_OFFSET)) return -1;
    // resp[1..2] = DID echo, resp[3..] = data
    if (resp[1] != (did >> 8) || resp[2] != (did & 0xFF)) return -1;

    size_t data_len = n - 3;
    if (data_len > max_len) data_len = max_len;
    memcpy(out, &resp[3], data_len);
    return (int)data_len;
}

// ----------------------------------------------------------------------------
//  RDBI com varios DIDs num request so. Ver uds_client.h para o contrato.
//
//  A resposta positiva e `62` seguida de <DID><dados> repetido. NAO da para
//  fatiar os blocos so olhando a resposta - o comprimento de cada um nao vem
//  declarado. Por isso devolvemos o payload cru a partir do 1o eco e deixamos
//  o fatiamento para quem tem a tabela de tamanhos.
// ----------------------------------------------------------------------------
int uds_read_did_multi(const isotp_link_t *link, const uint16_t *dids, size_t n_dids,
                       uint8_t *out, size_t max_len)
{
    if (n_dids == 0 || n_dids > UDS_MAX_DIDS_PER_REQ) return -1;

    uint8_t req[1 + 2 * UDS_MAX_DIDS_PER_REQ];
    req[0] = UDS_SID_READ_DID;
    for (size_t i = 0; i < n_dids; i++) {
        req[1 + 2 * i] = (uint8_t)(dids[i] >> 8);
        req[2 + 2 * i] = (uint8_t)(dids[i] & 0xFF);
    }
    if (isotp_send(link, req, 1 + 2 * n_dids) < 0) return -1;

    uint8_t resp[ISOTP_MAX_PAYLOAD];
    int n = uds_recv_with_pending(link, UDS_SID_READ_DID, resp, sizeof(resp));
    if (n < 0) return n;
    if (n < 3) return -1;

    if (resp[0] == UDS_NEG_RESP) return -resp[2];
    if (resp[0] != (UDS_SID_READ_DID + UDS_POS_RESP_OFFSET)) return -1;

    // Devolve tudo depois do 0x62 - ecos de DID inclusos.
    size_t len = (size_t)n - 1;
    if (len > max_len) len = max_len;
    memcpy(out, &resp[1], len);
    return (int)len;
}

int uds_tester_present(const isotp_link_t *link)
{
    uint8_t req[2] = { UDS_SID_TESTER_PRESENT, 0x00 };
    if (isotp_send(link, req, 2) < 0) return -1;
    uint8_t resp[8];
    int n = uds_recv_with_pending(link, UDS_SID_TESTER_PRESENT, resp, sizeof(resp));
    return (n > 0 && resp[0] == (UDS_SID_TESTER_PRESENT + UDS_POS_RESP_OFFSET)) ? 0 : -1;
}

int uds_security_access(const isotp_link_t *link, uint8_t subfunc,
                        const uint8_t *key_data, size_t key_len,
                        uint8_t *out, size_t max_len)
{
    // SID 0x27, subfunc 0x01 (Request Seed) ou 0x02 (Send Key)
    uint8_t req[16];
    req[0] = UDS_SID_SECURITY_ACCESS;
    req[1] = subfunc;
    if (key_len > 0) {
        memcpy(&req[2], key_data, key_len);
    }

    if (isotp_send(link, req, 2 + key_len) < 0) return -1;

    uint8_t resp[ISOTP_MAX_PAYLOAD];
    int n = uds_recv_with_pending(link, UDS_SID_SECURITY_ACCESS,
                                   resp, sizeof(resp));
    if (n < 0) return n;
    if (n < 2) return -1;

    if (resp[0] == UDS_NEG_RESP) return -resp[2]; // Retorna NRC negativo

    // Sucesso: resp[0] = 0x67, resp[1] = Subfunc echo
    if (resp[0] != (UDS_SID_SECURITY_ACCESS + UDS_POS_RESP_OFFSET)) return -1;

    size_t data_len = n - 2;
    if (data_len > max_len) data_len = max_len;
    memcpy(out, &resp[2], data_len);
    return (int)data_len;
}
