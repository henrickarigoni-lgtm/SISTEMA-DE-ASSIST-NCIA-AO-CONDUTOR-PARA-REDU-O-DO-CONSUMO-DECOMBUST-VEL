#pragma once
#include <stdint.h>

/**
 * decod_logger - decodifica respostas UDS (ReadDataByIdentifier) do G310 GS
 * para valores de engenharia (temperatura, rpm, tensao, angulo, etc.), usando
 * a tabela de sinais/equacoes extraida de g310_sinais_equacoes.csv (pasta mae
 * do projeto).
 *
 * Diferente do can_logger (que imprime frames CAN crus de ate 8 bytes), este
 * modulo opera sobre o PAYLOAD REASSEMBLADO PELO ISO-TP de cada DID - varios
 * sinais aqui tem byte_offset > 8, o que so existe porque a resposta UDS de
 * um DID pode ter dezenas de bytes (multi-frame). Por isso decod_logger
 * chama uds_read_did() por DID, igual ao did_probe.c, em vez de decodificar
 * frame a frame.
 *
 * --- DOIS MODOS DE OPERACAO ------------------------------------------
 *
 * decod_logger_start()          MODO ATIVO (DECOD_MODE 2 em main.c)
 *   O proprio ESP32 faz o request UDS de cada DID e decodifica a resposta.
 *   Requer ENABLE_UDS_PROBE=1 (precisa de TX) e isotp_init_subscribe()
 *   chamado antes.
 *   NAO use junto com o OBDLink LX ligado no mesmo barramento: dois testers
 *   pedindo UDS ao mesmo tempo se atropelam (respostas trocadas, NRC, timeout).
 *
 * decod_logger_start_passive()  MODO PASSIVO (DECOD_MODE 1 em main.c)
 *   O ESP32 NAO transmite nada. Escuta as respostas que a ECU da ao OBDLink
 *   LX (ou a qualquer outro tester), remonta o ISO-TP na escuta e aplica as
 *   MESMAS equacoes da tabela. Funciona em LISTEN_ONLY (ENABLE_UDS_PROBE=0),
 *   entao e o modo seguro para rodar em paralelo com o OBDLink.
 *   Nao precisa de isotp_init_subscribe() - usa twai_subscribe() proprio.
 *   IDs monitorados: 0x612 (DME), 0x629 (ABS), 0x660 (KOMBI).
 *   DIDs que aparecerem no barramento e nao estiverem na tabela sao logados
 *   em hex (PASSIVE_LOG_UNKNOWN em decod_logger.c) - bom para descobrir o que
 *   o OBDLink pede que voce ainda nao mapeou.
 *
 * --- Como ligar/desligar cada sinal -----------------------------------
 * A tabela completa (293 sinais) esta em decod_logger.c, em g_decod_table[].
 * Cada linha tem um campo "enabled" (0 ou 1) como TERCEIRO campo da struct:
 *
 *     { 0x6203, DECOD_TARGET_DME, 1, "DREHZAHL_MR", ... }
 *                                ^-- 1 = decodifica e loga este sinal
 *                                    0 = ignora (nem gasta tempo de barramento
 *                                        se NENHUM sinal daquele DID estiver
 *                                        habilitado - o DID inteiro e pulado)
 *
 * Edite os 0/1 desejados e reflasheie (idf.py build && idf.py -p COMx flash).
 *
 * --- Aviso sobre o ECU de destino de cada DID ---------------------------
 * O CSV de origem nao informa qual ECU responde cada DID. Este modulo usa
 * uma heuristica textual (nao inventada) sobre o nome da tabela original:
 *   - nome comeca com "ABS_"  -> BMW_ABS_ADDR   (0x29)
 *   - nome contem "KOMBI"     -> BMW_KOMBI_ADDR (0x60)
 *   - qualquer outro caso     -> BMW_DME_ADDR   (0x12), que e o unico
 *     endereco ja confirmado respondendo neste projeto (ver did_probe.c).
 * Todo sinal fora da faixa 0x60xx/0x62xx/0x64xx (ou seja, a maioria dos
 * 0xE0xx/0xE1xx) esta com enabled=0 por padrao justamente por isso: o
 * endereco DME e um CHUTE ate ser confirmado por sniffing real no veiculo.
 * Confirme com o barramento antes de confiar nos valores decodificados.
 */
/** MODO ATIVO - o ESP32 faz os requests UDS. Requer ENABLE_UDS_PROBE=1. */
void decod_logger_start(void);
int  decod_set_did(uint16_t did, int en);      // comando do Pi: liga/desliga todos os sinais do DID
int  decod_list_dids(char *buf, int len);      // ",6400,6403,..." DIDs ligados
void decod_disable_all(void);
int  decod_set_periodo(uint16_t did, int per_ms); // "#PER" do Pi: periodo em ms do DID (0 = toda volta)                  // "#CFG" do app: zera antes de aplicar a lista

/** MODO PASSIVO - so escuta as respostas ao OBDLink LX. Nao transmite. */
void decod_logger_start_passive(void);
