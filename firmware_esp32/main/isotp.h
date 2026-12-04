#pragma once
#include <stdint.h>
#include <stddef.h>
#include <stdbool.h>
#include "driver/twai.h"

// =================================================================
//  Dois modos de endereçamento suportados:
//
//  1) ISOTP_MODE_OBDII (padrao ISO 15765-4 / OBD-II)
//     - SEM target byte no payload
//     - Request 0x7DF (funcional) ou 0x7E0 (fisico p/ engine)
//     - Response 0x7E8
//     - SF: [0x0L] [data 0..6]            -> 7 bytes uteis
//     - FF: [0x1H][LL][data 0..5]         -> 6 bytes uteis
//     - CF: [0x2N][data 0..6]             -> 7 bytes uteis
//
//  2) ISOTP_MODE_BMW_EXT (BMW Motorrad Extended 11-bit)
//     - COM target byte como primeiro byte do payload
//     - Request 0x6F1, Response 0x600 + addr (0x612 DME)
//     - SF: [addr][0x0L][data 0..5]       -> 6 bytes uteis
//     - FF: [addr][0x1H][LL][data 0..4]   -> 5 bytes uteis
//     - CF: [addr][0x2N][data 0..5]       -> 6 bytes uteis
// =================================================================

typedef enum {
    ISOTP_MODE_OBDII   = 0,
    ISOTP_MODE_BMW_EXT = 1,
} isotp_mode_t;

// BMW Motorrad
#define BMW_TESTER_ADDR          0xF1
#define BMW_DME_ADDR             0x12
#define BMW_ABS_ADDR             0x29
#define BMW_KOMBI_ADDR           0x60
#define BMW_REQ_ID               0x6F1
#define BMW_RESP_ID_FROM(addr)   (0x600 + (addr))

// OBD-II padrao ISO 15765-4
#define OBD2_REQ_FUNC            0x7DF
#define OBD2_REQ_PHYS_ENGINE     0x7E0
#define OBD2_RESP_ENGINE         0x7E8

#define ISOTP_MAX_PAYLOAD        256

typedef struct {
    isotp_mode_t mode;
    uint32_t req_id;
    uint32_t resp_id;
    uint8_t  target_addr;     // usado apenas em BMW_EXT
    uint8_t  source_addr;
    uint8_t  padding;
    bool     use_padding;
    void    *rxq;             // fila propria (isotp_link_own_queue); NULL = fila comum
} isotp_link_t;

void isotp_init_subscribe(void);
// H2 (01/12/2026): da ao link uma fila de RX so dele. Um roteador separa os quadros pelo resp_id,
// entao duas tarefas podem conversar com ECUs diferentes ao mesmo tempo (DME e ABS em paralelo).
void isotp_link_own_queue(isotp_link_t *link);

/** BMW Extended 11-bit - inicializa link p/ um modulo (0x12, 0x29, 0x60) */
void isotp_init_target(isotp_link_t *link, uint8_t target_addr);

/** OBD-II padrao - functional broadcast (0x7DF) escutando em 0x7E8 */
void isotp_init_obd2_func(isotp_link_t *link);

/** OBD-II padrao - physical engine (0x7E0) escutando em 0x7E8 */
void isotp_init_obd2_phys(isotp_link_t *link);

/** Atalhos BMW */
static inline void isotp_init_dme(isotp_link_t *link)   { isotp_init_target(link, BMW_DME_ADDR);   }
static inline void isotp_init_abs(isotp_link_t *link)   { isotp_init_target(link, BMW_ABS_ADDR);   }
static inline void isotp_init_kombi(isotp_link_t *link) { isotp_init_target(link, BMW_KOMBI_ADDR); }
static inline void isotp_init_default(isotp_link_t *link) { isotp_init_dme(link); }

int isotp_send(const isotp_link_t *link, const uint8_t *payload, size_t len);
int isotp_recv(const isotp_link_t *link, uint8_t *out, size_t max_len, uint32_t timeout_ms);

//#define ISOTP_ERR_TIMEOUT   (-1)
//#define ISOTP_ERR_BAD_PCI   (-2)
//#define ISOTP_ERR_BAD_ADDR  (-3)
#define ISOTP_ERR_TIMEOUT   (-1)
#define ISOTP_ERR_BAD_PCI   (-2)
#define ISOTP_ERR_BAD_ADDR  (-3)
#define ISOTP_ERR_NO_FC     (-4)
#define ISOTP_ERR_TX        (-5)
#define ISOTP_ERR_PARAM     (-6)