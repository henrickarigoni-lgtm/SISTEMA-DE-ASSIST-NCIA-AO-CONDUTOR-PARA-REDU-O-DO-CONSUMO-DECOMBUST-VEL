#pragma once
#include <stdint.h>
#include <stddef.h>
#include "isotp.h"

// SIDs UDS principais
#define UDS_SID_DIAGNOSTIC_SESSION   0x10
#define UDS_SID_ECU_RESET            0x11
#define UDS_SID_READ_DTC             0x19
#define UDS_SID_READ_DID             0x22
#define UDS_SID_SECURITY_ACCESS      0x27
#define UDS_SID_WRITE_DID            0x2E
#define UDS_SID_TESTER_PRESENT       0x3E

#define UDS_POS_RESP_OFFSET          0x40
#define UDS_NEG_RESP                 0x7F

typedef enum {
    UDS_SESSION_DEFAULT  = 0x01,
    UDS_SESSION_PROG     = 0x02,
    UDS_SESSION_EXTENDED = 0x03,
} uds_session_t;

/**
 * Inicia sessão de diagnóstico.
 * Returns: 0 success, <0 erro (-NRC se resposta negativa).
 */
int uds_session_control(const isotp_link_t *link, uds_session_t session);

/**
 * Read Data By Identifier (RDBI).
 * did: identifier 16-bit (ex: 0xF190 para VIN).
 * out: buffer onde grava a resposta (sem o SID+DID echo).
 * Returns: bytes de dados úteis, ou <0 erro.
 */
int uds_read_did(const isotp_link_t *link, uint16_t did, uint8_t *out, size_t max_len);
/** Tempo gasto na janela CAN high da última leitura; zera ao ser consultado. */
uint32_t uds_take_capture_overhead_us(void);

/**
 * Read Data By Identifier com VARIOS DIDs num unico request.
 *
 * A ISO 14229 permite `22 <DID1> <DID2> ... <DIDn>`: a ECU responde
 * `62 <DID1> <dados1> <DID2> <dados2> ...` numa unica resposta ISO-TP.
 * Se a ECU aceitar, N DIDs custam UM round-trip em vez de N - o que nesta
 * DME significa ~35 ms em vez de N x 35 ms.
 *
 * Nem toda ECU implementa. Respostas possiveis:
 *   > 0            resposta positiva; `out` recebe o payload CRU a partir do
 *                  byte seguinte ao 0x62 (ou seja, comeca no eco do 1o DID).
 *                  Cabe ao chamador varrer os ecos - o tamanho de cada bloco
 *                  de dados nao esta na resposta, tem que vir da tabela.
 *   -0x13          incorrectMessageLengthOrInvalidFormat: so aceita 1 por vez
 *   -0x31          requestOutOfRange: algum DID da lista nao existe
 *   < 0 (outro)    NRC devolvido pela ECU, ou erro de transporte
 *
 * n_dids: 1..UDS_MAX_DIDS_PER_REQ.
 */
#define UDS_MAX_DIDS_PER_REQ  16

int uds_read_did_multi(const isotp_link_t *link, const uint16_t *dids, size_t n_dids,
                       uint8_t *out, size_t max_len);

/**
 * Tester present - mantém sessão viva.
 */
int uds_tester_present(const isotp_link_t *link);

int uds_security_access(const isotp_link_t *link, uint8_t subfunc, const uint8_t *key_data, size_t key_len, uint8_t *out, size_t max_len);
